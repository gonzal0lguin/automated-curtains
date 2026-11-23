#pragma once
// Stepper + AS5600 on the panel, closed loop on the ESP32 (panel rev A).
// SimAxis is the same loop on the simulated motor and encoder.
#include "motor_axis.h"

class StepperDriver;
class MagneticEncoder;
class SimStepper;

class LocalAxis : public MotorAxis {
public:
    LocalAxis();  // FastStepper + AS5600 on the pins in config.h
    bool begin() override;
    void poll() override;
    void update() override;
    void moveTo(int32_t ticks, uint16_t durationS) override;
    void jog(int32_t deltaTicks) override;
    void stop() override;
    void measureRatio() override;
    void clearError() override;
    void positionMarked() override;
    AxisStatus status() override;
    String driverReport() override;
    const char* name() const override { return _sim ? "simulated" : "local"; }

protected:
    LocalAxis(StepperDriver* motor, MagneticEncoder* enc, SimStepper* sim);

private:
    StepperDriver* _motor;
    MagneticEncoder* _enc;
    SimStepper* _sim;
};

class SimAxis : public LocalAxis {
public:
    SimAxis();

private:
    explicit SimAxis(SimStepper* motor);
};
