#pragma once
#include <stdint.h>
#include "led_policy.h"

// Power-control task: once a second it reads the latest quality decision and
// asks for a new LED drive. The sensing task owns the I2C bus and applies it.
namespace led_control {
bool init();
void select(led_policy::Mode mode);
led_policy::Mode selected();
led_policy::Drive begin(int64_t nowUs);
void observe(const pulse_quality::Result& result, int64_t elapsedUs);
led_policy::Drive currentDrive();
bool pending(led_policy::Change& change);
void applied(const led_policy::Drive& drive, int64_t nowUs);
void end(int64_t nowUs);
}  // namespace led_control
