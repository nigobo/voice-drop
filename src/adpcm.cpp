#include "adpcm.h"

namespace adpcm {
namespace {

const int16_t kStepTable[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,
    31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
    130,   143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,   494,
    544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
    2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,
    9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};

const int8_t kIndexTable[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

int32_t clamp(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

// Applies one nibble to the state (shared by encoder and decoder so they can never drift apart).
void step(State& s, uint8_t code) {
  int32_t step = kStepTable[s.index];
  int32_t diff = step >> 3;
  if (code & 4) diff += step;
  if (code & 2) diff += step >> 1;
  if (code & 1) diff += step >> 2;
  s.predictor = clamp(s.predictor + ((code & 8) ? -diff : diff), -32768, 32767);
  s.index = clamp(s.index + kIndexTable[code], 0, 88);
}

uint8_t encodeSample(State& s, int16_t sample) {
  int32_t step = kStepTable[s.index];
  int32_t delta = sample - s.predictor;
  uint8_t code = 0;
  if (delta < 0) {
    code = 8;
    delta = -delta;
  }
  if (delta >= step) { code |= 4; delta -= step; }
  if (delta >= step >> 1) { code |= 2; delta -= step >> 1; }
  if (delta >= step >> 2) code |= 1;
  adpcm::step(s, code);
  return code;
}

}  // namespace

void encodeBlock(const int16_t* in, uint8_t* out, State& state) {
  out[0] = uint16_t(state.predictor) & 0xff;
  out[1] = uint16_t(state.predictor) >> 8;
  out[2] = state.index;
  out[3] = 0;
  uint8_t* p = out + 4;
  for (size_t i = 0; i < kBlockSamples; i += 2) {
    uint8_t lo = encodeSample(state, in[i]);
    uint8_t hi = encodeSample(state, in[i + 1]);
    *p++ = lo | (hi << 4);
  }
}

void decodeBlock(const uint8_t* in, int16_t* out) {
  State s;
  s.predictor = int16_t(in[0] | (in[1] << 8));
  s.index = clamp(in[2], 0, 88);
  const uint8_t* p = in + 4;
  for (size_t i = 0; i < kBlockSamples; i += 2, p++) {
    step(s, *p & 0x0f);
    out[i] = s.predictor;
    step(s, *p >> 4);
    out[i + 1] = s.predictor;
  }
}

}  // namespace adpcm
