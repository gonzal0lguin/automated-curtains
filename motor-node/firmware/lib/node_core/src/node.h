#pragma once
// The motor node: protocol handling, state machine, closed-loop supervision,
// telemetry and persistence (PROTOCOL.md "Behaviour"). Hardware comes in
// through Hal, so the same code runs on the STM32 and in the PC simulation.
//
// Units: the protocol speaks encoder ticks; the step generator and the ramp
// speak microsteps. steps_per_tick converts, around an anchor taken when a
// move starts from rest, so retargets during a move stay consistent.
#include <stdint.h>

#include "encoder_tracker.h"
#include "flash_log.h"
#include "hal.h"
#include "motor_can_protocol.h"
#include "params.h"
#include "ramp.h"
#include "tmc2209.h"

namespace node {

constexpr uint8_t FW_MAJOR = 0, FW_MINOR = 1, FW_PATCH = 0;
constexpr float MAX_STEP_RATE = 100000.0f;  // steps/s, the step generator's limit
constexpr float TMC_RSENSE = 0.11f;
constexpr uint8_t TMC_ADDRESS = 0;
constexpr uint32_t CONTROL_PERIOD_US = 1000;

// Flash layout inside Storage: two pages of parameters, the rest positions.
constexpr uint32_t PARAM_PAGES = 2;
constexpr uint16_t LOG_PARAMS = 1, LOG_POSITION = 2;

class Node {
public:
    enum class Source : uint8_t { Bus, Console };

    explicit Node(const Hal& hal);

    void begin();
    void poll();  // call as often as possible; runs the 1 kHz control step

    // Handles a host command. Bus frames not addressed to this node are
    // ignored (returns Ok without a reply). Bus commands get their Status or
    // ParamValue reply on the bus; console commands get none.
    mcan::CmdResult handleFrame(const mcan::Frame& f, Source src);

    // Parameter access shared by ParamRead/ParamWrite and the console.
    mcan::ParamValueMsg paramRead(uint16_t id) const;
    mcan::ParamValueMsg paramWrite(uint16_t id, uint32_t raw);
    bool saveParams();

    // Introspection (console, tests).
    mcan::StatusMsg status() const;
    mcan::State state() const { return state_; }
    mcan::Error error() const { return error_; }
    int32_t position() const { return tracker_.position(); }
    int32_t target() const { return targetTicks_; }
    int32_t stepPosition() const { return hal_.stepper.position(); }
    uint8_t nodeId() const { return nodeId_; }
    const Params& params() const { return p_; }
    uint32_t vmMv() const { return (uint32_t)vmFilt_; }
    int16_t tempDeciC() const { return tempDeciC_; }
    bool vmOk() const { return vmOk_; }
    bool driverOk() const { return driverOk_; }
    bool encoderOk() const { return encoderOk_; }
    bool magnetOk() const { return magnetOk_; }
    bool coilsOn() const { return coilsOn_; }
    const DriverStatus& driverStatus() const { return drv_; }
    const EncoderDiag& encoderDiag() const { return encDiag_; }
    uint16_t i2cErrors() const { return i2cErrors_; }
    uint32_t positionSaves() const { return posSaves_; }
    bool rebootPending() const { return rebootAt_ != 0; }

private:
    enum class Phase : uint8_t { None, Ramp, Settle, Stopping };
    enum class Cal : uint8_t { None, Out, SettleOut, Back, SettleBack, Abort };

    // command handlers
    mcan::CmdResult dispatch(const mcan::Frame& f, Source src, bool& reply);
    mcan::CmdResult motionAllowed(Source src);
    mcan::CmdResult cmdMove(mcan::Cmd cmd, const mcan::MoveArgs& a, Source src);
    mcan::CmdResult cmdMoveVel(const mcan::VelArgs& a, Source src);
    mcan::CmdResult cmdStop();
    void cmdEstop();
    mcan::CmdResult cmdSetArmed(uint8_t v);
    mcan::CmdResult cmdSetPosition(int32_t p);
    mcan::CmdResult cmdClearError();
    mcan::CmdResult cmdAction(const mcan::Frame& f, Source src);

    // motion
    bool moving() const;
    float toSteps(uint32_t ticks, uint32_t fallback, float cap) const;
    int32_t stepsFor(int32_t ticks) const;
    float expectedTicks(int32_t steps) const;
    void reanchor();
    void startPositionMove(int32_t ticks, float vmax, float accel, Source src);
    void resetWindow(bool clearFails);
    void startMotion(Source src);
    void controlStep(uint32_t nowMs);
    void superviseMove(uint32_t nowMs);
    void calibrationStep(uint32_t nowMs);
    void finishMove();
    void raise(mcan::Error e, bool decelerate);
    void updateCoils();

    // configuration
    bool arm();
    void disarm();
    bool configureDriver();
    DriverConfig driverConfig() const;
    void setEncoderReversed(bool r, bool mirror);
    void applyParamSideEffects(const ParamInfo& info, uint32_t oldRaw);

    // supervision, persistence, telemetry
    void readEncoder();
    void superviseSlow(uint32_t nowMs);
    void savePosition(bool allowErase);
    void persistence(uint32_t nowMs);
    void telemetry(uint32_t nowMs);
    void sendStatus(mcan::Cmd cmd);
    void send(const mcan::Frame& f);
    void leds(uint32_t nowMs);
    uint8_t statusFlags() const;

    const Hal hal_;
    Params p_;
    EncoderTracker tracker_;
    Ramp ramp_;
    Tmc2209 tmc_;
    FlashLog paramLog_, posLog_;

    uint8_t nodeId_ = mcan::NODE_DEFAULT;
    mcan::State state_ = mcan::State::Disarmed;
    mcan::Error error_ = mcan::Error::None;
    mcan::CmdResult lastResult_ = mcan::CmdResult::Ok;
    bool armed_ = false;
    bool coilsOn_ = false, coilsForcedOff_ = false;
    bool protoMismatch_ = false;

    // motion bookkeeping
    Phase phase_ = Phase::None;
    int32_t targetTicks_ = 0;
    float vmaxSteps_ = 0, accelSteps_ = 0;
    int32_t anchorSteps_ = 0, anchorTicks_ = 0;
    uint32_t corrections_ = 0;
    uint32_t settleStart_ = 0;
    uint32_t winStart_ = 0;
    int32_t winSteps_ = 0, winTicks_ = 0;
    uint8_t winFails_ = 0;
    bool motionFromBus_ = false;
    uint32_t lastHostHb_ = 0;

    // calibration
    Cal cal_ = Cal::None;
    uint32_t calT_ = 0;
    int32_t calS0_ = 0, calE0_ = 0, calS1_ = 0, calE1_ = 0;

    // timing
    uint32_t lastControlUs_ = 0;
    uint32_t lastSlowMs_ = 0;

    // sensors
    float vmFilt_ = 0;
    bool vmOk_ = false;
    uint32_t vmRiseAt_ = 0;  // when VM came back (driver reconfigure 100 ms later)
    int16_t tempDeciC_ = 250;
    bool ntcHot_ = false;
    bool driverOk_ = false;
    uint8_t driverFails_ = 0;
    DriverStatus drv_;
    bool encoderOk_ = false, magnetOk_ = false, trackerInit_ = false;
    uint16_t consecI2cErrors_ = 0, i2cErrors_ = 0;
    uint16_t rawAngle_ = 0;
    EncoderDiag encDiag_;

    // persistence
    bool savePending_ = false;
    int32_t lastSavedPos_ = 0;
    uint32_t lastMovingSave_ = 0;
    int32_t stablePos_ = 0;
    uint32_t stableSince_ = 0;
    uint32_t posSaves_ = 0;

    // telemetry
    uint32_t lastFast_ = 0, lastSlowTx_ = 0, lastHb_ = 0;
    mcan::State lastSentState_ = mcan::State::Disarmed;
    mcan::Error lastSentError_ = mcan::Error::None;
    uint32_t uidHash_ = 0;

    uint32_t now_ = 0;
    uint32_t uid_[3] = {0, 0, 0};
    bool armOnBootPending_ = false;
    uint32_t rebootAt_ = 0;
    bool rebootToBootloader_ = false;
};

}  // namespace node
