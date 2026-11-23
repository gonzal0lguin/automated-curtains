#include "tmc2209.h"

#include <math.h>

namespace node {
namespace tmc {

uint8_t crc8(const uint8_t* d, uint8_t len) {
    // Datasheet section 4.2: CRC8, polynomial x^8 + x^2 + x + 1, LSB of each byte first.
    uint8_t crc = 0;
    for (uint8_t i = 0; i < len; i++) {
        uint8_t b = d[i];
        for (uint8_t j = 0; j < 8; j++) {
            crc = ((crc >> 7) ^ (b & 1)) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
            b >>= 1;
        }
    }
    return crc;
}

uint32_t gconf(bool stealth, bool shaft) {
    // VREF is tied low on the board, so I_scale_analog must stay 0.
    return PDN_DISABLE | MSTEP_REG_SELECT | MULTISTEP_FILT | (stealth ? 0 : EN_SPREADCYCLE) | (shaft ? SHAFT : 0);
}

Current current(uint32_t runMa, uint32_t holdPct, float rSense) {
    // I_rms = (CS + 1) / 32 * V_fs / (R_sense + 0.02) / sqrt(2)
    Current c;
    c.vsense = false;
    float k = 32.0f * 1.41421356f * (rSense + 0.02f) * (float)runMa / 1000.0f;
    float cs = k / 0.325f - 1.0f;
    if (cs < 16.0f) {
        c.vsense = true;
        cs = k / 0.180f - 1.0f;
    }
    if (cs > 31.0f) cs = 31.0f;
    if (cs < 0.0f) cs = 0.0f;
    c.irun = (uint8_t)cs;
    float hold = ((float)c.irun + 1.0f) * (float)holdPct / 100.0f - 1.0f;
    c.ihold = hold < 0 ? 0 : (uint8_t)lroundf(hold);
    if (c.ihold > 31) c.ihold = 31;
    return c;
}

uint32_t chopconf(uint32_t microsteps, bool vsense) {
    uint32_t mres = 0;  // 0 = 256 microsteps, 8 = full step
    while (mres < 8 && (256u >> mres) > microsteps) mres++;
    // intpol, MRES, vsense, TBL = 1 (24 clocks), HEND = 0, HSTRT = 5, TOFF = 4
    return (1u << 28) | (mres << 24) | (vsense ? 1u << 17 : 0) | (1u << 15) | (0u << 7) | (5u << 4) | 4u;
}

uint32_t iholdIrun(const Current& c) { return (8u << 16) | ((uint32_t)c.irun << 8) | c.ihold; }

}  // namespace tmc

uint8_t DriverStatus::flags() const {
    using namespace tmc;
    uint8_t f = 0;
    if (drvStatus & OTPW) f |= mcan::DF_OTPW;
    if (drvStatus & OT) f |= mcan::DF_OT;
    if (drvStatus & (S2GA | S2GB)) f |= mcan::DF_S2G;
    if (drvStatus & (S2VSA | S2VSB)) f |= mcan::DF_S2VS;
    if (drvStatus & (OLA | OLB)) f |= mcan::DF_OPEN_LOAD;
    if (drvStatus & STEALTH) f |= mcan::DF_STEALTH;
    if (drvStatus & STST) f |= mcan::DF_STANDSTILL;
    return f;
}

bool Tmc2209::writeReg(uint8_t reg, uint32_t v) {
    uint8_t d[8] = {0x05, addr_, (uint8_t)(reg | 0x80), (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8),
                    (uint8_t)v, 0};
    d[7] = tmc::crc8(d, 7);
    port_.discardInput();
    port_.write(d, 8);
    // Drop the echo of our own datagram, if the half-duplex line returns it.
    uint8_t echo[8];
    port_.read(echo, 8, 2);
    return true;
}

bool Tmc2209::readReg(uint8_t reg, uint32_t& v) {
    uint8_t q[4] = {0x05, addr_, reg, 0};
    q[3] = tmc::crc8(q, 3);
    port_.discardInput();
    port_.write(q, 4);
    // The reply (sync 0x05, master address 0xFF, reg, 4 data, CRC) may follow
    // the echo of the request: look for it in up to 12 bytes.
    uint8_t b[12];
    size_t n = port_.read(b, sizeof(b), 5);
    for (size_t i = 0; i + 8 <= n; i++) {
        if (b[i] != 0x05 || b[i + 1] != 0xFF || b[i + 2] != reg) continue;
        if (tmc::crc8(b + i, 7) != b[i + 7]) return false;
        v = (uint32_t)b[i + 3] << 24 | (uint32_t)b[i + 4] << 16 | (uint32_t)b[i + 5] << 8 | b[i + 6];
        return true;
    }
    return false;
}

bool Tmc2209::probe() {
    uint32_t ioin;
    return readReg(tmc::IOIN, ioin) && (ioin >> 24) == tmc::VERSION;
}

bool Tmc2209::configure(const DriverConfig& c) {
    uint32_t before, after;
    if (!readReg(tmc::IFCNT, before)) return false;
    tmc::Current cur = tmc::current(c.runMa, c.holdPct, rSense_);
    writeReg(tmc::GSTAT, 0x7);  // clear reset / drv_err / uv_cp
    writeReg(tmc::GCONF, tmc::gconf(c.stealth, c.reversed));
    writeReg(tmc::CHOPCONF, tmc::chopconf(c.microsteps, cur.vsense));
    writeReg(tmc::IHOLD_IRUN, tmc::iholdIrun(cur));
    writeReg(tmc::TPOWERDOWN, 40);
    // PWMCONF keeps its reset value (pwm_autoscale and pwm_autograd on).
    if (!readReg(tmc::IFCNT, after)) return false;
    return ((after - before) & 0xFF) == 5;
}

bool Tmc2209::readStatus(DriverStatus& s) {
    uint32_t gstat, sg;
    if (!readReg(tmc::DRV_STATUS, s.drvStatus) || !readReg(tmc::SG_RESULT, sg) || !readReg(tmc::GSTAT, gstat))
        return false;
    s.sgResult = (uint16_t)(sg & 0x3FF);
    s.resetSeen = gstat & 1;
    return true;
}

}  // namespace node
