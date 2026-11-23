# Motor node CAN protocol, v0 (draft)

The bus protocol between a **host** (the blinds panel, a PC tool) and one or
more **motor nodes** (STM32G0B1 + TMC2209 + AS5600). The reference
implementation is [`src/motor_can_protocol.h`](src/motor_can_protocol.h), a
header-only C++11 library used by both sides. This document and the header
must always agree. When they disagree, it's a bug, and the header is what
gets compiled.

v0 is a draft. It can change without notice until the first node firmware
ships (validated on hardware in phase 5). After that, the [versioning rule](#versioning) applies.

## Bus

| Item | Value |
|---|---|
| Frame format | Classic CAN 2.0A, 11-bit identifiers, data frames only (no RTR) |
| Bit rate | 500 kbit/s (`BITRATE`) |
| Payload | 0 to 8 bytes. Each command has a fixed length (see the frame table) |
| Byte order | Little-endian for every multi-byte field. Floats are IEEE-754 binary32 |
| Termination | 120 Ω at each physical end of the bus (split termination on the node, solder jumper) |

The node checks the frame length against the command's fixed length. If the
length is wrong, the node ignores the command and answers with a Status frame
whose `CmdResult` is `BadLength`.

## Identifiers

```
 bit 10                 6 5                 0
    ┌───────────────────┬───────────────────┐
    │  cmd (5 bits)     │  node (6 bits)    │     id = cmd << 6 | node
    └───────────────────┴───────────────────┘
```

- **The command is in the high bits.** On CAN, the lowest identifier wins
  arbitration, so priority follows the command, whatever the node number.
  `Estop` to node 62 (`0x03E`) beats `Stop` to node 1 (`0x081`). Telemetry
  (`0x10` and up) and heartbeats come last.
- **The node field is the node's address in both directions.** A host sends
  commands to the node's address, and the node replies with its own address.
  The direction is fixed by the command, so a host and a node never send the
  same identifier.
- **Node addresses:**

  | Value | Meaning |
  |---|---|
  | `0x00` | Reserved. Never used by a node. v1 may use it for assigning ids by UID |
  | `0x01` | Default address of a freshly flashed node (`NODE_DEFAULT`) |
  | `0x01`–`0x3E` | Valid node addresses (`NODE_MIN`..`NODE_MAX`, 62 nodes) |
  | `0x3F` | Broadcast, host to all nodes (`NODE_BROADCAST`) |

- **Bootloader range.** Command `0x0F`, which covers ids `0x3C0`–`0x3FF`, is
  reserved for the bootloader. A running application never acts on these
  ids. A node that is being updated can therefore never send something that
  another node reads as a motion command. The bootloader protocol inside this
  range is defined with the node firmware (phase 2).
- Commands `0x0E` and `0x15`–`0x1D` are reserved. A node ignores them, with no
  reply.

A node's acceptance filter needs only two rules:
`(id & 0x3F) == own address` or `(id & 0x3F) == 0x3F`.

## Units

The node knows nothing about blinds. Positions are **encoder ticks**: 4096
per revolution of the AS5600 shaft, counted multi-turn as a signed 32-bit
value. Speeds are in ticks/s, and accelerations in ticks/s². The host maps
ticks to whatever its application means (percent open, millimetres). The
node converts ticks to motor steps using the measured `steps_per_tick`
ratio.

## Frames

H→N means host to node, and N→H means node to host. Byte offsets are within
the 8-byte payload.

### Commands (host to node)

| cmd | Name | Len | Payload | Notes |
|---|---|---|---|---|
| `0x00` | Estop | 0 | — | Immediate stop, coils off, `Error::Estop`. Allowed in any state, also broadcast |
| `0x02` | Stop | 0 | — | Decelerate to a stop, stay armed. Also broadcast |
| `0x03` | MoveAbs | 8 | `[0..3]` i32 target ticks, `[4..5]` u16 vmax, `[6..7]` u16 accel | Clamped to the soft limits if they're on (result `LimitClamped`) |
| `0x04` | MoveRel | 8 | `[0..3]` i32 delta ticks, `[4..5]` u16 vmax, `[6..7]` u16 accel | Delta from the current *position*. Clamped like MoveAbs |
| `0x05` | Jog | 8 | Same as MoveRel | Delta from the current *target*, so repeated jogs add up. **Ignores the soft limits**, so it's used to find the ends |
| `0x06` | MoveVel | 6 | `[0..3]` i32 velocity ticks/s (signed), `[4..5]` u16 accel | Runs until Stop or another move. With soft limits on it runs as a position move to the limit in that direction (state Moving), or answers `LimitClamped` if already within `position_tolerance` of it |
| `0x07` | SetArmed | 1 | `[0]` u8: 0 = disarm, 1 = arm | Disarm stops the motor and turns the coils off. Arming answers `Busy` while VM is below `vm_min_mv`, `InError` in Error, and raises `DriverComm` if the driver can't be configured |
| `0x08` | SetPosition | 4 | `[0..3]` i32 ticks | The current position becomes this value. Only when not moving, otherwise `Busy` |
| `0x09` | ClearError | 0 | — | Error → Disarmed (or Idle if `arm_on_boot`) once the cause is gone |
| `0x0A` | Action | 8 | `[0]` u8 Action, `[1..3]` 0, `[4..7]` u32 key | Guarded actions need `key = ACTION_KEY`, otherwise `BadKey` |
| `0x0B` | ParamRead | 2 | `[0..1]` u16 param id | Answered by ParamValue |
| `0x0C` | ParamWrite | 8 | `[0..1]` u16 param id, `[2..3]` 0, `[4..7]` value | Answered by ParamValue (with the value now in effect) |
| `0x1E` | HostHeartbeat | 4 | `[0]` u8 protocol version, `[1]` 0, `[2..3]` u16 sequence | Always to broadcast (`0x3F`) |

In the move commands, `vmax = 0` and `accel = 0` mean "use the `max_speed` or
`acceleration` parameter". Motion commands (MoveAbs, MoveRel, Jog, MoveVel)
are rejected with `Disarmed`, `InError` or `NotCalibrated` when they can't
run. A new move replaces the current one, blending from the current
velocity. Any motion command from the bus also counts as a host heartbeat.

Every command addressed to the node (its own address or broadcast) gets a
Status reply carrying `CmdResult`, except HostHeartbeat (no reply) and
ParamRead/ParamWrite (answered by ParamValue). Frames with node-to-host,
reserved or bootloader command ids are ignored without a reply.

### Replies and telemetry (node to host)

| cmd | Name | Len | Payload |
|---|---|---|---|
| `0x01` | Fault | 8 | Same layout as Status. Sent once when an error is raised |
| `0x0D` | ParamValue | 8 | `[0..1]` u16 param id, `[2]` u8 ParamStatus, `[3]` 0, `[4..7]` value |
| `0x10` | Status | 8 | `[0..3]` i32 position ticks, `[4]` u8 State, `[5]` u8 Error, `[6]` u8 StatusFlags, `[7]` u8 CmdResult of the last command |
| `0x11` | Motion | 8 | `[0..3]` i32 target ticks, `[4..5]` i16 velocity ticks/s (saturated to ±32767), `[6..7]` u16 raw angle 0..4095 |
| `0x12` | Power | 8 | `[0..1]` u16 VM in mV, `[2..3]` i16 board temperature in 0.1 °C, `[4]` u8 CAN TEC, `[5]` u8 CAN REC, `[6]` u8 CanFlags, `[7]` 0 |
| `0x13` | Driver | 8 | `[0..3]` i32 motor position in microsteps, `[4..5]` u16 SG_RESULT, `[6]` u8 CS_ACTUAL, `[7]` u8 DriverFlags |
| `0x14` | Encoder | 8 | `[0..1]` u16 raw angle, `[2..3]` u16 magnitude, `[4]` u8 AGC, `[5]` u8 EncoderFlags, `[6..7]` u16 I2C error count (saturating, since boot) |
| `0x1F` | NodeHeartbeat | 8 | `[0]` u8 protocol version, `[1..3]` u8 firmware major, minor, patch, `[4..7]` u32 UID hash |

The UID hash is 32-bit FNV-1a over the 12 bytes of the STM32 96-bit UID
(words 0, 1, 2, each little-endian). See `uidHash()`. It tells boards apart
even when two of them have the same node address.

## Enumerations

**State** (Status byte 4)

| Value | State | Meaning |
|---|---|---|
| 0 | Disarmed | After boot or SetArmed(0). Coils off, motion rejected, parameter writes allowed |
| 1 | Idle | Armed, not moving. Coils are held if `hold_when_idle` is set |
| 2 | Moving | Position move or jog, including the final settle and correction |
| 3 | Velocity | MoveVel running |
| 4 | Calibrating | `Action::MeasureRatio` running |
| 5 | Error | See Error. Needs ClearError |

**Error** (Status byte 5)

| Value | Error | Raised when |
|---|---|---|
| 0 | None | |
| 1 | Stall | Following error above `stall_tolerance` (the encoder doesn't follow the motor) |
| 2 | EncoderLost | AS5600 I2C keeps failing |
| 3 | NotCalibrated | A move needs `steps_per_tick`. Run `Action::MeasureRatio` |
| 4 | RatioFailed | MeasureRatio got an implausible ratio or no encoder movement |
| 5 | Estop | An Estop was received |
| 6 | HostTimeout | No HostHeartbeat for `heartbeat_timeout_ms` while moving |
| 7 | Overtemp | TMC2209 `ot` flag, or the board NTC is above its limit |
| 8 | DriverFault | TMC2209 reports a short to GND or to the supply |
| 9 | Undervoltage | VM below `vm_min_mv` |
| 10 | DriverComm | TMC2209 UART not answering |

**CmdResult** (Status byte 7, the result of the last command received)

| Value | Result | |
|---|---|---|
| 0 | Ok | |
| 1 | BadLength | Payload length doesn't match the command |
| 2 | BadValue | Field out of range (unknown Action, SetArmed not 0 or 1, …) |
| 3 | Disarmed | Motion command while Disarmed |
| 4 | InError | Motion command while in Error |
| 5 | NotCalibrated | Move before MeasureRatio |
| 6 | Busy | For example, SetPosition while moving |
| 7 | LimitClamped | Accepted, but the target was clamped to the soft limits |
| 8 | BadKey | Guarded Action without `ACTION_KEY` |

**StatusFlags** (Status byte 6)

| Bit | Flag | Set when |
|---|---|---|
| 0 | `SF_ARMED` | Armed |
| 1 | `SF_COILS_ON` | Driver enabled |
| 2 | `SF_RATIO_OK` | `steps_per_tick` has been measured |
| 3 | `SF_LIMITS_ON` | Soft limits enabled |
| 4 | `SF_ENCODER_OK` | AS5600 answering |
| 5 | `SF_MAGNET_OK` | Magnet detected, and neither too weak nor too strong |
| 6 | `SF_VM_OK` | VM at or above `vm_min_mv` |
| 7 | `SF_DRIVER_OK` | TMC2209 UART link up |

**CanFlags** (Power byte 6): bit 0 `CF_ERROR_PASSIVE`, bit 1
`CF_BUS_OFF_SEEN` (latched since boot), bit 2 `CF_RX_OVERFLOW` (latched since
boot).

**DriverFlags** (Driver byte 7, from TMC2209 DRV_STATUS and the DIAG pin):
bit 0 `DF_OTPW`, 1 `DF_OT`, 2 `DF_S2G` (short to GND, either phase), 3
`DF_S2VS` (short to supply, either phase), 4 `DF_OPEN_LOAD` (either phase), 5
`DF_STEALTH`, 6 `DF_STANDSTILL`, 7 `DF_DIAG`.

**EncoderFlags** (Encoder byte 5, from the AS5600 STATUS register): bit 0
`EF_MAGNET` (MD), 1 `EF_TOO_WEAK` (ML), 2 `EF_TOO_STRONG` (MH), 3
`EF_REVERSED` (`encoder_reversed` is in effect).

**Action** (Action byte 0)

| Value | Action | Guarded | Effect |
|---|---|---|---|
| 1 | MeasureRatio | no | About 2 motor turns out and back. Sets `steps_per_tick` and `encoder_reversed`. Needs Idle |
| 2 | SaveParams | no | Write the RAM parameters to flash. Not while moving |
| 3 | LoadDefaults | yes | RAM parameters back to defaults (not saved until SaveParams) |
| 4 | Reboot | yes | |
| 5 | EnterBootloader | yes | Reboot into the CAN/USB bootloader |

`ACTION_KEY` is `0x444F4E4D` (the bytes `"MNOD"` on the wire). The key keeps a
corrupted or misaddressed frame from resetting or rebooting a node.

**ParamStatus** (ParamValue byte 2): 0 Ok, 1 UnknownId, 2 ReadOnly, 3
OutOfRange (the value wasn't applied, and the frame carries the current
value), 4 Busy (the parameter can't change in this state, for example while
moving).

## Parameters

Parameters are 4 raw bytes, read according to their type: U32, I32, F32, or
Bool (U32 0 or 1). Writes take effect in RAM immediately unless the table
says otherwise. They survive a reboot only after `Action::SaveParams`.

| Id | Name | Type | Default | Range / notes |
|---|---|---|---|---|
| `0x0001` | node_id | U32 | 1 | 1..62. Applies after save and reboot |
| `0x0002` | arm_on_boot | Bool | false | |
| `0x0003` | heartbeat_timeout_ms | U32 | 1000 | 0 = off |
| `0x0004` | telemetry_moving_ms | U32 | 40 | Telemetry period while moving (25 Hz) |
| `0x0005` | telemetry_idle_ms | U32 | 500 | Telemetry period otherwise (2 Hz). 0 = only on change |
| `0x0010` | run_current_ma | U32 | 700 | 50..2000, RMS |
| `0x0011` | hold_current_pct | U32 | 30 | 0..100, percent of the run current |
| `0x0012` | microsteps | U32 | 16 | Power of two, 1..256. Not while moving |
| `0x0013` | stealthchop | Bool | true | false = SpreadCycle |
| `0x0014` | hold_when_idle | Bool | false | Keep the coils on in Idle |
| `0x0015` | motor_reversed | Bool | false | |
| `0x0020` | encoder_reversed | Bool | false | Set by MeasureRatio |
| `0x0021` | steps_per_tick | F32 | 0 (not measured) | Set by MeasureRatio. Writing a value > 0 also marks the ratio measured |
| `0x0022` | ratio_measured | Bool | false | Read-only |
| `0x0023` | max_speed | U32 | 4096 | ticks/s. Used when vmax = 0 |
| `0x0024` | acceleration | U32 | 8192 | ticks/s². Used when accel = 0 |
| `0x0025` | stall_tolerance | U32 | 600 | Ticks of following error before Stall |
| `0x0026` | position_tolerance | U32 | 8 | Ticks. A move ends within this distance of its target |
| `0x0027` | max_corrections | U32 | 3 | Correction moves after a move before giving up (Stall) |
| `0x0030` | limits_enabled | Bool | false | |
| `0x0031` | limit_min | I32 | 0 | Ticks |
| `0x0032` | limit_max | I32 | 0 | Ticks. Must be ≥ limit_min when limits are enabled |
| `0x0040` | vm_min_mv | U32 | 9000 | Below it: Undervoltage |
| `0x0050` | fw_version | U32 | — | Read-only, `major << 16 \| minor << 8 \| patch` |
| `0x0051` | uptime_s | U32 | — | Read-only |
| `0x0052`–`0x0054` | uid0..uid2 | U32 | — | Read-only, STM32 96-bit UID |

Ids are grouped by subsystem (`0x00xx` bus, `0x001x` driver, `0x002x`
encoder and servo, `0x003x` limits, `0x004x` supply, `0x005x` info). New
parameters take free ids in their group.

## Behaviour

### Telemetry

- **Status** is sent right after every command the node accepts or rejects,
  with `CmdResult` set. That's the acknowledgement: a host that sent a command
  waits for the next Status from that node. Status is also sent periodically.
- **Periodic set:** Status and Motion are sent every `telemetry_moving_ms`
  (25 Hz) while Moving, Velocity or Calibrating, and every
  `telemetry_idle_ms` (2 Hz) in the other states. Power, Driver and Encoder
  are sent every `telemetry_idle_ms` in every state.
- **Fault** is sent once when an error is raised (Status layout, `Error`
  set). It's not repeated, because periodic Status keeps reporting the error.
- **NodeHeartbeat** is sent once at boot and then at 1 Hz, in every state.
- Bus load: an 8-byte frame takes about 0.25 ms at 500 kbit/s. A moving node
  sends about 56 frames/s (Status and Motion at 25 Hz, plus 3 slow frames at 2
  Hz and the heartbeat), which is about 1.4 % of the bus.

### Heartbeat and timeouts

- The host sends **HostHeartbeat** to broadcast at least every
  `heartbeat_timeout_ms / 3` (the panel sends it every 250 ms). The sequence
  number counts up and wraps.
- If a node is Moving, Velocity or Calibrating and sees no HostHeartbeat for
  `heartbeat_timeout_ms`, it decelerates to a stop and raises
  `Error::HostTimeout`. A node at rest ignores missing heartbeats. A node
  never moves on its own.
- If the protocol version in a HostHeartbeat differs from the node's, the
  node rejects motion commands with `BadValue` until it sees a heartbeat with
  a matching version.
- The host treats a node as gone after 3 s without NodeHeartbeat.

### Node addresses

- The address is `node_id` plus the ID jumpers: ID0 closed (to GND) adds 1,
  ID1 closed adds 2, and the sum is clamped to 62. Identical nodes can then
  share one saved `node_id` and differ only by jumpers.
- A freshly flashed node with no jumpers answers at address 1
  (`NODE_DEFAULT`).
- To set the address, either:
  - use the node's USB console (`node_id <n>`, then save), or
  - with **only that node on the bus**, send ParamWrite `node_id` to address
    1, then `Action::SaveParams`, then `Action::Reboot`.
- If two nodes share an address, their NodeHeartbeat UID hashes differ, so a
  host can detect and report the clash. Assigning addresses by UID over the
  bus (using reserved address 0) is planned for v1.

### Arming and errors

- After boot, a node is Disarmed, or Idle if `arm_on_boot` is set.
- Estop works in every state and on broadcast. Getting out of it takes
  ClearError, then SetArmed(1).
- ClearError fails (`Busy`) while the cause is still present, such as an
  undervoltage or a missing magnet.
- Undervoltage, Overtemp and DriverComm are only raised while armed; a
  disarmed node just reports the measurements.

## Versioning

- `PROTOCOL_VERSION` (currently 0) is sent in HostHeartbeat and
  NodeHeartbeat.
- **Compatible changes keep the version:** new commands in reserved slots,
  new parameters, new enum values, new flag bits, or using a padding byte that
  used to be 0. Receivers must ignore unknown commands and flag bits, and
  answer unknown parameters with `UnknownId`.
- **Incompatible changes bump the version:** changing an existing frame's
  layout, length or meaning, renumbering an id, or changing units.
- `PROTOCOL.md` and `motor_can_protocol.h` change in the same commit, and
  `test/test_protocol.cpp` must pass:

  ```sh
  cd test && g++ -std=c++11 -Wall -Wextra -Wpedantic -Werror -I../src test_protocol.cpp -o /tmp/t && /tmp/t
  ```
