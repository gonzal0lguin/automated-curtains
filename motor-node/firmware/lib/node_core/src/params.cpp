#include "params.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace node {

using mcan::Param;
using mcan::ParamStatus;
using mcan::ParamType;

#define FIELD(m) [](Params& p) -> void* { return &p.m; }

static const ParamInfo TABLE[] = {
    {Param::NodeId, "node_id", ParamType::U32, 0, FIELD(nodeId)},
    {Param::ArmOnBoot, "arm_on_boot", ParamType::Bool, 0, FIELD(armOnBoot)},
    {Param::HeartbeatTimeoutMs, "heartbeat_timeout_ms", ParamType::U32, 0, FIELD(heartbeatTimeoutMs)},
    {Param::TelemetryMovingMs, "telemetry_moving_ms", ParamType::U32, 0, FIELD(telemetryMovingMs)},
    {Param::TelemetryIdleMs, "telemetry_idle_ms", ParamType::U32, 0, FIELD(telemetryIdleMs)},
    {Param::RunCurrentMa, "run_current_ma", ParamType::U32, PF_DRIVER, FIELD(runCurrentMa)},
    {Param::HoldCurrentPct, "hold_current_pct", ParamType::U32, PF_DRIVER, FIELD(holdCurrentPct)},
    {Param::Microsteps, "microsteps", ParamType::U32, PF_DRIVER | PF_AT_REST, FIELD(microsteps)},
    {Param::StealthChop, "stealthchop", ParamType::Bool, PF_DRIVER, FIELD(stealthChop)},
    {Param::HoldWhenIdle, "hold_when_idle", ParamType::Bool, 0, FIELD(holdWhenIdle)},
    {Param::MotorReversed, "motor_reversed", ParamType::Bool, PF_DRIVER | PF_AT_REST, FIELD(motorReversed)},
    {Param::EncoderReversed, "encoder_reversed", ParamType::Bool, PF_AT_REST, FIELD(encoderReversed)},
    {Param::StepsPerTick, "steps_per_tick", ParamType::F32, PF_AT_REST, FIELD(stepsPerTick)},
    {Param::RatioMeasured, "ratio_measured", ParamType::Bool, PF_READ_ONLY, nullptr},
    {Param::MaxSpeed, "max_speed", ParamType::U32, 0, FIELD(maxSpeed)},
    {Param::Acceleration, "acceleration", ParamType::U32, 0, FIELD(acceleration)},
    {Param::StallTolerance, "stall_tolerance", ParamType::U32, 0, FIELD(stallTolerance)},
    {Param::PositionTolerance, "position_tolerance", ParamType::U32, 0, FIELD(positionTolerance)},
    {Param::MaxCorrections, "max_corrections", ParamType::U32, 0, FIELD(maxCorrections)},
    {Param::LimitsEnabled, "limits_enabled", ParamType::Bool, 0, FIELD(limitsEnabled)},
    {Param::LimitMin, "limit_min", ParamType::I32, 0, FIELD(limitMin)},
    {Param::LimitMax, "limit_max", ParamType::I32, 0, FIELD(limitMax)},
    {Param::VmMinMv, "vm_min_mv", ParamType::U32, 0, FIELD(vmMinMv)},
    {Param::FwVersion, "fw_version", ParamType::U32, PF_READ_ONLY, nullptr},
    {Param::UptimeS, "uptime_s", ParamType::U32, PF_READ_ONLY, nullptr},
    {Param::Uid0, "uid0", ParamType::U32, PF_READ_ONLY, nullptr},
    {Param::Uid1, "uid1", ParamType::U32, PF_READ_ONLY, nullptr},
    {Param::Uid2, "uid2", ParamType::U32, PF_READ_ONLY, nullptr},
};
#undef FIELD

const ParamInfo* paramTable(size_t& count) {
    count = sizeof(TABLE) / sizeof(TABLE[0]);
    return TABLE;
}

const ParamInfo* paramFind(uint16_t id) {
    for (const ParamInfo& p : TABLE)
        if ((uint16_t)p.id == id) return &p;
    return nullptr;
}

const ParamInfo* paramFind(const char* name) {
    for (const ParamInfo& p : TABLE)
        if (strcmp(p.name, name) == 0) return &p;
    return nullptr;
}

uint32_t paramGet(const Params& p, const ParamInfo& info) {
    if (!info.field) return 0;
    void* f = info.field(const_cast<Params&>(p));
    uint32_t raw = 0;
    switch (info.type) {
        case ParamType::Bool: raw = *(bool*)f ? 1u : 0u; break;
        case ParamType::F32: memcpy(&raw, f, 4); break;
        case ParamType::U32:
        case ParamType::I32: memcpy(&raw, f, 4); break;
    }
    return raw;
}

void paramSet(Params& p, const ParamInfo& info, uint32_t raw) {
    if (!info.field) return;
    void* f = info.field(p);
    if (info.type == ParamType::Bool) *(bool*)f = raw != 0;
    else memcpy(f, &raw, 4);
}

ParamStatus paramCheck(const Params& p, const ParamInfo& info, uint32_t raw) {
    const ParamStatus bad = ParamStatus::OutOfRange;
    if (info.type == ParamType::Bool && raw > 1) return bad;
    int32_t s = (int32_t)raw;
    float f;
    memcpy(&f, &raw, 4);
    switch (info.id) {
        case Param::NodeId: return raw >= mcan::NODE_MIN && raw <= mcan::NODE_MAX ? ParamStatus::Ok : bad;
        case Param::HeartbeatTimeoutMs: return raw <= 60000 ? ParamStatus::Ok : bad;
        case Param::TelemetryMovingMs: return raw >= 10 && raw <= 10000 ? ParamStatus::Ok : bad;
        case Param::TelemetryIdleMs: return raw == 0 || (raw >= 10 && raw <= 60000) ? ParamStatus::Ok : bad;
        case Param::RunCurrentMa: return raw >= 50 && raw <= 2000 ? ParamStatus::Ok : bad;
        case Param::HoldCurrentPct: return raw <= 100 ? ParamStatus::Ok : bad;
        case Param::Microsteps: return raw >= 1 && raw <= 256 && (raw & (raw - 1)) == 0 ? ParamStatus::Ok : bad;
        case Param::StepsPerTick: return f >= 0 && f <= 1000 ? ParamStatus::Ok : bad;  // NaN fails both
        case Param::MaxSpeed: return raw >= 1 && raw <= 65535 ? ParamStatus::Ok : bad;
        case Param::Acceleration: return raw >= 1 && raw <= 1000000 ? ParamStatus::Ok : bad;
        case Param::StallTolerance: return raw >= 1 && raw <= 1000000 ? ParamStatus::Ok : bad;
        case Param::PositionTolerance: return raw <= 4096 ? ParamStatus::Ok : bad;
        case Param::MaxCorrections: return raw <= 10 ? ParamStatus::Ok : bad;
        case Param::LimitsEnabled: return raw == 0 || p.limitMax >= p.limitMin ? ParamStatus::Ok : bad;
        case Param::LimitMin: return !p.limitsEnabled || s <= p.limitMax ? ParamStatus::Ok : bad;
        case Param::LimitMax: return !p.limitsEnabled || s >= p.limitMin ? ParamStatus::Ok : bad;
        case Param::VmMinMv: return raw <= 60000 ? ParamStatus::Ok : bad;
        default: return ParamStatus::Ok;
    }
}

size_t paramsSerialize(const Params& p, uint8_t* buf, size_t size) {
    size_t n = 0;
    for (const ParamInfo& info : TABLE) {
        if (!info.field || (info.flags & PF_READ_ONLY)) continue;
        if (n + 8 > size) break;
        mcan::putU16(buf + n, (uint16_t)info.id);
        mcan::putU16(buf + n + 2, 0);
        mcan::putU32(buf + n + 4, paramGet(p, info));
        n += 8;
    }
    return n;
}

void paramsDeserialize(Params& p, const uint8_t* buf, size_t len) {
    // Limits are checked against each other only after all values are in.
    bool limits = false;
    for (size_t i = 0; i + 8 <= len; i += 8) {
        const ParamInfo* info = paramFind(mcan::getU16(buf + i));
        if (!info || !info->field || (info->flags & PF_READ_ONLY)) continue;
        uint32_t raw = mcan::getU32(buf + i + 4);
        if (info->id == Param::LimitsEnabled) {
            limits = raw == 1;
            continue;
        }
        Params relaxed = p;
        relaxed.limitsEnabled = false;
        if (paramCheck(relaxed, *info, raw) == ParamStatus::Ok) paramSet(p, *info, raw);
    }
    p.limitsEnabled = limits && p.limitMax >= p.limitMin;
}

bool paramParse(const ParamInfo& info, const char* text, uint32_t& raw) {
    char* end = nullptr;
    switch (info.type) {
        case ParamType::Bool:
            if (!strcmp(text, "1") || !strcmp(text, "true") || !strcmp(text, "on")) raw = 1;
            else if (!strcmp(text, "0") || !strcmp(text, "false") || !strcmp(text, "off")) raw = 0;
            else return false;
            return true;
        case ParamType::U32: {
            if (text[0] == '-') return false;
            unsigned long v = strtoul(text, &end, 0);
            raw = (uint32_t)v;
            break;
        }
        case ParamType::I32: {
            long v = strtol(text, &end, 0);
            raw = (uint32_t)(int32_t)v;
            break;
        }
        case ParamType::F32: {
            float v = strtof(text, &end);
            memcpy(&raw, &v, 4);
            break;
        }
    }
    return end && end != text && *end == 0;
}

void paramFormat(const ParamInfo& info, uint32_t raw, char* buf, size_t size) {
    switch (info.type) {
        case ParamType::Bool: snprintf(buf, size, "%s", raw ? "true" : "false"); break;
        case ParamType::U32: snprintf(buf, size, "%lu", (unsigned long)raw); break;
        case ParamType::I32: snprintf(buf, size, "%ld", (long)(int32_t)raw); break;
        case ParamType::F32: {
            float f;
            memcpy(&f, &raw, 4);
            // integer and fraction printed separately: newlib-nano has no %f by default
            long ip = (long)f;
            long frac = lroundf(fabsf(f - (float)ip) * 1000000.0f);
            if (frac >= 1000000) {
                ip += f < 0 ? -1 : 1;
                frac -= 1000000;
            }
            snprintf(buf, size, "%s%ld.%06ld", (f < 0 && ip == 0) ? "-" : "", ip, frac);
            break;
        }
    }
}

}  // namespace node
