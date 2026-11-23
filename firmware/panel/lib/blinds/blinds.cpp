#include "blinds.h"

#include "app_log.h"
#include "can_axis.h"
#include "local_axis.h"
#include "settings.h"

Blinds blinds;

namespace {

enum class CmdType : uint8_t { GotoTicks, GotoPercent, Jog, Stop, SetOpen, SetClosed, MeasureRatio, ClearError, ResetCal };

struct Cmd {
    CmdType type;
    float value;
    int32_t ticks;
    uint16_t duration;
    CmdSource src;
};

constexpr uint32_t LOOP_MS = 2;

QueueHandle_t queue = nullptr;
SemaphoreHandle_t statusMtx = nullptr;
BlindStatus published;

MotorAxis* axis = nullptr;
bool simulated = false;

// ---- state owned by the motion task
Settings cfg;
uint32_t cfgRev = 0;
int8_t targetPct = -1;

float pctOf(int32_t ticks) {
    if (!cfg.calibrated()) return 0;
    float p = 100.0f * (ticks - cfg.closedTicks) / (float)(cfg.openTicks - cfg.closedTicks);
    return p < 0 ? 0 : (p > 100 ? 100 : p);
}

void refreshSettings() {
    uint32_t rev = settings::revision();
    if (rev == cfgRev) return;
    cfgRev = rev;
    cfg = settings::get();
}

void handle(const Cmd& c) {
    AxisState state = axis->status().state;
    if (c.type != CmdType::Stop && c.type != CmdType::ClearError) {
        if (state == BlindState::Error && c.src == CmdSource::Schedule) {
            LOGW("blinds", "schedule ignored: in error state (%s)", Blinds::errorName(axis->status().error));
            return;
        }
        if (state == BlindState::MeasuringRatio) {
            LOGW("blinds", "busy measuring ratio, command ignored");
            return;
        }
    }
    switch (c.type) {
        case CmdType::GotoPercent: {
            if (!cfg.calibrated()) {
                LOGW("blinds", "not calibrated: set open and closed positions first");
                return;
            }
            float p = constrain(c.value, 0.0f, 100.0f);
            int32_t t = cfg.closedTicks + lroundf((cfg.openTicks - cfg.closedTicks) * p / 100.0f);
            LOGI("blinds", "%s: go to %.0f%%%s", Blinds::sourceName(c.src), p, c.duration ? " (gentle)" : "");
            axis->moveTo(t, c.duration);
            if (axis->status().state == BlindState::Moving) targetPct = (int8_t)lroundf(p);
            break;
        }
        case CmdType::GotoTicks:
            axis->moveTo(c.ticks, c.duration);
            break;
        case CmdType::Jog:
            axis->jog(c.ticks);
            break;
        case CmdType::Stop:
            if (state == BlindState::Moving) {
                axis->stop();
                targetPct = -1;
                LOGI("blinds", "%s: stop", Blinds::sourceName(c.src));
            } else if (state == BlindState::MeasuringRatio) {
                axis->stop();
            }
            break;
        case CmdType::SetOpen:
        case CmdType::SetClosed: {
            int32_t pos = axis->status().ticks;
            bool open = c.type == CmdType::SetOpen;
            settings::update([&](Settings& s) {
                if (open) {
                    s.openTicks = pos;
                    s.openSet = true;
                } else {
                    s.closedTicks = pos;
                    s.closedSet = true;
                }
            });
            LOGI("blinds", "%s position set to %ld ticks", open ? "OPEN" : "CLOSED", (long)pos);
            axis->positionMarked();
            break;
        }
        case CmdType::MeasureRatio:
            axis->measureRatio();
            break;
        case CmdType::ClearError:
            axis->clearError();
            break;
        case CmdType::ResetCal:
            settings::update([](Settings& s) { s.openSet = s.closedSet = false; });
            LOGI("blinds", "calibration reset");
            break;
    }
    refreshSettings();
}

void publish() {
    AxisStatus a = axis->status();
    if (a.state != BlindState::Moving) targetPct = -1;
    int dirSign = cfg.calibrated() ? (cfg.openTicks > cfg.closedTicks ? 1 : -1) : 1;
    BlindStatus st;
    st.state = a.state;
    st.error = a.error;
    st.ticks = a.ticks;
    st.targetTicks = a.targetTicks;
    st.percent = pctOf(st.ticks);
    st.targetPercent = targetPct;
    st.direction = (int8_t)(a.moveSign * dirSign);
    st.calibrated = cfg.calibrated();
    st.encoderOk = a.encoderOk;
    st.magnetOk = a.magnetOk;
    st.tmcUart = a.driverUart;
    st.simulated = simulated;
    st.axis = axis->name();
    st.rawAngle = a.rawAngle;
    st.motorSteps = a.motorSteps;
    st.moveStartMs = a.moveStartMs;
    st.moveEtaMs = a.moveEtaMs;
    st.stepsPerTick = cfg.stepsPerTick;
    xSemaphoreTake(statusMtx, portMAX_DELAY);
    published = st;
    xSemaphoreGive(statusMtx);
}

void motionTask(void*) {
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        axis->poll();
        refreshSettings();
        Cmd c;
        while (xQueueReceive(queue, &c, 0) == pdTRUE) handle(c);
        axis->update();
        refreshSettings();
        publish();
        vTaskDelayUntil(&last, pdMS_TO_TICKS(LOOP_MS));
    }
}

bool send(const Cmd& c) { return queue && xQueueSend(queue, &c, pdMS_TO_TICKS(20)) == pdTRUE; }

}  // namespace

// =================================================================== public

bool Blinds::begin(bool simulate) {
    simulated = simulate;
    statusMtx = xSemaphoreCreateMutex();
    queue = xQueueCreate(16, sizeof(Cmd));

    if (simulate) axis = new SimAxis();
    else if (MOTOR_CAN) axis = new CanAxis(PIN_CAN_TX, PIN_CAN_RX, PIN_CAN_S, PIN_NODE_PWR, CAN_NODE_ID);
    else axis = new LocalAxis();

    bool ok = axis->begin();
    cfg = settings::get();
    cfgRev = settings::revision();
    publish();
    xTaskCreatePinnedToCore(motionTask, "motion", 6144, nullptr, 5, nullptr, 1);
    LOGI("blinds", "ready (%s), %s, %.1f%% open", simulate ? "SIMULATED" : (MOTOR_CAN ? "motor node" : "hardware"),
         cfg.calibrated() ? "calibrated" : "NOT calibrated", pctOf(axis->status().ticks));
    return ok;
}

bool Blinds::open(uint16_t d, CmdSource src) { return moveToPercent(100, d, src); }
bool Blinds::close(uint16_t d, CmdSource src) { return moveToPercent(0, d, src); }

bool Blinds::moveToPercent(float pct, uint16_t durationS, CmdSource src) {
    BlindStatus st = status();
    if (!st.calibrated) {
        LOGW("blinds", "%s: rejected, not calibrated", sourceName(src));
        return false;
    }
    if (st.state == BlindState::Error && src == CmdSource::Schedule) return false;
    return send({CmdType::GotoPercent, pct, 0, durationS, src});
}

bool Blinds::toggle(CmdSource src) {
    BlindStatus st = status();
    if (st.state == BlindState::Moving) {
        stop(src);
        return true;
    }
    return st.percent >= 50 ? close(0, src) : open(0, src);
}

void Blinds::stop(CmdSource src) { send({CmdType::Stop, 0, 0, 0, src}); }
void Blinds::jog(int32_t ticks) { send({CmdType::Jog, 0, ticks, 0, CmdSource::Knob}); }
void Blinds::setOpenHere() { send({CmdType::SetOpen, 0, 0, 0, CmdSource::System}); }
void Blinds::setClosedHere() { send({CmdType::SetClosed, 0, 0, 0, CmdSource::System}); }
void Blinds::measureRatio() { send({CmdType::MeasureRatio, 0, 0, 0, CmdSource::System}); }
void Blinds::clearError() { send({CmdType::ClearError, 0, 0, 0, CmdSource::System}); }
void Blinds::resetCalibration() { send({CmdType::ResetCal, 0, 0, 0, CmdSource::System}); }

BlindStatus Blinds::status() {
    BlindStatus s;
    if (!statusMtx) return s;
    xSemaphoreTake(statusMtx, portMAX_DELAY);
    s = published;
    xSemaphoreGive(statusMtx);
    return s;
}

String Blinds::driverReport() { return axis ? axis->driverReport() : String("not initialised"); }

const char* Blinds::stateName(BlindState s) {
    switch (s) {
        case BlindState::Idle: return "idle";
        case BlindState::Moving: return "moving";
        case BlindState::MeasuringRatio: return "measuring";
        case BlindState::Error: return "error";
    }
    return "?";
}

const char* Blinds::errorName(BlindError e) {
    switch (e) {
        case BlindError::None: return "none";
        case BlindError::Stall: return "motor stalled";
        case BlindError::EncoderLost: return "encoder lost";
        case BlindError::NotCalibrated: return "not calibrated";
        case BlindError::RatioFailed: return "ratio measurement failed";
        case BlindError::Estop: return "emergency stop";
        case BlindError::HostTimeout: return "panel link lost";
        case BlindError::Overtemp: return "motor driver too hot";
        case BlindError::DriverFault: return "motor driver fault";
        case BlindError::Undervoltage: return "motor supply low";
        case BlindError::DriverComm: return "motor driver not answering";
        case BlindError::NodeOffline: return "motor node offline";
        case BlindError::NodeIncompatible: return "motor node firmware mismatch";
    }
    return "?";
}

const char* Blinds::sourceName(CmdSource s) {
    switch (s) {
        case CmdSource::Knob: return "knob";
        case CmdSource::Web: return "web";
        case CmdSource::Schedule: return "schedule";
        case CmdSource::Serial: return "serial";
        case CmdSource::System: return "system";
    }
    return "?";
}
