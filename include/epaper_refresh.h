#pragma once
#include <stdint.h>

// Rollover-safe, host-testable scheduling policy. Full refreshes periodically
// remove ghosting; changed status/connection/PIN is prioritized, never animated.
namespace epaper {
enum class Mode : uint8_t { Setup, Offline, Idle, Active, Heating };
constexpr uint32_t minimumGapMs = 4000;
constexpr uint32_t fullIntervalMs = 30UL * 60 * 1000;
constexpr uint8_t maxPartials = 10;
constexpr uint32_t interval(Mode m) {
  return m == Mode::Heating ? 10000UL :
         m == Mode::Active ? 30000UL :
         m == Mode::Idle ? 300000UL :
         m == Mode::Offline ? 600000UL : 30000UL;
}
struct Policy {
  bool drawn = false;
  uint32_t last = 0, lastFull = 0;
  uint8_t partials = 0;
  bool due(uint32_t now, Mode mode, bool changed, bool urgent, bool force) const {
    if (!drawn) return true;
    const uint32_t elapsed = now - last;
    if (elapsed < minimumGapMs) return false;
    return urgent || force || (changed && elapsed >= interval(mode)) ||
           (elapsed >= interval(mode) && mode != Mode::Setup);
  }
  bool full(uint32_t now, bool secureTransition, bool force) const {
    return !drawn || secureTransition || force || partials >= maxPartials ||
           now - lastFull >= fullIntervalMs;
  }
  void committed(uint32_t now, bool wasFull) {
    drawn = true;
    last = now;
    if (wasFull) { lastFull = now; partials = 0; }
    else ++partials;
  }
};
}
