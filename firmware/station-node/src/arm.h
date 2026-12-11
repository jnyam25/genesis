// Robotic arm program for the Hiwonder MaxArm.
//
// Three HTS-35H bus servos (IDs 1, 2, 3) moved by XYZ waypoints through the
// MaxArm kinematics (kinematics.h), plus the suction nozzle (nozzle.h). The
// path is the one proven on the arm by the "Lid Pickup Demo V2"
// (Consistent Lid Drops): every point is an offset in mm from HOME.
//
//   HOME       → HOME (arm upright). The pump is left as it is.
//   PICK_LID   → above the magazine, down onto the top lid, pump on, lift, HOME
//   PLACE_LID  → via points at lift height, drop point, open the valve, HOME
//
// There is no vacuum sensor, so a finished pick reports OK with the pump on.
// NO_LID and LID_LOST are not produced. The last move of each command is
// checked against the servo positions (SERVO_ERROR if a servo does not answer
// or arrive); the moves in between are timed, as in the demo. Losing the run
// permit stops the joints and opens the valve (ABORTED); the arm is then
// un-homed until the PLC sends HOME. The arm never chooses the next command;
// the PLC does. The lid-press cylinder, not the nozzle, seats the lid.
#pragma once

#include <Arduino.h>

#include "bus_servo.h"
#include "genesis_registers.h"
#include "kinematics.h"
#include "nozzle.h"

/** Joint servos: ids 1, 2, 3. joints[j] is servo id j + 1. */
constexpr uint8_t JOINTS = 3;

/** Waypoints as offsets (mm) from HOME. X offsets are multiplied by `sign`. */
struct ArmPath {
  static constexpr uint8_t MAX_VIA = 6;
  struct Xy {
    float x, y;
  };
  float sign = 1;                      // +1 or -1: flips every X offset
  kin::Xyz mag = {10, -35, -125};      // nozzle on the top lid; "above" is the same X/Y at dz 0
  float liftZ = -50;                   // travel height after the pick
  kin::Xyz drop = {200, 80, -50};      // where the valve opens
  Xy via[MAX_VIA] = {{75, 50}, {75, 80}, {125, 80}, {175, 80}};  // HOME → drop, at liftZ
  uint8_t viaCount = 4;

  kin::Xyz absolute(const kin::Xyz& offset) const;
  kin::Xyz offsetOf(const kin::Xyz& absolute) const;
};

struct ArmSettings {
  ArmPath path;
  uint16_t moveMs = 500;       // between waypoints (the demo's 500 ms)
  uint16_t approachMs = 500;   // down onto the lid and back up
  uint16_t slowMs = 2500;      // HOME from an unknown position
  uint16_t suckMs = 600;       // pump on before lifting
  uint16_t releaseMs = 1000;   // valve open to drop the lid
  uint16_t tolerance = 40;     // allowed position error after the last move (0–1000 scale)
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

  /** True if every waypoint of every command is reachable; otherwise `error` says which one. */
  bool checkPath(String& error);
  /** Print each command's steps (offsets and servo pulses). */
  void printPath(Stream& out);

  // Maintenance (teach mode only)
  bool readAll(int16_t positions[JOINTS]);
  bool readXyz(kin::Xyz& absolute);
  /** Last XYZ target sent, if the arm has not been limp since. */
  bool lastTarget(kin::Xyz& absolute) const;
  void torque(bool on);
  bool moveXyz(const kin::Xyz& absolute, uint16_t ms, const char** why);
  void suction(bool on);
  ArmSettings& settings() { return s_; }
  /** One servo per call, round robin; true while every joint keeps answering. */
  bool probe();

 private:
  enum class Action : uint8_t { MOVE, SUCK, RELEASE };
  struct Step {
    Action action;
    kin::Xyz target;  // absolute, MOVE only
    uint16_t ms;
    bool verify;
    uint16_t pulses[JOINTS];
  };
  static constexpr uint8_t MAX_STEPS = 12;

  /** Fill `out` with the command's steps and their pulses. 0 = unknown command or unreachable point. */
  uint8_t build(uint16_t cmd, Step* out, String* error);
  void begin(const Step& step);
  bool verified(const Step& step, bool& failed);
  void finish(uint16_t result);

  BusServo* bus_ = nullptr;
  Nozzle* nozzle_ = nullptr;
  ArmSettings s_;
  Step steps_[MAX_STEPS] = {};
  uint8_t count_ = 0, index_ = 0;
  uint32_t stepAt_ = 0;
  bool busy_ = false, homed_ = false, suctionOn_ = false;
  kin::Xyz last_ = kin::HOME;
  bool lastValid_ = false;
  uint16_t result_ = reg::ARM_RESULT_NONE;
  uint8_t probeId_ = 1;
  uint8_t probeMisses_[JOINTS + 1] = {0};
};
