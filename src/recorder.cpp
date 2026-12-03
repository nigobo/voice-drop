#include "recorder.h"

#include <M5Unified.h>

#include "config.h"
#include "store.h"

namespace {
constexpr int kBuffers = 3;
int16_t g_buf[kBuffers][cfg::kChunkSamples];
uint8_t g_block[adpcm::kBlockBytes];
}  // namespace

bool Recorder::start(const String& name, uint32_t budgetBytes) {
  name_ = name;
  budgetBytes_ = budgetBytes;
  dataBytes_ = queued_ = overruns_ = slowestWriteMs_ = 0;
  level_ = peak_ = 0;
  failed_ = false;
  coder_ = adpcm::State();

  file_ = store::createRecording(name);
  if (!file_) {
    Serial.println("[rec] cannot create file");
    return false;
  }
  // Speaker (buzzer) and mic share I2S0 on the StickC Plus.
  M5.Speaker.end();
  if (!M5.Mic.begin()) {
    Serial.println("[rec] mic init failed");
    store::finishRecording(file_, name_, false);
    return false;
  }
  // Prime both slots of the mic queue.
  M5.Mic.record(g_buf[0], cfg::kChunkSamples, cfg::kSampleRate);
  M5.Mic.record(g_buf[1], cfg::kChunkSamples, cfg::kSampleRate);
  queued_ = 2;
  startedMs_ = lastFlushMs_ = millis();
  active_ = true;
  Serial.printf("[rec] started %s, budget %.1f s\n", name_.c_str(),
                budgetBytes_ / float(cfg::kStoredBytesPerSecond));
  return true;
}

void Recorder::pump() {
  if (!active_) return;
  // A free slot means the oldest queued chunk (queued_ - 2) is complete. The buffer we queue next was
  // written out on the previous iteration, so queue first, then write, to keep the mic fed.
  while (M5.Mic.isRecording() < 2) {
    if (M5.Mic.isRecording() == 0) overruns_++;  // both slots drained: we were too slow, audio was dropped
    M5.Mic.record(g_buf[queued_ % kBuffers], cfg::kChunkSamples, cfg::kSampleRate);
    queued_++;
    writeChunk(g_buf[(queued_ - 3) % kBuffers]);
  }
  if (millis() - lastFlushMs_ >= cfg::kFlushIntervalMs) {
    file_.flush();
    lastFlushMs_ = millis();
  }
}

void Recorder::writeChunk(const int16_t* samples) {
  uint32_t chunkIndex = queued_ - 3;
  if (chunkIndex < cfg::kDiscardChunks || failed_ || full()) return;

  int peak = 0;
  for (size_t i = 0; i < cfg::kChunkSamples; i++) peak = max(peak, abs(int(samples[i])));
  level_ = peak * 100 / 32768;
  peak_ = max(peak_, peak);

  uint32_t t = millis();
  adpcm::encodeBlock(samples, g_block, coder_);
  size_t len = sizeof(g_block);
  if (file_.write(g_block, len) != len) {
    Serial.println("[rec] write failed");
    failed_ = true;
    return;
  }
  dataBytes_ += len;
  slowestWriteMs_ = max(slowestWriteMs_, millis() - t);
}

bool Recorder::stop(bool keep) {
  if (!active_) return false;
  active_ = false;
  // Collect the two chunks still in flight.
  while (M5.Mic.isRecording()) delay(1);
  queued_ += 1;
  writeChunk(g_buf[(queued_ - 3) % kBuffers]);
  queued_ += 1;
  writeChunk(g_buf[(queued_ - 3) % kBuffers]);
  M5.Mic.end();

  // A failed write (e.g. filesystem full) still leaves everything before it usable.
  keep = keep && dataBytes_ > 0;
  bool ok = store::finishRecording(file_, name_, keep);
  Serial.printf("[rec] %s %s: %.1f s, %u bytes, peak %d (%.0f%%), overruns %u, slowest write %u ms\n",
                !keep ? "discarded" : ok ? "saved" : "SAVE FAILED (recovered on reboot)", name_.c_str(),
                dataBytes_ / float(cfg::kStoredBytesPerSecond), dataBytes_, peak_, peak_ * 100.0f / 32768, overruns_,
                slowestWriteMs_);
  return ok && keep;
}

uint32_t Recorder::elapsedMs() const { return active_ ? millis() - startedMs_ : 0; }

uint32_t Recorder::remainingSeconds() const {
  return dataBytes_ >= budgetBytes_ ? 0 : (budgetBytes_ - dataBytes_) / cfg::kStoredBytesPerSecond;
}
