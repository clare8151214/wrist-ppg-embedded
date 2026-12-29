#include "pulse_quality.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <string>

using pulse_quality::Analyzer;
using pulse_quality::State;

namespace {
void feedMixture(Analyzer& analyzer, int start, int count, double baseBpm,
                 double first, double second, double third, bool moving = false,
                 bool fresh = true) {
  for (int i = start; i < start+count; ++i) {
    const double phase = i * 2 * 3.141592653589793 * baseBpm / 6000;
    const double pulse = first*std::sin(phase) + second*std::sin(2*phase)
                       + third*std::sin(3*phase);
    analyzer.push(80000, uint32_t(90000 + 1000*pulse), moving, fresh, i*10000);
  }
}

void testPeriods() {
  Analyzer a;
  auto check = [&](double base, double first, double second, double third, double expected) {
    a.reset();
    feedMixture(a,0,600,base,first,second,third);
    assert(a.result.state == State::Valid && !a.result.alert);
    assert(std::abs(a.result.bpm-expected) < 1);
    assert(a.result.bpm == a.result.candidateBpm);
  };
  // Test a slow sinusoid and waveforms with a secondary crest.
  check(40,1,0,0,40);
  check(55,1,0.65,0,55);
  check(65,1,0.55,0.4,65);
  check(180,1,0,0,180);
  // A repeating amplitude pattern can place the best autocorrelation peak
  // two or three beats away despite a strong tone at the shorter period.
  check(55,0.55,1,0,110);
  check(40,0.6,0.1,1,120);

  // The original and more strongly detrended bands disagree. Stale
  // samples must not be interpreted as evidence of prior movement.
  a.reset();
  feedMixture(a,0,100,40,1,0.1,0.45,true,false);
  feedMixture(a,100,500,40,1,0.1,0.45);
  assert(a.result.state == State::LowSignal && a.result.bpm == 0);

  a.reset();
  feedMixture(a,0,600,40,1,0.9,0.9);
  assert(a.result.periodicity > 0.9f && a.result.candidateBpm > 0);
  assert(a.result.state == State::LowSignal && a.result.bpm == 0);
  feedMixture(a,600,300,40,1,0.9,0.9);
  assert(a.result.alert && a.result.bpm == 0);

  // Old motion affects the soft decision for exactly one six-second window.
  a.reset();
  feedMixture(a,0,100,65,1,0.55,0.4,true);
  feedMixture(a,100,500,65,1,0.55,0.4);
  assert(!a.result.motionBlocked && a.result.state == State::LowSignal);
  feedMixture(a,600,100,65,1,0.55,0.4);
  assert(a.result.state == State::Valid && std::abs(a.result.bpm-65) < 1);
  feedMixture(a,700,100,65,1,0.55,0.4,true);
  assert(a.result.state == State::Motion && a.result.bpm == 0);
  check(65,1,0.55,0.4,65);
}
}

int main(int argc, char**) {
  Analyzer analyzer;
  analyzer.reset();
  if (argc > 1) {
    uint32_t red, ir;
    int64_t us;
    int motion, fresh;
    while (std::cin >> us >> red >> ir >> motion >> fresh) {
      if (analyzer.push(red,ir,motion,fresh,us)) {
        const auto& r=analyzer.result;
        std::cout << us << "," << pulse_quality::label(r.state) << "," << r.bpm
                  << "," << r.periodicity << "," << r.alert << "," << r.candidateBpm << "," << r.relativeRms;
#if SQI_TINYML
        std::cout << "," << r.mlEligible;
        for (int8_t v : r.ml) std::cout << "," << int(v);
#endif
        std::cout << "\n";
      }
    }
    return 0;
  }

  testPeriods();
  for (int i=0;i<1200;++i) {
    const auto ir = uint32_t(90000+1200*std::sin(i*2*3.14159265/80));
    analyzer.push(80000,ir,false,true,i*10000);
    if (i<599) assert(analyzer.result.state == State::Warmup);
  }
  assert(analyzer.result.state == State::Valid);
  assert(std::abs(analyzer.result.bpm-75)<1);
  for (int i=0;i<400;++i) {
    analyzer.push(800,700,false,true,(1200+i)*10000);
    if (i>=99) assert(analyzer.result.state == State::NoContact && analyzer.result.bpm==0);
    assert(analyzer.result.alert == (i>=399));
  }
  for (int i=0;i<100;++i) analyzer.push(20000,262143,false,true,(1600+i)*10000);
  assert(analyzer.result.state==State::Saturated && analyzer.result.alert);
  for (int i=0;i<100;++i) analyzer.push(80000,90000,true,true,(1700+i)*10000);
  assert(analyzer.result.state==State::Motion);
  for (int i=0;i<100;++i) analyzer.push(80000,90000,false,false,(1800+i)*10000);
  assert(analyzer.result.state==State::ImuStale);
  for (int i=0;i<700;++i) analyzer.push(80000,90000,false,true,(1900+i)*10000);
  assert(analyzer.result.state==State::LowSignal);
  analyzer.reset();
  assert(analyzer.result.state==State::Warmup && !analyzer.result.alert && !analyzer.result.bpm);
  for (int i=0;i<900;++i) {
    const uint32_t ir=uint32_t(80000+1200*std::sin(i*2*3.14159265/55));
    analyzer.push(80000,ir,false,true,i*10000);
  }
  assert(analyzer.result.state==State::Valid && !analyzer.result.alert);
  assert(std::abs(analyzer.result.bpm-6000.0/55)<1);
  std::cout << "Board SQI, pulse periods, invalidation and 3 s timing passed\n";
}
