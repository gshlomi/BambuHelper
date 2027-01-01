#pragma once
#include "config.h"
#if defined(BOARD_IS_XIAO_EPAPER)
#include "epaper_weather.h"

namespace epaper {
struct ExtrasSettings {
  uint8_t version = 1;
  uint8_t clock = 1;
  uint8_t cadence = 1;
  uint8_t weather = 0;
  float latitude = NAN;
  float longitude = NAN;
};
struct Weather {
  bool valid = false;
  bool day = false;
  int16_t celsius = 0;
  Sky sky = Sky::Unknown;
};
void extrasBegin();
const ExtrasSettings& extrasSettings();
bool extrasSave(const ExtrasSettings& settings);
void extrasTick(bool online);
Weather weatherSnapshot();
}
#endif
