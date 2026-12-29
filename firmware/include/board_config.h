#pragma once

#include <stdint.h>

namespace board_config {
constexpr uint8_t kSensorSda = 8;
constexpr uint8_t kSensorScl = 9;
constexpr uint32_t kSensorI2cHz = 100000;

// MPU6050 on its own bit-banged bus; it may instead share the sensor bus above.
constexpr uint8_t kImuSda = 17;
constexpr uint8_t kImuScl = 18;
// Held HIGH as an optional 3.3 V supply for the GY-521 (about 4 mA) when no 3V3 pin is free.
constexpr uint8_t kImuPower = 16;

constexpr uint8_t kDisplaySda = 4;
constexpr uint8_t kDisplayScl = 5;
constexpr uint8_t kPpgInterrupt = 6;
constexpr uint8_t kAlertLed = 7;
// On-board addressable RGB LED: GPIO48 on DevKitC-1 v1.0, GPIO38 on v1.1.
constexpr uint8_t kBoardRgbLed = 48;

constexpr uint8_t kMax30102Address = 0x57;
constexpr uint8_t kMpu6050Address = 0x68;
// MAX30102: 100 paired Red/IR samples per second, no FIFO averaging.
constexpr uint8_t kPpgSpo2Config = 0x47;  // 8192 nA range, 100 sps, 411 us/18 bit.
constexpr uint8_t kPpgLedAmplitude = 0x40;  // Nominal 12.8 mA pulse amplitude/channel.
}  // namespace board_config
