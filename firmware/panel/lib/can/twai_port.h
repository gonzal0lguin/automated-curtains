#pragma once
// ESP32 TWAI (CAN controller) as a frame port for the motor node protocol:
// classic CAN, 11-bit ids, mcan::BITRATE (500 kbit/s), accept all frames.
// Bus-off is recovered automatically from poll().
#include <Arduino.h>
#include <motor_can_protocol.h>

struct CanStats {
    uint32_t txOk = 0, txFailed = 0, rxOk = 0;
    uint32_t rxMissed = 0;   // RX queue or controller FIFO overrun
    uint32_t busErrors = 0;
    uint32_t busOffCount = 0;
    uint8_t tec = 0, rec = 0;
    const char* state = "stopped";  // stopped, running, bus-off, recovering
};

class TwaiPort {
public:
    enum class Mode : uint8_t {
        Normal,
        SelfTest,    // no ACK needed: a lone controller receives its own frames
        ListenOnly,  // never drives the bus
    };
    // silentPin: transceiver S/STB pin (high = silent), driven low while the
    // port runs (high in ListenOnly and after end()); -1 = not wired.
    bool begin(int txPin, int rxPin, Mode mode = Mode::Normal, int silentPin = -1);
    void end();
    bool running() const { return _installed; }
    // selfReceive: the controller also receives the frame (self-test).
    bool send(const mcan::Frame& f, uint32_t timeoutMs = 0, bool selfReceive = false);
    bool receive(mcan::Frame& f, uint32_t timeoutMs = 0);
    void poll();  // alerts, bus-off recovery; call every few ms
    CanStats stats();

private:
    bool _installed = false;
    int _silentPin = -1;
    bool _recovering = false;
    uint32_t _txOk = 0, _txFailed = 0, _rxOk = 0, _busOff = 0;
};
