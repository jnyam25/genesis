#include "nozzle.h"

namespace {
constexpr uint8_t SERVO_CHANNEL = 0;
constexpr uint32_t SERVO_HZ = 50;
constexpr uint8_t SERVO_BITS = 16;

uint32_t pulseDuty(uint16_t pulseUs) {
  pulseUs = constrain(pulseUs, 500, 2500);
  return (uint32_t(pulseUs) * ((1UL << SERVO_BITS) - 1)) / 20000UL;
}
}  // namespace

void Nozzle::begin(int pumpA, int pumpB, int valveA, int valveB, int servoPin, uint16_t pulseUs) {
  pumpA_ = pumpA;
  pumpB_ = pumpB;
  valveA_ = valveA;
  valveB_ = valveB;
  servoPin_ = servoPin;
  for (int pin : {pumpA_, pumpB_, valveA_, valveB_}) {
    if (pin >= 0) pinMode(pin, OUTPUT);
  }
  drive(false, false);
  if (servoPin_ >= 0) {
    ledcSetup(SERVO_CHANNEL, SERVO_HZ, SERVO_BITS);
    ledcAttachPin(servoPin_, SERVO_CHANNEL);
    setPulse(pulseUs);
  }
}

void Nozzle::setPulse(uint16_t pulseUs) {
  if (servoPin_ < 0) return;
  ledcWrite(SERVO_CHANNEL, pulseDuty(pulseUs));
}

void Nozzle::drive(bool pumpOn, bool valveOpen) {
  // SuctionNozzle.py: pump_io [21, 19], valve_io [18, 5].
  if (pumpA_ >= 0) digitalWrite(pumpA_, pumpOn ? HIGH : LOW);
  if (pumpB_ >= 0) digitalWrite(pumpB_, LOW);
  if (valveA_ >= 0) digitalWrite(valveA_, valveOpen ? HIGH : LOW);
  if (valveB_ >= 0) digitalWrite(valveB_, LOW);
}

void Nozzle::suck() {
  releasing_ = false;
  holding_ = true;
  drive(true, false);
}

void Nozzle::release(uint16_t ms) {
  holding_ = false;
  releasing_ = true;
  releaseUntil_ = millis() + ms;
  drive(false, true);
}

void Nozzle::poll() {
  if (!releasing_) return;
  if (int32_t(millis() - releaseUntil_) < 0) return;
  releasing_ = false;
  drive(false, false);
}
