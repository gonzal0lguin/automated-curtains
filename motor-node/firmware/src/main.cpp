// Motor node firmware entry point: wires the STM32 drivers to the node core
// and runs the text console on USB CDC and on the USART1 test pads.
#include <Arduino.h>

#include "board_pins.h"
#include "console.h"
#include "node.h"
#include "stm32_hal.h"

namespace {

stm32::Clock clock_;
stm32::Bus bus;
stm32::Stepper stepper;
stm32::TmcUart tmcUart;
stm32::Encoder encoder;
stm32::Flash flash;
stm32::Board board;
const node::Hal hal{clock_, bus, stepper, tmcUart, encoder, flash, board};
node::Node motorNode(hal);

Uart dbg(digitalPinToPinName(pins::DBG_RX), digitalPinToPinName(pins::DBG_TX));

// Console output is queued and drained as the ports accept it, so a long
// listing never blocks the control loop.
class Ring {
public:
    void put(const char* s) {
        for (; *s; s++) {
            if (count_ == sizeof(buf_)) return;  // full: drop the rest
            buf_[(head_ + count_++) % sizeof(buf_)] = *s;
        }
    }
    template <class Port>
    void drain(Port& p) {
        int room = p.availableForWrite();
        while (count_ && room-- > 0) {
            p.write((uint8_t)buf_[head_]);
            head_ = (uint16_t)((head_ + 1) % sizeof(buf_));
            count_--;
        }
    }
private:
    char buf_[4096];
    uint16_t head_ = 0, count_ = 0;
};

class ConsoleOutput : public node::Output {
public:
    void write(const char* s) override {
        usb.put(s);
        uart.put(s);
    }
    Ring usb, uart;
};

ConsoleOutput out;
node::Console console(motorNode, out);

}  // namespace

void setup() {
    stm32::boardInit();
    stepper.begin();
    tmcUart.begin();
    SerialUSB.begin();
    dbg.begin(115200);
    motorNode.begin();
    stm32::startWatchdog();
    out.write("\r\nmotor node ready (help for commands)\r\n");
    if (!stm32::hseRunning()) out.write("warning: HSE not running, clock from HSI\r\n");
}

void loop() {
    motorNode.poll();
    while (SerialUSB.available() > 0) console.feed((char)SerialUSB.read());
    while (dbg.available() > 0) console.feed((char)dbg.read());
    if (SerialUSB) out.usb.drain(SerialUSB);
    out.uart.drain(dbg);
}

// newlib's stdout hook (nothing here prints through stdio; the core's weak
// version sits in an archive the linker doesn't search again).
extern "C" int _write(int, char*, int len) { return len; }
