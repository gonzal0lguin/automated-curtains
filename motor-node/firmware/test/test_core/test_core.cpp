// Unit tests of the node core pieces: ramp, encoder tracker, flash log,
// parameters, TMC2209 register values, analog conversions.
#include <math.h>
#include <string.h>
#include <unity.h>

#include "analog.h"
#include "encoder_tracker.h"
#include "flash_log.h"
#include "params.h"
#include "ramp.h"
#include "sim.h"
#include "tmc2209.h"

using namespace node;

void setUp() {}
void tearDown() {}

// ------------------------------------------------------------------ ramp

// Integrates the ramp like the step generator does (stopAt honoured).
struct RampRun {
    Ramp r;
    int32_t pos = 0;
    double phase = 0;
    int ticks = 0;
    float vpeak = 0;
    void run(int maxMs) {
        for (ticks = 0; ticks < maxMs && r.running(); ticks++) {
            r.update(0.001f, pos);
            float v = r.velocity();
            if (fabsf(v) > vpeak) vpeak = fabsf(v);
            for (int s = 0; s < 20; s++) {
                phase += fabs(v) * 50e-6;
                while (phase >= 1) {
                    if (r.stopAtEnabled() && pos == r.stopAt()) { phase = 0; break; }
                    pos += v > 0 ? 1 : -1;
                    phase -= 1;
                }
            }
        }
    }
};

void test_ramp_reaches_target_exactly() {
    const int32_t targets[] = {1, 7, 100, 3200, -5000, 123457};
    for (int32_t t : targets) {
        RampRun rr;
        rr.r.moveTo(t, 3200, 6400);
        rr.run(200000);
        TEST_ASSERT_FALSE(rr.r.running());
        TEST_ASSERT_EQUAL_INT32(t, rr.pos);
        TEST_ASSERT_TRUE(rr.vpeak <= 3200.0f);
    }
}

void test_ramp_trapezoid_time() {
    RampRun rr;
    rr.r.moveTo(32000, 3200, 6400);  // 0.5 s up, 0.5 s down, 9 s cruise
    rr.run(20000);
    TEST_ASSERT_EQUAL_INT32(32000, rr.pos);
    TEST_ASSERT_INT_WITHIN(150, 10500, rr.ticks);
}

void test_ramp_retarget_behind() {
    RampRun rr;
    rr.r.moveTo(10000, 3200, 6400);
    rr.run(1000);  // moving forward at full speed
    TEST_ASSERT_TRUE(rr.r.running());
    rr.r.moveTo(1000, 3200, 6400);  // now behind
    rr.run(20000);
    TEST_ASSERT_EQUAL_INT32(1000, rr.pos);
}

void test_ramp_velocity_and_stop() {
    RampRun rr;
    rr.r.runAt(-2000, 4000);
    rr.run(1000);
    TEST_ASSERT_TRUE(rr.r.running());
    TEST_ASSERT_FLOAT_WITHIN(1, -2000, rr.r.velocity());
    int32_t p = rr.pos;
    rr.r.stop();
    rr.run(5000);
    TEST_ASSERT_FALSE(rr.r.running());
    TEST_ASSERT_INT_WITHIN(20, p - 500, rr.pos);  // v^2 / 2a = 500
}

// ------------------------------------------------------------------ tracker

void test_tracker_wraps() {
    EncoderTracker t;
    t.begin(4000);
    t.update(4090);
    t.update(10);  // wrapped forward
    TEST_ASSERT_EQUAL_INT32(4096 + 10, t.position());
    t.update(4000);  // and back
    TEST_ASSERT_EQUAL_INT32(4000, t.position());
}

void test_tracker_set_position_and_restore() {
    EncoderTracker t;
    t.begin(100);
    for (int i = 0; i < 30; i++) t.update((uint16_t)((100 + i * 1000) % 4096));  // ~7 turns
    t.setPosition(5);
    int32_t c = t.count(), o = t.offset();
    // reboot: shaft moved 20 counts while off
    EncoderTracker u;
    u.begin((uint16_t)(((c % 4096) + 4096 + 20) % 4096));
    u.restore(c, o);
    TEST_ASSERT_EQUAL_INT32(25, u.position());
}

void test_tracker_reversed() {
    EncoderTracker t;
    t.begin(1000);
    t.setPosition(300);
    t.setReversed(true);
    TEST_ASSERT_EQUAL_INT32(-300, t.position());
    t.update(990);  // raw decreasing = positive when reversed
    TEST_ASSERT_EQUAL_INT32(-290, t.position());
}

// ------------------------------------------------------------------ flash log

void test_flash_log_append_rotate_reload() {
    sim::World w;
    sim::Flash fl(w);
    FlashLog log(fl, 2, 3, 7);
    log.begin();
    TEST_ASSERT_FALSE(log.hasRecord());
    for (uint32_t i = 0; i < 1000; i++) {
        uint8_t d[12];
        memcpy(d, &i, 4);
        memset(d + 4, (int)(i & 0xFF), 8);
        TEST_ASSERT_TRUE(log.write(d, sizeof(d)));
    }
    TEST_ASSERT_TRUE(w.erases > 5);
    FlashLog again(fl, 2, 3, 7);
    again.begin();
    uint8_t buf[64];
    uint32_t len = sizeof(buf);
    TEST_ASSERT_TRUE(again.latest(buf, len));
    TEST_ASSERT_EQUAL_UINT32(12, len);
    uint32_t v;
    memcpy(&v, buf, 4);
    TEST_ASSERT_EQUAL_UINT32(999, v);
    // a different type in other pages is independent
    FlashLog other(fl, 0, 2, 8);
    other.begin();
    TEST_ASSERT_FALSE(other.hasRecord());
}

void test_flash_log_power_cut() {
    sim::World w;
    sim::Flash fl(w);
    // Cut the power after k programs, for every k through several rotations:
    // the log must always return the last fully written record (or the one before).
    for (int k = 0; k < 60; k++) {
        std::fill(w.flash.begin(), w.flash.end(), 0xFF);
        w.programBudget = -1;
        FlashLog log(fl, 0, 2, 1);
        log.begin();
        uint32_t written = 0;
        uint8_t d[200];
        w.programBudget = k;
        for (uint32_t i = 1; i < 40; i++) {
            memset(d, (int)i, sizeof(d));
            if (!log.write(d, sizeof(d))) break;
            written = i;
        }
        w.programBudget = -1;
        FlashLog r(fl, 0, 2, 1);
        r.begin();
        uint8_t buf[256];
        uint32_t len = sizeof(buf);
        if (written == 0) {
            if (r.latest(buf, len)) TEST_ASSERT_EQUAL_UINT8(1, buf[0]);
            continue;
        }
        TEST_ASSERT_TRUE(r.latest(buf, len));
        TEST_ASSERT_EQUAL_UINT32(200, len);
        TEST_ASSERT_TRUE(buf[0] == written || buf[0] == written + 1);
        for (int j = 0; j < 200; j++) TEST_ASSERT_EQUAL_UINT8(buf[0], buf[j]);
        // and it keeps working afterwards
        memset(d, 0xAB, sizeof(d));
        TEST_ASSERT_TRUE(r.write(d, sizeof(d)));
    }
}

// ------------------------------------------------------------------ params

void test_params_roundtrip() {
    Params p;
    p.runCurrentMa = 900;
    p.stepsPerTick = 0.78125f;
    p.limitsEnabled = true;
    p.limitMin = -100;
    p.limitMax = 5000;
    p.encoderReversed = true;
    uint8_t buf[512];
    size_t n = paramsSerialize(p, buf, sizeof(buf));
    TEST_ASSERT_TRUE(n > 0 && n % 8 == 0);
    Params q;
    paramsDeserialize(q, buf, n);
    TEST_ASSERT_EQUAL_UINT32(900, q.runCurrentMa);
    TEST_ASSERT_EQUAL_FLOAT(0.78125f, q.stepsPerTick);
    TEST_ASSERT_TRUE(q.limitsEnabled);
    TEST_ASSERT_EQUAL_INT32(-100, q.limitMin);
    TEST_ASSERT_EQUAL_INT32(5000, q.limitMax);
    TEST_ASSERT_TRUE(q.encoderReversed);
}

void test_params_checks() {
    Params p;
    const ParamInfo* ms = paramFind((uint16_t)mcan::Param::Microsteps);
    TEST_ASSERT_NOT_NULL(ms);
    TEST_ASSERT_EQUAL(mcan::ParamStatus::Ok, paramCheck(p, *ms, 32));
    TEST_ASSERT_EQUAL(mcan::ParamStatus::OutOfRange, paramCheck(p, *ms, 24));
    TEST_ASSERT_EQUAL(mcan::ParamStatus::OutOfRange, paramCheck(p, *ms, 512));
    const ParamInfo* id = paramFind("node_id");
    TEST_ASSERT_EQUAL(mcan::ParamStatus::OutOfRange, paramCheck(p, *id, 0));
    TEST_ASSERT_EQUAL(mcan::ParamStatus::OutOfRange, paramCheck(p, *id, 63));
    p.limitsEnabled = true;
    p.limitMin = 0;
    p.limitMax = 100;
    const ParamInfo* mn = paramFind("limit_min");
    TEST_ASSERT_EQUAL(mcan::ParamStatus::OutOfRange, paramCheck(p, *mn, 101));
    uint32_t nan = 0x7FC00000;
    TEST_ASSERT_EQUAL(mcan::ParamStatus::OutOfRange, paramCheck(p, *paramFind("steps_per_tick"), nan));
}

void test_params_text() {
    uint32_t raw;
    char buf[32];
    const ParamInfo* f = paramFind("steps_per_tick");
    TEST_ASSERT_TRUE(paramParse(*f, "0.78125", raw));
    paramFormat(*f, raw, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("0.781250", buf);
    TEST_ASSERT_TRUE(paramParse(*f, "-1.5", raw));
    paramFormat(*f, raw, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("-1.500000", buf);
    TEST_ASSERT_TRUE(paramParse(*f, "-0.25", raw));
    paramFormat(*f, raw, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("-0.250000", buf);
    const ParamInfo* b = paramFind("stealthchop");
    TEST_ASSERT_TRUE(paramParse(*b, "off", raw));
    TEST_ASSERT_EQUAL_UINT32(0, raw);
    TEST_ASSERT_FALSE(paramParse(*b, "maybe", raw));
    const ParamInfo* u = paramFind("run_current_ma");
    TEST_ASSERT_FALSE(paramParse(*u, "-5", raw));
    TEST_ASSERT_FALSE(paramParse(*u, "12x", raw));
    const ParamInfo* i = paramFind("limit_min");
    TEST_ASSERT_TRUE(paramParse(*i, "-4096", raw));
    paramFormat(*i, raw, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("-4096", buf);
}

// ------------------------------------------------------------------ TMC2209

// CRC as in TMCStepper (calcCRC), written independently: reflect each byte,
// then a plain MSB-first CRC-8 with polynomial 0x07.
static uint8_t refCrc(const uint8_t* d, int n) {
    uint8_t crc = 0;
    for (int i = 0; i < n; i++) {
        uint8_t b = 0;
        for (int j = 0; j < 8; j++)
            if (d[i] & (1 << j)) b |= (uint8_t)(0x80 >> j);
        crc ^= b;
        for (int j = 0; j < 8; j++) crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
    }
    return crc;
}

void test_tmc_crc() {
    uint8_t d[7] = {0x05, 0x00, 0x80, 0x00, 0x00, 0x01, 0xC0};
    for (int k = 0; k < 500; k++) {
        TEST_ASSERT_EQUAL_HEX8(refCrc(d, 7), tmc::crc8(d, 7));
        TEST_ASSERT_EQUAL_HEX8(refCrc(d, 3), tmc::crc8(d, 3));
        for (int i = 0; i < 7; i++) d[i] = (uint8_t)(d[i] * 31 + k + i);
    }
}

void test_tmc_values() {
    tmc::Current c = tmc::current(700, 30, 0.11f);
    TEST_ASSERT_TRUE(c.vsense);
    TEST_ASSERT_EQUAL_UINT8(21, c.irun);
    TEST_ASSERT_EQUAL_UINT8(6, c.ihold);
    tmc::Current hi = tmc::current(1500, 50, 0.11f);
    TEST_ASSERT_FALSE(hi.vsense);
    TEST_ASSERT_TRUE(hi.irun >= 16 && hi.irun <= 31);
    TEST_ASSERT_EQUAL_HEX32(0x1C0, tmc::gconf(true, false));
    TEST_ASSERT_EQUAL_HEX32(0x1CC, tmc::gconf(false, true));
    TEST_ASSERT_EQUAL_HEX32(0x14028054, tmc::chopconf(16, true));
    TEST_ASSERT_EQUAL_HEX32(0x18008054, tmc::chopconf(1, false));
    TEST_ASSERT_EQUAL_HEX32(0x10008054, tmc::chopconf(256, false));
    TEST_ASSERT_EQUAL_HEX32(0x00081506, tmc::iholdIrun(c));
}

void test_tmc_driver_over_uart() {
    sim::World w;
    w.step(0.001);  // powers the chip up
    sim::TmcUart uart(w);
    Tmc2209 drv(uart, 0, 0.11f);
    TEST_ASSERT_TRUE(drv.probe());
    DriverConfig cfg;
    TEST_ASSERT_TRUE(drv.configure(cfg));
    TEST_ASSERT_EQUAL_HEX32(0x1C0, w.regs[tmc::GCONF]);
    TEST_ASSERT_EQUAL_HEX32(0x00081506, w.regs[tmc::IHOLD_IRUN]);
    TEST_ASSERT_EQUAL_HEX32(0, w.regs[tmc::GSTAT]);
    DriverStatus s;
    w.drvStatusExtra = tmc::OT | tmc::STST;
    TEST_ASSERT_TRUE(drv.readStatus(s));
    TEST_ASSERT_EQUAL_HEX8(mcan::DF_OT | mcan::DF_STANDSTILL, s.flags());
    w.tmcEcho = false;  // works without the echo as well
    TEST_ASSERT_TRUE(drv.probe());
    w.tmcDead = true;
    TEST_ASSERT_FALSE(drv.probe());
    TEST_ASSERT_FALSE(drv.configure(cfg));
}

// ------------------------------------------------------------------ analog

void test_analog() {
    TEST_ASSERT_UINT32_WITHIN(15, 12000, vmMillivolts(1354));
    TEST_ASSERT_UINT32_WITHIN(15, 24000, vmMillivolts(2707));
    TEST_ASSERT_INT16_WITHIN(2, 250, ntcDeciCelsius(2048));
    sim::World w;
    sim::Board b(w);
    w.tempC = 85;
    TEST_ASSERT_INT16_WITHIN(5, 850, ntcDeciCelsius(b.readNtcAdc()));
    w.tempC = -10;
    TEST_ASSERT_INT16_WITHIN(5, -100, ntcDeciCelsius(b.readNtcAdc()));
    TEST_ASSERT_EQUAL_INT16(-400, ntcDeciCelsius(4095));
    TEST_ASSERT_EQUAL_INT16(1500, ntcDeciCelsius(0));
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_ramp_reaches_target_exactly);
    RUN_TEST(test_ramp_trapezoid_time);
    RUN_TEST(test_ramp_retarget_behind);
    RUN_TEST(test_ramp_velocity_and_stop);
    RUN_TEST(test_tracker_wraps);
    RUN_TEST(test_tracker_set_position_and_restore);
    RUN_TEST(test_tracker_reversed);
    RUN_TEST(test_flash_log_append_rotate_reload);
    RUN_TEST(test_flash_log_power_cut);
    RUN_TEST(test_params_roundtrip);
    RUN_TEST(test_params_checks);
    RUN_TEST(test_params_text);
    RUN_TEST(test_tmc_crc);
    RUN_TEST(test_tmc_values);
    RUN_TEST(test_tmc_driver_over_uart);
    RUN_TEST(test_analog);
    return UNITY_END();
}
