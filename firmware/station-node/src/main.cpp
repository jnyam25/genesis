// ESP32 #2 station node, running on the MaxArm's own controller: suction arm
// (lifts a lid from the magazine and places it on the container at CAP) +
// sort height sensor at QC.
//
//   ARM   PLC writes Station.ArmCmd, then a new Station.ArmCmdSeq (≠ ArmDoneSeq).
//         The node runs that one command (arm.h), writes Station.ArmResult, then
//         Station.ArmDoneSeq = ArmCmdSeq. Station.ArmStatus is kept current.
//   SORT  Station.SortRequest = id (≠ SortDone) → measure the bottle height →
//         Station.SortHeightMm, then Station.SortDone = id. The PLC classifies.
// Fault bits (Station.StationNodeFaults), live while the cause lasts:
//   bit0 arm: a joint servo stopped answering, a path point is unreachable, or teach mode on
//   bit1 sort sensor not answering

#include <Arduino.h>
#include <VL53L1X.h>
#include <WiFi.h>
#include <Wire.h>

#include <algorithm>

#include "arm.h"
#include "genesis_node.h"
#include "nozzle.h"

static node::Config config;
static node::PlcLink plc;
static node::Console console;
static BusServo bus;
static Nozzle nozzle;
static Arm arm;
static VL53L1X tof;

static const uint32_t POLL_MS = 50;
static const uint32_t IR_COOLDOWN_MS = 1000;  // after a local pick+place, before the IR may trigger again

static std::vector<node::Setting> settings() {
  auto s = node::networkSettings("192.168.10.33");
  s.insert(s.end(), {
      {"bus_rx", "35", "HTS-35H bus UART RX (MaxArm board)"},
      {"bus_tx", "12", "HTS-35H bus UART TX (MaxArm board)"},
      {"bus_txen", "14", "bus buffer TX-enable (MaxArm transmitEnablePin). -1 = not driven: the servos then do not answer on this board"},
      {"bus_rxen", "13", "bus buffer RX-enable (MaxArm receiveEnablePin)"},
      {"bus_echo", "0", "1 = TX and RX share one wire (the MaxArm buffer does not echo)"},
      {"move_ms", "500", "move time between waypoints (ms)"},
      {"approach_ms", "500", "move time down onto the lid and back up (ms)"},
      {"slow_ms", "2500", "HOME move time from an unknown position (ms)"},
      {"suck_ms", "600", "pump-on dwell on the lid before lifting (ms)"},
      {"release_ms", "1000", "valve-open time to drop the lid (ms)"},
      {"tolerance", "40", "allowed position error after a move (0-1000)"},
      {"pump_a", "19", "air pump M1, high to suck (proven by the lid demo)"},
      {"pump_b", "21", "air pump M1 return, held low"},
      {"valve_a", "5", "solenoid M2, high to release (proven by the lid demo)"},
      {"valve_b", "18", "solenoid M2 return, held low"},
      {"nozzle_pin", "15", "LFD-01M nozzle servo, PWM port 1"},
      {"nozzle_us", "1500", "nozzle pulse (us). 1500 is centered; lids are round"},
      {"x_sign", "-1", "-1 = the demo board's proven direction (offsets as in Consistent Lid Drops.txt); 1 flips every X offset"},
      {"x_mag", "10,-35,-125", "nozzle on the top lid: dx,dy,dz mm from HOME"},
      {"x_lift_z", "-50", "travel height after the pick: dz mm from HOME"},
      {"x_via", "75,50;75,80;125,80;175,80", "HOME -> drop via points at lift height: dx,dy;dx,dy;... (up to 6)"},
      {"x_drop", "200,80,-50", "where the valve opens over the container: dx,dy,dz mm from HOME"},
      {"tof_enable", "1", "1 = use the VL53L1X sort sensor, 0 = off (no retries; the PLC still sees a sort sensor fault)"},
      {"tof_sda", "17", "VL53L1X SDA (replacement ESP32, wired to GPIO 17). GPIO 21 is the pump, so SDA cannot be 21"},
      {"tof_scl", "16", "VL53L1X SCL (replacement ESP32, wired to GPIO 16)"},
      {"tof_mount", "300", "sensor-to-belt distance (mm)"},
      {"tof_min", "30", "heights below this are 'no bottle' (mm)"},
      {"ir_pin", "27", "MH IR obstacle sensor OUT (active LOW). Power the module from 3V3, not 5V"},
      {"ir_mode", "1", "IR proof of concept: 0 off, 1 log only, 2 run pick+place when an object arrives (PLC disconnected only)"},
  });
  return s;
}

/** Parse exactly `n` numbers separated by `sep`. */
static bool parseFloats(const String& text, float* out, uint8_t n, char sep = ',') {
  int from = 0;
  for (uint8_t i = 0; i < n; i++) {
    const int at = text.indexOf(sep, from);
    if ((at < 0) != (i == n - 1)) return false;
    const String part = at < 0 ? text.substring(from) : text.substring(from, at);
    char* end = nullptr;
    out[i] = strtof(part.c_str(), &end);
    if (!part.length() || end == part.c_str()) return false;
    from = at + 1;
  }
  return true;
}

static bool parseXyz(const String& text, kin::Xyz& out) {
  float v[3];
  if (!parseFloats(text, v, 3)) return false;
  out = {v[0], v[1], v[2]};
  return true;
}

static bool parseVia(const String& text, ArmPath& path) {
  path.viaCount = 0;
  int from = 0;
  while (from <= int(text.length()) && text.length()) {
    const int at = text.indexOf(';', from);
    const String part = at < 0 ? text.substring(from) : text.substring(from, at);
    float v[2];
    if (path.viaCount >= ArmPath::MAX_VIA || !parseFloats(part, v, 2)) return false;
    path.via[path.viaCount++] = {v[0], v[1]};
    if (at < 0) break;
    from = at + 1;
  }
  return true;
}

static bool pathOk = false;
static String pathError;

static void loadArmSettings() {
  ArmSettings s;
  ArmPath& p = s.path;
  p.sign = config.getInt("x_sign") < 0 ? -1 : 1;
  pathError = "";
  if (!parseFloats(config.get("x_lift_z"), &p.liftZ, 1)) pathError = "x_lift_z is not a number";
  else if (!parseXyz(config.get("x_mag"), p.mag)) pathError = "x_mag is not dx,dy,dz";
  else if (!parseXyz(config.get("x_drop"), p.drop)) pathError = "x_drop is not dx,dy,dz";
  else if (!parseVia(config.get("x_via"), p)) pathError = "x_via is not dx,dy;dx,dy;... (up to 6)";
  s.moveMs = config.getInt("move_ms");
  s.approachMs = config.getInt("approach_ms");
  s.slowMs = config.getInt("slow_ms");
  s.suckMs = config.getInt("suck_ms");
  s.releaseMs = config.getInt("release_ms");
  s.tolerance = config.getInt("tolerance");
  arm.settings() = s;
  pathOk = !pathError.length() && arm.checkPath(pathError);
  nozzle.setPulse(config.getInt("nozzle_us"));
}

// ---------------------------------------------------------------------------
// Sort height sensor (VL53L1X looking down at the bottle at QC)
// ---------------------------------------------------------------------------

static bool tofOk = false, tofEnabled = true;
static uint32_t tofLastData = 0, tofLastInit = 0;
static int tofMount = 300, tofMin = 30;

static void tofInit() {
  tofLastInit = millis();
  tof.setTimeout(100);
  tofOk = tof.init();
  if (!tofOk) return;
  tof.setDistanceMode(VL53L1X::Short);
  tof.setMeasurementTimingBudget(33000);
  tof.startContinuous(50);
  tofLastData = millis();
}

struct SortJob {
  uint16_t id = 0;
  uint32_t startedAt = 0;
  uint16_t samples[5];
  uint8_t count = 0;
  bool reporting = false;
  uint16_t heightMm = 0;
};
static SortJob sortJob;

static void stepTof() {
  if (!tofEnabled) return;
  if (!tofOk) {
    if (millis() - tofLastInit > 5000) tofInit();
    return;
  }
  if (!tof.dataReady()) {
    if (millis() - tofLastData > 1000) tofOk = false;
    return;
  }
  const uint16_t mm = tof.read(false);
  tofLastData = millis();
  if (sortJob.id && !sortJob.reporting && tof.ranging_data.range_status == VL53L1X::RangeValid && sortJob.count < 5) {
    sortJob.samples[sortJob.count++] = mm;
  }
}

static void stepSort() {
  if (!sortJob.id || sortJob.reporting) return;
  const bool enough = sortJob.count >= 5;
  if (!enough && millis() - sortJob.startedAt < 1000) return;
  uint16_t height = 0;
  if (sortJob.count >= 3) {
    std::sort(sortJob.samples, sortJob.samples + sortJob.count);
    const int h = tofMount - int(sortJob.samples[sortJob.count / 2]);
    if (h >= tofMin) height = h;
  }
  sortJob.heightMm = height;
  sortJob.reporting = true;
}

// ---------------------------------------------------------------------------
// IR proof of concept: an MH obstacle sensor (OUT goes LOW on detect) starts
// pick lid -> place lid locally, without the PLC. Only while the PLC is not
// connected, never in teach mode; re-arms once the object has left.
// ---------------------------------------------------------------------------

static int irPin = -1;
static bool irPresent = false, irArmed = true;
static uint32_t irChangedAt = 0, irTriggers = 0, irDoneAt = 0;
static bool localJob = false;
static uint16_t localStage = 0;  // command running locally: 0, PICK_LID, PLACE_LID

static bool readIrRaw() { return irPin >= 0 && digitalRead(irPin) == LOW; }

static void startLocal(uint16_t cmd) {
  localStage = cmd;
  localJob = arm.start(cmd);
  if (!localJob) Serial.printf("ir: arm refused command %u\n", cmd);
}

static void stepIr(bool plcLinked, bool teach, bool pathValid) {
  if (irPin < 0) return;
  const bool raw = readIrRaw();
  if (raw != irPresent) {
    if (irChangedAt == 0) irChangedAt = millis();
    if (millis() - irChangedAt >= 50) {  // debounce
      irPresent = raw;
      irChangedAt = 0;
      Serial.printf("ir: %s\n", irPresent ? "object detected" : "clear");
      if (!irPresent) irArmed = true;
      const int mode = config.getInt("ir_mode");
      if (irPresent && irArmed && mode == 2) {
        irArmed = false;
        if (plcLinked) Serial.println("ir: ignored, the PLC is in control");
        else if (teach) Serial.println("ir: ignored, teach mode is on");
        else if (!pathValid) Serial.printf("ir: ignored, path invalid: %s\n", pathError.c_str());
        else if (arm.busy() || localJob) Serial.println("ir: ignored, arm busy");
        else if (irDoneAt && millis() - irDoneAt < IR_COOLDOWN_MS) Serial.println("ir: ignored, cooling down");
        else {
          irTriggers++;
          arm.torque(true);
          // Not homed (boot, abort, teach): HOME first, then pick and place.
          Serial.println(arm.homed() ? "ir: starting pick lid" : "ir: homing, then pick lid");
          startLocal(arm.homed() ? reg::ARM_CMD_PICK_LID : reg::ARM_CMD_HOME);
        }
      }
    }
  } else {
    irChangedAt = 0;
  }
  if (localJob && !arm.busy()) {  // stopped elsewhere (the PLC took over)
    localJob = false;
    localStage = 0;
    irDoneAt = millis();
  }
  if (localJob && arm.step(!teach)) {
    const uint16_t result = arm.result();
    Serial.printf("ir: command %u -> result %u\n", localStage, result);
    localJob = false;
    if (result == reg::ARM_RESULT_OK && localStage == reg::ARM_CMD_HOME) startLocal(reg::ARM_CMD_PICK_LID);
    else if (result == reg::ARM_RESULT_OK && localStage == reg::ARM_CMD_PICK_LID) startLocal(reg::ARM_CMD_PLACE_LID);
    else localStage = 0;
    if (!localJob) irDoneAt = millis();
  }
}

// ---------------------------------------------------------------------------
// PLC handshake
// ---------------------------------------------------------------------------

static bool teachMode = false;
static uint16_t runningSeq = 0;
static struct {
  bool pending = false;
  uint16_t seq = 0;
  uint16_t result = 0;
} report;
static uint16_t statusWritten = 0xFFFF, faultsWritten = 0xFFFF;
static uint32_t statusWrittenAt = 0, faultsWrittenAt = 0, lastProbe = 0;
static bool busOk = true;
static uint16_t lastPermit = 0;

static void finishCommand(uint16_t seq, uint16_t result) {
  report.pending = true;
  report.seq = seq;
  report.result = result;
  runningSeq = 0;
  Serial.printf("arm seq %u -> result %u\n", seq, result);
}

static void poll() {
  plc.supervise();
  uint16_t st[reg::STATION_BLOCK_LENGTH];
  if (!plc.read(reg::STATION_BLOCK_START, st, reg::STATION_BLOCK_LENGTH)) return;
  auto at = [&](uint16_t address) { return st[address - reg::STATION_BLOCK_START]; };
  lastPermit = at(reg::STATION_RUN_PERMIT);
  const bool permit = lastPermit == 1 && plc.plcAlive() && !teachMode;

  const uint16_t cmdSeq = at(reg::STATION_ARM_CMD_SEQ);
  uint16_t doneSeq = at(reg::STATION_ARM_DONE_SEQ);

  // Result of the last command: ArmResult first, then ArmDoneSeq.
  if (report.pending && plc.write(reg::STATION_ARM_RESULT, report.result) && plc.write(reg::STATION_ARM_DONE_SEQ, report.seq)) {
    report.pending = false;
    doneSeq = report.seq;
  }

  if (arm.busy() && cmdSeq != runningSeq) {
    arm.step(false);  // the PLC withdrew the command (PLC restart): stop, report nothing
    runningSeq = 0;
  }
  if (!arm.busy() && !report.pending && cmdSeq != 0 && cmdSeq != doneSeq) {
    const uint16_t cmd = at(reg::STATION_ARM_CMD);
    if (!permit || !pathOk || !busOk || !arm.start(cmd)) finishCommand(cmdSeq, reg::ARM_RESULT_REFUSED);
    else runningSeq = cmdSeq;
  }
  if (arm.busy() && arm.step(permit)) finishCommand(runningSeq, arm.result());

  // Sort
  const uint16_t sortReq = at(reg::STATION_SORT_REQUEST), sortDone = at(reg::STATION_SORT_DONE);
  if (sortJob.id && sortReq != sortJob.id) sortJob = SortJob();
  if (!sortJob.id && sortReq != 0 && sortReq != sortDone) {
    sortJob.id = sortReq;
    sortJob.startedAt = millis();
  }
  stepSort();
  if (sortJob.reporting && plc.write(reg::STATION_SORT_HEIGHT_MM, sortJob.heightMm) && plc.write(reg::STATION_SORT_DONE, sortJob.id)) {
    Serial.printf("sort %u: %u mm\n", sortJob.id, sortJob.heightMm);
    sortJob = SortJob();
  }

  // Health, status and fault bits
  if (!arm.busy() && millis() - lastProbe > 500) {
    lastProbe = millis();
    busOk = arm.probe();
  }
  const uint16_t status = arm.statusBits();
  if (status != statusWritten || millis() - statusWrittenAt > 1000) {
    if (plc.write(reg::STATION_ARM_STATUS, status)) {
      statusWritten = status;
      statusWrittenAt = millis();
    }
  }
  const uint16_t faults = ((!busOk || !pathOk || teachMode) ? 1 << reg::STATION_FAULT_BIT_ARM_SERVO : 0) |
                          (!tofOk ? 1 << reg::STATION_FAULT_BIT_SORT_SENSOR : 0);
  if (faults != faultsWritten || millis() - faultsWrittenAt > 1000) {
    if (plc.write(reg::STATION_STATION_NODE_FAULTS, faults)) {
      faultsWritten = faults;
      faultsWrittenAt = millis();
    }
  }
}

// ---------------------------------------------------------------------------
// Console: status and teaching
// ---------------------------------------------------------------------------

static const char* HELP =
    "  status               link, arm, sensor and fault state\n"
    "  teach on|off         teach mode (line must be stopped; the PLC sees an arm fault meanwhile)\n"
    "  limp | hold          servos torque off (move by hand) / on\n"
    "  pos                  joints (servos 1, 2, 3) and nozzle XYZ as dx,dy,dz from HOME\n"
    "  goto home|mag|drop   move to a path point (slowly)\n"
    "  goto dx dy dz [ms]   move to an offset from HOME (mm; X follows x_sign)\n"
    "  jog dx dy dz [ms]    nudge from the current point, e.g. jog 0 0 -2\n"
    "  save mag|drop        store the current nozzle point as x_mag / x_drop\n"
    "  suction on|off       run the pump, or open the valve to release\n"
    "  path                 every command's waypoints, offsets and servo pulses\n"
    "  height               one sort sensor reading\n"
    "  ir                   IR sensor state, mode and trigger count\n"
    "  i2c                  sort sensor wiring check: SDA/SCL idle levels and bus scan\n";

static bool command(const String& cmd, const String& args, Stream& out) {
  if (cmd == "status") {
    out.printf("wifi %s  plc %s %s  heartbeat %s  modbus errors %u  permit %u\n", WiFi.isConnected() ? WiFi.localIP().toString().c_str() : "down",
               plc.plcIp().toString().c_str(), plc.connected() ? "connected" : "disconnected", plc.plcAlive() ? "alive" : "stale", unsigned(plc.errors()), lastPermit);
    out.printf("arm: homed %d busy %d suction %d  path %s  servo bus %s  teach %s\n", arm.homed(), arm.busy(), arm.suctionOn(),
               pathOk ? "ok" : ("INVALID: " + pathError).c_str(), busOk ? "ok" : "FAULT", teachMode ? "ON" : "off");
    out.printf("sort sensor %s\n", !tofEnabled ? "disabled" : tofOk ? "ok" : "FAULT");
    if (irPin >= 0) out.printf("ir sensor %s  mode %d\n", irPresent ? "DETECT" : "clear", int(config.getInt("ir_mode")));
    return true;
  }
  if (cmd == "teach") {
    if (args == "on") {
      if (lastPermit == 1) {
        out.println("refused: stop the line first");
      } else {
        teachMode = true;
        out.println("teach mode ON — the arm ignores PLC commands");
      }
    } else if (args == "off") {
      teachMode = false;
      arm.torque(true);
      arm.unhome();
      loadArmSettings();
      out.printf("teach mode off; path %s. The PLC re-homes the arm on the next start.\n", pathOk ? "ok" : ("INVALID: " + pathError).c_str());
    }
    return true;
  }
  const bool teachCmd = cmd == "limp" || cmd == "hold" || cmd == "save" || cmd == "goto" || cmd == "jog" || cmd == "suction";
  if (teachCmd && !teachMode) {
    out.println("refused: `teach on` first");
    return true;
  }
  if (cmd == "limp" || cmd == "hold") {
    arm.torque(cmd == "hold");
    out.println(cmd == "limp" ? "servos limp — support the arm" : "servos holding");
    return true;
  }
  if (cmd == "pos") {
    int16_t p[JOINTS];
    if (!arm.readAll(p)) {
      out.println("a servo did not answer");
      return true;
    }
    const kin::Xyz o = arm.settings().path.offsetOf(kin::toXyz(p));
    out.printf("joints %d,%d,%d  offset %.0f,%.0f,%.0f mm from HOME\n", p[0], p[1], p[2], o.x, o.y, o.z);
    return true;
  }
  if (cmd == "save") {
    if (args != "mag" && args != "drop") {
      out.println("save mag|drop");
      return true;
    }
    // The commanded point, as the demo's setpos does: with the cup pressed on the
    // lid stack the servos stop short of it. Read the servos only after `limp`.
    kin::Xyz a;
    if (!arm.lastTarget(a) && !arm.readXyz(a)) {
      out.println("a servo did not answer — not saved");
      return true;
    }
    const kin::Xyz o = arm.settings().path.offsetOf(a);
    const String value = String(lroundf(o.x)) + "," + lroundf(o.y) + "," + lroundf(o.z);
    config.set(args == "mag" ? "x_mag" : "x_drop", value);
    loadArmSettings();
    out.printf("x_%s = %s; path %s\n", args.c_str(), value.c_str(), pathOk ? "ok" : ("INVALID: " + pathError).c_str());
    return true;
  }
  if (cmd == "goto" || cmd == "jog") {
    const ArmPath& path = arm.settings().path;
    kin::Xyz target;
    int ms = config.getInt("slow_ms");
    if (cmd == "goto" && (args == "home" || args == "mag" || args == "drop")) {
      target = path.absolute(args == "home" ? kin::Xyz{0, 0, 0} : args == "mag" ? path.mag : path.drop);
    } else {
      float v[4] = {0, 0, 0, 0};
      String a = args;
      a.trim();
      a.replace(" ", ",");
      while (a.indexOf(",,") >= 0) a.replace(",,", ",");
      const bool withMs = parseFloats(a, v, 4);
      if (!withMs && !parseFloats(a, v, 3)) {
        out.printf("%s dx dy dz [ms]%s\n", cmd.c_str(), cmd == "goto" ? "  |  goto home|mag|drop" : "");
        return true;
      }
      if (withMs) ms = int(v[3]);
      if (cmd == "goto") {
        target = path.absolute({v[0], v[1], v[2]});
      } else {
        if (!arm.lastTarget(target) && !arm.readXyz(target)) {
          out.println("a servo did not answer");
          return true;
        }
        kin::Xyz o = path.offsetOf(target);
        target = path.absolute({o.x + v[0], o.y + v[1], o.z + v[2]});
        if (!withMs) ms = 300;
      }
    }
    arm.torque(true);
    const char* why = nullptr;
    if (!arm.moveXyz(target, constrain(ms, 100, 10000), &why)) {
      out.printf("not moved: %s\n", why);
      return true;
    }
    const kin::Xyz o = path.offsetOf(target);
    out.printf("moving to %.0f,%.0f,%.0f\n", o.x, o.y, o.z);
    return true;
  }
  if (cmd == "suction") {
    if (args != "on" && args != "off") {
      out.println("suction on|off");
      return true;
    }
    arm.suction(args == "on");
    out.println(args == "on" ? "pump on" : "valve open, then off");
    return true;
  }
  if (cmd == "path") {
    const ArmPath& p = arm.settings().path;
    out.printf("x_sign %d  path %s\n", int(p.sign), pathOk ? "ok" : ("INVALID: " + pathError).c_str());
    arm.printPath(out);
    out.printf("nozzle %s us\n", config.get("nozzle_us").c_str());
    return true;
  }
  if (cmd == "ir") {
    if (irPin < 0) {
      out.println("ir: no pin configured");
      return true;
    }
    out.printf("ir GPIO %d: raw %s, debounced %s, mode %d, triggers %u%s\n", irPin, readIrRaw() ? "DETECT" : "clear", irPresent ? "DETECT" : "clear",
               int(config.getInt("ir_mode")), unsigned(irTriggers), localJob ? ", running locally" : "");
    return true;
  }
  if (cmd == "i2c") {
    const int sda = config.getInt("tof_sda"), scl = config.getInt("tof_scl");
    if (sda == scl) {
      out.println("tof_sda and tof_scl are the same pin");
      return true;
    }
    Wire.end();
    pinMode(sda, INPUT);
    pinMode(scl, INPUT);
    delay(2);
    const int sdaExt = digitalRead(sda), sclExt = digitalRead(scl);
    pinMode(sda, INPUT_PULLUP);
    pinMode(scl, INPUT_PULLUP);
    delay(2);
    const int sdaPu = digitalRead(sda), sclPu = digitalRead(scl);
    out.printf("SDA GPIO %d: idle %s, with internal pull-up %s\n", sda, sdaExt ? "HIGH" : "LOW", sdaPu ? "HIGH" : "LOW");
    out.printf("SCL GPIO %d: idle %s, with internal pull-up %s\n", scl, sclExt ? "HIGH" : "LOW", sclPu ? "HIGH" : "LOW");
    if (!sdaPu || !sclPu) out.println("  a line held LOW even with a pull-up: shorted to GND, sensor unpowered, or wired to the wrong pin");
    else if (!sdaExt || !sclExt) out.println("  a line is only HIGH with the internal pull-up: no external pull-up, or that wire is not reaching the sensor board");
    Wire.begin(sda, scl);
    Wire.setClock(100000);
    int found = 0;
    Wire.setTimeOut(20);
    for (uint8_t a = 1; a < 127; a++) {
      node::watchdogFeed();
      Wire.beginTransmission(a);
      if (Wire.endTransmission() == 0) {
        out.printf("  device at 0x%02X%s\n", a, a == 0x29 ? " (VL53L1X)" : "");
        found++;
      }
    }
    if (!found) out.println("  no device answered");
    Wire.setTimeOut(50);
    Wire.setClock(400000);
    tofInit();
    out.printf("sort sensor %s\n", tofOk ? "ok" : "FAULT");
    return true;
  }
  if (cmd == "height") {
    if (!tofEnabled) {
      out.println("sort sensor disabled (set tof_enable 1, then reboot)");
      return true;
    }
    if (!tofOk) {
      out.println("sensor not answering");
      return true;
    }
    const uint16_t mm = tof.read(true);
    out.printf("distance %u mm -> height %d mm (status %u)\n", mm, tofMount - int(mm), tof.ranging_data.range_status);
    return true;
  }
  return false;
}

void setup() {
  Serial.begin(115200);
  config.begin("station", settings());

  bus.begin(Serial2, config.getInt("bus_rx"), config.getInt("bus_tx"), config.getInt("bus_txen"), config.getInt("bus_rxen"), config.getInt("bus_echo") == 1);
  nozzle.begin(config.getInt("pump_a"), config.getInt("pump_b"), config.getInt("valve_a"), config.getInt("valve_b"), config.getInt("nozzle_pin"), config.getInt("nozzle_us"));
  arm.begin(&bus, &nozzle, ArmSettings());
  loadArmSettings();

  tofMount = config.getInt("tof_mount");
  tofMin = config.getInt("tof_min");
  Wire.begin(config.getInt("tof_sda"), config.getInt("tof_scl"));
  Wire.setClock(400000);
  tofEnabled = config.getInt("tof_enable") == 1;
  if (tofEnabled) tofInit();

  irPin = config.getInt("ir_pin");
  if (irPin >= 0) {
    pinMode(irPin, INPUT_PULLUP);
    irPresent = readIrRaw();
    irArmed = !irPresent;
  }

  plc.begin(config, "genesis-station");
  console.begin(&config, HELP, command);
  node::watchdogBegin(5);
  Serial.printf("Genesis station node, register map v%u, %s. `help` for commands.\n", reg::PROTOCOL_VERSION, pathOk ? "path ok" : ("PATH INVALID: " + pathError).c_str());
}

void loop() {
  static uint32_t lastPoll = 0;
  node::watchdogFeed();
  console.loop();
  plc.loop();
  arm.poll();
  stepTof();
  stepIr(plc.connected(), teachMode, pathOk);
  if (millis() - lastPoll >= POLL_MS) {
    lastPoll = millis();
    if (plc.connected()) {
      poll();
      plc.heartbeat(reg::STATION_NODE_HEARTBEAT);
    } else if (arm.busy() && !localJob) {
      arm.step(false);  // lost the PLC: stop now; the result is reported after reconnecting
      finishCommand(runningSeq, arm.result());
    }
  }
}
