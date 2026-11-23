#include "can_axis.h"

#include "app_log.h"

using namespace mcan;

namespace {

constexpr uint32_t PENDING_MIN_MS = 300;   // a move that leaves the node Idle is done after this
constexpr uint32_t PENDING_MAX_MS = 500;   // no reply at all
constexpr uint32_t PARAM_RETRY_MS = 500;
constexpr uint32_t ARM_RETRY_MS = 1000;

AxisError mapError(Error e) {
    switch (e) {
        case Error::None: return AxisError::None;
        case Error::Stall: return AxisError::Stall;
        case Error::EncoderLost: return AxisError::EncoderLost;
        case Error::NotCalibrated: return AxisError::NotCalibrated;
        case Error::RatioFailed: return AxisError::RatioFailed;
        case Error::Estop: return AxisError::Estop;
        case Error::HostTimeout: return AxisError::HostTimeout;
        case Error::Overtemp: return AxisError::Overtemp;
        case Error::DriverFault: return AxisError::DriverFault;
        case Error::Undervoltage: return AxisError::Undervoltage;
        case Error::DriverComm: return AxisError::DriverComm;
    }
    return AxisError::DriverFault;
}

const char* resultName(CmdResult r) {
    switch (r) {
        case CmdResult::Ok: return "ok";
        case CmdResult::BadLength: return "bad length";
        case CmdResult::BadValue: return "bad value";
        case CmdResult::Disarmed: return "disarmed";
        case CmdResult::InError: return "in error";
        case CmdResult::NotCalibrated: return "ratio not measured";
        case CmdResult::Busy: return "busy";
        case CmdResult::LimitClamped: return "clamped to limits";
        case CmdResult::BadKey: return "bad key";
    }
    return "?";
}

const Param SYNCED[] = {
    // limits first: they are switched off while min/max change (see desired())
    Param::LimitsEnabled, Param::LimitMin, Param::LimitMax,
    Param::RunCurrentMa, Param::HoldCurrentPct, Param::Microsteps, Param::StealthChop,
    Param::HoldWhenIdle, Param::MotorReversed, Param::StallTolerance, Param::PositionTolerance,
    Param::MaxSpeed, Param::Acceleration,
};

}  // namespace

bool CanAxis::begin() {
    static_assert(sizeof(SYNCED) / sizeof(SYNCED[0]) <= sizeof(_sync) / sizeof(_sync[0]), "_sync too small");
    _mtx = xSemaphoreCreateMutex();
    _cfg = settings::get();
    _cfgRev = settings::revision();
    _syncCount = 0;
    for (Param p : SYNCED) _sync[_syncCount++] = {p, 0, false, 0};
    if (_power >= 0) {  // keep the node powered (the pull-up already does until now)
        pinMode(_power, OUTPUT);
        digitalWrite(_power, HIGH);
    }
    bool ok = _port.begin(_tx, _rx, TwaiPort::Mode::Normal, _silent);
    if (ok) LOGI("can", "TWAI up (TX %d, RX %d, %lu bit/s), motor node %u", _tx, _rx, (unsigned long)BITRATE, _node);
    else LOGE("can", "TWAI driver install failed (TX %d, RX %d)", _tx, _rx);
    return ok;
}

bool CanAxis::send(const Frame& f) { return _port.send(f, 2); }

uint16_t CanAxis::toTicks(uint32_t steps) const {
    float spt = _cfg.stepsPerTick > 0 ? _cfg.stepsPerTick : 1600.0f / ENCODER_CPR;
    float t = steps / spt;
    return (uint16_t)constrain(lroundf(t), 1L, 65535L);
}

// ------------------------------------------------------------------ poll

void CanAxis::poll() {
    uint32_t now = millis();
    if (settings::revision() != _cfgRev) {
        _cfgRev = settings::revision();
        _cfg = settings::get();
    }
    _port.poll();
    Frame f;
    while (_port.receive(f)) handleFrame(f);

    if (now - _lastHbTx >= HEARTBEAT_MS) {
        _lastHbTx = now;
        send(encodeHostHeartbeat(_hbSeq++));
    }
    if (_t.online && now - _lastNodeHb > OFFLINE_MS) goOffline();
    if (_pending && now - _pendingMs > PENDING_MAX_MS) _pending = false;

    if (_t.online && _t.compatible) {
        if (_t.status.state == State::Disarmed && now - _lastArm > ARM_RETRY_MS) {
            _lastArm = now;
            send(encodeSetArmed(_node, true));
        }
        syncParams(now);
    }
    if (now - _lastShare >= 100) {
        _lastShare = now;
        _t.bus = _port.stats();
        xSemaphoreTake(_mtx, portMAX_DELAY);
        _shared = _t;
        xSemaphoreGive(_mtx);
    }
}

void CanAxis::handleFrame(const Frame& f) {
    if (idNode(f.id) != _node || !lengthOk(f)) return;
    switch (idCmd(f.id)) {
        case Cmd::Status: onStatus(decodeStatus(f), false); break;
        case Cmd::Fault: onStatus(decodeStatus(f), true); break;
        case Cmd::Motion: _t.motion = decodeMotion(f); break;
        case Cmd::Power: _t.power = decodePower(f); break;
        case Cmd::Driver: _t.driver = decodeDriver(f); break;
        case Cmd::Encoder:
            _t.encoder = decodeEncoder(f);
            _t.haveEncoder = true;
            if (_t.online) onEncoderDirection((_t.encoder.flags & EF_REVERSED) != 0);
            break;
        case Cmd::ParamValue: onParam(decodeParamValue(f)); break;
        case Cmd::NodeHeartbeat:
            _t.hb = decodeNodeHeartbeat(f);
            _lastNodeHb = millis();
            if (!_t.online) goOnline();
            break;
        default: break;  // host->node frames from another host, bootloader
    }
}

void CanAxis::goOnline() {
    _t.online = true;
    _t.compatible = _t.hb.protocol == PROTOCOL_VERSION;
    _knownReversed = -1;
    for (uint8_t i = 0; i < _syncCount; i++) _sync[i].known = false, _sync[i].sentMs = 0;
    if (!_t.compatible) {
        LOGE("can", "motor node %u speaks protocol %u, panel %u: update the node firmware", _node, _t.hb.protocol,
             PROTOCOL_VERSION);
        return;
    }
    LOGI("can", "motor node %u online: firmware %u.%u.%u, uid %08lx", _node, _t.hb.fwMajor, _t.hb.fwMinor,
         _t.hb.fwPatch, (unsigned long)_t.hb.uidHash);
    _lastArm = 0;
    readNodeRatio();
}

void CanAxis::goOffline() {
    _t.online = false;
    _pending = false;
    LOGE("can", "motor node %u offline (no heartbeat for %lu ms)", _node, (unsigned long)OFFLINE_MS);
}

void CanAxis::onStatus(const StatusMsg& s, bool fault) {
    State before = _t.status.state;
    _t.status = s;
    if (fault) {
        LOGE("can", "motor node fault: error %u at %ld ticks", (unsigned)s.error, (long)s.ticks);
        return;
    }
    if (before == State::Disarmed && s.state == State::Idle) LOGI("can", "motor node armed");
    if (_wasCalibrating && s.state != State::Calibrating) readNodeRatio();
    _wasCalibrating = s.state == State::Calibrating;

    if (!_pending) return;
    if (s.lastResult != CmdResult::Ok && s.lastResult != CmdResult::LimitClamped) {
        _pending = false;
        LOGW("can", "motor node rejected the command: %s", resultName(s.lastResult));
        if (s.lastResult == CmdResult::NotCalibrated) _localError = AxisError::NotCalibrated;
        return;
    }
    if (s.state != State::Idle && s.state != State::Disarmed) _pending = false;
    else if (millis() - _pendingMs > PENDING_MIN_MS) _pending = false;
}

void CanAxis::onEncoderDirection(bool reversed) {
    if (_knownReversed < 0) {
        // first report after (re)connecting: the node is the reference
        _knownReversed = reversed;
        if (_cfg.encoderReversed != reversed) settings::update([reversed](Settings& s) { s.encoderReversed = reversed; });
        return;
    }
    if (reversed == (_knownReversed == 1)) return;
    // The node flipped its tick direction (ratio measurement or motor
    // direction change) and negated its position and limits: do the same with
    // the stored calibration.
    _knownReversed = reversed;
    settings::update([reversed](Settings& s) {
        s.encoderReversed = reversed;
        s.openTicks = -s.openTicks;
        s.closedTicks = -s.closedTicks;
    });
    LOGI("can", "motor node flipped its encoder direction: calibration mirrored");
}

void CanAxis::readNodeRatio() {
    send(encodeParamRead(_node, Param::StepsPerTick));
    send(encodeParamRead(_node, Param::RatioMeasured));
}

void CanAxis::onParam(const ParamValueMsg& m) {
    if (m.id == Param::StepsPerTick && m.status == ParamStatus::Ok) {
        float spt;
        memcpy(&spt, &m.raw, 4);
        if (spt > 0 && spt != _cfg.stepsPerTick) settings::update([spt](Settings& s) { s.stepsPerTick = spt; });
        return;
    }
    if (m.id == Param::RatioMeasured && m.status == ParamStatus::Ok) {
        bool r = m.raw != 0;
        if (r != _cfg.ratioMeasured) settings::update([r](Settings& s) { s.ratioMeasured = r; });
        return;
    }
    for (uint8_t i = 0; i < _syncCount; i++) {
        Synced& e = _sync[i];
        if (e.id != m.id) continue;
        e.sentMs = 0;
        if (m.status == ParamStatus::Ok) {
            bool microstepsChanged = e.id == Param::Microsteps && e.known && e.confirmed != m.raw;
            e.confirmed = m.raw;
            e.known = true;
            if (microstepsChanged) readNodeRatio();  // the node rescales steps_per_tick
        } else if (m.status == ParamStatus::Busy) {
            e.sentMs = millis();  // at-rest parameter while moving: retry later
        } else {
            LOGW("can", "motor node refused parameter 0x%04x (status %u)", (unsigned)m.id, (unsigned)m.status);
            e.confirmed = desired(e.id);  // don't retry until the setting changes
            e.known = true;
        }
        return;
    }
}

uint32_t CanAxis::desired(Param id) const {
    const Settings& c = _cfg;
    bool cal = c.calibrated();
    int32_t lo = cal ? min(c.openTicks, c.closedTicks) : 0, hi = cal ? max(c.openTicks, c.closedTicks) : 0;
    switch (id) {
        case Param::LimitsEnabled: {
            // off while min/max are being changed, so they never cross
            bool moving = false;
            for (uint8_t i = 0; i < _syncCount; i++) {
                const Synced& e = _sync[i];
                if ((e.id == Param::LimitMin && (!e.known || (int32_t)e.confirmed != lo)) ||
                    (e.id == Param::LimitMax && (!e.known || (int32_t)e.confirmed != hi)))
                    moving = true;
            }
            return cal && !moving ? 1 : 0;
        }
        case Param::LimitMin: return (uint32_t)lo;
        case Param::LimitMax: return (uint32_t)hi;
        case Param::RunCurrentMa: return max<uint32_t>(50, min<uint32_t>(c.runCurrent, 2000));
        case Param::HoldCurrentPct: return min<uint32_t>(c.holdCurrentPct, 100);
        case Param::Microsteps: return c.microsteps;
        case Param::StealthChop: return c.stealthChop ? 1 : 0;
        case Param::HoldWhenIdle: return c.holdWhenIdle ? 1 : 0;
        case Param::MotorReversed: return c.motorReversed ? 1 : 0;
        case Param::StallTolerance: return c.stallTolerance;
        case Param::PositionTolerance: return c.positionTolerance;
        case Param::MaxSpeed: return toTicks(c.maxSpeed);
        case Param::Acceleration: return toTicks(c.acceleration);
        default: return 0;
    }
}

void CanAxis::syncParams(uint32_t now) {
    for (uint8_t i = 0; i < _syncCount; i++) {
        Synced& e = _sync[i];
        if (e.sentMs && now - e.sentMs < PARAM_RETRY_MS) return;  // one write in flight at a time
        uint32_t want = desired(e.id);
        if (e.known && e.confirmed == want) continue;
        if (!send(encodeParamWriteRaw(_node, e.id, want))) return;
        e.sentMs = now ? now : 1;
        return;
    }
}

// -------------------------------------------------------------- commands

bool CanAxis::sendMove(Cmd cmd, int32_t ticks, uint32_t vSteps, uint32_t aSteps) {
    if (!_t.online || !_t.compatible) {
        LOGW("can", "motor node %s: command ignored", _t.online ? "incompatible" : "offline");
        return false;
    }
    MoveArgs a;
    a.ticks = ticks;
    a.vmax = toTicks(vSteps);
    a.accel = toTicks(aSteps);
    if (!send(encodeMove(cmd, _node, a))) {
        LOGW("can", "CAN transmit failed");
        return false;
    }
    _localError = AxisError::None;
    _pending = true;
    _pendingRatio = false;
    _pendingMs = millis();
    return true;
}

void CanAxis::moveTo(int32_t target, uint16_t durationS) {
    if (_cfg.calibrated()) {
        int32_t lo = min(_cfg.openTicks, _cfg.closedTicks), hi = max(_cfg.openTicks, _cfg.closedTicks);
        target = constrain(target, lo, hi);
    }
    // speed in steps/s like LocalAxis, so a gentle move takes as long
    int32_t steps = lroundf((target - _t.status.ticks) * _cfg.stepsPerTick);
    uint32_t v = _cfg.maxSpeed, a = _cfg.acceleration;
    if (durationS) {
        v = max<uint32_t>(15, (uint32_t)(abs(steps) / (float)durationS));
        v = min<uint32_t>(v, _cfg.maxSpeed);
        a = max<uint32_t>(30, min<uint32_t>(_cfg.acceleration, v));
    }
    bool wasMoving = status().state == AxisState::Moving;
    if (!sendMove(Cmd::MoveAbs, target, v, a)) return;
    _target = target;
    if (!wasMoving) _moveStartMs = millis();
    _etaMs = (uint32_t)(1000.0f * abs(steps) / v + 1000.0f * v / a) + (millis() - _moveStartMs);
}

void CanAxis::jog(int32_t delta) {
    bool wasMoving = status().state == AxisState::Moving;
    int32_t base = wasMoving ? _target : _t.status.ticks;
    uint32_t v = max<uint32_t>(200, _cfg.maxSpeed * 2 / 3);
    if (!sendMove(Cmd::Jog, delta, v, _cfg.acceleration)) return;
    _target = base + delta;
    if (!wasMoving) _moveStartMs = millis();
    _etaMs = (uint32_t)(1000.0f * abs(delta) * _cfg.stepsPerTick / v) + (millis() - _moveStartMs);
}

void CanAxis::stop() {
    _pending = false;
    if (_t.online) send(encodeStop(_node));
}

void CanAxis::measureRatio() {
    if (!_t.online || !_t.compatible || status().state == AxisState::Moving) return;
    if (!send(encodeAction(_node, Action::MeasureRatio))) return;
    _localError = AxisError::None;
    _pending = true;
    _pendingRatio = true;
    _pendingMs = millis();
    _moveStartMs = millis();
    LOGI("can", "motor node: measuring ratio");
}

void CanAxis::clearError() {
    _localError = AxisError::None;
    if (_t.online && _t.status.state == State::Error) send(encodeClearError(_node));
}

// ---------------------------------------------------------------- status

AxisStatus CanAxis::status() {
    AxisStatus st;
    st.ticks = _t.status.ticks;
    st.targetTicks = _pending ? _target : _t.motion.target;
    st.encoderOk = _t.status.flags & SF_ENCODER_OK;
    st.magnetOk = _t.status.flags & SF_MAGNET_OK;
    st.driverUart = _t.status.flags & SF_DRIVER_OK;
    st.rawAngle = _t.motion.rawAngle;
    st.motorSteps = _t.driver.microsteps;
    st.moveStartMs = _moveStartMs;
    st.moveEtaMs = _etaMs;
    if (!_t.online) {
        st.state = AxisState::Error;
        st.error = AxisError::NodeOffline;
    } else if (!_t.compatible) {
        st.state = AxisState::Error;
        st.error = AxisError::NodeIncompatible;
    } else if (_localError != AxisError::None) {
        st.state = AxisState::Error;
        st.error = _localError;
    } else if (_pending) {
        st.state = _pendingRatio ? AxisState::MeasuringRatio : AxisState::Moving;
    } else {
        switch (_t.status.state) {
            case State::Moving:
            case State::Velocity: st.state = AxisState::Moving; break;
            case State::Calibrating: st.state = AxisState::MeasuringRatio; break;
            case State::Error:
                st.state = AxisState::Error;
                st.error = mapError(_t.status.error);
                break;
            default: st.state = AxisState::Idle; break;
        }
    }
    if (st.state == AxisState::Moving) {
        int32_t d = st.targetTicks - st.ticks;
        st.moveSign = d > 0 ? 1 : (d < 0 ? -1 : 0);
    }
    return st;
}

String CanAxis::driverReport() {
    if (!_mtx) return "not initialised";
    xSemaphoreTake(_mtx, portMAX_DELAY);
    Telemetry t = _shared;
    xSemaphoreGive(_mtx);
    char buf[300];
    if (!t.online) {
        snprintf(buf, sizeof(buf), "Motor node %u offline | CAN %s, tec %u rec %u, %lu frames in", _node, t.bus.state,
                 t.bus.tec, t.bus.rec, (unsigned long)t.bus.rxOk);
        return String(buf);
    }
    uint8_t df = t.driver.flags;
    snprintf(buf, sizeof(buf),
             "Motor node %u fw %u.%u.%u%s | VM %.1f V | %.1f C | TMC2209 %s, cs=%u SG=%u%s%s%s%s | "
             "AS5600 %s mag %u agc %u | CAN %s, panel tec %u rec %u, node tec %u rec %u",
             _node, t.hb.fwMajor, t.hb.fwMinor, t.hb.fwPatch, t.compatible ? "" : " (INCOMPATIBLE)",
             t.power.vmMv / 1000.0f, t.power.tempDeciC / 10.0f,
             (t.status.flags & SF_DRIVER_OK) ? ((df & DF_STEALTH) ? "stealthChop" : "spreadCycle") : "not answering",
             t.driver.csActual, t.driver.sgResult, (df & DF_OT) ? " OVERTEMP" : ((df & DF_OTPW) ? " temp-warning" : ""),
             (df & (DF_S2G | DF_S2VS)) ? " SHORT" : "", (df & DF_OPEN_LOAD) ? " open-load" : "",
             (df & DF_STANDSTILL) ? " standstill" : "",
             !t.haveEncoder ? "?" : ((t.encoder.flags & EF_MAGNET) ? "magnet ok" : "NO MAGNET"), t.encoder.magnitude,
             t.encoder.agc, t.bus.state, t.bus.tec, t.bus.rec, t.power.tec, t.power.rec);
    return String(buf);
}
