// g++ -std=c++17 -Ifirmware/include tests/led_policy_native.cpp firmware/src/{led_policy,pulse_quality}.cpp
#include "led_policy.h"
#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>

int main() {
  using namespace led_policy;
  using pulse_quality::State;
  Controller c;
  int64_t tick = 0;
  auto step = [&](State state,float dc=0.50f,bool moving=false){
    pulse_quality::Result r{};
    r.state=state;
    r.alert = state==State::NoContact;
    r.periodicity=.91f;
    r.relativeRms=.003f;
    r.dcRatio=dc;
    r.motionBlocked=moving;
    tick += 1000000;
    return c.step(r,tick);
  };
  for (Mode mode : {Mode::Fixed,Mode::IrOnly,Mode::Dark}) {
    c.reset(mode);
    assert(c.drive().red==(mode==Mode::Fixed ? 64 : 0));
    assert(c.drive().ir==(mode==Mode::Dark ? 0 : 64));
    for (int i=0;i<20;++i) {
      assert(!step(State::Saturated).changed);
      assert(!step(State::LowSignal,.1f).changed);
    }
  }
  c.reset(Mode::Adaptive);
  assert(!c.drive().red && c.drive().ir==64);
  for(int i=0;i<40;++i) assert(!step(State::Valid,.30f).changed);
  assert(!step(State::Valid).changed);
  assert(!step(State::Valid).changed);
  assert(step(State::Valid).drive.ir==59);
  assert(!step(State::Saturated).changed); // within 2 s
  assert(!step(State::LowSignal).changed);
  assert(!step(State::LowSignal).changed);
  auto rollback=step(State::LowSignal);
  assert(rollback.changed && rollback.drive.ir==64 && c.floorPa()==64);
  assert(!std::strcmp(rollback.reason,"step_down_failed"));
  assert(c.lockoutUs()==tick+kLockoutUs);
  for(int i=0;i<45;++i) assert(!step(State::Valid).changed);
  for(int i=0;i<60;++i) {
    assert(!step(State::Motion).changed);
    assert(!step(State::Saturated,.95f,true).changed);
    assert(!step(State::NoContact).changed);
  }
  assert(!step(State::LowSignal).changed);
  for(int i=0;i<45;++i) step(State::LowSignal,.10f);
  assert(c.drive().ir==kMax);
  for(int i=0;i<45;++i) step(State::Saturated);
  assert(c.drive().ir==kMin);
  step(State::NoContact);
  step(State::NoContact);
  assert(step(State::LowSignal).drive.ir==64);
  pulse_quality::Analyzer a;
  a.reset(2000000);
  for(int i=0;i<200;++i) {
    assert(!a.push(0,500,false,true,10000LL*i));
    assert(a.result.state==State::Settling && !a.result.alert);
  }
  for (int i=0;i<600;++i) {
    const unsigned ir = 78000+1500*std::sin(i*2*3.14159265/80);
    a.push(0,ir,true,true,2000000LL+10000LL*i);
  }
  assert(a.result.state==State::Motion && !a.result.bpm);
  assert(std::abs(a.result.candidateBpm-75)<1);
  std::cout<<"A0/A0-IR/dark, A1 hysteresis, rollback, floor, lockout, settling, clip, motion and candidate checks passed\n";
}
