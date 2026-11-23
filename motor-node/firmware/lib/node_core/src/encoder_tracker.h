#pragma once
// Multi-turn tracking of the AS5600 angle (port of the panel's MagneticEncoder).
//
// count() is the unwrapped raw count, so count() mod 4096 always equals the
// (direction-corrected) raw angle. position() = count() + offset, where the
// offset comes from SetPosition. Keeping the two apart lets restore() re-attach
// a saved position to the current angle after a reboot, as long as the shaft
// moved less than half a turn while the node was off.
#include <stdint.h>

namespace node {

constexpr int32_t ENCODER_CPR = 4096;

class EncoderTracker {
public:
    void begin(uint16_t raw);           // first reading after power-up
    void update(uint16_t raw);          // must run often enough never to miss a half turn
    int32_t position() const { return count_ + offset_; }
    int32_t count() const { return count_; }
    int32_t offset() const { return offset_; }
    uint16_t rawAngle() const { return last_; }  // direction-corrected
    void setPosition(int32_t p) { offset_ = p - count_; }
    void restore(int32_t savedCount, int32_t savedOffset);
    // Flips the counting direction. count and offset are negated, so the
    // position is negated too; callers mirror any stored tick values.
    void setReversed(bool r);
    bool reversed() const { return reversed_; }

    static int32_t wrapDelta(int32_t d);

private:
    uint16_t transform(uint16_t raw) const {
        return reversed_ ? (uint16_t)((ENCODER_CPR - raw) & (ENCODER_CPR - 1)) : (uint16_t)(raw & (ENCODER_CPR - 1));
    }
    int32_t count_ = 0, offset_ = 0;
    uint16_t last_ = 0;
    bool reversed_ = false;
};

}  // namespace node
