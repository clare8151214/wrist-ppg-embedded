#pragma once

#include <stdint.h>
#include "board_signal.h"
#include "led_policy.h"

namespace capture_log {
constexpr unsigned kCapacity = 128;
constexpr unsigned kTestStallMs = 500;

struct Metrics {
  uint32_t session, samples;
  int64_t elapsedUs;
  uint32_t i2cErrors, overflows, lostLowerBound, maxBacklog, ambientOverflows;
  int64_t maxPollGapUs;
  uint32_t irqWakes, irqTimeouts;
  board_signal::Status signal;
};

// Called by the single I2C owner. Only boundaries wait for queued records.
bool init();
void startSession(bool queued);
bool optical(uint32_t session, uint32_t seq, int64_t readUs, uint32_t red, uint32_t ir,
             int64_t estimatedUs, uint32_t epoch);
bool window(uint32_t session, const board_signal::Status& s, uint32_t epoch);
bool drive(uint32_t session, uint32_t epoch, int64_t us, led_policy::Change change);
void acceleration(int16_t ax, int16_t ay, int16_t az);
bool report(const Metrics& metrics);
void finalReport(const Metrics& metrics, const char* error = nullptr);
void injectStall(unsigned ms = kTestStallMs, bool cpu = false);
void calibrateSd();
void injectSd();
bool dropped();
}  // namespace capture_log
