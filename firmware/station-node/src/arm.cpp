#include "arm.h"

#include <algorithm>
#include <initializer_list>

namespace {
constexpr uint32_t SETTLE_MS = 100;        // after the commanded move time
constexpr uint32_t ARRIVE_GRACE_MS = 800;  // extra time for a servo to reach its target

const char* commandName(uint16_t cmd) {
  switch (cmd) {
    case reg::ARM_CMD_HOME:
      return "HOME";
    case reg::ARM_CMD_PICK_LID:
      return "PICK_LID";
    case reg::ARM_CMD_PLACE_LID:
      return "PLACE_LID";
    default:
      return "?";
  }
}
}  // namespace

constexpr uint8_t Arm::MAX_STEPS;
constexpr uint8_t ArmPath::MAX_VIA;

kin::Xyz ArmPath::absolute(const kin::Xyz& o) const { return {kin::HOME_X + sign * o.x, kin::HOME_Y + o.y, kin::HOME_Z + o.z}; }

kin::Xyz ArmPath::offsetOf(const kin::Xyz& a) const { return {(a.x - kin::HOME_X) * sign, a.y - kin::HOME_Y, a.z - kin::HOME_Z}; }

void Arm::begin(BusServo* bus, Nozzle* nozzle, const ArmSettings& settings) {
  bus_ = bus;
  nozzle_ = nozzle;
  s_ = settings;
}

uint16_t Arm::statusBits() const {
  return (homed_ ? 1 << reg::ARM_STATUS_BIT_HOMED : 0) | (busy_ ? 1 << reg::ARM_STATUS_BIT_BUSY : 0) |
         (suctionOn_ ? 1 << reg::ARM_STATUS_BIT_LID_HELD : 0);
}

uint8_t Arm::build(uint16_t cmd, Step* out, String* error) {
  const ArmPath& p = s_.path;
  uint8_t n = 0;
  auto move = [&](const kin::Xyz& offset, uint16_t ms, bool verify) {
    if (n < MAX_STEPS) out[n++] = {Action::MOVE, p.absolute(offset), ms, verify, {0, 0, 0}};
  };
  auto action = [&](Action a, uint16_t ms) {
    if (n < MAX_STEPS) out[n++] = {a, kin::HOME, ms, false, {0, 0, 0}};
  };

  switch (cmd) {
    case reg::ARM_CMD_HOME:
      move({0, 0, 0}, homed_ ? s_.moveMs : s_.slowMs, true);
      break;
    case reg::ARM_CMD_PICK_LID:
      move({p.mag.x, p.mag.y, 0}, s_.moveMs, false);        // above the magazine
      move(p.mag, s_.approachMs, false);                    // onto the top lid (the stack may stop it short)
      action(Action::SUCK, s_.suckMs);
      move({p.mag.x, p.mag.y, p.liftZ}, s_.approachMs, false);  // lift
      move({0, 0, 0}, s_.moveMs, true);                     // HOME, holding the lid
      break;
    case reg::ARM_CMD_PLACE_LID:
      for (uint8_t i = 0; i < p.viaCount; i++) move({p.via[i].x, p.via[i].y, p.liftZ}, s_.moveMs, false);
      move(p.drop, s_.moveMs, false);
      action(Action::RELEASE, s_.releaseMs);
      move({0, 0, 0}, s_.moveMs, true);
      break;
    default:
      if (error) *error = "unknown command";
      return 0;
  }

  for (uint8_t i = 0; i < n; i++) {
    if (out[i].action != Action::MOVE) continue;
    const char* why = nullptr;
    if (!kin::toPulses(out[i].target, out[i].pulses, &why)) {
      if (error) {
        const kin::Xyz o = p.offsetOf(out[i].target);
        char text[96];
        snprintf(text, sizeof(text), "%s step %u (%.0f,%.0f,%.0f): %s", commandName(cmd), i, o.x, o.y, o.z, why);
        *error = text;
      }
      return 0;
    }
  }
  return n;
}

bool Arm::checkPath(String& error) {
  Step scratch[MAX_STEPS];
  for (uint16_t cmd : {reg::ARM_CMD_HOME, reg::ARM_CMD_PICK_LID, reg::ARM_CMD_PLACE_LID}) {
    if (!build(cmd, scratch, &error)) return false;
  }
  error = "";
  return true;
}

void Arm::printPath(Stream& out) {
  Step scratch[MAX_STEPS];
  for (uint16_t cmd : {reg::ARM_CMD_HOME, reg::ARM_CMD_PICK_LID, reg::ARM_CMD_PLACE_LID}) {
    String error;
    const uint8_t n = build(cmd, scratch, &error);
    out.printf("%s%s\n", commandName(cmd), n ? "" : (" -- " + error).c_str());
    for (uint8_t i = 0; i < n; i++) {
      const Step& st = scratch[i];
      if (st.action == Action::MOVE) {
        const kin::Xyz o = s_.path.offsetOf(st.target);
        out.printf("  %u move %+6.0f %+6.0f %+6.0f  %4u ms  joints %u,%u,%u%s\n", i, o.x, o.y, o.z, st.ms, st.pulses[0], st.pulses[1], st.pulses[2],
                   st.verify ? "  (checked)" : "");
      } else {
        out.printf("  %u %s  %4u ms\n", i, st.action == Action::SUCK ? "pump on" : "release", st.ms);
      }
    }
  }
}

bool Arm::start(uint16_t cmd) {
  if (busy_) return false;
  if (cmd != reg::ARM_CMD_HOME && !homed_) return false;
  String error;
  count_ = build(cmd, steps_, &error);
  if (!count_) {
    Serial.printf("arm: %s\n", error.c_str());
    return false;
  }
  index_ = 0;
  busy_ = true;
  result_ = reg::ARM_RESULT_NONE;
  begin(steps_[0]);
  return true;
}

void Arm::begin(const Step& step) {
  stepAt_ = millis();
  switch (step.action) {
    case Action::MOVE:
      for (uint8_t j = 0; j < JOINTS; j++) bus_->move(j + 1, step.pulses[j], step.ms);
      last_ = step.target;
      lastValid_ = true;
      break;
    case Action::SUCK:
      nozzle_->suck();
      suctionOn_ = true;
      break;
    case Action::RELEASE:
      nozzle_->release(step.ms);
      suctionOn_ = false;
      break;
  }
}

bool Arm::verified(const Step& step, bool& failed) {
  failed = false;
  const uint32_t age = millis() - stepAt_;
  if (step.action != Action::MOVE) {
    if (age < step.ms) return false;
    if (step.action == Action::RELEASE && nozzle_->releasing()) return false;
    return true;
  }
  if (age < step.ms + SETTLE_MS) return false;
  if (!step.verify) return true;
  bool arrived = true;
  int16_t pos;
  for (uint8_t j = 0; j < JOINTS && arrived; j++) {
    if (!bus_->readPosition(j + 1, pos)) {
      failed = true;
      return false;
    }
    arrived = abs(pos - int16_t(step.pulses[j])) <= s_.tolerance;
  }
  if (!arrived && age > step.ms + SETTLE_MS + ARRIVE_GRACE_MS) failed = true;
  return arrived;
}

bool Arm::step(bool permit) {
  if (!busy_) return false;
  if (!permit) {
    halt();
    finish(reg::ARM_RESULT_ABORTED);
    return true;
  }
  bool failed;
  if (!verified(steps_[index_], failed)) {
    if (failed) {
      halt();
      finish(reg::ARM_RESULT_SERVO_ERROR);
      return true;
    }
    return false;
  }

  if (++index_ >= count_) {
    homed_ = true;  // every command ends with a checked move to HOME
    finish(reg::ARM_RESULT_OK);
    return true;
  }
  begin(steps_[index_]);
  return false;
}

void Arm::poll() { nozzle_->poll(); }

void Arm::halt() {
  for (uint8_t id = 1; id <= JOINTS; id++) bus_->stop(id);
  nozzle_->release(s_.releaseMs);
  suctionOn_ = false;
  homed_ = false;
  lastValid_ = false;
}

void Arm::finish(uint16_t result) {
  busy_ = false;
  result_ = result;
}

bool Arm::readAll(int16_t positions[JOINTS]) {
  bool ok = true;
  for (uint8_t id = 1; id <= JOINTS; id++) ok &= bus_->readPosition(id, positions[id - 1]);
  return ok;
}

bool Arm::readXyz(kin::Xyz& absolute) {
  int16_t p[JOINTS];
  if (!readAll(p)) return false;
  absolute = kin::toXyz(p);
  return true;
}

bool Arm::lastTarget(kin::Xyz& absolute) const {
  absolute = last_;
  return lastValid_;
}

void Arm::torque(bool on) {
  for (uint8_t id = 1; id <= JOINTS; id++) bus_->torque(id, on);
  if (!on) {
    homed_ = false;
    lastValid_ = false;
  }
}

bool Arm::moveXyz(const kin::Xyz& absolute, uint16_t ms, const char** why) {
  uint16_t pulses[JOINTS];
  if (!kin::toPulses(absolute, pulses, why)) return false;
  for (uint8_t j = 0; j < JOINTS; j++) bus_->move(j + 1, pulses[j], ms);
  last_ = absolute;
  lastValid_ = true;
  homed_ = false;
  return true;
}

void Arm::suction(bool on) {
  if (on) {
    nozzle_->suck();
    suctionOn_ = true;
  } else {
    nozzle_->release(s_.releaseMs);
    suctionOn_ = false;
  }
}

bool Arm::probe() {
  int16_t pos;
  probeMisses_[probeId_] = bus_->readPosition(probeId_, pos) ? 0 : std::min<uint8_t>(probeMisses_[probeId_] + 1, 250);
  probeId_ = probeId_ >= JOINTS ? 1 : probeId_ + 1;
  for (uint8_t id = 1; id <= JOINTS; id++) {
    if (probeMisses_[id] >= 3) return false;
  }
  return true;
}
