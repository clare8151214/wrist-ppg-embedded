#include "sqi_shadow.h"
#if SQI_TINYML
#include "sqi_inference.h"
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

namespace sqi_shadow {
namespace {
struct Input {
  pulse_quality::Result q;
  int64_t timeUs;
  uint32_t generation;
};
struct Output {
  int64_t timeUs;
  uint32_t count, eligible, dropped;
  uint64_t treeCycles, mlpCycles;
  bool rule, tree, mlp, allowed;
};
QueueHandle_t queue;
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
Output stats{};
uint32_t epoch;

void worker(void*) {
  Input in{};
  for (;;) {
    if (xQueueReceive(queue,&in,portMAX_DELAY) != pdTRUE) continue;
    bool tree=false, mlp=false;
    uint32_t dt=0, dm=0;
    if (in.q.mlEligible) {
      const uint32_t a=ESP.getCycleCount();
      tree=sqi_model::tree(in.q.ml);
      const uint32_t b=ESP.getCycleCount();
      mlp=sqi_model::tinyMlp(in.q.ml);
      const uint32_t c=ESP.getCycleCount();
      dt=b-a;
      dm=c-b;
    }
    portENTER_CRITICAL(&mux);
    if (in.generation==epoch) {
      ++stats.count;
      stats.timeUs=in.timeUs;
      stats.rule=in.q.state==pulse_quality::State::Valid;
      stats.allowed=in.q.mlEligible;
      stats.eligible+=in.q.mlEligible;
      stats.tree=tree;
      stats.mlp=mlp;
      stats.treeCycles+=dt;
      stats.mlpCycles+=dm;
    }
    portEXIT_CRITICAL(&mux);
  }
}
}

bool init() {
  queue=xQueueCreate(4,sizeof(Input));
  return queue && xTaskCreatePinnedToCore(worker,"sqi_shadow",3072,nullptr,1,nullptr,
                                         xPortGetCoreID())==pdPASS;
}

void reset() {
  portENTER_CRITICAL(&mux);
  ++epoch;
  stats={};
  portEXIT_CRITICAL(&mux);
}

void submit(const pulse_quality::Result& q, int64_t timeUs) {
  using pulse_quality::State;
  if (q.state==State::Warmup || q.state==State::Settling || q.state==State::Idle) return;
  Input in{q,timeUs,epoch};
  if (xQueueSend(queue,&in,0)!=pdTRUE) {
    portENTER_CRITICAL(&mux);
    ++stats.dropped;
    portEXIT_CRITICAL(&mux);
  }
}

// Only the command loop writes serial output, never the inference task.
// Timing covers classifier calls only, excluding the shared feature extractor.
void print() {
  portENTER_CRITICAL(&mux);
  const Output s=stats;
  portEXIT_CRITICAL(&mux);
  Serial.printf("# SQI_SHADOW t_us=%lld windows=%u eligible=%u drops=%u allowed=%d rule=%d tree=%d mlp=%d tree_cycles_total=%llu mlp_cycles_total=%llu cpu_mhz=%u\n",
    (long long)s.timeUs,s.count,s.eligible,s.dropped,s.allowed,s.rule,s.tree,s.mlp,
    (unsigned long long)s.treeCycles,(unsigned long long)s.mlpCycles,getCpuFrequencyMhz());
}
}
#endif
