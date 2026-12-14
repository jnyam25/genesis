// Minimal TCS34725 / TCS34727 RGB colour sensor driver (I2C address 0x29).
//
// The sensor integrates continuously once enabled; read() fetches the latest
// completed RGBC sample without waiting, so the caller paces samples by
// integrationMs().
#pragma once

#include <Arduino.h>
#include <Wire.h>

struct ColorSample {
  uint16_t c = 0, r = 0, g = 0, b = 0;
};

class Tcs34725 {
 public:
  /** gain: 1, 4, 16 or 60. integrationMs: 2.4 .. 614 ms. Returns false if no sensor answers. */
  bool begin(TwoWire& wire, uint8_t gain, float integrationMs);
  /** Latest completed sample. Returns false on an I2C error or before the first integration ends. */
  bool read(ColorSample& out);
  bool present() const { return present_; }
  uint8_t id() const { return id_; }
  uint32_t integrationMs() const { return integrationMs_; }
  /** Clear-channel count at which the sensor saturates for this integration time. */
  uint16_t saturation() const { return saturation_; }

 private:
  bool write8(uint8_t reg, uint8_t value);
  bool readBytes(uint8_t reg, uint8_t* dst, size_t n);
  TwoWire* wire_ = nullptr;
  bool present_ = false;
  uint8_t id_ = 0;
  uint32_t integrationMs_ = 50;
  uint16_t saturation_ = 65535;
};
