#pragma once
#include <Arduino.h>
#include <FS.h>

// Recording queue on LittleFS.
// Audio is stored as IMA ADPCM blocks (see adpcm.h): in-progress recordings are /rec/<name>.part, finished
// ones are renamed to /rec/<name>.ima and wait for upload. PcmReader expands them back to 16-bit PCM and the WAV
// header is generated when a file is sent; there is no header on flash because LittleFS files are
// copy-on-write, so rewriting one at offset 0 would rewrite (and temporarily double) the whole file.
// Names are "<epoch>-<seq>" plus "@<unix time>" when the clock was valid at recording start, and sort
// chronologically, so the oldest pending upload is the lexicographically smallest name.
namespace store {

constexpr size_t kWavHeaderBytes = 44;

bool begin();                       // mount (formatting if needed) and queue interrupted recordings
const String& deviceId();           // stable per device, derived from MAC
String newRecordingName(time_t recordedAt);  // never reused, survives reformatting; recordedAt 0 = unknown

uint32_t totalBytes();
uint32_t freeBytes();               // slow on a full filesystem; don't call per audio chunk
int pendingCount(uint32_t* pcmBytes = nullptr);  // optionally also the queued audio size
bool oldestPending(String& path, String& recordingId);

File createRecording(const String& name);
// Queues the recording for upload, or deletes it when !keep.
bool finishRecording(File& f, const String& name, bool keep);
bool remove(const String& path);

uint32_t pcmBytes(File& f);   // decoded size of the complete ADPCM blocks in f
void wavHeader(uint8_t (&h)[kWavHeaderBytes], uint32_t dataBytes);
String recordingIdFromPath(const String& path);  // "<deviceId>-<epoch>-<seq>", sent as X-Recording-ID
time_t recordedAtFromPath(const String& path);   // 0 if the clock was not set when recording
bool clockValid();                                // system clock has been set (from RTC or NTP)

// Streams a stored recording as 16-bit PCM, decoding one ADPCM block at a time.
class PcmReader {
 public:
  explicit PcmReader(File& f);
  ~PcmReader();
  uint32_t size() const { return size_; }
  bool done() const { return left_ == 0; }
  size_t read(uint8_t* dst, size_t len);  // 0 at the end or on a read error

 private:
  File& f_;
  uint32_t size_, left_;
  uint8_t* block_;   // heap: the upload task's stack is small
  int16_t* pcm_;
  size_t pos_;       // byte offset into pcm_
};

}  // namespace store
