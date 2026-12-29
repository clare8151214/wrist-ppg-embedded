#pragma once
#include <stdint.h>
#include "pulse_quality.h"

namespace led_policy {
enum class Mode : uint8_t { Fixed, IrOnly, Adaptive, Dark };
const char* label(Mode mode);
const char* stateName(const pulse_quality::Result& r);
constexpr int64_t kSettlingUs = 2000000;
constexpr int64_t kLockoutUs = 30000000;
constexpr uint8_t kMin = 10, kMax = 80, kBase = 64, kStep = 5;
struct Drive { uint8_t red, ir; };
struct Change {
  bool changed;
  Drive drive;
  const char* reason;
};

class Controller {
 public:
  void reset(Mode mode);
  Drive drive() const;
  Change step(const pulse_quality::Result& quality, int64_t nowUs);
  uint8_t floorPa() const { return floor; }
  int64_t lockoutUs() const { return lockedUntil; }

 private:
  Change set(uint8_t next, const char* reason, int64_t nowUs);
  Mode mode = Mode::Fixed;
  uint8_t level = kBase, floor = kMin, previous = kBase;
  uint8_t validRun = 0, weakRun = 0;
  int64_t lockedUntil = 0, settlingUntil = 0;
  bool trial = false, detached = false;
};
}
