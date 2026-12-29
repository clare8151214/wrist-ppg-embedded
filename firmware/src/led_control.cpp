#include "led_control.h"

#include <Arduino.h>
#include <freertos/semphr.h>

#include "board_signal.h"

namespace led_control {
namespace {
SemaphoreHandle_t guard;
led_policy::Controller controller;
led_policy::Mode mode = led_policy::Mode::Fixed;
led_policy::Change request{};
led_policy::Drive current{};
bool active = false, dirty = false;
TaskHandle_t powerTask;
pulse_quality::Result decision{};
int64_t decisionUs = 0;
int64_t seenDecisionUs = 0, lastChangeUs = 0, startedUs = 0;
uint64_t redCountUs = 0, irCountUs = 0;  // Register value integrated over time.
uint32_t changes = 0;

void accumulate(int64_t nowUs) {
  const uint64_t elapsed = nowUs > lastChangeUs ? nowUs - lastChangeUs : 0;
  redCountUs += elapsed * current.red;
  irCountUs += elapsed * current.ir;
  lastChangeUs = nowUs;
}

void task(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    xSemaphoreTake(guard, portMAX_DELAY);
    if (active && !dirty && decisionUs > seenDecisionUs) {
      seenDecisionUs = decisionUs;
      const led_policy::Change change = controller.step(decision, decisionUs);
      if (change.changed) {
        request = change;
        dirty = true;
      }
    }
    xSemaphoreGive(guard);
  }
}
}  // namespace

bool init() {
  guard = xSemaphoreCreateMutex();
  controller.reset(mode);
  // Priority 2: below signal processing (3), above logging and display (1).
  return guard && xTaskCreatePinnedToCore(task, "ppg_power", 4096, nullptr, 2, &powerTask,
                                          xPortGetCoreID()) == pdPASS;
}

void select(led_policy::Mode selected) {
  xSemaphoreTake(guard, portMAX_DELAY);
  if (active) {
    xSemaphoreGive(guard);
    Serial.println("# LED_POLICY busy");
    return;
  }
  mode = selected;
  controller.reset(mode);
  xSemaphoreGive(guard);
  Serial.printf("# LED_POLICY mode=%s\n", led_policy::label(selected));
}

led_policy::Mode selected() { return mode; }

led_policy::Drive begin(int64_t nowUs) {
  xSemaphoreTake(guard, portMAX_DELAY);
  controller.reset(mode);
  current = controller.drive();
  active = true;
  dirty = false;
  decisionUs = seenDecisionUs = 0;
  startedUs = lastChangeUs = nowUs;
  redCountUs = irCountUs = 0;
  changes = 0;
  const led_policy::Drive drive = current;
  xSemaphoreGive(guard);
  return drive;
}

void observe(const pulse_quality::Result& result, int64_t elapsedUs) {
  xSemaphoreTake(guard, portMAX_DELAY);
  decision = result;
  decisionUs = elapsedUs;
  xSemaphoreGive(guard);
  xTaskNotifyGive(powerTask);
}

led_policy::Drive currentDrive() {
  xSemaphoreTake(guard, portMAX_DELAY);
  const auto drive = current;
  xSemaphoreGive(guard);
  return drive;
}

bool pending(led_policy::Change& change) {
  xSemaphoreTake(guard, portMAX_DELAY);
  const bool ready = dirty;
  change = request;
  dirty = false;
  xSemaphoreGive(guard);
  return ready;
}

void applied(const led_policy::Drive& drive, int64_t nowUs) {
  xSemaphoreTake(guard, portMAX_DELAY);
  accumulate(nowUs);
  current = drive;
  ++changes;
  xSemaphoreGive(guard);
}

void end(int64_t nowUs) {
  xSemaphoreTake(guard, portMAX_DELAY);
  const bool wasActive = active;
  active = dirty = false;
  if (wasActive) accumulate(nowUs);
  const uint64_t spanUs = nowUs > startedUs ? nowUs - startedUs : 0;
  const double red = spanUs ? 0.2 * redCountUs / spanUs : 0;
  const double ir = spanUs ? 0.2 * irCountUs / spanUs : 0;
  const uint32_t count = changes;
  const led_policy::Mode used = mode;
  xSemaphoreGive(guard);
  // Nominal pulse amplitude from the register setting, not a measured supply current.
  if (wasActive)
    Serial.printf("# LED_SUMMARY mode=%s changes=%u mean_red_ma_nominal=%.2f mean_ir_ma_nominal=%.2f\n",
                  led_policy::label(used), count, red, ir);
}
}  // namespace led_control
