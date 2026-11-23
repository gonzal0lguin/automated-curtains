#include "console.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace node {

using mcan::Cmd;
using mcan::CmdResult;

const char* stateName(mcan::State s) {
    static const char* const n[] = {"Disarmed", "Idle", "Moving", "Velocity", "Calibrating", "Error"};
    return (uint8_t)s < 6 ? n[(uint8_t)s] : "?";
}

const char* errorName(mcan::Error e) {
    static const char* const n[] = {"None",     "Stall",    "EncoderLost", "NotCalibrated", "RatioFailed", "Estop",
                                    "HostTimeout", "Overtemp", "DriverFault", "Undervoltage", "DriverComm"};
    return (uint8_t)e < 11 ? n[(uint8_t)e] : "?";
}

const char* resultName(CmdResult r) {
    static const char* const n[] = {"Ok",   "BadLength", "BadValue",     "Disarmed", "InError",
                                    "NotCalibrated", "Busy", "LimitClamped", "BadKey"};
    return (uint8_t)r < 9 ? n[(uint8_t)r] : "?";
}

static const char* paramStatusName(mcan::ParamStatus s) {
    static const char* const n[] = {"Ok", "UnknownId", "ReadOnly", "OutOfRange", "Busy"};
    return (uint8_t)s < 5 ? n[(uint8_t)s] : "?";
}

void Console::printf(const char* fmt, ...) {
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    out_.write(buf);
}

void Console::feed(char c) {
    if (c == '\r' || c == '\n') {
        if (len_ == 0) return;
        line_[len_] = 0;
        len_ = 0;
        execute(line_);
        return;
    }
    if (c == 0x08 || c == 0x7F) {
        if (len_) len_--;
        return;
    }
    if (len_ < sizeof(line_) - 1) line_[len_++] = c;
}

void Console::result(CmdResult r) { printf("%s\r\n", resultName(r)); }

void Console::status() {
    mcan::StatusMsg s = node_.status();
    printf("node %u  state %s  error %s  pos %ld  target %ld  steps %ld\r\n", node_.nodeId(), stateName(s.state),
           errorName(s.error), (long)s.ticks, (long)node_.target(), (long)node_.stepPosition());
    printf("armed %d coils %d ratio %d limits %d encoder %d magnet %d vm_ok %d driver %d\r\n",
           !!(s.flags & mcan::SF_ARMED), !!(s.flags & mcan::SF_COILS_ON), !!(s.flags & mcan::SF_RATIO_OK),
           !!(s.flags & mcan::SF_LIMITS_ON), !!(s.flags & mcan::SF_ENCODER_OK), !!(s.flags & mcan::SF_MAGNET_OK),
           !!(s.flags & mcan::SF_VM_OK), !!(s.flags & mcan::SF_DRIVER_OK));
    int t = node_.tempDeciC();
    printf("vm %lu mV  temp %d.%d C  i2c errors %u  last %s\r\n", (unsigned long)node_.vmMv(), t / 10,
           (t < 0 ? -t : t) % 10, node_.i2cErrors(), resultName(s.lastResult));
}

void Console::paramReply(const mcan::ParamValueMsg& m) {
    const ParamInfo* info = paramFind((uint16_t)m.id);
    if (!info) {
        printf("%s\r\n", paramStatusName(m.status));
        return;
    }
    char v[24];
    paramFormat(*info, m.raw, v, sizeof(v));
    if (m.status == mcan::ParamStatus::Ok) printf("%s = %s\r\n", info->name, v);
    else printf("%s (%s = %s)\r\n", paramStatusName(m.status), info->name, v);
}

void Console::listParams() {
    size_t n;
    const ParamInfo* t = paramTable(n);
    for (size_t i = 0; i < n; i++) paramReply(node_.paramRead((uint16_t)t[i].id));
}

void Console::driver() {
    const DriverStatus& d = node_.driverStatus();
    printf("DRV_STATUS 0x%08lx  SG_RESULT %u  CS %u  flags 0x%02x\r\n", (unsigned long)d.drvStatus, d.sgResult,
           d.csActual(), d.flags());
    const EncoderDiag& e = node_.encoderDiag();
    printf("AS5600 status 0x%02x  agc %u  magnitude %u\r\n", e.status, e.agc, e.magnitude);
}

static bool parseInt(const char* s, long& v) {
    if (!s) return false;
    char* end;
    v = strtol(s, &end, 0);
    return end != s && *end == 0;
}

void Console::execute(char* line) {
    char* argv[5] = {nullptr};
    int argc = 0;
    for (char* tok = strtok(line, " \t"); tok && argc < 5; tok = strtok(nullptr, " \t")) argv[argc++] = tok;
    if (argc == 0) return;
    const char* cmd = argv[0];
    const uint8_t id = node_.nodeId();
    long a = 0, b = 0, c = 0;
    const bool hasA = argc > 1 && parseInt(argv[1], a);
    if (argc > 2) parseInt(argv[2], b);
    if (argc > 3) parseInt(argv[3], c);

    if (!strcmp(cmd, "help")) {
        out_.write(
            "status | params | get <name> | set <name> <value> | save | defaults\r\n"
            "arm | disarm | move <ticks> [vmax] [accel] | rel <ticks> [vmax] [accel] | jog <ticks>\r\n"
            "vel <ticks/s> [accel] | stop | estop | clear | zero [ticks] | ratio\r\n"
            "node_id <1..62> | driver | reboot | dfu\r\n");
    } else if (!strcmp(cmd, "status")) {
        status();
    } else if (!strcmp(cmd, "params")) {
        listParams();
    } else if (!strcmp(cmd, "get") && argc == 2) {
        const ParamInfo* info = paramFind(argv[1]);
        if (!info) out_.write("unknown parameter\r\n");
        else paramReply(node_.paramRead((uint16_t)info->id));
    } else if (!strcmp(cmd, "set") && argc == 3) {
        const ParamInfo* info = paramFind(argv[1]);
        uint32_t raw;
        if (!info) out_.write("unknown parameter\r\n");
        else if (!paramParse(*info, argv[2], raw)) out_.write("bad value\r\n");
        else paramReply(node_.paramWrite((uint16_t)info->id, raw));
    } else if (!strcmp(cmd, "save")) {
        frame(mcan::encodeAction(id, mcan::Action::SaveParams));
    } else if (!strcmp(cmd, "defaults")) {
        frame(mcan::encodeAction(id, mcan::Action::LoadDefaults));
    } else if (!strcmp(cmd, "arm") || !strcmp(cmd, "disarm")) {
        frame(mcan::encodeSetArmed(id, cmd[0] == 'a'));
    } else if ((!strcmp(cmd, "move") || !strcmp(cmd, "rel") || !strcmp(cmd, "jog")) && hasA) {
        mcan::MoveArgs m;
        m.ticks = (int32_t)a;
        m.vmax = (uint16_t)(b < 0 ? 0 : (b > 65535 ? 65535 : b));
        m.accel = (uint16_t)(c < 0 ? 0 : (c > 65535 ? 65535 : c));
        Cmd k = cmd[0] == 'm' ? Cmd::MoveAbs : (cmd[0] == 'r' ? Cmd::MoveRel : Cmd::Jog);
        frame(mcan::encodeMove(k, id, m));
    } else if (!strcmp(cmd, "vel") && hasA) {
        mcan::VelArgs v;
        v.velocity = (int32_t)a;
        v.accel = (uint16_t)(b < 0 ? 0 : (b > 65535 ? 65535 : b));
        frame(mcan::encodeMoveVel(id, v));
    } else if (!strcmp(cmd, "stop")) {
        frame(mcan::encodeStop(id));
    } else if (!strcmp(cmd, "estop")) {
        frame(mcan::encodeEstop(id));
    } else if (!strcmp(cmd, "clear")) {
        frame(mcan::encodeClearError(id));
    } else if (!strcmp(cmd, "zero")) {
        frame(mcan::encodeSetPosition(id, hasA ? (int32_t)a : 0));
    } else if (!strcmp(cmd, "ratio")) {
        frame(mcan::encodeAction(id, mcan::Action::MeasureRatio));
    } else if (!strcmp(cmd, "node_id") && hasA) {
        mcan::ParamValueMsg m = node_.paramWrite((uint16_t)mcan::Param::NodeId, (uint32_t)a);
        paramReply(m);
        if (m.status == mcan::ParamStatus::Ok) {
            out_.write(node_.saveParams() ? "saved; applies after reboot\r\n" : "save failed\r\n");
        }
    } else if (!strcmp(cmd, "driver")) {
        driver();
    } else if (!strcmp(cmd, "reboot")) {
        frame(mcan::encodeAction(id, mcan::Action::Reboot));
    } else if (!strcmp(cmd, "dfu")) {
        frame(mcan::encodeAction(id, mcan::Action::EnterBootloader));
    } else {
        out_.write("? (help)\r\n");
    }
}

}  // namespace node
