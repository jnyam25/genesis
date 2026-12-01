// MaxArm suction nozzle.
//
// Polarity follows the controller library SuctionNozzle.py (M1 pump, M2 valve):
//   suck:    GPIO 21 high, 19 low, valve off
//   release: pump off, GPIO 18 high for releaseMs, then 18 low
// The LFD-01M nozzle servo is PWM on GPIO 15 (500–2500 µs). It cannot report
// its position. The pump has no vacuum sensor: "holding" means the pump is on.
#pragma once

#include <Arduino.h>

class Nozzle {
 public:
  void begin(int pumpA, int pumpB, int valveA, int valveB, int servoPin, uint16_t pulseUs);
  void setPulse(uint16_t pulseUs);
  void suck();
  /** Open the valve and turn the pump off. Call poll() until releasing() is false. */
  void release(uint16_t ms);
  void poll();

  bool holding() const { return holding_; }
  bool releasing() const { return releasing_; }

 private:
  void drive(bool pumpOn, bool valveOpen);

  int pumpA_ = -1, pumpB_ = -1, valveA_ = -1, valveB_ = -1;
  int servoPin_ = -1;
  bool holding_ = false;
  bool releasing_ = false;
  uint32_t releaseUntil_ = 0;
};
