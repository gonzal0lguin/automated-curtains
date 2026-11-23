#pragma once
// Motor node on the CAN bus (protocol in motor-node/protocol). The node runs
// the closed loop; this side translates the blind commands, keeps the node
// configured from Settings and mirrors its telemetry.
//
// Ownership of the settings in this mode:
//  - pushed to the node: current, microsteps, stealthChop, hold, motor
//    direction, tolerances, speeds (converted to ticks/s) and the calibrated
//    range as soft limits;
//  - read from the node: stepsPerTick, ratioMeasured, encoderReversed (set by
//    the node's ratio measurement; editing them on the panel has no effect).
#include <motor_can_protocol.h>

#include "motor_axis.h"
#include "settings.h"
#include "twai_port.h"

class CanAxis : public MotorAxis {
public:
    // silentPin: transceiver S pin, powerPin: bus VM switch (high = node on); -1 = not wired
    CanAxis(int txPin, int rxPin, int silentPin, int powerPin, uint8_t nodeId)
        : _tx(txPin), _rx(rxPin), _silent(silentPin), _power(powerPin), _node(nodeId) {}
    bool begin() override;
    void poll() override;
    void update() override {}
    void moveTo(int32_t ticks, uint16_t durationS) override;
    void jog(int32_t deltaTicks) override;
    void stop() override;
    void measureRatio() override;
    void clearError() override;
    AxisStatus status() override;
    String driverReport() override;
    const char* name() const override { return "can"; }

    static constexpr uint32_t HEARTBEAT_MS = 250;   // HostHeartbeat period
    static constexpr uint32_t OFFLINE_MS = 3000;    // no NodeHeartbeat: node gone

private:
    struct Telemetry {
        bool online = false, compatible = true;
        mcan::NodeHeartbeatMsg hb;
        mcan::StatusMsg status;
        mcan::MotionMsg motion;
        mcan::PowerMsg power;
        mcan::DriverMsg driver;
        mcan::EncoderMsg encoder;
        bool haveEncoder = false;
        CanStats bus;
    };

    // one entry per parameter the panel keeps in sync
    struct Synced {
        mcan::Param id;
        uint32_t confirmed;
        bool known;      // confirmed holds the node's value
        uint32_t sentMs; // 0 = not waiting for an answer
    };

    void handleFrame(const mcan::Frame& f);
    void onStatus(const mcan::StatusMsg& s, bool fault);
    void onParam(const mcan::ParamValueMsg& m);
    void onEncoderDirection(bool reversed);
    void goOnline();
    void goOffline();
    void syncParams(uint32_t now);
    uint32_t desired(mcan::Param id) const;
    void readNodeRatio();
    bool sendMove(mcan::Cmd cmd, int32_t ticks, uint32_t vSteps, uint32_t aSteps);
    bool send(const mcan::Frame& f);
    uint16_t toTicks(uint32_t steps) const;

    int _tx, _rx, _silent, _power;
    uint8_t _node;
    TwaiPort _port;
    Settings _cfg;
    uint32_t _cfgRev = 0;

    Telemetry _t;                    // motion task only
    Telemetry _shared;               // copy for driverReport()
    SemaphoreHandle_t _mtx = nullptr;

    uint32_t _lastHbTx = 0, _lastNodeHb = 0, _lastArm = 0, _lastShare = 0;
    uint16_t _hbSeq = 0;
    bool _pending = false;           // command sent, waiting for the node to act on it
    bool _pendingRatio = false;      // ... and it was MeasureRatio
    uint32_t _pendingMs = 0;
    AxisError _localError = AxisError::None;  // command rejected by the node
    bool _wasCalibrating = false;
    int8_t _knownReversed = -1;      // node's encoder_reversed, -1 = not seen yet
    int32_t _target = 0;
    uint32_t _moveStartMs = 0, _etaMs = 0;
    Synced _sync[14];
    uint8_t _syncCount = 0;
};
