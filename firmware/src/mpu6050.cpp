#include "mpu6050.h"
#include <Wire.h>
#include "board_config.h"
#include "capture_log.h"
#include "board_signal.h"
#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_timer.h>

namespace mpu6050 {
namespace {
// Both hardware I2C controllers are taken (MAX30102 and OLED), so the IMU gets
// its own bit-banged bus at roughly 100 kHz. If nothing answers there, the
// driver falls back to the sensor bus shared with the MAX30102.
constexpr gpio_num_t kSda = static_cast<gpio_num_t>(board_config::kImuSda);
constexpr gpio_num_t kScl = static_cast<gpio_num_t>(board_config::kImuScl);
bool dedicated = false;

inline void pause() { delayMicroseconds(3); }
inline void sda(bool level) { gpio_set_level(kSda, level); }
inline void scl(bool level) { gpio_set_level(kScl, level); pause(); }
void startCondition() { sda(true); scl(true); sda(false); pause(); scl(false); }
void stopCondition() { sda(false); pause(); scl(true); sda(true); pause(); }
bool writeByte(uint8_t value) {
  for (int bit = 7; bit >= 0; --bit) {
    sda((value >> bit) & 1);
    pause();
    scl(true);
    scl(false);
  }
  sda(true);
  pause();
  scl(true);
  const bool acknowledged = gpio_get_level(kSda) == 0;
  scl(false);
  return acknowledged;
}
uint8_t readByte(bool acknowledge) {
  uint8_t value = 0;
  sda(true);
  for (int bit = 0; bit < 8; ++bit) {
    pause();
    scl(true);
    value = (value << 1) | gpio_get_level(kSda);
    scl(false);
  }
  sda(!acknowledge);
  pause();
  scl(true);
  scl(false);
  sda(true);
  return value;
}
bool linesIdle() { return gpio_get_level(kSda) && gpio_get_level(kScl); }
bool softWrite(uint8_t address, uint8_t reg, uint8_t value) {
  if (!linesIdle()) return false;
  startCondition();
  const bool ok = writeByte(address << 1) && writeByte(reg) && writeByte(value);
  stopCondition();
  return ok;
}
bool softRead(uint8_t address, uint8_t reg, uint8_t* data, size_t count) {
  if (!linesIdle()) return false;
  startCondition();
  bool ok = writeByte(address << 1) && writeByte(reg);
  if (ok) {
    startCondition();
    ok = writeByte((address << 1) | 1);
  }
  if (ok) for (size_t i = 0; i < count; ++i) data[i] = readByte(i + 1 < count);
  stopCondition();
  return ok;
}
bool sharedWrite(uint8_t address, uint8_t reg, uint8_t value) {
  Wire.beginTransmission(address);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}
bool sharedRead(uint8_t address, uint8_t reg, uint8_t* data, size_t count) {
  Wire.beginTransmission(address);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(address, count, true) != count) return false;
  return Wire.readBytes(data, count) == count;
}
bool writeRegister(uint8_t reg, uint8_t value) {
  return dedicated ? softWrite(board_config::kMpu6050Address, reg, value)
                   : sharedWrite(board_config::kMpu6050Address, reg, value);
}
}  // namespace

void init() {
  const gpio_num_t power = static_cast<gpio_num_t>(board_config::kImuPower);
  gpio_set_direction(power, GPIO_MODE_OUTPUT);
  gpio_set_drive_capability(power, GPIO_DRIVE_CAP_3);
  gpio_set_level(power, 1);
  for (const gpio_num_t pin : {kSda, kScl}) {
    gpio_set_level(pin, 1);
    gpio_set_direction(pin, GPIO_MODE_INPUT_OUTPUT_OD);
    gpio_set_pull_mode(pin, GPIO_PULLUP_ONLY);
  }
}
bool onDedicatedBus() {
  uint8_t id;
  dedicated = softRead(board_config::kMpu6050Address, 0x75, &id, 1) ||
              softRead(0x69, 0x75, &id, 1);
  return dedicated;
}
bool readRegister(uint8_t address, uint8_t reg, uint8_t& value) {
  return dedicated ? softRead(address, reg, &value, 1) : sharedRead(address, reg, &value, 1);
}
bool start() {
  Serial.printf("# MPU6050 bus=%s\n", onDedicatedBus() ? "dedicated" : "shared");
  const bool ok = writeRegister(0x6B, 0x00);  // PWR_MGMT_1: leave sleep.
  Serial.println(ok ? "# MPU6050 wake OK" : "# MPU6050 wake failed");
  return ok;
}
bool readAcceleration(int16_t& ax, int16_t& ay, int16_t& az) {
  uint8_t raw[6];
  const bool ok = dedicated ? softRead(board_config::kMpu6050Address, 0x3B, raw, sizeof(raw))
                            : sharedRead(board_config::kMpu6050Address, 0x3B, raw, sizeof(raw));
  if (!ok) return false;
  ax = static_cast<int16_t>((raw[0] << 8) | raw[1]);
  ay = static_cast<int16_t>((raw[2] << 8) | raw[3]);
  az = static_cast<int16_t>((raw[4] << 8) | raw[5]);
  return true;
}
bool stop() {
  const bool ok = writeRegister(0x6B, 0x40);  // PWR_MGMT_1: set SLEEP.
  Serial.println(ok ? "# MPU6050 sleep OK" : "# MPU6050 sleep failed");
  return ok;
}
void service() {
  static int64_t lastReadUs = 0;
  const int64_t nowUs = esp_timer_get_time();
  constexpr int64_t readIntervalUs = 20000;
  if (nowUs - lastReadUs < readIntervalUs) return;
  lastReadUs = nowUs;
  int16_t ax, ay, az;
  if (!readAcceleration(ax, ay, az)) return;
  board_signal::acceleration(ax, ay, az, nowUs);
  capture_log::acceleration(ax, ay, az);
}
}  // namespace mpu6050
