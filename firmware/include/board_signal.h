#pragma once
#include "pulse_quality.h"

namespace board_signal {
struct Status {
  pulse_quality::Result quality;
  uint32_t processed, drops, peak, p50Us, p95Us, p99Us, maxAgeUs;
  int64_t decisionUs;
  float hz;
};
bool init();
void start(bool queued);
void acceleration(int16_t x, int16_t y, int16_t z, int64_t now);
bool submit(uint32_t red, uint32_t ir, int64_t acquiredUs, int64_t sessionUs);
void drain();
void gap();
void transition(int64_t elapsedUs);
Status latestWindow();
void printAgeBins(uint32_t session);
void idle();
void serviceDisplay();
Status snapshot();
bool oledPresent();
}
