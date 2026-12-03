#pragma once
#include <Arduino.h>
#include <FS.h>

#include "adpcm.h"

// Streams the onboard mic to flash as ADPCM, chunk by chunk; never holds more than three 100 ms chunks in RAM.
class Recorder {
 public:
  // budgetBytes: stored bytes allowed before the recording stops itself (free space minus reserve).
  bool start(const String& name, uint32_t budgetBytes);
  void pump();                      // call every loop iteration while recording
  bool stop(bool keep);             // drains the mic queue and queues the recording (or deletes it)

  bool active() const { return active_; }
  bool full() const { return dataBytes_ >= budgetBytes_; }
  bool failed() const { return failed_; }
  uint32_t elapsedMs() const;
  uint32_t dataBytes() const { return dataBytes_; }  // stored (ADPCM) bytes
  uint32_t remainingSeconds() const;
  int level() const { return level_; }   // recent peak, 0..100
  const String& name() const { return name_; }

 private:
  void writeChunk(const int16_t* samples);

  File file_;
  adpcm::State coder_;
  String name_;
  bool active_ = false;
  bool failed_ = false;
  uint32_t queued_ = 0;             // chunks handed to the mic driver
  uint32_t dataBytes_ = 0;
  uint32_t budgetBytes_ = 0;
  uint32_t startedMs_ = 0;
  uint32_t lastFlushMs_ = 0;
  uint32_t overruns_ = 0;
  uint32_t slowestWriteMs_ = 0;
  int level_ = 0;
  int peak_ = 0;
};
