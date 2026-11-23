#pragma once
// STM32G0B1 implementations of the node interfaces (lib/node_core/src/hal.h).
#include <Arduino.h>

#include "hal.h"

namespace stm32 {

// Early boot: jump to the ROM bootloader if the previous run asked for it.
// Called from a constructor that runs before main(), with the reset clock.
void checkBootloaderRequest();
// GPIO defaults, ADC, IWDG (started by startWatchdog()).
void boardInit();
void startWatchdog();
bool hseRunning();  // false: running from HSI (CAN timing only within ~1 %)

class Clock : public node::Clock {
public:
    uint32_t millis() override { return ::millis(); }
    uint32_t micros() override { return ::micros(); }
};

// FDCAN1, classic CAN at 500 kbit/s, RX by interrupt into a ring buffer.
class Bus : public node::Bus {
public:
    bool begin(uint8_t nodeId) override;
    bool send(const mcan::Frame& f) override;
    bool receive(mcan::Frame& f) override;
    node::BusStats stats() override;
    void poll() override;  // bus-off recovery
};

// TIM3 CH1 step pulses, update interrupt counts steps (see stm32_hal.cpp).
class Stepper : public node::Stepper {
public:
    void begin();
    void setRate(float stepsPerSecond) override;
    void setStopAt(bool enabled, int32_t position) override;
    int32_t position() override;
    void setPosition(int32_t position) override;
    void enableCoils(bool on) override;
};

// USART2 single-wire half-duplex, polled.
class TmcUart : public node::SerialPort {
public:
    void begin();
    void write(const uint8_t* data, size_t len) override;
    size_t read(uint8_t* data, size_t len, uint32_t timeoutMs) override;
    void discardInput() override;
private:
    bool rxByte(uint8_t& b);
    uint8_t buf_[32];
    uint8_t head_ = 0, count_ = 0;
};

// AS5600 on I2C1 (Wire), 1 MHz.
class Encoder : public node::EncoderPort {
public:
    bool begin() override;
    bool readRawAngle(uint16_t& raw) override;
    bool readDiag(node::EncoderDiag& d) override;
private:
    bool readRegs(uint8_t reg, uint8_t* d, uint8_t n);
};

// The last 8 pages of the first 128 KB of flash (0x0801C000..0x0801FFFF).
class Flash : public node::Storage {
public:
    static constexpr uint32_t BASE = 0x0801C000u, PAGE = 2048, PAGES = 8, FIRST_PAGE = 56;
    uint32_t pageSize() override { return PAGE; }
    uint32_t pageCount() override { return PAGES; }
    bool erase(uint32_t page) override;
    bool program(uint32_t page, uint32_t offset, const uint8_t* data, uint32_t len) override;
    void read(uint32_t page, uint32_t offset, uint8_t* data, uint32_t len) override;
};

class Board : public node::Board {
public:
    uint16_t readVmAdc() override;
    uint16_t readNtcAdc() override;
    bool diagPin() override;
    uint8_t idJumpers() override;
    void setLeds(bool status, bool fault) override;
    void kickWatchdog() override;
    void reboot(bool bootloader) override;
    void uid(uint32_t w[3]) override;
};

}  // namespace stm32
