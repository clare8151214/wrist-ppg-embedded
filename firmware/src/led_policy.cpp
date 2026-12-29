#include "led_policy.h"
#include <algorithm>

namespace led_policy {
using pulse_quality::State;

const char* label(Mode m) {
  switch (m) {
    case Mode::Fixed: return "fixed";
    case Mode::IrOnly: return "ir_only";
    case Mode::Adaptive: return "adaptive";
    case Mode::Dark: return "dark";
  }
  return "unknown";
}

const char* stateName(const pulse_quality::Result& r) {
  if (r.motionBlocked || r.state == State::Motion || r.state == State::ImuStale)
    return "HIGH_MOTION";
  if (r.state == State::Warmup || r.state == State::Idle) return "CALIBRATE";
  if (r.state == State::Valid) return "TRACK";
  return pulse_quality::label(r.state);
}

void Controller::reset(Mode selected) {
  *this = Controller{};
  mode = selected;
}

Drive Controller::drive() const {
  if (mode == Mode::Dark) return {0,0};
  if (mode == Mode::Fixed) return {kBase,kBase};
  return {0,level};  // A0-IR and A1 use the same IR signal path.
}

Change Controller::set(uint8_t next, const char* reason, int64_t now) {
  const bool changed = next != level;
  level = next;
  validRun = weakRun = 0;
  if (changed) settlingUntil = now + kSettlingUs;
  return {changed, drive(), reason};
}

Change Controller::step(const pulse_quality::Result& q, int64_t now) {
  constexpr float low = 0.20f, down = 0.40f, high = 0.80f;
  constexpr uint8_t stable = 3;
  const Change none{false, drive(), ""};
  if (mode != Mode::Adaptive || now < settlingUntil || q.state == State::Idle ||
      q.state == State::Settling || q.state == State::Warmup) return none;
  if (q.motionBlocked || q.state == State::Motion || q.state == State::ImuStale) {
    weakRun = validRun = 0;
    return none;
  }
  if (q.state == State::NoContact) {
    weakRun = validRun = 0;
    if (q.alert) detached = true;
    return none;
  }
  if (q.state == State::Saturated || q.dcRatio > high) {
    trial = false;
    floor = kMin;
    return set(std::max<int>(kMin, level-kStep), "saturated", now);
  }
  if (detached) {
    detached = trial = false;
    floor = kMin;
    lockedUntil = 0;
    return set(kBase, "contact", now);
  }
  if (q.state == State::LowSignal) {
    validRun = 0;
    if (!trial && q.dcRatio >= low && q.relativeRms >= 0.00025f) {
      weakRun = 0;
      return none;
    }
    if (++weakRun < stable) return none;
    if (trial) {
      trial = false;
      floor = previous;
      lockedUntil = now + kLockoutUs;
      return set(previous, "step_down_failed", now);
    }
    return set(std::min<int>(kMax,level+kStep), "weak_signal", now);
  }
  weakRun = 0;
  if (q.state != State::Valid || q.periodicity < 0.80f) {
    validRun = 0;
    return none;
  }
  if (q.dcRatio <= down) {
    validRun = 0;
    if (trial) trial = false;
    return none;
  }
  if (++validRun < stable) return none;
  trial = false;
  validRun = 0;
  if (level <= floor || now < lockedUntil) return none;
  previous = level;
  trial = true;
  return set(std::max<int>(floor,level-kStep), "margin", now);
}
}
