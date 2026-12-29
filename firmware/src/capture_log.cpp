#include "capture_log.h"

#include <Arduino.h>
#include <esp_timer.h>
#include <SD.h>
#include <SPI.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>

namespace capture_log {
namespace {
enum class Kind { Optical, Window, Drive, Acceleration, Metrics, Stall, Sd, Fence };
File sdLog;
uint32_t sdWorstUs;
uint8_t sdBlock[4096];
uint32_t writeBlock() {
  const int64_t start = esp_timer_get_time();
  if (sdLog.write(sdBlock,sizeof sdBlock) != sizeof sdBlock) return 0;
  sdLog.flush();
  if (sdLog.getWriteError()) return 0;
  return uint32_t(esp_timer_get_time()-start);
}
struct Optical {
  uint32_t session, seq;
  int64_t readUs;
  uint32_t red, ir;
  int64_t estimatedUs;
  uint32_t epoch;
};
struct Report {
  Metrics metrics;
  uint32_t drops, peak;
};
struct Record {
  Kind kind;
  int64_t queuedUs;
  union {
    Optical ppg;
    struct { uint32_t session, epoch; board_signal::Status s; } window;
    struct { uint32_t session, epoch; int64_t us; led_policy::Change change; } drive;
    int16_t axes[3];
    struct { unsigned ms; bool cpu; } load;
    Report report;
  };
};

QueueHandle_t queue;
SemaphoreHandle_t drained;
bool useQueue;
uint32_t drops, peak;       // Owned by the sensor task.
int64_t maxOpticalWaitUs;   // Owned by the emitter, reset only after a fence.

int formatSample(const Record& r, char* line, size_t capacity) {
  if (r.kind == Kind::Acceleration)
    return snprintf(line,capacity,"A,%d,%d,%d\n",r.axes[0],r.axes[1],r.axes[2]);
  const auto& p = r.ppg;
  const int64_t waitUs = esp_timer_get_time()-r.queuedUs;
  if (waitUs > maxOpticalWaitUs) maxOpticalWaitUs = waitUs;
  return snprintf(line,capacity,"D,%u,%u,%lld,%u,%u\nU,%u,%lld,%u\n",
                  p.session,p.seq,p.readUs,p.red,p.ir,p.seq,p.estimatedUs,p.epoch);
}
void emit(const Record& r) {
  switch (r.kind) {
    case Kind::Optical:
    case Kind::Acceleration: {
      char line[128];
      const int length = formatSample(r,line,sizeof line);
      Serial.write(reinterpret_cast<uint8_t*>(line),length);
      break;
    }
    case Kind::Window: {
      const auto& w = r.window;
      const auto& q = w.s.quality;
      Serial.printf("L,%u,%u,%lld,%u,%s,%s,%.2f,%.2f,%.4f,%.6f,%.7f,%d,%d\n",
                    w.session,w.s.processed,w.s.decisionUs,w.epoch,led_policy::stateName(q),
                    pulse_quality::label(q.state),q.bpm,q.candidateBpm,q.periodicity,
                    q.dcRatio,q.relativeRms,q.alert,q.motionBlocked);
      break;
    }
    case Kind::Drive: {
      const auto& a = r.drive;
      Serial.printf("# LED_SET session=%u t_us=%lld red=0x%02X ir=0x%02X epoch=%u reason=%s\n",
                    a.session,a.us,a.change.drive.red,a.change.drive.ir,a.epoch,a.change.reason);
      break;
    }
    case Kind::Metrics: {
      const auto& m = r.report.metrics;
      Serial.printf("M,%u,%u,%lld,%u,%u,%u,%u,%u\n", m.session, m.samples, m.elapsedUs,
                    m.i2cErrors, m.overflows, m.lostLowerBound, m.maxBacklog, m.ambientOverflows);
      Serial.printf("Q,%u,%u,%u,%lld,%lld\n", m.session, r.report.drops, r.report.peak,
                    m.maxPollGapUs, maxOpticalWaitUs);
      const auto& s = m.signal;
      Serial.printf("T,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u\n",m.session,m.irqWakes,m.irqTimeouts,
                    s.processed,s.drops,s.peak,s.p50Us,s.p95Us,s.p99Us,s.maxAgeUs);
      Serial.printf("S,%u,%lld,%s,%.1f,%.3f,%d,%d,%.2f\n",m.session,s.decisionUs,
                    pulse_quality::label(s.quality.state),s.quality.bpm,s.quality.periodicity,
                    s.quality.alert,board_signal::oledPresent(),s.hz);
      break;
    }
    case Kind::Sd: {
      if (!sdWorstUs || !sdLog) { Serial.println("# SD_LOAD_ERROR not_calibrated"); break; }
      const uint32_t actual = writeBlock();
      if (!actual) { Serial.println("# SD_LOAD_ERROR write_failed"); break; }
      Serial.printf("# SD_LOAD write_flush_us=%u calibration_worst_us=%u\n",actual,sdWorstUs);
      if (actual < sdWorstUs) vTaskDelay(pdMS_TO_TICKS((sdWorstUs-actual+999)/1000));
      Serial.println("# LOG_STALL_END");
      break;
    }
    case Kind::Stall: {
      Serial.printf("# LOG_STALL_BEGIN ms=%u cpu=%d\n", r.load.ms,r.load.cpu);
      const int64_t start = esp_timer_get_time();
      if (r.load.cpu) {
        // Fixed iteration count, identical CPU work in inline and isolated modes.
        volatile uint32_t mix = 1;
        for (uint32_t i=0;i<4000000;++i) mix = mix*1664525u+1013904223u;
      } else vTaskDelay(pdMS_TO_TICKS(r.load.ms));
      Serial.println("# LOG_STALL_END");
      Serial.printf("# LOAD_TIME us=%lld\n",esp_timer_get_time()-start);
      break;
    }
    case Kind::Fence:
      xSemaphoreGive(drained);
      break;
  }
}

void loggerTask(void*) {
  Record r;
  for (;;) {
    if (xQueueReceive(queue,&r,portMAX_DELAY) != pdTRUE) continue;
    // Drain already queued samples in order, never wait to fill a batch.
    char batch[640];
    size_t used = 0;
    while (r.kind == Kind::Optical || r.kind == Kind::Acceleration) {
      used += formatSample(r,batch+used,sizeof batch-used);
      if (sizeof batch-used < 128 || xQueueReceive(queue,&r,0) != pdTRUE) break;
    }
    if (used) Serial.write(reinterpret_cast<uint8_t*>(batch),used);
    if (r.kind != Kind::Optical && r.kind != Kind::Acceleration) emit(r);
  }
}

bool submit(Record& r) {
  r.queuedUs = esp_timer_get_time();
  if (!useQueue) {
    emit(r);
    return true;
  }
  if (xQueueSend(queue, &r, 0) != pdPASS) {
    ++drops;
    return false;
  }
  const unsigned waiting = uxQueueMessagesWaiting(queue);
  if (waiting > peak) peak = waiting;
  return true;
}

Record metricsRecord(const Metrics& m) {
  Record r{};
  r.kind = Kind::Metrics;
  r.report = {m, drops, peak};
  return r;
}
}  // namespace

bool init() {
  queue = xQueueCreate(kCapacity, sizeof(Record));
  drained = xSemaphoreCreateBinary();
  // One core for both tasks keeps the comparison independent of extra cores.
  if (queue && drained &&
      xTaskCreatePinnedToCore(loggerTask, "ppg_log", 4096, nullptr, 1, nullptr,
                              xPortGetCoreID()) == pdPASS) {
    vTaskPrioritySet(nullptr, 5);  // Arduino loopTask owns the sensors and commands.
    return true;
  }
  if (queue) vQueueDelete(queue);
  if (drained) vSemaphoreDelete(drained);
  return false;
}

void startSession(bool queued) {
  // stop()/fail() drain before another session can begin.
  useQueue = queued;
  drops = peak = 0;
  maxOpticalWaitUs = 0;
}

bool optical(uint32_t session, uint32_t seq, int64_t readUs, uint32_t red, uint32_t ir,
             int64_t estimatedUs, uint32_t epoch) {
  Record r{};
  r.kind = Kind::Optical;
  r.ppg = {session, seq, readUs, red, ir, estimatedUs, epoch};
  return submit(r);
}

bool window(uint32_t session, const board_signal::Status& s, uint32_t epoch) {
  Record r{};
  r.kind = Kind::Window;
  r.window = {session,epoch,s};
  return submit(r);
}
bool drive(uint32_t session, uint32_t epoch, int64_t us, led_policy::Change change) {
  Record r{};
  r.kind = Kind::Drive;
  r.drive = {session,epoch,us,change};
  return submit(r);
}

void acceleration(int16_t ax, int16_t ay, int16_t az) {
  Record r{};
  r.kind = Kind::Acceleration;
  r.axes[0] = ax;
  r.axes[1] = ay;
  r.axes[2] = az;
  submit(r);
}

bool report(const Metrics& m) {
  Record r = metricsRecord(m);
  return submit(r);
}

void finalReport(const Metrics& m, const char* error) {
  if (useQueue) {
    Record fence{};
    fence.kind = Kind::Fence;
    xQueueSend(queue, &fence, portMAX_DELAY);
    xSemaphoreTake(drained, portMAX_DELAY);
  }
  if (error) Serial.printf("# ERROR %s\n", error);
  emit(metricsRecord(m));
}

void injectStall(unsigned ms, bool cpu) {
  Record r{};
  r.kind = Kind::Stall;
  r.load = {ms,cpu};
  submit(r);
}

void calibrateSd() {
  if (sdLog) sdLog.close();
  sdWorstUs = 0;
  SPI.begin(12,13,11,10);
  if (SD.begin(10,SPI)) {
    sdLog = SD.open("/ppg-h1.bin",FILE_APPEND);
    if (sdLog) for (unsigned i=0;i<64;++i) {
      const uint32_t us = writeBlock();
      if (!us) { sdWorstUs = 0; break; }
      if (us > sdWorstUs) sdWorstUs = us;
    }
  }
  Serial.printf("# SD_CAL writes=%u bytes=4096 worst_us=%u\n",sdWorstUs ? 64u : 0u,sdWorstUs);
}
void injectSd() {
  Record r{};
  r.kind = Kind::Sd;
  submit(r);
}
bool dropped() { return drops != 0; }
}  // namespace capture_log
