#pragma once
#if SQI_TINYML
#include "pulse_quality.h"
namespace sqi_shadow {
bool init();
void reset();
void submit(const pulse_quality::Result& q, int64_t timeUs);
void print();
}
#endif
