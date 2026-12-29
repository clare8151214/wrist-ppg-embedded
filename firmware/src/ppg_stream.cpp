#include "ppg_stream.h"

#include <Arduino.h>
#include <Wire.h>
#include <esp_timer.h>

#include "board_config.h"
#include "capture_log.h"
#include "led_control.h"
#include <freertos/semphr.h>

// Register definitions and FIFO byte order: ADI MAX30102 datasheet, rev. 1,
// https://www.analog.com/media/en/technical-documentation/data-sheets/MAX30102.pdf
namespace {
bool running = false;
bool irqMode = false;
bool benchRecovery = false;
SemaphoreHandle_t edge;
uint32_t irqWakes = 0, irqTimeouts = 0;
void IRAM_ATTR dataReady() {
  BaseType_t wake = pdFALSE;
  xSemaphoreGiveFromISR(edge,&wake);
  if (wake) portYIELD_FROM_ISR();
}
void detachEdge() {
  if (irqMode && edge) detachInterrupt(board_config::kPpgInterrupt);
  irqMode = false;
}
uint32_t session = 0;
uint32_t samples = 0;
uint32_t epoch = 0, lastWindow = 0;

// The sensor task is the sole queue producer and sole owner of the bus.
bool emitWindow(bool control) {
  const auto s = board_signal::latestWindow();
  if (s.processed == lastWindow) return true;
  if (s.processed != lastWindow + 100 || !capture_log::window(session,s,epoch)) return false;
  lastWindow = s.processed;
  if (control) led_control::observe(s.quality,s.decisionUs);
  return true;
}
uint32_t i2cErrors = 0;
uint32_t overflowEvents = 0;
uint32_t lostLowerBound = 0;
uint32_t maxBacklog = 0;
uint32_t ambientOverflowEvents = 0;
int64_t startedUs = 0;
int64_t lastPollUs = 0;
int64_t maxPollGapUs = 0;
int64_t lastReportUs = 0;

bool writeRegister(uint8_t reg, uint8_t value) {
  Wire.beginTransmission(board_config::kMax30102Address);
  Wire.write(reg);
  Wire.write(value);
  const uint8_t result = Wire.endTransmission();
  if (result != 0) {
    ++i2cErrors;
    Serial.printf("# I2C_FAIL address=0x%02X reg=0x%02X op=write wire_status=%u\n",
                  board_config::kMax30102Address, reg, result);
    return false;
  }
  return true;
}

bool readRegisters(uint8_t reg, uint8_t *data, size_t count) {
  Wire.beginTransmission(board_config::kMax30102Address);
  Wire.write(reg);
  const uint8_t result = Wire.endTransmission(false);
  if (result != 0) {
    ++i2cErrors;
    Serial.printf("# I2C_FAIL address=0x%02X reg=0x%02X op=prepare_read wire_status=%u\n",
                  board_config::kMax30102Address, reg, result);
    return false;
  }
  const size_t received = Wire.requestFrom(board_config::kMax30102Address, count, true);
  if (received != count) {
    ++i2cErrors;
    const int sda = digitalRead(board_config::kSensorSda);
    const int scl = digitalRead(board_config::kSensorScl);
    Serial.printf("# I2C_FAIL address=0x%02X reg=0x%02X op=write_read "
                  "requested=%u received=%u sda_after=%d scl_after=%d\n",
                  board_config::kMax30102Address, reg, static_cast<unsigned>(count),
                  static_cast<unsigned>(received), sda, scl);
    while (Wire.available()) Wire.read();
    return false;
  }
  for (size_t i = 0; i < count; ++i) data[i] = Wire.read();
  return true;
}

capture_log::Metrics metrics() {
  return {session, samples, esp_timer_get_time() - startedUs, i2cErrors, overflowEvents,
          lostLowerBound, maxBacklog, ambientOverflowEvents, maxPollGapUs,
          irqWakes, irqTimeouts, board_signal::snapshot()};
}

void fail(const char *message) {
  running = false;
  writeRegister(0x09, 0x83);  // Shutdown, preserving Red+IR mode selection.
  led_control::end(esp_timer_get_time());
  detachEdge();
  board_signal::drain();
  capture_log::finalReport(metrics(), message);
  board_signal::printAgeBins(session);
  board_signal::idle();
}
}  // namespace

namespace ppg_stream {
bool active() { return running; }

void stop() {
  if (!running) return;
  if (capture_log::dropped()) {
    fail("log_queue_full");
    return;
  }
  running = false;
  writeRegister(0x09, 0x83);
  led_control::end(esp_timer_get_time());
  detachEdge();
  board_signal::drain();
  capture_log::finalReport(metrics(),emitWindow(false) ? nullptr : "decision_log_failed");
  board_signal::printAgeBins(session);
  board_signal::idle();
  Serial.println("# PPG_STOP");
}

void enableBenchRecovery() { benchRecovery = true; }

bool start(bool queued, bool interrupt) {
  stop();
  capture_log::startSession(queued);
  board_signal::start(queued);
  irqWakes = irqTimeouts = 0;
  benchRecovery = false;
  irqMode = interrupt;
  ++session;
  epoch = lastWindow = 0;
  samples = i2cErrors = overflowEvents = lostLowerBound = maxBacklog = 0;
  ambientOverflowEvents = 0;
  maxPollGapUs = 0;
  startedUs = esp_timer_get_time();
  const led_policy::Drive drive = led_control::begin(startedUs);
  uint8_t value = 0;
  // The first transaction after sensor power-up has been seen to go unanswered once.
  unsigned attempts = 0;
  bool identified = false;
  while (!identified && attempts < 3) {
    if (attempts++) delay(20);
    identified = readRegisters(0xFF, &value, 1) && value == 0x15;
  }
  if (!identified) {
    fail("MAX3010x_PART_ID_missing_or_incompatible");
    return false;
  }
  if (attempts > 1) {
    Serial.printf("# START_RETRY part_id_attempts=%u\n", attempts);
    i2cErrors = 0;  // Start-up retries are reported above, not as capture errors.
  }
  if (!writeRegister(0x09, 0x40)) {
    fail("reset_write_failed");
    return false;
  }
  const uint32_t resetStart = millis();
  do {
    if (!readRegisters(0x09, &value, 1)) {
      fail("reset_read_failed");
      return false;
    }
    if (!(value & 0x40)) break;
    delay(1);
  } while (millis() - resetStart < 100);
  if (value & 0x40) {
    fail("reset_timeout");
    return false;
  }

  // No averaging or rollover. Overflow invalidates the run and stops capture.
  const uint8_t registers[][2] = {
      {0x09, 0x83}, {0x02, static_cast<uint8_t>(interrupt ? 0x40 : 0)}, {0x03, 0x00}, {0x08, 0x00},
      {0x0A, board_config::kPpgSpo2Config},
      {0x0C, drive.red},
      {0x0D, drive.ir},
      {0x04, 0x00}, {0x05, 0x00}, {0x06, 0x00}};
  for (const auto &entry : registers) {
    if (!writeRegister(entry[0], entry[1]) ||
        !readRegisters(entry[0], &value, 1) || value != entry[1]) {
      fail("configuration_write_or_readback_failed");
      return false;
    }
  }
  uint8_t status[2];
  if (!readRegisters(0x00, status, sizeof(status))) {
    fail("status_clear_failed");
    return false;
  }
  Serial.printf("# PPG_START session=%lu rate_setting_hz=100 averaging=1 "
                "adc_bits=18 adc_range_na=8192 led_pa=0x%02X logging=%s wake=%s oled=%d\n",
                static_cast<unsigned long>(session), drive.ir,
                queued ? "queued" : "inline",interrupt ? "int" : "poll",board_signal::oledPresent());
  Serial.printf("# LED_START mode=%s red=0x%02X ir=0x%02X\n",
                led_policy::label(led_control::selected()), drive.red, drive.ir);
  Serial.println("# D,session,seq,read_elapsed_us,red_raw,ir_raw");
  Serial.println("# M,session,samples,elapsed_us,i2c_errors,overflow_events,lost_lower_bound,max_backlog,alc_events");
  Serial.println("# Q,session,log_queue_drops,log_queue_peak,max_fifo_poll_gap_us,max_ppg_log_wait_us");
  if (interrupt) {
    if (!edge) edge = xSemaphoreCreateBinary();
    if (!edge) { fail("irq_semaphore_failed"); return false; }
    xSemaphoreTake(edge,0);
    pinMode(board_config::kPpgInterrupt,INPUT_PULLUP);
    attachInterrupt(board_config::kPpgInterrupt,dataReady,FALLING);
  }
  startedUs = lastPollUs = lastReportUs = esp_timer_get_time();
  if (!writeRegister(0x09, 0x03) || !readRegisters(0x09, &value, 1) || value != 0x03) {
    fail("start_mode_readback_failed");
    return false;
  }
  running = true;
  return true;
}

void service() {
  if (!running) return;
  if (capture_log::dropped()) {
    fail("log_queue_full");
    return;
  }
  if (irqMode) {
    bool woke = xSemaphoreTake(edge,pdMS_TO_TICKS(50)) == pdTRUE;
    if (!woke && samples == 0) {
      // First start after sensor power-up: the first edge can fall before the handler
      // is listening, or arrive late. INT stays low until the status read, so accept
      // the level here. After the first sample only a real edge within 50 ms counts.
      const int level = digitalRead(board_config::kPpgInterrupt);
      woke = level == LOW || xSemaphoreTake(edge,pdMS_TO_TICKS(950)) == pdTRUE;
      Serial.printf("# IRQ_START_RECOVERY int_level=%d recovered=%d\n",level,woke);
    }
    if (!woke) {
      ++irqTimeouts;
      fail("max30102_int_timeout");
      return;
    }
    ++irqWakes;
  }
  if (!emitWindow(true)) {
    fail("decision_log_failed");
    return;
  }
  const int64_t now = esp_timer_get_time();
  const int64_t gapUs = now - lastPollUs;
  if (!irqMode && gapUs < 2000) return;
  if (gapUs > maxPollGapUs) maxPollGapUs = gapUs;
  lastPollUs = now;
  uint8_t status = 0;
  uint8_t pointers[3];  // WR_PTR, OVF_COUNTER, RD_PTR (read before popping data).
  if (!readRegisters(0x00, &status, 1)) {
    fail("interrupt_status_read_failed");
    return;
  }
  if (status & 0x01) {
    uint8_t mode = 0xFF, config = 0xFF, led = 0xFF;
    readRegisters(0x09, &mode, 1);
    readRegisters(0x0A, &config, 1);
    readRegisters(0x0C, &led, 1);
    Serial.printf("# POWER_READY status=0x%02X mode=0x%02X config=0x%02X led=0x%02X\n",
                  status, mode, config, led);
    fail("sensor_power_reset_detected");
    return;
  }
  if (status & 0x20) ++ambientOverflowEvents;
  if (!readRegisters(0x04, pointers, sizeof(pointers))) {
    fail("fifo_pointer_read_failed");
    return;
  }
  const uint8_t overflow = pointers[1] & 0x1F;
  if (overflow != 0) {
    ++overflowEvents;
    lostLowerBound += overflow;  // Hardware counter saturates at 31.
    if (benchRecovery) {
      // Rollover is off: 32 stale pairs were retained, OVF counts later losses.
      // Stop conversions before discarding the old FIFO and restarting a fresh window.
      if (!writeRegister(0x09,0x83) || !writeRegister(0x04,0) || !writeRegister(0x05,0) ||
          !writeRegister(0x06,0) || !readRegisters(0x00,&status,1) || !writeRegister(0x09,0x03)) {
        fail("bench_fifo_recovery_failed");
        return;
      }
      board_signal::gap();
      Serial.printf("# FIFO_GAP after_emitted=%u hw_lost_min=%u discarded=32\n",samples,overflow);
    } else fail("fifo_overflow_samples_lost");
    return;
  }
  uint8_t count = (pointers[0] - pointers[2]) & 0x1F;
  // A_FULL threshold is 32; distinguish full from empty at equal pointers.
  if (count == 0 && (status & 0x80)) count = 32;
  if (count > maxBacklog) maxBacklog = count;
  for (uint8_t i = 0; i < count; ++i) {
    uint8_t bytes[6];
    if (!readRegisters(0x07, bytes, sizeof(bytes))) {
      // A partial FIFO transaction can advance its read pointer. Stop rather
      // than concealing a gap or replaying a partially consumed sample.
      fail("fifo_data_read_failed");
      return;
    }
    const uint32_t red = ((uint32_t(bytes[0]) << 16) |
                          (uint32_t(bytes[1]) << 8) | bytes[2]) & 0x3FFFF;
    const uint32_t ir = ((uint32_t(bytes[3]) << 16) |
                         (uint32_t(bytes[4]) << 8) | bytes[5]) & 0x3FFFF;
    // Read-completion timestamp, not an invented exact ADC conversion time.
    const int64_t readUs = esp_timer_get_time() - startedUs;
    // FIFO age estimate: newest sample at the pointer snapshot, earlier pairs
    // spaced by the nominal 10 ms. Conversion phase before snapshot is unknown.
    const int64_t estimatedUs = now-int64_t(count-1-i)*10000;
    if (!board_signal::submit(red,ir,estimatedUs,readUs)) {
      fail("processing_queue_full");
      return;
    }
    if (!capture_log::optical(session, samples++, readUs, red, ir, estimatedUs-startedUs, epoch)) {
      fail("log_queue_full");
      return;
    }
  }
  // LED drive requested by the power-control task, applied here by the bus owner.
  led_policy::Change change;
  if (led_control::pending(change)) {
    uint8_t readback[2];
    if (!writeRegister(0x0C, change.drive.red) || !writeRegister(0x0D, change.drive.ir) ||
        !readRegisters(0x0C,readback,2) || readback[0] != change.drive.red || readback[1] != change.drive.ir) {
      fail("led_amplitude_write_or_readback_failed");
      return;
    }
    const int64_t appliedUs = esp_timer_get_time();
    led_control::applied(change.drive, appliedUs);
    board_signal::transition(appliedUs-startedUs);
    if (!capture_log::drive(session,++epoch,appliedUs-startedUs,change)) {
      fail("led_log_failed");
      return;
    }
  }
  if (samples == 0 && now - startedUs > 3000000) {
    fail("no_fifo_samples_for_3_seconds");
    return;
  }
  if (now - lastReportUs >= 1000000) {
    if (!capture_log::report(metrics())) {
      fail("log_queue_full");
      return;
    }
    lastReportUs = now;
  }
}
}  // namespace ppg_stream
