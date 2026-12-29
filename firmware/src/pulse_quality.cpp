#include "pulse_quality.h"
#include <algorithm>
#include <cmath>

namespace pulse_quality {
namespace {
constexpr int64_t kInvalidAlertUs = 3000000;
constexpr unsigned kContactFloor = 10000;
constexpr unsigned kClip = 262140;
constexpr float kMinRelativeRms = 0.00025f;
constexpr float kMinCorrelation = 0.65f;
constexpr float kMaxBpm = 188.0f;
constexpr float kQuietFundamentalPower = 0.35f;
constexpr float kMinTonePower = 0.40f;
constexpr float kPowerMargin = 2.0f;
constexpr float kBpmAtOneSample = 25.0f * 60.0f;
constexpr float kTwoPi = 6.28318530718f;

// Normalized energy at one frequency. A Hann taper limits leakage from a
// fractional number of beats. Goertzel needs two floats and no FFT buffer.
float tonePower(const float* samples, int count, float bpm) {
  const float coeff = 2 * std::cos(kTwoPi * bpm / kBpmAtOneSample);
  const float taper = 2 * std::cos(kTwoPi / (count-1));
  float prevCos = taper * 0.5f, curCos = 1;
  float prev = 0, prev2 = 0, energy = 0;
  for (int i = 0; i < count; ++i) {
    const float weighted = samples[i] * (0.5f - 0.5f*curCos);
    energy += weighted * samples[i];
    const float next = weighted + coeff*prev - prev2;
    prev2 = prev;
    prev = next;
    const float nextCos = taper*curCos - prevCos;
    prevCos = curCos;
    curCos = nextCos;
  }
  // A Hann window sums to (count-1)/2. A pure sinusoid scores about 1.
  const float power = prev*prev + prev2*prev2 - coeff*prev*prev2;
  return energy > 0 ? 4*power / ((count-1)*energy) : 0;
}

// A strong autocorrelation can describe a repeating group of two or three
// beats. Check only those shorter periods that are in the detector's range.
// Keep the original diagnostic candidate when the evidence is ambiguous.
bool resolvePeriod(float& bpm, const float* centered, int count, const float* fast,
                   int fastCount, bool recentMotion) {
  if (2*bpm > kMaxBpm) return true;
  const float powers[] = {
    tonePower(fast,fastCount,bpm),
    tonePower(fast,fastCount,2*bpm),
    3*bpm <= kMaxBpm ? tonePower(fast,fastCount,3*bpm) : 0.0f
  };
  int winner = 0;
  float runnerUp = 0;
  for (int k = 1; k < 3; ++k) {
    if (powers[k] > powers[winner]) {
      runnerUp = powers[winner];
      winner = k;
    } else {
      runnerUp = std::max(runnerUp,powers[k]);
    }
  }
  // A secondary crest in a stationary pulse can dominate after stronger
  // detrending. Protect its fundamental in the original one-second band.
  if (!recentMotion) {
    const float fundamental = tonePower(centered,count,bpm);
    const float competing = tonePower(centered,count,winner == 2 ? 3*bpm : 2*bpm);
    if (winner != 2 && fundamental >= kQuietFundamentalPower && fundamental > competing) return true;
    // Without recent motion the shorter period must win in both bands.
    if (winner != 0 && competing <= fundamental) return false;
  }
  if (powers[winner] < kMinTonePower || powers[winner] < kPowerMargin*runnerUp) return false;
  bpm *= winner + 1;
  return true;
}
}
const char* label(State state) {
  switch (state) {
    case State::Settling: return "SETTLING";
    case State::Idle: return "IDLE";
    case State::Warmup: return "WARMUP";
    case State::Valid: return "VALID";
    case State::Motion: return "MOTION";
    case State::LowSignal: return "LOW_SIGNAL";
    case State::Saturated: return "SATURATED";
    case State::NoContact: return "NO_CONTACT";
    case State::ImuStale: return "IMU_STALE";
  }
  return "UNKNOWN";
}
void Analyzer::reset(int64_t settleUntilUs) {
  settleUntil = settleUntilUs;
  pos = count = block = clipped = dark = moving = stale = 0;
  motionHistory = 0;
  invalidSince = -1;
  result = {};
  result.state = settleUntil ? State::Settling : State::Warmup;
}
Result Analyzer::evaluate() const {
  Result out{};
  if (count < size) { out.state = State::Warmup; return out; }
  // Keep an unfiltered candidate for offline H2 error comparisons. The
  // hardware and quality gates still suppress every invalid display value.
  out.motionBlocked = stale >= 10 || moving >= 10;
  if (clipped >= 2) out.state = State::Saturated;
  else if (dark >= 50) out.state = State::NoContact;
  else if (stale >= 10) out.state = State::ImuStale;
  else if (moving >= 10) out.state = State::Motion;
  else out.state = State::LowSignal;

  // Average groups of four to 25 Hz, remove local DC with a centered 1 s mean.
  constexpr int n = size / 4, radius = 12, fastRadius = 8;
  float x[n], prefix[n+1]{}, fast[n-2*fastRadius];
  for (int j = 0; j < n; ++j) {
    uint32_t sum = 0;
    for (int k = 0; k < 4; ++k) sum += infrared[(pos + 4*j + k) % size];
    x[j] = sum * 0.25f;
    prefix[j+1] = prefix[j] + x[j];
  }
  // The 17-point mean attenuates slow baseline swings more strongly.
  for (int j = fastRadius; j < n-fastRadius; ++j)
    fast[j-fastRadius] = x[j] - (prefix[j+fastRadius+1]-prefix[j-fastRadius]) / (2*fastRadius+1);
  float energy = 0;
  for (int j = radius; j < n-radius; ++j) {
    x[j] -= (prefix[j+radius+1]-prefix[j-radius]) / (2*radius+1);
    energy += x[j]*x[j];
  }
  const float dc = prefix[n]/n;
  out.dcRatio = dc/262143.0f;
  if (dc <= 0 || energy <= 0) return out;
  out.relativeRms = std::sqrt(energy/(n-2*radius))/dc;
  // First strong local peak close to the best one avoids selecting beat multiples.
  float corr[41]{};
  float best = 0;
  for (int lag = 7; lag <= 40; ++lag) {
    float ab = 0, aa = 0, bb = 0;
    for (int j = radius+lag; j < n-radius; ++j) {
      const float a = x[j], b = x[j-lag];
      ab += a*b; aa += a*a; bb += b*b;
    }
    corr[lag] = aa*bb > 0 ? ab/std::sqrt(aa*bb) : 0;
  }
  for (int lag = 8; lag <= 39; ++lag)
    if (corr[lag] >= corr[lag-1] && corr[lag] > corr[lag+1]) best = std::max(best,corr[lag]);
  for (int lag = 8; lag <= 39; ++lag) {
    if (corr[lag] <= 0 || corr[lag] < std::max(best-0.08f,std::min(best,kMinCorrelation)) ||
        corr[lag] < corr[lag-1] || corr[lag] <= corr[lag+1]) continue;
    const float curve = 2*corr[lag]-corr[lag-1]-corr[lag+1];
    const float shift = curve > 0 ? (corr[lag+1]-corr[lag-1])/(2*curve) : 0;
    out.candidateBpm = kBpmAtOneSample/(lag+shift);
    out.periodicity = corr[lag];
    const bool clear = out.periodicity >= kMinCorrelation &&
        resolvePeriod(out.candidateBpm, x+radius, n-2*radius, fast, n-2*fastRadius, motionHistory != 0);
    if (out.state == State::LowSignal && out.relativeRms >= kMinRelativeRms && clear) {
      out.state = State::Valid;
      out.bpm = out.candidateBpm;
    }
#if SQI_TINYML
    // Fixed scaling on the MCU. No ECG, record identifiers or fitted statistics.
    const float rate = out.candidateBpm;
    out.mlEligible = (out.state == State::Valid || out.state == State::LowSignal)
                     && out.relativeRms >= kMinRelativeRms && rate > 0;
    const float* z = x + radius;
    constexpr int length = n-2*radius;
    const float first = tonePower(z,length/2,rate);
    const float last = tonePower(z+length/2,length/2,rate);
    const float features[] = {
      out.periodicity,
      std::log2(1 + 10000*out.relativeRms)/9,
      rate/200,
      __builtin_popcount(motionHistory)/6.0f,
      tonePower(z,length,rate),
      tonePower(z,length,2*rate),
      tonePower(fast,n-2*fastRadius,rate),
      std::min(first,last),
      std::abs(first-last),
      std::min(1.0f, std::abs(corr[lag] - corr[lag-1]) + std::abs(corr[lag] - corr[lag+1]))
    };
    static_assert(sizeof(features)/sizeof(float) == sizeof(out.ml), "Feature count");
    for (unsigned k=0; k<sizeof(out.ml); ++k)
      out.ml[k] = int8_t(std::lround(127 * std::max(-1.0f, std::min(1.0f, 2*features[k]-1))));
#endif
    break;
  }
  return out;
}
bool Analyzer::push(uint32_t red, uint32_t ir, bool motion, bool imuFresh, int64_t nowUs) {
  if (nowUs < settleUntil) return false;
  if (settleUntil) {
    settleUntil = 0;
    result.state = State::Warmup;
  }
  infrared[pos] = ir;
  pos = (pos+1) % size;
  if (count < size) ++count;
  clipped += red >= kClip || ir >= kClip;
  dark += ir < kContactFloor;
  moving += motion;
  stale += !imuFresh;
  if (++block < 100) {
    if (invalidSince >= 0 && !result.alert && nowUs-invalidSince >= kInvalidAlertUs) {
      result.alert = true;
      return true;
    }
    return false;
  }
  // Older motion changes harmonic selection only. The current block still
  // controls the hard MOTION/IMU_STALE veto and the three-second alert.
  // A stale IMU does not establish that movement occurred.
  constexpr unsigned historyMask = (1u << (size / 100)) - 1;
  motionHistory = ((motionHistory << 1) | (moving >= 10 && stale < 10)) & historyMask;
  result = evaluate();
  if (result.state == State::Warmup || result.state == State::Valid) invalidSince = -1;
  else if (invalidSince < 0) invalidSince = nowUs;
  result.alert = invalidSince >= 0 && nowUs-invalidSince >= kInvalidAlertUs;
  clipped = dark = moving = stale = block = 0;
  return true;
}
}
