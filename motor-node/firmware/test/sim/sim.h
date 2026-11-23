#pragma once
// Simulated motor node world for the native tests: time, a step generator
// that integrates steps in 50 us sub-steps and honours stopAt, a shaft that
// follows the motor (steps_per_tick, optional inversion, end stops, forced
// stall, no motion with the coils off), an AS5600, a TMC2209 register file
// behind a one-wire UART (echo, CRC, IFCNT), flash with real programming
// rules (8-byte units into erased memory only), a CAN bus and the board.
#include <math.h>
#include <stdint.h>
#include <string.h>

#include <deque>
#include <memory>
#include <vector>

#include "hal.h"
#include "node.h"
#include "tmc2209.h"

namespace sim {

using node::BusStats;
using node::EncoderDiag;

struct World {
    uint64_t us = 0;
    // step generator
    int32_t steps = 0;
    double rate = 0, phase = 0;
    bool stopAtOn = false;
    int32_t stopAt = 0;
    bool coils = false;
    // mechanics: shaft ticks per motor step = 1 / spt
    double spt = 0.78125;  // 3200 microsteps per turn, encoder on the motor shaft
    bool invert = false;
    double shaft = 1000.0;
    double minShaft = -1e12, maxShaft = 1e12;
    bool stalled = false;
    // encoder
    bool encFail = false;
    uint8_t magnetStatus = 0x20;  // MD
    // supply and temperature
    double vmMv = 12000, tempC = 25;
    // TMC2209
    bool tmcDead = false, tmcEcho = true, tmcWasPowered = false;
    uint32_t regs[128] = {0};
    uint8_t ifcnt = 0;
    std::deque<uint8_t> uartRx;
    uint32_t drvStatusExtra = 0;
    // board
    uint8_t jumpers = 0;
    bool green = false, red = false;
    int reboots = 0;
    bool bootloader = false;
    // bus
    std::deque<mcan::Frame> toNode, fromNode;
    // flash
    static constexpr uint32_t PAGE = 2048, PAGES = 8;
    std::vector<uint8_t> flash = std::vector<uint8_t>(PAGE * PAGES, 0xFF);
    int erases = 0, programs = 0;
    int programBudget = -1;  // >= 0: programs left before a "power cut"

    bool tmcPowered() const { return vmMv > 5500 && !tmcDead; }

    uint16_t rawAngle() const {
        int64_t t = (int64_t)floor(shaft);
        return (uint16_t)(((t % 4096) + 4096) % 4096);
    }

    void tmcReset() {
        memset(regs, 0, sizeof(regs));
        regs[node::tmc::GSTAT] = 1;  // reset flag
        regs[node::tmc::IOIN] = (uint32_t)node::tmc::VERSION << 24;
        ifcnt = 0;
    }

    void step(double dt) {
        us += (uint64_t)llround(dt * 1e6);
        bool p = tmcPowered();
        if (p && !tmcWasPowered) tmcReset();
        tmcWasPowered = p;
        phase += fabs(rate) * dt;
        while (phase >= 1.0) {
            if (stopAtOn && steps == stopAt) {
                phase = 0;
                break;
            }
            int d = rate > 0 ? 1 : -1;
            steps += d;
            phase -= 1.0;
            if (coils && p && !stalled) {
                double ns = shaft + d / spt * (invert ? -1 : 1);
                if (ns >= minShaft && ns <= maxShaft) shaft = ns;
            }
        }
    }
};

class Clock : public node::Clock {
public:
    explicit Clock(World& w) : w_(w) {}
    uint32_t millis() override { return (uint32_t)(w_.us / 1000); }
    uint32_t micros() override { return (uint32_t)w_.us; }
private:
    World& w_;
};

class Bus : public node::Bus {
public:
    explicit Bus(World& w) : w_(w) {}
    bool begin(uint8_t id) override { nodeId = id; return true; }
    bool send(const mcan::Frame& f) override { w_.fromNode.push_back(f); return true; }
    bool receive(mcan::Frame& f) override {
        if (w_.toNode.empty()) return false;
        f = w_.toNode.front();
        w_.toNode.pop_front();
        return true;
    }
    BusStats stats() override { return BusStats(); }
    uint8_t nodeId = 0;
private:
    World& w_;
};

class Stepper : public node::Stepper {
public:
    explicit Stepper(World& w) : w_(w) {}
    void setRate(float r) override { w_.rate = r; }
    void setStopAt(bool on, int32_t p) override { w_.stopAtOn = on; w_.stopAt = p; }
    int32_t position() override { return w_.steps; }
    void setPosition(int32_t p) override { w_.steps = p; }
    void enableCoils(bool on) override { w_.coils = on; }
private:
    World& w_;
};

// TMC2209 datagrams (datasheet 4.1): write 05 addr reg|80 d3 d2 d1 d0 crc,
// read request 05 addr reg crc, reply 05 FF reg d3..d0 crc.
class TmcUart : public node::SerialPort {
public:
    explicit TmcUart(World& w) : w_(w) {}
    void write(const uint8_t* d, size_t len) override {
        if (w_.tmcEcho)
            for (size_t i = 0; i < len; i++) w_.uartRx.push_back(d[i]);
        if (!w_.tmcPowered() || len < 4 || d[0] != 0x05 || d[1] != 0) return;
        if (node::tmc::crc8(d, (uint8_t)(len - 1)) != d[len - 1]) return;
        uint8_t reg = d[2] & 0x7F;
        if (len == 8 && (d[2] & 0x80)) {
            uint32_t v = (uint32_t)d[3] << 24 | (uint32_t)d[4] << 16 | (uint32_t)d[5] << 8 | d[6];
            if (reg == node::tmc::GSTAT) w_.regs[reg] &= ~v;  // write 1 to clear
            else w_.regs[reg] = v;
            w_.ifcnt++;
        } else if (len == 4) {
            uint32_t v = w_.regs[reg];
            if (reg == node::tmc::IFCNT) v = w_.ifcnt;
            if (reg == node::tmc::DRV_STATUS) v |= w_.drvStatusExtra;
            uint8_t r[8] = {0x05, 0xFF, reg, (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v, 0};
            r[7] = node::tmc::crc8(r, 7);
            for (uint8_t b : r) w_.uartRx.push_back(b);
        }
    }
    size_t read(uint8_t* d, size_t len, uint32_t) override {
        size_t n = 0;
        while (n < len && !w_.uartRx.empty()) {
            d[n++] = w_.uartRx.front();
            w_.uartRx.pop_front();
        }
        return n;
    }
    void discardInput() override { w_.uartRx.clear(); }
private:
    World& w_;
};

class Encoder : public node::EncoderPort {
public:
    explicit Encoder(World& w) : w_(w) {}
    bool begin() override { return !w_.encFail; }
    bool readRawAngle(uint16_t& raw) override {
        if (w_.encFail) return false;
        raw = w_.rawAngle();
        return true;
    }
    bool readDiag(EncoderDiag& d) override {
        if (w_.encFail) return false;
        d.status = w_.magnetStatus;
        d.agc = 128;
        d.magnitude = 2000;
        return true;
    }
private:
    World& w_;
};

class Flash : public node::Storage {
public:
    explicit Flash(World& w) : w_(w) {}
    uint32_t pageSize() override { return World::PAGE; }
    uint32_t pageCount() override { return World::PAGES; }
    bool erase(uint32_t page) override {
        if (page >= World::PAGES) return false;
        if (w_.programBudget == 0) return false;
        memset(&w_.flash[page * World::PAGE], 0xFF, World::PAGE);
        w_.erases++;
        return true;
    }
    bool program(uint32_t page, uint32_t off, const uint8_t* d, uint32_t len) override {
        if (page >= World::PAGES || off % 8 || len % 8 || off + len > World::PAGE) return false;
        if (w_.programBudget == 0) return false;
        if (w_.programBudget > 0) w_.programBudget--;
        uint8_t* p = &w_.flash[page * World::PAGE + off];
        for (uint32_t i = 0; i < len; i++)
            if (p[i] != 0xFF) return false;  // STM32G0: only erased double words can be programmed
        memcpy(p, d, len);
        w_.programs++;
        return true;
    }
    void read(uint32_t page, uint32_t off, uint8_t* d, uint32_t len) override {
        memcpy(d, &w_.flash[page * World::PAGE + off], len);
    }
private:
    World& w_;
};

class Board : public node::Board {
public:
    explicit Board(World& w) : w_(w) {}
    uint16_t readVmAdc() override {
        double a = w_.vmMv * 4095.0 / (3300.0 * 11.0);
        return (uint16_t)(a > 4095 ? 4095 : (a < 0 ? 0 : lround(a)));
    }
    uint16_t readNtcAdc() override {
        double r = 10000.0 * exp(3380.0 * (1.0 / (w_.tempC + 273.15) - 1.0 / 298.15));
        return (uint16_t)lround(4095.0 * r / (r + 10000.0));
    }
    bool diagPin() override { return false; }
    uint8_t idJumpers() override { return w_.jumpers; }
    void setLeds(bool g, bool r) override { w_.green = g; w_.red = r; }
    void kickWatchdog() override {}
    void reboot(bool bl) override { w_.reboots++; w_.bootloader = bl; }
    void uid(uint32_t w[3]) override { w[0] = 0x11223344; w[1] = 0x55667788; w[2] = 0x99AABBCC; }
private:
    World& w_;
};

// A world plus a node that can be rebooted (a new Node over the same world).
struct Rig {
    World w;
    Clock clock{w};
    Bus bus{w};
    Stepper stepper{w};
    TmcUart uart{w};
    Encoder encoder{w};
    Flash flash{w};
    Board board{w};
    node::Hal hal{clock, bus, stepper, uart, encoder, flash, board};
    std::unique_ptr<node::Node> n;
    bool hostAlive = true;  // send HostHeartbeat every 250 ms during run()
    uint16_t hbSeq = 0;
    uint64_t lastHbUs = 0;

    Rig() { boot(); }

    void boot() {
        w.steps = 0;  // the step counter restarts with the MCU
        w.rate = 0;
        w.coils = false;
        n.reset(new node::Node(hal));
        n->begin();
    }

    // Advance simulated time, polling the node every 250 us.
    void run(uint32_t ms) {
        for (uint32_t i = 0; i < ms * 20; i++) {
            w.step(50e-6);
            if (hostAlive && w.us - lastHbUs >= 250000) {
                lastHbUs = w.us;
                w.toNode.push_back(mcan::encodeHostHeartbeat(hbSeq++));
            }
            if (i % 5 == 4) n->poll();
        }
    }

    // Run until the node is at rest (not Moving/Velocity/Calibrating) or timeout.
    bool settle(uint32_t timeoutMs = 20000) {
        for (uint32_t t = 0; t < timeoutMs; t += 10) {
            run(10);
            mcan::State s = n->state();
            if (s != mcan::State::Moving && s != mcan::State::Velocity && s != mcan::State::Calibrating) return true;
        }
        return false;
    }

    mcan::CmdResult cmd(const mcan::Frame& f) { return n->handleFrame(f, node::Node::Source::Bus); }

    mcan::ParamStatus setParam(mcan::Param p, uint32_t raw) {
        return n->paramWrite((uint16_t)p, raw).status;
    }
    mcan::ParamStatus setParamF(mcan::Param p, float v) {
        uint32_t raw;
        memcpy(&raw, &v, 4);
        return setParam(p, raw);
    }

    // Armed, ratio known, at rest: ready for moves.
    void ready() {
        run(300);
        setParamF(mcan::Param::StepsPerTick, (float)w.spt);
        cmd(mcan::encodeSetArmed(1, true));
        run(50);
    }

    // Last frame of a command sent by the node, or nullptr.
    const mcan::Frame* last(mcan::Cmd c) const {
        for (auto it = w.fromNode.rbegin(); it != w.fromNode.rend(); ++it)
            if (mcan::idCmd(it->id) == c) return &*it;
        return nullptr;
    }
    int count(mcan::Cmd c) const {
        int k = 0;
        for (const auto& f : w.fromNode) k += mcan::idCmd(f.id) == c;
        return k;
    }
};

}  // namespace sim
