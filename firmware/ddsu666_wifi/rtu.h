#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

namespace rtu {
inline uint16_t crc(const uint8_t *p, size_t n) {
  uint16_t c = 0xffff;
  while (n--) {
    c ^= *p++;
    for (int i = 0; i < 8; ++i) c = (c & 1) ? (c >> 1) ^ 0xa001 : c >> 1;
  }
  return c;
}
inline size_t seal(uint8_t *p, size_t n) {
  uint16_t c = crc(p, n);
  p[n] = c & 0xff; p[n + 1] = c >> 8;
  return n + 2;
}
inline bool valid(const uint8_t *p, size_t n) {
  return n >= 5 && crc(p, n - 2) == (uint16_t(p[n - 1]) << 8 | p[n - 2]);
}
inline uint16_t word(const uint8_t *p) { return uint16_t(p[0]) << 8 | p[1]; }
inline float fp32(const uint8_t *p, bool swap = false) {
  uint32_t bits = swap ? (uint32_t(word(p + 2)) << 16 | word(p))
                       : (uint32_t(word(p)) << 16 | word(p + 2));
  float f;
  static_assert(sizeof(f) == sizeof(bits), "32-bit float required");
  memcpy(&f, &bits, sizeof(f));
  return f;
}
inline size_t readFrame(uint8_t *p, uint8_t addr, uint16_t reg, uint16_t count) {
  p[0] = addr; p[1] = 3; p[2] = reg >> 8; p[3] = reg;
  p[4] = count >> 8; p[5] = count;
  return seal(p, 6);
}
inline size_t writeFrame(uint8_t *p, uint8_t addr, uint16_t reg, uint16_t value) {
  p[0] = addr; p[1] = 0x10; p[2] = reg >> 8; p[3] = reg;
  p[4] = 0; p[5] = 1; p[6] = 2; p[7] = value >> 8; p[8] = value;
  return seal(p, 9);
}
inline bool readReply(const uint8_t *p, size_t n, uint8_t addr, uint16_t count) {
  return n == size_t(5 + count * 2) && valid(p, n) && p[0] == addr &&
         p[1] == 3 && p[2] == count * 2;
}
inline bool writeReply(const uint8_t *p, size_t n, uint8_t addr, uint16_t reg) {
  return n == 8 && valid(p, n) && p[0] == addr && p[1] == 0x10 &&
         word(p + 2) == reg && word(p + 4) == 1;
}
}
