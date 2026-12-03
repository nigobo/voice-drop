#pragma once
#include <Arduino.h>

#include "uploader.h"

// Hardware-specific feedback: display, LED and buzzer. Keep everything board-dependent in here.
// Portrait 135x240 layout, drawn into an off-screen sprite to avoid flicker.
namespace ui {

struct Info {
  int pending = 0;                  // recordings waiting for upload
  uint32_t pendingSeconds = 0;      // their total audio length
  uint32_t freeSeconds = 0;         // recording time left in flash
  uint32_t capacitySeconds = 1;     // recording time when the flash is empty
  String status;                    // uploader status line
  uploader::Wifi wifi = uploader::Wifi::Off;
  int rssi = 0;
  int progress = -1;                // upload percent, -1 when not uploading
  int sleepInSeconds = -1;          // countdown shown in the footer, -1 to hide
};

void begin();
void sleep();                              // display off, LED held off through deep sleep
void led(bool on);
void beep(uint16_t freqHz, uint32_t ms);   // blocks until done; never call while the mic runs

void showIdle(const Info& info);
void showRecording(const Info& info, uint32_t elapsedMs, uint32_t remainingSeconds, int level);
void showMessage(const char* title, const String& detail, uint16_t color, const char* footer = "");

}  // namespace ui
