#pragma once
// =============================================================================
//  Motor node CAN protocol, version 0 (draft).
//
//  Shared by the node firmware and every host (the blinds panel, tools).
//  Header-only, no Arduino / HAL dependencies, C++11 or later.
//  The specification is PROTOCOL.md next to this directory; keep both in sync
//  and bump PROTOCOL_VERSION on any incompatible change.
//
//  Classic CAN 2.0A, 11-bit identifiers, 500 kbit/s. All multi-byte fields are
//  little-endian and are packed/unpacked with the put/get helpers below (no
//  reliance on struct layout).
// =============================================================================
#include <stdint.h>
#include <string.h>

namespace mcan {

constexpr uint8_t PROTOCOL_VERSION = 0;
constexpr uint32_t BITRATE = 500000;

// ------------------------------------------------------------------ CAN ids
// id = cmd << 6 | node. The command is in the high bits so that arbitration
// priority follows the command (ESTOP beats everything), not the node number.
constexpr uint8_t NODE_BITS = 6;
constexpr uint8_t NODE_MASK = 0x3F;
constexpr uint8_t NODE_RESERVED = 0x00;      // never used by a node (v1: UID-based id assignment)
constexpr uint8_t NODE_DEFAULT = 0x01;       // id of a node fresh from flashing
constexpr uint8_t NODE_BROADCAST = 0x3F;     // host -> all nodes
constexpr uint8_t NODE_MIN = 1, NODE_MAX = 62;

enum class Cmd : uint8_t {
    // priority order: lower value wins arbitration
    Estop = 0x00,          // H->N  0 B   immediate stop, coils off, error Estop
    Fault = 0x01,          // N->H  8 B   sent once when an error is raised
    Stop = 0x02,           // H->N  0 B   decelerate to a stop
    MoveAbs = 0x03,        // H->N  8 B   i32 target ticks, u16 vmax, u16 accel
    MoveRel = 0x04,        // H->N  8 B   i32 delta ticks (from current position), u16 vmax, u16 accel
    Jog = 0x05,            // H->N  8 B   like MoveRel, from the current target, ignores soft limits
    MoveVel = 0x06,        // H->N  6 B   i32 velocity ticks/s (signed), u16 accel
    SetArmed = 0x07,       // H->N  1 B   0 disarm (stop, coils off), 1 arm
    SetPosition = 0x08,    // H->N  4 B   i32: current position becomes this value (idle only)
    ClearError = 0x09,     // H->N  0 B
    Action = 0x0A,         // H->N  8 B   u8 Action, 3 B pad, u32 key (ACTION_KEY for guarded ones)
    ParamRead = 0x0B,      // H->N  2 B   u16 param id
    ParamWrite = 0x0C,     // H->N  8 B   u16 param id, u16 0, 4 B value
    ParamValue = 0x0D,     // N->H  8 B   u16 param id, u8 ParamStatus, u8 0, 4 B value
    Reserved0E = 0x0E,
    Bootloader = 0x0F,     // ids 0x3C0..0x3FF reserved for the bootloader
    Status = 0x10,         // N->H  8 B   i32 ticks, u8 State, u8 Error, u8 StatusFlags, u8 CmdResult
    Motion = 0x11,         // N->H  8 B   i32 target ticks, i16 velocity ticks/s (saturated), u16 raw angle
    Power = 0x12,          // N->H  8 B   u16 VM mV, i16 temp 0.1 C, u8 TEC, u8 REC, u8 CanFlags, u8 0
    Driver = 0x13,         // N->H  8 B   i32 motor microsteps, u16 SG_RESULT, u8 cs_actual, u8 DriverFlags
    Encoder = 0x14,        // N->H  8 B   u16 raw angle, u16 magnitude, u8 agc, u8 EncoderFlags, u16 I2C errors
    // 0x15..0x1D reserved
    HostHeartbeat = 0x1E,  // H->N  4 B   u8 protocol, u8 0, u16 host sequence (sent to NODE_BROADCAST)
    NodeHeartbeat = 0x1F,  // N->H  8 B   u8 protocol, u8 fw major, u8 fw minor, u8 fw patch, u32 uid hash
};

constexpr uint16_t makeId(Cmd cmd, uint8_t node) {
    return (uint16_t)(((uint16_t)cmd << NODE_BITS) | (node & NODE_MASK));
}
constexpr Cmd idCmd(uint16_t id) { return (Cmd)((id >> NODE_BITS) & 0x1F); }
constexpr uint8_t idNode(uint16_t id) { return (uint8_t)(id & NODE_MASK); }

// Expected payload length per command (0xFF = not defined / reserved).
inline uint8_t payloadLength(Cmd cmd) {
    switch (cmd) {
        case Cmd::Estop: return 0;
        case Cmd::Fault: return 8;
        case Cmd::Stop: return 0;
        case Cmd::MoveAbs: return 8;
        case Cmd::MoveRel: return 8;
        case Cmd::Jog: return 8;
        case Cmd::MoveVel: return 6;
        case Cmd::SetArmed: return 1;
        case Cmd::SetPosition: return 4;
        case Cmd::ClearError: return 0;
        case Cmd::Action: return 8;
        case Cmd::ParamRead: return 2;
        case Cmd::ParamWrite: return 8;
        case Cmd::ParamValue: return 8;
        case Cmd::Status: return 8;
        case Cmd::Motion: return 8;
        case Cmd::Power: return 8;
        case Cmd::Driver: return 8;
        case Cmd::Encoder: return 8;
        case Cmd::HostHeartbeat: return 4;
        case Cmd::NodeHeartbeat: return 8;
        default: return 0xFF;
    }
}

// --------------------------------------------------------------- enums
enum class State : uint8_t {
    Disarmed = 0,     // after boot or SetArmed(0): coils off, motion rejected, config allowed
    Idle = 1,         // armed, not moving (coils per hold_when_idle)
    Moving = 2,       // position or jog move, including settle/correct
    Velocity = 3,     // MoveVel running
    Calibrating = 4,  // Action::MeasureRatio running
    Error = 5,        // see Error; needs ClearError
};

enum class Error : uint8_t {
    None = 0,
    Stall = 1,           // encoder does not follow the motor
    EncoderLost = 2,     // AS5600 I2C failures
    NotCalibrated = 3,   // move needs steps_per_tick (Action::MeasureRatio)
    RatioFailed = 4,
    Estop = 5,
    HostTimeout = 6,     // no HostHeartbeat for heartbeat_timeout_ms while moving
    Overtemp = 7,        // TMC2209 ot flag or NTC above limit
    DriverFault = 8,     // short to GND / supply reported by the TMC2209
    Undervoltage = 9,    // VM below vm_min_mv
    DriverComm = 10,     // TMC2209 UART not answering
};

enum class CmdResult : uint8_t {
    Ok = 0,
    BadLength = 1,
    BadValue = 2,
    Disarmed = 3,        // motion command while Disarmed
    InError = 4,         // motion command while in Error
    NotCalibrated = 5,
    Busy = 6,            // e.g. SetPosition while moving
    LimitClamped = 7,    // accepted, target clamped to the soft limits
    BadKey = 8,          // guarded Action without ACTION_KEY
};

// StatusFlags (Status byte 6)
enum : uint8_t {
    SF_ARMED = 1 << 0,
    SF_COILS_ON = 1 << 1,
    SF_RATIO_OK = 1 << 2,      // steps_per_tick measured
    SF_LIMITS_ON = 1 << 3,     // soft limits enabled
    SF_ENCODER_OK = 1 << 4,
    SF_MAGNET_OK = 1 << 5,
    SF_VM_OK = 1 << 6,
    SF_DRIVER_OK = 1 << 7,     // TMC2209 UART link up
};

// CanFlags (Power byte 6)
enum : uint8_t { CF_ERROR_PASSIVE = 1 << 0, CF_BUS_OFF_SEEN = 1 << 1, CF_RX_OVERFLOW = 1 << 2 };

// DriverFlags (Driver byte 7), from TMC2209 DRV_STATUS
enum : uint8_t {
    DF_OTPW = 1 << 0, DF_OT = 1 << 1, DF_S2G = 1 << 2, DF_S2VS = 1 << 3,
    DF_OPEN_LOAD = 1 << 4, DF_STEALTH = 1 << 5, DF_STANDSTILL = 1 << 6, DF_DIAG = 1 << 7,
};

// EncoderFlags (Encoder byte 5), from AS5600 STATUS
enum : uint8_t { EF_MAGNET = 1 << 0, EF_TOO_WEAK = 1 << 1, EF_TOO_STRONG = 1 << 2, EF_REVERSED = 1 << 3 };

enum class Action : uint8_t {
    MeasureRatio = 1,    // ~2 motor turns and back; sets steps_per_tick, encoder_reversed
    SaveParams = 2,      // write RAM parameters to flash
    LoadDefaults = 3,    // guarded: RAM parameters back to defaults (not saved)
    Reboot = 4,          // guarded
    EnterBootloader = 5, // guarded
};
constexpr uint32_t ACTION_KEY = 0x444F4E4DUL;  // "MNOD" little-endian
constexpr bool actionGuarded(Action a) {
    return a == Action::LoadDefaults || a == Action::Reboot || a == Action::EnterBootloader;
}

enum class ParamStatus : uint8_t { Ok = 0, UnknownId = 1, ReadOnly = 2, OutOfRange = 3, Busy = 4 };

// ---------------------------------------------------------------- parameters
// Values travel as 4 raw bytes; the type says how to read them.
enum class ParamType : uint8_t { U32, I32, F32, Bool };

enum class Param : uint16_t {
    // identity / bus
    NodeId = 0x0001,            // U32 1..62, applies after reboot
    ArmOnBoot = 0x0002,         // Bool, default false
    HeartbeatTimeoutMs = 0x0003,// U32, 0 = off, default 1000
    TelemetryMovingMs = 0x0004, // U32, default 40 (25 Hz)
    TelemetryIdleMs = 0x0005,   // U32, default 500
    // driver
    RunCurrentMa = 0x0010,      // U32 50..2000, default 700
    HoldCurrentPct = 0x0011,    // U32 0..100, default 30
    Microsteps = 0x0012,        // U32 power of 2, 1..256, default 16
    StealthChop = 0x0013,       // Bool, default true
    HoldWhenIdle = 0x0014,      // Bool, default false
    MotorReversed = 0x0015,     // Bool, default false
    // encoder / servo
    EncoderReversed = 0x0020,   // Bool, set by MeasureRatio
    StepsPerTick = 0x0021,      // F32, set by MeasureRatio
    RatioMeasured = 0x0022,     // Bool, read-only
    MaxSpeed = 0x0023,          // U32 ticks/s, default for vmax = 0
    Acceleration = 0x0024,      // U32 ticks/s^2, default for accel = 0
    StallTolerance = 0x0025,    // U32 ticks of following error, default 600
    PositionTolerance = 0x0026, // U32 ticks, default 8
    MaxCorrections = 0x0027,    // U32, default 3
    // soft limits (MoveAbs/MoveRel/MoveVel clamp to them; Jog ignores them)
    LimitsEnabled = 0x0030,     // Bool, default false
    LimitMin = 0x0031,          // I32 ticks
    LimitMax = 0x0032,          // I32 ticks
    // supply
    VmMinMv = 0x0040,           // U32, default 9000; below it: Error::Undervoltage
    // read-only info
    FwVersion = 0x0050,         // U32 major<<16 | minor<<8 | patch
    UptimeS = 0x0051,           // U32
    Uid0 = 0x0052, Uid1 = 0x0053, Uid2 = 0x0054,  // U32, STM32 96-bit UID
};

// ------------------------------------------------------------ byte helpers
inline void putU16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
inline void putU32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
inline void putI16(uint8_t* p, int16_t v) { putU16(p, (uint16_t)v); }
inline void putI32(uint8_t* p, int32_t v) { putU32(p, (uint32_t)v); }
inline void putF32(uint8_t* p, float v) { uint32_t u; memcpy(&u, &v, 4); putU32(p, u); }
inline uint16_t getU16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
inline uint32_t getU32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
inline int16_t getI16(const uint8_t* p) { return (int16_t)getU16(p); }
inline int32_t getI32(const uint8_t* p) { return (int32_t)getU32(p); }
inline float getF32(const uint8_t* p) { uint32_t u = getU32(p); float v; memcpy(&v, &u, 4); return v; }
inline int16_t sat16(int32_t v) { return v > 32767 ? 32767 : (v < -32768 ? -32768 : (int16_t)v); }

// ------------------------------------------------------------------ frames
struct Frame {
    uint16_t id = 0;
    uint8_t len = 0;
    uint8_t data[8] = {0};
};

inline Frame frame(Cmd cmd, uint8_t node, uint8_t len) {
    Frame f;
    f.id = makeId(cmd, node);
    f.len = len;
    return f;
}

// true if the frame has the length its command requires
inline bool lengthOk(const Frame& f) { return payloadLength(idCmd(f.id)) == f.len; }

// --- host -> node
inline Frame encodeEstop(uint8_t node) { return frame(Cmd::Estop, node, 0); }
inline Frame encodeStop(uint8_t node) { return frame(Cmd::Stop, node, 0); }
inline Frame encodeClearError(uint8_t node) { return frame(Cmd::ClearError, node, 0); }

struct MoveArgs {
    int32_t ticks = 0;    // target (MoveAbs) or delta (MoveRel, Jog)
    uint16_t vmax = 0;    // ticks/s, 0 = MaxSpeed parameter
    uint16_t accel = 0;   // ticks/s^2, 0 = Acceleration parameter
};
inline Frame encodeMove(Cmd cmd, uint8_t node, const MoveArgs& a) {
    Frame f = frame(cmd, node, 8);
    putI32(f.data, a.ticks);
    putU16(f.data + 4, a.vmax);
    putU16(f.data + 6, a.accel);
    return f;
}
inline MoveArgs decodeMove(const Frame& f) {
    MoveArgs a;
    a.ticks = getI32(f.data);
    a.vmax = getU16(f.data + 4);
    a.accel = getU16(f.data + 6);
    return a;
}

struct VelArgs {
    int32_t velocity = 0;  // ticks/s, signed
    uint16_t accel = 0;    // ticks/s^2, 0 = Acceleration parameter
};
inline Frame encodeMoveVel(uint8_t node, const VelArgs& a) {
    Frame f = frame(Cmd::MoveVel, node, 6);
    putI32(f.data, a.velocity);
    putU16(f.data + 4, a.accel);
    return f;
}
inline VelArgs decodeMoveVel(const Frame& f) {
    VelArgs a;
    a.velocity = getI32(f.data);
    a.accel = getU16(f.data + 4);
    return a;
}

inline Frame encodeSetArmed(uint8_t node, bool armed) {
    Frame f = frame(Cmd::SetArmed, node, 1);
    f.data[0] = armed ? 1 : 0;
    return f;
}

inline Frame encodeSetPosition(uint8_t node, int32_t ticks) {
    Frame f = frame(Cmd::SetPosition, node, 4);
    putI32(f.data, ticks);
    return f;
}

inline Frame encodeAction(uint8_t node, Action a) {
    Frame f = frame(Cmd::Action, node, 8);
    f.data[0] = (uint8_t)a;
    putU32(f.data + 4, actionGuarded(a) ? ACTION_KEY : 0);
    return f;
}

inline Frame encodeParamRead(uint8_t node, Param p) {
    Frame f = frame(Cmd::ParamRead, node, 2);
    putU16(f.data, (uint16_t)p);
    return f;
}
inline Frame encodeParamWriteRaw(uint8_t node, Param p, uint32_t raw) {
    Frame f = frame(Cmd::ParamWrite, node, 8);
    putU16(f.data, (uint16_t)p);
    putU32(f.data + 4, raw);
    return f;
}
inline Frame encodeParamWrite(uint8_t node, Param p, float v) {
    uint32_t raw;
    memcpy(&raw, &v, 4);
    return encodeParamWriteRaw(node, p, raw);
}
inline Frame encodeParamWrite(uint8_t node, Param p, int32_t v) { return encodeParamWriteRaw(node, p, (uint32_t)v); }
inline Frame encodeParamWrite(uint8_t node, Param p, uint32_t v) { return encodeParamWriteRaw(node, p, v); }
inline Frame encodeParamWrite(uint8_t node, Param p, bool v) { return encodeParamWriteRaw(node, p, v ? 1u : 0u); }

inline Frame encodeHostHeartbeat(uint16_t seq) {
    Frame f = frame(Cmd::HostHeartbeat, NODE_BROADCAST, 4);
    f.data[0] = PROTOCOL_VERSION;
    putU16(f.data + 2, seq);
    return f;
}

// --- node -> host
struct ParamValueMsg {
    Param id = (Param)0;
    ParamStatus status = ParamStatus::Ok;
    uint32_t raw = 0;  // reinterpret per ParamType
};
inline Frame encodeParamValue(uint8_t node, const ParamValueMsg& m) {
    Frame f = frame(Cmd::ParamValue, node, 8);
    putU16(f.data, (uint16_t)m.id);
    f.data[2] = (uint8_t)m.status;
    putU32(f.data + 4, m.raw);
    return f;
}
inline ParamValueMsg decodeParamValue(const Frame& f) {
    ParamValueMsg m;
    m.id = (Param)getU16(f.data);
    m.status = (ParamStatus)f.data[2];
    m.raw = getU32(f.data + 4);
    return m;
}

struct StatusMsg {
    int32_t ticks = 0;
    State state = State::Disarmed;
    Error error = Error::None;
    uint8_t flags = 0;               // SF_*
    CmdResult lastResult = CmdResult::Ok;
};
inline Frame encodeStatus(uint8_t node, const StatusMsg& m) {
    Frame f = frame(Cmd::Status, node, 8);
    putI32(f.data, m.ticks);
    f.data[4] = (uint8_t)m.state;
    f.data[5] = (uint8_t)m.error;
    f.data[6] = m.flags;
    f.data[7] = (uint8_t)m.lastResult;
    return f;
}
inline StatusMsg decodeStatus(const Frame& f) {
    StatusMsg m;
    m.ticks = getI32(f.data);
    m.state = (State)f.data[4];
    m.error = (Error)f.data[5];
    m.flags = f.data[6];
    m.lastResult = (CmdResult)f.data[7];
    return m;
}

// Fault uses the Status layout, sent once at the moment the error is raised.
inline Frame encodeFault(uint8_t node, const StatusMsg& m) {
    Frame f = encodeStatus(node, m);
    f.id = makeId(Cmd::Fault, node);
    return f;
}

struct MotionMsg {
    int32_t target = 0;     // ticks
    int16_t velocity = 0;   // ticks/s, saturated
    uint16_t rawAngle = 0;  // 0..4095
};
inline Frame encodeMotion(uint8_t node, const MotionMsg& m) {
    Frame f = frame(Cmd::Motion, node, 8);
    putI32(f.data, m.target);
    putI16(f.data + 4, m.velocity);
    putU16(f.data + 6, m.rawAngle);
    return f;
}
inline MotionMsg decodeMotion(const Frame& f) {
    MotionMsg m;
    m.target = getI32(f.data);
    m.velocity = getI16(f.data + 4);
    m.rawAngle = getU16(f.data + 6);
    return m;
}

struct PowerMsg {
    uint16_t vmMv = 0;
    int16_t tempDeciC = 0;
    uint8_t tec = 0, rec = 0;
    uint8_t canFlags = 0;   // CF_*
};
inline Frame encodePower(uint8_t node, const PowerMsg& m) {
    Frame f = frame(Cmd::Power, node, 8);
    putU16(f.data, m.vmMv);
    putI16(f.data + 2, m.tempDeciC);
    f.data[4] = m.tec;
    f.data[5] = m.rec;
    f.data[6] = m.canFlags;
    return f;
}
inline PowerMsg decodePower(const Frame& f) {
    PowerMsg m;
    m.vmMv = getU16(f.data);
    m.tempDeciC = getI16(f.data + 2);
    m.tec = f.data[4];
    m.rec = f.data[5];
    m.canFlags = f.data[6];
    return m;
}

struct DriverMsg {
    int32_t microsteps = 0;  // motor position counter
    uint16_t sgResult = 0;
    uint8_t csActual = 0;
    uint8_t flags = 0;       // DF_*
};
inline Frame encodeDriver(uint8_t node, const DriverMsg& m) {
    Frame f = frame(Cmd::Driver, node, 8);
    putI32(f.data, m.microsteps);
    putU16(f.data + 4, m.sgResult);
    f.data[6] = m.csActual;
    f.data[7] = m.flags;
    return f;
}
inline DriverMsg decodeDriver(const Frame& f) {
    DriverMsg m;
    m.microsteps = getI32(f.data);
    m.sgResult = getU16(f.data + 4);
    m.csActual = f.data[6];
    m.flags = f.data[7];
    return m;
}

struct EncoderMsg {
    uint16_t rawAngle = 0;
    uint16_t magnitude = 0;
    uint8_t agc = 0;
    uint8_t flags = 0;       // EF_*
    uint16_t i2cErrors = 0;  // saturating counter since boot
};
inline Frame encodeEncoder(uint8_t node, const EncoderMsg& m) {
    Frame f = frame(Cmd::Encoder, node, 8);
    putU16(f.data, m.rawAngle);
    putU16(f.data + 2, m.magnitude);
    f.data[4] = m.agc;
    f.data[5] = m.flags;
    putU16(f.data + 6, m.i2cErrors);
    return f;
}
inline EncoderMsg decodeEncoder(const Frame& f) {
    EncoderMsg m;
    m.rawAngle = getU16(f.data);
    m.magnitude = getU16(f.data + 2);
    m.agc = f.data[4];
    m.flags = f.data[5];
    m.i2cErrors = getU16(f.data + 6);
    return m;
}

struct NodeHeartbeatMsg {
    uint8_t protocol = PROTOCOL_VERSION;
    uint8_t fwMajor = 0, fwMinor = 0, fwPatch = 0;
    uint32_t uidHash = 0;  // identifies the board even before a node id is assigned
};
inline Frame encodeNodeHeartbeat(uint8_t node, const NodeHeartbeatMsg& m) {
    Frame f = frame(Cmd::NodeHeartbeat, node, 8);
    f.data[0] = m.protocol;
    f.data[1] = m.fwMajor;
    f.data[2] = m.fwMinor;
    f.data[3] = m.fwPatch;
    putU32(f.data + 4, m.uidHash);
    return f;
}
inline NodeHeartbeatMsg decodeNodeHeartbeat(const Frame& f) {
    NodeHeartbeatMsg m;
    m.protocol = f.data[0];
    m.fwMajor = f.data[1];
    m.fwMinor = f.data[2];
    m.fwPatch = f.data[3];
    m.uidHash = getU32(f.data + 4);
    return m;
}

// FNV-1a over the 96-bit STM32 UID, used as uidHash.
inline uint32_t uidHash(uint32_t w0, uint32_t w1, uint32_t w2) {
    uint32_t h = 2166136261u;
    const uint32_t w[3] = {w0, w1, w2};
    for (int i = 0; i < 3; i++)
        for (int b = 0; b < 4; b++) {
            h ^= (uint8_t)(w[i] >> (8 * b));
            h *= 16777619u;
        }
    return h;
}

}  // namespace mcan
