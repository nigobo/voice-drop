# VoiceDrop

Screenless-friendly voice capture on an ESP32. Press **A** to start recording and press **A** again to stop. Recordings queue in flash and upload in the background to an HTTP endpoint (later the Node-RED + Faster Whisper pipeline on Neji).

## Hardware

| | |
|---|---|
| Device | M5StickC Plus (M5Unified reports board 4 = `board_M5StickCPlus`) |
| SoC | ESP32-PICO-D4 rev 1.0, 4 MB embedded flash, no PSRAM |
| USB | FTDI FT232 (`/dev/cu.usbserial-5D5ADA3548`), unreliable above 115200 baud for flashing |
| Mic | SPM1423 PDM, CLK G0 / DATA G34 (via M5Unified) |
| Feedback | 135×240 display, red LED G10 (active low), buzzer G2 (shares I2S with the mic) |

## Setup

PlatformIO Core **≥ 6.1.19** is required by the pinned pioarduino platform (Arduino core 3.3.8 / IDF 5.5). The `pio` on `PATH` (pipx, 6.1.18) is too old, so use the VS Code extension's copy:

```sh
alias pio=~/.platformio/penv/bin/pio          # or: pipx upgrade platformio
cp include/secrets.example.h include/secrets.h  # fill in Wi-Fi + endpoint; git-ignored
pio run -e m5stickc-plus                        # build
pio run -e m5stickc-plus -t upload              # flash (~100 s at 115200)
pio device monitor                              # logs
```

If `secrets.h` has an empty `WIFI_SSID` or `UPLOAD_URL`, uploading is disabled and recordings stay on the device.

## Using it

The device sleeps (deep sleep) between uses.

- **A while asleep:** wakes and **starts recording immediately**. Press **A** again to stop. It then tries Wi-Fi for up to 6 s and uploads the queue if it connects. A few seconds later it goes back to sleep, whether or not the upload worked. There are no background retries.
- **Manual start** (power button, **B** while asleep, USB or reset): stays on and shows the queued count, free time, upload status and battery. It tries one upload at start. **B** uploads on demand. It sleeps after 20 s with no recording, upload or button press. Hold the power button for 6 s to switch it off.
- Pressing **B** after a recording switches to manual mode, so it stays awake.
- Feedback: a short beep, then a red screen and the LED while recording. One beep on stop if discarded (< 0.7 s), two if saved. Presses within 600 ms of a toggle are ignored.
- Any serial command also switches to manual mode, so the device won't sleep while you're working on it.

### Screen (portrait)

- **Idle:** the status bar shows the local time, Wi-Fi signal and battery. Signal bars are blue while connected, grey for the last known signal, animated amber while connecting, with a red ✕ after a failed attempt. The battery shows a bolt when charging. Below that:
  - A ring: teal for ready, amber when recordings are waiting, spinning while connecting, and an upload percentage while sending.
  - A queue card: how many recordings are waiting and how much audio that is.
  - A storage card: free recording time and a usage bar.
  - A footer with the button hints and a sleep countdown.
- **Recording:** a blinking REC indicator, a large timer, a scrolling live level waveform, and the remaining recording time with a bar.

## Serial tools

Opening the port resets the StickC on macOS, so the helper waits for boot each time.

```sh
PY=~/.platformio/penv/bin/python   # has pyserial
$PY tools/vd.py run rec 10 rec 2   # record 10 s without touching the button
$PY tools/vd.py cmd df             # storage / queue
$PY tools/vd.py cmd ls
$PY tools/vd.py pull               # download all queued recordings to ./recordings/*.wav
$PY tools/vd.py cmd format 3       # wipe all recordings
```

Firmware serial commands: `rec`, `ls`, `df`, `up`, `sleep`, `get <file>`, `rm <file>`, `format`.

## Local upload test

To keep test recordings out of the real pipeline, build with a test URL. It overrides `UPLOAD_URL` from `secrets.h`:

```sh
PLATFORMIO_BUILD_FLAGS='-DVD_TEST_URL=\"http://<mac-ip>:8787/audio/inbox\"' pio run -e m5stickc-plus -t upload
```

```sh
python3 tools/receiver.py --port 8787 --token "<UPLOAD_TOKEN from secrets.h>"
```

Point `UPLOAD_URL` at `http://<mac-ip>:8787/audio/inbox`. macOS may ask to allow incoming connections for Python. Files land in `./inbox/<recording-id>.wav`.

## Upload contract

`POST <UPLOAD_URL>` as `multipart/form-data`, matching the Node-RED `/voice-in` flow (same shape as the Ring webhook):

| Part / header | Value |
|---|---|
| `audio` file part | `<recordingId>.wav`, `audio/wav`, 16 kHz 16-bit mono |
| `client` field and `X-Client` header | `UPLOAD_CLIENT` (default `voicedrop`) |
| `recordedAt` field | recording **start**, ms since epoch (UTC). Omitted if the clock had never been set. |
| `deviceId` field and `X-Device-ID` | `vd-96fe78`, from the last 3 MAC bytes |
| `recordingId` field and `X-Recording-ID` | `vd-96fe78-<epoch>-<seq>`, never reused (NVS counter plus a random epoch) |
| `Authorization` | `Bearer <UPLOAD_TOKEN>`, only if set |

Any **2xx** means acknowledged, and the device deletes its copy. Anything else keeps the file until the next upload attempt. The server does not deduplicate yet, so a lost acknowledgement would produce a second copy; we're leaving that for now and will see if it happens.

**Clock:** the BM8563 RTC holds UTC. It's synced from NTP on every Wi-Fi connection, and the system clock is set from it at boot.

## Storage design

- Partition table (`partitions.csv`): 1.5 MiB app, no OTA, and a **2.375 MiB LittleFS** partition giving about **4 min 55 s** of audio after a 96 KB reserve.
- Audio is stored as **IMA ADPCM** (4 bits per sample, 8 040 bytes/s, 3.98× smaller than PCM). It's written in self-contained 100 ms blocks of 804 bytes, each starting with the coder state, so a truncated file still decodes up to its last complete block. Files are `/rec/<name>.part` while recording and are renamed to `.ima` when done.
- **Uploads and serial `get` expand the audio back to 16 kHz 16-bit PCM WAV** on the fly, so the server sees no difference. The 44-byte WAV header is generated when sending. On LittleFS, rewriting a header at offset 0 makes LittleFS rewrite the whole file (copy-on-write), which failed on a full filesystem during testing.
- Quality check on four real Swedish voice notes through Faster Whisper `small`: three transcripts identical to PCM, one word different ("USB" vs "ESB"). SNR was 21–29 dB.
- The file is flushed every 2 s. After a power cut or reset, the `.part` file is recovered on boot, losing at most about 2 s.
- Recording stops itself when the space budget (free space minus reserve, measured at start) is used up.

## Code layout

| File | Role |
|---|---|
| `src/main.cpp` | State machine (Idle/Recording/Error), wake modes and deep sleep, buttons, serial commands |
| `src/recorder.*` | Mic → file streaming with three 100 ms buffers over M5Unified's two-slot mic queue |
| `src/store.*` | LittleFS queue, IDs, recovery, WAV header, `PcmReader` (ADPCM → PCM stream) |
| `src/adpcm.*` | IMA ADPCM block codec |
| `src/uploader.*` | Background FreeRTOS task: Wi-Fi, NTP, multipart POST; runs only when kicked, aborts on record start |
| `src/ui.*` | Display, LED, buzzer (board-specific) |
| `src/config.h` | Tunables |

## Test log (2026-12-02)

| Test | Result |
|---|---|
| Boot, board detection, LittleFS mount | ✅ board 4 (StickC Plus), 2 490 368 bytes |
| 5 s recording via serial | ✅ valid 16 kHz/16-bit/mono WAV, noise floor ≈ −58 dBFS, 0 overruns |
| Reboot persistence | ✅ files survive reset |
| Reset mid-recording | ✅ 3.7 s of 5.5 s recovered on boot |
| Record until storage full | ✅ stopped by itself at 75.3 s, 0 overruns, slowest write 119 ms (budget about 200 ms) |
| 75 s file pulled and parsed | ✅ |
| Receiver: bad token / new / duplicate | ✅ 401 / 201 / 200 (curl) |
| Physical button A/B, beeps, display | ⏳ needs a human |
| Device → receiver over Wi-Fi | ✅ 5.9 s file, 201 in 2.1 s, RSSI −57, device copy deleted |
| Receiver down → keep, reboot, retry | ✅ file kept across reboot and uploaded on the next attempt |
| Multipart + `X-Client` + `recordedAt` to local receiver | ✅ fields correct, recordedAt matches wall clock |
| RTC keeps time across reboot | ✅ |
| Enter deep sleep | ✅ (`sleep` command) |
| ADPCM: 5.9 s recording → WAV upload | ✅ 47 KB on flash, 189 KB WAV received |
| ADPCM: fill storage | ✅ 295.5 s, 0 overruns, slowest write 144 ms; 9.5 MB WAV uploaded in 113 s (about 84 KB/s) |
| Wake on A → record → upload → sleep | ✅ fast start, nothing cut off |
| Portrait display | ✅ |
| LED dark in deep sleep | ✅ after keeping VDD_SDIO powered (G10 is a flash-domain pad; without it the LED glowed at ~1–3%) |
| Battery life in normal use | ⏳ in progress (from full charge, 2026-12-03) |
| Neji `/voice-in` | ✅ 200 in 0.6 s (short clips); a full 5 min / 9.5 MB upload to Neji is untested |
