#pragma once

#include <cstdint>

// [AUDIO] lines for /audio-log.txt on the SD card. USB serial is gone while the
// USB host runs, so this file is how a device run is checked afterwards.
// Lines are queued in RAM from any task (no SD access there) and written by
// flush(), which the player calls from the main loop. The file rotates to
// /audio-log.1.txt past kMaxBytes, so at most about 2 x 48 KB stay on the card.
namespace audio::log {

constexpr uint32_t kMaxBytes = 48 * 1024;

// printf-style; adds the "[AUDIO] <seconds since boot>" prefix and newline.
void line(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
// c.9.7: a route / earbuds event (output route changes, the USB host, Connect and what became of it, the status line).
// Goes out as line() does and also into a ring of the last kTraceLines such lines, which flush() writes whole to
// /audio-trace.txt (rewritten, a few KB). The first write of each start moves the previous start's file to
// /audio-trace.prev.txt, so after a crash restart the session that failed can still be read. Any task, no SD access.
constexpr int kTraceLines = 40;
void trace(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
// Host tests: forget the ring and act as a new start (the next write moves the file aside again).
void traceNewStartForTest();
// 6h: one line of earbud link quality (src/leaudio/link_log_pure.h words it) for /audio-link.txt, a file of its own
// so that a long listen does not push the events out of /audio-log.txt. "[LINK] <seconds since boot> <text>". It
// rotates to /audio-link.1.txt past leaudio::kLinkLogMaxBytes. Any task, no SD access; not sent to serial.
void link(const char* text);
// Writes queued lines to the card. Main task only.
void flush();

}  // namespace audio::log
