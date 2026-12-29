#include "board_signal.h"
#include "sqi_shadow.h"
#include "board_config.h"
#include "led_control.h"
#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_SSD1306.h>
#include <esp_timer.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace board_signal {
namespace {
struct Pair {
  uint32_t red, ir;
  int64_t acquiredUs, sessionUs;
  bool moving, fresh, fence;
};
QueueHandle_t queue;
SemaphoreHandle_t drained;
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
bool queued, oled;
bool inlineDisplay;
uint32_t lastDisplayMs;
SemaphoreHandle_t screenLock;
Adafruit_SSD1306 screen(128, 64, &Wire1, -1);
pulse_quality::Analyzer analyzer;
Status published{}, window{};
uint32_t ageBins[513], processed, maxAge, peak, drops;
int64_t lastImu, motionUntil, firstSample;
int16_t lastAxes[3];
// SH1106 panels answer at the same address but only accept page-by-page writes,
// with the 128 visible columns starting at RAM column 2.
bool sh1106;
uint8_t oledAddress;
void flushScreen() {
  if (!sh1106) { screen.display(); return; }
  const uint8_t* buffer = screen.getBuffer();
  for (uint8_t page = 0; page < 8; ++page) {
    Wire1.beginTransmission(oledAddress);
    Wire1.write(0x00);
    Wire1.write(0xB0 | page);
    Wire1.write(0x02);
    Wire1.write(0x10);
    Wire1.endTransmission();
    for (uint8_t column = 0; column < 128; column += 64) {
      Wire1.beginTransmission(oledAddress);
      Wire1.write(0x40);
      Wire1.write(buffer + page*128 + column, 64);
      Wire1.endTransmission();
    }
  }
}
// Drives the external LED on GPIO7 and the on-board RGB LED (red) together.
void setAlert(bool on) {
  digitalWrite(board_config::kAlertLed,on);
  neopixelWrite(board_config::kBoardRgbLed,on ? RGB_BRIGHTNESS : 0,0,0);
}
uint32_t percentile(unsigned p) {
  uint32_t sum = 0;
  for (unsigned i = 0; i < 512; ++i) {
    sum += ageBins[i];
    if (sum >= (uint64_t(processed)*p+99)/100) return std::min(i*1000u,maxAge);
  }
  return maxAge;
}
void publish(int64_t decision, float hz) {
  Status s{};
  s.quality = analyzer.result;
  s.processed = processed;
  s.p50Us = percentile(50); s.p95Us = percentile(95); s.p99Us = percentile(99);
  s.maxAgeUs = maxAge;
  s.hz = hz;
  portENTER_CRITICAL(&lock);
  s.decisionUs = decision >= 0 ? decision : published.decisionUs;
  published = s;
  portEXIT_CRITICAL(&lock);
}
void process(const Pair& p) {
  const uint32_t age = esp_timer_get_time()-p.acquiredUs;
  maxAge = std::max(age, maxAge);
  ++ageBins[std::min(512u,(age+999)/1000)];
  if (!processed) firstSample = p.sessionUs;
  ++processed;
  const bool event = analyzer.push(p.red,p.ir,p.moving,p.fresh,p.sessionUs);
#if SQI_TINYML
  // Only new six-second decisions. An alert-only event inside a block is not a decision.
  if (event && analyzer.atDecisionBoundary()) sqi_shadow::submit(analyzer.result,p.sessionUs);
#endif
  if (event || processed%100 == 0) {
    if (event) setAlert(analyzer.result.alert);
    const float hz = (processed-1)*1e6/(p.sessionUs-firstSample);
    if (event) publish(p.sessionUs,hz);
    if (processed%100 == 0) {
      portENTER_CRITICAL(&lock);
      window.quality = analyzer.result;
      window.processed = processed;
      window.decisionUs = p.sessionUs;
      window.hz = hz;
      portEXIT_CRITICAL(&lock);
    }
  }
}
void worker(void*) {
  Pair p;
  for (;;) {
    if (xQueueReceive(queue,&p,portMAX_DELAY) != pdTRUE) continue;
    if (p.fence) xSemaphoreGive(drained);
    else process(p);
  }
}
void renderDisplay(bool fromSensor) {
    if (!oled || xSemaphoreTake(screenLock,0) != pdTRUE) return;
    if (inlineDisplay != fromSensor || millis()-lastDisplayMs < 250) {
      xSemaphoreGive(screenLock);
      return;
    }
    lastDisplayMs = millis();
    Status s;
    portENTER_CRITICAL(&lock);
    s = published;
    portEXIT_CRITICAL(&lock);
    screen.clearDisplay();
    screen.setCursor(0,0);
    screen.setTextSize(2);
    // Screen only: keep the last valid BPM through short weak-signal or motion dips.
    // It clears when the 3 s alert fires or contact is lost. Serial S frames are unchanged.
    using pulse_quality::State;
    static float heldBpm = 0;
    const State state = s.quality.state;
    if (state == State::Valid) heldBpm = s.quality.bpm;
    else if (s.quality.alert || (state != State::LowSignal && state != State::Motion)) heldBpm = 0;
    if (heldBpm > 0) screen.printf("%.0f BPM",heldBpm);
    else screen.print("-- BPM");
    screen.setTextSize(1);
    screen.setCursor(0,24);
    screen.print(pulse_quality::label(state));
    screen.println(heldBpm > 0 && state != State::Valid ? " (hold)" : "");
    screen.printf("%.1f Hz\n",s.hz);
    const auto drive = led_control::currentDrive();
    screen.printf("PA  R %02X   IR %02X\n",drive.red,drive.ir);
    if (s.quality.alert) screen.println("CHECK SIGNAL");
    flushScreen();
    xSemaphoreGive(screenLock);
}
void displayTask(void*) {
  for (;;) {
    renderDisplay(false);
    vTaskDelay(pdMS_TO_TICKS(25));
  }
}
}
bool init() {
  pinMode(board_config::kAlertLed,OUTPUT);
  neopixelWrite(board_config::kBoardRgbLed,0,16,0);  // Brief green flash shows the LED pin is right.
  delay(150);
  setAlert(false);
  queue = xQueueCreate(128,sizeof(Pair));
  drained = xSemaphoreCreateBinary();
  screenLock = xSemaphoreCreateMutex();
  if (!queue || !drained || !screenLock || xTaskCreatePinnedToCore(worker,"ppg_signal",6144,nullptr,3,nullptr,xPortGetCoreID()) != pdPASS)
    return false;
  if (Wire1.begin(board_config::kDisplaySda,board_config::kDisplayScl,400000)) {
    Wire1.setTimeOut(20);
    for (uint8_t addr : {0x3C,0x3D}) {
      bool detected = false;
      for (unsigned attempt=0;attempt<3 && !detected;++attempt) {
        if (attempt) delay(25);
        Wire1.beginTransmission(addr);
        detected = Wire1.endTransmission() == 0;
      }
      if (!detected) continue;
      // Status low nibble: 0x8 on SH1106, 0x3 or 0x6 on SSD1306 (as used by ss_oled).
      uint8_t status = 0xFF;
      if (Wire1.requestFrom(addr,uint8_t(1)) == 1) status = Wire1.read();
      sh1106 = (status & 0x0F) == 0x08;
      oledAddress = addr;
      oled = screen.begin(SSD1306_SWITCHCAPVCC,addr,false,false);
      Wire1.setClock(400000);
      Serial.printf("# OLED address=0x%02X status=0x%02X controller=%s begin=%d\n",
                    addr,status,sh1106 ? "SH1106" : "SSD1306",oled);
      if (oled) {
        screen.setTextColor(SSD1306_WHITE);
        if (xTaskCreatePinnedToCore(displayTask,"ppg_oled",4096,nullptr,1,nullptr,xPortGetCoreID()) != pdPASS) return false;
      }
      break;
    }
  }
  return true;
}
bool oledPresent() { return oled; }
void serviceDisplay() { if (oled && !queued) renderDisplay(true); }
void start(bool useQueue) {
  xSemaphoreTake(screenLock,portMAX_DELAY);
  inlineDisplay = !useQueue;
  xSemaphoreGive(screenLock);
  queued = useQueue;
  lastImu = motionUntil = firstSample = 0;
  processed = maxAge = peak = drops = 0;
  window = {};
  memset(ageBins,0,sizeof ageBins);
  analyzer.reset();
#if SQI_TINYML
  sqi_shadow::reset();
#endif
  setAlert(false);
  publish(0,0);
}
void acceleration(int16_t x, int16_t y, int16_t z, int64_t now) {
  // 0.12 g vector change between reads at the MPU6050 reset range (+/-2 g).
  const int16_t axes[] = {x,y,z};
  float delta2 = 0;
  for (unsigned i=0;i<3;++i) {
    float d = (int(axes[i])-lastAxes[i])/16384.0f;
    delta2 += d*d;
    lastAxes[i]=axes[i];
  }
  if (lastImu && now-lastImu <= 100000 && delta2 > 0.12f*0.12f) motionUntil = now+500000;
  lastImu = now;
}
bool submit(uint32_t red,uint32_t ir,int64_t acquiredUs,int64_t sessionUs) {
  const int64_t now = esp_timer_get_time();
  Pair p{red,ir,acquiredUs,sessionUs,now<motionUntil,lastImu && now-lastImu<100000,false};
  if (!queued) { process(p); return true; }
  if (xQueueSend(queue,&p,0) != pdPASS) { ++drops; return false; }
  peak = std::max(peak,uint32_t(uxQueueMessagesWaiting(queue)));
  return true;
}
void drain() {
  if (queued) {
    Pair fence{};
    fence.fence = true;
    xQueueSend(queue,&fence,portMAX_DELAY);
    xSemaphoreTake(drained,portMAX_DELAY);
  }
  Status s = snapshot();
  publish(-1,s.hz);
}
void printAgeBins(uint32_t session) {
  Serial.printf("H,%u",session);
  for (unsigned i=0;i<=512;++i) if (ageBins[i]) Serial.printf(",%u:%u",i,ageBins[i]);
  Serial.println();
}
Status latestWindow() {
  portENTER_CRITICAL(&lock);
  const Status s = window;
  portEXIT_CRITICAL(&lock);
  return s;
}
void transition(int64_t elapsedUs) {
  drain();
  analyzer.reset(elapsedUs + led_policy::kSettlingUs);
  setAlert(false);
  publish(elapsedUs,snapshot().hz);
}
void gap() {
  drain();
  analyzer.reset();
  setAlert(false);
  publish(-1,0);
}
void idle() {
  xSemaphoreTake(screenLock,portMAX_DELAY);
  inlineDisplay = false;
  xSemaphoreGive(screenLock);
  setAlert(false);
  portENTER_CRITICAL(&lock);
  published.quality = {};
  published.hz = 0;
  portEXIT_CRITICAL(&lock);
}
Status snapshot() {
  portENTER_CRITICAL(&lock);
  Status s = published;
  portEXIT_CRITICAL(&lock);
  s.peak = peak; s.drops = drops;
  return s;
}
}
