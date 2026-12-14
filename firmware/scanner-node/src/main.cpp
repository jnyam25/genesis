// ESP32 #1 scanner node: label applicator + TCS34725 colour scanner.
//
// Executes two PLC requests and never interprets anything:
//   LABEL  Station.LabelRequest = id (≠ LabelDone) and RunPermit → one applicator
//          stroke → Station.LabelDone = id.
//   SCAN   Scan.Request = id (≠ Scan.Done) → read the colour marker on the can
//          (yellow, green or blue) → write the recipe text configured for that
//          colour (rcp_<colour>) as the scan text, then Scan.Done = id last. An
//          unknown colour or an empty position is NO_READ. The recipe text is in
//          the barcode format, so the PLC validates it exactly as before.
// Fault bits (Station.ScannerNodeFaults): bit0 labeler, bit1 colour sensor not
// answering on I2C. A fault bit reports a failed attempt; it clears after the
// line has been stopped for 2 s so the operator can RESET, and a persisting
// problem sets it again on the next attempt.

#include <Arduino.h>
#include <WiFi.h>
#include <Wire.h>

#include <algorithm>
#include <cmath>

#include "genesis_node.h"
#include "tcs34725.h"

using node::Config;

static Config config;
static node::PlcLink plc;
static node::Console console;

static std::vector<node::Setting> settings() {
  auto s = node::networkSettings("192.168.10.31");
  s.insert(s.end(), {
      {"col_sda", "21", "TCS34725 SDA"},
      {"col_scl", "22", "TCS34725 SCL"},
      {"col_led", "-1", "TCS34725 LED pin, HIGH while reading (-1 = LED tied on)"},
      {"col_gain", "16", "sensor gain: 1, 4, 16 or 60"},
      {"col_itime", "50", "integration time per sample (ms, 2.4..614)"},
      {"col_min", "200", "minimum clear count: below it nothing is in front of the sensor"},
      {"col_maxd", "0.06", "maximum distance to a taught colour (chromaticity)"},
      {"col_n", "3", "consecutive samples that must agree"},
      {"scan_ms", "2000", "read timeout (ms) before reporting NO_READ"},
      {"ref_yellow", "0.44,0.38,0.18", "taught r,g,b chromaticity (`teach yellow`)"},
      {"ref_green", "0.27,0.45,0.28", "taught r,g,b chromaticity (`teach green`)"},
      {"ref_blue", "0.20,0.33,0.47", "taught r,g,b chromaticity (`teach blue`)"},
      {"rcp_yellow", "PT1|T200|70,130", "scan text sent for yellow (empty = NO_READ)"},
      {"rcp_green", "PT1|T260|130,130", "scan text sent for green (empty = NO_READ)"},
      {"rcp_blue", "PT1|T200|130,70", "scan text sent for blue (empty = NO_READ)"},
      {"label_step", "25", "DM556Y PU- (step), through the interface transistor"},
      {"label_dir", "26", "DM556Y DR- (direction), through the interface transistor"},
      {"label_ena", "27", "DM556Y MF- (motor free). HIGH frees the motor. -1 = tied enabled"},
      {"label_steps", "400", "step pulses out, then the same number back"},
      {"label_us", "500", "microseconds between steps (min 50)"},
      {"label_sense", "-1", "label-present sensor input, active low (-1 = none)"},
      {"label_alarm", "-1", "DM556Y alarm output, active low (-1 = none)"},
  });
  return s;
}

static const uint32_t POLL_MS = 100;
static const uint32_t FAULT_CLEAR_STOPPED_MS = 2000;
static const uint32_t LED_SETTLE_MS = 5;

static Tcs34725 sensor;
static int ledPin = -1;
static uint8_t sensorGain = 16;
static float sensorItimeMs = 50;
static uint32_t readTimeoutMs = 2000;
static uint32_t minClear = 200;
static float maxDistance = 0.06f;
static uint32_t samplesNeeded = 3;

static int stepPin = 25, dirPin = 26, enaPin = 27, labelSensePin = -1, alarmPin = -1;
static uint32_t strokeSteps = 400, stepIntervalUs = 500;
static bool runPermit = false;

static uint16_t faults = 0;
static uint16_t faultsWritten = 0xFFFF;
static uint32_t faultsWrittenAt = 0;
static uint32_t stoppedSince = 0;

// ---------------------------------------------------------------------------
// Colour classification: nearest taught colour in r,g,b chromaticity
// (each channel divided by r+g+b), so the result does not depend on how bright
// the marker is or how far it is from the sensor.
// ---------------------------------------------------------------------------

struct ColorRef {
  const char* name;
  const char* refKey;
  const char* recipeKey;
  float r, g, b;
  String recipe;
};
static ColorRef colors[] = {
    {"yellow", "ref_yellow", "rcp_yellow", 0, 0, 0, ""},
    {"green", "ref_green", "rcp_green", 0, 0, 0, ""},
    {"blue", "ref_blue", "rcp_blue", 0, 0, 0, ""},
};
static constexpr int COLOR_COUNT = sizeof(colors) / sizeof(colors[0]);
static constexpr int NO_COLOR = -1;   // something there, but not a taught colour
static constexpr int EMPTY = -2;      // too dark: nothing in front of the sensor
static constexpr int SATURATED = -3;  // too bright: lower col_gain or col_itime

static bool parseRef(const String& text, float& r, float& g, float& b) {
  return sscanf(text.c_str(), "%f,%f,%f", &r, &g, &b) == 3;
}

static void loadColors() {
  for (auto& c : colors) {
    if (!parseRef(config.get(c.refKey), c.r, c.g, c.b)) c.r = c.g = c.b = 0;
    c.recipe = config.get(c.recipeKey);
    c.recipe.trim();
  }
}

struct Classified {
  int color = EMPTY;
  float distance = 0;
  float r = 0, g = 0, b = 0;  // chromaticity of the sample
};

static Classified classify(const ColorSample& s) {
  Classified out;
  if (s.c >= sensor.saturation()) {
    out.color = SATURATED;
    return out;
  }
  const float sum = float(s.r) + float(s.g) + float(s.b);
  if (s.c < minClear || sum <= 0) return out;
  out.r = s.r / sum;
  out.g = s.g / sum;
  out.b = s.b / sum;
  out.color = NO_COLOR;
  out.distance = INFINITY;
  for (int i = 0; i < COLOR_COUNT; i++) {
    const float dr = out.r - colors[i].r, dg = out.g - colors[i].g, db = out.b - colors[i].b;
    const float d = sqrtf(dr * dr + dg * dg + db * db);
    if (d < out.distance) {
      out.distance = d;
      if (d <= maxDistance) out.color = i;
    }
  }
  return out;
}

static const char* colorName(int color) {
  if (color >= 0) return colors[color].name;
  return color == EMPTY ? "empty" : color == SATURATED ? "saturated" : "unknown";
}

static void led(bool on) {
  if (ledPin >= 0) digitalWrite(ledPin, on ? HIGH : LOW);
}

static bool sensorBegin() {
  return sensor.begin(Wire, sensorGain, sensorItimeMs);
}

// ---------------------------------------------------------------------------
// Scan: one colour read per request; the result is written until the PLC has it.
// ---------------------------------------------------------------------------

struct ScanJob {
  enum State { IDLE, READING, REPORT } state = IDLE;
  uint16_t id = 0;
  uint32_t startedAt = 0;
  uint32_t nextSampleAt = 0;
  int candidate = EMPTY;
  uint32_t agreeing = 0;
  Classified last;
  String text;
  uint16_t status = reg::SCAN_STATUS_OK;
};
static ScanJob scan;

static void startScan(uint16_t id) {
  loadColors();  // so `set ref_*` / `set rcp_*` apply without a reboot
  scan = ScanJob();
  scan.state = ScanJob::READING;
  scan.id = id;
  scan.startedAt = millis();
  led(true);
  // The sample in progress when the LED came on is mixed; skip one full integration.
  scan.nextSampleAt = scan.startedAt + LED_SETTLE_MS + 2 * sensor.integrationMs();
}

static void finishRead(uint16_t status) {
  led(false);
  scan.status = status;
  scan.state = ScanJob::REPORT;
}

static void stepScanRead() {
  if (scan.state != ScanJob::READING) return;
  const uint32_t now = millis();
  if (now - scan.startedAt > readTimeoutMs) {
    finishRead(reg::SCAN_STATUS_NO_READ);
    return;
  }
  if (static_cast<int32_t>(now - scan.nextSampleAt) < 0) return;

  if (!sensor.present() && !sensorBegin()) {
    faults |= 1 << reg::SCANNER_FAULT_BIT_SCANNER;
    finishRead(reg::SCAN_STATUS_NO_READ);
    return;
  }
  ColorSample sample;
  if (!sensor.read(sample)) {
    if (!sensor.present()) {  // I2C error mid-read
      faults |= 1 << reg::SCANNER_FAULT_BIT_SCANNER;
      finishRead(reg::SCAN_STATUS_NO_READ);
      return;
    }
    scan.nextSampleAt = now + 2;  // integration not finished yet
    return;
  }
  scan.nextSampleAt = now + sensor.integrationMs() + 1;
  scan.last = classify(sample);

  if (scan.last.color < 0) {
    scan.candidate = scan.last.color;
    scan.agreeing = 0;
    return;
  }
  if (scan.last.color != scan.candidate) {
    scan.candidate = scan.last.color;
    scan.agreeing = 0;
  }
  if (++scan.agreeing < samplesNeeded) return;

  const String& recipe = colors[scan.candidate].recipe;
  if (recipe.length() == 0) {
    finishRead(reg::SCAN_STATUS_NO_READ);
    return;
  }
  scan.text = recipe.substring(0, reg::SCAN_TEXT_MAX_CHARS);
  finishRead(recipe.length() > reg::SCAN_TEXT_MAX_CHARS ? reg::SCAN_STATUS_TOO_LONG : reg::SCAN_STATUS_OK);
}

/** Status, Length and Text in one write, then Done = id last. */
static bool reportScan() {
  uint16_t block[2 + reg::SCAN_TEXT_REGISTERS] = {0};
  const size_t len = scan.status == reg::SCAN_STATUS_NO_READ ? 0 : std::min<size_t>(scan.text.length(), reg::SCAN_TEXT_MAX_CHARS);
  block[0] = scan.status;
  block[1] = len;
  for (size_t i = 0; i < len; i++) {
    const uint8_t c = scan.text[i];
    block[2 + i / 2] |= (i % 2 == 0) ? (c << 8) : c;
  }
  if (!plc.write(reg::SCAN_STATUS, block, 2 + reg::SCAN_TEXT_REGISTERS)) return false;
  return plc.write(reg::SCAN_DONE, scan.id);
}

// ---------------------------------------------------------------------------
// Label applicator: DM556Y Open Loop Stepper, step/dir. One stroke is `strokeSteps` pulses out
// and the same number back. Called every loop(); the PLC poll only starts it.
// GPIO HIGH sinks the opto through the interface transistor (opto on).
// MF HIGH = coils off. A falling edge on PU- (GPIO rising) is one step.
// ---------------------------------------------------------------------------

static const uint32_t STEP_PULSE_US = 5;

struct LabelJob {
  enum State { IDLE, MOVING, REPORT } state = IDLE;
  uint16_t id = 0;
  bool returning = false;
  uint32_t stepsLeft = 0;
  uint32_t nextAt = 0;
  bool pulsed = false;
};
static LabelJob label;

static void motorFree(bool free) {
  if (enaPin >= 0) digitalWrite(enaPin, free ? HIGH : LOW);
}

static void beginHalf(bool returning) {
  label.returning = returning;
  label.stepsLeft = strokeSteps;
  label.pulsed = false;
  digitalWrite(dirPin, returning ? LOW : HIGH);
  motorFree(false);
  label.nextAt = micros() + 10;  // direction setup before the first falling edge
  label.state = LabelJob::MOVING;
}

static void stopLabel() {
  digitalWrite(stepPin, LOW);
  motorFree(true);
  label = LabelJob();
}

static void stepLabel(bool permit) {
  if (label.state != LabelJob::MOVING) return;
  if (!permit) {
    stopLabel();  // the PLC keeps the request and the stroke starts over once permitted
    return;
  }
  if (alarmPin >= 0 && digitalRead(alarmPin) == LOW) {
    faults |= 1 << reg::SCANNER_FAULT_BIT_LABELER;
    stopLabel();
    return;
  }
  const uint32_t now = micros();
  if (static_cast<int32_t>(now - label.nextAt) < 0) return;
  if (!label.pulsed) {
    digitalWrite(stepPin, HIGH);
    label.pulsed = true;
    label.nextAt = now + STEP_PULSE_US;
    return;
  }
  digitalWrite(stepPin, LOW);
  label.pulsed = false;
  if (--label.stepsLeft > 0) {
    label.nextAt = now + stepIntervalUs;
    return;
  }
  if (!label.returning) {
    beginHalf(true);
    return;
  }
  motorFree(true);
  const bool labelled = labelSensePin < 0 || digitalRead(labelSensePin) == LOW;
  if (labelled) label.state = LabelJob::REPORT;
  else {
    faults |= 1 << reg::SCANNER_FAULT_BIT_LABELER;
    label = LabelJob();
  }
}

// ---------------------------------------------------------------------------
// PLC polling
// ---------------------------------------------------------------------------

static void poll() {
  plc.supervise();

  uint16_t mailbox[2];                          // Scan.Request, Scan.Done
  uint16_t station[3];                          // RunPermit, LabelRequest, LabelDone
  if (!plc.read(reg::SCAN_REQUEST, mailbox, 2)) {
    runPermit = false;
    return;
  }
  if (!plc.read(reg::STATION_RUN_PERMIT, station, 3)) {
    runPermit = false;
    return;
  }
  const bool permit = station[0] == 1 && plc.plcAlive();
  runPermit = permit;

  // Scan: reading a barcode moves nothing, so it does not need RunPermit.
  const uint16_t scanReq = mailbox[0], scanDone = mailbox[1];
  if (scan.state != ScanJob::IDLE && scanReq != scan.id) scan = ScanJob();  // PLC withdrew the request
  if (scan.state == ScanJob::IDLE && scanReq != 0 && scanReq != scanDone) startScan(scanReq);
  if (scan.state == ScanJob::REPORT && reportScan()) {
    Serial.printf("scan %u: status %u \"%s\"\n", scan.id, scan.status, scan.text.c_str());
    scan = ScanJob();
  }

  // Label. Pulses run in loop(); this only starts a stroke and reports it.
  const uint16_t labelReq = station[1], labelDone = station[2];
  if (label.state != LabelJob::IDLE && labelReq != label.id) stopLabel();
  if (label.state == LabelJob::IDLE && permit && labelReq != 0 && labelReq != labelDone) {
    label.id = labelReq;
    beginHalf(false);
  }
  if (label.state == LabelJob::REPORT && plc.write(reg::STATION_LABEL_DONE, label.id)) label = LabelJob();

  // Fault bits
  if (station[0] == 1) stoppedSince = millis();
  else if (millis() - stoppedSince > FAULT_CLEAR_STOPPED_MS) faults = 0;
  if (faults != faultsWritten || millis() - faultsWrittenAt > 1000) {
    if (plc.write(reg::STATION_SCANNER_NODE_FAULTS, faults)) {
      faultsWritten = faults;
      faultsWrittenAt = millis();
    }
  }
}

static bool command(const String& cmd, const String& args, Stream& out) {
  if (cmd == "status") {
    out.printf("wifi %s  plc %s:%s %s  plc heartbeat %s  modbus errors %u\n", WiFi.isConnected() ? WiFi.localIP().toString().c_str() : "down",
               plc.plcIp().toString().c_str(), config.get("plc_port").c_str(), plc.connected() ? "connected" : "disconnected",
               plc.plcAlive() ? "alive" : "stale", unsigned(plc.errors()));
    out.printf("colour sensor %s (id 0x%02x, gain %u, %u ms)\n", sensor.present() ? "ok" : "NOT FOUND", sensor.id(), sensorGain,
               unsigned(sensor.integrationMs()));
    out.printf("scan state %d id %u  label state %d id %u  faults 0x%02x\n", int(scan.state), scan.id, int(label.state), label.id, faults);
    return true;
  }
  if (cmd == "scan") {  // bench test: one colour read and the text it would send, no PLC involved
    startScan(0);
    while (scan.state == ScanJob::READING) {
      stepScanRead();
      delay(2);
      node::watchdogFeed();
    }
    out.printf("status %u  colour %s (distance %.3f)  \"%s\"\n", scan.status, colorName(scan.candidate), scan.last.distance,
               scan.text.c_str());
    scan = ScanJob();
    return true;
  }
  if (cmd == "color" || cmd == "colour" || cmd == "teach") {
    int target = NO_COLOR;
    if (cmd == "teach") {
      for (int i = 0; i < COLOR_COUNT; i++)
        if (args == colors[i].name) target = i;
      if (target < 0) {
        out.println("usage: teach yellow|green|blue  (hold that colour in front of the sensor)");
        return true;
      }
    }
    const int count = cmd == "teach" ? 8 : constrain(args.length() ? args.toInt() : 5, 1, 20);
    if (!sensor.present() && !sensorBegin()) {
      out.println("colour sensor not found: check SDA/SCL (col_sda, col_scl) and 3.3 V");
      return true;
    }
    led(true);
    delay(LED_SETTLE_MS + 2 * sensor.integrationMs());
    double sr = 0, sg = 0, sb = 0;
    int good = 0;
    for (int n = 0; n < count; n++) {
      delay(sensor.integrationMs() + 1);
      node::watchdogFeed();
      ColorSample s;
      if (!sensor.read(s)) {
        out.println("read failed");
        continue;
      }
      const Classified k = classify(s);
      out.printf("C %5u  R %5u  G %5u  B %5u   r %.3f g %.3f b %.3f   %s", s.c, s.r, s.g, s.b, k.r, k.g, k.b, colorName(k.color));
      if (k.color >= NO_COLOR) out.printf(" (nearest %.3f)", k.distance);
      out.println();
      if (k.color == EMPTY || k.color == SATURATED) continue;
      sr += k.r;
      sg += k.g;
      sb += k.b;
      good++;
    }
    led(false);
    if (target >= 0) {
      if (good < count / 2) {
        out.println("not taught: too few usable samples (empty, saturated or read errors)");
        return true;
      }
      ColorRef& c = colors[target];
      c.r = sr / good;
      c.g = sg / good;
      c.b = sb / good;
      char text[32];
      snprintf(text, sizeof(text), "%.3f,%.3f,%.3f", c.r, c.g, c.b);
      config.set(c.refKey, text);
      out.printf("%s = %s\n", c.refKey, text);
      for (int i = 0; i < COLOR_COUNT; i++) {
        if (i == target) continue;
        const float dr = c.r - colors[i].r, dg = c.g - colors[i].g, db = c.b - colors[i].b;
        const float d = sqrtf(dr * dr + dg * dg + db * db);
        if (d < 2 * maxDistance) out.printf("warning: only %.3f from %s; col_maxd is %.3f\n", d, colors[i].name, maxDistance);
      }
    }
    return true;
  }
  if (cmd == "stroke") {  // bench test: one applicator stroke (only with the line stopped)
    uint16_t permit = 1;
    plc.read(reg::STATION_RUN_PERMIT, &permit, 1);
    if (permit) {
      out.println("refused: the line is running");
      return true;
    }
    label.id = 0;
    beginHalf(false);
    const uint32_t started = millis();
    while (label.state == LabelJob::MOVING && millis() - started < 30000) {
      stepLabel(true);
      node::watchdogFeed();
    }
    const bool done = label.state == LabelJob::REPORT;
    stopLabel();
    out.println(done ? "done" : "stopped");
    return true;
  }
  return false;
}

void setup() {
  Serial.begin(115200);
  config.begin("scanner", settings());

  ledPin = config.getInt("col_led");
  sensorGain = static_cast<uint8_t>(config.getInt("col_gain"));
  sensorItimeMs = config.getFloat("col_itime");
  readTimeoutMs = static_cast<uint32_t>(std::max(100L, config.getInt("scan_ms")));
  minClear = static_cast<uint32_t>(std::max(0L, config.getInt("col_min")));
  maxDistance = config.getFloat("col_maxd");
  samplesNeeded = static_cast<uint32_t>(std::max(1L, config.getInt("col_n")));
  loadColors();
  if (ledPin >= 0) {
    pinMode(ledPin, OUTPUT);
    led(false);
  }
  Wire.begin(config.getInt("col_sda"), config.getInt("col_scl"));
  Wire.setClock(100000);
  Wire.setTimeOut(20);
  if (!sensorBegin()) Serial.println("TCS34725 colour sensor not found; scans report NO_READ and fault bit1");

  stepPin = config.getInt("label_step");
  dirPin = config.getInt("label_dir");
  enaPin = config.getInt("label_ena");
  strokeSteps = static_cast<uint32_t>(std::max(1L, config.getInt("label_steps")));
  stepIntervalUs = static_cast<uint32_t>(std::max(50L, config.getInt("label_us")));
  labelSensePin = config.getInt("label_sense");
  alarmPin = config.getInt("label_alarm");
  pinMode(stepPin, OUTPUT);
  pinMode(dirPin, OUTPUT);
  digitalWrite(stepPin, LOW);
  digitalWrite(dirPin, LOW);
  if (enaPin >= 0) {
    pinMode(enaPin, OUTPUT);
    motorFree(true);
  }
  if (labelSensePin >= 0) pinMode(labelSensePin, INPUT_PULLUP);
  if (alarmPin >= 0) pinMode(alarmPin, INPUT_PULLUP);

  plc.begin(config, "genesis-scanner");
  console.begin(&config, "  status               link, sensor, jobs and fault bits\n  scan                 one colour read and the text it sends (bench test)\n  color [n]            print n raw samples and their colour (default 5)\n  teach <colour>       store the colour in front of the sensor as yellow|green|blue\n  stroke               one applicator stroke (line stopped only)\n", command);
  node::watchdogBegin(5);
  Serial.printf("Genesis scanner node, register map v%u. `help` for commands.\n", reg::PROTOCOL_VERSION);
}

void loop() {
  static uint32_t lastPoll = 0;
  node::watchdogFeed();
  console.loop();
  plc.loop();
  stepScanRead();
  stepLabel(runPermit && plc.connected());
  if (millis() - lastPoll >= POLL_MS) {
    lastPoll = millis();
    if (plc.connected()) {
      poll();
      plc.heartbeat(reg::SCANNER_NODE_HEARTBEAT);
    } else {
      runPermit = false;
    }
  }
}
