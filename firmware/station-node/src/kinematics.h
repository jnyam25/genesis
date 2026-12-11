// MaxArm (ESPMax) kinematics: XYZ in mm <-> joint servo pulses (0-1000).
//
// Ported from Hiwonder's ESPMax Arduino library (_espmax.cpp), the version the
// "Lid Pickup Demo V2" ran on the real arm. Facing the arm with the board
// towards you: X- left / X+ right, Y- forward (away from the arm) / Y+ towards
// the arm, Z- down / Z+ up. HOME is the arm upright, every joint at pulse 500.
#pragma once

#include <Arduino.h>

namespace kin {

// Link lengths (mm)
constexpr float L0 = 84.4f;
constexpr float L1 = 8.14f;
constexpr float L2 = 128.4f;
constexpr float L3 = 138.0f;
constexpr float L4 = 16.8f;

constexpr float HOME_X = 0.0f;
constexpr float HOME_Y = -(L1 + L3 + L4);
constexpr float HOME_Z = L0 + L2;

struct Xyz {
  float x, y, z;
};

constexpr Xyz HOME = {HOME_X, HOME_Y, HOME_Z};

/**
 * Joint pulses for an absolute XYZ target. False (and `why` set) if the target
 * is unreachable or outside the demo's safe ranges: z above 255 mm, closer than
 * 50 mm to the base column, servo 2 above 700 or servo 3 below 470.
 */
bool toPulses(const Xyz& target, uint16_t pulses[3], const char** why = nullptr);

/** XYZ of the nozzle for the given joint pulses (forward kinematics). */
Xyz toXyz(const int16_t pulses[3]);

}  // namespace kin
