#include "ramp.h"

#include <math.h>

namespace node {

static float approach(float v, float to, float dv) {
    if (v < to) return v + dv > to ? to : v + dv;
    return v - dv < to ? to : v - dv;
}

float Ramp::minSpeed(float accel, float vmax) {
    float v = sqrtf(2.0f * accel);  // v^2 / 2a = 1 step
    if (v < 1.0f) v = 1.0f;
    return v < vmax ? v : vmax;
}

void Ramp::moveTo(int32_t target, float vmax, float accel) {
    target_ = target;
    vmax_ = vmax > 1.0f ? vmax : 1.0f;
    a_ = accel > 1.0f ? accel : 1.0f;
    mode_ = Mode::Position;
}

void Ramp::runAt(float velocity, float accel) {
    vTarget_ = velocity;
    a_ = accel > 1.0f ? accel : 1.0f;
    mode_ = Mode::Velocity;
    stopAtOn_ = false;
}

void Ramp::stop() {
    if (mode_ == Mode::Idle) return;
    runAt(0, a_);
}

void Ramp::halt() {
    v_ = 0;
    mode_ = Mode::Idle;
    stopAtOn_ = false;
}

void Ramp::update(float dt, int32_t pos) {
    const float dv = a_ * dt;
    if (mode_ == Mode::Idle) return;
    if (mode_ == Mode::Velocity) {
        v_ = approach(v_, vTarget_, dv);
        if (v_ == 0 && vTarget_ == 0) mode_ = Mode::Idle;
        return;
    }

    const float vmin = minSpeed(a_, vmax_);
    const int32_t dist = target_ - pos;
    // Arrived: either slow enough, or the generator was told to stop here.
    if (dist == 0 && (fabsf(v_) <= vmin || stopAtOn_)) {
        v_ = 0;
        mode_ = Mode::Idle;
        stopAtOn_ = false;
        return;
    }
    const float dir = dist > 0 ? 1.0f : (dist < 0 ? -1.0f : 0.0f);
    const float brake = v_ * v_ / (2.0f * a_);
    if (v_ != 0 && (dir == 0 || (v_ > 0) != (dir > 0))) {
        // Moving away from the target (passed it, or retargeted behind):
        // brake to zero, the next updates come back.
        v_ = approach(v_, 0, dv);
    } else if (fabsf((float)dist) - fabsf(v_) * dt <= brake) {
        v_ = approach(v_, 0, dv);
        if (fabsf(v_) < vmin) v_ = dir * vmin;
    } else {
        v_ = approach(v_, dir * vmax_, dv);  // also slows down if above a new, lower vmax
        if (fabsf(v_) < vmin) v_ = dir * vmin;
    }
    // Stop exactly at the target only if the motor can stop there; otherwise
    // let it pass and come back (a retarget to a point too close ahead).
    const bool toward = v_ == 0 || (v_ > 0) == (dir > 0);
    stopAtOn_ = dir != 0 && toward && v_ * v_ / (2.0f * a_) <= fabsf((float)dist) + 1.0f;
}

}  // namespace node
