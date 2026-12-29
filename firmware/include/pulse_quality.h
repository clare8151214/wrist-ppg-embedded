#pragma once
#include <stdint.h>

// Nominal 100 Hz optical pairs, evaluated once per second over six seconds.
namespace pulse_quality {
enum class State { Idle, Warmup, Valid, Motion, LowSignal, Saturated, NoContact, ImuStale, Settling };
const char* label(State state);
struct Result {
  State state;
  float bpm;
  float periodicity;  // Autocorrelation of the repeating pattern, before harmonic selection.
  bool alert;
  float candidateBpm;  // Analysis only, never use as a displayed estimate.
  float dcRatio, relativeRms;
  bool motionBlocked;
#if SQI_TINYML
  int8_t ml[10];
  bool mlEligible;
#endif
};
class Analyzer {
 public:
  void reset(int64_t settleUntilUs = 0);
  bool push(uint32_t red, uint32_t ir, bool motion, bool imuFresh, int64_t nowUs);
  bool atDecisionBoundary() const { return block == 0; }
  Result result;
 private:
  static constexpr unsigned size = 600;
  uint32_t infrared[size]{};
  unsigned pos = 0, count = 0, block = 0;
  uint8_t motionHistory = 0;  // One bit per second in the optical window.
  unsigned clipped = 0, dark = 0, moving = 0, stale = 0;
  int64_t invalidSince = -1, settleUntil = 0;
  Result evaluate() const;
};
}
