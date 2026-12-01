// Robotic arm program for the Hiwonder MaxArm.
//
// Three HTS-35H bus servos (IDs 1, 2, 3) plus the suction nozzle (nozzle.h).
// The LFD-01M nozzle servo stays at one pulse; lids are round.
//
//   HOME       → HOME pose. The pump is left as it is.
//   PICK_LID   → above the magazine, down onto the top lid, pump on, up, HOME
//   PLACE_LID  → above the container at CAP, down, open the valve, up, HOME
//
// There is no vacuum sensor, so a finished pick reports OK with the pump on.
// NO_LID and LID_LOST are not produced. Every joint move is checked against
// the servo positions (SERVO_ERROR if a servo does not answer or arrive).
// Losing the run permit stops the joints and opens the valve (ABORTED); the
// arm is then un-homed until the PLC sends HOME. The arm never chooses the
// next command; the PLC does. The lid-press cylinder, not the nozzle, seats
// the lid.
#pragma once

#include <Arduino.h>

#include "bus_servo.h"
#include "genesis_registers.h"
#include "nozzle.h"

enum class Pose : uint8_t { HOME, MAG_ABOVE, MAG_PICK, CAP_ABOVE, CAP_PLACE, COUNT };

/** Joint servos: ids 1, 2, 3. joints[j] is servo id j + 1. */
constexpr uint8_t JOINTS = 3;

const char* poseName(Pose pose);
bool poseFromName(const String& name, Pose& pose);

struct ArmSettings {
  uint16_t poses[uint8_t(Pose::COUNT)][JOINTS];
  uint16_t moveMs = 1000;      // between poses
  uint16_t approachMs = 700;   // the last few cm down to the magazine / container
  uint16_t slowMs = 2500;      // HOME from an unknown position
  uint16_t suckMs = 500;       // pump on before lifting
  uint16_t releaseMs = 1000;   // valve open to drop the lid (SuctionNozzle.py waits 1 s)
  uint16_t tolerance = 40;     // allowed position error after a move (0–1000 scale)
};

class Arm {
 public:
  void begin(BusServo* bus, Nozzle* nozzle, const ArmSettings& settings);

  /** Start a PLC command. False = not accepted (the caller reports REFUSED). */
  bool start(uint16_t cmd);
  /** Advance the running command. Returns true once it has finished; see result(). */
  bool step(bool permit);
  /** Close the release valve when its timer ends. Call every loop. */
  void poll();
  /** Stop every joint where it is, release the nozzle, and forget HOME. */
  void halt();

  uint16_t result() const { return result_; }
  bool busy() const { return busy_; }
  bool homed() const { return homed_; }
  /** Pump commanded on. Not a measurement: the nozzle has no vacuum sensor. */
  bool suctionOn() const { return suctionOn_; }
  uint16_t statusBits() const;
  void unhome() { homed_ = false; }

  // Maintenance (teach mode only)
  bool readAll(int16_t positions[JOINTS]);
  void torque(bool on);
  void moveTo(Pose pose, uint16_t ms);
  void suction(bool on);
  ArmSettings& settings() { return s_; }
  /** One servo per call, round robin; true while every joint keeps answering. */
  bool probe();

 private:
  enum class Action : uint8_t { POSE, SUCK, RELEASE };
  struct Step {
    Action action;
    Pose pose;
    uint16_t ms;
    bool verify;
  };
  static constexpr uint8_t MAX_STEPS = 8;

  void load(const Step* steps, uint8_t count);
  void begin(const Step& step);
  bool verified(const Step& step, bool& failed);
  void finish(uint16_t result);

  BusServo* bus_ = nullptr;
  Nozzle* nozzle_ = nullptr;
  ArmSettings s_;
  Step steps_[MAX_STEPS];
  uint8_t count_ = 0, index_ = 0;
  uint32_t stepAt_ = 0;
  bool busy_ = false, homed_ = false, suctionOn_ = false;
  uint16_t result_ = reg::ARM_RESULT_NONE;
  uint8_t probeId_ = 1;
  uint8_t probeMisses_[JOINTS + 1] = {0};
};
