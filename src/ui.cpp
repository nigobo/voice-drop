#include "ui.h"

#include <M5Unified.h>
#include <esp_sleep.h>
#include <time.h>

namespace ui {
namespace {

using uploader::Wifi;

M5Canvas g_canvas(&M5.Display);
auto& c = g_canvas;
constexpr int W = 135, H = 240, CX = W / 2;

// Palette (RGB565)
constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) { return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3); }
constexpr uint16_t kBg = rgb(10, 12, 18);
constexpr uint16_t kCard = rgb(28, 32, 42);
constexpr uint16_t kTrack = rgb(48, 54, 66);
constexpr uint16_t kText = rgb(240, 242, 246);
constexpr uint16_t kDim = rgb(128, 136, 150);
constexpr uint16_t kTeal = rgb(0, 205, 170);
constexpr uint16_t kRed = rgb(245, 64, 64);
constexpr uint16_t kRedDark = rgb(70, 16, 20);
constexpr uint16_t kAmber = rgb(255, 178, 36);
constexpr uint16_t kBlue = rgb(80, 160, 255);

// Rolling level history for the recording waveform.
constexpr int kBars = 30;
uint8_t g_levels[kBars];
int g_levelHead = 0;

// Battery reads go over I2C; cache them.
int g_battery = -1;
bool g_charging = false;
uint32_t g_batteryReadMs = 0;

uint32_t frame() { return millis() / 250; }

void readBattery() {
  if (g_battery >= 0 && millis() - g_batteryReadMs < 5000) return;
  g_batteryReadMs = millis();
  g_battery = M5.Power.getBatteryLevel();
  g_charging = M5.Power.isCharging() == m5::Power_Class::is_charging;
}

void text(const String& s, int x, int y, uint16_t color, const lgfx::IFont* font, textdatum_t datum = top_left) {
  c.setFont(font);
  c.setTextColor(color);
  c.setTextDatum(datum);
  c.drawString(s, x, y);
}

String mmss(uint32_t seconds) {
  char b[8];
  snprintf(b, sizeof(b), "%u:%02u", seconds / 60, seconds % 60);
  return b;
}

// ---- Icons ----

void wifiIcon(int x, int y, Wifi state, int rssi) {
  int strength = rssi == 0 ? 0 : rssi > -55 ? 4 : rssi > -65 ? 3 : rssi > -75 ? 2 : 1;
  int lit = state == Wifi::Connecting ? int(frame() % 5) : strength;
  uint16_t on = state == Wifi::Connected ? kBlue : state == Wifi::Connecting ? kAmber : kDim;
  for (int i = 0; i < 4; i++) {
    int h = 3 + i * 3;
    c.fillRect(x + i * 4, y + 12 - h, 3, h, i < lit ? on : kTrack);
  }
  if (state == Wifi::Failed) {
    c.drawLine(x + 9, y, x + 15, y + 6, kRed);
    c.drawLine(x + 15, y, x + 9, y + 6, kRed);
  }
}

void batteryIcon(int x, int y) {
  readBattery();
  int level = constrain(g_battery, 0, 100);
  uint16_t color = g_charging ? kTeal : level > 40 ? kText : level > 15 ? kAmber : kRed;
  c.drawRoundRect(x, y, 20, 11, 2, kDim);
  c.fillRect(x + 20, y + 3, 2, 5, kDim);
  c.fillRect(x + 2, y + 2, 16 * level / 100, 7, color);
  if (g_charging) {  // lightning bolt cut out of the fill
    c.fillTriangle(x + 11, y + 1, x + 6, y + 6, x + 10, y + 6, kBg);
    c.fillTriangle(x + 9, y + 10, x + 14, y + 5, x + 10, y + 5, kBg);
  }
}

void micGlyph(int x, int y, uint16_t color) {
  c.fillRoundRect(x - 6, y - 16, 12, 20, 6, color);
  c.fillArc(x, y - 3, 11, 10, 0, 180, color);
  c.fillRect(x - 1, y + 8, 3, 6, color);
  c.fillRoundRect(x - 7, y + 13, 15, 3, 1, color);
}

void statusBar(const Info& info, bool recording) {
  if (recording) {
    if (frame() % 4 < 3) c.fillCircle(8, 10, 4, kRed);
    text("REC", 16, 3, kRed, &fonts::Font2);
  } else {
    time_t now = time(nullptr);
    if (now > 1700000000) {
      char b[6];
      strftime(b, sizeof(b), "%H:%M", localtime(&now));
      text(b, 4, 3, kText, &fonts::Font2);
    } else {
      text("--:--", 4, 3, kDim, &fonts::Font2);
    }
  }
  wifiIcon(W - 46, 4, info.wifi, info.rssi);
  batteryIcon(W - 25, 5);
  c.drawFastHLine(0, 21, W, kCard);
}

void progressBar(int x, int y, int w, int h, int pct, uint16_t color) {
  c.fillRoundRect(x, y, w, h, h / 2, kTrack);
  int fill = w * constrain(pct, 0, 100) / 100;
  if (fill > 0) c.fillRoundRect(x, y, max(fill, h), h, h / 2, color);
}

void footer(const String& left, const String& right) {
  text(left, 6, H - 11, kDim, &fonts::Font0);
  text(right, W - 6, H - 11, kDim, &fonts::Font0, top_right);
}

}  // namespace

void begin() {
  M5.Display.setRotation(0);  // portrait, button A below the screen
  M5.Display.setBrightness(110);
  c.setColorDepth(16);
  if (!c.createSprite(W, H)) {
    c.setColorDepth(8);  // fall back to RGB332 if the heap is tight
    c.createSprite(W, H);
  }
#ifdef VD_LED_PIN
  gpio_hold_dis(gpio_num_t(VD_LED_PIN));
  pinMode(VD_LED_PIN, OUTPUT);
  led(false);
#endif
}

void sleep() {
#ifdef VD_LED_PIN
  // The LED sinks into G10 (active low). G10 is a flash-interface pad powered from VDD_SDIO, which deep sleep
  // normally switches off; the unpowered pad then leaks enough current for the LED to glow faintly. Keep
  // VDD_SDIO on so the held-high level actually holds.
  led(false);
  gpio_hold_en(gpio_num_t(VD_LED_PIN));
  gpio_deep_sleep_hold_en();
  esp_sleep_pd_config(ESP_PD_DOMAIN_VDDSDIO, ESP_PD_OPTION_ON);
#endif
  M5.Display.setBrightness(0);
  M5.Display.sleep();
}

void led(bool on) {
#ifdef VD_LED_PIN
  digitalWrite(VD_LED_PIN, (on ^ VD_LED_ACTIVE_LOW) ? HIGH : LOW);
#endif
}

void beep(uint16_t freqHz, uint32_t ms) {
  if (!M5.Speaker.begin()) return;
  M5.Speaker.setVolume(160);
  M5.Speaker.tone(freqHz, ms);
  while (M5.Speaker.isPlaying()) delay(1);
  M5.Speaker.end();
}

void showIdle(const Info& info) {
  c.fillScreen(kBg);
  statusBar(info, false);

  // Hero ring: ready / waiting / connecting / upload progress.
  const int cy = 72, r = 38;
  uint16_t accent = kTeal;
  const char* headline = "READY";
  c.fillArc(CX, cy, r, r - 5, 0, 360, kTrack);
  if (info.progress >= 0) {
    accent = kAmber;
    headline = "SENDING";
    c.fillArc(CX, cy, r, r - 5, 270, 270 + 360 * info.progress / 100, kAmber);
    text(String(info.progress) + "%", CX, cy, kText, &fonts::FreeSansBold12pt7b, middle_center);
  } else if (info.wifi == Wifi::Connecting) {
    accent = kAmber;
    headline = "WI-FI...";
    int a = (millis() * 3 / 4) % 360;
    c.fillArc(CX, cy, r, r - 5, a, a + 80, kAmber);
    micGlyph(CX, cy, kDim);
  } else {
    if (info.pending) {
      accent = kAmber;
      headline = "WAITING";
    }
    c.fillArc(CX, cy, r, r - 5, 0, 360, accent);
    micGlyph(CX, cy, kText);
  }
  text(headline, CX, cy + r + 7, accent, &fonts::FreeSansBold9pt7b, top_center);
  text(info.status, CX, cy + r + 27, kDim, &fonts::Font0, top_center);

  // Queue card
  const int qy = 152;
  c.fillRoundRect(4, qy, W - 8, 34, 6, kCard);
  text("QUEUE", 10, qy + 5, kDim, &fonts::Font0);
  text(String(info.pending), 10, qy + 15, info.pending ? kAmber : kText, &fonts::Font2);
  text(info.pending ? mmss(info.pendingSeconds) + " audio" : "all sent", W - 10, qy + 19, kDim, &fonts::Font0,
       top_right);

  // Storage card
  const int sy = 190;
  c.fillRoundRect(4, sy, W - 8, 34, 6, kCard);
  text("STORAGE", 10, sy + 5, kDim, &fonts::Font0);
  text(mmss(info.freeSeconds) + " free", W - 10, sy + 5, kText, &fonts::Font0, top_right);
  int usedPct = 100 - int(info.freeSeconds * 100 / max<uint32_t>(info.capacitySeconds, 1));
  uint16_t color = info.freeSeconds < 10 ? kRed : info.freeSeconds < 20 ? kAmber : kTeal;
  progressBar(10, sy + 19, W - 20, 8, usedPct, color);

  footer("A rec  B send", info.sleepInSeconds >= 0 ? "zz " + mmss(info.sleepInSeconds) : "");
  c.pushSprite(0, 0);
}

void showRecording(const Info& info, uint32_t elapsedMs, uint32_t remainingSeconds, int level) {
  g_levels[g_levelHead] = constrain(level, 0, 100);
  g_levelHead = (g_levelHead + 1) % kBars;

  c.fillScreen(kBg);
  statusBar(info, true);

  text(mmss(elapsedMs / 1000), CX, 32, kText, &fonts::FreeSansBold18pt7b, top_center);

  // Waveform, newest on the right, mirrored around the centre line. sqrt scale so quiet speech still shows.
  const int wy = 118, maxH = 38;
  c.fillRoundRect(4, wy - maxH - 6, W - 8, maxH * 2 + 12, 6, kRedDark);
  for (int i = 0; i < kBars; i++) {
    int v = g_levels[(g_levelHead + i) % kBars];
    int h = constrain(int(sqrtf(v / 100.0f) * maxH * 1.6f), 1, maxH);
    c.fillRect(8 + i * 4, wy - h, 3, h * 2, i == kBars - 1 ? kText : kRed);
  }

  // Remaining recording time
  const int ry = 176;
  c.fillRoundRect(4, ry, W - 8, 34, 6, kCard);
  text("LEFT", 10, ry + 5, kDim, &fonts::Font0);
  text(mmss(remainingSeconds), W - 10, ry + 5, remainingSeconds < 10 ? kRed : kText, &fonts::Font0, top_right);
  progressBar(10, ry + 19, W - 20, 8, remainingSeconds * 100 / max<uint32_t>(info.capacitySeconds, 1), kRed);

  footer("A stop", "");
  c.pushSprite(0, 0);
}

void showMessage(const char* title, const String& detail, uint16_t color, const char* footerText) {
  c.fillScreen(kBg);
  c.fillCircle(CX, 92, 30, kCard);
  c.fillCircle(CX, 92, 11, color);
  text(title, CX, 136, color, &fonts::FreeSansBold9pt7b, top_center);
  text(detail, CX, 160, kText, &fonts::Font0, top_center);
  footer(footerText, "");
  c.pushSprite(0, 0);
}

}  // namespace ui
