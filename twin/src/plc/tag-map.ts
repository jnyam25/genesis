/**
 * Genesis PLC register map (Modbus TCP) — the single source of truth for the
 * data exchanged between the line PLC and the Raspberry Pi bridge.
 *
 * Used by:
 *   - `plc/virtual-plc.ts` — a software PLC exposing the twin core on this map
 *   - `plc/bridge.ts`      — the Pi-side bridge that reads a (real or virtual)
 *                            PLC and serves the HMI
 *   - `plc/print-tag-map.ts` — generates the tables in docs/prototype/io-map.md
 *
 * The same tags are exposed as OPC UA nodes by name (see
 * docs/prototype/communication.md); `name` is the OPC UA browse name.
 *
 * Conventions
 *   - Addresses are 0-based PDU addresses. Classic "Modicon" numbering is
 *     address + 40001 for holding registers and address + 1 for coils.
 *   - All registers are UINT16. Scaled values state their factor
 *     (e.g. `_X10` = value × 10). Counters wrap at 65536.
 *   - Coils are command pulses: the writer sets 1, the PLC acts on the rising
 *     edge and resets the coil to 0 (acknowledge).
 *
 * NUMBERS ARE A WIRE CONTRACT: bump PROTOCOL_VERSION on any breaking change.
 */

import { MAX_TANKS } from "../config";

/**
 * v2: E-Stop / safety circuit / local-remote control bits, start/stop/reset coils, simulation block.
 * v3: bottling line from the BOM — sort lane counters, valve opening per tank, label/cap/press/sort
 *     container statuses, microcontroller station handshake block, physical E-Stop mask.
 * v4: PLC supervises every decision — raw-text scan mailbox (the PLC validates the barcode),
 *     robotic arm command interface (the arm lifts and places the lid; the press cylinder seats it), raw
 *     sort-sensor height (the PLC classifies the bottle), Sys.FaultCode and the FAULT bit.
 *     Physical E-Stops are ENTRY (line start, bit0) and EXIT (line end, bit1).
 */
export const PROTOCOL_VERSION = 4;

export type Access = "R" | "RW";

export interface RegisterDef {
  address: number;
  name: string;
  access: Access;
  /** Engineering unit / scaling, for docs. */
  unit: string;
  description: string;
}

// ---------------------------------------------------------------------------
// Holding registers — system block (0..19)
// ---------------------------------------------------------------------------

export const SYS = {
  PROTOCOL_VERSION: 0,
  PLC_HEARTBEAT: 1,
  LINE_STATE: 2,
  TANK_COUNT: 3,
  TANK_ENABLE_MASK: 4,
  COUNT_ACCEPTED: 5,
  COUNT_REJECTED: 6,
  COUNT_TOTAL: 7,
  THROUGHPUT_CPM_X100: 8,
  OEE_AVAILABILITY_X1000: 9,
  OEE_PERFORMANCE_X1000: 10,
  OEE_QUALITY_X1000: 11,
  OEE_OVERALL_X1000: 12,
  HMI_HEARTBEAT: 13,
  UPTIME_S: 14,
  ACTIVE_CONTAINERS: 15,
  /** bit i = physical E-Stop button i (config.safety.eStopButtons) pressed. */
  PHYSICAL_ESTOP_MASK: 16,
  /** Accepted containers sent to sort lane A (config.sort.lanes[0]). */
  COUNT_LANE_A: 17,
  /** Accepted containers sent to sort lane B (config.sort.lanes[1]). */
  COUNT_LANE_B: 18,
  /** First latched station fault (FaultCode), 0 = none. */
  FAULT_CODE: 19,
} as const;
export const SYS_BLOCK = { start: 0, length: 20 };

/** Bits of SYS.LINE_STATE. */
export const LINE_STATE_BITS = {
  /** Line running (run commanded, safety circuit closed, no E-Stop). */
  RUNNING: 0,
  /** Any emergency stop active (digital latched or physical pressed). */
  ESTOP_ACTIVE: 1,
  /** Safety relay closed — actuator power available (relay feedback input). */
  SAFETY_OK: 2,
  /** A station fault is latched (see Sys.FaultCode): line stopped, START refused until RESET. */
  FAULT: 3,
  /** PLC sees the Pi/HMI heartbeat changing. */
  HMI_LINK_OK: 4,
  /** Digital E-Stop latched (from the HMI). */
  DIGITAL_ESTOP: 5,
  /** At least one physical E-Stop button pressed (see Sys.PhysicalEStopMask). */
  PHYSICAL_ESTOP: 6,
  /** No E-Stop active, but the safety circuit awaits RESET. */
  RESET_REQUIRED: 7,
  /** Local/Remote key switch in LOCAL: HMI is view-only (except digital E-Stop/stop). */
  LOCAL_MODE: 8,
  /** PLC accepts Cmd.Reset from the HMI (Remote mode only). */
  REMOTE_RESET_ALLOWED: 9,
  /** Simulation inputs active: Sim.* registers/coils drive the physical inputs. */
  SIMULATION: 10,
} as const;

// ---------------------------------------------------------------------------
// Holding registers — tank slots (20 + 6·(k-1), k = 1..MAX_TANKS)
// ---------------------------------------------------------------------------

export const TANK_BASE = 20;
export const TANK_SIZE = 6;
export const TANK_FIELD = {
  LEVEL_ML_X10: 0,
  CAPACITY_ML: 1,
  FLAGS: 2,
  REFILL_THRESHOLD_ML: 3,
  DISPENSE_RATE_ML_S_X10: 4,
  /** Proportional valve opening while dispensing, 0–100 % (drives AO_Valve_T<k>_Angle). */
  VALVE_OPENING_PCT: 5,
} as const;
export const TANK_FLAG_BITS = { ENABLED: 0, REFILLING: 1, LOW: 2 } as const;
export const TANK_BLOCK = { start: TANK_BASE, length: TANK_SIZE * MAX_TANKS };

export function tankRegister(slot: number, field: number): number {
  return TANK_BASE + (slot - 1) * TANK_SIZE + field;
}

// ---------------------------------------------------------------------------
// Holding registers — container tracking slots (100 + 5·i, i = 0..7)
// ---------------------------------------------------------------------------

export const CONTAINER_SLOTS = 8;
export const CONTAINER_BASE = 100;
export const CONTAINER_SIZE = 5;
export const CONTAINER_FIELD = {
  /** 0 = empty slot. */
  ID: 0,
  STATUS: 1,
  FILL_ML_X10: 2,
  TARGET_ML_X10: 3,
} as const;
export const CONTAINER_BLOCK = { start: CONTAINER_BASE, length: CONTAINER_SIZE * CONTAINER_SLOTS };

export function containerRegister(index: number, field: number): number {
  return CONTAINER_BASE + index * CONTAINER_SIZE + field;
}

/** CONTAINER_FIELD.STATUS values. FILL = 10 + bay number (11..12 on this line). */
export const CONTAINER_STATUS = {
  NONE: 0,
  SCAN: 1,
  SCAN_REJECTED: 2,
  LABEL: 3,
  FILL_BASE: 10,
  MIX: 20,
  QC: 21,
  /** Accepted, sorted to lane A (or accepted on a line without a sort diverter). */
  OUTPUT: 22,
  REJECTED: 23,
  CAP: 24,
  /** Lid press cylinder, between the arm and the fill check. */
  PRESS: 25,
  SORT: 26,
  /** Accepted, sorted to lane B. */
  OUTPUT_LANE_B: 27,
} as const;

// ---------------------------------------------------------------------------
// Holding registers — event ring (200..232)
// ---------------------------------------------------------------------------

export const EVENT_BASE = 200;
export const EVENT_SLOTS = 8;
export const EVENT_SIZE = 4;
/** EVENT_BASE holds the sequence number of the newest event (0 = none yet). */
export const EVENT_LAST_SEQ = EVENT_BASE;
/** Entries start at EVENT_BASE + 1, newest first. */
export const EVENT_FIELD = { SEQ: 0, CODE: 1, ARG1: 2, ARG2: 3 } as const;
export const EVENT_BLOCK = { start: EVENT_BASE, length: 1 + EVENT_SIZE * EVENT_SLOTS };

export function eventRegister(index: number, field: number): number {
  return EVENT_BASE + 1 + index * EVENT_SIZE + field;
}

// ---------------------------------------------------------------------------
// Holding registers — scan mailbox (300..338)
//
// The PLC holds a container at SCAN and writes its id to Scan.Request. The
// scanner node (ESP32 #1) triggers the barcode scanner, writes the raw text it
// read (or a no-read status), and writes the same id to Scan.Done last. The
// PLC validates the text itself (PT1 format, tank count, volume sum), publishes
// the result, clears Scan.Request and releases the container. The node never
// interprets the barcode.
// ---------------------------------------------------------------------------

/** Registers of barcode text: 2 ASCII characters per register, first character in the high byte. */
export const SCAN_TEXT_REGISTERS = 32;
export const SCAN_TEXT_MAX_CHARS = SCAN_TEXT_REGISTERS * 2;

export const SCAN = {
  /** Container id held at SCAN waiting for a read, 0 = none. Written by the PLC. */
  REQUEST: 300,
  /** Scanner node writes the container id after Status/Length/Text — always last. */
  DONE: 301,
  /** SCAN_STATUS value from the scanner node. */
  STATUS: 302,
  /** Characters of barcode text in Scan.Text (0..SCAN_TEXT_MAX_CHARS). */
  LENGTH: 303,
  /** Scan.Text1..32 at 304..335. */
  TEXT_BASE: 304,
  /** PLC's validation of the text (BARCODE_ERROR_CODES, 7 = NO_READ). */
  PARSE_RESULT: 336,
  /** Container id Scan.ParseResult and Scan.TotalMl belong to. */
  RESULT_ID: 337,
  /** Recipe total (ml) the PLC decoded, 0 when the barcode was rejected. */
  TOTAL_ML: 338,
} as const;
export const SCAN_BLOCK = { start: 300, length: 39 };

/** Scan.Status values written by the scanner node. */
export const SCAN_STATUS = {
  OK: 0,
  /** Scanner returned nothing within its read timeout. */
  NO_READ: 1,
  /** More than SCAN_TEXT_MAX_CHARS characters; the text is truncated. */
  TOO_LONG: 2,
} as const;

/** Pack barcode text into Scan.Text registers (2 chars per register, high byte first). */
export function packScanText(text: string): number[] {
  const regs = new Array<number>(SCAN_TEXT_REGISTERS).fill(0);
  const bytes = Buffer.from(text, "latin1").subarray(0, SCAN_TEXT_MAX_CHARS);
  for (let i = 0; i < bytes.length; i++) regs[i >> 1] |= i % 2 === 0 ? bytes[i] << 8 : bytes[i];
  return regs;
}

/** Unpack `length` characters from Scan.Text registers. */
export function unpackScanText(regs: ArrayLike<number>, length: number): string {
  const n = Math.min(length, SCAN_TEXT_MAX_CHARS);
  const bytes = Buffer.alloc(n);
  for (let i = 0; i < n; i++) bytes[i] = i % 2 === 0 ? (regs[i >> 1] >> 8) & 0xff : regs[i >> 1] & 0xff;
  return bytes.toString("latin1");
}

// ---------------------------------------------------------------------------
// Holding registers — field node inputs (400..419), written by ESP32 nodes
// ---------------------------------------------------------------------------

export const FIELD = {
  /** Measured level per tank slot, 0.1 ml. This line uses 400 and 401; heartbeats stay at 410–412. */
  TANK_LEVEL_BASE: 400,
  /** Heartbeat of the tank-level node (increments ≥ 1 Hz). */
  TANK_NODE_HEARTBEAT: 410,
  /** Heartbeat of the scanner node (ESP32 #1: barcode scanner; no labeler on this conveyor). */
  SCANNER_NODE_HEARTBEAT: 411,
  /** Heartbeat of the station node (ESP32 #2: robotic arm + sort sensor). */
  STATION_NODE_HEARTBEAT: 412,
} as const;
export const FIELD_BLOCK = { start: 400, length: 20 };

// ---------------------------------------------------------------------------
// Holding registers — microcontroller stations (420..432)
//
// The PLC makes every decision; the ESP32 nodes only execute and report.
//   LABEL: PLC writes the container id to LabelRequest; the scanner node fires
//          the label applicator and writes the id to LabelDone.
//   ARM:   PLC writes ArmCmd, then a new ArmCmdSeq. The station node runs that
//          one command, then writes ArmResult and ArmDoneSeq = ArmCmdSeq. The
//          PLC sequences HOME → PICK_LID → (container at CAP) PLACE_LID →
//          PICK_LID …, retries a failed pick, and faults the line.
//   SORT:  PLC writes the container id at QC to SortRequest; the station node
//          measures the bottle height, writes SortHeightMm, then SortDone = id.
//          The PLC classifies the bottle type from the height.
// Nodes move actuators only while RunPermit = 1 and Sys.PlcHeartbeat changes.
// ---------------------------------------------------------------------------

export const STATION = {
  /** 1 = line running with the safety circuit closed. ESP32 actuators must stop when 0. */
  RUN_PERMIT: 420,
  LABEL_REQUEST: 421,
  LABEL_DONE: 422,
  /** ARM_CMD value. Written by the PLC before ArmCmdSeq. */
  ARM_CMD: 423,
  /** PLC increments (1..65535, skipping 0) to issue ArmCmd. */
  ARM_CMD_SEQ: 424,
  /** Station node copies ArmCmdSeq here when the command has finished (after ArmResult). */
  ARM_DONE_SEQ: 425,
  /** ARM_RESULT value of the last finished command. */
  ARM_RESULT: 426,
  /** ARM_STATUS_BITS, kept current by the station node. */
  ARM_STATUS: 427,
  SORT_REQUEST: 428,
  SORT_DONE: 429,
  /** Bottle height measured at QC (mm), 0 = no valid reading. Written before SortDone. */
  SORT_HEIGHT_MM: 430,
  /** Fault bits written only by the scanner node: bit0 labeler, bit1 scanner. */
  SCANNER_NODE_FAULTS: 431,
  /** Fault bits written only by the station node: bit0 arm servo bus, bit1 sort sensor. */
  STATION_NODE_FAULTS: 432,
} as const;
export const STATION_BLOCK = { start: 420, length: 13 };

/** Station.ArmCmd values. */
export const ARM_CMD = {
  NONE: 0,
  /** Move to HOME, the arm upright (clear of the belt). The MaxArm leaves the suction pump as it is. */
  HOME: 1,
  /** Suck the top lid from the magazine and return to HOME with the pump on. */
  PICK_LID: 2,
  /** Place the held lid on the container at CAP, release the suction, return to HOME. The lid-press cylinder seats the lid. */
  PLACE_LID: 3,
} as const;

/** Station.ArmResult values. */
export const ARM_RESULT = {
  NONE: 0,
  OK: 1,
  /** PICK_LID found nothing. The MaxArm nozzle has no vacuum sensor, so its firmware does not return this. */
  NO_LID: 2,
  /** PLACE_LID: the lid was lost before it reached the container. The MaxArm firmware does not return this. */
  LID_LOST: 3,
  /** A servo did not answer, reported an error, or missed its position. */
  SERVO_ERROR: 4,
  /** RunPermit dropped (or the PLC heartbeat stopped) during the move. Joints stop and the MaxArm nozzle releases. */
  ABORTED: 5,
  /** Not executed: arm not homed (only HOME allowed), unknown command, or no RunPermit. */
  REFUSED: 6,
} as const;

/** Bits of Station.ArmStatus. */
export const ARM_STATUS_BITS = {
  /** The arm reached HOME since power-up / the last abort. */
  HOMED: 0,
  /** A command is executing. */
  BUSY: 1,
  /** Suction pump is commanded on. On the MaxArm this is not a measured grip. */
  LID_HELD: 2,
} as const;

// ---------------------------------------------------------------------------
// Coils — command pulses
// ---------------------------------------------------------------------------

export const COIL = {
  /** Digital E-Stop: PLC latches it and drops O_Safety_RemoteEStopOK (opens the safety circuit). */
  CMD_DIGITAL_ESTOP: 0,
  /** Release the digital E-Stop latch (does not reset or start). */
  CMD_RELEASE_ESTOP: 1,
  CMD_JOG: 2,
  CMD_FIRE_PUSHER: 3,
  CMD_START: 4,
  CMD_STOP: 5,
  /** Safety reset from the HMI — only honoured if REMOTE_RESET_ALLOWED and in Remote mode. */
  CMD_RESET: 6,
  /** Simulation only (LINE_STATE.SIMULATION): local panel push-buttons. */
  SIM_LOCAL_START: 8,
  SIM_LOCAL_STOP: 9,
  SIM_LOCAL_RESET: 10,
  SIM_LOCAL_JOG: 11,
  /** Operator: tank 1 refilled by hand. Level returns to capacity. */
  CMD_TANK1_REFILLED: 12,
  /** Operator: tank 2 refilled by hand. Level returns to capacity. */
  CMD_TANK2_REFILLED: 13,
} as const;
export const COIL_COUNT = 16;

// ---------------------------------------------------------------------------
// Holding registers — simulation inputs (450..452). Only honoured while
// LINE_STATE.SIMULATION = 1 (virtual PLC, or a PLC with SimInputs enabled).
// ---------------------------------------------------------------------------

export const SIM = {
  /** Simulated physical E-Stop buttons: bit i = button i pressed. */
  PHYSICAL_ESTOP_MASK: 450,
  /** Simulated Local/Remote key switch: 1 = LOCAL, 0 = REMOTE. */
  LOCAL_MODE: 451,
  /**
   * Bench override (virtual PLC only): bit (code - 1) set = FaultCode `code`
   * is not latched. The Micro850 does not map this register.
   */
  FAULT_BYPASS: 452,
} as const;
export const SIM_BLOCK = { start: 450, length: 3 };

// ---------------------------------------------------------------------------
// Scaling helpers
// ---------------------------------------------------------------------------

export function u16(value: number): number {
  const v = Math.round(value);
  return ((v % 65536) + 65536) % 65536;
}

/** Clamp to UINT16 range (for non-wrapping quantities such as levels). */
export function clampU16(value: number): number {
  return Math.max(0, Math.min(65535, Math.round(value)));
}

export function bit(value: number, index: number): boolean {
  return ((value >> index) & 1) === 1;
}

// ---------------------------------------------------------------------------
// Documentation table
// ---------------------------------------------------------------------------

export function registerTable(): RegisterDef[] {
  const rows: RegisterDef[] = [
    { address: SYS.PROTOCOL_VERSION, name: "Sys.ProtocolVersion", access: "R", unit: "—", description: `Register map version (currently ${PROTOCOL_VERSION}). Bridge refuses to run on a mismatch.` },
    { address: SYS.PLC_HEARTBEAT, name: "Sys.PlcHeartbeat", access: "R", unit: "count", description: "Incremented by the PLC at ≥ 1 Hz. Bridge marks the PLC offline if it stops changing for 3 s." },
    { address: SYS.LINE_STATE, name: "Sys.LineState", access: "R", unit: "bits", description: "bit0 RUNNING, bit1 ESTOP_ACTIVE, bit2 SAFETY_OK (safety relay closed), bit3 FAULT (station fault latched, see Sys.FaultCode), bit4 HMI_LINK_OK, bit5 DIGITAL_ESTOP, bit6 PHYSICAL_ESTOP, bit7 RESET_REQUIRED, bit8 LOCAL_MODE, bit9 REMOTE_RESET_ALLOWED, bit10 SIMULATION." },
    { address: SYS.TANK_COUNT, name: "Sys.TankCount", access: "R", unit: "count", description: "Enabled tank modules." },
    { address: SYS.TANK_ENABLE_MASK, name: "Sys.TankEnableMask", access: "RW", unit: "bits", description: "bit k-1 = tank slot k enabled. HMI add/remove tank writes this. PLC refuses a mask of 0; in-flight containers that still need a disabled tank are rejected (under-filled). Queued recipes with the old tank count are held back (event 19)." },
    { address: SYS.COUNT_ACCEPTED, name: "Counts.Accepted", access: "R", unit: "count", description: "Containers accepted since PLC start (wraps)." },
    { address: SYS.COUNT_REJECTED, name: "Counts.Rejected", access: "R", unit: "count", description: "Containers rejected, incl. scan rejects and jams (wraps)." },
    { address: SYS.COUNT_TOTAL, name: "Counts.Total", access: "R", unit: "count", description: "Accepted + rejected (wraps)." },
    { address: SYS.THROUGHPUT_CPM_X100, name: "Perf.ThroughputCpm", access: "R", unit: "cpm × 100", description: "Accepted containers per minute, rolling window." },
    { address: SYS.OEE_AVAILABILITY_X1000, name: "Oee.Availability", access: "R", unit: "× 1000", description: "0 while the line is not running (stopped, E-Stop, reset pending)." },
    { address: SYS.OEE_PERFORMANCE_X1000, name: "Oee.Performance", access: "R", unit: "× 1000", description: "" },
    { address: SYS.OEE_QUALITY_X1000, name: "Oee.Quality", access: "R", unit: "× 1000", description: "" },
    { address: SYS.OEE_OVERALL_X1000, name: "Oee.Overall", access: "R", unit: "× 1000", description: "" },
    { address: SYS.HMI_HEARTBEAT, name: "Sys.HmiHeartbeat", access: "RW", unit: "count", description: "Written by the Pi bridge every poll. PLC clears HMI_LINK_OK if it stops changing (alarm only — never a safety function)." },
    { address: SYS.UPTIME_S, name: "Sys.UptimeS", access: "R", unit: "s (wraps)", description: "Seconds since PLC run start." },
    { address: SYS.ACTIVE_CONTAINERS, name: "Sys.ActiveContainers", access: "R", unit: "count", description: "Containers currently on the belt." },
    { address: SYS.PHYSICAL_ESTOP_MASK, name: "Sys.PhysicalEStopMask", access: "R", unit: "bits", description: "bit i = physical E-Stop button i pressed, from the safety relay's monitoring contacts (bit0 line start, bit1 line end — config.safety.eStopButtons)." },
    { address: SYS.COUNT_LANE_A, name: "Counts.LaneA", access: "R", unit: "count", description: "Accepted containers sorted to Lane 1 (config.sort.lanes[0], tag Counts.LaneA) (wraps)." },
    { address: SYS.COUNT_LANE_B, name: "Counts.LaneB", access: "R", unit: "count", description: "Accepted containers sorted to Lane 2 (config.sort.lanes[1], tag Counts.LaneB) (wraps)." },
    { address: SYS.FAULT_CODE, name: "Sys.FaultCode", access: "R", unit: "code", description: "First latched station fault, 0 = none: 1 labeler, 2 scanner, 3 arm servo, 4 arm could not pick a lid, 5 arm dropped the lid, 6 sort sensor, 7 scanner node offline, 8 station node offline. Cleared by RESET once the cause is gone." },
  ];

  const tankFields: Array<[number, string, Access, string, string]> = [
    [TANK_FIELD.LEVEL_ML_X10, "LevelMl", "R", "ml × 10", "Measured level (from field node or analog input)."],
    [TANK_FIELD.CAPACITY_ML, "CapacityMl", "R", "ml", "Usable capacity."],
    [TANK_FIELD.FLAGS, "Flags", "R", "bits", "bit0 ENABLED, bit1 REFILLING, bit2 LOW."],
    [TANK_FIELD.REFILL_THRESHOLD_ML, "RefillThresholdMl", "R", "ml", "Auto-refill starts below this level."],
    [TANK_FIELD.DISPENSE_RATE_ML_S_X10, "DispenseRate", "R", "ml/s × 10", "Calibrated flow through the valve at ValveOpeningPct."],
    [TANK_FIELD.VALVE_OPENING_PCT, "ValveOpeningPct", "R", "%", "Proportional valve opening while dispensing (drives AO_Valve_T<k>_Angle)."],
  ];
  for (let slot = 1; slot <= MAX_TANKS; slot++) {
    for (const [field, name, access, unit, description] of tankFields) {
      rows.push({ address: tankRegister(slot, field), name: `Tank${slot}.${name}`, access, unit, description: slot === 1 ? description : "" });
    }
  }

  const containerFields: Array<[number, string, string, string]> = [
    [CONTAINER_FIELD.ID, "Id", "—", "Container id, 0 = empty slot."],
    [CONTAINER_FIELD.STATUS, "Status", "code", `0 none, 1 scan, 2 scan-rejected (QR reject at the scan gate), 3 label (only when a LABEL station is configured), 11..${10 + MAX_TANKS} fill at bay n (10+n), 20 mix, 21 fill check and fill reject, 22 accepted to Lane 1, 23 rejected at the fill reject, 24 capping arm, 25 lid press, 26 sort diverter, 27 accepted to Lane 2.`],
    [CONTAINER_FIELD.FILL_ML_X10, "FillMl", "ml × 10", "Dispensed so far."],
    [CONTAINER_FIELD.TARGET_ML_X10, "TargetMl", "ml × 10", "Recipe total."],
  ];
  for (let i = 0; i < CONTAINER_SLOTS; i++) {
    for (const [field, name, unit, description] of containerFields) {
      rows.push({ address: containerRegister(i, field), name: `Container${i + 1}.${name}`, access: "R", unit, description: i === 0 ? description : "" });
    }
  }

  rows.push({ address: EVENT_LAST_SEQ, name: "Events.LastSeq", access: "R", unit: "count", description: "Sequence number of the newest event (wraps; 0 = none)." });
  for (let i = 0; i < EVENT_SLOTS; i++) {
    const d = i === 0;
    rows.push({ address: eventRegister(i, EVENT_FIELD.SEQ), name: `Event${i + 1}.Seq`, access: "R", unit: "count", description: d ? "Entries are newest first; Event1 is the newest." : "" });
    rows.push({ address: eventRegister(i, EVENT_FIELD.CODE), name: `Event${i + 1}.Code`, access: "R", unit: "EventCode", description: d ? "See the event code table." : "" });
    rows.push({ address: eventRegister(i, EVENT_FIELD.ARG1), name: `Event${i + 1}.Arg1`, access: "R", unit: "—", description: "" });
    rows.push({ address: eventRegister(i, EVENT_FIELD.ARG2), name: `Event${i + 1}.Arg2`, access: "R", unit: "—", description: "" });
  }

  rows.push(
    { address: SCAN.REQUEST, name: "Scan.Request", access: "R", unit: "id", description: "Container id held at SCAN waiting for a read, 0 = none. A new non-zero value tells the scanner node to trigger one read." },
    { address: SCAN.DONE, name: "Scan.Done", access: "RW", unit: "id", description: "Scanner node writes the container id after Status, Length and Text (always last). The PLC acts when Done = Request." },
    { address: SCAN.STATUS, name: "Scan.Status", access: "RW", unit: "code", description: "0 OK, 1 NO_READ (nothing within the read timeout), 2 TOO_LONG (text truncated)." },
    { address: SCAN.LENGTH, name: "Scan.Length", access: "RW", unit: "chars", description: `Characters in Scan.Text (0..${SCAN_TEXT_MAX_CHARS}).` },
  );
  for (let i = 0; i < SCAN_TEXT_REGISTERS; i++) {
    rows.push({ address: SCAN.TEXT_BASE + i, name: `Scan.Text${i + 1}`, access: "RW", unit: "2 × ASCII", description: i === 0 ? "Raw barcode text exactly as read, 2 characters per register, first character in the high byte, unused bytes 0. The node does not interpret it." : "" });
  }
  rows.push(
    { address: SCAN.PARSE_RESULT, name: "Scan.ParseResult", access: "R", unit: "code", description: "PLC's validation of the text: 0 OK, 1 BAD_HEADER, 2 BAD_TOTAL, 3 TANK_COUNT_MISMATCH, 4 NEGATIVE_VOLUME, 5 VOLUME_SUM_MISMATCH, 6 MALFORMED, 7 NO_READ. Non-zero → the PLC ejects the container at the scan gate (QR reject) before either valve opens." },
    { address: SCAN.RESULT_ID, name: "Scan.ResultId", access: "R", unit: "id", description: "Container id that Scan.ParseResult and Scan.TotalMl belong to." },
    { address: SCAN.TOTAL_ML, name: "Scan.TotalMl", access: "R", unit: "ml", description: "Recipe total the PLC decoded (0 when rejected)." },
  );

  for (let k = 1; k <= MAX_TANKS; k++) {
    rows.push({ address: FIELD.TANK_LEVEL_BASE + k - 1, name: `Field.Tank${k}LevelMl`, access: "RW", unit: "ml × 10", description: k === 1 ? "Written by the ESP32 tank-level node; PLC validates range and heartbeat before using it." : "" });
  }
  rows.push(
    { address: FIELD.TANK_NODE_HEARTBEAT, name: "Field.TankNodeHeartbeat", access: "RW", unit: "count", description: "ESP32 tank node increments ≥ 1 Hz." },
    { address: FIELD.SCANNER_NODE_HEARTBEAT, name: "Field.ScannerNodeHeartbeat", access: "RW", unit: "count", description: "ESP32 scanner node (barcode scanner; no labeler on this conveyor) increments ≥ 1 Hz." },
    { address: FIELD.STATION_NODE_HEARTBEAT, name: "Field.StationNodeHeartbeat", access: "RW", unit: "count", description: "ESP32 station node (robotic arm + sort sensor) increments ≥ 1 Hz." },
    { address: STATION.RUN_PERMIT, name: "Station.RunPermit", access: "R", unit: "0/1", description: "1 = line running with the safety circuit closed. ESP32 nodes must stop their actuators when 0 or when Sys.PlcHeartbeat stops changing for 1 s. Not a safety function: actuator power still goes through the safety relay." },
    { address: STATION.LABEL_REQUEST, name: "Station.LabelRequest", access: "R", unit: "id", description: "Container id held at LABEL waiting for its label, 0 = none." },
    { address: STATION.LABEL_DONE, name: "Station.LabelDone", access: "RW", unit: "id", description: "Scanner node writes the container id once the label is applied." },
    { address: STATION.ARM_CMD, name: "Station.ArmCmd", access: "R", unit: "code", description: "MaxArm command: 0 none, 1 HOME, 2 PICK_LID (suction the top lid from the magazine), 3 PLACE_LID (set the lid on the container at CAP, release suction, return HOME). The lid-press cylinder seats the lid. Written before ArmCmdSeq." },
    { address: STATION.ARM_CMD_SEQ, name: "Station.ArmCmdSeq", access: "R", unit: "count", description: "PLC increments (1..65535, skips 0) to issue ArmCmd. The station node runs each sequence number once." },
    { address: STATION.ARM_DONE_SEQ, name: "Station.ArmDoneSeq", access: "RW", unit: "count", description: "Station node copies ArmCmdSeq here when the command has finished, after writing ArmResult." },
    { address: STATION.ARM_RESULT, name: "Station.ArmResult", access: "RW", unit: "code", description: "1 OK, 2 NO_LID (pick found nothing; the MaxArm has no vacuum sensor and does not return this), 3 LID_LOST (not returned by the MaxArm), 4 SERVO_ERROR, 5 ABORTED (permit lost: joints stopped, nozzle released), 6 REFUSED (not homed / unknown command). The PLC decides retries and faults." },
    { address: STATION.ARM_STATUS, name: "Station.ArmStatus", access: "RW", unit: "bits", description: "bit0 HOMED, bit1 BUSY, bit2 LID_HELD (MaxArm: suction pump commanded on, not a measured grip). Kept current by the station node." },
    { address: STATION.SORT_REQUEST, name: "Station.SortRequest", access: "R", unit: "id", description: "Container id at the sort sensor (QC) waiting for a height reading, 0 = none." },
    { address: STATION.SORT_DONE, name: "Station.SortDone", access: "RW", unit: "id", description: "Station node writes the container id after SortHeightMm." },
    { address: STATION.SORT_HEIGHT_MM, name: "Station.SortHeightMm", access: "RW", unit: "mm", description: "Measured bottle height, 0 = no valid reading. The PLC classifies the bottle type (config.sort) and rejects a mismatch with the recipe (BOTTLE_TYPE_MISMATCH)." },
    { address: STATION.SCANNER_NODE_FAULTS, name: "Station.ScannerNodeFaults", access: "RW", unit: "bits", description: "Written only by the scanner node: bit0 labeler, bit1 scanner module not answering. Any bit → the PLC latches a fault and stops the line." },
    { address: STATION.STATION_NODE_FAULTS, name: "Station.StationNodeFaults", access: "RW", unit: "bits", description: "Written only by the station node: bit0 arm servo bus, bit1 sort sensor. Same handling." },
    { address: SIM.PHYSICAL_ESTOP_MASK, name: "Sim.PhysicalEStopMask", access: "RW", unit: "bits", description: "SIMULATION ONLY: drives the physical E-Stop inputs. Ignored unless LineState.SIMULATION = 1. A physical PLC must never act on it with real outputs powered." },
    { address: SIM.LOCAL_MODE, name: "Sim.LocalMode", access: "RW", unit: "0/1", description: "SIMULATION ONLY: Local/Remote key switch (1 = LOCAL)." },
    { address: SIM.FAULT_BYPASS, name: "Sim.FaultBypass", access: "RW", unit: "bits", description: "VIRTUAL PLC ONLY (bench override): bit (FaultCode - 1) set = that fault is not latched. The Micro850 does not map it." },
  );
  return rows;
}

export function coilTable(): RegisterDef[] {
  return [
    { address: COIL.CMD_DIGITAL_ESTOP, name: "Cmd.DigitalEStop", access: "RW", unit: "pulse", description: "Digital E-Stop. PLC latches DIGITAL_ESTOP and de-energizes O_Safety_RemoteEStopOK, which opens the hardwired safety circuit. Always accepted, any mode." },
    { address: COIL.CMD_RELEASE_ESTOP, name: "Cmd.ReleaseEStop", access: "RW", unit: "pulse", description: "Release the digital E-Stop latch. Does not reset or start the line." },
    { address: COIL.CMD_JOG, name: "Cmd.Jog", access: "RW", unit: "pulse", description: "Jog the belt one step. Remote mode, line stopped, safety circuit reset." },
    { address: COIL.CMD_FIRE_PUSHER, name: "Cmd.FirePusher", access: "RW", unit: "pulse", description: "Fire the reject diverter on the container at the sort sensor or reject diverter. Remote mode, no E-Stop." },
    { address: COIL.CMD_START, name: "Cmd.Start", access: "RW", unit: "pulse", description: "Start the line. Remote mode, safety circuit reset, no E-Stop." },
    { address: COIL.CMD_STOP, name: "Cmd.Stop", access: "RW", unit: "pulse", description: "Controlled stop. Always accepted, any mode." },
    { address: COIL.CMD_RESET, name: "Cmd.Reset", access: "RW", unit: "pulse", description: "Safety reset from the HMI. Only if REMOTE_RESET_ALLOWED, Remote mode, and no E-Stop active; otherwise refused (event COMMAND_REFUSED)." },
    { address: COIL.SIM_LOCAL_START, name: "Sim.LocalStart", access: "RW", unit: "pulse", description: "SIMULATION ONLY: local panel START push-button." },
    { address: COIL.SIM_LOCAL_STOP, name: "Sim.LocalStop", access: "RW", unit: "pulse", description: "SIMULATION ONLY: local panel STOP push-button." },
    { address: COIL.SIM_LOCAL_RESET, name: "Sim.LocalReset", access: "RW", unit: "pulse", description: "SIMULATION ONLY: local panel RESET push-button." },
    { address: COIL.SIM_LOCAL_JOG, name: "Sim.LocalJog", access: "RW", unit: "pulse", description: "SIMULATION ONLY: local panel JOG push-button." },
    { address: COIL.CMD_TANK1_REFILLED, name: "Cmd.Tank1Refilled", access: "RW", unit: "pulse", description: "Operator refilled tank 1 by hand. Sets that tank's level to capacity." },
    { address: COIL.CMD_TANK2_REFILLED, name: "Cmd.Tank2Refilled", access: "RW", unit: "pulse", description: "Operator refilled tank 2 by hand. Sets that tank's level to capacity." },
  ];
}

// ---------------------------------------------------------------------------
// Holding registers — external plant field I/O (460..499). VIRTUAL PLC ONLY.
// A 3D plant simulator (ProtoTwin) owns the presence sensors and reads the
// field outputs, one register per point (0/1), so a Modbus client can map each
// point to one signal. Not part of the Micro850 map: the real PLC reads these
// points from wiring (docs/prototype/prototwin.md).
// ---------------------------------------------------------------------------

/** Stations with a presence sensor, in belt order. Index i ↔ PLANT.INPUT_BASE + i. */
export const PLANT_SENSOR_STATIONS = ["SCAN", "BAY-1", "BAY-2", "CAP", "PRESS", "QC", "GATE", "SORT"] as const;
/** Stations with a stopper, in belt order. Index i ↔ PLANT.STOPPER_BASE + i. */
export const PLANT_STOPPER_STATIONS = ["SCAN", "BAY-1", "BAY-2", "CAP", "PRESS", "QC", "GATE"] as const;

export const PLANT = {
  /** RW. 1 = the external plant owns the presence sensors (and loads the cans). */
  MODE: 460,
  /** RW. Presence sensors, one register each: SCAN, BAY-1, BAY-2, CAP, PRESS, QC, GATE, SORT (461..468). */
  INPUT_BASE: 461,
  /** RW. bit i = the plant provides sensor PLANT_SENSOR_STATIONS[i]. 0 is read as "all" (0xFF). */
  SENSOR_MASK: 470,
  /** R. Field outputs, one register each (480..489). */
  BELT_RUN: 480,
  VALVE_T1_OPEN: 481,
  VALVE_T2_OPEN: 482,
  QR_REJECT_EXTEND: 483,
  LID_PRESS_EXTEND: 484,
  REJECT_DIVERTER_EXTEND: 485,
  SORT_DIVERTER_LANE_B: 486,
  STACK_GREEN: 487,
  STACK_AMBER: 488,
  STACK_RED: 489,
  /** R. Stoppers, one register each, 1 = retracted (release): SCAN, BAY-1, BAY-2, CAP, PRESS, QC, GATE (490..496). */
  STOPPER_BASE: 490,
  /** R. Robotic arm motion for animation: 0 idle, 1 HOME, 2 PICK_LID, 3 PLACE_LID. */
  ARM_MOTION: 497,
  /** R. Can id the line is holding at SCAN, 0 = none (so the plant can label its cans). */
  SCAN_CONTAINER_ID: 498,
} as const;
export const PLANT_BLOCK = { start: 460, length: 40 };

export function plantTable(): RegisterDef[] {
  const rows: RegisterDef[] = [
    { address: PLANT.MODE, name: "Plant.Mode", access: "RW", unit: "0/1", description: "1 = the external plant (ProtoTwin) owns the presence sensors and loads the cans; the virtual PLC stops its own feed timer and waits for each sensor." },
  ];
  PLANT_SENSOR_STATIONS.forEach((id, i) =>
    rows.push({ address: PLANT.INPUT_BASE + i, name: `Plant.${id.replace("-", "")}_Present`, access: "RW", unit: "0/1", description: `Presence sensor at ${id} (I_${id.replace("-", "")}_Present on the Micro850). Written by the plant.` }),
  );
  rows.push({ address: PLANT.SENSOR_MASK, name: "Plant.SensorMask", access: "RW", unit: "bits", description: "bit i = the plant models sensor i (order as above). Stations whose bit is 0 keep the twin's travel timer. 0 = all sensors." });
  const outs: Array<[number, string, string]> = [
    [PLANT.BELT_RUN, "O_Belt_Run", "Conveyor running."],
    [PLANT.VALVE_T1_OPEN, "O_Valve_T1_Open", "Tank T1 valve open (dispensing at BAY-1)."],
    [PLANT.VALVE_T2_OPEN, "O_Valve_T2_Open", "Tank T2 valve open (dispensing at BAY-2)."],
    [PLANT.QR_REJECT_EXTEND, "O_QrReject_Extend", "Scan-gate ejector out (bad QR), held 1 s."],
    [PLANT.LID_PRESS_EXTEND, "O_LidPress_Extend", "Lid-press cylinder down."],
    [PLANT.REJECT_DIVERTER_EXTEND, "O_RejectDiverter_Extend", "Fill-reject pusher out, held 1 s."],
    [PLANT.SORT_DIVERTER_LANE_B, "O_SortDiverter_LaneB", "Sort gate set to Lane 2 for the next can."],
    [PLANT.STACK_GREEN, "O_Stack_Green", "Running."],
    [PLANT.STACK_AMBER, "O_Stack_Amber", "Stopped or reset required."],
    [PLANT.STACK_RED, "O_Stack_Red", "E-Stop or latched fault."],
  ];
  for (const [address, tag, d] of outs) rows.push({ address, name: `Plant.${tag}`, access: "R", unit: "0/1", description: d });
  PLANT_STOPPER_STATIONS.forEach((id, i) =>
    rows.push({ address: PLANT.STOPPER_BASE + i, name: `Plant.O_${id.replace("-", "")}_Stopper`, access: "R", unit: "0/1", description: `Stopper at ${id}: 1 = retracted (can passes), 0 = extended (can held).` }),
  );
  rows.push({ address: PLANT.ARM_MOTION, name: "Plant.ArmMotion", access: "R", unit: "code", description: "Arm move in progress: 0 idle, 1 HOME, 2 PICK_LID, 3 PLACE_LID." });
  rows.push({ address: PLANT.SCAN_CONTAINER_ID, name: "Plant.ScanContainerId", access: "R", unit: "id", description: "Container id held at SCAN, 0 = none." });
  return rows;
}
