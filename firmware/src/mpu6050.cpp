#include "mpu6050.h"
#include <Wire.h>
#include "board_config.h"
#include <Arduino.h>
#include <esp_timer.h>

namespace mpu6050 {
    //static bool awake = false;
    bool start() {
        Wire.beginTransmission(board_config::kMpu6050Address);
        Wire.write(0x6B);//電源管理暫存器
        Wire.write(0x00);
        const bool ok = Wire.endTransmission() == 0;
        Serial.println(ok ? "# MPU6050 wake OK" : "# MPU6050 wake failed");
        return ok;
    }
    bool readAcceleration(int16_t& ax, int16_t& ay, int16_t& az) {
        Wire.beginTransmission(board_config::kMpu6050Address); 
        Wire.write(0x3B);   
        if (Wire.endTransmission(false) != 0) return false;
        if (Wire.requestFrom(board_config::kMpu6050Address, static_cast<size_t>(6), true) != 6) return false;
        uint8_t raw[6];
        if (Wire.readBytes(raw, sizeof(raw)) != sizeof(raw)) return false;
        ax = static_cast<int16_t>((raw[0] << 8) | raw[1]);
        ay = static_cast<int16_t>((raw[2] << 8) | raw[3]);
        az = static_cast<int16_t>((raw[4] << 8) | raw[5]);
        return true;
    }
    bool stop(){
        Wire.beginTransmission(board_config::kMpu6050Address);
        Wire.write(0x6B);  // PWR_MGMT_1 電源管理暫存器
        Wire.write(0x40);  // 0100 0000：將第 6 位 SLEEP 設為 1

        const bool ok = Wire.endTransmission() == 0;
        Serial.println(ok ? "# MPU6050 sleep OK" : "# MPU6050 sleep failed");
        return ok;
    }

    void service(){
        static int64_t lastReadUs = 0;
        const int64_t nowUs = esp_timer_get_time();
        constexpr int64_t readIntervalUs = 20000;
        if (nowUs - lastReadUs < readIntervalUs) return;
        lastReadUs = nowUs;
        int16_t ax, ay, az;
        if (!readAcceleration(ax, ay, az)) return;
        Serial.printf("A,%d,%d,%d\n", ax, ay, az);
    }
}
