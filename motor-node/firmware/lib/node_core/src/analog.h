#pragma once
// ADC conversions for the board (hardware/doc/design-notes.md):
// VM through 100k / 10k (1 %) -> VM / 11; NTC 10k B3380 to GND with a 10k
// pull-up to 3V3. ADC reference = 3V3, 12 bit.
#include <math.h>
#include <stdint.h>

namespace node {

constexpr float ADC_VREF_MV = 3300.0f;
constexpr float VM_DIVIDER = 11.0f;
constexpr float NTC_R25 = 10000.0f, NTC_PULLUP = 10000.0f, NTC_BETA = 3380.0f;

inline uint32_t vmMillivolts(uint16_t adc) { return (uint32_t)lroundf(adc * ADC_VREF_MV * VM_DIVIDER / 4095.0f); }

// Board temperature in 0.1 degC; open or shorted NTC give the range ends.
inline int16_t ntcDeciCelsius(uint16_t adc) {
    if (adc >= 4090) return -400;  // open: reads as very cold
    if (adc <= 5) return 1500;     // short: reads as very hot
    float r = NTC_PULLUP * adc / (4095.0f - adc);
    float invT = 1.0f / 298.15f + logf(r / NTC_R25) / NTC_BETA;
    float c = 1.0f / invT - 273.15f;
    if (c < -40.0f) c = -40.0f;
    if (c > 150.0f) c = 150.0f;
    return (int16_t)lroundf(c * 10.0f);
}

}  // namespace node
