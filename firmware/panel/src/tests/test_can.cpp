// TEST: CAN (TWAI) port and motor node protocol
//   ./scripts/test.sh can
//
// Loopback (key l, runs at boot): the controller runs in self-test mode (no
// ACK needed) and receives its own frames. Every protocol frame type is sent,
// read back and compared byte for byte, then a burst of 60 frames checks the
// queues. Without a transceiver, jumper CAN TX (GPIO17) to CAN RX (GPIO35);
// with a transceiver its RXD follows TXD, so no jumper is needed.
//
// Bus (key b): normal mode on a real bus with a motor node. Sends the host
// heartbeat every 250 ms and prints every frame received, decoded.
// Serial keys:  l = loopback test   b = bus mode   x = stats
//               p = power-cycle the node (rev B bus VM switch, GPIO26)
//   in bus mode: a = arm node   d = disarm   s = stop   e = estop   c = clear error
//                m = MoveRel +100 ticks   n = MoveRel -100 ticks   r = read StepsPerTick
//                1..9 = talk to node id 1..9 (default 1)
#include <Arduino.h>
#include <motor_can_protocol.h>

#include "config.h"
#include "twai_port.h"

using namespace mcan;

TwaiPort port;
bool busMode = false;
uint8_t node = NODE_DEFAULT;
uint16_t hbSeq = 0;
uint32_t lastHb = 0;

static const char* cmdName(Cmd c) {
    switch (c) {
        case Cmd::Estop: return "Estop";
        case Cmd::Fault: return "Fault";
        case Cmd::Stop: return "Stop";
        case Cmd::MoveAbs: return "MoveAbs";
        case Cmd::MoveRel: return "MoveRel";
        case Cmd::Jog: return "Jog";
        case Cmd::MoveVel: return "MoveVel";
        case Cmd::SetArmed: return "SetArmed";
        case Cmd::SetPosition: return "SetPosition";
        case Cmd::ClearError: return "ClearError";
        case Cmd::Action: return "Action";
        case Cmd::ParamRead: return "ParamRead";
        case Cmd::ParamWrite: return "ParamWrite";
        case Cmd::ParamValue: return "ParamValue";
        case Cmd::Status: return "Status";
        case Cmd::Motion: return "Motion";
        case Cmd::Power: return "Power";
        case Cmd::Driver: return "Driver";
        case Cmd::Encoder: return "Encoder";
        case Cmd::HostHeartbeat: return "HostHeartbeat";
        case Cmd::NodeHeartbeat: return "NodeHeartbeat";
        default: return "?";
    }
}

static const char* stateName(State s) {
    static const char* n[] = {"Disarmed", "Idle", "Moving", "Velocity", "Calibrating", "Error"};
    return (uint8_t)s < 6 ? n[(uint8_t)s] : "?";
}

static void printStats() {
    CanStats s = port.stats();
    Serial.printf("CAN %s  tx ok %lu fail %lu  rx ok %lu missed %lu  bus errors %lu  bus-off %lu  TEC %u REC %u\n",
                  s.state, (unsigned long)s.txOk, (unsigned long)s.txFailed, (unsigned long)s.rxOk,
                  (unsigned long)s.rxMissed, (unsigned long)s.busErrors, (unsigned long)s.busOffCount, s.tec,
                  s.rec);
}

// ---------------------------------------------------------------- loopback

static bool sameFrame(const Frame& a, const Frame& b) {
    return a.id == b.id && a.len == b.len && memcmp(a.data, b.data, a.len) == 0;
}

static bool roundTrip(const Frame& f, const char* what) {
    Frame r;
    bool ok = port.send(f, 20, true) && port.receive(r, 50) && sameFrame(f, r) && lengthOk(r);
    Serial.printf("  %-34s id 0x%03X len %u  %s\n", what, f.id, f.len, ok ? "PASS" : "FAIL");
    return ok;
}

static void loopback() {
    busMode = false;
    Serial.printf("\nLoopback self-test on TX GPIO%d / RX GPIO%d\n", PIN_CAN_TX, PIN_CAN_RX);
    if (!port.begin(PIN_CAN_TX, PIN_CAN_RX, TwaiPort::Mode::SelfTest, PIN_CAN_S)) {
        Serial.println("FAIL: TWAI driver did not start");
        return;
    }
    Frame junk;
    while (port.receive(junk, 0)) {}

    int fail = 0;
    const uint8_t n = 5;
    MoveArgs mv;
    mv.ticks = -123456;
    mv.vmax = 900;
    mv.accel = 3000;
    VelArgs vel;
    vel.velocity = -750;
    vel.accel = 1200;
    StatusMsg st;
    st.ticks = 98765;
    st.state = State::Moving;
    st.error = Error::Stall;
    st.flags = 0x5A;
    st.lastResult = CmdResult::LimitClamped;
    MotionMsg mo;
    mo.target = -42;
    mo.velocity = -321;
    mo.rawAngle = 4095;
    PowerMsg pw;
    pw.vmMv = 12345;
    pw.tempDeciC = -55;
    pw.tec = 7;
    pw.rec = 9;
    pw.canFlags = CF_ERROR_PASSIVE;
    DriverMsg dr;
    dr.microsteps = 0x12345678;
    dr.sgResult = 511;
    dr.csActual = 31;
    dr.flags = 0xA5;
    EncoderMsg en;
    en.rawAngle = 2048;
    en.magnitude = 1500;
    en.agc = 128;
    en.flags = EF_MAGNET | EF_REVERSED;
    en.i2cErrors = 65535;
    NodeHeartbeatMsg hb;
    hb.fwMajor = 1;
    hb.fwMinor = 2;
    hb.fwPatch = 3;
    hb.uidHash = 0xDEADBEEF;
    ParamValueMsg pv;
    pv.id = Param::RunCurrentMa;
    pv.status = ParamStatus::Ok;
    pv.raw = 700;

    fail += !roundTrip(encodeEstop(n), "Estop");
    fail += !roundTrip(encodeFault(n, st), "Fault");
    fail += !roundTrip(encodeStop(n), "Stop (0-byte payload)");
    fail += !roundTrip(encodeMove(Cmd::MoveAbs, n, mv), "MoveAbs");
    fail += !roundTrip(encodeMove(Cmd::MoveRel, n, mv), "MoveRel");
    fail += !roundTrip(encodeMove(Cmd::Jog, n, mv), "Jog");
    fail += !roundTrip(encodeMoveVel(n, vel), "MoveVel");
    fail += !roundTrip(encodeSetArmed(n, true), "SetArmed");
    fail += !roundTrip(encodeSetPosition(n, -1), "SetPosition");
    fail += !roundTrip(encodeClearError(n), "ClearError");
    fail += !roundTrip(encodeAction(n, Action::MeasureRatio), "Action MeasureRatio");
    fail += !roundTrip(encodeParamRead(n, Param::StepsPerTick), "ParamRead");
    fail += !roundTrip(encodeParamWrite(n, Param::RunCurrentMa, (uint32_t)700), "ParamWrite");
    fail += !roundTrip(encodeParamValue(n, pv), "ParamValue");
    fail += !roundTrip(encodeStatus(n, st), "Status");
    fail += !roundTrip(encodeMotion(n, mo), "Motion");
    fail += !roundTrip(encodePower(n, pw), "Power");
    fail += !roundTrip(encodeDriver(n, dr), "Driver");
    fail += !roundTrip(encodeEncoder(n, en), "Encoder");
    fail += !roundTrip(encodeHostHeartbeat(0xBEEF), "HostHeartbeat (broadcast)");
    fail += !roundTrip(encodeNodeHeartbeat(n, hb), "NodeHeartbeat");

    // decoded values survive the trip through the controller
    Frame r;
    bool dec = port.send(encodeStatus(n, st), 20, true) && port.receive(r, 50);
    StatusMsg ds = decodeStatus(r);
    dec = dec && ds.ticks == st.ticks && ds.state == st.state && ds.error == st.error && ds.flags == st.flags &&
          ds.lastResult == st.lastResult && idNode(r.id) == n && idCmd(r.id) == Cmd::Status;
    Serial.printf("  %-34s %s\n", "Status decode after loopback", dec ? "PASS" : "FAIL");
    fail += !dec;

    // burst: queue 60 frames, then read them back in order
    const int BURST = 60;
    int sent = 0, got = 0, order = 0;
    for (int i = 0; i < BURST; i++) {
        MotionMsg m;
        m.target = i;
        if (port.send(encodeMotion(n, m), 50, true)) sent++;
    }
    while (port.receive(r, 50)) {
        if (decodeMotion(r).target == got) order++;
        got++;
    }
    bool burst = sent == BURST && got == BURST && order == BURST;
    Serial.printf("  %-34s sent %d got %d in order %d  %s\n", "Burst of 60", sent, got, order,
                  burst ? "PASS" : "FAIL");
    fail += !burst;

    printStats();
    if (fail)
        Serial.printf("LOOPBACK FAIL (%d). No jumper/transceiver on GPIO%d->GPIO%d?\n", fail, PIN_CAN_TX,
                      PIN_CAN_RX);
    else
        Serial.println("LOOPBACK PASS");
    port.end();
}

// ---------------------------------------------------------------- bus mode

static void printFrame(const Frame& f) {
    Cmd c = idCmd(f.id);
    Serial.printf("%8lu  node %2u  %-13s", (unsigned long)millis(), idNode(f.id), cmdName(c));
    if (!lengthOk(f)) {
        Serial.printf(" bad length %u\n", f.len);
        return;
    }
    switch (c) {
        case Cmd::Status:
        case Cmd::Fault: {
            StatusMsg s = decodeStatus(f);
            Serial.printf(" ticks %ld  %s  error %u  flags 0x%02X  last result %u\n", (long)s.ticks,
                          stateName(s.state), (unsigned)s.error, s.flags, (unsigned)s.lastResult);
            break;
        }
        case Cmd::Motion: {
            MotionMsg m = decodeMotion(f);
            Serial.printf(" target %ld  v %d ticks/s  angle %u\n", (long)m.target, m.velocity, m.rawAngle);
            break;
        }
        case Cmd::Power: {
            PowerMsg p = decodePower(f);
            Serial.printf(" VM %.2f V  %.1f C  TEC %u REC %u  flags 0x%02X\n", p.vmMv / 1000.0f,
                          p.tempDeciC / 10.0f, p.tec, p.rec, p.canFlags);
            break;
        }
        case Cmd::Driver: {
            DriverMsg d = decodeDriver(f);
            Serial.printf(" usteps %ld  SG %u  CS %u  flags 0x%02X\n", (long)d.microsteps, d.sgResult, d.csActual,
                          d.flags);
            break;
        }
        case Cmd::Encoder: {
            EncoderMsg e = decodeEncoder(f);
            Serial.printf(" angle %u  mag %u  agc %u  flags 0x%02X  i2c errors %u\n", e.rawAngle, e.magnitude, e.agc,
                          e.flags, e.i2cErrors);
            break;
        }
        case Cmd::ParamValue: {
            ParamValueMsg p = decodeParamValue(f);
            Serial.printf(" param 0x%04X  status %u  raw %lu (%.4f as float)\n", (unsigned)p.id, (unsigned)p.status,
                          (unsigned long)p.raw, getF32(f.data + 4));
            break;
        }
        case Cmd::NodeHeartbeat: {
            NodeHeartbeatMsg h = decodeNodeHeartbeat(f);
            Serial.printf(" protocol %u%s  fw %u.%u.%u  uid %08lX\n", h.protocol,
                          h.protocol == PROTOCOL_VERSION ? "" : " (MISMATCH)", h.fwMajor, h.fwMinor, h.fwPatch,
                          (unsigned long)h.uidHash);
            break;
        }
        default:
            for (uint8_t i = 0; i < f.len; i++) Serial.printf(" %02X", f.data[i]);
            Serial.println();
    }
}

static void nodePower(bool on) {
    if (PIN_NODE_PWR < 0) return;
    pinMode(PIN_NODE_PWR, OUTPUT);
    digitalWrite(PIN_NODE_PWR, on ? HIGH : LOW);
}

static void powerCycle() {
    if (PIN_NODE_PWR < 0) {
        Serial.println("no node power switch on this board");
        return;
    }
    Serial.println("node power off for 500 ms");
    nodePower(false);
    delay(500);
    nodePower(true);
    Serial.println("node power on");
}

static void startBus() {
    nodePower(true);
    Serial.printf("\nBus mode on TX GPIO%d / RX GPIO%d, %lu bit/s, talking to node %u\n", PIN_CAN_TX, PIN_CAN_RX,
                  (unsigned long)BITRATE, node);
    if (!port.begin(PIN_CAN_TX, PIN_CAN_RX, TwaiPort::Mode::Normal, PIN_CAN_S)) {
        Serial.println("FAIL: TWAI driver did not start");
        return;
    }
    busMode = true;
}

static void sendCmd(const Frame& f) {
    bool ok = port.send(f, 10);
    Serial.printf("-> %s to node %u%s\n", cmdName(idCmd(f.id)), idNode(f.id), ok ? "" : "  (send failed)");
}

void setup() {
    Serial.begin(115200);
    delay(500);
    Serial.println("\n=== CAN test ===  l = loopback  b = bus  x = stats  p = node power cycle");
    loopback();
}

void loop() {
    if (Serial.available()) {
        char k = Serial.read();
        MoveArgs mv;
        switch (k) {
            case 'l': loopback(); break;
            case 'b': startBus(); break;
            case 'x': printStats(); break;
            case 'p': powerCycle(); break;
            default:
                if (!busMode) break;
                if (k >= '1' && k <= '9') {
                    node = k - '0';
                    Serial.printf("node %u\n", node);
                } else if (k == 'a') sendCmd(encodeSetArmed(node, true));
                else if (k == 'd') sendCmd(encodeSetArmed(node, false));
                else if (k == 's') sendCmd(encodeStop(node));
                else if (k == 'e') sendCmd(encodeEstop(node));
                else if (k == 'c') sendCmd(encodeClearError(node));
                else if (k == 'r') sendCmd(encodeParamRead(node, Param::StepsPerTick));
                else if (k == 'm' || k == 'n') {
                    mv.ticks = k == 'm' ? 100 : -100;
                    sendCmd(encodeMove(Cmd::MoveRel, node, mv));
                }
        }
    }
    if (!busMode) return;
    port.poll();
    uint32_t now = millis();
    if (now - lastHb >= 250) {
        lastHb = now;
        port.send(encodeHostHeartbeat(hbSeq++), 0);
    }
    Frame f;
    while (port.receive(f, 0)) printFrame(f);
}
