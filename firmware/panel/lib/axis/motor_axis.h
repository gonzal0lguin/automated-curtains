#pragma once
// Motor axis: the motor + encoder that the blind controller (lib/blinds)
// drives. Positions are AS5600 encoder ticks (ENCODER_CPR per turn).
//
//   LocalAxis  stepper (STEP/DIR + TMC2209 UART) and AS5600 wired to the
//              panel; the closed loop runs here (panel rev A, breadboard)
//   SimAxis    LocalAxis with the simulated motor and encoder
//   CanAxis    motor node on the CAN bus; the closed loop runs on the node
//              (panel rev B)
//
// Every call comes from the motion task, except driverReport().
#include <Arduino.h>

enum class AxisState : uint8_t { Idle, Moving, MeasuringRatio, Error };

enum class AxisError : uint8_t {
    None,
    Stall,
    EncoderLost,
    NotCalibrated,
    RatioFailed,
    // motor node only
    Estop,
    HostTimeout,
    Overtemp,
    DriverFault,
    Undervoltage,
    DriverComm,
    NodeOffline,
    NodeIncompatible,
};

struct AxisStatus {
    AxisState state = AxisState::Idle;
    AxisError error = AxisError::None;
    int32_t ticks = 0;
    int32_t targetTicks = 0;
    int8_t moveSign = 0;        // tick direction of the running move, 0 when stopped
    bool encoderOk = false;
    bool magnetOk = false;
    bool driverUart = false;    // TMC2209 UART link up
    uint16_t rawAngle = 0;
    int32_t motorSteps = 0;
    uint32_t moveStartMs = 0;
    uint32_t moveEtaMs = 0;
};

class MotorAxis {
public:
    virtual ~MotorAxis() {}
    virtual bool begin() = 0;  // once, before the motion task starts
    // Each motion loop (2 ms): poll() before the queued commands are
    // handled, update() after them.
    virtual void poll() = 0;
    virtual void update() = 0;

    // moveTo clamps the target to the calibrated range. durationS > 0 asks
    // for a slow move that takes about that long.
    virtual void moveTo(int32_t ticks, uint16_t durationS) = 0;
    // Relative to the running jog target, so jogs add up. Ignores the range.
    virtual void jog(int32_t deltaTicks) = 0;
    virtual void stop() = 0;
    virtual void measureRatio() = 0;
    virtual void clearError() = 0;
    // A calibration point was stored at the current position.
    virtual void positionMarked() {}

    virtual AxisStatus status() = 0;
    virtual String driverReport() = 0;
    virtual const char* name() const = 0;
};
