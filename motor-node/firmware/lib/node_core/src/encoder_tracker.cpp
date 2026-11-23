#include "encoder_tracker.h"

namespace node {

int32_t EncoderTracker::wrapDelta(int32_t d) {
    if (d >= ENCODER_CPR / 2) d -= ENCODER_CPR;
    else if (d < -ENCODER_CPR / 2) d += ENCODER_CPR;
    return d;
}

void EncoderTracker::begin(uint16_t raw) {
    last_ = transform(raw);
    count_ = last_;
    offset_ = 0;
}

void EncoderTracker::update(uint16_t raw) {
    uint16_t r = transform(raw);
    count_ += wrapDelta((int32_t)r - (int32_t)last_);
    last_ = r;
}

void EncoderTracker::restore(int32_t savedCount, int32_t savedOffset) {
    int32_t savedRaw = ((savedCount % ENCODER_CPR) + ENCODER_CPR) % ENCODER_CPR;
    count_ = savedCount + wrapDelta((int32_t)last_ - savedRaw);
    offset_ = savedOffset;
}

void EncoderTracker::setReversed(bool r) {
    if (r == reversed_) return;
    reversed_ = r;
    // raw' = -raw (mod CPR), so count' = -count keeps count' mod CPR == raw'
    last_ = (uint16_t)((ENCODER_CPR - last_) & (ENCODER_CPR - 1));
    count_ = -count_;
    offset_ = -offset_;
}

}  // namespace node
