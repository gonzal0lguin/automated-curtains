// Host-side check of the protocol header: ids, lengths, round trips.
//   g++ -std=c++11 -Wall -Wextra -Wpedantic -Werror -I../src test_protocol.cpp -o /tmp/t && /tmp/t
#include <assert.h>
#include <stdio.h>

#include "motor_can_protocol.h"

using namespace mcan;

int main() {
    // ids: command in the high bits, ESTOP has the highest priority
    assert(makeId(Cmd::Estop, 62) < makeId(Cmd::Stop, 1));
    assert(makeId(Cmd::NodeHeartbeat, NODE_MAX) <= 0x7FF);
    assert(idCmd(makeId(Cmd::MoveAbs, 5)) == Cmd::MoveAbs);
    assert(idNode(makeId(Cmd::MoveAbs, 5)) == 5);
    assert(makeId(Cmd::Bootloader, 0) == 0x3C0 && makeId(Cmd::Bootloader, 0x3F) == 0x3FF);

    // every defined command uses at most 8 bytes, reserved ones are undefined
    for (int c = 0; c < 32; c++) {
        uint8_t n = payloadLength((Cmd)c);
        assert(n <= 8 || n == 0xFF);
    }
    assert(payloadLength(Cmd::Bootloader) == 0xFF);

    // round trips
    MoveArgs mv;
    mv.ticks = -123456;
    mv.vmax = 4000;
    mv.accel = 9000;
    Frame f = encodeMove(Cmd::Jog, 7, mv);
    assert(lengthOk(f) && idCmd(f.id) == Cmd::Jog && idNode(f.id) == 7);
    MoveArgs mv2 = decodeMove(f);
    assert(mv2.ticks == mv.ticks && mv2.vmax == mv.vmax && mv2.accel == mv.accel);
    assert(f.data[0] == 0xC0 && f.data[1] == 0x1D && f.data[2] == 0xFE && f.data[3] == 0xFF);  // little-endian

    VelArgs va;
    va.velocity = -2500;
    va.accel = 100;
    f = encodeMoveVel(3, va);
    assert(lengthOk(f) && decodeMoveVel(f).velocity == -2500 && decodeMoveVel(f).accel == 100);

    StatusMsg st;
    st.ticks = 40000;
    st.state = State::Moving;
    st.error = Error::None;
    st.flags = SF_ARMED | SF_ENCODER_OK;
    st.lastResult = CmdResult::LimitClamped;
    f = encodeStatus(2, st);
    StatusMsg st2 = decodeStatus(f);
    assert(lengthOk(f) && st2.ticks == 40000 && st2.state == State::Moving && st2.flags == st.flags &&
           st2.lastResult == CmdResult::LimitClamped);
    f = encodeFault(2, st);
    assert(idCmd(f.id) == Cmd::Fault && lengthOk(f) && decodeStatus(f).ticks == 40000);

    MotionMsg mo;
    mo.target = -5;
    mo.velocity = sat16(100000);
    mo.rawAngle = 4095;
    f = encodeMotion(1, mo);
    assert(decodeMotion(f).velocity == 32767 && decodeMotion(f).rawAngle == 4095 && decodeMotion(f).target == -5);

    PowerMsg pw;
    pw.vmMv = 11800;
    pw.tempDeciC = -55;
    pw.tec = 3;
    pw.rec = 4;
    pw.canFlags = CF_BUS_OFF_SEEN;
    f = encodePower(1, pw);
    assert(decodePower(f).vmMv == 11800 && decodePower(f).tempDeciC == -55 && decodePower(f).canFlags == CF_BUS_OFF_SEEN);

    DriverMsg dr;
    dr.microsteps = -77;
    dr.sgResult = 510;
    dr.csActual = 31;
    dr.flags = DF_STEALTH | DF_STANDSTILL;
    f = encodeDriver(1, dr);
    assert(decodeDriver(f).microsteps == -77 && decodeDriver(f).sgResult == 510 && decodeDriver(f).flags == dr.flags);

    EncoderMsg en;
    en.rawAngle = 1234;
    en.magnitude = 2000;
    en.agc = 128;
    en.flags = EF_MAGNET;
    en.i2cErrors = 65535;
    f = encodeEncoder(1, en);
    assert(decodeEncoder(f).rawAngle == 1234 && decodeEncoder(f).i2cErrors == 65535 && decodeEncoder(f).agc == 128);

    // parameters
    f = encodeParamWrite(4, Param::StepsPerTick, 0.390625f);
    assert(lengthOk(f) && getU16(f.data) == (uint16_t)Param::StepsPerTick && getF32(f.data + 4) == 0.390625f);
    f = encodeParamWrite(4, Param::LimitMin, (int32_t)-300);
    assert(getI32(f.data + 4) == -300);
    f = encodeParamWrite(4, Param::StealthChop, true);
    assert(getU32(f.data + 4) == 1);
    f = encodeParamRead(4, Param::RunCurrentMa);
    assert(lengthOk(f) && getU16(f.data) == 0x0010);
    ParamValueMsg pv;
    pv.id = Param::Microsteps;
    pv.status = ParamStatus::OutOfRange;
    pv.raw = 16;
    f = encodeParamValue(4, pv);
    assert(decodeParamValue(f).id == Param::Microsteps && decodeParamValue(f).status == ParamStatus::OutOfRange &&
           decodeParamValue(f).raw == 16);

    // actions: guarded ones carry the key
    f = encodeAction(9, Action::Reboot);
    assert(lengthOk(f) && f.data[0] == (uint8_t)Action::Reboot && getU32(f.data + 4) == ACTION_KEY);
    f = encodeAction(9, Action::MeasureRatio);
    assert(getU32(f.data + 4) == 0);

    // heartbeats
    f = encodeHostHeartbeat(513);
    assert(lengthOk(f) && idNode(f.id) == NODE_BROADCAST && getU16(f.data + 2) == 513 && f.data[0] == PROTOCOL_VERSION);
    NodeHeartbeatMsg hb;
    hb.fwMajor = 1;
    hb.fwMinor = 2;
    hb.fwPatch = 3;
    hb.uidHash = uidHash(0x11223344, 0x55667788, 0x99AABBCC);
    f = encodeNodeHeartbeat(1, hb);
    NodeHeartbeatMsg hb2 = decodeNodeHeartbeat(f);
    assert(hb2.fwMinor == 2 && hb2.uidHash == hb.uidHash && hb2.protocol == PROTOCOL_VERSION);
    assert(uidHash(1, 2, 3) != uidHash(1, 2, 4));

    // other fixed-length frames
    assert(lengthOk(encodeEstop(1)) && lengthOk(encodeStop(1)) && lengthOk(encodeClearError(1)));
    assert(lengthOk(encodeSetArmed(1, true)) && lengthOk(encodeSetPosition(1, 0)));

    printf("protocol v%u: all checks passed\n", PROTOCOL_VERSION);
    return 0;
}
