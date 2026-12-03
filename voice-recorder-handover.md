# VoiceDrop — ESP32 voice recorder POC handover

## Goal
Build inexpensive, interchangeable physical voice capture devices. Start and stop recording without looking at a screen. Upload raw audio to the existing self-hosted pipeline on Neji (Node-RED and Faster Whisper). No on-device transcription, cloud service or companion phone app required.

## Current status
An M5Stack device is connected to the user's Mac via USB. The likely model is M5StickC Plus, but confirm whether it is Plus, Plus2 or another model before choosing a board profile. No firmware has been written, compiled or flashed yet. Preserve any existing firmware/configuration if needed before flashing.

## First milestone
- PlatformIO, Arduino and M5Unified; select the correct board and pin configuration after identifying hardware.
- Button A toggles recording: first press starts, second stops. Debounce and ignore accidental repeated presses.
- Capture 16 kHz, signed 16-bit mono PCM using the onboard microphone; produce a valid WAV file.
- Show recording state and elapsed time on the display. Provide audible or visual feedback as supported; avoid recording the confirmation beep.
- Save to persistent flash (LittleFS) if no microSD is present. Stream audio in small chunks rather than buffering entire recordings in RAM. Verify partition size and available space; stop gracefully before filling storage.
- Connect to Wi-Fi after recording and upload the file to a configurable HTTP endpoint. Retain files on failure and retry later. Delete only after explicit server acknowledgement.
- Keep credentials in an ignored local configuration file, not in version control.

## Suggested implementation order
1. Identify device and USB serial port (`ls /dev/cu.*`, `pio device list`). Confirm board revision, microphone support, flash size and partition layout using manufacturer documentation. Install PlatformIO if needed.
2. Flash a minimal button/display/serial test. Verify microphone initialization and capture a short sample.
3. Implement WAV recording to LittleFS. Write a provisional header and finalize lengths on stop; handle interrupted recordings and storage exhaustion. Validate sample playback and transcription on the Mac.
4. Add Wi-Fi and HTTP upload. Test with a local receiver before integrating Node-RED.
5. Test offline capture, reboot persistence, retry, duplicate prevention and multiple consecutive recordings.
6. Measure button-to-record latency and practical recording capacity. Optimize power only after the core flow works.

## Proposed upload contract (not yet implemented)
`POST /audio/inbox` with raw WAV body, `Content-Type: audio/wav`, `X-Device-ID`, `X-Recording-ID` (unique stable identifier), and a bearer token. Endpoint URL, credentials and response contract must be confirmed with the existing Node-RED flow. Use HTTPS for untrusted networks; do not expose an unauthenticated receiver publicly.

Server should persist the audio before acknowledging it, deduplicate by recording ID, and return a successful acknowledgement for already accepted files. Transcription should run asynchronously after durable receipt. A failed transcription must not require the recorder to upload again.

## Storage budget
16 kHz × 16-bit mono = 32,000 bytes/s, approximately 1.92 MB/minute. A 1 MiB usable partition holds roughly 32 seconds before filesystem overhead. Check actual usable flash; do not assume the full advertised flash is available. If capacity is inadequate, use short test recordings first, then consider IMA ADPCM or microSD hardware.

## Architecture for later portability
Separate button/state machine, audio capture, storage queue, upload transport and hardware-specific feedback. Keep board-specific settings in PlatformIO environments or board adapters. Suggested states: IDLE, RECORDING, SAVING, UPLOADING, ERROR. Later support offline queues, sleep/wake, configurable hold-to-record and screenless hardware. No need for these to block the POC.

## Reference projects and hardware
Previously discussed leads (verify repositories, licenses and current hardware compatibility before reusing code):
- Brain Dumper: https://github.com/kea/brain-dumper — button-driven capture, offline queue and Wi-Fi synchronization on Waveshare ESP32-S3 ePaper 1.54 V2.
- AudioRelay ESP32: https://github.com/james-b-collins/AudioRelay-ESP32 — recording/upload architecture.
- SimpleESP32Dictaphone: https://github.com/alexex1993/SimpleESP32Dictaphone — basic WAV recording.
- Voice Band: https://github.com/Cobalt-Watch/Voice-Band — wearable capture and ADPCM.
- M5Unified: https://github.com/m5stack/M5Unified
- XIAO ESP32-S3 Sense microphone example: https://wiki.seeedstudio.com/xiao_esp32s3_sense_mic/
- Waveshare board documentation: https://www.waveshare.com/wiki/ESP32-S3-ePaper-1.54

Future hardware candidates: Waveshare board with battery and microSD; XIAO ESP32-S3 Sense (integrated microphone and microSD, external battery/button/enclosure); M5Stack Capsule (integrated hardware but difficult to source in Sweden). Prefer readily available inexpensive hardware over a single expensive device. Existing Galaxy Watch 7 and ordered Pebble Index are parallel capture options, not dependencies.

## Acceptance criteria
- One physical press starts recording without touchscreen interaction; another stops.
- A 10–20 second voice sample is intelligible and transcribes successfully on the existing server.
- Recording survives unavailable Wi-Fi and a reboot after saving.
- Upload retries do not lose recordings or create duplicate server entries.
- Serial logs expose errors and available storage without exposing secrets.

## Instructions for the local coding agent
Inspect the current machine, connected USB device and working directory first. Confirm the exact board and ask before destructive flashing if an existing firmware needs preserving. Create a minimal buildable project and README with setup/build/upload commands. Implement and test in small increments; report actual results, unresolved hardware issues and any assumptions. Do not invent the existing Node-RED endpoint or credentials. Start with recording locally before adding networking.
