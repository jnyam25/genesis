# ESP32 station nodes

The bill of materials ([bom.md](bom.md)) budgets **two ESP32 boards**, linked to the Micro850 PLC **wirelessly** through an access point on the control switch. On this conveyor they run the stations that are awkward for a PLC: the colour scanner, the robotic arm that lifts a lid and places it (the press cylinder seats it), and the sort height sensor. The scanner-node firmware can also step a label applicator, which this conveyor does not have. Both are **Modbus TCP clients** of the PLC.

**The PLC makes every decision.** A node executes one PLC request at a time and reports what happened; it never validates a recipe, classifies a bottle, retries, or decides what the arm does next. The PLC validates the raw barcode text, classifies the measured bottle height, sequences the arm, and latches a fault (stopping the line) when a node fails or goes silent ([micro850-plc.md](micro850-plc.md)).

| Node | Job | Writes | Reads |
| --- | --- | --- | --- |
| **ESP32 #1 scanner node** (line entry) | Apply the label; read the can's colour marker and forward the recipe text configured for that colour | `Scan.Status` 302, `Scan.Length` 303, `Scan.Text1..32` 304–335, then `Scan.Done` 301; `Station.LabelDone` 422; `Station.ScannerNodeFaults` 431; `Field.ScannerNodeHeartbeat` 411 | `Sys.PlcHeartbeat` 1, `Scan.Request` 300, `Station.RunPermit` 420, `Station.LabelRequest` 421 |
| **ESP32 #2 station node** (on the MaxArm) | Run the robotic arm command the PLC issues; measure the bottle height at the sort sensor | `Station.ArmResult` 426, then `Station.ArmDoneSeq` 425; `Station.ArmStatus` 427; `Station.SortHeightMm` 430, then `Station.SortDone` 429; `Station.StationNodeFaults` 432; `Field.StationNodeHeartbeat` 412 | `Sys.PlcHeartbeat` 1, `Station.RunPermit` 420, `Station.ArmCmd` 423, `Station.ArmCmdSeq` 424, `Station.SortRequest` 428 |
| Tank-level node (optional, not in the BOM) | Measure tank levels with sensors that have no industrial output (e.g. load cells, ultrasonic) | `Field.Tank<k>LevelMl` 400–407, `Field.TankNodeHeartbeat` 410 | `Sys.TankEnableMask` 4 |

Because nodes #1 and #2 drive actuators, the rules in [safety.md §2a](safety.md#2a-actuators-driven-by-the-esp32-nodes) apply: actuator power comes through the safety relay, and the firmware stops on permit or heartbeat loss. Nothing on an ESP32 is part of the safety function.

If your level sensors have 4–20 mA outputs, wire them to PLC analog inputs instead and skip the tank node. Fewer parts means fewer failure modes.

**Firmware is in the repo** ([`firmware/`](../../firmware/README.md)): `scanner-node` and `station-node` are PlatformIO projects on the Arduino framework, sharing [`firmware/lib/genesis_node`](../../firmware/lib/genesis_node/src/genesis_node.h) (Wi-Fi, the Modbus TCP link, PLC supervision, settings and the serial console). The register numbers come from [`genesis_registers.h`](../../firmware/lib/genesis_node/src/genesis_registers.h), which `npm run tag-map` generates from [`twin/src/plc/tag-map.ts`](../../twin/src/plc/tag-map.ts); a test fails if the two drift apart. The virtual PLC's simulated nodes ([`simulated-nodes.ts`](../../twin/src/plc/simulated-nodes.ts)) follow the same contract, so the line runs end to end in software before the hardware exists.

## 1. Hardware

| Item | Recommendation |
| --- | --- |
| Board, node #1 | ESP32 DevKit (per the BOM), on **Wi-Fi to a dedicated access point** that is wired to the control switch, so the nodes reach the PLC's Ethernet address ([communication.md](communication.md#1-network)). Wired Ethernet boards (WT32-ETH01, Olimex ESP32-POE) are a drop-in upgrade if Wi-Fi drops cause heartbeat faults |
| Board, node #2 | The **MaxArm's own ESP32**, with this station-node firmware flashed over USB. It already drives the bus servos, the nozzle servo and the air pump. A separate DevKit is not used for this node |
| Robotic arm (node #2) | [Hiwonder MaxArm](https://wiki.hiwonder.com/projects/MaxArm/en/latest/docs/1.Getting_Ready_checked.html): 3 HTS-35H bus servos (IDs 1–3, 9–12.6 V, 115200) and one LFD-01M PWM servo that aims the suction nozzle. The air pump is M1 and the release valve is M2. Power is the kit's **12 V 5 A** adapter into the board, fed through the safety relay |
| Lid magazine | A gravity-fed stack of lids in a fixed position the arm can reach; the top lid is always at the same height. The arm needs a clear straight approach from above |
| Sort height sensor (node #2) | VL53L1X time-of-flight sensor on I²C, mounted above the belt at QC looking down. Height = mount distance − measured distance |
| Label applicator (node #1) | **STEPPERONLINE DM556Y Open Loop Stepper** and a NEMA 23 bipolar motor on the peel/tamp mechanism. The driver supply is **20–50 V DC**, switched by the safety relay. Step, direction and motor-free go to the driver's opto inputs (PU, DR, MF). Optional label-present sensor (active low) and the driver's alarm output |
| Colour scanner (node #1) | **TCS34725 RGB sensor** breakout (I²C, 3.3 V, address 0x29) with its white LED, aimed at the can's colour marker at SCAN from 5–15 mm. Shroud it from room light. Replaced the GM65 barcode scanner, which did not read reliably on the line |
| Power | Dedicated 5 V supply (or PoE), in the electronics enclosure. Not powered from the 24 V field supply without a proper DC/DC converter |
| Logic levels | ESP32 GPIO is **3.3 V and not 5 V / 24 V tolerant**. Use optocouplers or isolated modules for any field signal |
| Load cells (tank node) | One HX711 amplifier per load cell (or per summed set of cells). Mount cells per the manufacturer's instructions; isolate from vibration |
| Enclosure | Away from liquids (see [safety.md](safety.md) §2) |

## 2. Protocol rules common to both nodes

- **One persistent Modbus TCP connection** to the PLC (`192.168.10.10:502`, unit 1). Reconnect after a 1 s back-off; never open a second connection.
- **Permit.** Actuators move only while `Station.RunPermit` = 1 **and** `Sys.PlcHeartbeat` (+1 every 100 ms) changed within the last second. When either drops, stop at once.
- **Handshakes.** A request (`Scan.Request`, `Station.LabelRequest`, `Station.SortRequest`) is new while `Request ≠ 0` and `Request ≠ Done`, so neither side stores sequence numbers and a node can reboot at any time. Results are written first and `Done` last.
- **Arm commands.** The PLC writes `ArmCmd`, then a new `ArmCmdSeq`. A command is new while `ArmCmdSeq ≠ 0` and `ArmCmdSeq ≠ ArmDoneSeq`. The node runs it once, writes `ArmResult`, then `ArmDoneSeq` = `ArmCmdSeq`.
- **Heartbeat.** Each node increments its `Field.*NodeHeartbeat` once per second. The PLC latches `SCANNER_NODE_OFFLINE` (7) or `STATION_NODE_OFFLINE` (8) if it stops changing for 3 s.
- **Fault bits** go in the node's own register (431 or 432), and nowhere else.
- **A node writes only its own registers** ([communication.md](communication.md)).

## 3. Scanner node (ESP32 #1)

**Scan.** Each can carries a yellow, green or blue colour marker. On a new `Scan.Request`, the node turns the sensor LED on (`col_led`), skips the sample that was in progress, then takes one sample every `col_itime` ms. Each sample is reduced to chromaticity (r, g and b each divided by r+g+b, so brightness and distance cancel out) and matched to the nearest taught colour (`ref_yellow`, `ref_green`, `ref_blue`). A match needs a distance of at most `col_maxd` and `col_n` consecutive samples that agree. The node then reports the text configured for that colour (`rcp_yellow`, `rcp_green`, `rcp_blue`):

| Outcome | `Scan.Status` | `Scan.Length` / `Scan.Text` |
| --- | ---: | --- |
| Colour matched | 0 `OK` | that colour's `rcp_*` text, 2 characters per register, first character in the high byte, unused bytes 0 |
| `rcp_*` text over 64 characters | 2 `TOO_LONG` | the first 64 characters |
| Nothing within `scan_ms` (2 s): empty position (clear count under `col_min`), unknown colour, saturated sensor, or that colour's `rcp_*` is empty | 1 `NO_READ` | 0 |

The `rcp_*` texts use the barcode format (`PT1|T<totalMl>|<v1>,…,<vN>[|I<rounds>]`), so **the PLC program is unchanged**: it validates the text and publishes `Scan.ParseResult` (0 OK, 1–6 as in [`twin/src/barcode.ts`](../../twin/src/barcode.ts), 7 `NO_READ`) exactly as it did for a barcode. A non-zero result ejects the can at the scan gate before either valve opens. Defaults, with tank 1 Sky Blue and tank 2 Amber:

| Colour | `rcp_*` default | Fill |
| --- | --- | --- |
| Yellow | `PT1\|T200\|70,130` | 200 ml, mostly Amber, Lane 1 |
| Green | `PT1\|T260\|130,130` | 260 ml, equal mix, Lane 2 |
| Blue | `PT1\|T200\|130,70` | 200 ml, mostly Sky Blue, Lane 1 |

The node writes status, length and all 32 text registers in one request, then `Scan.Done` = the container id. Reading moves nothing, so it does not wait for `RunPermit`. The scan text the node writes is configuration and is never generated: change a recipe with `set rcp_green PT1|T240|120,120` (it applies at the next scan).

**Wiring.** Sensor VIN to 3.3 V (or 5 V on breakouts with a regulator), GND, SDA to GPIO 21 (`col_sda`), SCL to GPIO 22 (`col_scl`). The breakout's LED pin floats high (LED always on); to switch it off between scans, wire it to a free GPIO and `set col_led <pin>`. These pins do not overlap the label applicator (25, 26, 27).

**Teach the colours** once on the line, with the sensor mounted and shrouded: hold each marker where a can stops at SCAN, `color` to check the readings (clear count well above `col_min` and below saturation; change `col_gain` or `col_itime` if not), then `teach yellow`, `teach green`, `teach blue`. Each stores the average of 8 samples in NVS and warns if two colours are closer than 2 × `col_maxd`. `scan` then reads once and prints the colour, its distance and the text it would send.

**Label.** On a new `Station.LabelRequest` while permitted, the node enables the DM556Y and sends `label_steps` step pulses, then the same number back (`label_us` between pulses). Direction is set before the first step. If the optional label sensor doesn't see a label at the end, or the driver alarm input is low, the node sets fault bit0 instead of `LabelDone` and turns the motor coils off. If the permit drops mid-stroke, pulsing stops and the motor is freed; the PLC keeps the request, so the stroke starts over once the permit returns.

Wire **PU+, DR+ and MF+ to the DevKit's +5 V**, not to the motor supply. Each minus pin needs a small NPN or 2N7002 to ground (GPIO through 1 kΩ to the base or gate): the DM556Y's logic high is 5–24 V, and an ESP32 pin only reaches 3.3 V. In this firmware a **high GPIO turns that transistor on** (opto LED on). One step is a rising edge on `label_step` held for 5 µs — that is a falling edge on PU−, which is the edge the driver counts. A high on `label_ena` turns MF on and the coils off. Set the current DIP switches at or below the motor's rated phase current before the first move, and confirm the shaft direction with `stroke` (line stopped) before adjusting `label_steps`.

**Fault bits** (`Station.ScannerNodeFaults`): bit0 labeler (no label detected), bit1 scanner (the TCS34725 does not answer on I²C during a scan). A bit reports a failed attempt. The PLC latches the fault and stops the line; the node clears the bit after the line has been stopped for 2 s, so RESET can proceed, and a problem that persists sets it again on the next attempt.

## 4. Station node (ESP32 #2): robotic arm and sort sensor

### The arm program

The MaxArm's three joint servos follow **XYZ waypoints**, converted to servo pulses by Hiwonder's MaxArm kinematics ([`kinematics.cpp`](../../firmware/station-node/src/kinematics.cpp)). The path and the pump/valve polarity are the ones proven on the arm by the standalone lid pick-up demo ("Consistent Lid Drops"). Every point is an offset in mm from HOME (arm upright, every joint at 500). Facing the arm with the board towards you: X+ right, Y− away from the arm, Z− down. The nozzle servo stays at `nozzle_us` (1500 µs, centered). GPIO 19 high sucks; GPIO 5 high releases.

| Command | Moves |
| --- | --- |
| `HOME` (1) | To HOME, clear of the belt and the magazine. The pump is left as it is. From an unknown position it moves slowly (`slow_ms`) |
| `PICK_LID` (2) | Above the magazine (`x_mag` at dz 0) → down onto the top lid (`x_mag`) → pump on (`suck_ms`) → lift to `x_lift_z` → HOME, holding the lid |
| `PLACE_LID` (3) | Through the `x_via` points at `x_lift_z` → drop point `x_drop` → valve open (`release_ms`) → HOME |

Default path (`path` prints it with the servo pulses), in the offsets of "Consistent Lid Drops.txt": magazine 10, −35, −125; lift −50; via 75,50 → 75,80 → 125,80 → 175,80; drop 200, 80, −50. `x_sign` −1 applies them in the direction the demo board actually ran (its sequence read back as X −10 … −200; the .txt was written against a library with the X axis mirrored). Moves take `move_ms` (500 ms), as in the demo. The pump stays on from the pick until the drop point. The PLC may hold a pre-picked lid while the belt moves, so the demo's trick of venting early and letting leftover vacuum hold the lid for about 5 s is not used.

The lid-press cylinder seats the lid. The arm does not press.

**There is no lid sensor.** The nozzle cannot tell a miss from a hit, so the node does not return `NO_LID` or `LID_LOST`. `ArmStatus` bit2 means the pump is commanded on. An empty magazine still looks like a successful pick. Keep the magazine filled; a can that arrives at the press without a lid is an operator miss, not a latched arm fault. The result codes stay in the register map so a vacuum switch can be added later without a protocol change. The PLC still retries `NO_LID` and latches `ARM_LID_LOST` if some other node returns them.

**The last move is verified.** Every command ends with a move to HOME. After that move's time plus 100 ms, the node reads servos 1–3. A servo that doesn't answer, or isn't within `tolerance` 800 ms later, stops the joints, opens the valve and reports `SERVO_ERROR`. The moves in between are timed, as in the demo. The cup pressing on the lid stack can stop the arm short of its target, so checking those moves would fail a good pick. A waypoint that is out of reach, or outside the servo limits (servo 2 ≤ 700, servo 3 ≥ 470, ≥ 50 mm from the base column, z ≤ 255 mm), invalidates the whole path. The node then reports the arm fault bit and refuses commands, and `status` names the point. The pump and valve are timed. The nozzle servo cannot be read back.

**Results** (`Station.ArmResult`) and what the PLC does with them ([`arm-sequencer.ts`](../../twin/src/plc/arm-sequencer.ts)):

| Result | Meaning | PLC |
| --- | --- | --- |
| 1 `OK` | Done, back at HOME | Next command |
| 2 `NO_LID` | Pick found nothing. **This firmware does not return it** | Retry up to 3 times, then latch `ARM_NO_LID` (4) |
| 3 `LID_LOST` | Lid lost before placing. **This firmware does not return it** | Latch `ARM_LID_LOST` (5); the container is rejected |
| 4 `SERVO_ERROR` | A joint servo didn't answer or didn't arrive | Latch `ARM_SERVO` (3) |
| 5 `ABORTED` | Permit or PLC heartbeat lost mid-move. Joints stop and the valve opens | Re-home on the next start. The pump is off, so an aborted `PLACE_LID` rejects that container |
| 6 `REFUSED` | Not homed (only `HOME` allowed), unknown command, no permit, path invalid, or servo bus down | Re-home |

`Station.ArmStatus` (bit0 `HOMED`, bit1 `BUSY`, bit2 `LID_HELD`) is written whenever it changes and at least once a second. `HOMED` is cleared by an abort, a servo error, teach mode, or a restart, so the PLC always sends `HOME` first. The PLC sequences HOME → PICK_LID (while the belt brings the next container) → PLACE_LID when a container is held at CAP → PICK_LID …

**Board pins** (Hiwonder's own libraries; all of them are settings):

| Function | Default | Source |
| --- | --- | --- |
| Bus UART RX, TX, RX-enable, TX-enable | 35, 12, 13, 14 | `LobotSerialServoControl`, 115200, no echo. Bench-tested: with the enable pins not driven (−1) the servos do not answer (`pos` → "a servo did not answer") |
| Pump M1 | 19 high to suck, 21 held low | Lid demo `SuctionNozzle.cpp` (the reverse of `SuctionNozzle.py`) |
| Valve M2 | 5 high to release, 18 held low | Lid demo `SuctionNozzle.cpp` |
| Nozzle PWM | 15, 1500 µs | PWM port 1, `ESP32PWMServo.cpp` |
| Sort sensor I²C | SDA 17, SCL 16 | GPIO header. GPIO 21 is the pump, so the sensor cannot use the ESP32's default SDA |
| IR obstacle sensor (bench only) | 27, active low | `ir_mode` 2 runs pick + place locally while the PLC is not connected. It homes first if needed, and waits 1 s between cycles |

Bolt the base suction cups down before teaching. Those cups hold the base to the bench; they are not the nozzle. Success on first power-up of the stock firmware is LED1 flashing and a DiDi from the buzzer. After this firmware is flashed, the console banner replaces that check.

The 12 V input powers the servos, the pump and, on the stock board, the ESP32. Put that 12 V feed through the safety relay. An E-stop then drops the node as well as the arm, and the PLC latches `STATION_NODE_OFFLINE` when the heartbeat freezes. A controlled stop leaves 12 V up, drops `RunPermit`, and the node reports `ABORTED`.

### Sort height

On a new `Station.SortRequest`, the node takes five fresh VL53L1X readings (up to 1 s), and writes the median height (`tof_mount` − distance) to `Station.SortHeightMm`, or 0 if fewer than three readings were valid or the height is below `tof_min`. Then it writes `Station.SortDone` = id. The PLC compares the height with the sort lanes (`config.sort`: Lane 1 120 mm, Lane 2 180 mm, ±15 mm) and rejects a can whose type doesn't match its recipe.

### Fault bits (`Station.StationNodeFaults`), live while the cause lasts

- **bit0 arm**: a servo stopped answering the idle probe (one servo every 500 ms, three misses in a row), a path point is unreachable or a path setting doesn't parse, or teach mode is on. The PLC latches `ARM_SERVO`, so the line cannot start with a bad path or while someone is tuning it.
- **bit1 sort sensor**: the VL53L1X didn't initialise or delivered no data for 1 s. The node retries every 5 s.

### Tuning the path (serial console, line stopped)

The default path works as shipped. Tune it only when the magazine or CAP moves. Connect USB, open the console (`pio device monitor`, 115200 baud), then:

1. `teach on`. This is refused while `RunPermit` = 1. From now on the node refuses PLC commands and reports the arm fault bit.
2. `goto home`, then `goto mag`.
   - **First time on a new build, check X.** The nozzle must swing towards the magazine. If it swings the other way, flip `x_sign` (`set x_sign 1`), then `teach off` and `teach on` to reload.
3. Nudge the cup flat onto the top lid with `jog 0 0 -2` (or any dx dy dz), then `save mag`.
   - Alternatively: `limp`, support the arm, place it by hand, `hold`, `save mag`.
4. `suction on`, `jog 0 0 75` to lift, and confirm the cup holds a lid. `suction off` drops it. The node cannot check this itself.
5. Move to where the lid should drop onto the container at CAP, then `save drop`.
   - If the via points no longer clear the fixtures, `set x_via dx,dy;dx,dy;…` (up to 6, at `x_lift_z`).
6. `path` lists every waypoint with its servo pulses, and flags an unreachable one. Then `teach off`. The PLC homes the arm on the next start.

`goto dx dy dz [ms]` moves to any offset from HOME, and `pos` prints where the nozzle is now.

**Boards flashed with an earlier build keep their old settings in NVS.** `show`, then set `pump_a` 19, `pump_b` 21, `valve_a` 5, `valve_b` 18, `bus_txen` 14 and `bus_rxen` 13, and `move_ms` 500, `approach_ms` 500 and `suck_ms` 600 if they were changed. Then `reboot`. The old `p_<pose>` joint poses are ignored. If the board ran the xArm build, also set `bus_rx` 35, `bus_tx` 12 and `bus_echo` 0. GPIO 21 left as SDA fights the pump.

## 5. Settings and bench testing

Both nodes keep their settings in NVS; `show` lists them, `set <key> <value>` changes one, and `reboot` applies network changes.

| Setting | Default | Node |
| --- | --- | --- |
| `wifi_ssid`, `wifi_pass` | `genesis-ctl`, empty | both |
| `ip`, `gateway`, `subnet` | `192.168.10.31` / `.33`, `192.168.10.1`, `255.255.255.0` | both (empty `ip` = DHCP) |
| `plc_ip`, `plc_port`, `unit_id` | `192.168.10.10`, `502`, `1` | both |
| `col_sda`, `col_scl`, `col_led`, `col_gain`, `col_itime` | 21, 22, −1, 16, 50 ms | scanner |
| `col_min`, `col_maxd`, `col_n`, `scan_ms` | 200, 0.06, 3 samples, 2000 ms | scanner |
| `ref_yellow`, `ref_green`, `ref_blue` | `0.44,0.38,0.18`, `0.27,0.45,0.28`, `0.20,0.33,0.47` (placeholders until taught) | scanner |
| `rcp_yellow`, `rcp_green`, `rcp_blue` | `PT1\|T200\|70,130`, `PT1\|T260\|130,130`, `PT1\|T200\|130,70` | scanner |
| `label_step`, `label_dir`, `label_ena`, `label_steps`, `label_us`, `label_sense`, `label_alarm` | 25, 26, 27, 400 steps, 500 µs, −1, −1 | scanner |
| `bus_rx`, `bus_tx`, `bus_txen`, `bus_rxen`, `bus_echo` | 35, 12, 14, 13, 0 | station |
| `move_ms`, `approach_ms`, `slow_ms`, `suck_ms`, `release_ms` | 500, 500, 2500, 600, 1000 | station |
| `pump_a`, `pump_b`, `valve_a`, `valve_b`, `nozzle_pin`, `nozzle_us` | 19, 21, 5, 18, 15, 1500 | station |
| `tolerance` | 40 | station |
| `x_sign`, `x_mag`, `x_lift_z`, `x_via`, `x_drop` | −1, `10,-35,-125`, −50, `75,50;75,80;125,80;175,80`, `200,80,-50` (mm from HOME) | station |
| `tof_enable`, `tof_sda`, `tof_scl`, `tof_mount`, `tof_min` | 1, 17, 16, 300 mm, 30 mm | station |
| `ir_pin`, `ir_mode` | 27, 1 (0 off, 1 log only, 2 local pick + place while the PLC is not connected) | station |

**Against the virtual PLC, no hardware line needed:**

1. On a PC on the same network, run `VPLC_NODES=scanner npm run virtual-plc` (or `station`, or `all`) in `twin/`. The virtual PLC then expects the real node instead of simulating it, and watches its heartbeat.
2. On the node: `set plc_ip <PC IP>`, `set plc_port 5020`, `reboot`.
3. Watch the line in the HMI (`npm run dev:plc-sim` with the same `VPLC_NODES`) or in FUXA (`npm run fuxa`, see [scada.md](scada.md) §5). `status` on the console shows the link, the jobs and the fault bits.

Scanner bench commands: `scan` reads one colour and prints the text it would send; `color [n]` prints n raw samples; `teach <colour>` stores a reference; `stroke` runs one applicator stroke (line stopped only). Station: `height` prints one sensor reading; `pos` prints the servo positions.

**Test recipes.** Hold each colour marker at the sensor and check `Scan.ParseResult` = 0 and `Scan.TotalMl` = that colour's total. To exercise the reject path, `set rcp_blue PT1|T200|200` (one volume on the 2-tank line → `TANK_COUNT_MISMATCH`), or show an empty position or an untaught colour (→ 7 `NO_READ`). Keep each tank dose under about 140 ml so a fill finishes inside the 6 s station timeout.

## 6. Tank-level node firmware (optional, not in the repo)

```text
setup:
  Wi-Fi or wired Ethernet (static IP 192.168.10.32), Modbus client → PLC 192.168.10.10:502
  load per-slot calibration (offset, ml_per_count) from NVS

every 200 ms:
  for each slot k with a sensor:
    raw := median of 5 readings (HX711 or ultrasonic)
    ml  := clamp((raw - offset[k]) * ml_per_count[k], 0, 6553.5)
    level_x10[k] := round(ml * 10)
  write multiple @400: level_x10[0..7]     (slots without a sensor: 0)
every 1 s:
  write Field.TankNodeHeartbeat := heartbeat++
```

**PLC-side validation** (see [micro850-plc.md](micro850-plc.md)): use a slot's field value only if the node heartbeat changed within 3 s and the value is within 0..capacity; otherwise stop refilling that tank and alarm.

**Calibration** (serial console, stored in NVS): `tare k` with the tank empty stores the offset; `span k <ml>` after adding a known volume (weigh it: ml = g ÷ density) stores `ml_per_count`; `show` prints the raw and ml values for all slots.

## 7. Firmware quality checklist

- [ ] Actuators only move while `Station.RunPermit` = 1 and the PLC heartbeat is alive; tested by pulling the access point's power mid-sequence (the arm must stop and report `ABORTED` after reconnecting).
- [ ] Task watchdog enabled: the node reboots if the loop stalls for 5 s, and boots with every actuator idle and the arm un-homed.
- [ ] No blocking waits longer than 100 ms in the loop, apart from bounded Modbus timeouts (1.5 s worst case).
- [ ] Static IP, and the PLC address configurable over the serial console (stored in NVS).
- [ ] The heartbeat keeps running when the colour sensor, a servo or the sensor is unplugged, so the PLC can tell "node alive, device missing" (fault bit) from "node dead" (offline).
- [ ] Writes only the registers listed for the node.
- [ ] The arm path re-checked (`goto mag`, `goto drop`, `path`) after any mechanical change; `suction on` holds a lid and `suction off` drops it. An empty magazine is not detected.
- [ ] `genesis_registers.h` regenerated (`npm run tag-map`) and the firmware rebuilt after any register-map change.
- [ ] OTA updates, if you add them, are password-protected and only reachable from the control network.
