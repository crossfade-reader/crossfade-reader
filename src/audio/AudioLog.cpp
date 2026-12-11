#include "AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalStorage.h>
#include <Logging.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "AudioLock.h"
#include "AudioLog.h"
#include "../leaudio/link_log_pure.h"

#include <atomic>
#include <ctime>

#ifdef ESP_PLATFORM
#include <HalClock.h>
#endif

#if CROSSFADE_AUDIO_USB
#include <esp_heap_caps.h>
#endif

namespace audio::log {

namespace {

constexpr const char* kPath = "/audio-log.txt";
constexpr const char* kOldPath = "/audio-log.1.txt";
constexpr size_t kQueueBytes = 6144;

// c.9.2: the queue and the flush copy (12 KB) live in PSRAM on the Picco: tasks only, never an interrupt, and the SD
// card's block device copies through its own DMA buffer.
char* allocBuffer(const size_t n) {
#if CROSSFADE_AUDIO_USB
  void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return static_cast<char*>(p ? p : malloc(n));
#else
  return static_cast<char*>(malloc(n));
#endif
}
char* const g_queue = allocBuffer(kQueueBytes);
size_t g_used = 0;
uint32_t g_dropped = 0;
SpinLock g_lock;

// c.9.7: the route trace (trace()): kTraceLines lines of up to kTraceWidth bytes each, newest at g_traceNext - 1.
constexpr const char* kTracePath = "/audio-trace.txt";
constexpr const char* kTracePrevPath = "/audio-trace.prev.txt";
constexpr size_t kTraceWidth = 160;
char* const g_trace = allocBuffer(kTraceLines * kTraceWidth);
int g_traceNext = 0;
int g_traceCount = 0;
uint32_t g_traceSerial = 0;   // bumps on every trace line (g_lock)
uint32_t g_traceWritten = 0;  // the serial last written to the card (main task)
bool g_traceRotated = false;  // this start's first write moved the previous file aside (main task)

// 6h: the link-quality lines (link()), their own small queue and file.
constexpr const char* kLinkPath = "/audio-link.txt";
constexpr const char* kLinkOldPath = "/audio-link.1.txt";
constexpr size_t kLinkQueueBytes = 2048;
char* const g_linkQueue = allocBuffer(kLinkQueueBytes);
size_t g_linkUsed = 0;

// "[AUDIO] <s.ms> <text>\n" into buf; returns its length without the terminator, or -1.
int format(char (&buf)[200], const char* fmt, va_list args) {
  const unsigned long ms = millis();
  int n = snprintf(buf, sizeof(buf), "[AUDIO] %lu.%03lu ", ms / 1000, ms % 1000);
  if (n < 0) return -1;
  const int m = vsnprintf(buf + n, sizeof(buf) - n - 1, fmt, args);
  if (m < 0) return -1;
  n = std::min<int>(n + m, static_cast<int>(sizeof(buf)) - 2);
  buf[n++] = '\n';
  buf[n] = '\0';
  return n;
}

void queue(const char* buf, const int n, const bool traced) {
  LOG_INF("AUDIO", "%.*s", n - 1, buf);
  SpinLock::Guard guard(g_lock);
  if (traced && g_trace) {
    char* slot = g_trace + static_cast<size_t>(g_traceNext) * kTraceWidth;
    const size_t len = std::min<size_t>(static_cast<size_t>(n), kTraceWidth - 1);
    memcpy(slot, buf, len);
    if (len == kTraceWidth - 1) slot[len - 1] = '\n';  // cut short: still one line
    slot[len] = '\0';
    g_traceNext = (g_traceNext + 1) % kTraceLines;
    if (g_traceCount < kTraceLines) g_traceCount++;
    g_traceSerial++;
  }
  if (!g_queue || g_used + n > kQueueBytes) {
    g_dropped++;
    return;
  }
  memcpy(g_queue + g_used, buf, n);
  g_used += n;
}

void flushTrace() {
  static char* const out = allocBuffer(kTraceLines * kTraceWidth + 1);
  if (!out || !g_trace) return;
  uint32_t serial;
  int first, count;
  {
    SpinLock::Guard guard(g_lock);
    serial = g_traceSerial;
    if (serial == g_traceWritten) return;
    count = g_traceCount;
    first = (g_traceNext - g_traceCount + kTraceLines) % kTraceLines;
  }
  // One line at a time under the lock (a PSRAM copy of a few KB with interrupts off would hold up the other core's
  // log::line callers); a line written meanwhile can land in the copy or wait for the next flush.
  size_t len = 0;
  for (int i = 0; i < count; i++) {
    char* dst = out + len;
    {
      SpinLock::Guard guard(g_lock);
      const char* slot = g_trace + static_cast<size_t>((first + i) % kTraceLines) * kTraceWidth;
      const size_t l = strnlen(slot, kTraceWidth - 1);
      memcpy(dst, slot, l);
      len += l;
    }
  }
  if (!g_traceRotated && Storage.exists(kTracePath)) {
    Storage.remove(kTracePrevPath);
    Storage.rename(kTracePath, kTracePrevPath);
  }
  HalFile f = Storage.open(kTracePath, O_WRONLY | O_CREAT | O_TRUNC);
  if (!f) return;  // no card: the previous start's file is moved aside on the first write that works
  g_traceRotated = true;
  f.write(out, len);
  f.close();
  g_traceWritten = serial;
}

}  // namespace

void line(const char* fmt, ...) {
  char buf[200];
  va_list args;
  va_start(args, fmt);
  const int n = format(buf, fmt, args);
  va_end(args);
  if (n > 0) queue(buf, n, false);
}

void trace(const char* fmt, ...) {
  char buf[200];
  va_list args;
  va_start(args, fmt);
  const int n = format(buf, fmt, args);
  va_end(args);
  if (n > 0) queue(buf, n, true);
}

// Seconds from time() to the screen's clock, to the quarter hour (the clock is read at intervals). Measured on the
// main task in flush(): the clock chip is not read from the radio's tasks.
std::atomic<int32_t> g_linkLocalOffset{0};

void link(const char* text) {
  char buf[320];
  const unsigned long ms = millis();
  // 6j: the date and time first, when the reader has them (a walk is found by when it was), then the seconds since
  // the start as before.
  char stamp[leaudio::kLinkStampBytes + 4];
  const time_t now = time(nullptr);
  struct tm t = {};
  // The time the screen's clock shows: time() plus the difference flush() last measured (the C library's own zone
  // is not the screen's on every reader; see CalendarStore.cpp on the two clocks).
  const time_t shown = now + g_linkLocalOffset.load();
  const bool have = now > 1704067200 && gmtime_r(&shown, &t) != nullptr;  // after 2024-01-01: the clock is set
  leaudio::link_stamp(stamp, sizeof(stamp), have, t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min,
                      t.tm_sec);
  int n = snprintf(buf, sizeof(buf) - 1, "[LINK] %s%lu.%03lu %s", stamp, ms / 1000, ms % 1000, text);
  if (n < 0) return;
  n = std::min<int>(n, static_cast<int>(sizeof(buf)) - 2);
  buf[n++] = '\n';
  SpinLock::Guard guard(g_lock);
  if (!g_linkQueue || g_linkUsed + n > kLinkQueueBytes) return;  // the card is not being written: this window is skipped
  memcpy(g_linkQueue + g_linkUsed, buf, n);
  g_linkUsed += n;
}

namespace {
void flushLink() {
  static char* const out = allocBuffer(kLinkQueueBytes);
  if (!out || !g_linkQueue) return;
  size_t len = 0;
  {
    SpinLock::Guard guard(g_lock);
    if (g_linkUsed == 0) return;
    memcpy(out, g_linkQueue, g_linkUsed);
    len = g_linkUsed;
    g_linkUsed = 0;
  }
  {
    HalFile probe = Storage.open(kLinkPath, O_RDONLY);
    const uint64_t size = probe ? probe.fileSize64() : 0;
    if (probe) probe.close();
    if (leaudio::link_log_rotates(size, static_cast<uint32_t>(len))) {
      Storage.remove(kLinkOldPath);
      Storage.rename(kLinkPath, kLinkOldPath);
    }
  }
  HalFile f = Storage.open(kLinkPath, O_WRONLY | O_CREAT | O_APPEND);
  if (!f) return;
  f.write(out, len);
  f.close();
}
}  // namespace

void traceNewStartForTest() {
  SpinLock::Guard guard(g_lock);
  g_traceNext = 0;
  g_traceCount = 0;
  g_traceWritten = g_traceSerial;
  g_traceRotated = false;
}

void flush() {
#ifdef ESP_PLATFORM
  {
    struct tm shown = {};
    const time_t now = time(nullptr);
    if (now > 1704067200 && halClock.localTime(shown)) {
      struct tm utc = {};
      gmtime_r(&now, &utc);
      long d = (shown.tm_hour - utc.tm_hour) * 3600L + (shown.tm_min - utc.tm_min) * 60L + (shown.tm_sec - utc.tm_sec);
      if (d > 14 * 3600L) d -= 86400L;   // the two clocks are on different days: zones run from -12 to +14 hours
      if (d < -12 * 3600L) d += 86400L;
      const long q = (d >= 0 ? d + 450 : d - 450) / 900 * 900;
      g_linkLocalOffset.store(static_cast<int32_t>(q));
    }
  }
#endif
  flushTrace();
  flushLink();
  static char* const out = allocBuffer(kQueueBytes + 64);
  if (!out) return;
  size_t len = 0;
  uint32_t dropped = 0;
  {
    SpinLock::Guard guard(g_lock);
    if (g_used == 0 && g_dropped == 0) return;
    memcpy(out, g_queue, g_used);
    len = g_used;
    dropped = g_dropped;
    g_used = 0;
    g_dropped = 0;
  }
  if (dropped) len += snprintf(out + len, 64, "[AUDIO] (%lu lines dropped)\n", static_cast<unsigned long>(dropped));
  {
    HalFile probe = Storage.open(kPath, O_RDONLY);
    const uint64_t size = probe ? probe.fileSize64() : 0;
    if (probe) probe.close();
    if (size + len > kMaxBytes) {
      Storage.remove(kOldPath);
      Storage.rename(kPath, kOldPath);
    }
  }
  HalFile f = Storage.open(kPath, O_WRONLY | O_CREAT | O_APPEND);
  if (!f) return;
  f.write(out, len);
  f.close();
}

}  // namespace audio::log

#endif  // CROSSFADE_AUDIO
