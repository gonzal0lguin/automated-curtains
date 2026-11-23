// Closed-loop control of a STEP/DIR stepper against the AS5600, moved here
// unchanged from lib/blinds when the motor axis became an interface. Only one
// LocalAxis (or SimAxis) exists, so the state stays file-static.
#include "local_axis.h"

#include <atomic>

#include "app_log.h"
#include "config.h"
#include "magnetic_encoder.h"
#include "motor.h"
#include "settings.h"

namespace {

constexpr uint32_t SETTLE_MS = 120;
constexpr int MAX_CORRECTIONS = 3;
constexpr int32_t SIM_OPEN_TICKS = 40000;

SemaphoreHandle_t driverMtx = nullptr;

StepperDriver* motor = nullptr;
MagneticEncoder* enc = nullptr;
SimStepper* sim = nullptr;

// ---- state owned by the motion task
Settings cfg;
uint32_t cfgRev = 0;
bool appliedMotorReversed = false;
uint16_t appliedMicrosteps = 0, appliedCurrent = 0;
uint8_t appliedHoldPct = 0;
bool appliedStealth = true, appliedHold = false;

AxisState state = AxisState::Idle;
AxisError error = AxisError::None;
int32_t targetTicks = 0;
int8_t moveSign = 0;
bool jogMode = false, stopping = false, settling = false;
int corrections = 0;
uint32_t settleSince = 0, moveStartMs = 0, etaMs = 0;
int32_t moveStartTicks = 0, moveStartSteps = 0;
// stall window
int32_t winTicks0 = 0, winSteps0 = 0;
uint32_t winStart = 0;
int badWindows = 0;
// ratio measurement
int ratioPhase = 0;
int32_t ratioT0 = 0, ratioS0 = 0, ratioDT1 = 0, ratioDS1 = 0;
// persistence
int32_t lastSaved = INT32_MIN;
uint32_t lastSaveMs = 0, stableSince = 0;
int32_t stableTicks = 0;
uint32_t lastErrLog = 0;

float pctOf(int32_t ticks) {
    if (!cfg.calibrated()) return 0;
    float p = 100.0f * (ticks - cfg.closedTicks) / (float)(cfg.openTicks - cfg.closedTicks);
    return p < 0 ? 0 : (p > 100 ? 100 : p);
}

const char* errorText(AxisError e) {
    switch (e) {
        case AxisError::Stall: return "motor stalled";
        case AxisError::EncoderLost: return "encoder lost";
        case AxisError::RatioFailed: return "ratio measurement failed";
        default: return "?";
    }
}

// NVS writes can take tens of ms, so they are handed to a low-priority task
// instead of blocking the 2 ms motion loop.
std::atomic<int32_t> savePos{0};
std::atomic<bool> saveRequested{false};

void savePosition(bool force) {
    int32_t pos = enc->position();
    if (!force && abs(pos - lastSaved) < 4) return;
    savePos = pos;
    saveRequested = true;
    lastSaved = pos;
    lastSaveMs = millis();
}

void persistTask(void*) {
    for (;;) {
        if (saveRequested.exchange(false)) settings::savePosition(savePos.load());
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

void setError(AxisError e) {
    motor->forceStop();
    state = AxisState::Error;
    error = e;
    moveSign = 0;
    LOGE("blinds", "ERROR: %s at %ld ticks", errorText(e), (long)enc->position());
    savePosition(true);
}

void resetWindow() {
    winTicks0 = enc->position();
    winSteps0 = motor->position();
    winStart = millis();
}

void finishMove(const char* why) {
    state = AxisState::Idle;
    moveSign = 0;
    stopping = false;
    settling = false;
    int32_t pos = enc->position();
    LOGI("blinds", "%s: at %ld ticks (%.1f%%), error %ld ticks, %d corrections, %lu ms", why, (long)pos,
         pctOf(pos), (long)(targetTicks - pos), corrections, (unsigned long)(millis() - moveStartMs));
    savePosition(false);
}

void startMove(int32_t target, uint16_t durationS, bool jog) {
    if (!enc->connected()) {
        setError(AxisError::EncoderLost);
        return;
    }
    if (!jog && cfg.calibrated()) {
        int32_t lo = min(cfg.openTicks, cfg.closedTicks), hi = max(cfg.openTicks, cfg.closedTicks);
        target = constrain(target, lo, hi);
    }
    int32_t cur = enc->position();
    int32_t delta = target - cur;
    bool wasMoving = state == AxisState::Moving && motor->isRunning();

    targetTicks = target;
    jogMode = jog;
    corrections = 0;
    stopping = false;
    settling = false;
    if (error != AxisError::None) error = AxisError::None;

    if (abs(delta) <= cfg.positionTolerance && !wasMoving) {
        state = AxisState::Moving;  // finish through the normal path for logging
        moveStartMs = millis();
        finishMove("already there");
        return;
    }

    float spt = cfg.stepsPerTick;
    int32_t steps = lroundf(delta * spt);
    uint32_t v = cfg.maxSpeed, a = cfg.acceleration;
    if (durationS) {
        v = max<uint32_t>(15, (uint32_t)(abs(steps) / (float)durationS));
        v = min<uint32_t>(v, cfg.maxSpeed);
        a = max<uint32_t>(30, min<uint32_t>(cfg.acceleration, v));
    } else if (jog) {
        v = max<uint32_t>(200, cfg.maxSpeed * 2 / 3);
    }
    motor->setSpeedAccel(v, a);
    motor->moveTo(motor->position() + steps);

    if (!wasMoving) {
        moveStartTicks = cur;
        moveStartSteps = motor->position();
        moveStartMs = millis();
        badWindows = 0;
        resetWindow();
    }
    etaMs = (uint32_t)(1000.0f * abs(steps) / v + 1000.0f * v / a) + (millis() - moveStartMs);
    moveSign = delta > 0 ? 1 : -1;
    state = AxisState::Moving;
}

void startRatio() {
    if (state == AxisState::Moving) return;
    if (!enc->connected()) {
        setError(AxisError::EncoderLost);
        return;
    }
    error = AxisError::None;
    state = AxisState::MeasuringRatio;
    ratioPhase = 1;
    ratioT0 = enc->position();
    ratioS0 = motor->position();
    // ~2 motor revolutions: 200 full steps/rev x microsteps
    int32_t n = 2 * 200 * (motor->uartConnected() ? cfg.microsteps : 8);
    motor->setSpeedAccel(min<uint32_t>(cfg.maxSpeed, 2000), cfg.acceleration);
    motor->moveTo(ratioS0 + n);
    settling = false;
    moveStartMs = millis();
    LOGI("blinds", "measuring ratio: +%ld steps", (long)n);
}

void superviseRatio() {
    if (motor->isRunning()) return;
    if (!settling) {
        settling = true;
        settleSince = millis();
        return;
    }
    if (millis() - settleSince < 250) return;
    settling = false;
    int32_t t = enc->position(), s = motor->position();
    if (ratioPhase == 1) {
        ratioDT1 = t - ratioT0;
        ratioDS1 = s - ratioS0;
        ratioPhase = 2;
        ratioT0 = t;
        ratioS0 = s;
        motor->moveTo(s - ratioDS1);  // come back
        return;
    }
    int32_t dT2 = t - ratioT0, dS2 = s - ratioS0;
    LOGI("blinds", "ratio: fwd %ld steps -> %ld ticks, back %ld steps -> %ld ticks", (long)ratioDS1, (long)ratioDT1,
         (long)dS2, (long)dT2);
    state = AxisState::Idle;
    if (abs(ratioDT1) < 150 || abs(dT2) < 150) {
        setError(AxisError::RatioFailed);
        LOGE("blinds", "encoder barely moved: check magnet, coupling and motor power");
        return;
    }
    float ratio = (float)(abs(ratioDS1) + abs(dS2)) / (float)(abs(ratioDT1) + abs(dT2));
    bool flip = (ratioDT1 > 0) != (ratioDS1 > 0);
    float asym = fabsf((float)abs(ratioDT1) - abs(dT2)) / abs(ratioDT1);
    if (asym > 0.1f) LOGW("blinds", "forward/back differ by %.0f%% (slip or backlash?)", asym * 100);
    settings::update([&](Settings& s) {
        s.stepsPerTick = ratio;
        s.ratioMeasured = true;
        if (flip) {
            // keep "positive steps -> positive ticks"; mirror stored positions
            s.encoderReversed = !s.encoderReversed;
            s.openTicks = -s.openTicks;
            s.closedTicks = -s.closedTicks;
        }
    });
    if (flip) {
        enc->setReversed(!enc->reversed());
        lastSaved = INT32_MIN;
    }
    LOGI("blinds", "ratio = %.5f steps/tick%s", ratio, flip ? " (encoder direction flipped)" : "");
    savePosition(true);
}

void supervise() {
    if (state == AxisState::MeasuringRatio) {
        superviseRatio();
        return;
    }
    if (state != AxisState::Moving) return;

    int32_t ticks = enc->position();
    int32_t steps = motor->position();
    float spt = cfg.stepsPerTick;
    uint32_t now = millis();

    if (motor->isRunning()) {
        settling = false;
        // 1) window check: is the encoder following the motor at all?
        uint32_t elapsed = now - winStart;
        float exp = (steps - winSteps0) / spt;
        if ((elapsed >= 150 && fabsf(exp) >= 100) || elapsed >= 3000) {
            if (fabsf(exp) >= 60) {
                float act = (float)(ticks - winTicks0) * (exp > 0 ? 1 : -1);
                badWindows = act < 0.3f * fabsf(exp) ? badWindows + 1 : 0;
            }
            resetWindow();
            if (badWindows >= 2) {
                setError(AxisError::Stall);
                return;
            }
        }
        // 2) following error (only meaningful once the ratio is measured)
        if (cfg.ratioMeasured) {
            float fe = (steps - moveStartSteps) / spt - (float)(ticks - moveStartTicks);
            if (fabsf(fe) > cfg.stallTolerance) {
                LOGW("blinds", "following error %.0f ticks", fe);
                setError(AxisError::Stall);
            }
        }
        if (now - lastSaveMs > 5000) savePosition(false);  // survive power loss mid-move
        return;
    }

    // motor stopped: settle, then verify against the encoder
    if (!settling) {
        settling = true;
        settleSince = now;
        return;
    }
    if (now - settleSince < SETTLE_MS) return;
    settling = false;
    if (stopping) {
        targetTicks = ticks;
        finishMove("stopped");
        return;
    }
    int32_t err = targetTicks - ticks;
    if (abs(err) > cfg.positionTolerance && corrections < MAX_CORRECTIONS) {
        int32_t s = lroundf(err * spt);
        if (s != 0) {
            corrections++;
            motor->setSpeedAccel(min<uint32_t>(cfg.maxSpeed, 1200), cfg.acceleration);
            motor->moveTo(steps + s);
            resetWindow();
            return;
        }
    }
    finishMove("arrived");
}

void applySettings(bool force) {
    uint32_t rev = settings::revision();
    if (!force && rev == cfgRev) return;
    cfgRev = rev;
    cfg = settings::get();
    bool idle = !motor->isRunning();

    if (idle && cfg.motorReversed != appliedMotorReversed) {
        // Flip motor and encoder together so "positive steps -> positive ticks"
        // still holds; only the physical jog direction changes.
        appliedMotorReversed = cfg.motorReversed;
        motor->setReversed(cfg.motorReversed);
        enc->setReversed(!enc->reversed());
        settings::update([](Settings& s) {
            s.encoderReversed = !s.encoderReversed;
            s.openTicks = -s.openTicks;
            s.closedTicks = -s.closedTicks;
        });
        cfg = settings::get();
        cfgRev = settings::revision();
        lastSaved = INT32_MIN;
        savePosition(true);
    }
    if (idle && cfg.encoderReversed != enc->reversed()) {
        // edited by hand (web/serial): mirror stored positions to stay consistent
        enc->setReversed(cfg.encoderReversed);
        settings::update([](Settings& s) {
            s.openTicks = -s.openTicks;
            s.closedTicks = -s.closedTicks;
        });
        cfg = settings::get();
        cfgRev = settings::revision();
        savePosition(true);
    }
    if (cfg.holdWhenIdle != appliedHold) {
        appliedHold = cfg.holdWhenIdle;
        motor->setHold(appliedHold);
    }
    if (motor->uartConnected() &&
        (cfg.microsteps != appliedMicrosteps || cfg.runCurrent != appliedCurrent ||
         cfg.holdCurrentPct != appliedHoldPct || cfg.stealthChop != appliedStealth)) {
        if (appliedMicrosteps && cfg.microsteps != appliedMicrosteps && cfg.ratioMeasured) {
            float scaled = cfg.stepsPerTick * cfg.microsteps / appliedMicrosteps;
            settings::update([scaled](Settings& s) { s.stepsPerTick = scaled; });
            cfg.stepsPerTick = scaled;
            cfgRev = settings::revision();
        }
        xSemaphoreTake(driverMtx, portMAX_DELAY);
        motor->configureDriver(cfg.runCurrent, cfg.holdCurrentPct, cfg.microsteps, cfg.stealthChop);
        xSemaphoreGive(driverMtx);
        appliedMicrosteps = cfg.microsteps;
        appliedCurrent = cfg.runCurrent;
        appliedHoldPct = cfg.holdCurrentPct;
        appliedStealth = cfg.stealthChop;
        LOGI("blinds", "TMC2209: %u mA, 1/%u, %s", cfg.runCurrent, cfg.microsteps, cfg.stealthChop ? "stealthChop" : "spreadCycle");
    }
}

void persistIdle() {
    if (state == AxisState::Moving || state == AxisState::MeasuringRatio) return;
    // blind moved by hand (motor released): save once it has been still for 3 s
    int32_t pos = enc->position();
    uint32_t now = millis();
    if (abs(pos - stableTicks) > 2) {
        stableTicks = pos;
        stableSince = now;
    } else if (now - stableSince > 3000 && abs(pos - lastSaved) > 16) {
        savePosition(false);
    }
}

}  // namespace

// =================================================================== class

LocalAxis::LocalAxis() : LocalAxis(new FastStepper(PIN_MOTOR_STEP, PIN_MOTOR_DIR, PIN_MOTOR_EN), new MagneticEncoder(), nullptr) {}

LocalAxis::LocalAxis(StepperDriver* m, MagneticEncoder* e, SimStepper* s) : _motor(m), _enc(e), _sim(s) {}

SimAxis::SimAxis() : SimAxis(new SimStepper()) {}

SimAxis::SimAxis(SimStepper* s) : LocalAxis(s, new SimMagneticEncoder(s), s) {}

bool LocalAxis::begin() {
    motor = _motor;
    enc = _enc;
    sim = _sim;
    bool simulate = sim != nullptr;
    driverMtx = xSemaphoreCreateMutex();
    cfg = settings::get();
    cfgRev = settings::revision();

    bool ok = motor->begin();
    if (!ok) LOGE("blinds", "stepper init failed");
    if (!simulate) {
        auto* fs = static_cast<FastStepper*>(motor);
        if (fs->beginUart(Serial2, PIN_TMC_RX, PIN_TMC_TX, TMC_R_SENSE, TMC_ADDRESS)) {
            LOGI("blinds", "TMC2209 UART connected");
        } else {
            LOGI("blinds", "TMC2209 UART not detected: standalone STEP/DIR mode");
        }
    }
    motor->setReversed(cfg.motorReversed);
    appliedMotorReversed = cfg.motorReversed;
    motor->setHold(cfg.holdWhenIdle);
    appliedHold = cfg.holdWhenIdle;

    int32_t saved = 0;
    bool haveSaved = settings::loadPosition(saved);
    if (simulate && haveSaved) sim->mechTicks = cfg.encoderReversed ? -saved : saved;

    enc->setReversed(cfg.encoderReversed);
    if (!enc->begin()) {
        LOGE("blinds", "AS5600 not found! check I2C wiring (SDA %d, SCL %d) and the DIR pin", PIN_I2C_SDA, PIN_I2C_SCL);
        ok = false;
    } else {
        if (haveSaved) enc->restore(saved);
        LOGI("blinds", "encoder at %ld ticks (raw %u)%s", (long)enc->position(), enc->rawAngle(),
             haveSaved ? " restored" : "");
    }
    lastSaved = enc->position();
    stableTicks = lastSaved;

    if (simulate && !cfg.calibrated()) {
        settings::update([](Settings& s) {
            s.closedTicks = 0;
            s.openTicks = SIM_OPEN_TICKS;
            s.openSet = s.closedSet = true;
            s.stepsPerTick = 1600.0f / ENCODER_CPR;
            s.ratioMeasured = true;
        });
        cfg = settings::get();
        cfgRev = settings::revision();
        LOGI("blinds", "simulator: auto-calibrated 0..%ld ticks", (long)SIM_OPEN_TICKS);
    }

    applySettings(true);
    xTaskCreatePinnedToCore(persistTask, "persist", 3072, nullptr, 1, nullptr, 0);
    return ok;
}

void LocalAxis::poll() {
    enc->update();
    motor->tick();
    bool busy = state == AxisState::Moving || state == AxisState::MeasuringRatio;
    if (enc->consecutiveErrors() > 25 && busy) {
        setError(AxisError::EncoderLost);
    } else if (enc->consecutiveErrors() == 26 && millis() - lastErrLog > 5000) {
        lastErrLog = millis();
        LOGE("blinds", "AS5600 not responding");
    }
    applySettings(false);
}

void LocalAxis::update() {
    supervise();
    persistIdle();
}

void LocalAxis::moveTo(int32_t ticks, uint16_t durationS) { startMove(ticks, durationS, false); }

void LocalAxis::jog(int32_t deltaTicks) {
    int32_t base = (state == AxisState::Moving && jogMode && !stopping) ? targetTicks : enc->position();
    startMove(base + deltaTicks, 0, true);
}

void LocalAxis::stop() {
    if (state == AxisState::Moving) {
        motor->stop();
        stopping = true;
    } else if (state == AxisState::MeasuringRatio) {
        motor->stop();
        state = AxisState::Idle;
        LOGW("blinds", "ratio measurement aborted");
    }
}

void LocalAxis::measureRatio() { startRatio(); }

void LocalAxis::clearError() {
    if (state == AxisState::Error) state = AxisState::Idle;
    error = AxisError::None;
}

void LocalAxis::positionMarked() { savePosition(true); }

AxisStatus LocalAxis::status() {
    AxisStatus st;
    st.state = state;
    st.error = error;
    st.ticks = enc->position();
    st.targetTicks = targetTicks;
    st.moveSign = moveSign;
    st.encoderOk = enc->connected();
    st.magnetOk = enc->connected();
    st.driverUart = motor->uartConnected();
    st.rawAngle = enc->rawAngle();
    st.motorSteps = motor->position();
    st.moveStartMs = moveStartMs;
    st.moveEtaMs = etaMs;
    return st;
}

String LocalAxis::driverReport() {
    if (!motor || !driverMtx) return "not initialised";
    xSemaphoreTake(driverMtx, portMAX_DELAY);
    String r = motor->report();
    xSemaphoreGive(driverMtx);
    return r;
}
