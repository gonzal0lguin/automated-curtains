#pragma once
// Node parameters (PROTOCOL.md "Parameters"): RAM values, the descriptor
// table, validation and the flash serialisation as (id, raw) pairs, so a
// newer firmware keeps the defaults of parameters an older one never saved.
#include <stddef.h>
#include <stdint.h>

#include "motor_can_protocol.h"

namespace node {

struct Params {
    uint32_t nodeId = mcan::NODE_DEFAULT;
    bool armOnBoot = false;
    uint32_t heartbeatTimeoutMs = 1000;
    uint32_t telemetryMovingMs = 40;
    uint32_t telemetryIdleMs = 500;
    uint32_t runCurrentMa = 700;
    uint32_t holdCurrentPct = 30;
    uint32_t microsteps = 16;
    bool stealthChop = true;
    bool holdWhenIdle = false;
    bool motorReversed = false;
    bool encoderReversed = false;
    float stepsPerTick = 0;       // 0 = not measured
    uint32_t maxSpeed = 4096;     // ticks/s (1 turn/s of the encoder shaft)
    uint32_t acceleration = 8192; // ticks/s^2
    uint32_t stallTolerance = 600;
    uint32_t positionTolerance = 8;
    uint32_t maxCorrections = 3;
    bool limitsEnabled = false;
    int32_t limitMin = 0, limitMax = 0;
    uint32_t vmMinMv = 9000;

    bool ratioMeasured() const { return stepsPerTick > 0; }
};

enum : uint8_t {
    PF_READ_ONLY = 1 << 0,  // writes answer ReadOnly
    PF_AT_REST = 1 << 1,    // writes answer Busy while the motor moves
    PF_DRIVER = 1 << 2,     // a write reconfigures the TMC2209
};

struct ParamInfo {
    mcan::Param id;
    const char* name;
    mcan::ParamType type;
    uint8_t flags;
    void* (*field)(Params&);  // nullptr: value computed by the node (read-only info)
};

const ParamInfo* paramTable(size_t& count);
const ParamInfo* paramFind(uint16_t id);
const ParamInfo* paramFind(const char* name);

uint32_t paramGet(const Params& p, const ParamInfo& info);    // stored parameters only
void paramSet(Params& p, const ParamInfo& info, uint32_t raw); // no checks
// Range and consistency checks. Ok or OutOfRange.
mcan::ParamStatus paramCheck(const Params& p, const ParamInfo& info, uint32_t raw);

// Flash image: count of (u16 id, u16 0, u32 raw) entries.
size_t paramsSerialize(const Params& p, uint8_t* buf, size_t size);
void paramsDeserialize(Params& p, const uint8_t* buf, size_t len);  // unknown ids and bad values are skipped

// Text form for the console (value as typed by a user).
bool paramParse(const ParamInfo& info, const char* text, uint32_t& raw);
void paramFormat(const ParamInfo& info, uint32_t raw, char* buf, size_t size);

}  // namespace node
