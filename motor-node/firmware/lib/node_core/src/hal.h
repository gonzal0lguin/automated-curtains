#pragma once
// Hardware interfaces of the motor node. The core (node.cpp and friends)
// only talks to these; src/ implements them on the STM32G0B1, test/sim/
// implements them as a simulated motor, encoder, driver and bus.
#include <stddef.h>
#include <stdint.h>

#include "motor_can_protocol.h"

namespace node {

// Monotonic time. Both counters wrap; users only ever subtract.
class Clock {
public:
    virtual ~Clock() {}
    virtual uint32_t millis() = 0;
    virtual uint32_t micros() = 0;
};

struct BusStats {
    uint8_t tec = 0, rec = 0;
    bool errorPassive = false;
    bool busOffSeen = false;  // latched since boot
    bool rxOverflow = false;  // latched since boot
};

// CAN controller, classic CAN 2.0A at mcan::BITRATE. begin() sets the
// acceptance filter to the node's address plus broadcast.
class Bus {
public:
    virtual ~Bus() {}
    virtual bool begin(uint8_t nodeId) = 0;
    virtual bool send(const mcan::Frame& f) = 0;  // false if the TX queue is full
    virtual bool receive(mcan::Frame& f) = 0;     // false if nothing is pending
    virtual BusStats stats() = 0;
    virtual void poll() {}                        // bus-off recovery and similar housekeeping
};

// STEP/DIR pulse generator (a timer and its interrupt on hardware).
// Positions are in microsteps.
class Stepper {
public:
    virtual ~Stepper() {}
    // Signed step rate in steps/s, 0 = no pulses. Takes effect within one step period.
    virtual void setRate(float stepsPerSecond) = 0;
    // While enabled, no step is emitted when the position equals `position`:
    // a move toward it stops exactly there.
    virtual void setStopAt(bool enabled, int32_t position) = 0;
    virtual int32_t position() = 0;
    virtual void setPosition(int32_t position) = 0;
    virtual void enableCoils(bool on) = 0;  // TMC2209 ENN (active low on the board)
};

// Half-duplex UART to the TMC2209 (115200 8N1, one wire).
class SerialPort {
public:
    virtual ~SerialPort() {}
    virtual void write(const uint8_t* data, size_t len) = 0;
    // Reads up to len bytes, waiting at most timeoutMs for each byte. Returns the count read.
    virtual size_t read(uint8_t* data, size_t len, uint32_t timeoutMs) = 0;
    virtual void discardInput() = 0;
};

// AS5600 registers needed by the node.
struct EncoderDiag {
    uint8_t status = 0;     // STATUS register: MH bit 3, ML bit 4, MD bit 5
    uint8_t agc = 0;
    uint16_t magnitude = 0;
};
class EncoderPort {
public:
    virtual ~EncoderPort() {}
    virtual bool begin() = 0;
    virtual bool readRawAngle(uint16_t& raw) = 0;  // RAW ANGLE, 0..4095
    virtual bool readDiag(EncoderDiag& d) = 0;
};

// Flash pages reserved for data. Programming is in 8-byte units at 8-byte
// aligned offsets into erased (0xFF) memory, like the STM32G0 double words.
class Storage {
public:
    virtual ~Storage() {}
    virtual uint32_t pageSize() = 0;
    virtual uint32_t pageCount() = 0;
    virtual bool erase(uint32_t page) = 0;
    virtual bool program(uint32_t page, uint32_t offset, const uint8_t* data, uint32_t len) = 0;
    virtual void read(uint32_t page, uint32_t offset, uint8_t* data, uint32_t len) = 0;
};

// Everything else on the board.
class Board {
public:
    virtual ~Board() {}
    virtual uint16_t readVmAdc() = 0;   // 12-bit, VM through the 100k/10k divider
    virtual uint16_t readNtcAdc() = 0;  // 12-bit, 10k pull-up to 3V3, NTC to GND
    virtual bool diagPin() = 0;         // TMC2209 DIAG
    virtual uint8_t idJumpers() = 0;    // ID0/ID1 solder jumpers, bit set = closed
    virtual void setLeds(bool status, bool fault) = 0;
    virtual void kickWatchdog() = 0;
    virtual void reboot(bool bootloader) = 0;
    virtual void uid(uint32_t w[3]) = 0;
};

struct Hal {
    Clock& clock;
    Bus& bus;
    Stepper& stepper;
    SerialPort& tmcUart;
    EncoderPort& encoder;
    Storage& storage;
    Board& board;
};

}  // namespace node
