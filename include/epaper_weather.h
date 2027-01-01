#pragma once
#include <math.h>
#include <stdint.h>

namespace epaper {
enum class Sky : uint8_t { Unknown, Clear, PartlyCloudy, Cloudy, Fog, Rain, Snow, Thunder };
inline Sky skyFor(int code) {
  switch (code) {
    case 0: return Sky::Clear;
    case 1: case 2: return Sky::PartlyCloudy;
    case 3: return Sky::Cloudy;
    case 45: case 48: return Sky::Fog;
    case 51: case 53: case 55: case 56: case 57:
    case 61: case 63: case 65: case 66: case 67:
    case 80: case 81: case 82: return Sky::Rain;
    case 71: case 73: case 75: case 77: case 85: case 86: return Sky::Snow;
    case 95: case 96: case 99: return Sky::Thunder;
    default: return Sky::Unknown;
  }
}
inline const char* skyLabel(Sky sky) {
  switch (sky) {
    case Sky::Clear: return "CLEAR";
    case Sky::PartlyCloudy: return "PARTLY CLOUDY";
    case Sky::Cloudy: return "CLOUDY";
    case Sky::Fog: return "FOG";
    case Sky::Rain: return "RAIN";
    case Sky::Snow: return "SNOW";
    case Sky::Thunder: return "THUNDERSTORM";
    default: return "UNAVAILABLE";
  }
}
inline bool validCoordinates(float lat, float lon) {
  return isfinite(lat) && isfinite(lon) && lat >= -90 && lat <= 90 && lon >= -180 && lon <= 180;
}
inline uint8_t clockMinute(uint8_t minute, uint8_t cadence) {
  return cadence == 5 ? minute / 5 * 5 : minute;
}
constexpr uint32_t weatherIntervalMs = 30UL * 60 * 1000;
constexpr uint32_t weatherRetryMs = 5UL * 60 * 1000;
constexpr uint32_t weatherExpiryMs = 90UL * 60 * 1000;
}
