#include "node.h"

#include <math.h>
#include <stdlib.h>

#include "analog.h"

namespace node {

using mcan::Cmd;
using mcan::CmdResult;
using mcan::Error;
using mcan::Param;
using mcan::ParamStatus;
using mcan::State;

namespace {
// Supervision constants, ported from the panel's closed-loop blinds code.
constexpr uint32_t WINDOW_MS = 150;            // stall window
constexpr float WINDOW_MIN_EXPECTED = 100.0f;  // ticks the motor must command before a window is judged
constexpr uint32_t WINDOW_MAX_MS = 3000;       // a window this long without enough motion is dropped
constexpr float WINDOW_MIN_FRACTION = 0.3f;    // encoder must follow at least this fraction
constexpr uint8_t WINDOW_FAILS = 2;            // consecutive bad windows -> Stall
constexpr uint32_t SETTLE_MS = 120;
constexpr uint32_t CAL_SETTLE_MS = 250;
constexpr int32_t CAL_MIN_TICKS = 150;
constexpr uint16_t I2C_FAIL_LIMIT = 25;        // consecutive failed reads -> encoder lost
constexpr uint32_t VM_HYSTERESIS_MV = 500;
constexpr uint32_t DRIVER_START_MS = 100;      // after VM comes up
constexpr int16_t NTC_HOT = 1000, NTC_COOL = 900;  // 0.1 degC
constexpr uint32_t SAVE_MOVING_MS = 5000;
constexpr uint32_t SAVE_STABLE_MS = 3000;
constexpr int32_t SAVE_MIN_MOVE = 4, SAVE_IDLE_MOVE = 16;
constexpr uint32_t ROTATE_BELOW_SLOTS = 4;
constexpr uint32_t POS_RECORD = 12;
constexpr uint32_t REBOOT_DELAY_MS = 20;
constexpr uint8_t AS5600_MH = 1 << 3, AS5600_ML = 1 << 4, AS5600_MD = 1 << 5;

int32_t clamp32(int64_t v) {
    return v > INT32_MAX ? INT32_MAX : (v < INT32_MIN ? INT32_MIN : (int32_t)v);
}
int32_t iabs(int32_t v) { return v < 0 ? -v : v; }
}  // namespace

Node::Node(const Hal& hal)
    : hal_(hal),
      tmc_(hal.tmcUart, TMC_ADDRESS, TMC_RSENSE),
      paramLog_(hal.storage, 0, PARAM_PAGES, LOG_PARAMS),
      posLog_(hal.storage, PARAM_PAGES, hal.storage.pageCount() - PARAM_PAGES, LOG_POSITION) {}

// ------------------------------------------------------------------ boot

void Node::begin() {
    now_ = hal_.clock.millis();
    hal_.board.uid(uid_);
    uidHash_ = mcan::uidHash(uid_[0], uid_[1], uid_[2]);

    paramLog_.begin();
    uint8_t buf[FlashLog::MAX_PAYLOAD];
    uint32_t len = sizeof(buf);
    if (paramLog_.latest(buf, len)) paramsDeserialize(p_, buf, len);
    uint32_t id = p_.nodeId + (hal_.board.idJumpers() & 3u);
    nodeId_ = (uint8_t)(id > mcan::NODE_MAX ? mcan::NODE_MAX : id);

    hal_.stepper.enableCoils(false);
    coilsOn_ = false;
    hal_.stepper.setRate(0);
    hal_.stepper.setStopAt(false, 0);

    posLog_.begin();
    tracker_.setReversed(p_.encoderReversed);
    hal_.encoder.begin();
    readEncoder();

    vmFilt_ = (float)vmMillivolts(hal_.board.readVmAdc());
    vmOk_ = vmFilt_ >= (float)p_.vmMinMv;
    vmRiseAt_ = vmOk_ ? (now_ | 1u) : 0;
    tempDeciC_ = ntcDeciCelsius(hal_.board.readNtcAdc());
    armOnBootPending_ = p_.armOnBoot;

    hal_.bus.begin(nodeId_);
    lastControlUs_ = hal_.clock.micros();
    lastSlowMs_ = lastFast_ = lastSlowTx_ = lastHb_ = lastHostHb_ = stableSince_ = lastMovingSave_ = now_;
    mcan::NodeHeartbeatMsg hb;
    hb.fwMajor = FW_MAJOR;
    hb.fwMinor = FW_MINOR;
    hb.fwPatch = FW_PATCH;
    hb.uidHash = uidHash_;
    send(mcan::encodeNodeHeartbeat(nodeId_, hb));
}

// ------------------------------------------------------------------ main loop

void Node::poll() {
    uint32_t us = hal_.clock.micros();
    for (int n = 0; n < 10 && (uint32_t)(us - lastControlUs_) >= CONTROL_PERIOD_US; n++) {
        lastControlUs_ += CONTROL_PERIOD_US;
        now_ = hal_.clock.millis();
        controlStep(now_);
    }
    if ((uint32_t)(us - lastControlUs_) >= CONTROL_PERIOD_US) lastControlUs_ = us;  // drop a backlog
    now_ = hal_.clock.millis();

    mcan::Frame f;
    for (int n = 0; n < 8 && hal_.bus.receive(f); n++) handleFrame(f, Source::Bus);
    hal_.bus.poll();

    if (now_ - lastSlowMs_ >= 100) {
        lastSlowMs_ = now_;
        superviseSlow(now_);
    }
    persistence(now_);
    telemetry(now_);
    leds(now_);
    hal_.board.kickWatchdog();
    if (rebootAt_ && (int32_t)(now_ - rebootAt_) >= 0) {
        rebootAt_ = 0;
        hal_.board.reboot(rebootToBootloader_);
    }
}

void Node::controlStep(uint32_t now) {
    readEncoder();

    // VM: filtered at the control rate so a brown-out is seen within a few ms.
    vmFilt_ += ((float)vmMillivolts(hal_.board.readVmAdc()) - vmFilt_) * 0.2f;
    if (vmOk_ && vmFilt_ < (float)p_.vmMinMv) {
        vmOk_ = false;
        vmRiseAt_ = 0;
        driverOk_ = false;  // the TMC2209 runs from VM
        if (armed_) raise(Error::Undervoltage, false);
        // Brown-out: the supply may be about to go. Append only, never erase.
        if (trackerInit_ && position() != lastSavedPos_) savePosition(false);
    } else if (!vmOk_ && vmFilt_ >= (float)(p_.vmMinMv + VM_HYSTERESIS_MV)) {
        vmOk_ = true;
        vmRiseAt_ = now | 1u;
    }

    if (moving() && motionFromBus_ && p_.heartbeatTimeoutMs && now - lastHostHb_ > p_.heartbeatTimeoutMs)
        raise(Error::HostTimeout, true);

    if (ramp_.running()) ramp_.update(CONTROL_PERIOD_US * 1e-6f, hal_.stepper.position());
    hal_.stepper.setStopAt(ramp_.stopAtEnabled(), ramp_.stopAt());
    hal_.stepper.setRate(ramp_.velocity());

    if (state_ == State::Moving || state_ == State::Velocity) superviseMove(now);
    else if (state_ == State::Calibrating) calibrationStep(now);
    updateCoils();
}

// ------------------------------------------------------------------ frames

CmdResult Node::handleFrame(const mcan::Frame& f, Source src) {
    uint8_t node = mcan::idNode(f.id);
    if (src == Source::Bus && node != nodeId_ && node != mcan::NODE_BROADCAST) return CmdResult::Ok;
    bool reply = false;
    CmdResult r = dispatch(f, src, reply);
    if (reply) {
        lastResult_ = r;
        if (src == Source::Bus) sendStatus(Cmd::Status);
    }
    return r;
}

CmdResult Node::dispatch(const mcan::Frame& f, Source src, bool& reply) {
    Cmd cmd = mcan::idCmd(f.id);
    switch (cmd) {
        case Cmd::Estop: case Cmd::Stop: case Cmd::MoveAbs: case Cmd::MoveRel: case Cmd::Jog:
        case Cmd::MoveVel: case Cmd::SetArmed: case Cmd::SetPosition: case Cmd::ClearError: case Cmd::Action:
        case Cmd::ParamRead: case Cmd::ParamWrite: case Cmd::HostHeartbeat:
            break;
        default:
            return CmdResult::Ok;  // node-to-host, reserved and bootloader ids: ignored
    }
    if (!mcan::lengthOk(f)) {
        reply = cmd != Cmd::HostHeartbeat;
        return CmdResult::BadLength;
    }
    reply = true;
    switch (cmd) {
        case Cmd::HostHeartbeat:
            reply = false;
            lastHostHb_ = now_;
            protoMismatch_ = f.data[0] != mcan::PROTOCOL_VERSION;
            return CmdResult::Ok;
        case Cmd::ParamRead: {
            reply = false;
            mcan::ParamValueMsg m = paramRead(mcan::getU16(f.data));
            if (src == Source::Bus) send(mcan::encodeParamValue(nodeId_, m));
            return m.status == ParamStatus::Ok ? CmdResult::Ok : CmdResult::BadValue;
        }
        case Cmd::ParamWrite: {
            reply = false;
            mcan::ParamValueMsg m = paramWrite(mcan::getU16(f.data), mcan::getU32(f.data + 4));
            if (src == Source::Bus) send(mcan::encodeParamValue(nodeId_, m));
            if (m.status == ParamStatus::Busy) return CmdResult::Busy;
            return m.status == ParamStatus::Ok ? CmdResult::Ok : CmdResult::BadValue;
        }
        case Cmd::Estop: cmdEstop(); return CmdResult::Ok;
        case Cmd::Stop: return cmdStop();
        case Cmd::MoveAbs: case Cmd::MoveRel: case Cmd::Jog: return cmdMove(cmd, mcan::decodeMove(f), src);
        case Cmd::MoveVel: return cmdMoveVel(mcan::decodeMoveVel(f), src);
        case Cmd::SetArmed: return cmdSetArmed(f.data[0]);
        case Cmd::SetPosition: return cmdSetPosition(mcan::getI32(f.data));
        case Cmd::ClearError: return cmdClearError();
        case Cmd::Action: return cmdAction(f, src);
        default: return CmdResult::Ok;
    }
}

// ------------------------------------------------------------------ commands

bool Node::moving() const {
    return state_ == State::Moving || state_ == State::Velocity || state_ == State::Calibrating;
}

CmdResult Node::motionAllowed(Source src) {
    if (protoMismatch_ && src == Source::Bus) return CmdResult::BadValue;
    if (state_ == State::Error) return CmdResult::InError;
    if (!armed_) return CmdResult::Disarmed;
    if (state_ == State::Calibrating) return CmdResult::Busy;
    if (!p_.ratioMeasured()) return CmdResult::NotCalibrated;
    if (!encoderOk_ || !magnetOk_ || !trackerInit_) {
        raise(Error::EncoderLost, false);
        return CmdResult::InError;
    }
    return CmdResult::Ok;
}

float Node::toSteps(uint32_t ticks, uint32_t fallback, float cap) const {
    float r = (float)(ticks ? ticks : fallback) * p_.stepsPerTick;
    if (r > cap) r = cap;
    return r < 1.0f ? 1.0f : r;
}

int32_t Node::stepsFor(int32_t ticks) const {
    double d = (double)((int64_t)ticks - anchorTicks_) * (double)p_.stepsPerTick;
    return clamp32((int64_t)anchorSteps_ + (int64_t)llround(d));
}

float Node::expectedTicks(int32_t steps) const {
    return (float)anchorTicks_ + (float)(steps - anchorSteps_) / p_.stepsPerTick;
}

void Node::reanchor() {
    anchorSteps_ = hal_.stepper.position();
    anchorTicks_ = position();
}

void Node::resetWindow(bool clearFails) {
    winStart_ = now_;
    winSteps_ = hal_.stepper.position();
    winTicks_ = position();
    if (clearFails) winFails_ = 0;
}

void Node::startMotion(Source src) {
    motionFromBus_ = src == Source::Bus;
    if (motionFromBus_) lastHostHb_ = now_;  // the command itself shows the host is alive
    lastMovingSave_ = now_;
    resetWindow(true);
}

void Node::startPositionMove(int32_t ticks, float vmax, float accel, Source src) {
    if (!ramp_.running()) reanchor();
    targetTicks_ = ticks;
    vmaxSteps_ = vmax;
    accelSteps_ = accel;
    ramp_.moveTo(stepsFor(ticks), vmax, accel);
    state_ = State::Moving;
    phase_ = Phase::Ramp;
    corrections_ = 0;
    startMotion(src);
    updateCoils();
}

CmdResult Node::cmdMove(Cmd cmd, const mcan::MoveArgs& a, Source src) {
    CmdResult r = motionAllowed(src);
    if (r != CmdResult::Ok) return r;
    float vmax = toSteps(a.vmax, p_.maxSpeed, MAX_STEP_RATE);
    float accel = toSteps(a.accel, p_.acceleration, 1e7f);
    int64_t t;
    if (cmd == Cmd::MoveAbs) t = a.ticks;
    else if (cmd == Cmd::MoveRel) t = (int64_t)position() + a.ticks;
    else t = (int64_t)((state_ == State::Moving && phase_ != Phase::Stopping) ? targetTicks_ : position()) + a.ticks;
    if (cmd != Cmd::Jog && p_.limitsEnabled) {
        if (t < p_.limitMin) {
            t = p_.limitMin;
            r = CmdResult::LimitClamped;
        } else if (t > p_.limitMax) {
            t = p_.limitMax;
            r = CmdResult::LimitClamped;
        }
    }
    startPositionMove(clamp32(t), vmax, accel, src);
    return r;
}

CmdResult Node::cmdMoveVel(const mcan::VelArgs& a, Source src) {
    CmdResult r = motionAllowed(src);
    if (r != CmdResult::Ok) return r;
    if (a.velocity == 0) return cmdStop();
    float accel = toSteps(a.accel, p_.acceleration, 1e7f);
    uint32_t speed = a.velocity < 0 ? (uint32_t)(-(int64_t)a.velocity) : (uint32_t)a.velocity;
    if (p_.limitsEnabled) {
        // With limits, a velocity command is a position move to the limit ahead.
        int32_t lim = a.velocity > 0 ? p_.limitMax : p_.limitMin;
        int32_t pos = position();
        const int32_t tol = (int32_t)p_.positionTolerance;
        if ((a.velocity > 0 && pos >= lim - tol) || (a.velocity < 0 && pos <= lim + tol)) {
            cmdStop();
            return CmdResult::LimitClamped;
        }
        startPositionMove(lim, toSteps(speed, p_.maxSpeed, MAX_STEP_RATE), accel, src);
        return CmdResult::Ok;
    }
    float v = toSteps(speed, p_.maxSpeed, MAX_STEP_RATE);
    if (!ramp_.running()) reanchor();
    accelSteps_ = accel;
    ramp_.runAt(a.velocity < 0 ? -v : v, accel);
    state_ = State::Velocity;
    phase_ = Phase::Ramp;
    startMotion(src);
    updateCoils();
    return CmdResult::Ok;
}

CmdResult Node::cmdStop() {
    if (state_ == State::Calibrating) {
        cal_ = Cal::Abort;
        ramp_.stop();
    } else if (state_ == State::Moving || state_ == State::Velocity) {
        if (ramp_.running()) {
            ramp_.stop();
            phase_ = Phase::Stopping;
        } else {
            targetTicks_ = position();
            finishMove();
        }
    }
    return CmdResult::Ok;
}

void Node::cmdEstop() {
    ramp_.halt();
    hal_.stepper.setRate(0);
    hal_.stepper.setStopAt(false, 0);
    cal_ = Cal::None;
    phase_ = Phase::None;
    coilsForcedOff_ = true;
    raise(Error::Estop, false);
    updateCoils();
}

CmdResult Node::cmdSetArmed(uint8_t v) {
    if (v > 1) return CmdResult::BadValue;
    if (v == 0) {
        disarm();
        return CmdResult::Ok;
    }
    if (state_ == State::Error) return CmdResult::InError;
    if (armed_) return CmdResult::Ok;
    if (!vmOk_) return CmdResult::Busy;
    if (!configureDriver()) {
        raise(Error::DriverComm, false);
        return CmdResult::InError;
    }
    armed_ = true;
    coilsForcedOff_ = false;
    state_ = State::Idle;
    targetTicks_ = position();
    updateCoils();
    return CmdResult::Ok;
}

void Node::disarm() {
    ramp_.halt();
    hal_.stepper.setRate(0);
    hal_.stepper.setStopAt(false, 0);
    armed_ = false;
    cal_ = Cal::None;
    phase_ = Phase::None;
    motionFromBus_ = false;
    if (state_ != State::Error) state_ = State::Disarmed;
    targetTicks_ = position();
    savePending_ = true;
    updateCoils();
}

CmdResult Node::cmdSetPosition(int32_t p) {
    if (moving() || ramp_.running() || !trackerInit_) return CmdResult::Busy;
    tracker_.setPosition(p);
    targetTicks_ = p;
    stablePos_ = p;
    savePosition(true);
    return CmdResult::Ok;
}

CmdResult Node::cmdClearError() {
    if (state_ != State::Error) return CmdResult::Ok;
    if (ramp_.running()) return CmdResult::Busy;
    using namespace tmc;
    switch (error_) {
        case Error::Undervoltage:
            if (!vmOk_) return CmdResult::Busy;
            break;
        case Error::EncoderLost:
            if (!encoderOk_ || !magnetOk_) return CmdResult::Busy;
            break;
        case Error::Overtemp:
            if (ntcHot_ || (drv_.drvStatus & OT)) return CmdResult::Busy;
            break;
        case Error::DriverFault:
            if (drv_.drvStatus & (S2GA | S2GB | S2VSA | S2VSB)) return CmdResult::Busy;
            break;
        case Error::DriverComm:
            if (!vmOk_ || !configureDriver()) return CmdResult::Busy;
            break;
        default: break;
    }
    error_ = Error::None;
    coilsForcedOff_ = false;
    armed_ = false;
    state_ = State::Disarmed;
    phase_ = Phase::None;
    cal_ = Cal::None;
    targetTicks_ = position();
    if (p_.armOnBoot) cmdSetArmed(1);
    updateCoils();
    return CmdResult::Ok;
}

CmdResult Node::cmdAction(const mcan::Frame& f, Source src) {
    uint8_t a = f.data[0];
    if (a < (uint8_t)mcan::Action::MeasureRatio || a > (uint8_t)mcan::Action::EnterBootloader)
        return CmdResult::BadValue;
    mcan::Action act = (mcan::Action)a;
    if (mcan::actionGuarded(act) && mcan::getU32(f.data + 4) != mcan::ACTION_KEY) return CmdResult::BadKey;
    switch (act) {
        case mcan::Action::MeasureRatio: {
            if (protoMismatch_ && src == Source::Bus) return CmdResult::BadValue;
            if (state_ == State::Error) return CmdResult::InError;
            if (!armed_) return CmdResult::Disarmed;
            if (state_ != State::Idle) return CmdResult::Busy;
            if (!encoderOk_ || !magnetOk_ || !trackerInit_) {
                raise(Error::EncoderLost, false);
                return CmdResult::InError;
            }
            // Two motor turns (200 full steps each) out and back at one turn per second.
            float rate = 200.0f * (float)p_.microsteps;
            vmaxSteps_ = rate;
            accelSteps_ = 4.0f * rate;
            calS0_ = hal_.stepper.position();
            calE0_ = position();
            ramp_.moveTo(clamp32((int64_t)calS0_ + 2 * (int64_t)(200 * p_.microsteps)), vmaxSteps_, accelSteps_);
            cal_ = Cal::Out;
            state_ = State::Calibrating;
            startMotion(src);
            updateCoils();
            return CmdResult::Ok;
        }
        case mcan::Action::SaveParams:
            if (moving()) return CmdResult::Busy;
            return saveParams() ? CmdResult::Ok : CmdResult::Busy;
        case mcan::Action::LoadDefaults: {
            if (moving()) return CmdResult::Busy;
            Params d;
            setEncoderReversed(d.encoderReversed, false);
            p_ = d;
            if (armed_ && vmOk_) configureDriver();
            return CmdResult::Ok;
        }
        case mcan::Action::Reboot:
        case mcan::Action::EnterBootloader:
            if (moving()) return CmdResult::Busy;
            if (trackerInit_) savePosition(true);
            rebootToBootloader_ = act == mcan::Action::EnterBootloader;
            rebootAt_ = (now_ + REBOOT_DELAY_MS) | 1u;
            return CmdResult::Ok;
    }
    return CmdResult::BadValue;
}

// ------------------------------------------------------------------ parameters

mcan::ParamValueMsg Node::paramRead(uint16_t id) const {
    mcan::ParamValueMsg m;
    m.id = (Param)id;
    const ParamInfo* info = paramFind(id);
    if (!info) {
        m.status = ParamStatus::UnknownId;
        return m;
    }
    switch (info->id) {
        case Param::RatioMeasured: m.raw = p_.ratioMeasured() ? 1 : 0; break;
        case Param::FwVersion: m.raw = (uint32_t)FW_MAJOR << 16 | (uint32_t)FW_MINOR << 8 | FW_PATCH; break;
        case Param::UptimeS: m.raw = hal_.clock.millis() / 1000; break;
        case Param::Uid0: m.raw = uid_[0]; break;
        case Param::Uid1: m.raw = uid_[1]; break;
        case Param::Uid2: m.raw = uid_[2]; break;
        default: m.raw = paramGet(p_, *info); break;
    }
    return m;
}

mcan::ParamValueMsg Node::paramWrite(uint16_t id, uint32_t raw) {
    mcan::ParamValueMsg m = paramRead(id);
    const ParamInfo* info = paramFind(id);
    if (!info) return m;
    if ((info->flags & PF_READ_ONLY) || !info->field) {
        m.status = ParamStatus::ReadOnly;
        return m;
    }
    if ((info->flags & PF_AT_REST) && (moving() || ramp_.running())) {
        m.status = ParamStatus::Busy;
        return m;
    }
    if (paramCheck(p_, *info, raw) != ParamStatus::Ok) {
        m.status = ParamStatus::OutOfRange;
        return m;
    }
    uint32_t old = paramGet(p_, *info);
    if (info->id == Param::EncoderReversed) {
        setEncoderReversed(raw != 0, true);
    } else {
        paramSet(p_, *info, raw);
        applyParamSideEffects(*info, old);
    }
    return paramRead(id);
}

void Node::applyParamSideEffects(const ParamInfo& info, uint32_t oldRaw) {
    uint32_t now = paramGet(p_, info);
    if (now == oldRaw) return;
    if (info.id == Param::MotorReversed) {
        // The shaft now turns the other way for the same steps: flip the
        // encoder too, so positive steps keep meaning positive ticks.
        setEncoderReversed(!p_.encoderReversed, true);
    } else if (info.id == Param::Microsteps && oldRaw) {
        p_.stepsPerTick = p_.stepsPerTick * (float)now / (float)oldRaw;
    }
    if ((info.flags & PF_DRIVER) && armed_ && vmOk_) configureDriver();
}

void Node::setEncoderReversed(bool r, bool mirror) {
    if (r == p_.encoderReversed) return;
    p_.encoderReversed = r;
    tracker_.setReversed(r);
    targetTicks_ = -targetTicks_;
    lastSavedPos_ = -lastSavedPos_;
    stablePos_ = -stablePos_;
    if (mirror) {
        int32_t oldMin = p_.limitMin;
        p_.limitMin = -p_.limitMax;
        p_.limitMax = -oldMin;
    }
    savePending_ = true;
}

bool Node::saveParams() {
    uint8_t buf[FlashLog::MAX_PAYLOAD];
    size_t n = paramsSerialize(p_, buf, sizeof(buf));
    return paramLog_.write(buf, (uint32_t)n);
}

DriverConfig Node::driverConfig() const {
    DriverConfig c;
    c.runMa = p_.runCurrentMa;
    c.holdPct = p_.holdCurrentPct;
    c.microsteps = p_.microsteps;
    c.stealth = p_.stealthChop;
    c.reversed = p_.motorReversed;
    return c;
}

bool Node::configureDriver() {
    if (!vmOk_) return false;
    driverOk_ = tmc_.configure(driverConfig());
    if (driverOk_) driverFails_ = 0;
    return driverOk_;
}

// ------------------------------------------------------------------ motion

void Node::superviseMove(uint32_t now) {
    const int32_t pos = position();
    const int32_t steps = hal_.stepper.position();
    if (phase_ == Phase::Ramp && state_ == State::Moving && !ramp_.running()) {
        phase_ = Phase::Settle;
        settleStart_ = now;
    }
    if ((phase_ == Phase::Stopping || state_ == State::Velocity) && !ramp_.running()) {
        targetTicks_ = pos;
        finishMove();
        return;
    }
    if (phase_ == Phase::Settle) {
        if (now - settleStart_ < SETTLE_MS) return;
        int32_t err = targetTicks_ - pos;
        if ((uint32_t)iabs(err) <= p_.positionTolerance) {
            finishMove();
        } else if (corrections_ < p_.maxCorrections) {
            corrections_++;
            reanchor();
            ramp_.moveTo(stepsFor(targetTicks_), vmaxSteps_, accelSteps_);
            phase_ = Phase::Ramp;
            resetWindow(true);
        } else {
            raise(Error::Stall, false);
        }
        return;
    }
    // Ramp or Stopping with the motor running: the encoder must follow.
    if (fabsf((float)pos - expectedTicks(steps)) > (float)p_.stallTolerance) {
        raise(Error::Stall, false);
        return;
    }
    uint32_t elapsed = now - winStart_;
    float expected = (float)(steps - winSteps_) / p_.stepsPerTick;
    if (elapsed >= WINDOW_MS && fabsf(expected) >= WINDOW_MIN_EXPECTED) {
        float actual = (float)(pos - winTicks_) * (expected > 0 ? 1.0f : -1.0f);
        if (actual < WINDOW_MIN_FRACTION * fabsf(expected)) {
            if (++winFails_ >= WINDOW_FAILS) {
                raise(Error::Stall, false);
                return;
            }
        } else {
            winFails_ = 0;
        }
        resetWindow(false);
    } else if (elapsed >= WINDOW_MAX_MS) {
        resetWindow(false);
    }
}

void Node::calibrationStep(uint32_t now) {
    switch (cal_) {
        case Cal::Out:
            if (!ramp_.running()) {
                cal_ = Cal::SettleOut;
                calT_ = now;
            }
            break;
        case Cal::SettleOut:
            if (now - calT_ >= CAL_SETTLE_MS) {
                calS1_ = hal_.stepper.position();
                calE1_ = position();
                ramp_.moveTo(calS0_, vmaxSteps_, accelSteps_);
                cal_ = Cal::Back;
            }
            break;
        case Cal::Back:
            if (!ramp_.running()) {
                cal_ = Cal::SettleBack;
                calT_ = now;
            }
            break;
        case Cal::SettleBack: {
            if (now - calT_ < CAL_SETTLE_MS) break;
            int32_t dT = calE1_ - calE0_;
            int32_t dS = calS1_ - calS0_;
            cal_ = Cal::None;
            if (iabs(dT) < CAL_MIN_TICKS || dS == 0) {
                raise(Error::RatioFailed, false);
                return;
            }
            p_.stepsPerTick = (float)iabs(dS) / (float)iabs(dT);
            if (dT < 0) setEncoderReversed(!p_.encoderReversed, true);
            targetTicks_ = position();
            finishMove();
            break;
        }
        case Cal::Abort:
            if (!ramp_.running()) {
                cal_ = Cal::None;
                targetTicks_ = position();
                finishMove();
            }
            break;
        case Cal::None: break;
    }
}

void Node::finishMove() {
    phase_ = Phase::None;
    motionFromBus_ = false;
    if (moving()) state_ = armed_ ? State::Idle : State::Disarmed;
    savePending_ = true;
    updateCoils();
}

void Node::raise(Error e, bool decelerate) {
    if (error_ != Error::None) return;
    error_ = e;
    state_ = State::Error;
    cal_ = Cal::None;
    motionFromBus_ = false;
    if (decelerate && ramp_.running()) {
        ramp_.stop();
        phase_ = Phase::Stopping;
    } else {
        ramp_.halt();
        phase_ = Phase::None;
        hal_.stepper.setRate(0);
        hal_.stepper.setStopAt(false, 0);
    }
    switch (e) {
        case Error::Estop: case Error::Undervoltage: case Error::Overtemp: case Error::DriverFault:
        case Error::DriverComm:
            coilsForcedOff_ = true;
            break;
        default: break;
    }
    savePending_ = true;
    sendStatus(Cmd::Fault);
    updateCoils();
}

void Node::updateCoils() {
    bool on;
    if (coilsForcedOff_ || !armed_) on = false;
    else if (ramp_.running() || moving()) on = true;
    else on = p_.holdWhenIdle;
    if (on != coilsOn_) {
        coilsOn_ = on;
        hal_.stepper.enableCoils(on);
    }
}

// ------------------------------------------------------------------ supervision

void Node::readEncoder() {
    uint16_t raw;
    if (hal_.encoder.readRawAngle(raw)) {
        consecI2cErrors_ = 0;
        encoderOk_ = true;
        rawAngle_ = raw;
        if (!trackerInit_) {
            tracker_.begin(raw);
            uint8_t b[POS_RECORD];
            uint32_t len = sizeof(b);
            if (posLog_.latest(b, len) && len == POS_RECORD) {
                int32_t c = mcan::getI32(b), o = mcan::getI32(b + 4);
                if (((mcan::getU32(b + 8) & 1u) != 0) != p_.encoderReversed) {
                    c = -c;
                    o = -o;
                }
                tracker_.restore(c, o);
            }
            trackerInit_ = true;
            lastSavedPos_ = stablePos_ = targetTicks_ = position();
        } else {
            tracker_.update(raw);
        }
    } else {
        if (i2cErrors_ < 0xFFFF) i2cErrors_++;
        if (consecI2cErrors_ <= I2C_FAIL_LIMIT) consecI2cErrors_++;
        if (consecI2cErrors_ > I2C_FAIL_LIMIT) {
            encoderOk_ = false;
            magnetOk_ = false;
        }
    }
    if (moving() && (!encoderOk_ || !magnetOk_)) raise(Error::EncoderLost, false);
}

void Node::superviseSlow(uint32_t now) {
    // Encoder diagnostics
    if (encoderOk_) {
        if (hal_.encoder.readDiag(encDiag_)) {
            magnetOk_ = (encDiag_.status & AS5600_MD) && !(encDiag_.status & (AS5600_ML | AS5600_MH));
        } else if (i2cErrors_ < 0xFFFF) {
            i2cErrors_++;
        }
    }
    // Board temperature
    tempDeciC_ = ntcDeciCelsius(hal_.board.readNtcAdc());
    if (tempDeciC_ > NTC_HOT) ntcHot_ = true;
    else if (tempDeciC_ < NTC_COOL) ntcHot_ = false;
    if (ntcHot_ && armed_) raise(Error::Overtemp, false);

    // Driver: configure once VM has been up for a moment, then poll.
    if (vmOk_ && vmRiseAt_ && now - vmRiseAt_ >= DRIVER_START_MS) {
        vmRiseAt_ = 0;
        configureDriver();
    } else if (vmOk_ && !vmRiseAt_) {
        DriverStatus s;
        if (tmc_.readStatus(s)) {
            drv_ = s;
            driverFails_ = 0;
            driverOk_ = true;
            if (s.resetSeen) configureDriver();
            using namespace tmc;
            if (armed_ && (s.drvStatus & OT)) raise(Error::Overtemp, false);
            else if (armed_ && (s.drvStatus & (S2GA | S2GB | S2VSA | S2VSB))) raise(Error::DriverFault, false);
        } else if (driverFails_ < 3 && ++driverFails_ >= 3) {
            driverOk_ = false;
        }
        if (!driverOk_ && armed_) raise(Error::DriverComm, false);
    }
    if (armOnBootPending_ && vmOk_ && !vmRiseAt_ && state_ == State::Disarmed) {
        armOnBootPending_ = false;
        cmdSetArmed(1);
    }
}

// ------------------------------------------------------------------ persistence

void Node::savePosition(bool allowErase) {
    if (!trackerInit_) return;
    uint8_t b[POS_RECORD];
    mcan::putI32(b, tracker_.count());
    mcan::putI32(b + 4, tracker_.offset());
    mcan::putU32(b + 8, p_.encoderReversed ? 1u : 0u);
    bool ok = posLog_.fits(POS_RECORD) ? posLog_.append(b, POS_RECORD) : (allowErase && posLog_.write(b, POS_RECORD));
    if (ok) {
        lastSavedPos_ = position();
        posSaves_++;
    }
}

void Node::persistence(uint32_t now) {
    if (!trackerInit_) return;
    const bool atRest = !moving() && !ramp_.running();
    const int32_t pos = position();
    if (savePending_ && atRest) {
        savePending_ = false;
        if (iabs(pos - lastSavedPos_) >= SAVE_MIN_MOVE) savePosition(true);
    }
    if (!moving()) {
        lastMovingSave_ = now;
    } else if (now - lastMovingSave_ >= SAVE_MOVING_MS) {
        // Keep one slot free for a brown-out save; never erase while moving.
        lastMovingSave_ = now;
        if (posLog_.freeSlots(POS_RECORD) > 1 && pos != lastSavedPos_) savePosition(false);
    }
    if (iabs(pos - stablePos_) > 2) {
        stablePos_ = pos;
        stableSince_ = now;
    } else if (atRest && now - stableSince_ >= SAVE_STABLE_MS && iabs(pos - lastSavedPos_) > SAVE_IDLE_MOVE) {
        savePosition(true);  // moved by hand while at rest
    }
    if (atRest && vmOk_ && posLog_.freeSlots(POS_RECORD) < ROTATE_BELOW_SLOTS) posLog_.rotate();
}

// ------------------------------------------------------------------ telemetry

uint8_t Node::statusFlags() const {
    uint8_t f = 0;
    if (armed_) f |= mcan::SF_ARMED;
    if (coilsOn_) f |= mcan::SF_COILS_ON;
    if (p_.ratioMeasured()) f |= mcan::SF_RATIO_OK;
    if (p_.limitsEnabled) f |= mcan::SF_LIMITS_ON;
    if (encoderOk_) f |= mcan::SF_ENCODER_OK;
    if (magnetOk_) f |= mcan::SF_MAGNET_OK;
    if (vmOk_) f |= mcan::SF_VM_OK;
    if (driverOk_) f |= mcan::SF_DRIVER_OK;
    return f;
}

mcan::StatusMsg Node::status() const {
    mcan::StatusMsg m;
    m.ticks = position();
    m.state = state_;
    m.error = error_;
    m.flags = statusFlags();
    m.lastResult = lastResult_;
    return m;
}

void Node::send(const mcan::Frame& f) { hal_.bus.send(f); }

void Node::sendStatus(Cmd cmd) {
    mcan::StatusMsg m = status();
    send(cmd == Cmd::Fault ? mcan::encodeFault(nodeId_, m) : mcan::encodeStatus(nodeId_, m));
    if (cmd == Cmd::Status) {
        lastSentState_ = state_;
        lastSentError_ = error_;
    }
}

void Node::telemetry(uint32_t now) {
    const uint32_t period = moving() ? p_.telemetryMovingMs : p_.telemetryIdleMs;
    const bool changed = state_ != lastSentState_ || error_ != lastSentError_;
    if (changed || (period && now - lastFast_ >= period)) {
        lastFast_ = now;
        sendStatus(Cmd::Status);
        mcan::MotionMsg mm;
        mm.target = targetTicks_;
        mm.velocity = p_.ratioMeasured() ? mcan::sat16((int32_t)lroundf(ramp_.velocity() / p_.stepsPerTick)) : 0;
        mm.rawAngle = rawAngle_;
        send(mcan::encodeMotion(nodeId_, mm));
    }
    if (p_.telemetryIdleMs && now - lastSlowTx_ >= p_.telemetryIdleMs) {
        lastSlowTx_ = now;
        BusStats bs = hal_.bus.stats();
        mcan::PowerMsg pm;
        pm.vmMv = (uint16_t)(vmFilt_ > 65535.0f ? 65535 : (uint32_t)vmFilt_);
        pm.tempDeciC = tempDeciC_;
        pm.tec = bs.tec;
        pm.rec = bs.rec;
        pm.canFlags = (bs.errorPassive ? mcan::CF_ERROR_PASSIVE : 0) | (bs.busOffSeen ? mcan::CF_BUS_OFF_SEEN : 0) |
                      (bs.rxOverflow ? mcan::CF_RX_OVERFLOW : 0);
        send(mcan::encodePower(nodeId_, pm));
        mcan::DriverMsg dm;
        dm.microsteps = hal_.stepper.position();
        dm.sgResult = drv_.sgResult;
        dm.csActual = drv_.csActual();
        dm.flags = drv_.flags() | (hal_.board.diagPin() ? mcan::DF_DIAG : 0);
        send(mcan::encodeDriver(nodeId_, dm));
        mcan::EncoderMsg em;
        em.rawAngle = rawAngle_;
        em.magnitude = encDiag_.magnitude;
        em.agc = encDiag_.agc;
        em.flags = (encDiag_.status & AS5600_MD ? mcan::EF_MAGNET : 0) |
                   (encDiag_.status & AS5600_ML ? mcan::EF_TOO_WEAK : 0) |
                   (encDiag_.status & AS5600_MH ? mcan::EF_TOO_STRONG : 0) |
                   (p_.encoderReversed ? mcan::EF_REVERSED : 0);
        em.i2cErrors = i2cErrors_;
        send(mcan::encodeEncoder(nodeId_, em));
    }
    if (now - lastHb_ >= 1000) {
        lastHb_ = now;
        mcan::NodeHeartbeatMsg hb;
        hb.fwMajor = FW_MAJOR;
        hb.fwMinor = FW_MINOR;
        hb.fwPatch = FW_PATCH;
        hb.uidHash = uidHash_;
        send(mcan::encodeNodeHeartbeat(nodeId_, hb));
    }
}

void Node::leds(uint32_t now) {
    bool green;
    switch (state_) {
        case State::Disarmed: green = (now / 500) & 1; break;
        case State::Idle: green = true; break;
        case State::Error: green = false; break;
        default: green = (now / 100) & 1; break;
    }
    hal_.board.setLeds(green, state_ == State::Error);
}

}  // namespace node
