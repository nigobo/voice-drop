#pragma once
#include <stdint.h>

#include "adpcm.h"

// Local, git-ignored credentials. Copy include/secrets.example.h to include/secrets.h.
#if __has_include("secrets.h")
#include "secrets.h"
#else
#include "secrets.example.h"
#endif
// Dev hook: PLATFORMIO_BUILD_FLAGS='-DVD_TEST_URL=\"http://<mac>:8787/audio/inbox\"' sends uploads to
// tools/receiver.py instead of the real endpoint, so test recordings stay out of the pipeline.
#ifdef VD_TEST_URL
#undef UPLOAD_URL
#define UPLOAD_URL VD_TEST_URL
#endif
#ifndef UPLOAD_CLIENT
#define UPLOAD_CLIENT "voicedrop"
#endif

namespace cfg {

// Audio format: 16 kHz, signed 16-bit, mono PCM on the wire; stored as IMA ADPCM (~4x smaller).
constexpr uint32_t kSampleRate = 16000;
constexpr uint32_t kBytesPerSecond = kSampleRate * 2;                                     // PCM
constexpr uint32_t kStoredBytesPerSecond = adpcm::kBlockBytes * kSampleRate / adpcm::kBlockSamples;  // flash

// One mic chunk = 100 ms. Three chunks rotate through M5Unified's two-slot mic queue,
// leaving ~200 ms of slack for each LittleFS write.
constexpr size_t kChunkSamples = kSampleRate / 10;
constexpr int kDiscardChunks = 2;          // drop PDM start-up transient (~200 ms)
static_assert(kChunkSamples == adpcm::kBlockSamples, "one mic chunk must encode to one ADPCM block");

// Storage
constexpr uint32_t kReserveBytes = 96 * 1024;       // never fill LittleFS past this
constexpr uint32_t kMinRecordingMs = 700;           // shorter recordings count as accidental
constexpr uint32_t kFlushIntervalMs = 2000;         // bound loss on power cut

// Local time for the on-screen clock (POSIX TZ). Uploads always carry UTC epoch times.
constexpr const char* kTimezone = "CET-1CEST,M3.5.0,M10.5.0/3";  // Europe/Stockholm

// Buttons
constexpr uint32_t kToggleLockoutMs = 600;          // ignore repeat presses after a toggle

// Upload (no automatic retries; B retries by hand)
constexpr uint32_t kWifiConnectTimeoutMs = 6000;    // give up and sleep if no Wi-Fi by then
constexpr uint32_t kHttpTimeoutMs = 20000;

// Deep sleep. Woken by A: record, upload once, then sleep shortly after. Manual start (power button,
// B, USB, reset): stay on until this long without recording, uploading or button presses.
constexpr uint32_t kSleepAfterRecordMs = 3000;
constexpr uint32_t kSleepAfterErrorMs = 8000;
constexpr uint32_t kManualIdleSleepMs = 20 * 1000;

}  // namespace cfg
