#pragma once
// Pin assignment of the motor node (hardware/doc/pinmap.md). The NUCLEO-G0B1RE
// build uses the same pins: wire a TMC2209 module, an AS5600 and a CAN
// transceiver to them (see README.md).
#include <Arduino.h>

namespace pins {

constexpr uint32_t TMC_UART = PA2;   // USART2_TX, single-wire half-duplex (AF1)
constexpr uint32_t STEP = PA6;       // TIM3_CH1 (AF1)
constexpr uint32_t DIR = PA7;
constexpr uint32_t DIAG = PB0;
constexpr uint32_t EN_N = PB1;       // TMC2209 ENN, 10 k pull-up: driver off in reset
constexpr uint32_t VM_SENSE = PA0;   // ADC1_IN0, VM / 11
constexpr uint32_t NTC = PA1;        // ADC1_IN1
constexpr uint32_t ENC_OUT = PA3;    // AS5600 OUT (unused, input)
constexpr uint32_t INDEX = PA5;      // TMC2209 INDEX (unused, input)
constexpr uint32_t ENC_DIR = PB5;    // AS5600 DIR: low = counting clockwise seen from the magnet
constexpr uint32_t I2C_SCL = PB6;    // I2C1, 1 MHz Fast-mode Plus
constexpr uint32_t I2C_SDA = PB7;
constexpr uint32_t CAN_RX = PB8;     // FDCAN1 (AF3)
constexpr uint32_t CAN_TX = PB9;
constexpr uint32_t CAN_S = PB3;      // transceiver standby, 10 k pull-up: low = normal mode
constexpr uint32_t ID0 = PC13;       // solder jumpers to GND, internal pull-ups
constexpr uint32_t ID1 = PC14;
constexpr uint32_t LED_STATUS = PC6; // green, active high
constexpr uint32_t LED_FAULT = PC7;  // red, active high
constexpr uint32_t DBG_TX = PA9;     // USART1 test pads (bring-up console)
constexpr uint32_t DBG_RX = PA10;

constexpr uint8_t VM_ADC_CHANNEL = 0;
constexpr uint8_t NTC_ADC_CHANNEL = 1;

}  // namespace pins
