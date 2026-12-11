#include "kinematics.h"

#include <math.h>

namespace kin {
namespace {

constexpr float L2_SQ = L2 * L2;
constexpr float L3_SQ = L3 * L3;
constexpr float TWO_PI_F = float(M_PI * 2.0);

constexpr float MAX_Z = 255.0f;
constexpr float MIN_RADIUS = 50.0f;  // too close to the base column
constexpr float SERVO2_MAX = 700.0f;
constexpr float SERVO3_MIN = 470.0f;

// Joint angles (deg) for an XYZ target; NaN if unreachable.
void inverse(const Xyz& p, float ang[3]) {
  const float x = -p.x, y = p.y;
  float z = p.z;

  float theta1;
  if (x == 0.0f) {
    theta1 = (y >= 0.0f) ? float(M_PI / 2.0) : float(M_PI * 1.5);
  } else if (y == 0.0f) {
    theta1 = (x > 0.0f) ? 0.0f : float(M_PI);
  } else {
    theta1 = atanf(y / x) + ((x < 0.0f) ? float(M_PI) : TWO_PI_F);
  }

  const float r = sqrtf(x * x + y * y) - L1 - L4;  // radius in the arm plane
  z -= L0;
  const float d2 = r * r + z * z;

  const float alpha = atanf(z / r);
  const float beta = acosf((L2_SQ + L3_SQ - d2) / (2.0f * L2 * L3));
  const float gamma = acosf((L2_SQ + d2 - L3_SQ) / (2.0f * L2 * sqrtf(d2)));
  const float theta2 = float(M_PI) - (alpha + gamma);
  const float theta3 = float(M_PI) - (alpha + beta + gamma);

  float base = degrees(theta1);  // base servo zero sits at -150 deg from the X axis
  if (base <= 30.0f) base += 360.0f;
  ang[0] = base - 150.0f;
  ang[1] = degrees(theta2);
  ang[2] = degrees(theta3);
}

Xyz forward(const float joints[3]) {
  float alpha1 = radians(joints[0]) + radians(150.0f);
  const float alpha2 = radians(joints[1]);
  const float alpha3 = radians(joints[2]);
  if (alpha1 > TWO_PI_F) alpha1 -= TWO_PI_F;

  const float beta = alpha2 - alpha3;
  const float side = sqrtf(L2_SQ + L3_SQ - (2.0f * L2 * L3 * cosf(beta)));
  float cosGamma = ((side * side + L2_SQ) - L3_SQ) / (2.0f * side * L2);
  if (cosGamma > 1.0f) cosGamma = 1.0f;
  const float alpha = (float(M_PI) - alpha2) - acosf(cosGamma);

  const float zArm = side * sinf(alpha);
  const float r = sqrtf(side * side - zArm * zArm) + L1 + L4;
  return {-(r * cosf(alpha1)), r * sinf(alpha1), zArm + L0};
}

}  // namespace

bool toPulses(const Xyz& target, uint16_t pulses[3], const char** why) {
  const char* reason = nullptr;
  float ang[3], pul[3] = {NAN, NAN, NAN};
  if (target.z > MAX_Z) {
    reason = "above the 255 mm height limit";
  } else if (sqrtf(target.x * target.x + target.y * target.y) < MIN_RADIUS) {
    reason = "too close to the base";
  } else {
    inverse(target, ang);
    pul[0] = ang[0] * 1000.0f / 240.0f;
    pul[1] = (ang[1] - 210.0f) * 1000.0f / -240.0f;
    pul[2] = (ang[2] + 120.0f) * 1000.0f / 240.0f;
    for (float p : pul) {
      if (isnan(p) || p < 0.0f || p > 1000.0f) reason = "out of reach";
    }
    if (!reason && pul[1] > SERVO2_MAX) reason = "servo 2 above 700";
    if (!reason && pul[2] < SERVO3_MIN) reason = "servo 3 below 470";
  }
  if (why) *why = reason;
  if (reason) return false;
  for (uint8_t i = 0; i < 3; i++) pulses[i] = uint16_t(lroundf(pul[i]));
  return true;
}

Xyz toXyz(const int16_t pulses[3]) {
  const float ang[3] = {
      pulses[0] * 240.0f / 1000.0f,
      pulses[1] * -240.0f / 1000.0f + 210.0f,
      pulses[2] * 240.0f / 1000.0f - 120.0f,
  };
  return forward(ang);
}

}  // namespace kin
