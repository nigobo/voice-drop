#pragma once
#include <Arduino.h>

// Background upload of queued recordings. Runs in its own task so buttons stay responsive.
// A file is deleted only after the server answers 2xx; anything else keeps it queued until the next kick().
// There are no automatic retries: without Wi-Fi the device just goes back to sleep.
namespace uploader {

enum class Wifi { Off, Connecting, Connected, Failed };

bool configured();
void begin();
void kick();                 // upload the queue now (after a recording, at manual start, or button B)
void pause();                // abort any transfer, turn Wi-Fi off, and wait until idle (before recording)
void resume();
bool busy();
bool idle();                 // nothing running and nothing requested; safe to sleep
bool takeFreshTime();        // true once after each NTP sync, so the caller can update the RTC
String status();             // short human-readable status for the display
Wifi wifiState();
int lastRssi();              // dBm of the last successful connection, 0 if none yet
int progress();              // percent of the file currently uploading, -1 when not uploading

}  // namespace uploader
