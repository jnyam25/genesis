#include "tcs34725.h"

namespace {
constexpr uint8_t ADDR = 0x29;
constexpr uint8_t CMD = 0x80;       // command bit
constexpr uint8_t AUTO_INC = 0x20;  // auto-increment protocol
constexpr uint8_t REG_ENABLE = 0x00;
constexpr uint8_t REG_ATIME = 0x01;
constexpr uint8_t REG_CONTROL = 0x0F;
constexpr uint8_t REG_ID = 0x12;
constexpr uint8_t REG_STATUS = 0x13;
constexpr uint8_t REG_CDATAL = 0x14;  // C, R, G, B: 2 bytes each, little endian
constexpr uint8_t ENABLE_PON = 0x01;
constexpr uint8_t ENABLE_AEN = 0x02;
constexpr uint8_t STATUS_AVALID = 0x01;
}  // namespace

bool Tcs34725::write8(uint8_t reg, uint8_t value) {
  wire_->beginTransmission(ADDR);
  wire_->write(CMD | reg);
  wire_->write(value);
  return wire_->endTransmission() == 0;
}

bool Tcs34725::readBytes(uint8_t reg, uint8_t* dst, size_t n) {
  wire_->beginTransmission(ADDR);
  wire_->write(CMD | AUTO_INC | reg);
  if (wire_->endTransmission(false) != 0) return false;
  if (wire_->requestFrom(ADDR, static_cast<uint8_t>(n)) != n) return false;
  for (size_t i = 0; i < n; i++) dst[i] = wire_->read();
  return true;
}

bool Tcs34725::begin(TwoWire& wire, uint8_t gain, float integrationMs) {
  wire_ = &wire;
  present_ = false;
  if (!readBytes(REG_ID, &id_, 1)) return false;
  if (id_ != 0x44 && id_ != 0x4D && id_ != 0x10) return false;  // TCS34721/5, TCS34723/7, clones

  int cycles = static_cast<int>(integrationMs / 2.4f + 0.5f);
  cycles = constrain(cycles, 1, 256);
  integrationMs_ = static_cast<uint32_t>(cycles * 2.4f + 0.999f);
  saturation_ = static_cast<uint16_t>(min(65535L, cycles * 1024L));
  const uint8_t again = gain >= 60 ? 3 : gain >= 16 ? 2 : gain >= 4 ? 1 : 0;

  if (!write8(REG_ATIME, static_cast<uint8_t>(256 - cycles))) return false;
  if (!write8(REG_CONTROL, again)) return false;
  if (!write8(REG_ENABLE, ENABLE_PON)) return false;
  delay(3);  // oscillator start-up before AEN
  if (!write8(REG_ENABLE, ENABLE_PON | ENABLE_AEN)) return false;
  present_ = true;
  return true;
}

bool Tcs34725::read(ColorSample& out) {
  if (!present_) return false;
  uint8_t status = 0;
  if (!readBytes(REG_STATUS, &status, 1)) {
    present_ = false;
    return false;
  }
  if (!(status & STATUS_AVALID)) return false;
  uint8_t d[8];
  if (!readBytes(REG_CDATAL, d, sizeof(d))) {
    present_ = false;
    return false;
  }
  out.c = d[0] | (d[1] << 8);
  out.r = d[2] | (d[3] << 8);
  out.g = d[4] | (d[5] << 8);
  out.b = d[6] | (d[7] << 8);
  return true;
}
