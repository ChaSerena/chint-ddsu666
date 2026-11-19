#pragma once
#include <stdint.h>
struct Sample {
  const char *key;
  uint16_t reg;
  float scale;
  float value;
  uint32_t at;
  bool ok;
};
