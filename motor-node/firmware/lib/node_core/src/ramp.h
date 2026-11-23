#pragma once
// Trapezoidal step-rate planner. update() runs at the control rate (1 kHz)
// and sets the step rate; the step generator does the rest. Retargeting
// while moving blends from the current velocity. Units: microsteps.
#include <stdint.h>

namespace node {

class Ramp {
public:
    // Move to an absolute step position.
    void moveTo(int32_t target, float vmax, float accel);
    // Run at a signed velocity until stop() or another command.
    void runAt(float velocity, float accel);
    // Decelerate to a stop at the current acceleration.
    void stop();
    // Stop at once (no deceleration).
    void halt();

    // One planner step. pos is the generator's current position.
    void update(float dt, int32_t pos);

    bool running() const { return mode_ != Mode::Idle; }
    float velocity() const { return v_; }
    int32_t target() const { return target_; }
    bool positionMode() const { return mode_ == Mode::Position; }
    // The generator must stop exactly at stopAt() while stopAtEnabled().
    bool stopAtEnabled() const { return stopAtOn_; }
    int32_t stopAt() const { return target_; }

    // Lowest speed used toward a target: from it the motor stops within one step.
    static float minSpeed(float accel, float vmax);

private:
    enum class Mode : uint8_t { Idle, Position, Velocity };
    Mode mode_ = Mode::Idle;
    float v_ = 0, vmax_ = 1, a_ = 1, vTarget_ = 0;
    int32_t target_ = 0;
    bool stopAtOn_ = false;
};

}  // namespace node
