#include "store.h"

#include <LittleFS.h>
#include <Preferences.h>
#include <esp_mac.h>

#include <algorithm>
#include <vector>

#include "adpcm.h"
#include "config.h"

namespace store {
namespace {

constexpr const char* kDir = "/rec";

String g_deviceId;
Preferences g_prefs;
SemaphoreHandle_t g_lock;  // guards directory scans/renames between the main loop and upload task

struct Lock {
  Lock() { xSemaphoreTake(g_lock, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(g_lock); }
};

void put32(uint8_t* p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
void put16(uint8_t* p, uint16_t v) { p[0] = v; p[1] = v >> 8; }

String pathFor(const String& name, const char* ext) { return String(kDir) + "/" + name + ext; }

// A recording cut off by reset or power loss keeps everything up to its last flush.
void recoverPartial(const String& path) {
  String name = path.substring(path.lastIndexOf('/') + 1, path.lastIndexOf('.'));
  File f = LittleFS.open(path, "r");
  uint32_t data = f ? pcmBytes(f) : 0;
  f.close();
  if (data < cfg::kBytesPerSecond * cfg::kMinRecordingMs / 1000) {
    LittleFS.remove(path);
    Serial.printf("[store] dropped short interrupted recording %s (%u bytes)\n", name.c_str(), data);
    return;
  }
  LittleFS.rename(path, pathFor(name, ".ima"));
  Serial.printf("[store] recovered interrupted recording %s (%.1f s)\n", name.c_str(),
                data / float(cfg::kBytesPerSecond));
}

}  // namespace

bool begin() {
  g_lock = xSemaphoreCreateMutex();

  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  char buf[16];
  snprintf(buf, sizeof(buf), "vd-%02x%02x%02x", mac[3], mac[4], mac[5]);
  g_deviceId = buf;

  if (!LittleFS.begin(true)) {
    Serial.println("[store] LittleFS mount failed");
    return false;
  }
  if (!LittleFS.exists(kDir)) LittleFS.mkdir(kDir);

  g_prefs.begin("voicedrop", false);
  if (!g_prefs.isKey("epoch")) {
    // Random epoch so IDs stay unique even if NVS is erased and the sequence restarts.
    g_prefs.putUInt("epoch", esp_random() & 0xffff);
    g_prefs.putUInt("seq", 0);
  }

  std::vector<String> partials;
  File dir = LittleFS.open(kDir);
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    String name = f.name();
    if (name.endsWith(".part")) partials.push_back(String(kDir) + "/" + name);
  }
  dir.close();
  for (const String& p : partials) recoverPartial(p);

  Serial.printf("[store] device %s, LittleFS %u/%u bytes used, %d pending\n", g_deviceId.c_str(),
                LittleFS.usedBytes(), LittleFS.totalBytes(), pendingCount());
  return true;
}

const String& deviceId() { return g_deviceId; }

String newRecordingName(time_t recordedAt) {
  uint32_t seq = g_prefs.getUInt("seq", 0) + 1;
  g_prefs.putUInt("seq", seq);
  char buf[40];
  int n = snprintf(buf, sizeof(buf), "%04x-%06u", g_prefs.getUInt("epoch"), seq);
  if (recordedAt) snprintf(buf + n, sizeof(buf) - n, "@%lld", (long long)recordedAt);
  return buf;
}

bool clockValid() { return time(nullptr) > 1700000000; }  // after Nov 2023

uint32_t totalBytes() { return LittleFS.totalBytes(); }

uint32_t freeBytes() {
  uint32_t total = LittleFS.totalBytes(), used = LittleFS.usedBytes();
  return used < total ? total - used : 0;
}

int pendingCount(uint32_t* pcmBytes) {
  Lock lock;
  int n = 0;
  uint32_t bytes = 0;
  File dir = LittleFS.open(kDir);
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    if (String(f.name()).endsWith(".ima")) {
      n++;
      bytes += f.size();
    }
  }
  if (pcmBytes) *pcmBytes = bytes;
  return n;
}

bool oldestPending(String& path, String& recordingId) {
  Lock lock;
  String best;
  File dir = LittleFS.open(kDir);
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    String name = f.name();
    if (name.endsWith(".ima") && (best.isEmpty() || name < best)) best = name;
  }
  if (best.isEmpty()) return false;
  path = String(kDir) + "/" + best;
  recordingId = recordingIdFromPath(path);
  return true;
}

File createRecording(const String& name) { return LittleFS.open(pathFor(name, ".part"), "w"); }

bool finishRecording(File& f, const String& name, bool keep) {
  f.close();
  Lock lock;
  if (!keep) return LittleFS.remove(pathFor(name, ".part"));
  return LittleFS.rename(pathFor(name, ".part"), pathFor(name, ".ima"));
}

bool remove(const String& path) {
  Lock lock;
  return LittleFS.remove(path);
}

uint32_t pcmBytes(File& f) { return f.size() / adpcm::kBlockBytes * adpcm::kBlockSamples * 2; }

PcmReader::PcmReader(File& f)
    : f_(f),
      size_(pcmBytes(f)),
      left_(size_),
      block_(new uint8_t[adpcm::kBlockBytes]),
      pcm_(new int16_t[adpcm::kBlockSamples]),
      pos_(adpcm::kBlockSamples * 2) {}

PcmReader::~PcmReader() {
  delete[] block_;
  delete[] pcm_;
}

size_t PcmReader::read(uint8_t* dst, size_t len) {
  size_t n = 0;
  while (n < len && left_) {
    if (pos_ == adpcm::kBlockSamples * 2) {
      if (f_.read(block_, adpcm::kBlockBytes) != adpcm::kBlockBytes) break;
      adpcm::decodeBlock(block_, pcm_);
      pos_ = 0;
    }
    size_t k = std::min({len - n, adpcm::kBlockSamples * 2 - pos_, size_t(left_)});
    memcpy(dst + n, reinterpret_cast<uint8_t*>(pcm_) + pos_, k);
    pos_ += k;
    left_ -= k;
    n += k;
  }
  return n;
}

void wavHeader(uint8_t (&h)[kWavHeaderBytes], uint32_t dataBytes) {
  memcpy(h, "RIFF", 4);
  put32(h + 4, 36 + dataBytes);
  memcpy(h + 8, "WAVEfmt ", 8);
  put32(h + 16, 16);                         // fmt chunk size
  put16(h + 20, 1);                          // PCM
  put16(h + 22, 1);                          // mono
  put32(h + 24, cfg::kSampleRate);
  put32(h + 28, cfg::kBytesPerSecond);
  put16(h + 32, 2);                          // block align
  put16(h + 34, 16);                         // bits per sample
  memcpy(h + 36, "data", 4);
  put32(h + 40, dataBytes);
}

String recordingIdFromPath(const String& path) {
  int slash = path.lastIndexOf('/');
  int at = path.indexOf('@', slash);
  int end = at >= 0 ? at : path.lastIndexOf('.');
  return g_deviceId + "-" + path.substring(slash + 1, end);
}

time_t recordedAtFromPath(const String& path) {
  int at = path.lastIndexOf('@');
  return at >= 0 ? atoll(path.c_str() + at + 1) : 0;
}

}  // namespace store
