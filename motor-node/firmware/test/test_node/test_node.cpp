// Whole-node behaviour against the simulated world (test/sim/sim.h).
#include <math.h>
#include <unity.h>

#include <string>

#include "console.h"
#include "sim.h"

using namespace mcan;
using sim::Rig;

void setUp() {}
void tearDown() {}

static MoveArgs mv(int32_t t, uint16_t vmax = 0, uint16_t accel = 0) {
    MoveArgs a;
    a.ticks = t;
    a.vmax = vmax;
    a.accel = accel;
    return a;
}
static VelArgs vel(int32_t v, uint16_t accel = 0) {
    VelArgs a;
    a.velocity = v;
    a.accel = accel;
    return a;
}

void test_boot_and_heartbeat() {
    Rig r;
    r.w.jumpers = 2;
    r.w.fromNode.clear();
    r.boot();
    TEST_ASSERT_EQUAL_UINT8(3, r.n->nodeId());
    TEST_ASSERT_EQUAL(State::Disarmed, r.n->state());
    TEST_ASSERT_NOT_NULL(r.last(Cmd::NodeHeartbeat));
    NodeHeartbeatMsg hb = decodeNodeHeartbeat(*r.last(Cmd::NodeHeartbeat));
    TEST_ASSERT_EQUAL_UINT32(uidHash(0x11223344, 0x55667788, 0x99AABBCC), hb.uidHash);
    r.run(3100);
    TEST_ASSERT_INT_WITHIN(1, 4, r.count(Cmd::NodeHeartbeat));
    TEST_ASSERT_TRUE(r.count(Cmd::Power) >= 5);
    TEST_ASSERT_TRUE(r.n->vmOk() && r.n->driverOk() && r.n->encoderOk() && r.n->magnetOk());
    TEST_ASSERT_FALSE(r.w.coils);
    // frames for other nodes are ignored, broadcast is not
    size_t before = r.w.fromNode.size();
    r.cmd(encodeSetArmed(5, true));
    TEST_ASSERT_EQUAL(before, r.w.fromNode.size());
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeSetArmed(NODE_BROADCAST, true)));
    TEST_ASSERT_EQUAL(State::Idle, r.n->state());
}

void test_arm_needs_vm_and_configures_driver() {
    Rig r;
    r.w.vmMv = 5000;
    r.run(300);
    TEST_ASSERT_EQUAL(CmdResult::Busy, r.cmd(encodeSetArmed(1, true)));
    r.w.vmMv = 12000;
    r.run(300);
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeSetArmed(1, true)));
    TEST_ASSERT_EQUAL_HEX32(0x00081506, r.w.regs[node::tmc::IHOLD_IRUN]);
    TEST_ASSERT_EQUAL_HEX32(0x1C0, r.w.regs[node::tmc::GCONF]);
    const Frame* s = r.last(Cmd::Status);
    TEST_ASSERT_EQUAL(CmdResult::Ok, decodeStatus(*s).lastResult);
    TEST_ASSERT_TRUE(decodeStatus(*s).flags & SF_ARMED);
    TEST_ASSERT_EQUAL(CmdResult::NotCalibrated, r.cmd(encodeMove(Cmd::MoveAbs, 1, mv(100))));
}

void test_move_abs_rel() {
    Rig r;
    r.ready();
    int32_t p0 = r.n->position();
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeMove(Cmd::MoveAbs, 1, mv(p0 + 8192))));
    TEST_ASSERT_EQUAL(State::Moving, r.n->state());
    TEST_ASSERT_TRUE(r.w.coils);
    r.run(200);
    TEST_ASSERT_TRUE(decodeMotion(*r.last(Cmd::Motion)).velocity > 0);
    TEST_ASSERT_TRUE(r.settle());
    TEST_ASSERT_EQUAL(State::Idle, r.n->state());
    TEST_ASSERT_INT_WITHIN(8, p0 + 8192, r.n->position());
    TEST_ASSERT_FALSE(r.w.coils);  // hold_when_idle off
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeMove(Cmd::MoveRel, 1, mv(-3000, 2000, 4000))));
    TEST_ASSERT_TRUE(r.settle());
    TEST_ASSERT_INT_WITHIN(8, p0 + 5192, r.n->position());
    r.run(100);
    TEST_ASSERT_TRUE(r.n->positionSaves() >= 2);
}

void test_jog_accumulates_and_retarget() {
    Rig r;
    r.ready();
    int32_t p0 = r.n->position();
    r.cmd(encodeMove(Cmd::Jog, 1, mv(2000)));
    r.run(100);
    r.cmd(encodeMove(Cmd::Jog, 1, mv(2000)));  // from the target, not the position
    TEST_ASSERT_EQUAL_INT32(p0 + 4000, r.n->target());
    r.run(500);
    r.cmd(encodeMove(Cmd::MoveAbs, 1, mv(p0 - 1000)));  // behind: brakes and comes back
    TEST_ASSERT_TRUE(r.settle());
    TEST_ASSERT_INT_WITHIN(8, p0 - 1000, r.n->position());
    TEST_ASSERT_EQUAL(Error::None, r.n->error());
}

void test_velocity_and_stop() {
    Rig r;
    r.ready();
    int32_t p0 = r.n->position();
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeMoveVel(1, vel(-3000))));
    r.run(1500);
    TEST_ASSERT_EQUAL(State::Velocity, r.n->state());
    TEST_ASSERT_TRUE(r.n->position() < p0 - 2000);
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeStop(1)));
    TEST_ASSERT_TRUE(r.settle());
    TEST_ASSERT_EQUAL(State::Idle, r.n->state());
    TEST_ASSERT_EQUAL_INT32(r.n->position(), r.n->target());
    // v = 0 is a stop too
    r.cmd(encodeMoveVel(1, vel(2000)));
    r.run(300);
    r.cmd(encodeMoveVel(1, vel(0)));
    TEST_ASSERT_TRUE(r.settle());
    TEST_ASSERT_EQUAL(Error::None, r.n->error());
}

void test_estop_and_clear() {
    Rig r;
    r.ready();
    r.cmd(encodeMove(Cmd::MoveRel, 1, mv(20000)));
    r.run(500);
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeEstop(NODE_BROADCAST)));
    TEST_ASSERT_EQUAL(State::Error, r.n->state());
    TEST_ASSERT_EQUAL(Error::Estop, r.n->error());
    TEST_ASSERT_FALSE(r.w.coils);
    TEST_ASSERT_EQUAL_FLOAT(0, (float)r.w.rate);
    TEST_ASSERT_NOT_NULL(r.last(Cmd::Fault));
    TEST_ASSERT_EQUAL(Error::Estop, decodeStatus(*r.last(Cmd::Fault)).error);
    TEST_ASSERT_EQUAL(CmdResult::InError, r.cmd(encodeMove(Cmd::MoveRel, 1, mv(100))));
    TEST_ASSERT_EQUAL(CmdResult::InError, r.cmd(encodeSetArmed(1, true)));
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeClearError(1)));
    TEST_ASSERT_EQUAL(State::Disarmed, r.n->state());
    TEST_ASSERT_EQUAL(CmdResult::Disarmed, r.cmd(encodeMove(Cmd::MoveRel, 1, mv(100))));
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeSetArmed(1, true)));
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeMove(Cmd::MoveRel, 1, mv(100))));
}

void test_limits() {
    Rig r;
    r.ready();
    int32_t p0 = r.n->position();
    r.setParam(Param::LimitMin, (uint32_t)(p0 - 1000));
    r.setParam(Param::LimitMax, (uint32_t)(p0 + 3000));
    TEST_ASSERT_EQUAL(ParamStatus::Ok, r.setParam(Param::LimitsEnabled, 1));
    TEST_ASSERT_EQUAL(CmdResult::LimitClamped, r.cmd(encodeMove(Cmd::MoveAbs, 1, mv(p0 + 9000))));
    TEST_ASSERT_TRUE(r.settle());
    TEST_ASSERT_INT_WITHIN(8, p0 + 3000, r.n->position());
    // velocity stops at the limit ahead
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeMoveVel(1, vel(-4000))));
    TEST_ASSERT_TRUE(r.settle());
    TEST_ASSERT_INT_WITHIN(8, p0 - 1000, r.n->position());
    TEST_ASSERT_EQUAL(CmdResult::LimitClamped, r.cmd(encodeMoveVel(1, vel(-4000))));
    // jog ignores the limits
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeMove(Cmd::Jog, 1, mv(-500))));
    TEST_ASSERT_TRUE(r.settle());
    TEST_ASSERT_INT_WITHIN(8, p0 - 1500, r.n->position());
    // limits can't be made inconsistent while enabled
    TEST_ASSERT_EQUAL(ParamStatus::OutOfRange, r.setParam(Param::LimitMin, (uint32_t)(p0 + 4000)));
}

void test_host_timeout() {
    Rig r;
    r.ready();
    r.hostAlive = false;
    r.cmd(encodeMove(Cmd::MoveRel, 1, mv(40000)));
    r.run(900);
    TEST_ASSERT_EQUAL(State::Moving, r.n->state());
    r.run(300);
    TEST_ASSERT_EQUAL(Error::HostTimeout, r.n->error());
    TEST_ASSERT_TRUE(r.w.rate != 0);  // decelerating, not halted
    r.run(2000);
    TEST_ASSERT_EQUAL_FLOAT(0, (float)r.w.rate);
    // motion from the console is not supervised by the host heartbeat
    r.hostAlive = true;
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeClearError(1)));
    r.cmd(encodeSetArmed(1, true));
    r.hostAlive = false;
    r.n->handleFrame(encodeMove(Cmd::MoveRel, 1, mv(6000)), node::Node::Source::Console);
    TEST_ASSERT_TRUE(r.settle());
    TEST_ASSERT_EQUAL(Error::None, r.n->error());
}

void test_stall_at_end_stop() {
    Rig r;
    r.ready();
    r.w.maxShaft = r.w.shaft + 1500;
    r.cmd(encodeMove(Cmd::MoveRel, 1, mv(8000)));
    TEST_ASSERT_TRUE(r.settle());
    TEST_ASSERT_EQUAL(Error::Stall, r.n->error());
    TEST_ASSERT_FALSE(r.w.coils);
    TEST_ASSERT_EQUAL_FLOAT(0, (float)r.w.rate);
}

void test_forced_stall_detected_by_window() {
    Rig r;
    r.ready();
    r.setParam(Param::StallTolerance, 100000);  // only the window check can catch it
    r.cmd(encodeMove(Cmd::MoveRel, 1, mv(20000)));
    r.run(400);
    r.w.stalled = true;
    r.run(600);
    TEST_ASSERT_EQUAL(Error::Stall, r.n->error());
}

void test_encoder_lost() {
    Rig r;
    r.ready();
    r.cmd(encodeMove(Cmd::MoveRel, 1, mv(20000)));
    r.run(300);
    r.w.encFail = true;
    r.run(100);
    TEST_ASSERT_EQUAL(Error::EncoderLost, r.n->error());
    TEST_ASSERT_EQUAL(CmdResult::Busy, r.cmd(encodeClearError(1)));
    r.w.encFail = false;
    r.run(200);
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeClearError(1)));
    // a missing magnet blocks motion
    r.w.magnetStatus = 0x10;  // too weak, no MD
    r.run(200);
    r.cmd(encodeSetArmed(1, true));
    TEST_ASSERT_EQUAL(CmdResult::InError, r.cmd(encodeMove(Cmd::MoveRel, 1, mv(100))));
    TEST_ASSERT_EQUAL(Error::EncoderLost, r.n->error());
}

void test_undervoltage_brownout_save_and_restore() {
    Rig r;
    r.ready();
    r.cmd(encodeMove(Cmd::MoveRel, 1, mv(30000)));
    r.run(2000);
    int erases = r.w.erases;
    r.w.vmMv = 6000;
    r.run(20);
    TEST_ASSERT_EQUAL(Error::Undervoltage, r.n->error());
    TEST_ASSERT_FALSE(r.w.coils);
    TEST_ASSERT_EQUAL(erases, r.w.erases);  // brown-out save never erases
    int32_t pos = r.n->position();
    TEST_ASSERT_EQUAL(CmdResult::Busy, r.cmd(encodeClearError(1)));
    // power cycle; the shaft moved 30 ticks while off
    r.w.shaft += 30;
    r.w.vmMv = 12000;
    r.boot();
    r.run(300);
    TEST_ASSERT_INT_WITHIN(2, pos + 30, r.n->position());
    TEST_ASSERT_EQUAL(State::Disarmed, r.n->state());
}

void test_restore_with_reversed_mismatch() {
    Rig r;
    r.ready();
    r.cmd(encodeSetPosition(1, 1234));
    TEST_ASSERT_EQUAL_INT32(1234, r.n->position());
    r.cmd(encodeSetArmed(1, false));
    // flip the encoder direction and save the parameters, but not the position
    r.setParam(Param::EncoderReversed, 1);
    TEST_ASSERT_EQUAL_INT32(-1234, r.n->position());
    r.n->saveParams();
    r.w.programBudget = 0;  // nothing else reaches the flash
    r.boot();
    r.w.programBudget = -1;
    r.run(100);
    TEST_ASSERT_INT_WITHIN(1, -1234, r.n->position());
}

void test_params_write_save_load() {
    Rig r;
    r.run(300);
    TEST_ASSERT_EQUAL(ParamStatus::Ok, r.setParam(Param::RunCurrentMa, 500));
    TEST_ASSERT_EQUAL(ParamStatus::OutOfRange, r.setParam(Param::RunCurrentMa, 5000));
    TEST_ASSERT_EQUAL(ParamStatus::ReadOnly, r.setParam(Param::FwVersion, 1));
    TEST_ASSERT_EQUAL(ParamStatus::UnknownId, r.setParam((Param)0x7777, 1));
    // over the bus: ParamValue reply, no Status
    r.w.toNode.push_back(encodeParamWrite(1, Param::NodeId, (uint32_t)7));
    r.run(1);
    ParamValueMsg pv = decodeParamValue(*r.last(Cmd::ParamValue));
    TEST_ASSERT_EQUAL(ParamStatus::Ok, pv.status);
    TEST_ASSERT_EQUAL_UINT32(7, pv.raw);
    r.w.toNode.push_back(encodeParamRead(1, Param::Uid1));
    r.run(1);
    TEST_ASSERT_EQUAL_HEX32(0x55667788, decodeParamValue(*r.last(Cmd::ParamValue)).raw);
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeAction(1, Action::SaveParams)));
    r.boot();
    TEST_ASSERT_EQUAL_UINT32(500, r.n->params().runCurrentMa);
    TEST_ASSERT_EQUAL_UINT8(7, r.n->nodeId());
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeAction(7, Action::LoadDefaults)));
    TEST_ASSERT_EQUAL_UINT32(700, r.n->params().runCurrentMa);
    TEST_ASSERT_EQUAL_UINT8(7, r.n->nodeId());  // the address changes only after a reboot
    // driver parameters reach the chip while armed
    r.run(300);
    r.cmd(encodeSetArmed(7, true));
    r.setParam(Param::StealthChop, 0);
    TEST_ASSERT_EQUAL_HEX32(0x1C4, r.w.regs[node::tmc::GCONF]);
}

void test_measure_ratio() {
    for (int inv = 0; inv < 2; inv++) {
        Rig r;
        r.w.invert = inv;
        r.run(300);
        r.cmd(encodeSetArmed(1, true));
        int32_t p0 = r.n->position();
        TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeAction(1, Action::MeasureRatio)));
        TEST_ASSERT_EQUAL(State::Calibrating, r.n->state());
        TEST_ASSERT_EQUAL(CmdResult::Busy, r.cmd(encodeMove(Cmd::MoveRel, 1, mv(10))));
        TEST_ASSERT_TRUE(r.settle());
        TEST_ASSERT_EQUAL(Error::None, r.n->error());
        TEST_ASSERT_FLOAT_WITHIN(0.01f, 0.78125f, r.n->params().stepsPerTick);
        TEST_ASSERT_EQUAL(inv != 0, r.n->params().encoderReversed);
        TEST_ASSERT_INT_WITHIN(4, inv ? -p0 : p0, r.n->position());
        int32_t p1 = r.n->position();
        r.cmd(encodeMove(Cmd::MoveRel, 1, mv(5000)));
        TEST_ASSERT_TRUE(r.settle());
        TEST_ASSERT_EQUAL(Error::None, r.n->error());
        TEST_ASSERT_INT_WITHIN(8, p1 + 5000, r.n->position());
    }
    // no shaft motion: RatioFailed
    Rig r;
    r.run(300);
    r.cmd(encodeSetArmed(1, true));
    r.w.stalled = true;
    r.cmd(encodeAction(1, Action::MeasureRatio));
    TEST_ASSERT_TRUE(r.settle());
    TEST_ASSERT_EQUAL(Error::RatioFailed, r.n->error());
}

void test_motor_reversed_keeps_direction() {
    Rig r;
    r.ready();
    int32_t p0 = r.n->position();
    r.cmd(encodeSetArmed(1, false));
    TEST_ASSERT_EQUAL(ParamStatus::Ok, r.setParam(Param::MotorReversed, 1));
    TEST_ASSERT_TRUE(r.n->params().encoderReversed);
    TEST_ASSERT_EQUAL_INT32(-p0, r.n->position());
    // the simulated motor now turns the other way
    r.w.invert = !r.w.invert;
    r.cmd(encodeSetArmed(1, true));
    TEST_ASSERT_EQUAL_HEX32(0x1C8, r.w.regs[node::tmc::GCONF]);
    r.cmd(encodeMove(Cmd::MoveRel, 1, mv(3000)));
    TEST_ASSERT_TRUE(r.settle());
    TEST_ASSERT_EQUAL(Error::None, r.n->error());
    TEST_ASSERT_INT_WITHIN(8, -p0 + 3000, r.n->position());
}

void test_bad_length_and_actions() {
    Rig r;
    r.run(300);
    Frame f = encodeMove(Cmd::MoveAbs, 1, mv(1));
    f.len = 4;
    r.w.toNode.push_back(f);
    r.run(1);
    TEST_ASSERT_EQUAL(CmdResult::BadLength, decodeStatus(*r.last(Cmd::Status)).lastResult);
    Frame a = encodeAction(1, Action::Reboot);
    putU32(a.data + 4, 0);
    TEST_ASSERT_EQUAL(CmdResult::BadKey, r.cmd(a));
    Frame u = encodeAction(1, Action::SaveParams);
    u.data[0] = 99;
    TEST_ASSERT_EQUAL(CmdResult::BadValue, r.cmd(u));
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeSetArmed(1, true)));
    Frame s = encodeSetArmed(1, true);
    s.data[0] = 2;
    TEST_ASSERT_EQUAL(CmdResult::BadValue, r.cmd(s));
    // protocol mismatch blocks motion from the bus
    Frame hb = encodeHostHeartbeat(1);
    hb.data[0] = PROTOCOL_VERSION + 1;
    r.hostAlive = false;
    r.cmd(hb);
    r.setParamF(Param::StepsPerTick, 0.78125f);
    TEST_ASSERT_EQUAL(CmdResult::BadValue, r.cmd(encodeMove(Cmd::MoveRel, 1, mv(10))));
    r.cmd(encodeHostHeartbeat(2));
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeMove(Cmd::MoveRel, 1, mv(10))));
    TEST_ASSERT_TRUE(r.settle());
    // guarded reboot: Status first, reboot 20 ms later
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeAction(1, Action::EnterBootloader)));
    TEST_ASSERT_EQUAL(0, r.w.reboots);
    r.run(30);
    TEST_ASSERT_EQUAL(1, r.w.reboots);
    TEST_ASSERT_TRUE(r.w.bootloader);
    // reserved and node-to-host ids are ignored without a reply
    size_t n = r.w.fromNode.size();
    r.cmd(frame(Cmd::Reserved0E, 1, 0));
    r.cmd(encodeStatus(1, StatusMsg()));
    TEST_ASSERT_EQUAL(n, r.w.fromNode.size());
}

void test_driver_comm_and_overtemp() {
    Rig r;
    r.ready();
    r.w.tmcDead = true;
    r.run(500);
    TEST_ASSERT_EQUAL(Error::DriverComm, r.n->error());
    TEST_ASSERT_FALSE(r.w.coils);
    TEST_ASSERT_EQUAL(CmdResult::Busy, r.cmd(encodeClearError(1)));
    r.w.tmcDead = false;
    r.run(200);
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeClearError(1)));
    r.cmd(encodeSetArmed(1, true));
    r.w.tempC = 105;
    r.run(300);
    TEST_ASSERT_EQUAL(Error::Overtemp, r.n->error());
    r.w.tempC = 95;
    r.run(300);
    TEST_ASSERT_EQUAL(CmdResult::Busy, r.cmd(encodeClearError(1)));  // hysteresis
    r.w.tempC = 60;
    r.run(300);
    TEST_ASSERT_EQUAL(CmdResult::Ok, r.cmd(encodeClearError(1)));
}

void test_hold_when_idle_and_driver_reset() {
    Rig r;
    r.ready();
    r.setParam(Param::HoldWhenIdle, 1);
    r.run(5);
    TEST_ASSERT_TRUE(r.w.coils);
    // the driver loses its configuration (VM glitch it saw, we did not)
    r.w.tmcReset();
    r.run(300);
    TEST_ASSERT_EQUAL_HEX32(0x00081506, r.w.regs[node::tmc::IHOLD_IRUN]);
    TEST_ASSERT_EQUAL(Error::None, r.n->error());
}

void test_position_log_wear() {
    Rig r;
    r.ready();
    for (int i = 0; i < 400; i++) {
        r.cmd(encodeMove(Cmd::MoveRel, 1, mv(i % 2 ? -200 : 200, 8000, 60000)));
        TEST_ASSERT_TRUE(r.settle());
        r.run(20);
    }
    TEST_ASSERT_EQUAL(Error::None, r.n->error());
    TEST_ASSERT_TRUE(r.n->positionSaves() >= 400);
    TEST_ASSERT_TRUE(r.w.erases >= 2 && r.w.erases < 20);
    int32_t pos = r.n->position();
    r.boot();
    r.run(50);
    TEST_ASSERT_INT_WITHIN(1, pos, r.n->position());
}

struct StringOut : node::Output {
    std::string s;
    void write(const char* t) override { s += t; }
};

void test_console() {
    Rig r;
    r.run(300);
    StringOut out;
    node::Console c(*r.n, out);
    const char* script = "set steps_per_tick 0.78125\narm\nmove 5000\n";
    for (const char* p = script; *p; p++) c.feed(*p);
    TEST_ASSERT_TRUE(out.s.find("steps_per_tick = 0.781250") != std::string::npos);
    TEST_ASSERT_EQUAL(State::Moving, r.n->state());
    TEST_ASSERT_TRUE(r.settle());
    TEST_ASSERT_INT_WITHIN(8, 5000, r.n->position());
    out.s.clear();
    char l1[] = "status";
    c.execute(l1);
    TEST_ASSERT_TRUE(out.s.find("state Idle") != std::string::npos);
    out.s.clear();
    char l2[] = "get bogus";
    c.execute(l2);
    TEST_ASSERT_TRUE(out.s.find("unknown") != std::string::npos);
    out.s.clear();
    char l3[] = "params";
    c.execute(l3);
    TEST_ASSERT_TRUE(out.s.find("uid2 = ") != std::string::npos);
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_boot_and_heartbeat);
    RUN_TEST(test_arm_needs_vm_and_configures_driver);
    RUN_TEST(test_move_abs_rel);
    RUN_TEST(test_jog_accumulates_and_retarget);
    RUN_TEST(test_velocity_and_stop);
    RUN_TEST(test_estop_and_clear);
    RUN_TEST(test_limits);
    RUN_TEST(test_host_timeout);
    RUN_TEST(test_stall_at_end_stop);
    RUN_TEST(test_forced_stall_detected_by_window);
    RUN_TEST(test_encoder_lost);
    RUN_TEST(test_undervoltage_brownout_save_and_restore);
    RUN_TEST(test_restore_with_reversed_mismatch);
    RUN_TEST(test_params_write_save_load);
    RUN_TEST(test_measure_ratio);
    RUN_TEST(test_motor_reversed_keeps_direction);
    RUN_TEST(test_bad_length_and_actions);
    RUN_TEST(test_driver_comm_and_overtemp);
    RUN_TEST(test_hold_when_idle_and_driver_reset);
    RUN_TEST(test_position_log_wear);
    RUN_TEST(test_console);
    return UNITY_END();
}
