#pragma once
#include <stdint.h>

namespace mpu6050 {
    void init();
    // True when the IMU answers on its own pins; otherwise the shared sensor bus is used.
    bool onDedicatedBus();
    bool readRegister(uint8_t address, uint8_t reg, uint8_t& value);
    bool start();
    bool readAcceleration(int16_t& ax, int16_t& ay, int16_t& az);
    bool stop();
    void service();
}
