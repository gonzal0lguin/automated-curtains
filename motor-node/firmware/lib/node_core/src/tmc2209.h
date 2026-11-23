#pragma once
// TMC2209 over its single-wire UART (datasheet rev 1.03, section 4).
// Register values are computed here so they can be tested on the PC; the
// byte transport is a SerialPort. Settings match the panel's
// FastStepper::configureDriver().
#include <stdint.h>

#include "hal.h"

namespace node {

namespace tmc {
enum Reg : uint8_t {
    GCONF = 0x00, GSTAT = 0x01, IFCNT = 0x02, IOIN = 0x06, IHOLD_IRUN = 0x10, TPOWERDOWN = 0x11,
    SG_RESULT = 0x41, CHOPCONF = 0x6C, DRV_STATUS = 0x6F, PWMCONF = 0x70,
};
// GCONF bits
constexpr uint32_t I_SCALE_ANALOG = 1u << 0, EN_SPREADCYCLE = 1u << 2, SHAFT = 1u << 3, PDN_DISABLE = 1u << 6,
                   MSTEP_REG_SELECT = 1u << 7, MULTISTEP_FILT = 1u << 8;
// DRV_STATUS bits
constexpr uint32_t OTPW = 1u << 0, OT = 1u << 1, S2GA = 1u << 2, S2GB = 1u << 3, S2VSA = 1u << 4, S2VSB = 1u << 5,
                   OLA = 1u << 6, OLB = 1u << 7, STEALTH = 1u << 30, STST = 1u << 31;
constexpr uint8_t VERSION = 0x21;  // IOIN[31:24]

uint8_t crc8(const uint8_t* d, uint8_t len);
uint32_t gconf(bool stealth, bool shaft);
// Current scaling (datasheet section 9): CS from the RMS current, with
// vsense = 1 (0.18 V full scale) when the CS would be below 16 at 0.325 V.
struct Current {
    uint8_t irun, ihold;
    bool vsense;
};
Current current(uint32_t runMa, uint32_t holdPct, float rSense);
uint32_t chopconf(uint32_t microsteps, bool vsense);
uint32_t iholdIrun(const Current& c);
}  // namespace tmc

struct DriverConfig {
    uint32_t runMa = 700, holdPct = 30, microsteps = 16;
    bool stealth = true, reversed = false;
};

struct DriverStatus {
    uint32_t drvStatus = 0;
    uint16_t sgResult = 0;
    bool resetSeen = false;  // GSTAT.reset: the chip lost its configuration
    uint8_t flags() const;   // mcan DF_* without DF_DIAG
    uint8_t csActual() const { return (uint8_t)((drvStatus >> 16) & 0x1F); }
};

class Tmc2209 {
public:
    Tmc2209(SerialPort& port, uint8_t address, float rSense) : port_(port), addr_(address), rSense_(rSense) {}

    bool probe();                              // IOIN version == 0x21
    bool configure(const DriverConfig& c);     // writes and verifies through IFCNT
    bool readStatus(DriverStatus& s);
    bool writeReg(uint8_t reg, uint32_t value);
    bool readReg(uint8_t reg, uint32_t& value);

private:
    SerialPort& port_;
    uint8_t addr_;
    float rSense_;
};

}  // namespace node
