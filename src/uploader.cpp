#include "uploader.h"

#include <HTTPClient.h>
#include <LittleFS.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <time.h>

#include <string>

#include "config.h"
#include "store.h"

namespace uploader {
namespace {

TaskHandle_t g_task;
volatile bool g_paused = false;
volatile bool g_abort = false;
volatile bool g_busy = false;
volatile bool g_timeSynced = false;
volatile bool g_timeFresh = false;  // NTP result not yet written to the RTC
volatile bool g_requested = false;  // kicked but not yet picked up by the task
volatile Wifi g_wifi = Wifi::Off;
volatile int g_rssi = 0;
volatile int g_progress = -1;
String g_status = "idle";
portMUX_TYPE g_statusMux = portMUX_INITIALIZER_UNLOCKED;

void setStatus(const String& s) {
  portENTER_CRITICAL(&g_statusMux);
  g_status = s;
  portEXIT_CRITICAL(&g_statusMux);
  Serial.printf("[up] %s\n", s.c_str());
}

// multipart/form-data body: text fields, then the "audio" file part (generated WAV header + stored PCM),
// then the closing boundary. Streams from flash, so the recording is never held in RAM. Reports end-of-stream
// as soon as an abort is requested, which makes HTTPClient::sendRequest stop and fail the request.
class MultipartBody : public Stream {
 public:
  static constexpr const char* kBoundary = "----VoiceDropBoundary7MA4YWxkTrZu0gW";

  MultipartBody(File& f, const String& recordingId, time_t recordedAt) : pcm_(f) {
    auto field = [&](const char* name, const String& value) {
      head_ += std::string("--") + kBoundary + "\r\nContent-Disposition: form-data; name=\"" + name + "\"\r\n\r\n" +
               value.c_str() + "\r\n";
    };
    field("client", UPLOAD_CLIENT);
    field("deviceId", store::deviceId());
    field("recordingId", recordingId);
    if (recordedAt) field("recordedAt", String(uint64_t(recordedAt) * 1000));  // ms since epoch, like Ring
    head_ += std::string("--") + kBoundary + "\r\nContent-Disposition: form-data; name=\"audio\"; filename=\"" +
             recordingId.c_str() + ".wav\"\r\nContent-Type: audio/wav\r\n\r\n";
    uint8_t wav[store::kWavHeaderBytes];
    store::wavHeader(wav, pcm_.size());
    head_.append(reinterpret_cast<char*>(wav), sizeof(wav));
    tail_ = std::string("\r\n--") + kBoundary + "--\r\n";
  }
  static String contentType() { return String("multipart/form-data; boundary=") + kBoundary; }
  size_t size() const { return head_.size() + pcm_.size() + tail_.size(); }

  int available() override {
    if (g_abort) return -1;
    size_t n = size() - sent_;
    return n > INT_MAX ? INT_MAX : n;
  }
  size_t readBytes(char* buf, size_t len) override {
    if (g_abort) return 0;
    size_t n = readBody(buf, len);
    sent_ += n;
    g_progress = sent_ * 100 / size();
    return n;
  }
  int read() override {
    char c;
    return readBytes(&c, 1) == 1 ? uint8_t(c) : -1;
  }
  int peek() override { return -1; }
  size_t write(uint8_t) override { return 0; }

 private:
  size_t readBody(char* buf, size_t len) {
    size_t n = copy(head_, headPos_, buf, len);
    if (n < len && !pcm_.done()) {
      size_t r = pcm_.read(reinterpret_cast<uint8_t*>(buf) + n, len - n);
      n += r;
      if (!pcm_.done() && !r) return n;  // read error: HTTPClient sees a short body and fails
    }
    if (pcm_.done()) n += copy(tail_, tailPos_, buf + n, len - n);
    return n;
  }
  static size_t copy(const std::string& src, size_t& pos, char* dst, size_t len) {
    size_t n = min(len, src.size() - pos);
    memcpy(dst, src.data() + pos, n);
    pos += n;
    return n;
  }

  store::PcmReader pcm_;
  std::string head_, tail_;
  size_t headPos_ = 0, tailPos_ = 0;
  size_t sent_ = 0;
};

bool connectWifi() {
  if (WiFi.status() == WL_CONNECTED) return true;
  g_wifi = Wifi::Connecting;
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  uint32_t t = millis();
  while (WiFi.status() != WL_CONNECTED) {
    if (g_abort || millis() - t > cfg::kWifiConnectTimeoutMs) {
      g_wifi = g_abort ? Wifi::Off : Wifi::Failed;
      return false;
    }
    delay(100);
  }
  g_wifi = Wifi::Connected;
  g_rssi = WiFi.RSSI();
  Serial.printf("[up] wifi connected, rssi %d\n", g_rssi);
  return true;
}

// Sets the system clock from NTP; the main loop copies it into the battery-backed RTC.
void syncTime() {
  static uint32_t lastSyncMs = 0;
  if (g_timeSynced && millis() - lastSyncMs < 24 * 3600 * 1000UL) return;
  configTzTime(cfg::kTimezone, "pool.ntp.org", "time.google.com");
  struct tm tm;
  if (getLocalTime(&tm, 5000) && store::clockValid()) {
    lastSyncMs = millis();
    g_timeSynced = true;
    g_timeFresh = true;
    Serial.printf("[up] time synced: %04d-%02d-%02d %02d:%02d:%02d local\n", tm.tm_year + 1900, tm.tm_mon + 1,
                  tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
  } else {
    Serial.println("[up] NTP sync failed");
  }
}

void wifiOff() {
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  if (g_wifi != Wifi::Failed) g_wifi = Wifi::Off;  // keep a failure visible until the next attempt
}

// Returns true when the server acknowledged the file.
bool uploadOne(const String& path, const String& recordingId) {
  File f = LittleFS.open(path, "r");
  if (!f) return false;
  MultipartBody body(f, recordingId, store::recordedAtFromPath(path));
  size_t size = body.size();

  WiFiClient plain;
  WiFiClientSecure secure;
  bool https = String(UPLOAD_URL).startsWith("https://");
  if (https) {
    if (strlen(UPLOAD_CA_CERT)) secure.setCACert(UPLOAD_CA_CERT);
    else secure.setInsecure();
  }

  HTTPClient http;
  http.setTimeout(cfg::kHttpTimeoutMs);
  http.setConnectTimeout(5000);
  if (!http.begin(https ? static_cast<WiFiClient&>(secure) : plain, UPLOAD_URL)) return false;
  http.addHeader("Content-Type", MultipartBody::contentType());
  http.addHeader("X-Client", UPLOAD_CLIENT);
  http.addHeader("X-Device-ID", store::deviceId());
  http.addHeader("X-Recording-ID", recordingId);
  if (strlen(UPLOAD_TOKEN)) http.addHeader("Authorization", String("Bearer ") + UPLOAD_TOKEN);

  uint32_t t = millis();
  g_progress = 0;
  int code = http.sendRequest("POST", &body, size);
  g_progress = -1;
  http.end();
  f.close();

  bool ok = code >= 200 && code < 300 && !g_abort;
  Serial.printf("[up] POST %s (%u bytes) -> %d %s, %u ms\n", recordingId.c_str(), size, code,
                code < 0 ? HTTPClient::errorToString(code).c_str() : "", millis() - t);
  return ok;
}

// Uploads the whole queue, oldest first. Returns false on the first failure.
bool drainQueue() {
  String path, id;
  if (!store::oldestPending(path, id)) return true;
  setStatus("wifi...");
  if (!connectWifi()) {
    setStatus(g_abort ? "paused" : "no wifi");
    return g_abort;
  }
  syncTime();
  while (!g_abort && store::oldestPending(path, id)) {
    setStatus("sending #" + String(id.substring(id.lastIndexOf('-') + 1).toInt()));
    if (!uploadOne(path, id)) {
      if (!g_abort) setStatus("send failed");
      return g_abort;
    }
    store::remove(path);
  }
  setStatus(g_abort ? "paused" : "all sent");
  return true;
}

// No timed retries: uploads run only when kicked (after a recording, at manual start, or on button B).
void task(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    // Mark busy before checking the pause flag so pause() can never miss a starting upload.
    g_busy = true;
    g_requested = false;
    if (!g_paused && store::pendingCount() > 0) {
      drainQueue();
      wifiOff();
    }
    g_busy = false;
  }
}

}  // namespace

bool configured() { return strlen(WIFI_SSID) > 0 && strlen(UPLOAD_URL) > 0; }

void begin() {
  if (!configured()) {
    g_status = "upload not configured";
    Serial.println("[up] WIFI_SSID/UPLOAD_URL not set; recordings stay on device");
    return;
  }
  // Wi-Fi and TLS want a roomy stack.
  xTaskCreatePinnedToCore(task, "uploader", 8192, nullptr, 1, &g_task, 0);
}

void kick() {
  if (!g_task) return;
  g_requested = true;
  xTaskNotifyGive(g_task);
}

void pause() {
  g_paused = true;
  g_abort = true;
  while (g_busy) delay(5);
  g_abort = false;
}

void resume() { g_paused = false; }

bool busy() { return g_busy; }

bool idle() { return !g_busy && !g_requested; }

Wifi wifiState() { return g_wifi; }
int lastRssi() { return g_rssi; }
int progress() { return g_progress; }

bool takeFreshTime() {
  bool fresh = g_timeFresh;
  g_timeFresh = false;
  return fresh;
}

String status() {
  portENTER_CRITICAL(&g_statusMux);
  String s = g_status;
  portEXIT_CRITICAL(&g_statusMux);
  return s;
}

}  // namespace uploader
