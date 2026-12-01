#include "arm.h"

#include <algorithm>

namespace {
constexpr uint32_t SETTLE_MS = 100;        // after the commanded move time
constexpr uint32_t ARRIVE_GRACE_MS = 800;  // extra time for a servo to reach its target
constexpr const char* POSE_NAMES[] = {"home", "mag_above", "mag_pick", "cap_above", "cap_place"};
}  // namespace

const char* poseName(Pose pose) { return POSE_NAMES[uint8_t(pose)]; }

bool poseFromName(const String& name, Pose& pose) {
  for (uint8_t i = 0; i < uint8_t(Pose::COUNT); i++) {
    if (name == POSE_NAMES[i]) {
      pose = Pose(i);
      return true;
    }
  }
  return false;
}

void Arm::begin(BusServo* bus, Nozzle* nozzle, const ArmSettings& settings) {
  bus_ = bus;
  nozzle_ = nozzle;
  s_ = settings;
}

uint16_t Arm::statusBits() const {
  return (homed_ ? 1 << reg::ARM_STATUS_BIT_HOMED : 0) | (busy_ ? 1 << reg::ARM_STATUS_BIT_BUSY : 0) |
         (suctionOn_ ? 1 << reg::ARM_STATUS_BIT_LID_HELD : 0);
}

bool Arm::start(uint16_t cmd) {
  if (busy_) return false;
  const uint16_t home = homed_ ? s_.moveMs : s_.slowMs;
  switch (cmd) {
    case reg::ARM_CMD_HOME: {
      const Step steps[] = {{Action::POSE, Pose::HOME, home, true}};
      load(steps, 1);
      break;
    }
    case reg::ARM_CMD_PICK_LID: {
      if (!homed_) return false;
      const Step steps[] = {
          {Action::POSE, Pose::MAG_ABOVE, s_.moveMs, true},
          {Action::POSE, Pose::MAG_PICK, s_.approachMs, true},
          {Action::SUCK, Pose::HOME, s_.suckMs, false},
          {Action::POSE, Pose::MAG_ABOVE, s_.approachMs, true},
          {Action::POSE, Pose::HOME, s_.moveMs, true},
      };
      load(steps, 5);
      break;
    }
    case reg::ARM_CMD_PLACE_LID: {
      if (!homed_) return false;
      const Step steps[] = {
          {Action::POSE, Pose::CAP_ABOVE, s_.moveMs, true},
          {Action::POSE, Pose::CAP_PLACE, s_.approachMs, true},
          {Action::RELEASE, Pose::HOME, s_.releaseMs, false},
          {Action::POSE, Pose::CAP_ABOVE, s_.approachMs, true},
          {Action::POSE, Pose::HOME, s_.moveMs, true},
      };
      load(steps, 5);
      break;
    }
    default:
      return false;
  }
  busy_ = true;
  result_ = reg::ARM_RESULT_NONE;
  begin(steps_[0]);
  return true;
}

void Arm::load(const Step* steps, uint8_t count) {
  count_ = std::min<uint8_t>(count, MAX_STEPS);
  for (uint8_t i = 0; i < count_; i++) steps_[i] = steps[i];
  index_ = 0;
}

void Arm::begin(const Step& step) {
  stepAt_ = millis();
  switch (step.action) {
    case Action::POSE:
      for (uint8_t j = 0; j < JOINTS; j++) bus_->move(j + 1, s_.poses[uint8_t(step.pose)][j], step.ms);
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
  if (step.action != Action::POSE) {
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
    arrived = abs(pos - int16_t(s_.poses[uint8_t(step.pose)][j])) <= s_.tolerance;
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
    homed_ = steps_[count_ - 1].action == Action::POSE && steps_[count_ - 1].pose == Pose::HOME;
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

void Arm::torque(bool on) {
  for (uint8_t id = 1; id <= JOINTS; id++) bus_->torque(id, on);
  if (!on) homed_ = false;
}

void Arm::moveTo(Pose pose, uint16_t ms) {
  for (uint8_t j = 0; j < JOINTS; j++) bus_->move(j + 1, s_.poses[uint8_t(pose)][j], ms);
  homed_ = false;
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
