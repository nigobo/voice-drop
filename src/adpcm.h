#pragma once
#include <stddef.h>
#include <stdint.h>

// IMA ADPCM, 4 bits per sample, in self-contained blocks: each block starts with the coder state, so a file
// truncated by a power cut decodes cleanly up to its last complete block. Block layout (little endian):
//   int16 predictor, uint8 step index, uint8 reserved, then kBlockSamples / 2 bytes of nibbles (low nibble first).
// This is a storage format only; uploads are expanded back to 16-bit PCM WAV.
namespace adpcm {

constexpr size_t kBlockSamples = 1600;                      // 100 ms at 16 kHz, one mic chunk
constexpr size_t kBlockBytes = 4 + kBlockSamples / 2;       // 804 bytes, ~4x smaller than PCM

struct State {
  int32_t predictor = 0;
  int32_t index = 0;
};

void encodeBlock(const int16_t* in, uint8_t* out, State& state);
void decodeBlock(const uint8_t* in, int16_t* out);

}  // namespace adpcm
