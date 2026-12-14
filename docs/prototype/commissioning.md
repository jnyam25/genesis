# Commissioning

A staged bring-up. **Don't skip a stage.** Each one adds one layer and has pass criteria. Record results (date, who, pass/fail, notes) in a copy of this checklist.

Before stage 3, the [safety](safety.md) measures must be in place: E-Stop chain wired and tested, guards fitted, lockout points identified.

---

## 1. Stage 1: software on a PC

| # | Check | Pass criteria |
| --- | --- | --- |
| 1.1 | `npm install`, then `npm run doctor` | All checks ✓ |
| 1.2 | `npm test` | All tests pass |
| 1.3 | `npm run typecheck` and `npm run lint` | No errors |
| 1.4 | `npm run dev`, open `http://localhost:43123` | Dashboard live. Tanks are Sky Blue and Amber. Cans go scan → fill-1 → fill-2 → cap → press → qc → sort → Lane 1 or Lane 2. About 1 in 4 is ejected at the QR reject (the sample barcode `PT1\|T200\|200`) |
| 1.5 | Controls → simulated panel: **press** the Line end E-Stop | Red banner on every screen: "EMERGENCY STOP — Physical E-Stop pressed at Line end"; nav shows E-STOP ACTIVE; counts freeze; Start/Jog/Fire reject diverter/tank buttons disabled with reasons |
| 1.5a | Press the nav **E-STOP** (digital) as well, then release the Line end button | Banner lists the Digital E-Stop; Reset is refused ("an emergency stop is active") |
| 1.5b | Release digital E-Stop; try HMI Reset | Amber "Safety reset required … at the local control panel"; HMI Reset disabled/refused |
| 1.5c | Simulated panel **RESET**, then HMI **Start** | Banner changes to "Line stopped", then disappears; line runs |
| 1.5d | Key switch **LOCAL** | Blue "LOCAL CONTROL" banner; line stops; HMI Start/Jog/Fire reject diverter/tanks refused (tank colour edits still allowed); HMI Stop and E-STOP still work; panel START runs the line |
| 1.5e | Repeat 1.5 with the **Line start** E-Stop | The banner names Line start |
| 1.6 | Controls: remove T2, then add the tank back | Add tank is refused while both slots are already enabled (`MAX_TANKS` = 2). After T2 is removed, adding it brings T2 back in slot order. No stream of rejects afterwards |

## 2. Stage 2: monitoring PC against the virtual PLC

The virtual PLC ([`virtual-plc.ts`](../../twin/src/plc/virtual-plc.ts)) serves the simulated line on the exact register map the Micro850 will implement, so this stage tests the whole Modbus path before the PLC is programmed.

| # | Check | Pass criteria |
| --- | --- | --- |
| 2.1 | On a PC: `npm run virtual-plc` (firewall allows 5020) | Log shows `Modbus TCP server on 0.0.0.0:5020` |
| 2.2 | Monitoring PC (or Pi, [raspberry-pi.md](raspberry-pi.md)) with `PLC_HOST=<PC IP>`, `PLC_PORT=5020`, `PLC_COIL_BASE=0` | `curl 127.0.0.1:43124/health` shows `online: true` |
| 2.3 | Open the HMI from an operator device | Live data. Repeat 1.5–1.6 through the bridge: identical behaviour and messages |
| 2.4 | Stop the virtual PLC | Within 3 s the HMI shows "Feed stale" and `/health` gives a reason. Restart it: recovers by itself |
| 2.5 | Restart the virtual PLC with `VPLC_NODES=scanner,station`, flash the firmware ([esp32.md](esp32.md)) and point both ESP32 nodes at `<PC IP>:5020` | The virtual PLC log shows both nodes as real ESP32s. Their heartbeats (`Field.ScannerNodeHeartbeat`, `Field.StationNodeHeartbeat`) keep changing, and `Sys.FaultCode` stays 0 |
| 2.5a | Scanner node: let a bottle arrive, then scan a sample label at SCAN | The node writes the raw text into `Scan.Text` and `Scan.Done` = the `Scan.Request` id. The PLC publishes `Scan.ParseResult`, `Scan.ResultId` and `Scan.TotalMl` and records `BARCODE_READ` (event 32). `PT1\|T200\|200` gives ParseResult 3 on the 2-tank line; covering the scanner gives 7 (NO_READ) |
| 2.5b | Station node: arm and sort sensor (path checked, see 5.10) | The PLC issues `HOME`, then `PICK_LID` while the belt moves, then `PLACE_LID` when a container is held at CAP; each `Station.ArmDoneSeq` follows `Station.ArmCmdSeq` with `ArmResult` = 1. `Station.SortHeightMm` shows the bottle height at QC |
| 2.5c | Unpower one node for 5 s, then power it again | Within 3 s the PLC latches `SCANNER_NODE_OFFLINE` (7) or `STATION_NODE_OFFLINE` (8), stops the line and refuses START (reason 9). RESET clears it once the node's heartbeat is back (`FAULT_CLEARED`, event 33) |

## 3. Stage 2: FUXA SCADA against the virtual PLC

FUXA runs natively (no Docker); details are in [scada.md](scada.md). Keep the virtual PLC from stage 2 running (without `VPLC_NODES`, so its simulated nodes serve the stations).

| # | Check | Pass criteria |
| --- | --- | --- |
| 3.1 | From the repo root: `npm run fuxa`, then open `http://127.0.0.1:1881/editor` | The first run installs FUXA 1.3.4 and the `modbus-serial` driver into `deploy/fuxa`, then loads the project generated from the register map (`deploy/fuxa/genesis-project.json`). The editor loads and the log prints the editor and operator-view URLs |
| 3.2 | Open the `genesis-plc` device (Modbus TCP, `127.0.0.1:5020`, unit id 1) | Device connected, no "plugin is missing" message. `Sys.ProtocolVersion` reads `4`; `Sys.PlcHeartbeat` keeps changing. If the device points at the wrong PLC, set `PLC_HOST` / `PLC_PORT` and run `npm run fuxa:project` |
| 3.3 | With the default (read-only) project, capture with Wireshark (filter `tcp.port == 5020 && modbus`) for a minute | FUXA's connection sends only reads (no function codes 5, 6, 15 or 16) |
| 3.3a | Operator view (`/home`): press **STOP**, then **START** with the key in REMOTE | The line stops and starts; the capture shows coil writes to `Cmd.Stop` (PDU address 5) and `Cmd.Start` (4) only, and no register writes. Both coils read back 0 |
| 3.3b | Load the project with command buttons (PowerShell: `$env:FUXA_COMMANDS="1"; npm run fuxa:project`), set the simulated key switch **LOCAL** from the HMI, then press FUXA **START** | Nothing starts; the PLC records `COMMAND_REFUSED` (reason 1, LOCAL_MODE). FUXA's **STOP** and **DIGITAL E-STOP** still work. Afterwards reload the read-only project (`Remove-Item Env:FUXA_COMMANDS; npm run fuxa:project`) unless the team wants the buttons |
| 3.4 | Simulated Line end E-Stop from the HMI | FUXA's "E-Stop at line end" alarm is active within 1 s and clears after release, reset and start |
| 3.4a | Stop the virtual PLC and restart it with `VPLC_NODES=station` and no station node connected | Within 3 s FUXA raises the alarm "FAULT 8: station node (ESP32 #2, robotic arm) offline"; START from the web HMI is refused (reason 9, FAULT_ACTIVE). Restart the virtual PLC without `VPLC_NODES` afterwards |
| 3.5 | Let the trends log for an hour, stop FUXA with Ctrl+C and run `npm run fuxa` again | History is still there (kept in `deploy/fuxa/data`); the project isn't reloaded over your edits |
| 3.6 | Stop the virtual PLC | FUXA shows the device disconnected; the web HMI is unaffected apart from its own stale-feed banner |

## 4. Stage 3: real PLC, no field devices

Field output power is **off** (safety relay not reset). The PLC runs with `SimInputs = 1` ([micro850-plc.md §9](micro850-plc.md#9-test-mode-inputs)).

| # | Check | Pass criteria |
| --- | --- | --- |
| 4.1 | Ping the PLC from the monitoring PC; a Modbus tool reads holding register 0 (CCW address 400001, `MB_Sys[0]`) | `Sys.ProtocolVersion = 4` |
| 4.2 | Compare a register dump with the virtual PLC for the same situation (idle, 2 tanks) | Same addresses populated and same scaling: `Tank1.CapacityMl = 5000`, `Tank1.Flags` bit0 = 1, `Tank1.ValveOpeningPct = 80`, `Sys.TankEnableMask = 3` |
| 4.3 | `Sys.PlcHeartbeat` read twice, 1 s apart | Increased by ≥ 1 |
| 4.4 | `$env:PLC_HOST="<plc ip>"; npm run line` (`PLC_PORT` defaults to 502, `PLC_COIL_BASE` to 0) | The script reads `Sys.ProtocolVersion` = 4 before starting. `/health` shows `online: true`; `hmiLinkOk` true within 3 s; HMI and FUXA show the same registers. HMI Stop sets `MB_Cmd[5]` for one scan (watch it in CCW's variable monitor, [micro850-plc.md §2](micro850-plc.md#2-modbus-address-mapping)) |
| 4.5 | With a simulated bottle and no ESP32 nodes, play both nodes with a Modbus tool. Set the program's node-fitted constants TRUE ([micro850-plc.md §6a](micro850-plc.md#6a-node-supervision-and-the-fault-latch)) and keep `Field.ScannerNodeHeartbeat` (411) and `Field.StationNodeHeartbeat` (412) changing at least every 3 s, or the PLC latches node-offline faults 7 and 8. This conveyor has no LABEL station, so leave `Station.LabelRequest` at 0. At SCAN: write `Scan.Status` = 0, `Scan.Length` and the text `PT1\|T250\|150,100` into `Scan.Text1..` (one FC16 write starting at 302), then `Scan.Done` = `Scan.Request` | `Scan.ParseResult` = 0, `Scan.ResultId` = the container id, `Scan.TotalMl` = 250, event `BARCODE_READ` (32). The PLC clears `Scan.Request` and releases the container; the container walks through its statuses on the HMI |
| 4.5a | Continue playing the station node: answer each `Station.ArmCmdSeq` by writing `Station.ArmStatus`, `Station.ArmResult` = 1, then `Station.ArmDoneSeq` = `ArmCmdSeq`. At QC write `Station.SortHeightMm` = 120, then `Station.SortDone` = `Station.SortRequest` | The PLC issues `HOME` first, then `PICK_LID` (only once `ArmStatus` bit0 HOMED is set), then `PLACE_LID` once bit2 LID_HELD is set and the container is at CAP. A 250 ml recipe with 120 mm is accepted to Lane 1; 180 mm rejects it as `BOTTLE_TYPE_MISMATCH` |
| 4.5b | Answer `PICK_LID` with `ArmResult` = 2 (NO_LID) three times in a row | The first two are retried; the third latches `Sys.FaultCode` = 4 (ARM_NO_LID), sets `LineState` bit3 FAULT and stops the line. START is refused (reason 9) until RESET |
| 4.6 | Commands from the HMI: start, stop, jog while stopped, fire reject diverter at QC, remove T2, add it back | Each produces the events in [micro850-plc.md §6/§7](micro850-plc.md#6-safety-and-control-authority-logic-s01_safetymode), and coils read back 0. Add tank is refused while both slots are enabled |
| 4.6a | `SimInputs` = 1: repeat 1.5–1.5e using the HMI's simulated panel | Same banners, refusals and events as the virtual PLC; `LineState` bits 1, 5–8 follow each step |
| 4.6b | HMI digital E-STOP; measure `O_Safety_RemoteEStopOK` | Output de-energizes within 500 ms of the click; stays off until "Release digital E-Stop" |
| 4.6c | Unplug the PLC's output connector for `O_Safety_RemoteEStopOK` (or put the PLC in Stop/Program mode) | Safety circuit opens (fail-safe) |
| 4.7 | Write `Sys.TankEnableMask = 0` with a Modbus tool | Mask restored; event `TANK_CHANGE_REFUSED` |
| 4.8 | Unplug the monitoring PC's Ethernet for 10 s | PLC keeps its state; `HMI_LINK_OK` = 0; stack light amber; **local panel still fully operates the line** (LOCAL). Reconnect: bit returns and the HMI recovers |
| 4.8a | Point FUXA at the PLC (set `PLC_HOST=192.168.10.10` and `PLC_PORT=502`, then run `npm run fuxa:project` while FUXA runs) with the bridge, both ESP32 nodes and a Modbus tool connected | All stay connected; FUXA's `Sys.ProtocolVersion` (FUXA address 1) reads `4`; the bridge's poll latency doesn't change noticeably |
| 4.9 | PLC to Stop/Program mode | Bridge reports "PLC heartbeat stopped"; HMI stale; ESP32 nodes stop their actuators within 1 s |

## 5. Stage 4: field devices, dry (water only)

`SimInputs = 0`. Tanks empty or filled with **water**. One device at a time.

| # | Check | Pass criteria |
| --- | --- | --- |
| 5.1 | **Physical E-Stop test:** press **each** E-Stop button (line start, line end) in turn while the belt runs and a valve dispenses | All motion stops immediately (hardware, before any software): belt, valve shutoff solenoids, diverters, lid press, arm servo supply. The HMI names **that** button's location within 1 s; `Sys.PhysicalEStopMask` shows the right bit; event `PHYSICAL_ESTOP_PRESSED` |
| 5.1a | **Digital E-Stop test:** click E-STOP on the HMI while running | Safety relay opens (hear it, check its LEDs) if the interposing relay is fitted ([bom.md D2](bom.md#6-open-decisions-for-the-team)); all motion stops; the HMI shows "Digital E-Stop active" |
| 5.1b | Try to restart while the E-Stop is held/latched: panel RESET, panel START, HMI Start | Nothing moves; the reset and start refusals appear on the HMI |
| 5.1c | Release the E-Stop, **don't** reset; press START | Nothing moves ("reset required") |
| 5.1d | Reset at the panel | Line does **not** start by itself; START needed |
| 5.1e | Hold RESET pressed, then press and release an E-Stop | Relay does **not** auto-reset (edge-triggered reset) |
| 5.1f | Force a weld: jumper the interposing relay's NO contacts, trigger the digital E-Stop, try to reset | Safety relay refuses reset (feedback loop), or the PLC flags `I_Safety_RemoteRelay_Fb` discrepancy |
| 5.1g | Break the STOP push-button wire while running | Line stops (NC wiring) |
| 5.1h | Key switch LOCAL ↔ REMOTE while running | Line stops each time; authority follows the key (see [safety.md §3](safety.md#3-control-authority-local-vs-remote)) |
| 5.1i | Unpower ESP32 #2 while the arm is moving | Arm servo supply is still cut by the safety relay on an E-Stop. With the node off, within 3 s the PLC latches `STATION_NODE_OFFLINE` (`Sys.FaultCode` = 8), stops the line and refuses START; RESET clears it only after the node is back |
| 5.2 | Open each interlocked guard (arm) | Same as 5.1 |
| 5.3 | Each presence sensor: place a container. Touch sensors at SCAN, CAP, PRESS, QC, GATE and SORT; proximity sensors at the fill bays | Correct `I_*_Present` input only. A 3.3 V touch module must not be landed on a 24 V PLC input |
| 5.3a | ONN-M4W (DC 24 V unit): force each output in turn | Green while running, yellow when stopped or when the HMI link drops, red on E-Stop or a latched fault, buzzer only on E-Stop or a jam (pulsed, not latched on). The tower stays lit after an E-Stop cuts actuator power |
| 5.4 | Each stopper (if fitted): toggle its output with a guard in place | Retracts when ON; extends when OFF **and on power loss**. Single-bottle line: the belt stops with the bottle at each station instead |
| 5.5 | Belt direction and speed | Moves toward the line exit. The speed controller's enable follows `O_Belt_Run`, and measured speed ≈ `beltSpeedMPerSec` (±10%) as `AO_Belt_SpeedRef` (or the PWM output) changes |
| 5.6 | Fill reject and sort diverter | Full stroke, return home, home switch made within 1 s; sort diverter rests on Lane 1 |
| 5.7 | Each valve: command 0 %, `ValveOpeningPct`, 0 % with the shutoff solenoid energized; then cut power at 50 % open | Angle follows the command; with power cut, **no flow** (shutoff solenoid closed) |
| 5.8 | Low float on each tank | `I_Tank<k>_Low` = 1 below the float; `TANK_LOW` event |
| 5.9 | ESP32 scanner node and the TCS34725 colour sensor ([esp32.md](esp32.md) §3): teach yellow, green and blue first | Yellow, green and blue markers each give `Scan.ParseResult` 0 and that colour's `Scan.TotalMl` (defaults 200, 260, 200). An empty position or an untaught colour gives 7 (NO_READ). Disconnecting the sensor's SDA sets `Station.ScannerNodeFaults` bit1 at the next scan and the PLC latches `SCANNER` (2). A label applicator is not on this conveyor; the `stroke` command and `LABELER` (1) apply only after one is fitted |
| 5.10 | Arm path, line stopped: on the MaxArm's serial console, `teach on`, `goto home`, then `goto mag`. The cup must swing towards the magazine; otherwise flip `x_sign` (−1 ↔ 1). `jog` until the cup is flat on the top lid, then `save mag`. Move over the container at CAP, then `save drop`. `suction on` holds a lid; `suction off` drops it. `path` shows no unreachable point. `teach off` | `teach on` is refused while `Station.RunPermit` = 1. While teach mode is on, or while a path point is unreachable, `Station.StationNodeFaults` bit0 is set and the PLC holds `ARM_SERVO` (3), so START is refused. After `teach off` and RESET, the PLC's first command is `HOME` |
| 5.10a | Lid pick and place: fill the lid magazine and run the line with containers | The arm pre-picks a lid (`PICK_LID`, pump on) while the belt moves, then places it on the container at CAP, releases and returns HOME (`PLACE_LID`). The lid-press cylinder seats it. Every lid is seated; no container leaves the press without one |
| 5.10b | Empty magazine: run one pick with the magazine empty, then stop | `PICK_LID` still returns `OK` and `ArmStatus` bit2 comes on. The MaxArm has no vacuum sensor, so this does **not** latch `ARM_NO_LID`. Refill before running product |
| 5.10c | Lid pulled off the cup after a pick, before CAP | The place still runs and returns `OK`. `LID_LOST` is not produced. That can goes through the press without a lid. Stop, refill, and don't pull lids off a running arm |
| 5.10d | Permit loss: press Stop while the arm is moving | The arm stops where it is and reports `ABORTED`; it doesn't move again until the next start, when the PLC re-homes it first |
| 5.10e | Sort height: hold a small bottle and a large bottle under the VL53L1X at QC (station node console `height`, then with the line running) | `Station.SortHeightMm` reads within ±15 mm of the lane heights in `config.sort` (defaults 120 mm and 180 mm; measure your bottles and update them). A bottle whose height doesn't match its recipe is rejected as `BOTTLE_TYPE_MISMATCH`. Unplugging the sensor sets `Station.StationNodeFaults` bit1 and the PLC latches `SORT_SENSOR` (6) |

## 6. Stage 4: wet run

| # | Check | Pass criteria |
| --- | --- | --- |
| 6.1 | Valve calibration, each tank, at its `ValveOpeningPct` ([io-map.md](io-map.md#calibration-values-per-tank)) | Three 30 s runs agree within ±2%; enter the rate in the PLC and `config.ts`. Re-check with the tank half empty (gravity feed slows as the level drops) |
| 6.2 | Dispense accuracy: 10 containers with `PT1\|T250\|150,100`, weigh each | Every net volume within the QC tolerance (±`dispenseVariance` + 1%); the PLC's accept decision matches the scale |
| 6.3 | Refill: dispense until a tank's low float trips, refill by hand, press "Tank refilled" on the touch panel | `TANK_LOW` holds recipes that need the tank; after the refill button the level estimate resets and `TANK_REFILLED` is recorded |
| 6.4 | Throughput: 15 minutes of continuous feed | No jams. `Counts.Total` matches a manual count; `Counts.LaneA + Counts.LaneB` = accepted. Throughput and OEE on the HMI are plausible |
| 6.5 | Recovery: Stop mid-dispense, then Start | Valve resumes the remaining time; the container is still accepted |
| 6.5a | Recovery: physical E-Stop mid-dispense, release, local reset, Start | Valve resumes the remaining time; no double dose; the container is accepted if within tolerance |
| 6.6 | Jam: hold a container at a bay by hand | JAMMED after the timeout, station released, line continues |
| 6.7 | Leak check after the run | No drips on electronics; spill tray dry except at nozzles |

## 7. Handover

- [ ] All stages passed and recorded.
- [ ] `config.ts` calibration values match the PLC (commit them).
- [ ] PLC program saved in [`plc/`](../../plc/README.md) and version-tagged together with the repo commit (`Sys.ProtocolVersion` = `tag-map.ts`).
- [ ] Network diagram with the final IPs added to this folder.
- [ ] Arm path checked on the MaxArm, and listed (console `path`) in the commissioning record. Suction checked by hand (`suction on` holds a lid).
- [ ] Operators trained on [../operator-guide.md](../operator-guide.md): Stop vs E-Stop, physical vs digital E-Stop, the reset-at-the-machine rule, LOCAL/REMOTE authority, and station faults (fix the cause, such as refilling the lid magazine with the line stopped, then RESET).
- [ ] E-Stop tests 5.1–5.1i repeated and recorded after any change to the safety wiring or PLC safety logic.
