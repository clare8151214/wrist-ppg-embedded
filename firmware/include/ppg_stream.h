#pragma once

namespace ppg_stream {
bool start(bool queued, bool interrupt = false);
void enableBenchRecovery();
void stop();
void service();
bool active();
}  // namespace ppg_stream
