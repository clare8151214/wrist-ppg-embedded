#pragma once
#include <stdint.h>
#include <sqi_models.h>

// Only the shared waveform feature extractor uses floating point. Model
// inference operates on Q7 inputs, signed byte weights and int32 sums.
namespace sqi_model {
inline bool tree(const int8_t* x) {
  int index = 0;
  while (nodes[index][0] >= 0) {
    const int8_t* node = nodes[index];
    index = node[x[node[0]] <= node[1] ? 2 : 3];
  }
  return nodes[index][1] != 0;
}

template<int Width>
inline int32_t dot(const int8_t* x, const int8_t (&weights)[Width], int32_t bias) {
  for (int j=0; j<Width; ++j) bias += int32_t(x[j])*weights[j];
  return bias;
}

inline int8_t relu(int32_t z, int shift) {
  if (z <= 0) return 0;
  int32_t q = (z + (1 << (shift-1))) >> shift;
  return q > 127 ? 127 : int8_t(q);
}

inline bool tinyMlp(const int8_t* x) {
  int8_t hidden[16], last[8];
  for (int i=0; i<16; ++i) hidden[i]=relu(dot(x,w0[i],b0[i]),shift0);
  for (int i=0; i<8; ++i) last[i]=relu(dot(hidden,w1[i],b1[i]),shift1);
  return dot(last,w2[0],b2[0]) > 0;
}
}
