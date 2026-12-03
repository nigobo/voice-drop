// VoiceDrop — press A to start recording, press A again to stop. Recordings queue on LittleFS
// and upload in the background to UPLOAD_URL; B uploads on demand.
//
// Power: the device spends its time in deep sleep. Pressing A wakes it straight into recording; after
// the recording it tries Wi-Fi once and goes back to sleep. Any other start (power button, B, USB,
// reset) is "manual": it stays on for browsing/uploading until 20 s without activity.
#include <LittleFS.h>
#include <M5Unified.h>
#include <esp_sleep.h>

#include "config.h"
#include "recorder.h"
#include "store.h"
#include "ui.h"
#include "uploader.h"

enum class State { Idle, Recording, Error };
enum class Mode { Record, Manual };

static State g_state = State::Idle;
static Mode g_mode = Mode::Manual;
static uint32_t g_lastActivityMs = 0;
static bool g_waitReleaseA = false;  // A still held from the press that woke us
static Recorder g_rec;
static uint32_t g_lastToggleMs = 0;
static uint32_t g_lastDrawMs = 0;
static uint32_t g_freeBytes = 0;   // refreshed when idle; LittleFS usage queries are not cheap
static uint32_t g_pendingBytes = 0;
static int g_pending = 0;

static uint32_t freeAudioSeconds() {
  return g_freeBytes > cfg::kReserveBytes ? (g_freeBytes - cfg::kReserveBytes) / cfg::kStoredBytesPerSecond : 0;
}

static void refreshStorage() {
  g_freeBytes = store::freeBytes();
  g_pending = store::pendingCount(&g_pendingBytes);
}

static uint32_t sleepAfterMs();

static ui::Info makeInfo(uint32_t now) {
  ui::Info info;
  info.pending = g_pending;
  info.pendingSeconds = g_pendingBytes / cfg::kStoredBytesPerSecond;
  info.freeSeconds = freeAudioSeconds();
  info.capacitySeconds = (store::totalBytes() - cfg::kReserveBytes) / cfg::kStoredBytesPerSecond;
  info.status = uploader::status();
  info.wifi = uploader::wifiState();
  info.rssi = uploader::lastRssi();
  info.progress = uploader::progress();
  if (uploader::idle() && g_state != State::Recording) {
    uint32_t idleMs = now - g_lastActivityMs, after = sleepAfterMs();
    info.sleepInSeconds = idleMs < after ? (after - idleMs + 999) / 1000 : 0;
  }
  return info;
}

static void showError(const String& msg) {
  Serial.printf("[main] error: %s\n", msg.c_str());
  g_state = State::Error;
  ui::led(false);
  ui::showMessage("ERROR", msg, TFT_ORANGE, "Press A to continue");
}

static void startRecording() {
  refreshStorage();
  if (freeAudioSeconds() < 2) {
    showError("Storage full (" + String(g_pending) + " queued)");
    return;
  }
  uploader::pause();
  ui::beep(2600, 60);  // before the mic starts, so it never ends up in the recording
  uint32_t budget = g_freeBytes - cfg::kReserveBytes;
  if (!g_rec.start(store::newRecordingName(store::clockValid() ? time(nullptr) : 0), budget)) {
    uploader::resume();
    showError("Mic/storage start failed");
    return;
  }
  g_state = State::Recording;
  ui::led(true);
  g_lastDrawMs = 0;
  Serial.printf("[main] recording %lu ms after app start\n", millis());
}

static void stopRecording(const char* reason) {
  ui::showMessage("SAVING", "", TFT_YELLOW);
  bool keep = g_rec.dataBytes() >= cfg::kStoredBytesPerSecond * cfg::kMinRecordingMs / 1000;
  bool failed = g_rec.failed();
  bool saved = g_rec.stop(keep);
  ui::led(false);
  Serial.printf("[main] stopped (%s)\n", reason);
  ui::beep(1800, 50);
  if (saved) {
    delay(40);
    ui::beep(1800, 50);
  }
  uploader::resume();
  uploader::kick();
  refreshStorage();
  g_state = State::Idle;
  g_lastDrawMs = 0;
  g_lastActivityMs = millis();
  if (failed) showError("Write failed, partial kept");
}

static void goToSleep() {
  Serial.printf("[main] deep sleep (%s mode, %d queued)\n", g_mode == Mode::Record ? "record" : "manual", g_pending);
  uploader::pause();
  // Sleeping with a button held would wake us straight back up.
  while (M5.BtnA.isPressed() || M5.BtnB.isPressed()) {
    delay(10);
    M5.update();
  }
  ui::sleep();
  Serial.flush();
  esp_sleep_enable_ext0_wakeup(GPIO_NUM_37, 0);                         // A: wake and record
  esp_sleep_enable_ext1_wakeup(1ULL << GPIO_NUM_39, ESP_EXT1_WAKEUP_ALL_LOW);  // B: wake in manual mode
  esp_deep_sleep_start();
}

static uint32_t sleepAfterMs() {
  return g_mode == Mode::Manual ? cfg::kManualIdleSleepMs
         : g_state == State::Error ? cfg::kSleepAfterErrorMs
                                   : cfg::kSleepAfterRecordMs;
}

static void checkSleep(uint32_t now) {
  if (!uploader::idle()) {
    g_lastActivityMs = now;  // stay up while uploading; the countdown starts when it finishes
    return;
  }
  if (now - g_lastActivityMs >= sleepAfterMs()) goToSleep();
}

static void toggle(const char* source) {
  uint32_t now = millis();
  if (now - g_lastToggleMs < cfg::kToggleLockoutMs) return;
  g_lastToggleMs = now;
  if (g_state == State::Recording) stopRecording(source);
  else if (g_state == State::Idle) startRecording();
  else {
    g_state = State::Idle;  // acknowledge error
    g_lastDrawMs = 0;
  }
}

// ---- Serial commands (development aid) ----
// rec | ls | df | up | sleep | get <name> | rm <name> | format
// Sends a stored recording as a WAV file: "BEGIN <name> <size>\n", raw bytes, "\nEND\n".
static void sendFile(const String& name) {
  File f = LittleFS.open("/rec/" + name, "r");
  if (!f) {
    Serial.println("ERR not found");
    return;
  }
  store::PcmReader pcm(f);
  uint8_t header[store::kWavHeaderBytes];
  store::wavHeader(header, pcm.size());
  Serial.printf("BEGIN %s %u\n", name.c_str(), sizeof(header) + pcm.size());
  Serial.write(header, sizeof(header));
  uint8_t buf[512];
  while (size_t n = pcm.read(buf, sizeof(buf))) Serial.write(buf, n);
  Serial.println("\nEND");
}

static void handleCommand(String cmd) {
  cmd.trim();
  g_mode = Mode::Manual;  // someone is at the serial console; don't sleep under them
  g_lastActivityMs = millis();
  if (cmd == "rec") {
    toggle("serial");
  } else if (cmd == "ls") {
    File dir = LittleFS.open("/rec");
    for (File f = dir.openNextFile(); f; f = dir.openNextFile()) Serial.printf("%s %u\n", f.name(), f.size());
    Serial.println("OK");
  } else if (cmd == "df") {
    refreshStorage();
    Serial.printf("total %u free %u (%u s of audio) pending %d\n", store::totalBytes(), g_freeBytes,
                  freeAudioSeconds(), g_pending);
  } else if (cmd == "up") {
    uploader::kick();
  } else if (cmd == "sleep") {
    goToSleep();
  } else if (g_state != State::Idle) {
    Serial.println("ERR busy");
  } else if (cmd.startsWith("get ")) {
    uploader::pause();
    sendFile(cmd.substring(4));
    uploader::resume();
  } else if (cmd.startsWith("rm ")) {
    Serial.println(store::remove("/rec/" + cmd.substring(3)) ? "OK" : "ERR");
  } else if (cmd == "format") {
    uploader::pause();
    Serial.println(LittleFS.format() && LittleFS.mkdir("/rec") ? "OK" : "ERR");
    uploader::resume();
    refreshStorage();
  } else if (cmd.length()) {
    Serial.println("ERR commands: rec ls df up sleep get rm format");
  }
}

static void pollSerial() {
  static String line;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      if (line.length()) handleCommand(line);
      line = "";
    } else if (line.length() < 64) {
      line += c;
    }
  }
}

void setup() {
  auto m5cfg = M5.config();
  m5cfg.serial_baudrate = 115200;
  M5.begin(m5cfg);
  ui::begin();
  if (M5.Rtc.isEnabled()) M5.Rtc.setSystemTimeFromRtc();  // RTC holds UTC, set via NTP on upload
  setenv("TZ", cfg::kTimezone, 1);                         // display only; uploads use UTC epoch time
  tzset();
  Serial.printf("\n[main] VoiceDrop on board %d, clock %s, free heap %u\n", (int)M5.getBoard(),
                store::clockValid() ? "set" : "NOT set (syncs on first Wi-Fi upload)", ESP.getFreeHeap());

  if (!store::begin()) {
    showError("Filesystem mount failed");
    return;
  }
  refreshStorage();
  uploader::begin();

  g_lastActivityMs = millis();
  if (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_EXT0) {
    g_mode = Mode::Record;
    g_waitReleaseA = true;
    g_lastToggleMs = millis();
    startRecording();
  } else {
    g_mode = Mode::Manual;
    uploader::kick();
  }
}

void loop() {
  M5.update();
  pollSerial();

  if (g_waitReleaseA && !M5.BtnA.isPressed()) g_waitReleaseA = false;
  if (M5.BtnA.wasPressed() && !g_waitReleaseA) toggle("button");
  if (M5.BtnB.wasPressed() && g_state == State::Idle) {
    g_mode = Mode::Manual;  // B means "I want to look at / upload the queue": stay awake
    g_lastActivityMs = millis();
    uploader::kick();
  }
  if (uploader::takeFreshTime() && M5.Rtc.isEnabled()) {
    // Written here rather than in the upload task: the RTC shares the I2C bus with the PMIC.
    time_t t = time(nullptr);
    M5.Rtc.setDateTime(gmtime(&t));
  }

  uint32_t now = millis();
  switch (g_state) {
    case State::Recording:
      g_rec.pump();
      if (g_rec.failed()) stopRecording("write failed");
      else if (g_rec.full()) stopRecording("storage full");
      else if (now - g_lastDrawMs >= 200) {
        g_lastDrawMs = now;
        ui::showRecording(makeInfo(now), g_rec.elapsedMs(), g_rec.remainingSeconds(), g_rec.level());
      }
      break;
    case State::Idle:
      // Animate while Wi-Fi/upload is active, otherwise a calm 1 Hz refresh for the clock and countdown.
      if (!g_lastDrawMs || now - g_lastDrawMs >= (uploader::idle() ? 1000u : 100u)) {
        g_lastDrawMs = now;
        static uint32_t lastScanMs = 0;
        if (uploader::idle() && now - lastScanMs >= 1000) {
          lastScanMs = now;
          refreshStorage();
        }
        ui::showIdle(makeInfo(now));
      }
      checkSleep(now);
      break;
    case State::Error:
      checkSleep(now);
      break;
  }
  delay(g_state == State::Recording ? 1 : 10);
}
