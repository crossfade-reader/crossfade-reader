#include "RadioDevice.h"

#if CF_RADIO

#include <Arduino.h>
#include <AudioFile.h>
#include <HalStorage.h>
#include <SecureClient.h>
#include <wolfssl/wolfcrypt/settings.h>
#include <wolfssl/wolfcrypt/memory.h>
#include <wolfssl/ssl.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <freertos/semphr.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <new>
#include <cstring>
#include <strings.h>

#include "BackgroundTask.h"
#include "FastDownload.h"
#include "FastWifiTest.h"
#include "IcoPicture.h"
#include "RadioExtras.h"
#include "RadioHandoff.h"
#include "RadioSplice.h"
#include "RadioHls.h"
#include "RadioJson.h"
#include "TlsProbe.h"
#include "WifiCredentialStore.h"
#include "audio/AudioEngine.h"
#include "audio/AudioLock.h"
#include "audio/AudioLog.h"
#include "audio/AudioOutput.h"
#include "audio/LeAudioLink.h"
#include "audio/LeAudioStream.h"
#include "audio/LeStatusLine.h"
#include "audio/AudioPlayer.h"
#include "audio/CoverArt.h"
#include "audio/LeLc3.h"
#include "audio/RadioSource.h"
#include "crossfade/about/CfVersion.h"
#include "leaudio/CoexTables.h"
#include "leaudio/LeAudioRadio.h"
#include "util/MemCensus.h"
#include "network/NetPlan.h"
#include "network/NetSession.h"
#include "network/WifiHostname.h"
#include <TrustedTime.h>

// The stream's way to the earbuds: a reader task of its own reads the station into a ring in PSRAM, so screen work on
// the main task (a refresh, a long list, a cover) never stops it; the engine's decode task reads the ring through
// audio/RadioSource.h. loop() (main task) joins Wi-Fi and drives the player; the two share RadioHandoff.h's state.
// Two kinds of station: one endless answer of MP3 or AAC (most), or a list of short pieces that is asked for again
// and again (HLS), each a transport stream with AAC inside or plain AAC. Everything here grew out of the 6t tests
// (network/WifiEarbudTest.cpp).
namespace radio::device {
namespace {

using handoff::Stage;

constexpr const char* kApiHosts[] = {"all.api.radio-browser.info", "de1.api.radio-browser.info",
                                     "nl1.api.radio-browser.info"};
constexpr uint32_t kRingBytes = 1024 * 1024;  // a power of two: about a minute at 128 kbit/s
constexpr size_t kChunk = 2048;
constexpr size_t kApiMax = 192 * 1024;
constexpr size_t kListMax = 8 * 1024;
constexpr uint32_t kHeadTimeoutMs = 6000;
constexpr int32_t kConnectTimeoutMs = 6000;
constexpr uint32_t kTlsTimeoutMs = 9000;  // the TCP connect and then the handshake, each
constexpr uint32_t kSourceWaitMs = 20000;  // the decoder waits this long for sound before it calls the stream ended
constexpr uint32_t kStallMs = 10000;       // no bytes for this long: the connection is opened again
constexpr uint32_t kPollMs = 2000;         // HLS: between two looks at the list when it has nothing new
constexpr uint32_t kRetryMs = 2500;
constexpr int kMaxRetries = 8;
constexpr uint32_t kIdleOffMs = 3 * 60 * 1000;  // Wi-Fi off this long after the last use
constexpr int kReadsPerPass = 16;
// 7a-3: sound buffered before the player starts. 4 s until 7a-2: a 128 kbit/s station read at 12 KB/s for a while
// (16 needed) ran the earbuds dry for 25 s; with 10 s such a dip is played through.
constexpr uint32_t kStartSeconds = 10;
// 7a-4: a station that comes slower than it plays (France Inter in 7a-3: 14.5 KB/s of the 16 it needs) ran the
// earbuds dry several times a second once the head start was used up. Now the sound stops when under
// kRebufferLowMs is left, and goes on with kRebufferSeconds buffered: clean sound with a pause now and then.
constexpr uint32_t kRebufferLowMs = 350;
constexpr uint32_t kRebufferSeconds = 8;
constexpr size_t kLogoNeedsInternal = 8 * 1024;  // 7a-2: the decoders work from PSRAM; this much stays for the rest
constexpr uint32_t kHeldMaxMs = 5 * 60 * 1000;   // paused longer than this: the stream is let go
constexpr int kLogoSize = 150;                    // Now Playing draws it at this size
constexpr const char* kLogoDir = "/.crosspoint/radio/logos";
// The reader task. Its stack is in PSRAM and holds a TLS handshake (wolfSSL, whose own memory is in PSRAM too).
constexpr uint32_t kReaderStack = 16 * 1024;
constexpr uint32_t kPassMs = 10;          // between two passes while a station is read
constexpr uint32_t kLeaseWaitMs = 20000;  // the reader's longest call that cannot be cut short is a connect
// 7a-13: pieces of a station in pieces that would not open, one after the other, before the station is opened
// again (the retry path, then given up after kMaxRetries); one line about them at most this often.
constexpr int kPieceFailsMax = 6;
constexpr uint32_t kPieceFailLogMs = 5000;

// ---- The reader task and the main task ----
// g_lock guards g_hs, the song and the station asked for (Big). Held for a few field copies only.
audio::SpinLock g_lock;
handoff::State g_hs;
TaskHandle_t g_task = nullptr;
uint32_t g_workGen = 0;  // reader task: the command whose station it works for

void wake() {
  if (g_task) xTaskNotifyGive(g_task);
}

// The reader's long waits (an answer's head, a list, a logo, a handshake) end early when a command or the main task's
// lease waits for it. False on any other task: the main task's own reads under a lease run to their end.
bool giveWay() {
  if (!g_task || xTaskGetCurrentTaskHandle() != g_task) return false;
  audio::SpinLock::Guard guard(g_lock);
  return g_hs.giveWay();
}

// ---- The ring ----
// The reader task writes, the decode task reads: one each, so the two counters are enough. reset() only once the
// decoder has left it.
class Ring : public audio::AudioFile {
 public:
  bool make() {
    if (!buf_) buf_ = static_cast<uint8_t*>(heap_caps_malloc(kRingBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    return buf_ != nullptr;
  }
  void reset() {
    head_ = 0;
    tail_ = 0;
    total_ = 0;
    closed_ = false;
  }
  void close() { closed_ = true; }
  uint32_t fill() const { return head_.load() - tail_.load(); }
  // 7a-28 (the reader task's, as write()): the last n bytes written since reset(), the decoded ones included (the
  // decoder reads, it never writes). False: fewer were written.
  bool last(uint8_t* out, const uint32_t n) const {
    const uint32_t h = head_.load();
    if (!buf_ || h < n) return false;
    for (uint32_t i = 0; i < n; ++i) out[i] = buf_[(h - n + i) & (kRingBytes - 1)];
    return true;
  }
  uint32_t room() const { return kRingBytes - fill(); }

  uint32_t write(const uint8_t* p, uint32_t n) {
    if (n > room()) n = room();
    const uint32_t h = head_.load();
    const uint32_t at = h & (kRingBytes - 1);
    const uint32_t first = n < kRingBytes - at ? n : kRingBytes - at;
    memcpy(buf_ + at, p, first);
    memcpy(buf_, p + first, n - first);
    head_.store(h + n);
    return n;
  }

  // Decode task. Waits for sound; 0 = the stream is over (stopped, or nothing came for kSourceWaitMs).
  int32_t read(void* dst, uint32_t n) override {
    for (uint32_t waited = 0;; waited += 10) {
      if (closed_.load()) return 0;
      const uint32_t have = fill();
      if (have > 0) {
        if (n > have) n = have;
        const uint32_t t = tail_.load();
        const uint32_t at = t & (kRingBytes - 1);
        const uint32_t first = n < kRingBytes - at ? n : kRingBytes - at;
        memcpy(dst, buf_ + at, first);
        memcpy(static_cast<uint8_t*>(dst) + first, buf_, n - first);
        tail_.store(t + n);
        total_ += n;
        return static_cast<int32_t>(n);
      }
      if (waited >= kSourceWaitMs) return 0;
      vTaskDelay(pdMS_TO_TICKS(10));
    }
  }
  bool seek(uint64_t) override { return false; }
  uint64_t tell() const override { return total_; }
  uint64_t size() const override { return 0; }

 private:
  uint8_t* buf_ = nullptr;
  std::atomic<uint32_t> head_{0};
  std::atomic<uint32_t> tail_{0};
  std::atomic<bool> closed_{false};
  uint64_t total_ = 0;
};

// ---- One http connection: an address asked for, the answer's head read, the body read as it comes ----
using hls::isHttp;
using hls::kAddressMax;
using hls::splitUrl;

// ---- https (7a-5) ----
// wolfSSL's memory from PSRAM: a secure connection takes 30 to 40 KB while it is open, and beside the earbuds and
// Wi-Fi about 13 KB of internal RAM is free. The firmware's other https users (downloads, the reading, sync) share
// the allocator; they run with Wi-Fi alone, where either memory will do.
void* tlsMalloc(size_t n) {
  void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : malloc(n);
}
void tlsFree(void* p) { free(p); }
void* tlsRealloc(void* p, size_t n) {
  void* q = heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return q ? q : realloc(p, n);
}
bool tlsReady() {
  static int state = 0;  // 1: set, -1: refused
  if (state == 0) {
    state = wolfSSL_SetAllocators(tlsMalloc, tlsFree, tlsRealloc) == 0 ? 1 : -1;
    audio::log::line("radio: https memory %s", state == 1 ? "from PSRAM" : "could not be moved: https stays off");
  }
  return state == 1;
}

// 7a-13: an address longer than kAddressMax, met in a list, an answer's redirect or asked for: said where it is met.
void tooLongLine(const size_t n) {
  audio::log::line("radio: an address is too long (%u characters)", static_cast<unsigned>(n));
}

class Http {
 public:
  int code = 0;
  char type[64] = "";
  char location[kAddressMax + 1] = "";
  long length = -1;  // Content-Length, or -1
  int metaInt = 0;   // icy-metaint
  char error[64] = "";

  // 7a-11: a time limit for everything up to the answer's head (the connect, the handshake, the question): an extra
  // round's (RadioExtras.h), set by its caller and cleared after it. The station's own connection has none.
  extras::Deadline limit;
  bool overTime() const { return limit.passed(millis()); }
  // 7a-13: called again and again while this connection waits for its handshake or its answer's head (a logo's
  // round: the station is read on meanwhile), set by the caller and cleared after. Words back cut the wait short;
  // get() leaves them in `cut` (and in `error`).
  const char* (*waiting)() = nullptr;
  const char* cut = nullptr;
  // 7a-15 (fetchStream()): a 206 answer is taken (a Range was asked for); its Content-Range, -1 when none.
  bool partialOk = false;
  int64_t rangeFirst = -1;
  int64_t rangeTotal = -1;
  // 7a-27: the file's version (a strong ETag, else Last-Modified) and Accept-Ranges: bytes, for a download's pieces.
  char etag[72] = "";
  bool etagWeak = false;  // rc3: kept for a feed's conditional request (If-None-Match takes a weak one), not If-Range
  char lastModified[40] = "";
  bool acceptRanges = false;
  // 7a-15 (fetchUrl(), fetchStream()): no secure connection is started under card::kSecureFloor of internal RAM;
  // lowMemory: get() did not start one for it. The station's own connections leave it off.
  bool memoryFloor = false;
  bool lowMemory = false;
  // 7a-18: the lowest internal RAM free its secure connections saw (TlsProbe.h); 0: none measured. Its user resets it.
  uint32_t lowest = 0;
  // 7a-23 (fetchStream(): the widgets): the question's verb and body ("POST"; nullptr: GET), set by the caller and
  // cleared after; the answer's head waited for headWaitMs (0: kHeadTimeoutMs); headLate: get() failed because no head
  // came in that time on a connection that was up.
  const char* method = nullptr;
  const uint8_t* send = nullptr;
  size_t sendLen = 0;
  uint32_t headWaitMs = 0;
  bool headLate = false;

  bool connected() { return cl().connected(); }
  bool secure() const { return tls_; }
  void close() {
    if (open_ || tls_) cl().stop();
    plain_.stop();
    open_ = false;
  }

  // Asks for `url` and reads the answer's head. keep: the connection is kept for the next ask of the same host
  // (pieces of one station), and used again here when it is still up. extra: more request lines, each with its "\r\n".
  // 7a-13: an address (or a redirect's) over kAddressMax characters is not cut short: error "address too long".
  bool get(const char* url, const bool keep, const char* extra = "", int redirects = 4) {
    cut = nullptr;
    lowMemory = false;
    headLate = false;
    const size_t urlLen = strlen(url);
    if (urlLen > kAddressMax) return tooLong(urlLen);
    memcpy(target_, url, urlLen + 1);
    for (;; redirects--) {
      char host[96];
      uint16_t port = 80;
      const char* path = "/";
      bool secure = false;
      if (!splitUrl(target_, host, sizeof(host), port, path, secure)) {
        snprintf(error, sizeof(error), "bad address");
        return false;
      }
      if (secure && !tlsReady()) {
        snprintf(error, sizeof(error), "needs https");
        return false;
      }
      const bool reuse = keep && open_ && bodyDone() && cl().connected() && port == port_ && secure == tls_ &&
                         strcmp(host, host_) == 0;
      bool ok = false;
      for (int attempt = reuse ? 0 : 1; attempt < 2 && !ok; attempt++) {
        if (attempt == 1) {
          // 7a-11: the time is used up (a kept connection that did not answer, a redirect); 7a-13: or a cut came.
          if (overTime() || cut) break;
          close();
          tls_ = secure;
          bool up = false;
          if (secure && memoryFloor) {
            const uint32_t internal = static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
            const uint32_t largest = static_cast<uint32_t>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
            if (!card::secureMayStart(internal, largest)) {
              audio::log::line("radio: https to %.40s not started: internal RAM free %u, largest %u (a secure "
                               "connection needs %u free and a block of %u)",
                               host, static_cast<unsigned>(internal), static_cast<unsigned>(largest),
                               static_cast<unsigned>(card::kSecureFreeFloor),
                               static_cast<unsigned>(card::kSecureBlockFloor));
              tls_ = false;
              lowMemory = true;
              snprintf(error, sizeof(error), "internal RAM short");
              return false;
            }
          }
          if (secure) {
            // The handshake: about 2 s beside the earbuds. No certificate check, like the firmware's other
            // downloads (network/HttpDownloader.cpp): what comes is sound and pictures, and nothing secret is sent.
            // A time limit (7a-11) cuts the handshake between two of its round trips; the TCP connect before it is
            // given what is left of the limit as its own time-out.
            // 7a-18: each step on its own clock, for the log (TlsProbe.h). The name is looked up here first;
            // SecureClient's own look-up then comes from lwIP's cache.
            tlsprobe::Attempt t;
            tlsprobe::begin(t);
            IPAddress ip;
            const bool named = Network.hostByName(host, ip) == 1;
            t.dnsMs = millis() - t.t0;
            if (named) {
              const uint32_t c0 = millis();
              secure_.setInsecure();
              secure_.setTimeout(limit.left(c0, kTlsTimeoutMs));
              secure_.setAbortCallback([this, &t] {
                tlsprobe::sample(t);
                // 7a-23: what is left of a time limit (a borrow's, fetchStream()) is the most a second attempt
                // (SecureClient's TLS 1.2 retry) may wait for its TCP connect and its handshake; with none left, or
                // a cut, it is not begun.
                secure_.setTimeout(limit.left(millis(), kTlsTimeoutMs));
                return giveWay() || overTime() || cutNow();
              });
              up = secure_.connect(host, port) == 1;
              // The callback stays with the client: none that points at this attempt once it is over.
              secure_.setAbortCallback([this] { return giveWay() || overTime() || cutNow(); });
            }
            tlsprobe::end(t);
            if (lowest == 0 || t.lowest < lowest) lowest = t.lowest;
            secureLine(host, t, up, named);
          } else {
            up = plain_.connect(host, port, static_cast<int32_t>(limit.left(millis(), kConnectTimeoutMs)));
          }
          if (!up) {
            tls_ = false;
            failedAt(host);
            return false;
          }
          snprintf(host_, sizeof(host_), "%s", host);
          port_ = port;
        }
        ok = ask(host, port, path, keep, extra);
      }
      if (!ok) {
        close();
        failedAt(host);
        return false;
      }
      open_ = true;
      if (code >= 300 && code < 400 && (location[0] || locationLong_) && redirects > 0) {
        close();
        if (locationLong_) return tooLong(locationLong_);
        // 7a-15: a whole address and "/path" go where they went before; "//host/path" and an address beside this
        // one's path (until now "bad address") are followed too (card::redirectTarget()).
        size_t needed = 0;
        if (!card::redirectTarget(target_, location, next_, sizeof(next_), needed)) return tooLong(needed);
        memcpy(target_, next_, strlen(next_) + 1);  // the same size: it fits
        continue;
      }
      if (code != 200 && !(partialOk && code == 206)) {
        close();
        snprintf(error, sizeof(error), "answered %d", code);
        return false;
      }
      return true;
    }
  }

  // The body, as much as is there now: > 0 bytes read, 0 nothing now, -1 the body is over (or the connection is).
  int read(uint8_t* buf, const size_t cap) {
    if (bodyDone()) return -1;
    for (int guard = 0; guard < 64; guard++) {
      const int ready = cl().available();
      if (ready <= 0) {
        if (cl().connected()) return 0;
        if (!chunked_ && left_ < 0) ended_ = true;  // no length said: the close is the body's end
        return finish();
      }
      if (!chunked_) {
        size_t want = cap < static_cast<size_t>(ready) ? cap : static_cast<size_t>(ready);
        if (left_ >= 0 && static_cast<long>(want) > left_) want = static_cast<size_t>(left_);
        const int got = cl().read(buf, want);
        if (got <= 0) return 0;
        if (left_ >= 0) {
          left_ -= got;
          if (left_ == 0) done_ = ended_ = true;
        }
        return got;
      }
      // Chunked: a size line in hex, that many bytes, a line end; a size of 0 ends it.
      if (chunkLeft_ > 0) {
        size_t want = cap < static_cast<size_t>(ready) ? cap : static_cast<size_t>(ready);
        if (static_cast<long>(want) > chunkLeft_) want = static_cast<size_t>(chunkLeft_);
        const int got = cl().read(buf, want);
        if (got <= 0) return 0;
        chunkLeft_ -= got;
        if (chunkLeft_ == 0) skipLine_ = true;
        return got;
      }
      const int c = cl().read();
      if (c < 0) return 0;
      if (skipLine_) {  // the line end after a chunk's bytes
        if (c == '\n') skipLine_ = false;
        continue;
      }
      if (c == '\n') {
        if (!sizeSeen_) continue;
        sizeSeen_ = false;
        inExt_ = false;
        if (size_ == 0) {
          done_ = ended_ = true;
          return -1;
        }
        chunkLeft_ = size_;
        size_ = 0;
        continue;
      }
      if (c == ';') inExt_ = true;
      if (inExt_ || c == '\r' || c == ' ') continue;
      const int h = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
      if (h < 0) return finish();
      size_ = size_ * 16 + h;
      sizeSeen_ = true;
    }
    return 0;
  }
  bool bodyDone() const { return done_; }
  // 7a-15: the body ended by its own length or last chunk (or by the close, when no length was said), not cut off.
  bool ended() const { return ended_; }

 private:
  int finish() {
    done_ = true;
    return -1;
  }

  bool tooLong(const size_t n) {
    tooLongLine(n);
    snprintf(error, sizeof(error), "address too long");
    return false;
  }
  void failedAt(const char* host) {
    if (cut) {
      snprintf(error, sizeof(error), "%s", cut);
    } else {
      snprintf(error, sizeof(error), "%s %.40s", overTime() ? "out of time at" : "no answer from", host);
    }
  }
  // 7a-18: one line for every secure connection attempt: how it ended and at which step, each step's time, wolfSSL's
  // error and its words, and the internal RAM before it and at its lowest (TlsProbe.h).
  void secureLine(const char* host, const tlsprobe::Attempt& t, const bool up, const bool named) {
    const char* how = up                  ? "up"
                      : !named            ? "FAILED: the name was not found"
                      : secure_.aborted() ? (overTime() ? "cut at its time limit"
                                             : cut      ? "cut short"
                                                        : "left for a change")
                      : t.tcpMs == 0      ? "FAILED at the TCP connect"
                                          : "FAILED in the handshake";
    const uint32_t tcpMs = t.tcpMs ? t.tcpMs - t.dnsMs : (named ? t.endMs - t.dnsMs : 0);
    const uint32_t tlsMs = t.tcpMs ? t.endMs - t.tcpMs : 0;
    char tls[150];
    if (!named) {
      snprintf(tls, sizeof(tls), "not begun");
    } else if (up) {
      snprintf(tls, sizeof(tls), "%s, %d step%s", t.version, t.steps, t.steps == 1 ? "" : "s");
    } else if (t.error) {
      char words[64];
      tlsprobe::errorText(t.error, words, sizeof(words));
      snprintf(tls, sizeof(tls), "reached %s, %d step%s; wolfSSL %d %s", tlsprobe::reached(t), t.steps,
               t.steps == 1 ? "" : "s", t.error, words);
    } else {
      // No error of wolfSSL's: it was waiting for the server when the time limit or a cut ended it.
      snprintf(tls, sizeof(tls), "reached %s, %d step%s; waiting for the server", tlsprobe::reached(t), t.steps,
               t.steps == 1 ? "" : "s");
    }
    audio::log::line("radio: https to %.40s %s in %lu ms | name %lu ms, TCP %lu ms%s, TLS %lu ms (%s) | internal RAM "
                     "free %u before, lowest %u%s, largest %u",
                     host, how, static_cast<unsigned long>(t.endMs), static_cast<unsigned long>(t.dnsMs),
                     static_cast<unsigned long>(tcpMs), t.tcpConnects > 1 ? " (twice: the TLS 1.2 retry)" : "",
                     static_cast<unsigned long>(tlsMs), tls, static_cast<unsigned>(t.freeBefore),
                     static_cast<unsigned>(t.lowest), t.lowestWhole ? "" : " (sampled)",
                     static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
  }

  // 7a-13: `waiting` asked once per step of a wait; its first words cut the wait.
  bool cutNow() {
    if (!cut && waiting) cut = waiting();
    return cut != nullptr;
  }

  // One line of the answer's head into line_ (cut to fit); lineLen_ is its whole length.
  bool readLine(const uint32_t deadline) {
    size_t n = 0;
    size_t whole = 0;
    int last = -1;
    while (static_cast<int32_t>(deadline - millis()) > 0) {
      if (giveWay()) return false;
      if (cl().available() <= 0) {
        if (!cl().connected() || cutNow()) return false;
        delay(4);
        continue;
      }
      const int c = cl().read();
      if (c < 0) continue;
      if (c == '\n') {
        if (last == '\r') {
          whole--;
          if (n > whole) n = whole;
        }
        line_[n] = '\0';
        lineLen_ = whole;
        return true;
      }
      last = c;
      whole++;
      if (n + 1 < sizeof(line_)) line_[n++] = static_cast<char>(c);
    }
    return false;
  }

  bool ask(const char* host, const uint16_t port, const char* path, const bool keep, const char* extra) {
    char hostLine[110];
    if (port == (tls_ ? 443 : 80)) {
      snprintf(hostLine, sizeof(hostLine), "%s", host);
    } else {
      snprintf(hostLine, sizeof(hostLine), "%s:%u", host, static_cast<unsigned>(port));
    }
    // 7a-23: a POST says its body's length; the caller's own Accept line replaces the default one.
    const bool post = method && strcmp(method, "POST") == 0;
    char bodyLine[40] = "";
    if (post) snprintf(bodyLine, sizeof(bodyLine), "Content-Length: %u\r\n", static_cast<unsigned>(sendLen));
    const bool ownAccept = strncasecmp(extra, "Accept:", 7) == 0 || strcasestr(extra, "\nAccept:") != nullptr;
    const int requestLen =
        snprintf(request_, sizeof(request_),
                 "%s %s%s HTTP/1.1\r\nHost: %s\r\nUser-Agent: %s\r\n%s%s%sConnection: %s\r\n\r\n",
                 post ? "POST" : "GET", path[0] == '?' ? "/" : "", path, hostLine, cf::about::userAgent(),
                 ownAccept ? "" : "Accept: */*\r\n", extra, bodyLine, keep ? "keep-alive" : "close");
    if (requestLen <= 0 || requestLen >= static_cast<int>(sizeof(request_))) return false;
    const bool sent = cl().write(reinterpret_cast<const uint8_t*>(request_), static_cast<size_t>(requestLen)) ==
                      static_cast<size_t>(requestLen);
    if (post) memset(request_, 0, sizeof(request_));  // 7a-23: a POST's lines may hold a key: not kept
    if (!sent) return false;
    if (post && sendLen > 0 && cl().write(send, sendLen) != sendLen) return false;
    const uint32_t deadline = millis() + limit.left(millis(), headWaitMs ? headWaitMs : kHeadTimeoutMs);
    if (!readLine(deadline)) {
      // 7a-23: up, asked, and nothing came in the time (not a limit's end, a cut or a dropped connection).
      headLate = static_cast<int32_t>(deadline - millis()) <= 0 && !overTime() && !cut && cl().connected();
      return false;
    }
    const char* space = strchr(line_, ' ');
    code = space ? atoi(space + 1) : 0;
    if (code == 0) return false;
    type[0] = location[0] = '\0';
    locationLong_ = 0;
    length = -1;
    rangeFirst = rangeTotal = -1;
    etag[0] = lastModified[0] = '\0';
    etagWeak = false;
    acceptRanges = false;
    metaInt = 0;
    chunked_ = false;
    bool closes = !keep;
    while (readLine(deadline) && line_[0] != '\0') {
      const char* value = strchr(line_, ':');
      if (!value) continue;
      value++;
      while (*value == ' ') value++;
      if (strncasecmp(line_, "location:", 9) == 0) {
        const size_t whole = lineLen_ - static_cast<size_t>(value - line_);  // the address's own length
        if (whole > kAddressMax) {
          locationLong_ = whole;
        } else {
          memcpy(location, value, whole + 1);
        }
      }
      if (strncasecmp(line_, "content-type:", 13) == 0) snprintf(type, sizeof(type), "%s", value);
      if (strncasecmp(line_, "content-length:", 15) == 0) length = atol(value);
      if (strncasecmp(line_, "content-range:", 14) == 0) card::parseContentRange(value, rangeFirst, rangeTotal);
      // 7a-27: a weak ETag ("W/...") may not be used in If-Range; one too long for its place is not kept. rc3: a
      // weak one is kept (marked) for a feed's If-None-Match.
      if (strncasecmp(line_, "etag:", 5) == 0 && strlen(value) < sizeof(etag)) {
        snprintf(etag, sizeof(etag), "%s", value);
        etagWeak = strncmp(value, "W/", 2) == 0;
      }
      if (strncasecmp(line_, "last-modified:", 14) == 0 && strlen(value) < sizeof(lastModified)) {
        snprintf(lastModified, sizeof(lastModified), "%s", value);
      }
      if (strncasecmp(line_, "accept-ranges:", 14) == 0 && strcasestr(value, "bytes")) acceptRanges = true;
      if (strncasecmp(line_, "icy-metaint:", 12) == 0) metaInt = atoi(value);
      if (strncasecmp(line_, "transfer-encoding:", 18) == 0 && strcasestr(value, "chunked")) chunked_ = true;
      if (strncasecmp(line_, "connection:", 11) == 0 && strcasestr(value, "close")) closes = true;
    }
    (void)closes;
    left_ = chunked_ ? -1 : length;
    done_ = ended_ = !chunked_ && length == 0;
    chunkLeft_ = 0;
    size_ = 0;
    sizeSeen_ = inExt_ = skipLine_ = false;
    return true;
  }

  Client& cl() { return tls_ ? static_cast<Client&>(secure_) : static_cast<Client&>(plain_); }
  WiFiClient plain_;
  freeink::SecureClient secure_;
  bool tls_ = false;
  char host_[96] = "";
  uint16_t port_ = 0;
  bool open_ = false;
  bool chunked_ = false;
  bool done_ = true;
  bool ended_ = false;
  long left_ = -1;
  long chunkLeft_ = 0;
  long size_ = 0;
  bool sizeSeen_ = false;
  bool inExt_ = false;
  bool skipLine_ = false;
  // 7a-13: the address asked for (and followed through redirects), the question and a line of the answer's head,
  // sized for kAddressMax. Here, not on the stack: the two Http objects live in PSRAM (Big below).
  char target_[kAddressMax + 1] = "";
  char request_[kAddressMax + 320] = "";
  char line_[kAddressMax + 64] = "";
  size_t lineLen_ = 0;
  size_t locationLong_ = 0;          // a redirect to an address over kAddressMax: its length
  char next_[kAddressMax + 1] = "";  // 7a-15: a redirect's address, made from target_ before it replaces it
};

// ---- State ----
// The network objects (http, api, g_buf, g_list) and Wi-Fi: the reader's while a station is opened or read (and,
// 7a-13, while it fetches logos ahead of time in Off); the main task's when g_hs.mainsTurn() and the reader idle, or
// while the reader has given it a lease (fetch(), the console, Wi-Fi off when idle).
enum class Kind : uint8_t { Direct, Hls };

Ring g_ring;
// 7a-18: a join for the download task (joinStep()), the main task's.
struct Joiner {
  enum class Step : uint8_t { Begin, Scan, Next, Settle, Wait, Usual };
  Step step = Step::Begin;
  uint32_t startMs = 0;
  uint32_t atMs = 0;
  int k = 0;  // the network being tried
  int n = 0;  // the networks to try, the strongest first
  uint32_t scanMs = 0;  // 7a-20: how long the scan took (0: one saved network, none)
  bool quick = false;   // 7a-24: joining the access point of the last join straight, on its channel (no scan)
  const char* forWhat = "a download";  // 7a-20: who asked first (a download, a station, Find)
  char ssid[net::kMaxJoinTries][33] = {};
  char pass[net::kMaxJoinTries][65] = {};
  char why[48] = "";
};

// The larger pieces of state live in PSRAM (made on first use): the internal heap has about 10 KB to spare while a
// station plays beside the earbuds, and 4 KB of fixed data here would come out of that.
// 7a-24 (item 6a): the access point of this start-up's last join (main task): joined again straight on its channel
// (handoff::quickJoinFirst()). Its name is never logged from here.
struct KnownAp {
  bool valid = false;
  bool failed = false;  // the quick join to it failed: the scan until a join succeeds again
  char ssid[33] = "";
  uint8_t bssid[6] = {};
  int32_t channel = 0;
};

struct Big {
  KnownAp known;        // main task
  Http http;            // the station
  Http api;             // the directory, logos
  Station station;      // reader task: the one it reads
  Station want;         // g_lock: the one the main task asked for last
  Station ui;           // main task: the one it asked for last (its logo's picture is made there)
  char song[160] = "";  // g_lock
  char meta[512];
  char listUrl[kAddressMax + 1] = "";
  char pieceUrl[kAddressMax + 1] = "";
  char nextUrl[kAddressMax + 1] = "";  // nextPiece(): the list a list of lists names, whole
  uint8_t ts[188];
  uint8_t id3[768];
  // 7a-13, the reader task's (here, not in internal RAM): pieces in a row that would not open, and when that was said.
  int pieceFails = 0;
  uint32_t pieceFailLogMs = 0;
  // 7a-13, the reader task's: the open piece's start (its ID3 tag left out, its codec), and whether the station's
  // codec is known (from its first piece: MP3 or AAC).
  hls::PieceStart pieceStart;
  bool piecesKnown = false;
  // 7a-13, logos ahead of time (Logos ahead below). The list is the main task's until it is posted, then the
  // reader's until the radio's Wi-Fi goes off (under a lease, or with the reader idle).
  StationList ahead;
  int aheadAt = 0;  // reader: the next station to look at, and what came of those before
  int aheadFetched = 0, aheadNot = 0, aheadHad = 0;
  bool aheadPosted = false;  // g_lock: the list is the reader's
  bool aheadOk = false;      // g_lock: the main task's last word (handoff::aheadMayRun()), and when it said it
  uint32_t aheadOkMs = 0;
  // 7a-18, the main task's: a join for the download task, step by step (joinStep()).
  Joiner joiner;
  // 7a-19, the main task's: whether downloads wait for the earbud link (earbudsTick()).
  dl::EarbudsGate earbudsGate;
};
Big& big() {
  static Big* b = nullptr;
  if (!b) {
    void* mem = heap_caps_malloc(sizeof(Big), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!mem) mem = malloc(sizeof(Big));
    b = new (mem) Big();
  }
  return *b;
}
#define g_http (big().http)
#define g_api (big().api)
#define g_station (big().station)
#define g_want (big().want)
#define g_song (big().song)
#define g_meta (big().meta)
#define g_listUrl (big().listUrl)
#define g_pieceUrl (big().pieceUrl)
#define g_ts (big().ts)
#define g_id3 (big().id3)
uint8_t* g_buf = nullptr;  // PSRAM, kChunk
char* g_apiBody = nullptr;  // PSRAM, kApiMax + 1
char* g_list = nullptr;     // PSRAM, kListMax + 1

// Written by one task, read by the other.
std::atomic<uint32_t> g_startBytes{64 * 1024};  // reader: buffered before the player starts
std::atomic<bool> g_mp3{true};                  // reader: the stream's codec
std::atomic<bool> g_heldNow{false};             // main: the player is paused on the stream (Player::radioHeld())
std::atomic<bool> g_engineOnNow{false};         // main: Player::radioEngineOn()
uint32_t g_stationUseMs = 0;                    // main: the last pass with a station wanted (7a-20, quietOff())
std::atomic<uint32_t> g_lastUseMs{0};           // both: the radio's last use, for Wi-Fi off after 3 minutes
std::atomic<uint32_t> g_playStartMs{0};         // main: when the player last started on the stream (7a-20)

// The main task's.
bool g_ownWifi = false;
// 7a-19: written by the main task (earbudsTick()), read by the download task: downloads wait for the earbud link.
std::atomic<bool> g_earbudsWait{false};

// The reader task's.
Kind g_kind = Kind::Direct;
uint32_t g_waitUntilMs = 0;
int g_retries = 0;
uint32_t g_goodSinceMs = 0;
uint32_t g_lastDataMs = 0;
uint32_t g_holdBytes = 600 * 1024;
bool g_fresh = false;  // the station was just chosen: the ring is emptied before its stream opens
uint32_t g_lastReportMs = 0;
uint32_t g_windowBytes = 0;
uint32_t g_startedMs = 0;
uint32_t g_readMarkMs = 0;  // the last read that brought bytes, or when bytes were wanted again after a pause
uint32_t g_gapMaxMs = 0;    // the longest wait between two such reads since the last report

// Direct streams: the station's own words between the sound (every metaInt bytes: a length byte times 16, then text).
uint32_t g_metaLeft = 0;  // sound bytes until the next block
// 7a-28: a direct station opened again goes on where the ring left off (RadioSplice.h). Reader task.
splice::Splice g_splice;
uint8_t* g_spliceHold = nullptr;  // PSRAM, splice::kMaxBytes, made at the first reopen
uint32_t g_spliceAtMs = 0;
uint32_t g_metaSize = 0;  // bytes of the block still to come
bool g_metaLength = false;  // the next byte is a block's length
uint32_t g_metaFill = 0;

// HLS.
uint64_t g_nextSeq = 0;
bool g_haveSeq = false;
bool g_pieceOpen = false;
bool g_pieceSinceOpen = false;  // 7a-24: a piece has opened since the station was opened (reader task)
bool g_pieceAgainDone = false;  // 7a-24: the first piece was asked again at once (handoff::pieceAgainAtOnce())
bool g_pieceKindKnown = false;
bool g_pieceTs = true;
uint32_t g_pieceBytes = 0;
uint32_t g_pieceMs = 0;     // how long the piece plays, from the list
uint32_t g_nextPieceMs = 0;
bool g_rateKnown = false;   // the buffer sizes follow the station's real rate
uint32_t g_nextPollMs = 0;
int g_listFails = 0;
uint32_t g_tsFill = 0;
int g_audioPid = -1;
int g_tagPid = -1;        // HLS: the stream of timed ID3 tags beside the sound, if the station sends one
uint32_t g_id3Fill = 0;
bool g_parked = false;   // paused with the buffer full: the connection is closed until play
// The logo's fetch beside the stream (7a-11, Logos below).
void logoDrop();
void logoCut();
// 7a-13: logos ahead of time (Logos ahead below).
void aheadEnd(const char* why);

// The main task's.
bool g_rebuffer = false;  // the sound waits while the buffer fills again
uint32_t g_rebufferMs = 0;
bool g_aheadSession = false;      // 7a-13: the logos ahead were posted since the radio's Wi-Fi came on
bool g_aheadOkNow = false;        // ... the radio is idle enough for them now (aheadSay())
uint32_t g_aheadIdleSinceMs = 0;  // ... and since when it has been idle (0: it is not)

// Reader task: a change of stage that holds only while no newer command has come.
bool commit(const Stage stage) {
  audio::SpinLock::Guard guard(g_lock);
  return g_hs.commit(g_workGen, stage);
}
bool commit(const Stage stage, const Phase phase) {
  audio::SpinLock::Guard guard(g_lock);
  return g_hs.commit(g_workGen, stage, phase);
}
// Reader task: the stage is `stage`, for the station it works for.
bool stageIs(const Stage stage) {
  audio::SpinLock::Guard guard(g_lock);
  return g_hs.current(g_workGen) && g_hs.stage == stage;
}

void memLine(const char* what) {
  audio::log::line("radio: %s | internal RAM free %u, largest %u, lowest %u | PSRAM free %u", what,
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

bool buffers() {
  if (!g_buf) g_buf = static_cast<uint8_t*>(heap_caps_malloc(kChunk, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!g_list) g_list = static_cast<char*>(heap_caps_malloc(kListMax + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  return g_buf && g_list && g_ring.make();
}

// ---- Wi-Fi ----
bool online() { return WiFi.status() == WL_CONNECTED; }

void wifiOff(const char* why) {
  aheadEnd("Wi-Fi off");
  g_http.close();
  g_api.close();
  if (g_ownWifi && WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    leaudio::setWifiBesideLink(false);
    memLine(why);
  }
  g_ownWifi = false;
  leaudio::memoryHeld(false);  // 7a-11: nothing of the radio's left to give the earbuds (loop() says it again)
}

// 7a-18: a join step by step on the main task (joinStep() below), asked for by the download task, a station or Find.
enum class JoinAsk : uint8_t { None, Wanted, Running, Joined, Failed };
std::atomic<JoinAsk> g_joinAsk{JoinAsk::None};
std::atomic<bool> g_joinMain{false};  // 7a-20: the main task (a station, Find) waits for the join too
bool g_wifiCensusDone = false;       // 7a-20: the census after the first Wi-Fi start was taken

// 7a-3: the earbuds' stream first, for a station. Starting it asks for 20 KB of internal RAM (leaudio/manager.cpp), and
// Wi-Fi beside the link leaves about 14: in 7a-2 a station chosen with the earbuds connected but silent buffered and
// then had "no output to play into". So before Wi-Fi is joined for a station the stream is started and waited for;
// with Wi-Fi already on (ours) and no stream, Wi-Fi goes off first and is joined once after (7a-20: a download's join
// under way is not finished first and thrown away, as 7a-19 did for 11 s; it is given up and begun again, shared).
// 7a-20: step by step on the main task, each pass a moment only (the stream starts on the earbuds' own task), so the
// screen stays alive meanwhile. Ready: nothing to wait for (no earbuds, or they stream); Busy: ask again next pass.
enum class First : uint8_t { Ready, Busy };
struct StreamFirst {
  bool asked = false;
  bool opened = false;  // 7a-24: the stream has been asked for (before: the earbud manager's connect is waited for)
  uint32_t t0 = 0;      // the first look
  uint32_t openMs = 0;  // when the stream was asked for
  uint8_t want = 0;
};
StreamFirst g_first;  // the main task's

// 7a-24: a stream first under way holds back a join that is wanted (joinStep()): Wi-Fi is joined once the earbuds
// stream, not beside their connect. Bounded, in case no join pass comes to end it (the station was stopped).
bool firstHoldsJoin() {
  return g_first.asked && millis() - g_first.t0 < handoff::kFirstConnectWaitMs + 15000 + 2000;
}

// The earbuds as the radio sees them: connected (configured, starting or streaming, volume set), being connected by
// the earbud manager (looked for, connecting, securing, configuring), and whether one streams.
struct BudsNow {
  int connected = 0;
  int connecting = 0;
  bool streaming = false;
};
BudsNow budsNow(audio::LeLink& link) {
  audio::LeLinkStatus ls;
  link.status(ls);
  BudsNow n;
  int searching = 0;
  for (const auto& b : ls.bud) {
    const bool here = b.volumeSet && (b.state == audio::LeBudState::Connected || b.state == audio::LeBudState::Starting ||
                                      b.state == audio::LeBudState::Streaming);
    const bool coming = b.state == audio::LeBudState::Connecting || b.state == audio::LeBudState::Securing ||
                        b.state == audio::LeBudState::Configuring;
    n.connected += here ? 1 : 0;
    n.connecting += coming ? 1 : 0;
    searching += b.state == audio::LeBudState::Searching ? 1 : 0;
    n.streaming = n.streaming || b.state == audio::LeBudState::Streaming;
  }
  // One being looked for counts while none is connected yet (the start of a connect); beside a connected one it does
  // not (an earbud left in its case would hold every station back).
  if (n.connected == 0) n.connecting += searching;
  return n;
}

// The radio's own Wi-Fi off so the earbuds' stream may start first; a join under way or done begins again after it.
void wifiOffForStreamFirst(const char* why) {
  if (WiFi.getMode() == WIFI_MODE_NULL || !g_ownWifi) return;
  const JoinAsk ask = g_joinAsk.load();
  if (ask == JoinAsk::Running || ask == JoinAsk::Joined) {
    g_joinAsk.store(JoinAsk::Wanted);  // begun again once the stream is on: one join, for whoever waits
    fast::afterJoin();
    audio::leWifiJoinMode(false);
  }
  wifiOff(ask == JoinAsk::Running ? (why ? why
                                         : "Wi-Fi off: the earbuds' stream starts first (the join under way begins "
                                           "again after it, once)")
                                  : (why ? why : "Wi-Fi off: the earbuds' stream starts first"));
  delay(300);
}

First streamFirstStep() {
  audio::Output& out = audio::Output::get();
  if (out.route() != audio::OutputRoute::LeAudio) return First::Ready;
  if (!g_first.asked) audio::Player::get().ensureOutput();
  audio::LeLink* link = out.leLink();
  if (!link) {
    g_first.asked = false;
    return First::Ready;
  }
  const uint32_t now = millis();
  if (g_first.asked && g_first.opened) {
    out.leWatch();
    const uint8_t lanes = out.leStream().lanes();
    const bool up = g_first.want ? lanes == g_first.want : lanes != 0;
    if (!up && now - g_first.openMs < 15000) return First::Busy;
    g_first.asked = false;
    char what[80];
    snprintf(what, sizeof(what), "the earbuds' stream %s after %lu ms", up ? "is on" : "did not start",
             static_cast<unsigned long>(now - g_first.openMs));
    memLine(what);
    return First::Ready;
  }
  const BudsNow buds = budsNow(*link);
  if (!g_first.asked) {
    if (buds.streaming || (buds.connected == 0 && buds.connecting == 0)) return First::Ready;  // none, or streaming
    if (WiFi.getMode() != WIFI_MODE_NULL && !g_ownWifi) return First::Ready;  // another part of the firmware's Wi-Fi
    wifiOffForStreamFirst(nullptr);
    g_first.asked = true;
    g_first.opened = false;
    g_first.t0 = millis();
    if (buds.connecting > 0) {
      audio::log::line("radio: the earbuds are being connected (%d connected, %d coming): their stream is asked for "
                       "once that is done (%lu s at most), Wi-Fi after",
                       buds.connected, buds.connecting,
                       static_cast<unsigned long>(handoff::kFirstConnectWaitMs / 1000));
    }
  }
  // 7a-24 (item 5): the earbud manager's connect first (handoff::streamFirstPlan()).
  switch (handoff::streamFirstPlan(buds.connected, buds.connecting, buds.streaming, millis() - g_first.t0)) {
    case handoff::FirstPlan::Wait:
      return First::Busy;
    case handoff::FirstPlan::Skip: {
      g_first.asked = false;
      if (!buds.streaming) {
        audio::log::line("radio: the earbuds were not connected within %lu ms: Wi-Fi is joined, the play holds its "
                         "place",
                         static_cast<unsigned long>(millis() - g_first.t0));
      }
      return First::Ready;
    }
    case handoff::FirstPlan::Start:
      break;
  }
  if (millis() - g_first.t0 >= 200 && buds.connecting == 0) {
    audio::log::line("radio: the earbuds' connect is done after %lu ms (%d connected)",
                     static_cast<unsigned long>(millis() - g_first.t0), buds.connected);
  }
  memLine("the earbuds' stream is started before Wi-Fi");
  g_first.opened = true;
  g_first.openMs = millis();
  g_first.want = buds.connected >= 2 ? 3 : 0;
  if (out.openStream(audio::le::kRate)) {
    g_first.asked = false;
    memLine("the earbuds' stream is on at once");
    return First::Ready;
  }
  return First::Busy;
}

// ---- Wi-Fi joined for the download task (7a-18) ----
// The download task (BackgroundTask.h) cannot turn Wi-Fi on itself: Wi-Fi's start reads the radio's calibration from
// flash, which a task with its stack in PSRAM must not do, and Wi-Fi is turned on and off on the main task. So it asks,
// and loop() joins step by step, each pass a moment only (the scan and the wait for the access point run on their
// own), so the screen stays usable for the 5 to 20 s a join takes. The steps are net::join()'s (NetSession.cpp): the
// saved networks, the strongest in range first, kMaxJoinTries of them, kJoinTimeoutMs each. A download needs no
// earbud stream started first (earbudsFirst()): nothing plays while one runs.

bool wifiDidNotStart() { return WiFi.getMode() == WIFI_MODE_NULL || leaudio::wifiRefusedForMemory(); }

void joinStepEnd(const bool joined, const char* why) {
  Joiner& j = big().joiner;
  g_joinMain.store(false);
  fast::afterJoin();
  audio::leWifiJoinMode(false);
  if (joined) {
    fast::applyPowerSaving();
    trustedtime::startSync();  // the clock floor, while the network is up (as net::join())
    // 7a-24: the access point, for the next join's quick try.
    KnownAp& ap = big().known;
    ap.valid = WiFi.BSSID(ap.bssid) != nullptr && WiFi.channel() > 0;
    ap.failed = false;
    ap.channel = WiFi.channel();
    snprintf(ap.ssid, sizeof(ap.ssid), "%s", j.ssid[j.k]);
    // 7a-20: where the time went (joins beside the earbuds took 11 to 16 s in 7a-19): the scan, then the network that
    // joined (its association, keys and address), and how many were tried before it.
    char what[150];
    snprintf(what, sizeof(what), "joined for %s in %lu ms, %s (scan %lu ms, \"%s\" %lu ms, network %d of %d), "
             "%d dBm", j.forWhat, static_cast<unsigned long>(millis() - j.startMs),
             j.quick ? "straight to the last access point" : "step by step", static_cast<unsigned long>(j.scanMs),
             j.ssid[j.k], static_cast<unsigned long>(millis() - j.atMs), j.k + 1, j.n, static_cast<int>(WiFi.RSSI()));
    memLine(what);
    if (!g_wifiCensusDone) {
      g_wifiCensusDone = true;
      memcensus::brief("first Wi-Fi start of this start-up");
    }
    g_lastUseMs = millis();
  } else {
    snprintf(j.why, sizeof(j.why), "%s", why);
    wifiOff(why);
  }
  g_joinAsk.store(joined ? JoinAsk::Joined : JoinAsk::Failed);
}

// The usual join's first step (as before 7a-24): the one saved network as it is, or a scan for the strongest saved.
void joinUsual(Joiner& j, const size_t saved, const uint32_t now) {
  j.n = 0;
  j.k = 0;
  j.quick = false;
  if (saved == 1) {
    if (auto only = WIFI_STORE.getCredentialAt(0)) {
      snprintf(j.ssid[0], sizeof(j.ssid[0]), "%s", only->ssid.c_str());
      snprintf(j.pass[0], sizeof(j.pass[0]), "%s", only->password.c_str());
      j.n = 1;
    }
    j.step = Joiner::Step::Next;
  } else {
    WiFi.scanNetworks(true);  // on Wi-Fi's own task; scanComplete() says when it is done
    j.atMs = now;
    j.step = Joiner::Step::Scan;
  }
}

// Main task, every pass of loop() (and join() while it waits for one under way).
void joinStep() {
  const JoinAsk ask = g_joinAsk.load();
  if (ask != JoinAsk::Wanted && ask != JoinAsk::Running) return;
  // 7a-19: not begun while the earbud link settles (earbudsTick()): Wi-Fi then joins fast after a search that found
  // nothing, or beside the earbuds once they are connected, not beside the search.
  if (ask == JoinAsk::Wanted && g_earbudsWait.load() && !g_joinMain.load()) return;
  // 7a-24 (item 5): nor while a station's earbud stream is being started first (7a-23 at 154.8 s: the join a stream
  // first had put back began at once, beside the earbuds' connect, and the play was then refused for memory).
  if (ask == JoinAsk::Wanted && firstHoldsJoin()) return;
  Joiner& j = big().joiner;
  const uint32_t now = millis();
  if (ask == JoinAsk::Wanted) {
    g_joinAsk.store(JoinAsk::Running);
    j.step = Joiner::Step::Begin;
    j.startMs = now;
  }
  switch (j.step) {
    case Joiner::Step::Begin: {
      if (online()) {
        g_joinAsk.store(JoinAsk::Joined);
        return;
      }
      if (WiFi.getMode() != WIFI_MODE_NULL && !g_ownWifi) {
        g_joinAsk.store(JoinAsk::Failed);
        snprintf(j.why, sizeof(j.why), "Wi-Fi is in use");
        return;
      }
      if (g_ownWifi) wifiOff("Wi-Fi off before joining again");
      {
        char what[80];
        snprintf(what, sizeof(what), "joining Wi-Fi for %s, earbud link %s", j.forWhat,
                 leaudio::radioClaimed() ? "in use" : "not in use");
        memLine(what);
      }
      j.scanMs = 0;
      leaudio::setWifiBesideLink(true);
      g_ownWifi = true;
      audio::leWifiJoinMode(true);
      fast::beforeJoin(leaudio::radioClaimed());  // 7a-18 TEST: the console's Wi-Fi set-up, earbud link not in use only
      WIFI_STORE.loadFromFile();
      const size_t saved = WIFI_STORE.getCredentialCount();
      if (saved == 0) {
        joinStepEnd(false, "no saved network");
        return;
      }
      WiFi.persistent(false);
      WiFi.mode(WIFI_STA);  // Wi-Fi's start: a moment (its calibration from flash)
      if (wifiDidNotStart()) {
        joinStepEnd(false, "Wi-Fi did not start");
        return;
      }
      j.n = 0;
      j.k = 0;
      j.quick = false;
      // 7a-24 (item 6a): the access point of the last join, straight on its channel, while its name is still saved
      // (its password read again from the store); the usual join below when that fails.
      {
        KnownAp& ap = big().known;
        const auto cred = ap.valid ? WIFI_STORE.findCredential(ap.ssid) : std::nullopt;
        if (handoff::quickJoinFirst(ap.valid, cred.has_value(), ap.failed)) {
          snprintf(j.ssid[0], sizeof(j.ssid[0]), "%s", cred->ssid.c_str());
          snprintf(j.pass[0], sizeof(j.pass[0]), "%s", cred->password.c_str());
          j.n = 1;
          j.quick = true;
          j.step = Joiner::Step::Next;
          return;
        }
      }
      joinUsual(j, saved, now);
      return;
    }
    case Joiner::Step::Scan: {
      const int16_t found = WiFi.scanComplete();
      if (found == WIFI_SCAN_RUNNING && now - j.atMs < 15000) return;
      // The saved networks heard, the strongest first (NetPlan.h joinOrder()).
      const char* names[16];
      int32_t rssi[16];
      char heard[16][33];
      int m = 0;
      for (int16_t i = 0; i < found && m < 16; i++) {
        snprintf(heard[m], sizeof(heard[m]), "%s", WiFi.SSID(i).c_str());
        if (!WIFI_STORE.findCredential(heard[m])) continue;
        names[m] = heard[m];
        rssi[m] = WiFi.RSSI(i);
        m++;
      }
      WiFi.scanDelete();
      j.scanMs = now - j.atMs;
      int order[net::kMaxJoinTries];
      const int tries = net::joinOrder(names, rssi, m, order, net::kMaxJoinTries);
      for (int t = 0; t < tries; t++) {
        if (auto cred = WIFI_STORE.findCredential(names[order[t]])) {
          snprintf(j.ssid[j.n], sizeof(j.ssid[j.n]), "%s", cred->ssid.c_str());
          snprintf(j.pass[j.n], sizeof(j.pass[j.n]), "%s", cred->password.c_str());
          j.n++;
        }
      }
      if (j.n == 0) {
        joinStepEnd(false, "no saved network in range");
        return;
      }
      j.step = Joiner::Step::Next;
      return;
    }
    case Joiner::Step::Usual:  // 7a-24: after a quick join that failed, the usual one (as Begin would choose it)
      if (now - j.atMs < 300) return;
      joinUsual(j, WIFI_STORE.getCredentialCount(), now);
      return;
    case Joiner::Step::Next:
      if (j.k >= j.n) {
        joinStepEnd(false, "no saved network joined");
        return;
      }
      WiFi.disconnect(false, true);  // Wi-Fi stays up (as net::join(), 6o-2)
      j.atMs = now;
      j.step = Joiner::Step::Settle;
      return;
    case Joiner::Step::Settle:
      if (now - j.atMs < 100) return;
      net::applyWifiHostname();  // the router lists CrossFade-Reader-<MAC>
      if (j.quick) {
        const KnownAp& ap = big().known;
        WiFi.begin(j.ssid[j.k], j.pass[j.k], ap.channel, ap.bssid);
      } else {
        WiFi.begin(j.ssid[j.k], j.pass[j.k]);
      }
      if (wifiDidNotStart()) {
        joinStepEnd(false, "Wi-Fi did not start");
        return;
      }
      j.atMs = now;
      j.step = Joiner::Step::Wait;
      return;
    case Joiner::Step::Wait:
      if (WiFi.status() == WL_CONNECTED) {
        joinStepEnd(true, "");
        return;
      }
      if (j.quick) {
        // 7a-24: not there in time, or refused (after a moment: a status left from before the begin is not its
        // answer): the access point is not tried straight again until a join succeeds; the usual join follows.
        const wl_status_t st = WiFi.status();
        const bool refused = now - j.atMs >= 1000 && (st == WL_CONNECT_FAILED || st == WL_NO_SSID_AVAIL);
        if (!handoff::quickJoinOver(now - j.atMs, refused)) return;
        audio::log::line("radio: Wi-Fi join straight to the last access point: not joined in %lu ms%s: the step by "
                         "step join follows",
                         static_cast<unsigned long>(now - j.atMs), refused ? " (refused)" : "");
        big().known.failed = true;
        j.quick = false;
        WiFi.disconnect(false, true);  // Wi-Fi stays up; the usual join begins a moment later (Usual)
        j.atMs = now;
        j.step = Joiner::Step::Usual;
        return;
      }
      if (now - j.atMs < net::kJoinTimeoutMs) return;
      audio::log::line("radio: Wi-Fi join for a download: \"%s\" not joined in %lu ms", j.ssid[j.k],
                       static_cast<unsigned long>(now - j.atMs));
      j.k++;
      j.step = Joiner::Step::Next;
      return;
  }
}

// The download task: Wi-Fi joined by the main task (above). cut: asked while it waits. False: error says why.
bool joinForTask(char* error, const size_t errorCap, const char* (*cut)()) {
  if (online()) return true;
  JoinAsk ask = g_joinAsk.load();
  if (ask != JoinAsk::Wanted && ask != JoinAsk::Running) {
    big().joiner.forWhat = "a download";
    g_joinAsk.store(JoinAsk::Wanted);
  }
  for (;;) {
    ask = g_joinAsk.load();
    if (ask == JoinAsk::Joined || ask == JoinAsk::Failed) break;
    // 7a-20: a station or Find waiting on the same join may have taken its end: joined, or asked again.
    if (ask == JoinAsk::None) {
      if (online()) return true;
      g_joinAsk.store(JoinAsk::Wanted);
    }
    if (cut && cut()) {
      snprintf(error, errorCap, "cut");
      return false;  // the join goes on on the main task; Wi-Fi follows the 3-minute rule after it
    }
    delay(50);
  }
  g_joinAsk.store(JoinAsk::None);
  if (ask == JoinAsk::Joined && online()) return true;
  snprintf(error, errorCap, "%s", ask == JoinAsk::Joined ? "Wi-Fi dropped" : big().joiner.why);
  return false;
}

// A network session runs on the radio's Wi-Fi: Podcasts' restart-based one, or 7a-18 a download on the download task
// (BackgroundTask.h), which may be between two files or waiting for a join. Its Wi-Fi is not given away meanwhile.
bool netBusy() { return net::running() || bg::busy() || g_joinAsk.load() != JoinAsk::None; }

// 7a-20: a join for the main task (a station, Find, the directory), never blocking the main loop: one pass, a moment
// only. A Wi-Fi that is joined is used as it is; a join under way (a download's) is waited for and used, not torn down
// and begun again (7a-19: a station threw a download's 11 s join away and joined again for 16 s, the screen frozen
// 25 s); with none, the step-by-step join is begun (loop() steps it on). station: the earbuds' stream is started
// first (streamFirstStep(): memory). Joined, Joining (ask again), or Failed (error says why).
enum class JoinNow : uint8_t { Joined, Joining, Failed };
JoinNow joinPass(const bool station, const char* forWhat, char* error, const size_t errorCap) {
  g_lastUseMs = millis();
  const bool firstBusy = station && streamFirstStep() == First::Busy;
  JoinAsk ask = g_joinAsk.load();
  switch (handoff::joinPlan(online(), ask == JoinAsk::Wanted || ask == JoinAsk::Running, firstBusy)) {
    case handoff::JoinPlan::StreamFirst:
      return JoinNow::Joining;
    case handoff::JoinPlan::Use:
      if (ask == JoinAsk::Joined) g_joinAsk.compare_exchange_strong(ask, JoinAsk::None);  // its end, taken here
      return JoinNow::Joined;
    case handoff::JoinPlan::Wait:
      g_joinMain.store(true);  // begun now even while the downloads wait for the earbud link
      return JoinNow::Joining;
    case handoff::JoinPlan::Begin:
      break;
  }
  if (ask == JoinAsk::Failed) {
    snprintf(error, errorCap, "%s", big().joiner.why[0] ? big().joiner.why : "No Wi-Fi");
    g_joinAsk.compare_exchange_strong(ask, JoinAsk::None);
    return JoinNow::Failed;
  }
  if (WiFi.getMode() != WIFI_MODE_NULL && !g_ownWifi) {
    snprintf(error, errorCap, "Wi-Fi is in use");
    return JoinNow::Failed;
  }
  big().joiner.forWhat = forWhat;
  g_joinMain.store(true);
  g_joinAsk.store(JoinAsk::Wanted);
  return JoinNow::Joining;
}

// The main task's requests (Find, the directory): the join as joinPass(), waited for here with the screen's input
// read meanwhile (cut(): a press ends the wait, the join goes on in loop(), and the screen keeps its loading state).
bool join(char* error, const size_t errorCap, const char* (*cut)() = nullptr, const bool station = false,
          const char* forWhat = "Find") {
  const uint32_t t0 = millis();
  for (;;) {
    const JoinNow j = joinPass(station, forWhat, error, errorCap);
    if (j == JoinNow::Joined) break;
    if (j == JoinNow::Failed) return false;
    joinStep();
    if (cut && cut()) {
      snprintf(error, errorCap, "cut");
      return false;
    }
    delay(20);
  }
  if (millis() - t0 >= 300) {
    audio::log::line("radio: %s waited %lu ms for Wi-Fi (its input read meanwhile)", forWhat,
                     static_cast<unsigned long>(millis() - t0));
  }
  g_lastUseMs = millis();
  return true;
}

// An advertisement break's marker sent as a title of its own (on the large network's streams setSong speaks of):
// "Spot Block", "Spot Block Start", "Spot Block End" - any case, "Spot Block" and one word more at most. Not a song.
bool spotMarker(const char* s, size_t len) {
  while (len > 0 && *s == ' ') {
    s++;
    len--;
  }
  while (len > 0 && s[len - 1] == ' ') len--;
  constexpr char kWords[] = "spot block";
  constexpr size_t kWordsLen = sizeof(kWords) - 1;
  if (len < kWordsLen || strncasecmp(s, kWords, kWordsLen) != 0) return false;
  size_t i = kWordsLen;
  if (i < len && s[i] != ' ') return false;  // "Spot Blocks...": some other words
  while (i < len && s[i] == ' ') i++;
  for (; i < len; i++) {
    if (s[i] == ' ') return false;
  }
  return true;
}

// The words a station sends about what is on, from any of its ways (ICY, ID3 tags, its list's titles).
void setSong(const char* start, const char* end) {
  char song[sizeof(g_song)];
  size_t n = 0;
  while (start < end && *start == ' ') start++;
  for (const char* q = start; q < end && n + 1 < sizeof(song); q++) song[n++] = static_cast<uint8_t>(*q) < 0x20 ? ' ' : *q;
  while (n > 0 && song[n - 1] == ' ') n--;
  song[n] = '\0';
  // Stations of one large network send 'Artist - text="Title" song_spot="M" length="00:02:34" ...': the title is
  // the quoted text; anything that is not a song (song_spot "T": an advertisement break) shows nothing.
  if (char* text = strstr(song, "text=\"")) {
    char* tEnd = strchr(text + 6, '"');
    const bool isSong = !strstr(song, "song_spot=\"T\"");
    char clean[sizeof(g_song)] = "";
    if (tEnd && isSong) {
      size_t artistLen = static_cast<size_t>(text - song);
      while (artistLen > 0 && (song[artistLen - 1] == ' ' || song[artistLen - 1] == '-')) artistLen--;
      if (artistLen > 0) {
        snprintf(clean, sizeof(clean), "%.*s - %.*s", static_cast<int>(artistLen), song, static_cast<int>(tEnd - (text + 6)), text + 6);
      } else {
        snprintf(clean, sizeof(clean), "%.*s", static_cast<int>(tEnd - (text + 6)), text + 6);
      }
    }
    snprintf(song, sizeof(song), "%s", clean);
    n = strlen(song);
  }
  // 7a: a break's marker shows nothing either, as song_spot "T" does ("Spot Block End" was shown as a song): the
  // whole title, or either half of "Artist - Title" (the text="" form above with the marker in it, or a list's title).
  if (n > 0) {
    const char* dash = strstr(song, " - ");
    const size_t artistLen = dash ? static_cast<size_t>(dash - song) : 0;
    if (spotMarker(song, n) || (dash && (spotMarker(song, artistLen) || spotMarker(dash + 3, n - artistLen - 3)))) {
      song[0] = '\0';
      n = 0;
    }
  }
  // A text that is not UTF-8 (many stations send Latin-1): its other letters are left out, not shown as noise.
  bool utf8 = true;
  for (size_t i = 0; i < n && utf8;) {
    const uint8_t c = static_cast<uint8_t>(song[i]);
    const int extra = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
    if (extra < 0 || i + static_cast<size_t>(extra) >= n + (extra ? 0 : 1)) utf8 = false;
    for (int k = 1; utf8 && k <= extra; k++) {
      if ((static_cast<uint8_t>(song[i + k]) & 0xC0) != 0x80) utf8 = false;
    }
    i += static_cast<size_t>(extra) + 1;
  }
  if (!utf8) {
    size_t w = 0;
    for (size_t i = 0; i < n; i++) {
      if (static_cast<uint8_t>(song[i]) < 0x80) song[w++] = song[i];
    }
    song[w] = '\0';
  }
  bool isNew = false;
  {
    audio::SpinLock::Guard guard(g_lock);
    if (g_hs.current(g_workGen) && strcmp(song, g_song) != 0) {
      memcpy(g_song, song, strlen(song) + 1);
      g_hs.changed = true;
      isNew = true;
    }
  }
  if (isNew) audio::log::line("radio: now on: %s", song);
}

// ---- song details a broadcaster keeps beside its streams (7a-5) ----
// The BBC's streams carry no song details; its programme service says what is on, per station name ("bbc_6music"),
// over https only. The station's name is in every BBC stream address. 7a-11: asked only while the sound plays with
// plenty buffered and between two pieces of the stream, the whole round within extras::kRoundMs (RadioExtras.h);
// every 20 s while it answers, a minute after it did not. What it said last stays until it says something new.
char g_bbc[48] = "";
extras::Pace g_bbcPace(extras::kDetailsEveryMs, extras::kDetailsAfterFailMs);

void bbcFind(const char* url) {
  g_bbc[0] = '\0';
  if (!strcasestr(url, "bbc")) return;
  const char* at = strstr(url, "bbc_");
  if (!at) return;
  size_t n = 0;
  while (n + 1 < sizeof(g_bbc) && ((at[n] >= 'a' && at[n] <= 'z') || (at[n] >= '0' && at[n] <= '9') || at[n] == '_')) {
    g_bbc[n] = at[n];
    n++;
  }
  g_bbc[n] = '\0';
  if (n < 6) g_bbc[0] = '\0';
  if (g_bbc[0]) audio::log::line("radio: song details from the BBC's programme service for %s", g_bbc);
}

// The object that is the value of `key`, anywhere in [p, end).
bool subObject(const char* p, const char* end, const char* key, const char*& objStart, const char*& objEnd) {
  char quoted[32];
  snprintf(quoted, sizeof(quoted), "\"%s\":", key);
  // The first `key` whose value is an object (the BBC's answer has "offset":0 before "offset":{...}).
  const char* at = p;
  for (;;) {
    at = strstr(at, quoted);
    if (!at || at >= end) return false;
    at += strlen(quoted);
    while (at < end && *at == ' ') at++;
    if (at < end && *at == '{') break;
  }
  int depth = 0;
  for (const char* q = at; q < end; q++) {
    if (*q == '"') {
      const char* e = json::skipString(q, end);
      if (!e) return false;
      q = e - 1;
      continue;
    }
    if (*q == '{') depth++;
    if (*q == '}' && --depth == 0) {
      objStart = at;
      objEnd = q + 1;
      return true;
    }
  }
  return false;
}

// Reader task: one round, when extrasPass() finds room for it.
void bbcPoll(const uint32_t now) {
  static char* body = nullptr;
  constexpr size_t kCap = 6 * 1024;
  if (!body) body = static_cast<char*>(heap_caps_malloc(kCap + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!body) return;
  char url[200];
  snprintf(url, sizeof(url), "https://rms.api.bbc.co.uk/v2/services/%s/segments/latest?experience=domestic&offset=0&limit=1",
           g_bbc);
  size_t n = 0;
  // The connection is kept between rounds (asked again it is a fraction of the round's time); one that went stale
  // is opened again within the same limit.
  g_api.limit.start(now, extras::kRoundMs);
  const bool ok = g_api.get(url, true);
  if (ok) {
    while (n < kCap && !g_api.overTime() && !giveWay()) {
      const int got = g_api.read(reinterpret_cast<uint8_t*>(body) + n, kCap - n);
      if (got < 0) break;
      if (got == 0) {
        delay(4);
        continue;
      }
      n += static_cast<size_t>(got);
    }
  }
  const bool answered = ok && (g_api.bodyDone() || n == kCap);
  const bool late = g_api.overTime();
  g_api.limit.clear();
  if (!ok || !g_api.bodyDone()) g_api.close();  // cut off: the connection is not used again
  if (giveWay()) {  // cut short for a command or a lease: asked again when the station is read again
    g_bbcPace.again(now);
    return;
  }
  if (!answered || n == 0) {
    g_bbcPace.failed(millis());
    audio::log::line("radio: the BBC's programme service: %s after %lu ms (HTTP %d, %u bytes); asked again in %lu s",
                     !ok    ? g_api.error
                     : late ? "the answer did not come within its time"
                            : "empty answer",
                     static_cast<unsigned long>(millis() - now), g_api.code, static_cast<unsigned>(n),
                     static_cast<unsigned long>(extras::kDetailsAfterFailMs / 1000));
    return;
  }
  g_bbcPace.answered(millis());
  body[n] = '\0';
  char artist[120] = "";
  char title[120] = "";
  char playing[8] = "";
  const char* o = nullptr;
  const char* e = nullptr;
  if (subObject(body, body + n, "offset", o, e)) json::field(o, e, "now_playing", playing, sizeof(playing));
  if (strcmp(playing, "true") == 0 && subObject(body, body + n, "titles", o, e)) {
    json::field(o, e, "primary", artist, sizeof(artist));
    json::field(o, e, "secondary", title, sizeof(title));
  }
  char song[256] = "";
  if (artist[0] && title[0]) {
    snprintf(song, sizeof(song), "%s - %s", artist, title);
  } else if (artist[0] || title[0]) {
    snprintf(song, sizeof(song), "%s", artist[0] ? artist : title);
  }
  // 7a-20: every answer says what came of it (7a-19: 6 Music's request connected and nothing was said after).
  audio::log::line("radio: the BBC's programme service answered in %lu ms (HTTP %d, %u bytes%s): %s%s%s",
                   static_cast<unsigned long>(millis() - now), g_api.code, static_cast<unsigned>(n),
                   n == kCap ? ", cut at the buffer's end" : "",
                   song[0]                        ? "shown \""
                   : strcmp(playing, "true") != 0 ? (playing[0] ? "no song playing now (the programme talks)"
                                                                : "no \"now_playing\" in it (not parsed)")
                                                  : "a song playing but no titles in it (not parsed)",
                   song, song[0] ? "\"" : "");
  setSong(song, song + strlen(song));  // "" between two songs: the programme talks
}

// "StreamTitle='Artist - Title';StreamUrl='';"
void metaDone() {
  g_meta[g_metaFill < sizeof(g_meta) ? g_metaFill : sizeof(g_meta) - 1] = '\0';
  const char* start = strstr(g_meta, "StreamTitle='");
  if (!start) return;
  start += 13;
  const char* end = strstr(start, "';");
  if (!end) end = start + strlen(start);
  setSong(start, end);
}

// ---- ID3 tags (HLS): TIT2 the title, TPE1 the artist ----
void utf8Put(char* out, size_t& w, const size_t cap, const uint32_t c) {
  if (c < 0x80) {
    if (w + 1 < cap) out[w++] = static_cast<char>(c);
  } else if (c < 0x800) {
    if (w + 2 < cap) {
      out[w++] = static_cast<char>(0xC0 | (c >> 6));
      out[w++] = static_cast<char>(0x80 | (c & 0x3F));
    }
  } else if (w + 3 < cap) {
    out[w++] = static_cast<char>(0xE0 | (c >> 12));
    out[w++] = static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    out[w++] = static_cast<char>(0x80 | (c & 0x3F));
  }
}

// A text frame's body (its first byte says how it is written) as UTF-8.
void id3Text(const uint8_t* p, size_t n, char* out, const size_t cap) {
  size_t w = 0;
  out[0] = '\0';
  if (n < 2) return;
  const uint8_t enc = p[0];
  p++;
  n--;
  if (enc == 0) {
    for (size_t i = 0; i < n && p[i]; i++) utf8Put(out, w, cap, p[i]);
  } else if (enc == 3) {
    for (size_t i = 0; i < n && p[i] && w + 1 < cap; i++) out[w++] = static_cast<char>(p[i]);
  } else {
    bool big = enc == 2;
    size_t i = 0;
    if (n >= 2 && p[0] == 0xFF && p[1] == 0xFE) {
      big = false;
      i = 2;
    } else if (n >= 2 && p[0] == 0xFE && p[1] == 0xFF) {
      big = true;
      i = 2;
    }
    for (; i + 1 < n; i += 2) {
      const uint32_t c = big ? (static_cast<uint32_t>(p[i]) << 8) | p[i + 1] : (static_cast<uint32_t>(p[i + 1]) << 8) | p[i];
      if (c == 0) break;
      if (c >= 0xD800 && c <= 0xDFFF) continue;  // outside the first plane: left out
      utf8Put(out, w, cap, c);
    }
  }
  out[w] = '\0';
}

uint32_t id3Size(const uint8_t* p, const bool safe) {
  return safe ? (static_cast<uint32_t>(p[0] & 0x7F) << 21) | (static_cast<uint32_t>(p[1] & 0x7F) << 14) |
                    (static_cast<uint32_t>(p[2] & 0x7F) << 7) | (p[3] & 0x7F)
              : (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
                    (static_cast<uint32_t>(p[2]) << 8) | p[3];
}

// The whole tag's length when d starts one (0: it does not).
uint32_t id3Whole(const uint8_t* d, const size_t n) {
  if (n < 10 || d[0] != 'I' || d[1] != 'D' || d[2] != '3') return 0;
  return id3Size(d + 6, true) + 10;
}

void id3Parse(const uint8_t* d, size_t n) {
  const uint32_t whole = id3Whole(d, n);
  if (whole == 0 || d[3] < 3 || d[3] > 4) return;
  const bool v4 = d[3] == 4;
  if (n > whole) n = whole;
  size_t at = 10;
  if (d[5] & 0x40) {  // an extended header first
    if (at + 4 > n) return;
    at += v4 ? id3Size(d + at, true) : id3Size(d + at, false) + 4;
  }
  char title[100] = "";
  char artist[100] = "";
  while (at + 10 <= n && d[at] != 0) {
    const uint8_t* f = d + at;
    const uint32_t size = id3Size(f + 4, v4);
    if (size == 0 || at + 10 + size > n) break;
    if (memcmp(f, "TIT2", 4) == 0) id3Text(f + 10, size, title, sizeof(title));
    if (memcmp(f, "TPE1", 4) == 0) id3Text(f + 10, size, artist, sizeof(artist));
    at += 10 + size;
  }
  if (!title[0]) return;
  char line[210];
  if (artist[0]) {
    snprintf(line, sizeof(line), "%s - %s", artist, title);
  } else {
    snprintf(line, sizeof(line), "%s", title);
  }
  setSong(line, line + strlen(line));
}

// What a list says of a piece after "#EXTINF:6.0," - a plain "Artist - Title", or title="..." and artist="...".
void listTitle(const char* text) {
  while (*text == ' ') text++;
  if (strlen(text) < 3 || strcasecmp(text, "no desc") == 0 || strcasecmp(text, g_station.name) == 0) return;
  const char* t = strcasestr(text, "title=\"");
  if (!t) {
    if (strchr(text, '=')) return;  // some other marks: not words to show
    setSong(text, text + strlen(text));
    return;
  }
  t += 7;
  const char* tEnd = strchr(t, '"');
  if (!tEnd || tEnd == t) return;
  char line[210];
  const char* a = strcasestr(text, "artist=\"");
  const char* aEnd = a ? strchr(a + 8, '"') : nullptr;
  if (a && aEnd && aEnd > a + 8) {
    snprintf(line, sizeof(line), "%.*s - %.*s", static_cast<int>(aEnd - (a + 8)), a + 8, static_cast<int>(tEnd - t), t);
  } else {
    snprintf(line, sizeof(line), "%.*s", static_cast<int>(tEnd - t), t);
  }
  setSong(line, line + strlen(line));
}

// ---- The stream's bytes ----
void tsPacket(const uint8_t* p) {
  const int pid = ((p[1] & 0x1F) << 8) | p[2];
  const int field = (p[3] >> 4) & 3;
  if (!(field & 1)) return;
  uint32_t off = 4;
  if (field & 2) off += 1u + p[4];
  if (off >= 188) return;
  const uint8_t* pay = p + off;
  uint32_t n = 188 - off;
  if (p[1] & 0x40) {
    if (n < 9 || pay[0] != 0 || pay[1] != 0 || pay[2] != 1) return;
    if (g_audioPid < 0 && pay[3] >= 0xC0 && pay[3] <= 0xDF) g_audioPid = pid;
    const uint32_t skip = 9u + pay[8];
    if (skip >= n) return;
    if (pid != g_audioPid) {
      // 7a-2: a private stream whose packet starts an ID3 tag is the station's words about the song.
      if (pay[3] != 0xBD || n - skip < 10 || memcmp(pay + skip, "ID3", 3) != 0) {
        if (pid == g_tagPid) g_id3Fill = 0;
        return;
      }
      g_tagPid = pid;
      g_id3Fill = 0;
    }
    pay += skip;
    n -= skip;
  } else if (pid != g_audioPid && !(pid == g_tagPid && g_id3Fill > 0)) {
    return;
  }
  if (pid == g_audioPid) {
    g_ring.write(pay, n);
    return;
  }
  const uint32_t take = n < sizeof(g_id3) - g_id3Fill ? n : sizeof(g_id3) - g_id3Fill;
  memcpy(g_id3 + g_id3Fill, pay, take);
  g_id3Fill += take;
  const uint32_t whole = id3Whole(g_id3, g_id3Fill);
  if (g_id3Fill >= whole || g_id3Fill == sizeof(g_id3)) {
    id3Parse(g_id3, g_id3Fill);
    g_id3Fill = 0;
  }
}

void tsFeed(const uint8_t* d, uint32_t n) {
  while (n > 0) {
    if (g_tsFill == 0 && d[0] != 0x47) {
      d++;
      n--;
      continue;
    }
    const uint32_t take = n < 188 - g_tsFill ? n : 188 - g_tsFill;
    memcpy(g_ts + g_tsFill, d, take);
    g_tsFill += take;
    d += take;
    n -= take;
    if (g_tsFill == 188) {
      tsPacket(g_ts);
      g_tsFill = 0;
    }
  }
}

// 7a-28: a direct station's sound to the ring, through the splice while it looks for where the ring left off.
void directSound(const uint8_t* d, const uint32_t n) {
  if (!g_splice.searching()) {
    g_ring.write(d, n);
    return;
  }
  g_splice.feed(d, n, [](const uint8_t* p, const size_t k) { g_ring.write(p, static_cast<uint32_t>(k)); });
}

// A direct stream's bytes: the sound to the ring, the station's words taken out (7a-28: before the splice looks).
void directFeed(const uint8_t* d, uint32_t n) {
  if (g_http.metaInt <= 0) {
    directSound(d, n);
    return;
  }
  while (n > 0) {
    if (g_metaLength) {
      g_metaSize = static_cast<uint32_t>(d[0]) * 16;
      g_metaFill = 0;
      g_metaLength = false;
      d++;
      n--;
      if (g_metaSize == 0) g_metaLeft = static_cast<uint32_t>(g_http.metaInt);
      continue;
    }
    if (g_metaSize > 0) {
      const uint32_t take = n < g_metaSize ? n : g_metaSize;
      for (uint32_t i = 0; i < take; i++) {
        if (g_metaFill + 1 < sizeof(g_meta)) g_meta[g_metaFill++] = static_cast<char>(d[i]);
      }
      g_metaSize -= take;
      d += take;
      n -= take;
      if (g_metaSize == 0) {
        metaDone();
        g_metaLeft = static_cast<uint32_t>(g_http.metaInt);
      }
      continue;
    }
    const uint32_t take = n < g_metaLeft ? n : g_metaLeft;
    directSound(d, take);
    g_metaLeft -= take;
    d += take;
    n -= take;
    if (g_metaLeft == 0) g_metaLength = true;
  }
}

// Reader task.
void fail(const char* why) {
  audio::log::line("radio: %s: given up (%s)", g_station.name, why);
  g_http.close();
  logoDrop();
  {
    audio::SpinLock::Guard guard(g_lock);
    if (g_hs.fail(g_workGen)) g_ring.close();
  }
  g_lastUseMs = millis();
}

// Reader task.
void retry(const char* why) {
  g_http.close();
  g_pieceOpen = false;
  if (millis() - g_goodSinceMs > 30000 && g_goodSinceMs != 0) g_retries = 0;
  g_goodSinceMs = 0;
  if (++g_retries > kMaxRetries) {
    fail(why);
    return;
  }
  audio::log::line("radio: %s; trying again (%d of %d)", why, g_retries, kMaxRetries);
  g_waitUntilMs = millis() + kRetryMs;
  commit(Stage::Wait);
}

// Reader task: a read brought bytes (`now`: the pass's start).
void readDone(const uint32_t now) {
  if (static_cast<int32_t>(now - g_readMarkMs) > static_cast<int32_t>(g_gapMaxMs)) g_gapMaxMs = now - g_readMarkMs;
  g_readMarkMs = now;
}

// An address named in a list, against the list's own (RadioHls.h). False: it would be over `cap` (7a-13: said in the
// log, and nothing is cut short).
bool resolve(const char* base, const char* name, char* out, const size_t cap) {
  size_t needed = 0;
  if (hls::resolve(base, name, out, cap, needed)) return true;
  tooLongLine(needed);
  return false;
}

// Reads the whole (small) body of g_http into g_list. False: nothing came.
bool readList() {
  size_t n = 0;
  const uint32_t deadline = millis() + kHeadTimeoutMs;
  while (n < kListMax && static_cast<int32_t>(deadline - millis()) > 0 && !giveWay()) {
    const int got = g_http.read(reinterpret_cast<uint8_t*>(g_list) + n, kListMax - n);
    if (got < 0) break;
    if (got == 0) {
      delay(4);
      continue;
    }
    n += static_cast<size_t>(got);
  }
  if (!g_http.bodyDone()) g_http.close();  // cut off: the connection is not used again
  g_list[n] = '\0';
  if (n == kListMax) {
    if (char* lastLine = strrchr(g_list, '\n')) *lastLine = '\0';
  }
  return n > 0 && !giveWay();  // a list cut short for a command or a lease is not read
}

// The station's list read again. 1: g_pieceUrl is the next piece; 0: nothing new yet; -1: it could not be read;
// -2: a list this build cannot play.
// A stream address that names its own bit rate ("...isml/name-audio=320000.m3u8", how Unified Streaming servers
// such as the BBC's write them): over 128 kbit/s, the 96 kbit/s stream of the same station is asked for instead.
// (7a-5: 320 kbit/s came at 35 KB/s beside the earbuds where it needs 43, and the sound stopped to refill.)
void lighter(char* url) {
  if (!strstr(url, ".isml/")) return;
  for (const char* mark : {"audio%3d", "audio%3D", "audio="}) {
    char* at = strstr(url, mark);
    if (!at) continue;
    char* digits = at + strlen(mark);
    char* after = digits;
    const long rate = strtol(digits, &after, 10);
    if (after == digits || rate <= 128000) return;
    // "96000" is shorter than the rate it replaces (over 128000): the rest of the address moves up, whole.
    memmove(digits + 5, after, strlen(after) + 1);
    memcpy(digits, "96000", 5);
    audio::log::line("radio: the station's %ld bit/s stream is asked for at 96000", rate);
    return;
  }
}

// A station this build cannot play, by what g_http's last get() said (an address over kAddressMax: 7a-13).
bool cannotPlay() { return strcmp(g_http.error, "needs https") == 0 || strcmp(g_http.error, "address too long") == 0; }

int nextPiece() {
  for (int hop = 0; hop < 3; hop++) {
    if (!g_http.get(g_listUrl, true)) return cannotPlay() ? -2 : -1;
    if (!readList()) return -1;
    if (!strstr(g_list, "#EXT-X-STREAM-INF")) break;
    // A list of lists (one per quality): the best one at or under 128 kbit/s, else the smallest. (best: a line of
    // g_list, read until the list is asked for again.)
    const char* best = nullptr;
    long bestRate = 0;
    long rate = 0;
    char* save = nullptr;
    for (char* line = strtok_r(g_list, "\n", &save); line; line = strtok_r(nullptr, "\n", &save)) {
      for (size_t len = strlen(line); len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' '); len--) line[len - 1] = '\0';
      if (strncmp(line, "#EXT-X-STREAM-INF", 17) == 0) {
        const char* b = strstr(line, "BANDWIDTH=");
        rate = b ? atol(b + 10) : 1;
        continue;
      }
      if (line[0] == '#' || line[0] == '\0' || rate == 0) continue;
      const bool fits = rate <= 140000;
      const bool bestFits = bestRate != 0 && bestRate <= 140000;
      if (bestRate == 0 || (fits && (!bestFits || rate > bestRate)) || (!fits && !bestFits && rate < bestRate)) {
        bestRate = rate;
        best = line;
      }
      rate = 0;
    }
    if (!best) return -2;
    char* next = big().nextUrl;
    if (!resolve(g_listUrl, best, next, sizeof(big().nextUrl)) || !isHttp(next)) return -2;
    memcpy(g_listUrl, next, strlen(next) + 1);  // the same size: it fits
    if (!g_bbc[0]) bbcFind(g_listUrl);
    audio::log::line("radio: the station's list names %ld bit/s", bestRate);
    if (bestRate > 0) {
      g_rateKnown = true;
      g_startBytes = static_cast<uint32_t>(bestRate / 8) * kStartSeconds;
      g_holdBytes = static_cast<uint32_t>(bestRate / 8) * 45;
    }
  }
  if (strstr(g_list, "#EXT-X-MAP") || strstr(g_list, "#EXT-X-KEY:METHOD=AES")) return -2;  // MP4 pieces, or locked ones
  constexpr int kMaxPieces = 48;
  const char* names[kMaxPieces];
  const char* titles[kMaxPieces];
  const char* title = nullptr;
  uint32_t lengths[kMaxPieces];
  uint32_t length = 0;
  int count = 0;
  uint64_t first = 0;
  char* save = nullptr;
  for (char* line = strtok_r(g_list, "\n", &save); line; line = strtok_r(nullptr, "\n", &save)) {
    for (size_t len = strlen(line); len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' '); len--) line[len - 1] = '\0';
    if (strncmp(line, "#EXT-X-MEDIA-SEQUENCE:", 22) == 0) first = strtoull(line + 22, nullptr, 10);
    if (strncmp(line, "#EXTINF:", 8) == 0) {
      const char* comma = strchr(line, ',');
      title = comma ? comma + 1 : nullptr;
      length = static_cast<uint32_t>(atof(line + 8) * 1000);
    }
    if (line[0] == '#' || line[0] == '\0') continue;
    if (count < kMaxPieces) {
      titles[count] = title;
      lengths[count] = length;
      names[count++] = line;
    }
    title = nullptr;
  }
  if (count == 0) return -1;
  // 7a-13: numbers that start again (a new listening session, RadioHls.h): the list is followed as a new one.
  if (g_haveSeq && hls::startedOver(g_nextSeq, first, count)) {
    audio::log::line("radio: the station's list numbers its pieces from %lu again (%lu was next): followed from there",
                     static_cast<unsigned long>(first), static_cast<unsigned long>(g_nextSeq));
    g_haveSeq = false;
  }
  if (!g_haveSeq) {
    g_nextSeq = first + static_cast<uint64_t>(count > 3 ? count - 3 : 0);  // three pieces back: sound to start with
    g_haveSeq = true;
  }
  if (g_nextSeq < first) {
    audio::log::line("radio: fell behind the station: %lu pieces skipped", static_cast<unsigned long>(first - g_nextSeq));
    g_nextSeq = first;
  }
  if (g_nextSeq >= first + static_cast<uint64_t>(count)) return 0;
  if (!resolve(g_listUrl, names[g_nextSeq - first], g_pieceUrl, sizeof(g_pieceUrl)) || !isHttp(g_pieceUrl)) return -2;
  if (titles[g_nextSeq - first]) listTitle(titles[g_nextSeq - first]);
  g_nextPieceMs = lengths[g_nextSeq - first];
  return 1;
}

// Opens the station's address. The answer says what it is: a list (HLS) or the sound itself.
bool openStation(const bool fresh) {
  g_http.close();
  g_splice.off();
  g_metaLeft = g_metaSize = g_metaFill = 0;
  g_metaLength = false;
  if (fresh) g_haveSeq = false;  // opened again after trouble: the list is followed on from where it was
  g_pieceOpen = false;
  g_tsFill = 0;
  g_audioPid = -1;
  g_tagPid = -1;
  g_id3Fill = 0;
  g_listFails = 0;
  big().pieceFails = 0;
  const uint32_t rate = g_station.bitrate >= 24 && g_station.bitrate <= 320 ? g_station.bitrate : 128;
  g_startBytes = std::max<uint32_t>(rate * 125 * kStartSeconds, 24 * 1024);
  g_holdBytes = rate * 125 * 45;
  const char* dot = strrchr(g_station.url, '.');
  const bool namedList = dot && (strncasecmp(dot, ".m3u8", 5) == 0);
  if (fresh) big().piecesKnown = false;  // a station in pieces says its codec with its first piece (readPiece())
  if (g_station.hls || namedList) {
    g_kind = Kind::Hls;
    if (fresh) g_mp3 = false;
    snprintf(g_listUrl, sizeof(g_listUrl), "%s", g_station.url);
    lighter(g_listUrl);
    g_nextPollMs = millis();
    return true;
  }
  if (!g_http.get(g_station.url, false, "Icy-MetaData: 1\r\n")) {
    audio::log::line("radio: %s: %s", g_station.name, g_http.error);
    return false;
  }
  if (strcasestr(g_http.type, "mpegurl")) {  // a list after all
    g_http.close();
    g_kind = Kind::Hls;
    if (fresh) g_mp3 = false;
    snprintf(g_listUrl, sizeof(g_listUrl), "%s", g_station.url);
    lighter(g_listUrl);
    g_nextPollMs = millis();
    return true;
  }
  g_kind = Kind::Direct;
  if (strcasestr(g_http.type, "aac")) {
    g_mp3 = false;
  } else if (strcasestr(g_http.type, "mpeg") || strcasestr(g_http.type, "mp3")) {
    g_mp3 = true;
  } else {
    g_mp3 = strncasecmp(g_station.codec, "AAC", 3) != 0;
  }
  g_metaLeft = g_http.metaInt > 0 ? static_cast<uint32_t>(g_http.metaInt) : 0;
  audio::log::line("radio: %s open: %s, %s, the station's words %s", g_station.name, g_http.type, g_mp3 ? "MP3" : "AAC",
                   g_http.metaInt > 0 ? "sent" : "not sent");
  // 7a-28: opened again with its sound from before in the ring (after a borrow, a lease or a retry; never a first
  // open, whose ring was emptied, nor a station in pieces): the new connection's repeat of it is looked for and left out.
  if (!fresh) {
    uint8_t probe[splice::kProbeBytes];
    if (!g_spliceHold) {
      g_spliceHold = static_cast<uint8_t*>(heap_caps_malloc(splice::kMaxBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    if (g_spliceHold && g_ring.last(probe, sizeof(probe))) {
      const uint32_t perSecond = g_startBytes.load() / kStartSeconds;
      const size_t room = g_ring.room() > kChunk ? g_ring.room() - kChunk : 0;
      g_splice.arm(probe, sizeof(probe), g_spliceHold, splice::capFor(perSecond, room));
      g_spliceAtMs = millis();
    }
  }
  return true;
}

// 7a-28, reader task: the splice's end, said once per reopen; given up when it has looked too long or the station's
// bytes in the ring run low (what came goes on whole, as before).
void spliceTick() {
  if (!g_splice.searching()) return;
  const uint32_t perSecond = std::max<uint32_t>(g_startBytes.load() / kStartSeconds, 1);
  // The sound in hand as stationSound() reads it (both rings count their own fill atomically).
  audio::Output& out = audio::Output::get();
  const uint32_t rate = out.leRate() ? out.leRate() : 48000;
  const uint32_t inHandMs =
      static_cast<uint32_t>(static_cast<uint64_t>(out.ring().available()) * 1000 / (rate * 4)) +
      static_cast<uint32_t>(static_cast<uint64_t>(g_ring.fill()) * 1000 / perSecond);
  if (millis() - g_spliceAtMs >= splice::kMaxSearchMs || inHandMs < splice::kLowInHandMs) {
    g_splice.giveUp([](const uint8_t* p, const size_t k) { g_ring.write(p, static_cast<uint32_t>(k)); });
  }
}
void spliceSaid(const splice::State was) {
  if (was != splice::State::Searching || g_splice.searching()) return;
  const uint32_t perSecond = std::max<uint32_t>(g_startBytes.load() / kStartSeconds, 1);
  if (g_splice.state() == splice::State::Matched) {
    audio::log::line("radio: %s open again: %lu bytes it sent again were left out (%lu ms): the sound goes on where "
                     "it left off",
                     g_station.name, static_cast<unsigned long>(g_splice.dropped()),
                     static_cast<unsigned long>(static_cast<uint64_t>(g_splice.dropped()) * 1000 / perSecond));
  } else {
    audio::log::line("radio: %s open again: no overlap found in %lu bytes%s: all of it kept",
                     g_station.name, static_cast<unsigned long>(g_splice.held()),
                     g_splice.state() == splice::State::GaveUp ? " (looked as long as the sound in hand allowed)" : "");
  }
}

// Reader task, 7a-13: a station in pieces says what its sound is with its first piece, before any of its sound is in
// the ring, so the player (which starts at the start level) opens the decoder for it. Pieces in a transport stream
// are AAC as before; others are told by the first frame header after their ID3 tag (RadioHls.h PieceStart).
void piecesAre(const hls::Codec codec, const bool ts) {
  big().piecesKnown = true;
  g_mp3 = codec == hls::Codec::Mp3;
  const char* what = "AAC (no frame header at their start)";
  if (ts) {
    what = "AAC in a transport stream";
  } else if (codec == hls::Codec::Mp3) {
    what = "MP3";
  } else if (codec == hls::Codec::Aac) {
    what = "AAC";
  }
  audio::log::line("radio: the station's pieces are %s", what);
}

// Reader task: a piece's sound (its ID3 tag left out), into the ring; the station's codec first, from its first piece.
void pieceSound(const uint8_t* p, const size_t n) {
  if (!big().piecesKnown) piecesAre(big().pieceStart.codec(), false);
  g_ring.write(p, static_cast<uint32_t>(n));
}

// Reader task: a direct stream's bytes that have come, into the ring. False: the station closed the stream.
bool readDirect(const uint32_t now) {
  {
    const splice::State was = g_splice.state();  // 7a-28: a search with nothing coming ends on time too
    spliceTick();
    spliceSaid(was);
  }
  for (int i = 0; i < kReadsPerPass; i++) {
    if (g_ring.room() < kChunk) {
      g_readMarkMs = now;  // full: no bytes are wanted, so no gap is counted
      break;
    }
    const int got = g_http.read(g_buf, kChunk);
    if (got < 0) return false;
    if (got == 0) break;
    readDone(now);
    const splice::State was = g_splice.state();
    directFeed(g_buf, static_cast<uint32_t>(got));
    spliceTick();
    spliceSaid(was);
    g_windowBytes += static_cast<uint32_t>(got);
    g_lastDataMs = now;
    if (g_goodSinceMs == 0) g_goodSinceMs = now;
  }
  return true;
}

// Reader task: the open piece's bytes that have come, into the ring; at its end the next one is due.
void readPiece(const uint32_t now) {
  for (int i = 0; i < kReadsPerPass && g_pieceOpen; i++) {
    if (g_ring.room() < kChunk + 188) {
      g_readMarkMs = now;
      break;
    }
    const int got = g_http.read(g_buf, kChunk);
    if (got < 0) {
      if (g_pieceKindKnown && !g_pieceTs) big().pieceStart.end(pieceSound);  // a piece of under 10 bytes
      g_pieceOpen = false;
      g_nextSeq++;
      g_nextPollMs = now;
      // A list that named no rate: the first whole piece says it (its bytes over its seconds).
      if (!g_rateKnown && g_pieceMs >= 1000 && g_pieceBytes > 8000) {
        g_rateKnown = true;
        const uint32_t perSecond = static_cast<uint32_t>(static_cast<uint64_t>(g_pieceBytes) * 1000 / g_pieceMs);
        g_startBytes = perSecond * kStartSeconds;
        g_holdBytes = std::min<uint32_t>(perSecond * 45, kRingBytes - 64 * 1024);
        audio::log::line("radio: the station comes at %lu B/s (a piece of %lu bytes for %lu ms)",
                         static_cast<unsigned long>(perSecond), static_cast<unsigned long>(g_pieceBytes),
                         static_cast<unsigned long>(g_pieceMs));
      }
      break;
    }
    if (got == 0) break;
    readDone(now);
    g_pieceBytes += static_cast<uint32_t>(got);
    if (!g_pieceKindKnown) {
      g_pieceKindKnown = true;
      g_pieceTs = hls::transportStream(g_buf[0]);
      if (!g_pieceTs) id3Parse(g_buf, static_cast<size_t>(got));
      if (g_pieceTs && !big().piecesKnown) piecesAre(hls::Codec::Aac, true);
    }
    if (g_pieceTs) {
      tsFeed(g_buf, static_cast<uint32_t>(got));
    } else {
      big().pieceStart.feed(g_buf, static_cast<size_t>(got), pieceSound);
    }
    g_windowBytes += static_cast<uint32_t>(got);
    g_lastDataMs = now;
    if (g_goodSinceMs == 0) g_goodSinceMs = now;
  }
}

// Reader task, 7a-13: while a logo's round waits for its connect or its answer (RadioDevice's Http::waiting), the
// station's bytes that have come are read on, so its connection stays alive and the buffer keeps filling. Nothing
// new is asked of the network here (no list, no piece), and trouble with the station is left to the next pump().
void readOn() {
  const uint32_t now = millis();
  if (g_kind == Kind::Direct) {
    readDirect(now);
  } else {
    readPiece(now);
  }
}

// Reader task, 7a-13: a piece that would not open. Said at most every kPieceFailLogMs; after kPieceFailsMax in a row
// the station is opened again (the retry path), instead of its list being asked for again and again.
void pieceFailed(const uint32_t now) {
  Big& b = big();
  b.pieceFails++;
  if (b.pieceFails == 1 || now - b.pieceFailLogMs >= kPieceFailLogMs) {
    b.pieceFailLogMs = now;
    audio::log::line("radio: a piece could not be opened: %s (%d in a row)", g_http.error, b.pieceFails);
  }
  if (b.pieceFails >= kPieceFailsMax) {
    b.pieceFails = 0;
    retry("its pieces could not be opened");
  }
}

// Reader task: reads what has come. Every pass while a station is read, and while a lease waits for a piece's end.
void pump() {
  const uint32_t now = millis();
  if (g_kind == Kind::Direct) {
    if (!readDirect(now)) {
      retry("the station closed the stream");
      return;
    }
    if (g_ring.room() >= kChunk && now - g_lastDataMs >= kStallMs) retry("nothing came for 10 s");
    return;
  }
  if (g_pieceOpen) {
    readPiece(now);
    if (g_pieceOpen && g_ring.room() >= kChunk + 188 && now - g_lastDataMs >= kStallMs) {
      audio::log::line("radio: a piece stalled; the next one is asked for");
      g_http.close();
      g_pieceOpen = false;
      g_nextSeq++;
      g_nextPollMs = now;
    }
    return;
  }
  if (g_ring.fill() >= g_holdBytes || static_cast<int32_t>(now - g_nextPollMs) < 0) return;
  const int next = nextPiece();
  g_nextPollMs = millis() + kPollMs;
  if (giveWay()) return;  // cut short for a command or a lease: not the list's fault
  if (next == -2) {
    fail("a kind of station this build cannot play");
    return;
  }
  if (next < 0) {
    if (++g_listFails >= 6) retry("the station's list could not be read");
    return;
  }
  g_listFails = 0;
  if (next == 1) {
    bool opened = g_http.get(g_pieceUrl, true);
    // 7a-24 (item 6b): the first piece since the station opened got no answer: asked again at once, once, on a new
    // connection (handoff::pieceAgainAtOnce()), not after the list's next look.
    if (!opened && !giveWay() &&
        handoff::pieceAgainAtOnce(!g_pieceSinceOpen, g_pieceAgainDone, strncmp(g_http.error, "no answer", 9) == 0)) {
      g_pieceAgainDone = true;
      audio::log::line("radio: the first piece got no answer (%s): asked again at once, on a new connection",
                       g_http.error);
      g_http.close();
      opened = g_http.get(g_pieceUrl, true);
      audio::log::line("radio: the first piece asked again: %s", opened ? "it came" : g_http.error);
    }
    if (opened) {
      g_pieceSinceOpen = true;
      g_pieceOpen = true;
      g_pieceBytes = 0;
      g_pieceMs = g_nextPieceMs;
      g_pieceKindKnown = false;
      big().pieceStart.begin();
      g_tsFill = 0;
      g_lastDataMs = g_readMarkMs = millis();
      big().pieceFails = 0;
    } else if (giveWay()) {
      // left for a command or a lease: not the piece's fault
    } else if (strcmp(g_http.error, "needs https") == 0) {
      fail("its pieces need https");
    } else if (cannotPlay()) {
      fail("a kind of station this build cannot play");
    } else {
      pieceFailed(millis());
    }
  }
}

// ---- Logos ----
uint32_t hashOf(const char* s) {
  uint32_t h = 2166136261u;
  for (; *s; s++) {
    h ^= static_cast<uint8_t>(*s);
    h *= 16777619u;
  }
  return h;
}

void logoPath(const Station& s, const char* ext, char* out, const size_t cap) {
  snprintf(out, cap, "%s/%08lx.%s", kLogoDir, static_cast<unsigned long>(hashOf(s.id[0] ? s.id : s.url)), ext);
}

// Reader task: the logo is on the card; the main task makes its picture (logoPicture()).
void logoReady(const bool fetched) {
  audio::SpinLock::Guard guard(g_lock);
  g_hs.logoReady(g_workGen, fetched);
}

// The station's picture (7a-11: sound first). Looked for on the card before the stream opens, and shown at once when
// it is there. One that is not is fetched beside the stream (RadioExtras.h): 7a-13, first while the station fills
// before the player starts (the station read on through the logo's connect), else once the sound plays with plenty
// buffered. Asked for within one round's time, its body read a slice at a time after the station's own reads of each
// pass, into PSRAM, and put on the card whole. Until 7a-10 it was fetched before the stream opened: 15 s of silence for
// a logo of 380 KB that did not even arrive whole. Over extras::kLogoMaxBytes, or not a JPEG or PNG, the radio sign
// stays, and a mark on the card says so, so it is not asked for again at every play.
struct LogoJob {
  bool wanted = false;      // not on the card, an http(s) address, no mark against it
  bool reading = false;     // its body is being read
  uint8_t* body = nullptr;  // PSRAM, kLogoMaxBytes + 1, while it is read
  uint32_t total = 0;
  uint32_t startedMs = 0;
  int tries = 0;
};
LogoJob g_logo;
extras::Pace g_logoPace(0, extras::kLogoAfterFailMs);

// Reader task: the connection closed and the body's memory given back.
void logoDrop() {
  if (g_logo.reading) g_api.close();
  g_logo.reading = false;
  if (g_logo.body) {
    heap_caps_free(g_logo.body);
    g_logo.body = nullptr;
  }
}

// Reader task: a body being read is cut short by a lease or a drop of Wi-Fi: not the logo's fault, asked for again
// once the station is read again.
void logoCut() {
  if (g_logo.reading) g_logoPace.again(millis());
  logoDrop();
}

// 7a-19: "nop" (until now "no"): a logo marked not a picture by an older build (an ICO among them) is asked for once
// more, now that an ICO's picture is kept.
constexpr const char* kNotPictureMark = "nop";

void logoMark(const Station& s, const char* ext) {
  Storage.mkdir(kLogoDir);
  char mark[96];
  logoPath(s, ext, mark, sizeof(mark));
  HalFile f = Storage.open(mark, O_WRONLY | O_CREAT | O_TRUNC);
  if (f) f.close();
}

// Why a station's logo is not asked for: "" when it is wanted (none on the card, an http(s) address, no mark).
const char* logoNotWanted(const Station& s) {
  audio::CoverRef ref;
  if (logoRef(s, ref)) return "on the card";
  if (!isHttp(s.logo)) return "no address";
  char mark[96];
  logoPath(s, kNotPictureMark, mark, sizeof(mark));  // not a JPEG or PNG (or an ICO with neither in it)
  if (Storage.exists(mark)) return "marked not a picture, not asked again";
  logoPath(s, "big", mark, sizeof(mark));  // over extras::kLogoMaxBytes
  if (Storage.exists(mark)) return "marked too big, not asked again";
  return "";
}

// A whole body checked and put on the card (or the mark for one that is not a picture).
enum class LogoKept : uint8_t { Saved, NotWhole, NotPicture, NotSaved };
LogoKept logoKeep(const Station& s, const uint8_t* b, uint32_t total, const long announced, bool& jpeg) {
  jpeg = false;
  if (total < 64 || (announced >= 0 && static_cast<long>(total) != announced)) return LogoKept::NotWhole;
  jpeg = b[0] == 0xFF && b[1] == 0xD8;
  bool png = b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G';
  // 7a-19: an ICO (a site's favicon.ico): its largest picture, a PNG kept as it is, a BMP made into a PNG (IcoPicture.h).
  uint8_t* made = nullptr;
  struct Made {
    uint8_t*& p;
    ~Made() {
      if (p) heap_caps_free(p);
    }
  } madeFree{made};
  if (!jpeg && !png && ico::isIco(b, total)) {
    ico::Pick k;
    if (ico::pick(b, total, k)) {
      if (k.png) {
        b += k.offset;
        total = k.size;
        png = true;
      } else {
        const size_t cap = ico::pngSize(k.width, k.height);
        made = static_cast<uint8_t*>(heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        size_t n = 0;
        if (made && ico::bmpToPng(b, total, k, made, cap, n)) {
          b = made;
          total = static_cast<uint32_t>(n);
          png = true;
        }
      }
    }
    audio::log::line("radio: logo is an ICO: %s", !png      ? "no picture in it this build can show: the radio sign stays"
                                                 : k.png     ? "its largest picture (a PNG) kept"
                                                             : "its largest picture (a BMP) kept as a PNG");
  }
  if (!jpeg && !png) {
    logoMark(s, kNotPictureMark);
    return LogoKept::NotPicture;
  }
  Storage.mkdir(kLogoDir);
  char tmp[96];
  char path[96];
  logoPath(s, "tmp", tmp, sizeof(tmp));
  logoPath(s, jpeg ? "jpg" : "png", path, sizeof(path));
  bool written = false;
  {
    HalFile f = Storage.open(tmp, O_WRONLY | O_CREAT | O_TRUNC);
    if (f) {
      written = f.write(b, total) == total;
      f.close();
    }
  }
  Storage.remove(path);
  if (!written || !Storage.rename(tmp, path)) {
    Storage.remove(tmp);
    return LogoKept::NotSaved;
  }
  return LogoKept::Saved;
}

void logoFailed(const char* why) {
  logoDrop();
  g_logoPace.failed(millis());
  const bool last = g_logo.tries >= extras::kLogoTries;
  if (last) g_logo.wanted = false;
  audio::log::line("radio: logo not fetched: %s (try %d of %d)%s", why, g_logo.tries, extras::kLogoTries,
                   last ? ": the radio sign stays" : "");
}

// `size`: what its answer said (-1: it did not say, and the body passed the limit).
void logoTooBig(const long size) {
  logoDrop();
  g_api.close();
  g_logo.wanted = false;
  logoMark(g_station, "big");
  if (size >= 0) {
    audio::log::line("radio: logo too big (%ld bytes, %u at most): the radio sign stays", size,
                     static_cast<unsigned>(extras::kLogoMaxBytes));
  } else {
    audio::log::line("radio: logo too big (over %u bytes): the radio sign stays",
                     static_cast<unsigned>(extras::kLogoMaxBytes));
  }
}

// Reader task: why an extra is waiting (diagnostics only): counters over a 30 s window of passes in which an extra
// was wanted and due but no round could start.
struct ExtrasWait {
  bool open = false;
  uint32_t sinceMs = 0;
  uint32_t passes = 0, underBar = 0, pieceBusy = 0, notPlaying = 0;
  uint32_t minMs = 0, maxMs = 0;
};
ExtrasWait g_wait;

// Reader task: the window starts over (a round started, or another station).
void extrasWaitReset() { g_wait = ExtrasWait(); }

// Reader task, Logo (before the stream opens): the card only.
void logoFromCard() {
  logoDrop();
  extrasWaitReset();
  g_logo.wanted = false;
  g_logo.tries = 0;
  g_logoPace.reset(millis());
  const char* why = logoNotWanted(g_station);
  if (strcmp(why, "on the card") == 0) {
    audio::log::line("radio: logo: on the card");
    // 7a-5: on the card already. Its screen picture is made when it is not there yet (7a-4 fetched a logo, could not
    // make its picture, and never tried again).
    logoReady(false);
    return;
  }
  if (why[0]) {
    audio::log::line("radio: logo: %s", why);
    return;
  }
  g_logo.wanted = true;
  audio::log::line("radio: logo: wanted, fetched while the station fills or once the sound plays with enough buffered");
}

// Reader task, 7a-13: what a logo's round does while it waits for its connect or answer (Http::waiting). The
// station is read on. While it fills, the player's start ends the wait: a logo not yet connected then is asked for
// again later, under the rules for while the sound plays (RadioExtras.h).
const char* whileFilling() {
  readOn();
  return g_engineOnNow.load() ? "the sound started" : nullptr;
}
const char* whilePlaying() {
  readOn();
  return nullptr;
}

// Reader task, Stream: the logo asked for (connect and answer's head within roundMs). filling: the player has not
// started yet (7a-13).
void logoBegin(const uint32_t now, const uint32_t roundMs, const bool filling) {
  const size_t internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  g_logo.tries++;
  if (internal < kLogoNeedsInternal) {
    char why[64];
    snprintf(why, sizeof(why), "internal RAM %u free, %u asked for", static_cast<unsigned>(internal),
             static_cast<unsigned>(kLogoNeedsInternal));
    logoFailed(why);
    return;
  }
  g_api.limit.start(now, roundMs);
  g_api.waiting = filling ? whileFilling : whilePlaying;
  char thumb[hls::kAddressMax + 1];  // 7a-13b: a Wikimedia thumbnail is asked for at a width its server gives
  const bool ok = g_api.get(extras::wikimediaThumb(g_station.logo, thumb, sizeof(thumb)) ? thumb : g_station.logo, false);
  const bool soundStarted = !ok && g_api.cut != nullptr;
  g_api.waiting = nullptr;
  g_api.limit.clear();
  if (giveWay()) {  // left for a command or a lease: not counted
    g_api.close();
    g_logo.tries--;
    g_logoPace.again(now);
    return;
  }
  if (soundStarted) {  // 7a-13: not the logo's fault either, so not counted
    g_api.close();
    g_logo.tries--;
    g_logoPace.later(millis());
    audio::log::line("radio: logo put off: the sound started before its host answered (asked again in %lu s)",
                     static_cast<unsigned long>(extras::kLogoAfterFailMs / 1000));
    return;
  }
  if (!ok) {
    logoFailed(g_api.error);
    return;
  }
  if (extras::logoTooBig(g_api.length, 0)) {
    logoTooBig(g_api.length);
    return;
  }
  if (!g_logo.body) {
    g_logo.body =
        static_cast<uint8_t*>(heap_caps_malloc(extras::kLogoMaxBytes + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  }
  if (!g_logo.body) {
    g_api.close();
    logoFailed("no memory for it");
    return;
  }
  g_logo.reading = true;
  g_logo.total = 0;
  g_logo.startedMs = millis();
}

// Reader task: the whole body is in: checked, and put on the card for the main task to make its picture.
void logoDone() {
  const uint32_t total = g_logo.total;
  const long announced = g_api.length;
  g_api.close();
  g_logo.reading = false;
  bool jpeg = false;
  const LogoKept kept = logoKeep(g_station, g_logo.body, total, announced, jpeg);
  if (kept == LogoKept::NotWhole) {
    char why[48];
    snprintf(why, sizeof(why), "not whole (%u bytes)", static_cast<unsigned>(total));
    logoFailed(why);
    return;
  }
  g_logo.wanted = false;
  logoDrop();
  if (kept == LogoKept::NotPicture) {
    audio::log::line("radio: logo is not a JPEG or PNG: the radio sign stays");
    return;
  }
  if (kept == LogoKept::NotSaved) {
    audio::log::line("radio: logo fetched but not put on the card");
    return;
  }
  audio::log::line("radio: logo fetched (%u bytes, %s) in %lu ms, the station %s", static_cast<unsigned>(total),
                   jpeg ? "JPEG" : "PNG", static_cast<unsigned long>(millis() - g_logo.startedMs),
                   g_engineOnNow.load() ? "playing" : "filling");
  logoReady(true);
}

// Reader task, Stream: a slice of the logo's body, after the station's own reads of the pass. It stops when the
// station's buffer runs low or the body takes too long, and the logo is tried again later. While the station fills
// (7a-13) the slices go on whatever is buffered: nothing plays yet.
void logoSlice(const uint32_t now, const extras::Now& room) {
  if (!room.playing && !room.filling) {  // paused: not the logo's fault, asked for again after
    audio::log::line("radio: logo put off: the station's sound stopped");
    logoCut();
    return;
  }
  if (!extras::logoMayGoOn(room)) {
    logoFailed("the station's buffer ran low meanwhile");
    return;
  }
  if (now - g_logo.startedMs >= extras::kLogoBodyMs) {
    char why[64];
    snprintf(why, sizeof(why), "%u bytes in %lu s", static_cast<unsigned>(g_logo.total),
             static_cast<unsigned long>(extras::kLogoBodyMs / 1000));
    logoFailed(why);
    return;
  }
  for (uint32_t slice = 0; slice < extras::kLogoSliceBytes;) {
    const uint32_t space = extras::kLogoMaxBytes + 1 - g_logo.total;
    const int got = g_api.read(g_logo.body + g_logo.total, space < kChunk ? space : kChunk);
    if (got < 0) {
      logoDone();
      return;
    }
    if (got == 0) return;
    g_logo.total += static_cast<uint32_t>(got);
    slice += static_cast<uint32_t>(got);
    if (extras::logoTooBig(-1, g_logo.total)) {
      logoTooBig(-1);
      return;
    }
  }
}

// Reader task: what an extra round goes by.
extras::Now extrasNow(const uint32_t now) {
  extras::Now n;
  n.bufferedBytes = g_ring.fill();
  n.bytesPerSecond = g_startBytes.load() / kStartSeconds;
  const bool engineOn = g_engineOnNow.load();
  const bool held = g_heldNow.load();
  n.playing = engineOn && !held;
  n.playingForMs = n.playing ? now - g_playStartMs.load() : 0;
  n.filling = !engineOn && !held;
  n.delivering = g_kind == Kind::Direct || g_pieceOpen;
  n.pieceDue = g_kind == Kind::Hls && extras::pieceDue(g_pieceOpen, n.bufferedBytes, g_holdBytes,
                                                       static_cast<int32_t>(now - g_nextPollMs) >= 0);
  return n;
}

// "9.4": a time in ms as seconds with one decimal.
struct Secs {
  unsigned long whole, tenth;
  explicit Secs(const uint32_t ms) : whole(ms / 1000), tenth(ms % 1000 / 100) {}
};

// Reader task, Stream, after the station's own reads: the song details and the logo (7a-11: sound first,
// RadioExtras.h). A logo whose body is being read gets its slice. 7a-13: while the station fills, the logo's round
// starts at once (a station in pieces: while a piece is read). Otherwise, with the sound playing and plenty buffered,
// at most one round starts: the details when they are due, else the logo.
void extrasPass(const uint32_t now) {
  const extras::Now room = extrasNow(now);
  if (g_logo.reading) {
    logoSlice(now, room);
    return;
  }
  const bool detailsDue = g_bbc[0] && g_bbcPace.due(now);
  const bool logoDue = g_logo.wanted && g_logoPace.due(now);
  if (logoDue && extras::logoFillMayStart(room)) {
    extrasWaitReset();
    const Secs b(extras::bufferedMs(room.bufferedBytes, room.bytesPerSecond));
    audio::log::line("radio: logo asked for while the station fills (buffer %lu.%lu s)", b.whole, b.tenth);
    logoBegin(now, extras::kLogoFillRoundMs, true);
    return;
  }
  // 7a-13b: a logo alone goes as soon as it can have a round (6.5 s). 7a-20: the song details a few seconds after the
  // player starts with kDetailsFloorMs in hand, a piece due or not (extras::detailsMayStart()).
  const uint32_t bar = detailsDue ? extras::kDetailsFloorMs : extras::kLogoSpareMs + extras::kRoundMs;
  if (!(detailsDue ? extras::detailsMayStart(room) : extras::logoRoundMayStart(room))) {
    if (detailsDue || logoDue) {  // diagnostics: why the round did not start
      const uint32_t ms = extras::bufferedMs(room.bufferedBytes, room.bytesPerSecond);
      if (!g_wait.open) {
        extrasWaitReset();
        g_wait.open = true;
        g_wait.sinceMs = now;
        g_wait.minMs = g_wait.maxMs = ms;
      }
      g_wait.passes++;
      if (ms < g_wait.minMs) g_wait.minMs = ms;
      if (ms > g_wait.maxMs) g_wait.maxMs = ms;
      if (ms < bar) g_wait.underBar++;
      if (room.pieceDue) g_wait.pieceBusy++;
      if (!room.playing) g_wait.notPlaying++;
      if (now - g_wait.sinceMs >= 30000) {
        const uint32_t n = g_wait.passes;
        audio::log::line(
            "radio: extras waiting 30 s (%s%s%s): buffer %lu.%lu-%lu.%lu s of %lu.%lu needed, under the bar in %lu%% "
            "of passes; a piece due in %lu%%; not playing in %lu%%",
            logoDue ? "logo wanted" : "", logoDue && detailsDue ? ", " : "", detailsDue ? "details due" : "",
            static_cast<unsigned long>(g_wait.minMs / 1000), static_cast<unsigned long>(g_wait.minMs % 1000 / 100),
            static_cast<unsigned long>(g_wait.maxMs / 1000), static_cast<unsigned long>(g_wait.maxMs % 1000 / 100),
            static_cast<unsigned long>(bar / 1000), static_cast<unsigned long>(bar % 1000 / 100),
            static_cast<unsigned long>(g_wait.underBar * 100 / n), static_cast<unsigned long>(g_wait.pieceBusy * 100 / n),
            static_cast<unsigned long>(g_wait.notPlaying * 100 / n));
        extrasWaitReset();
      }
    }
    return;
  }
  extrasWaitReset();
  if (detailsDue) {
    bbcPoll(now);
  } else if (logoDue) {
    const uint32_t roundMs = extras::logoRoundMs(room);
    if (roundMs == 0) return;  // under kRoundMs to spare (not reached: logoRoundMayStart() or kComfortMs)
    const Secs b(extras::bufferedMs(room.bufferedBytes, room.bytesPerSecond));
    const Secs r(roundMs);
    audio::log::line("radio: logo asked for (buffer %lu.%lu s, %lu.%lu s for its round)", b.whole, b.tenth, r.whole,
                     r.tenth);
    logoBegin(now, roundMs, false);
  }
}

// Main task: the logo's picture for Now Playing. Not on the reader: cover::thumbnail() keeps one job's state in
// globals and one temporary file, so it must not run beside the screens' own covers.
void logoPicture(const bool fetched) {
  audio::CoverRef ref;
  if (!logoRef(big().ui, ref)) return;
  char thumb[128];
  bool made = audio::cover::thumbnail(ref, kLogoSize, thumb, sizeof(thumb), false);
  if (!made) {
    made = audio::cover::thumbnail(ref, kLogoSize, thumb, sizeof(thumb), true, kLogoNeedsInternal);
    audio::log::line("radio: logo %s, its picture %s", fetched ? "fetched" : "on the card", made ? "made" : "not made");
  }
  // A logo fetched just now reaches the player whether or not its picture could be made (other sizes are made from
  // it by the screens that draw them).
  if (made || fetched) {
    audio::SpinLock::Guard guard(g_lock);
    g_hs.changed = true;
  }
}

// Reader task: the 10 s line. gap: the longest wait between two reads that brought bytes (while bytes were wanted);
// stack: the reader's stack never used so far.
void report(const uint32_t now) {
  if (now - g_lastReportMs < 10000) return;
  Phase phase;
  {
    audio::SpinLock::Guard guard(g_lock);
    phase = g_hs.phase;
  }
  char what[160];
  snprintf(what, sizeof(what), "%lu s, %s, buffer %lu KB, read %lu B/s, gap %lu ms, Wi-Fi %d dBm, stack %u B left",
           static_cast<unsigned long>((now - g_startedMs) / 1000), phase == Phase::Live ? "live" : "filling",
           static_cast<unsigned long>(g_ring.fill() / 1024),
           static_cast<unsigned long>(static_cast<uint64_t>(g_windowBytes) * 1000 / (now - g_lastReportMs)),
           static_cast<unsigned long>(g_gapMaxMs), static_cast<int>(WiFi.RSSI()),
           static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
  memLine(what);
  g_lastReportMs = now;
  g_windowBytes = 0;
  g_gapMaxMs = 0;
}

// ---- Logos ahead of time (7a-13) ----
// The logos of the Favorites and of the stations in Home's recently played, fetched while the radio's own Wi-Fi is on
// and idle (handoff::aheadMayRun()), so Home and Now Playing have them before the station plays. The main task posts
// the list once per Wi-Fi session (Service::loop(): aheadWanted(), logosAhead()) and says on every pass whether the
// radio is still idle; the reader looks at one station at a time, lowest of its work: a command or a lease (the
// directory, the earbuds asking for memory) ends a fetch at once, and that station is looked at again when the radio
// is idle again. Each station once per session, with the marks and the limits of a logo fetched beside a station.
// Nothing here keeps Wi-Fi on: the 3-minute rule takes it under a lease (loop()).
constexpr uint32_t kAheadSayMs = 2000;  // the main task's word is this old at most (a long redraw holds it up)

// Reader task: one line about a station's logo fetched ahead.
void aheadLine(const Station& s, const char* what) {
  audio::log::line("radio: logo ahead for %.48s: %s", s.name, what);
}

// Reader task, Off: one station's logo fetched whole, or given up (one line either way; none when it needs none).
// False: cut short for a command or a lease, not counted.
bool aheadOne(const Station& s) {
  Big& b = big();
  if (logoNotWanted(s)[0]) {
    b.aheadHad++;
    return true;
  }
  char what[96];
  const size_t internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  if (internal < kLogoNeedsInternal) {
    snprintf(what, sizeof(what), "not fetched (internal RAM %u free, %u asked for)", static_cast<unsigned>(internal),
             static_cast<unsigned>(kLogoNeedsInternal));
    aheadLine(s, what);
    b.aheadNot++;
    return true;
  }
  g_api.limit.start(millis(), extras::kAheadRoundMs);
  char thumb[hls::kAddressMax + 1];  // 7a-13b: as in logoBegin()
  const bool ok = g_api.get(extras::wikimediaThumb(s.logo, thumb, sizeof(thumb)) ? thumb : s.logo, false);
  g_api.limit.clear();
  if (giveWay()) {
    g_api.close();
    return false;
  }
  if (!ok) {
    g_api.close();
    snprintf(what, sizeof(what), "not fetched (%s)", g_api.error);
    aheadLine(s, what);
    b.aheadNot++;
    return true;
  }
  if (extras::logoTooBig(g_api.length, 0)) {
    g_api.close();
    logoMark(s, "big");
    snprintf(what, sizeof(what), "too big (%ld bytes, %u at most): the radio sign stays", g_api.length,
             static_cast<unsigned>(extras::kLogoMaxBytes));
    aheadLine(s, what);
    b.aheadNot++;
    return true;
  }
  if (!g_logo.body) {
    g_logo.body =
        static_cast<uint8_t*>(heap_caps_malloc(extras::kLogoMaxBytes + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  }
  if (!g_logo.body) {
    g_api.close();
    aheadLine(s, "not fetched (no memory for it)");
    b.aheadNot++;
    return true;
  }
  // The body: nothing else is read now, so it is read straight through (a command or a lease still ends it).
  const uint32_t t0 = millis();
  uint32_t total = 0;
  bool tooBig = false;
  bool late = false;
  for (;;) {
    if (giveWay()) {
      g_api.close();
      logoDrop();
      return false;
    }
    const uint32_t space = extras::kLogoMaxBytes + 1 - total;
    const int got = g_api.read(g_logo.body + total, space < kChunk ? space : kChunk);
    if (got < 0) break;
    if (got == 0) {
      if (millis() - t0 >= extras::kLogoBodyMs) {
        late = true;
        break;
      }
      delay(4);
      continue;
    }
    total += static_cast<uint32_t>(got);
    if (extras::logoTooBig(-1, total)) {
      tooBig = true;
      break;
    }
  }
  const long announced = g_api.length;
  g_api.close();
  b.aheadNot++;  // until it is on the card
  if (tooBig) {
    logoDrop();
    logoMark(s, "big");
    snprintf(what, sizeof(what), "too big (over %u bytes): the radio sign stays",
             static_cast<unsigned>(extras::kLogoMaxBytes));
    aheadLine(s, what);
    return true;
  }
  if (late) {
    logoDrop();
    snprintf(what, sizeof(what), "not fetched (%u bytes in %lu s)", static_cast<unsigned>(total),
             static_cast<unsigned long>(extras::kLogoBodyMs / 1000));
    aheadLine(s, what);
    return true;
  }
  bool jpeg = false;
  const LogoKept kept = logoKeep(s, g_logo.body, total, announced, jpeg);
  logoDrop();
  switch (kept) {
    case LogoKept::Saved:
      b.aheadNot--;
      b.aheadFetched++;
      snprintf(what, sizeof(what), "fetched (%u bytes, %s) in %lu ms", static_cast<unsigned>(total),
               jpeg ? "JPEG" : "PNG", static_cast<unsigned long>(millis() - t0));
      break;
    case LogoKept::NotWhole:
      snprintf(what, sizeof(what), "not fetched (not whole, %u bytes)", static_cast<unsigned>(total));
      break;
    case LogoKept::NotPicture:
      snprintf(what, sizeof(what), "not a JPEG or PNG: the radio sign stays");
      break;
    case LogoKept::NotSaved:
      snprintf(what, sizeof(what), "fetched but not put on the card");
      break;
  }
  aheadLine(s, what);
  return true;
}

// Reader task, Off: the next station of the list posted, while the main task says the radio is idle. True: one was
// looked at, and the next may follow at once.
bool aheadPass() {
  Big& b = big();
  {
    audio::SpinLock::Guard guard(g_lock);
    if (!b.aheadPosted || g_hs.giveWay() || !b.aheadOk || millis() - b.aheadOkMs > kAheadSayMs) return false;
  }
  const int count = b.ahead.count();
  if (b.aheadAt >= count || !online()) return false;
  if (!aheadOne(b.ahead.at(b.aheadAt))) {
    audio::log::line("radio: logos ahead: left for a command or the network (%d of %d looked at)", b.aheadAt, count);
    return false;
  }
  b.aheadAt++;
  if (b.aheadAt == count) {
    audio::log::line("radio: logos ahead done: %d fetched, %d not, %d had one or a mark (%d stations)", b.aheadFetched,
                     b.aheadNot, b.aheadHad, count);
  }
  return true;
}

// Main task, every loop() pass: whether the reader may fetch logos ahead now. idle: the radio's own Wi-Fi is joined
// and nothing of the radio's runs (handoff::wifiGivable(), and the main task's turn).
void aheadSay(const bool idle, const Stage stage) {
  const uint32_t now = millis();
  if (!idle) {
    g_aheadIdleSinceMs = 0;
  } else if (g_aheadIdleSinceMs == 0) {
    g_aheadIdleSinceMs = now ? now : 1;
  }
  const uint32_t quietMs = idle ? now - g_aheadIdleSinceMs : 0;
  g_aheadOkNow = idle && handoff::aheadMayRun(g_ownWifi, online(), stage, netBusy(), quietMs,
                                              audio::cover::cardWorkAllowed());
  if (!g_task) return;  // no reader yet: nothing to tell (logosAhead() starts it)
  Big& b = big();
  audio::SpinLock::Guard guard(g_lock);
  b.aheadOk = g_aheadOkNow;
  b.aheadOkMs = now;
}

// Main task, when the radio's Wi-Fi goes off (the reader is idle or under a lease then): the session's list is let go,
// and the next session posts it again.
void aheadEnd(const char* why) {
  g_aheadSession = false;
  g_aheadOkNow = false;
  g_aheadIdleSinceMs = 0;
  if (!g_task) return;
  Big& b = big();
  bool posted;
  {
    audio::SpinLock::Guard guard(g_lock);
    posted = b.aheadPosted;
    b.aheadPosted = false;
    b.aheadOk = false;
  }
  if (posted && b.aheadAt < b.ahead.count()) {
    audio::log::line("radio: logos ahead: %d of %d stations not looked at (%s)", b.ahead.count() - b.aheadAt,
                     b.ahead.count(), why);
  }
}

// ---- The reader task ----

// Reader task: a start or a stop from the main task. Its connections are closed and its state set for the new station
// before the command counts as taken: the main task waits for that before it joins Wi-Fi or turns it off.
bool takeCommand() {
  handoff::Cmd cmd;
  uint32_t gen;
  uint32_t atMs;
  {
    audio::SpinLock::Guard guard(g_lock);
    cmd = g_hs.cmd;
    gen = g_hs.gen;
    atMs = g_hs.cmdAtMs;
    if (cmd == handoff::Cmd::Start) g_station = g_want;
  }
  if (cmd == handoff::Cmd::None) return false;
  g_http.close();
  g_pieceOpen = false;
  g_parked = false;
  logoDrop();
  const uint32_t now = millis();
  if (cmd == handoff::Cmd::Start) {
    g_api.close();  // the song-details connection of the station before (7a-5: with it open, 5 KB was left at a change)
    g_retries = 0;
    g_goodSinceMs = 0;
    g_fresh = true;
    g_startedMs = now;
    g_rateKnown = false;
    bbcFind(g_station.url);
    g_bbcPace.reset(now);
  } else {
    memLine("stream closed");
  }
  g_workGen = gen;
  {
    audio::SpinLock::Guard guard(g_lock);
    g_hs.taken(gen);
  }
  if (now - atMs >= 1000) {
    audio::log::line("radio: the reader took the %s %lu ms after it was asked for",
                     cmd == handoff::Cmd::Start ? "station" : "stop", static_cast<unsigned long>(now - atMs));
  }
  return true;
}

// Reader task: the main task wants the network (the directory, the console). The connections are closed (a piece
// being read is read to its end first, up to 8 s) and the reader waits for the lease to end; then a station that was
// being read opens again, with what is buffered kept.
void giveLease() {
  bool reading = stageIs(Stage::Stream) && !g_parked;
  if (reading && g_kind == Kind::Hls && g_pieceOpen) {
    const uint32_t until = millis() + 8000;
    while (g_pieceOpen && stageIs(Stage::Stream) && static_cast<int32_t>(until - millis()) > 0) {
      pump();
      delay(2);
    }
    if (g_pieceOpen) {
      g_pieceOpen = false;
      g_nextSeq++;
    }
  }
  reading = reading && stageIs(Stage::Stream);
  g_http.close();
  logoCut();
  g_api.close();
  {
    audio::SpinLock::Guard guard(g_lock);
    g_hs.leaseGiven = true;
  }
  for (;;) {
    {
      audio::SpinLock::Guard guard(g_lock);
      if (g_hs.leaseOver()) break;
    }
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50));
  }
  if (reading && stageIs(Stage::Stream)) {
    g_lastDataMs = g_nextPollMs = g_readMarkMs = millis();
    if (g_kind == Kind::Direct) commit(Stage::Open);
  }
}

// Reader task, Open.
void openPass() {
  const bool fresh = g_fresh;
  if (fresh) {
    // The decoder of the station before must be off the ring before it is emptied. (Opened again after
    // trouble, the ring is kept: the decoder is waiting on it and finds its way into the new bytes.)
    audio::EngineStatus es;
    for (int i = 0; i < 60; i++) {
      audio::Engine::get().status(es);
      if (!es.loaded) break;
      if (giveWay()) return;
      delay(10);
    }
    {
      audio::SpinLock::Guard guard(g_lock);
      if (!g_hs.current(g_workGen)) return;  // a newer command: the ring was closed for it and is emptied by its open
      g_ring.reset();
    }
    g_fresh = false;
  }
  if (!openStation(fresh)) {
    if (giveWay()) return;  // left for a command or a lease, not the station's fault: opened again after it
    if (strcmp(g_http.error, "needs https") == 0) {
      fail("it needs https");
    } else if (cannotPlay()) {  // 7a-13: an address over kAddressMax (its redirect's)
      fail("a kind of station this build cannot play");
    } else {
      retry("the station did not open");
    }
    return;
  }
  if (!commit(Stage::Stream, Phase::Buffering)) return;
  g_lastDataMs = g_lastReportMs = g_readMarkMs = millis();
  g_windowBytes = 0;
  g_gapMaxMs = 0;
  g_pieceSinceOpen = false;
  g_pieceAgainDone = false;
  memLine("station open");
}

// Reader task, Stream.
void streamPass() {
  const uint32_t now = millis();
  if (!online()) {
    // Wi-Fi is turned off and joined again on the main task (Join); dropped tells it to turn it off first.
    audio::log::line("radio: Wi-Fi dropped");
    g_http.close();
    logoCut();
    g_api.close();
    g_pieceOpen = false;
    {
      audio::SpinLock::Guard guard(g_lock);
      g_hs.dropped = true;
    }
    if (++g_retries > kMaxRetries) {
      fail("Wi-Fi dropped");
      return;
    }
    commit(Stage::Join, Phase::Connecting);
    return;
  }
  const bool held = g_heldNow.load();
  if (held && !g_parked && g_ring.room() < kChunk * 4) {
    // Full: the connection is closed, not left to go stale; play opens it again.
    g_http.close();
    if (g_pieceOpen) {
      g_pieceOpen = false;
      g_nextSeq++;
    }
    g_parked = true;
    audio::log::line("radio: paused with the buffer full (%lu KB): the connection is closed until play",
                     static_cast<unsigned long>(g_ring.fill() / 1024));
  }
  if (g_parked) {
    g_lastUseMs = now;
    if (held) return;
    g_parked = false;
    g_retries = 0;
    g_lastDataMs = g_nextPollMs = g_readMarkMs = now;
    if (g_kind == Kind::Direct) {
      commit(Stage::Open);
      return;
    }
  }
  pump();
  if (!stageIs(Stage::Stream)) return;
  g_lastUseMs = now;
  extrasPass(now);
  if (stageIs(Stage::Stream)) report(millis());
}

void readerTask(void*) {
  for (;;) {
    if (takeCommand()) continue;
    bool lease;
    Stage stage;
    {
      audio::SpinLock::Guard guard(g_lock);
      lease = g_hs.leaseAsked();
      stage = g_hs.stage;
    }
    if (lease) {
      giveLease();
      continue;
    }
    uint32_t restMs = 1;
    switch (stage) {
      case Stage::Off:  // 7a-13: logos ahead of time while the radio is idle, one at a time
        restMs = aheadPass() ? 1 : 1000;
        break;
      case Stage::Join:  // the main task joins Wi-Fi meanwhile
        restMs = 1000;
        break;
      case Stage::Logo:
        logoFromCard();  // 7a-11: the card only; the network's turn comes once the sound plays (extrasPass())
        if (!giveWay()) commit(Stage::Open);
        break;
      case Stage::Wait: {
        const int32_t left = static_cast<int32_t>(g_waitUntilMs - millis());
        if (left > 0) {
          restMs = static_cast<uint32_t>(left);
        } else {
          commit(online() ? Stage::Open : Stage::Join);
        }
        break;
      }
      case Stage::Open:
        openPass();
        break;
      case Stage::Stream:
        streamPass();
        restMs = kPassMs;
        break;
    }
    // A command or a lease wakes it at once (wake()).
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(restMs));
  }
}

// Main task. Core 1 beside the main loop and at its priority (1): below every audio task (the decoder 4 and the
// feeder 6 on core 0, the LC3 encoder 5 on core 1, the CIS task 2), and sharing core 1 with the main loop and the
// render task in turns, so neither waits on the other for long. Its stack in PSRAM, as the CIS task's
// (leaudio/cis.cpp): it makes no flash or NVS call (Wi-Fi is turned on and off on the main task). Never deleted: a
// task made WithCaps does not delete itself cleanly.
bool ensureTask() {
  if (g_task) return true;
  big();  // made here, before two tasks can reach it
  if (xTaskCreatePinnedToCoreWithCaps(readerTask, "radio_rd", kReaderStack, nullptr, 1, &g_task, 1,
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
    g_task = nullptr;
    memLine("the reader task could not be started");
    return false;
  }
  memLine("reader task started, stack in PSRAM");
  return true;
}

// 7a-18: the radio's network is held by one task at a time besides the reader: the main task (the directory, Find,
// the console, Wi-Fi off) or the download task (BackgroundTask.h). g_leaseTurn is that turn. While the main task waits
// for it (g_mainWaits) a download that holds it gives way at its next piece (streamCut()) and goes on from its part
// after: the main task's request waits a moment, never a whole download.
SemaphoreHandle_t g_leaseTurn = nullptr;
portMUX_TYPE g_leaseMade = portMUX_INITIALIZER_UNLOCKED;
std::atomic<int> g_mainWaits{0};
std::atomic<bool> g_mainHolds{false};

SemaphoreHandle_t leaseTurn() {
  if (!g_leaseTurn) {
    SemaphoreHandle_t made = xSemaphoreCreateMutex();
    taskENTER_CRITICAL(&g_leaseMade);
    if (!g_leaseTurn) {
      g_leaseTurn = made;
      made = nullptr;
    }
    taskEXIT_CRITICAL(&g_leaseMade);
    if (made) vSemaphoreDelete(made);
  }
  return g_leaseTurn;
}

// The network for a moment (the main task: the directory, the console, Find; the download task: a transfer). The
// reader closes its connections and waits until this ends (giveLease()). held() false: the network could not be had
// in time (or cut() said to stop waiting), and nothing may be touched. cut: asked while it waits for the other task.
class Lease {
 public:
  explicit Lease(const char* (*cut)() = nullptr) {
    const bool main = !bg::onTask();
    if (main) g_mainWaits.fetch_add(1);
    const uint32_t t0 = millis();
    for (;;) {
      if (xSemaphoreTake(leaseTurn(), pdMS_TO_TICKS(20)) == pdTRUE) {
        turn_ = true;
        break;
      }
      if (cut && cut()) break;
      // The main task gives up after kLeaseWaitMs (a download lets go at its next piece, a TCP connect at most); the
      // download task waits for as long as the main task needs the network, unless the cut ends it.
      if (main && millis() - t0 >= kLeaseWaitMs) break;
    }
    if (main) {
      g_mainWaits.fetch_sub(1);
      if (turn_) g_mainHolds.store(true);
    }
    const uint32_t turnMs = millis() - t0;
    if (!turn_) {
      audio::log::line("radio: the network was NOT had within %lu ms (%s)", static_cast<unsigned long>(turnMs),
                       main ? "a download held it" : "the main task held it");
      return;
    }
    if (main && turnMs >= 300) {
      audio::log::line("radio: a download gave the network way after %lu ms", static_cast<unsigned long>(turnMs));
    }
    if (!g_task) {  // no reader yet: nothing else uses the network
      held_ = true;
      return;
    }
    {
      audio::SpinLock::Guard guard(g_lock);
      g_hs.leaseWanted = true;
    }
    wake();
    const uint32_t r0 = millis();
    for (;;) {
      {
        audio::SpinLock::Guard guard(g_lock);
        held_ = g_hs.leaseGiven;
      }
      if (held_ || millis() - r0 >= kLeaseWaitMs) break;
      delay(5);
    }
    const uint32_t waited = millis() - r0;
    if (waited >= 1000 || !held_) {
      audio::log::line("radio: the reader let go of the network %s %lu ms", held_ ? "after" : "NOT within",
                       static_cast<unsigned long>(waited));
    }
  }
  ~Lease() {
    if (!turn_) return;
    if (g_task) {
      {
        audio::SpinLock::Guard guard(g_lock);
        g_hs.leaseWanted = false;
      }
      wake();
    }
    if (!bg::onTask()) g_mainHolds.store(false);
    xSemaphoreGive(leaseTurn());
  }
  Lease(const Lease&) = delete;
  Lease& operator=(const Lease&) = delete;
  bool held() const { return held_; }

 private:
  bool turn_ = false;
  bool held_ = false;
};

// Decode task (7a-13, the AAC decoder's fallback rule, audio/AacDryRule.h): the station's sound waiting in the
// ring, from its counters (atomics: no lock).
uint32_t bufferedNowMs() { return extras::bufferedMs(g_ring.fill(), g_startBytes.load() / kStartSeconds); }

// ---- Find borrows the network from a station (7a-19) ----
// The station's sound in hand now, as loop() reads it: the decoded sound in the output's ring and the station's bytes in
// ours. False: no station's sound is being played (none, still filling before the player starts, or paused). Reads
// only. Main task.
// 7a-24: and whether it plays (handoff::StationSound): a station wanted whose sound is not heard (filling before it
// plays, waiting for a refill, or its decoder ended on a gap the player has not yet seen: the engine is asked itself,
// as the main task may have been away from the player's tick) is Silent; its bytes in hand still count in leftMs.
// 7a-27: the station's recent peak of sound in hand (handoff::StationPeak), noted by every look below (main task).
handoff::StationPeak g_peak;

handoff::StationSound stationSoundNow(uint32_t& leftMs);
handoff::StationSound stationSound(uint32_t& leftMs) {
  const handoff::StationSound s = stationSoundNow(leftMs);
  if (s == handoff::StationSound::Plays) {
    g_peak.note(millis(), leftMs);
  } else {
    g_peak.reset();
  }
  return s;
}

handoff::StationSound stationSoundNow(uint32_t& leftMs) {
  leftMs = 0;
  Stage stage;
  {
    audio::SpinLock::Guard guard(g_lock);
    stage = g_hs.stage;
  }
  audio::Player& player = audio::Player::get();
  if (stage == Stage::Off || player.radioHeld() || !player.radioWanted()) return handoff::StationSound::None;
  audio::Output& out = audio::Output::get();
  const uint32_t rate = out.leRate() ? out.leRate() : 48000;
  const uint32_t pcmMs = static_cast<uint32_t>(static_cast<uint64_t>(out.ring().available()) * 1000 / (rate * 4));
  const uint32_t startBytes = g_startBytes.load();
  const uint32_t perSecond = startBytes / kStartSeconds ? startBytes / kStartSeconds : 16000;
  leftMs = pcmMs + static_cast<uint32_t>(static_cast<uint64_t>(g_ring.fill()) * 1000 / perSecond);
  if (!player.radioEngineOn() || g_rebuffer) return handoff::StationSound::Silent;
  audio::EngineStatus st;
  audio::Engine::get().status(st);
  if (st.ended || st.failed || st.stalled) return handoff::StationSound::Silent;
  return handoff::StationSound::Plays;
}

// Find's view, as before 7a-24: the engine on the station and not paused (a refill counts, as it did).
bool stationDrains(uint32_t& leftMs) {
  const handoff::StationSound s = stationSound(leftMs);
  if (s != handoff::StationSound::None && audio::Player::get().radioEngineOn()) return true;
  leftMs = 0;
  return false;
}

// 7a-23: the borrow that runs now (main task) is cut off once the station's sound in hand falls under
// handoff::kBorrowFloorMs: in the wait for the network, the connect, the handshake (SecureClient's TLS 1.2 retry
// included), the answer's head and its body (7a-22: a handshake that failed twice in 25 s took a station with 16 s in
// hand to nothing). The request then fails with these words, as any request that got no answer. 7a-24: an update's
// borrow (net::widgetsOnRadioWifi()) has its own figures (handoff::updateBorrowPlan(): 15 s to begin, cut at 9 s) and
// is cut too when the station falls silent under it.
bool g_borrowing = false;
bool g_borrowUpdate = false;
bool g_borrowDry = false;
uint32_t g_borrowLookMs = 0;
handoff::UpdateWaits g_updateWaits;  // 7a-27: begun again by each update (updateBegins())
constexpr const char* kBorrowDryWords = "cut to keep the station playing";

// Whether the borrow that runs now must end, and the sound in hand it saw (main task).
bool borrowCutNow(uint32_t& left, handoff::StationSound& sound) {
  if (g_borrowUpdate) {
    sound = stationSound(left);
    return handoff::updateBorrowCut(sound, left);
  }
  const bool drains = stationDrains(left);
  sound = drains ? handoff::StationSound::Plays : handoff::StationSound::None;
  return handoff::borrowCut(drains, left);
}

// Asked with a request's cut() (streamCut(), waitCut(), urlCut()): words back end it. A look at the sound in hand every
// 50 ms at most. Main task only (a download on the download task borrows nothing).
const char* borrowDryNow() {
  if (bg::onTask() || !g_borrowing) return nullptr;
  if (g_borrowDry) return kBorrowDryWords;
  const uint32_t now = millis();
  if (now - g_borrowLookMs < 50) return nullptr;
  g_borrowLookMs = now;
  uint32_t left = 0;
  handoff::StationSound sound = handoff::StationSound::None;
  if (!borrowCutNow(left, sound)) return nullptr;
  g_borrowDry = true;
  if (sound == handoff::StationSound::Silent) {
    audio::log::line("radio: the borrow is cut: the station has fallen silent (%lu ms of its bytes in hand): it gets "
                     "the network back",
                     static_cast<unsigned long>(left));
  } else {
    audio::log::line("radio: the borrow is cut: the station has %lu ms of sound in hand (it is cut at %lu)",
                     static_cast<unsigned long>(left),
                     static_cast<unsigned long>(g_borrowUpdate ? handoff::kUpdateBorrowFloorMs : handoff::kBorrowFloorMs));
  }
  return kBorrowDryWords;
}

// The time a borrow may still take before the floor: the limit of its connection's connect, handshake and head
// (the TCP connect cannot be cut while it waits). None set when it borrows nothing.
void borrowLimit(extras::Deadline& limit) {
  if (bg::onTask() || !g_borrowing) return;
  uint32_t left = 0;
  if (g_borrowUpdate) {
    if (stationSound(left) == handoff::StationSound::Plays) limit.start(millis(), handoff::updateBorrowLeftMs(left));
    return;
  }
  if (stationDrains(left)) limit.start(millis(), handoff::borrowLeftMs(left));
}

// A borrow's request that failed: was it cut for the station's sound (its limit run out, or the floor met)?
bool borrowWentDry(const Http& h) { return g_borrowing && (g_borrowDry || h.overTime()); }

// A Find request's borrow: made only while the station's sound in hand covers it (handoff::borrowPlan()), and logged
// when it is over (the sound in hand before and after, and how long the station was without the network).
struct Borrow {
  bool drains = false;  // watched for the floor (a station to protect)
  uint32_t beforeMs = 0;
  uint32_t waitedMs = 0;
  uint32_t t0 = 0;
  ~Borrow() {
    if (!drains) return;
    uint32_t after = 0;
    const handoff::StationSound sound = stationSound(after);
    audio::log::line("radio: %s borrowed the network from the station for %lu ms: sound in hand %lu ms before, %lu "
                     "ms after%s%s",
                     g_borrowUpdate ? "An update" : "Find", static_cast<unsigned long>(millis() - t0),
                     static_cast<unsigned long>(beforeMs), static_cast<unsigned long>(after),
                     g_borrowDry ? " (cut at the floor)" : "",
                     sound == handoff::StationSound::Silent ? " (the station is silent now: nothing of it plays)" : "");
    g_borrowing = false;
    g_borrowUpdate = false;
    g_borrowDry = false;
  }
};

// Main task, before a Find request takes the lease: waits (kBorrowWaitMs at most, cut() asked meanwhile) while the
// station's sound in hand is short. False: error is "cut" or "the station's buffer is low" (nothing was touched).
// 7a-24: an update's (handoff::updateBorrowPlan()): waits kUpdateBorrowWaitMs at most (each calendar's too, 7a-25),
// the player kept going meanwhile (the main task is the update's: a decoder that ended is seen, as a download's card
// writes do, CardDownload.cpp).
bool borrowReady(const char* (*cut)(), Borrow& b, char* error, const size_t errorCap) {
  const bool update = net::widgetsOnRadioWifi();
  uint32_t left = 0;
  handoff::StationSound sound = handoff::StationSound::None;
  const auto look = [&]() {
    if (update) {
      sound = stationSound(left);
      b.drains = sound != handoff::StationSound::None;
    } else {
      b.drains = stationDrains(left);
    }
  };
  look();
  const uint32_t t0 = millis();
  uint32_t tickAt = t0;
  const uint32_t maxWait = g_updateWaits.maxWaitMs(handoff::kUpdateBorrowWaitMs);
  for (;;) {
    const uint32_t waited = millis() - t0;
    const bool peakKnown = g_peak.known(millis());
    const handoff::Borrow plan = update ? handoff::updateBorrowPlan(sound, left, waited, maxWait, peakKnown, g_peak.peak())
                                        : handoff::borrowPlan(b.drains, left, waited);
    if (plan == handoff::Borrow::Go) break;
    if (plan == handoff::Borrow::NotNow || (cut && cut())) {
      const bool wasCut = plan != handoff::Borrow::NotNow;
      // 7a-27: a station that never holds the need: said once, plainly, and not waited for.
      if (!wasCut && update && handoff::peakTooLow(sound, peakKnown, g_peak.peak())) {
        audio::log::line("radio: this station holds only %lu ms of sound in hand (its peak over the last 30 s; %lu "
                         "needed): no update beside it",
                         static_cast<unsigned long>(g_peak.peak()),
                         static_cast<unsigned long>(handoff::kUpdateBorrowNeedMs));
        snprintf(error, errorCap, "%s", "the station's buffer is low");
        b.drains = false;
        return false;
      }
      if (!wasCut && update && maxWait > 0) g_updateWaits.waitedInVain();
      if (!wasCut) {
        audio::log::line("radio: %s waited %lu ms for the station: %lu ms of sound in hand (%lu needed%s): not "
                         "borrowed now, asked again",
                         update ? "An update" : "Find", static_cast<unsigned long>(millis() - t0),
                         static_cast<unsigned long>(left),
                         static_cast<unsigned long>(update ? handoff::kUpdateBorrowNeedMs : handoff::kBorrowNeedMs),
                         sound == handoff::StationSound::Silent ? ", and it is silent" : "");
      }
      snprintf(error, errorCap, "%s", wasCut ? "cut" : "the station's buffer is low");
      b.drains = false;
      return false;
    }
    delay(20);
    if (update && millis() - tickAt >= 20) {
      tickAt = millis();
      audio::Player::get().tick();
    }
    look();
  }
  b.waitedMs = millis() - t0;
  if (b.drains && b.waitedMs >= 100) {
    audio::log::line("radio: %s waited %lu ms for the station's sound in hand (%lu ms now)", update ? "An update" : "Find",
                     static_cast<unsigned long>(b.waitedMs), static_cast<unsigned long>(left));
  }
  b.beforeMs = left;
  b.t0 = millis();
  if (b.drains) {  // 7a-23: watched for the floor from here (borrowDryNow())
    g_borrowing = true;
    g_borrowUpdate = update;
    g_borrowDry = false;
    g_borrowLookMs = 0;
  }
  return true;
}

// Main task, Join, when it cannot go on.
void giveUp(const char* why) {
  audio::log::line("radio: %s: given up (%s)", big().ui.name, why);
  g_ring.close();
  {
    audio::SpinLock::Guard guard(g_lock);
    g_hs.joinFailed();
  }
  g_lastUseMs = millis();
}

// Main task: what wifiOffNow() does, without stopping anything, when the earbuds' first stream start is short of
// internal RAM (leaudio::memoryAsked(), 7a-11): the radio's Wi-Fi, idle but kept for a few minutes after its last
// use, holds about 21 KB of it. Only when handoff::wifiGivable(): a station that is wanted keeps its Wi-Fi, and so
// does a network session (it may be using the same Wi-Fi). A stop just posted may not be taken yet, so the network
// is taken under a lease, as for the directory; the reader has nothing in hand then and lets go at once, or after
// the connect it is in (kLeaseWaitMs at most). True: Wi-Fi is off.
bool releaseIdleWifi(const char* why) {
  Stage stage;
  {
    audio::SpinLock::Guard guard(g_lock);
    stage = g_hs.stage;
  }
  if (!handoff::wifiGivable(g_ownWifi, WiFi.getMode() != WIFI_MODE_NULL, stage, netBusy())) return false;
  Lease lease;
  if (!lease.held()) return false;
  char what[96];
  snprintf(what, sizeof(what), "Wi-Fi off, idle and its memory wanted (%s)", why);
  wifiOff(what);
  // As earbudsFirst(): a moment for Wi-Fi's teardown before the stream asks for the memory.
  delay(300);
  memLine("Wi-Fi off, settled");
  return true;
}

// 7a-20 (1a): main task. A paused station (filling its buffer, or full with its connection closed) holds the radio's Wi-Fi, which
// the earbuds' radio asks for (7a-19: Settings > Connect refused, "internal RAM free 74984 (needed 76800)"): the station
// is let go as a pause of over five minutes lets it go (play opens it again), and Wi-Fi goes off. True: it is off.
bool releasePausedStation() {
  audio::log::line("radio: %s, paused, lets go of Wi-Fi: the earbuds' radio asks for its memory (play opens the "
                   "station again)", big().ui.name);
  audio::Player::get().radioDrop();
  stop();
  Lease lease;
  if (!lease.held()) return false;
  if (g_ownWifi) wifiOff("Wi-Fi off: the paused station let go for the earbuds' radio");
  delay(300);  // as releaseIdleWifi(): Wi-Fi's teardown before the radio asks for the memory
  memLine("Wi-Fi off for the earbuds' radio, settled");
  return true;
}

// ---- Earbuds before a download (7a-19) ----
// 7a-18b: the earbuds' radio was refused while a fast download ran ("internal RAM free 75964 (needed 76800)": Wi-Fi up
// with Bluetooth off, and the download's connection, hold that much). Now a download the radio's Wi-Fi works for steps
// aside when the earbuds' radio asks for memory (leaudio::memoryAsked(), the same ask as for the radio's idle Wi-Fi,
// 7a-15): it stops at its next piece (its part kept), Wi-Fi goes off, and the download waits for the earbud link to
// settle (dl::EarbudsGate) before it opens its next connection: beside Bluetooth once the earbuds are connected, fast
// again when none were found and the radio went off.
constexpr uint32_t kEarbudsLeaseMs = 4000;  // the earbuds wait 5 s for an answer (manager.cpp kMemAskWaitMs)
uint32_t g_earbudsAskMs = 0;

const char* earbudsLeaseCut() { return millis() - g_earbudsAskMs >= kEarbudsLeaseMs ? "out of time" : nullptr; }

// Main task: the earbuds' radio asks for memory that a download's Wi-Fi holds. True: Wi-Fi is off.
bool giveWifiForEarbuds() {
  const uint32_t t0 = millis();
  big().earbudsGate.steppedAside(t0);
  g_earbudsWait.store(true);  // the download goes on only once the earbud link has settled
  JoinAsk joinAsk = g_joinAsk.load();
  if (joinAsk == JoinAsk::Joined) {
    // Joined for the download, not yet taken by it: it joins again once the link has settled.
    g_joinAsk.compare_exchange_strong(joinAsk, JoinAsk::Wanted);
  }
  if (g_joinAsk.load() == JoinAsk::Running) {
    // A join for the download under way: given up, and begun again once the link has settled (joinStep()).
    g_joinAsk.store(JoinAsk::Wanted);
    fast::afterJoin();
    audio::leWifiJoinMode(false);
    wifiOff("Wi-Fi off: the earbuds' radio asks for its memory (the download's join begins again after)");
  } else {
    // The download lets go at its next piece (the main task waits for the network: streamCut()).
    g_earbudsAskMs = t0;
    Lease lease(&earbudsLeaseCut);
    if (!lease.held()) {
      audio::log::line("radio: the earbuds' radio asks for Wi-Fi's memory: the download did NOT let go within %lu ms",
                       static_cast<unsigned long>(millis() - t0));
      return false;
    }
    wifiOff("Wi-Fi off: the earbuds' radio asks for its memory (the download steps aside, its part kept)");
  }
  delay(300);  // as releaseIdleWifi(): Wi-Fi's teardown before the radio asks for the memory
  char what[80];
  snprintf(what, sizeof(what), "Wi-Fi off for the earbuds' radio in %lu ms, settled",
           static_cast<unsigned long>(millis() - t0));
  memLine(what);
  return true;
}

// 7a-20 (1c), development builds: the compact census (util/MemCensus.h brief()) after each Wi-Fi off (1 s later, its
// teardown done), 2 s after the earbuds' radio starts, and when a stream start is refused for memory (the first
// Wi-Fi start's is taken where it joins, the start-up's in main.cpp). The evidence for where the network's lasting
// pieces sit against the earbuds' blocks. Main task.
void censusTick() {
#if CF_TEST_TOOLS
  static bool wifiWas = false;
  static bool radioWas = false;
  static bool refusedWas = false;
  static uint32_t wifiOffAt = 0;
  static uint32_t radioAt = 0;
  static uint32_t lookedAt = 0;
  const uint32_t now = millis();
  const bool wifiNow = WiFi.getMode() != WIFI_MODE_NULL;
  if (wifiWas && !wifiNow) wifiOffAt = now | 1;
  wifiWas = wifiNow;
  if (wifiOffAt && now - wifiOffAt >= 1000) {
    wifiOffAt = 0;
    memcensus::brief("Wi-Fi off 1 s ago");
  }
  const bool radioNow = leaudio::radioClaimed();
  if (radioNow && !radioWas) radioAt = now | 1;
  radioWas = radioNow;
  if (radioAt && now - radioAt >= 2000) {
    radioAt = 0;
    memcensus::brief("the earbuds' radio started 2 s ago");
  }
  if (now - lookedAt >= 500) {
    lookedAt = now;
    audio::LeLink* link = audio::Output::get().leLink();
    bool refused = false;
    if (link) {
      audio::LeLinkStatus ls;
      link->status(ls);
      refused = ls.startRefused[0] != '\0';
    }
    if (refused && !refusedWas) memcensus::brief("a stream start refused for memory");
    refusedWas = refused;
  }
#endif
}

// 7a-20 (1c): a play refused for memory is not the user's problem to solve: before the refusal is shown
// (audio::g_leRefusalRetry), the reader frees what it can (the radio's Wi-Fi off, unless a station is what plays), waits
// a moment and asks for the play once more. Still refused: the refusal shows, as before. Main task, every pass.
void refusalRetryTick() {
  enum class Retry : uint8_t { None, Freed, Asked, Shown };
  static Retry state = Retry::None;
  static uint32_t atMs = 0;
  static uint32_t lookedAt = 0;
  if (millis() - lookedAt < 200) return;
  lookedAt = millis();
  audio::LeLink* link = audio::Output::get().leLink();
  if (!link) return;
  audio::LeLinkStatus ls;
  link->status(ls);
  const bool refused = ls.startRefused[0] != '\0';
  const uint32_t now = millis();
  if (!refused) {
    if (state == Retry::Freed || state == Retry::Asked) {
      audio::log::line("radio: the play refused for memory started after the reader freed what it could");
    }
    state = Retry::None;
    audio::g_leRefusalRetry.store(false);
    return;
  }
  switch (state) {
    case Retry::None: {
      state = Retry::Freed;
      atMs = now;
      audio::g_leRefusalRetry.store(true);
      Stage stage;
      {
        audio::SpinLock::Guard guard(g_lock);
        stage = g_hs.stage;
      }
      const bool wifi = g_ownWifi && WiFi.getMode() != WIFI_MODE_NULL && (stage == Stage::Off || g_heldNow.load());
      // 7a-24 (item 5): a station that is wanted keeps its place: its Wi-Fi goes off, the earbuds' stream is started
      // first and Wi-Fi is joined again after it (streamFirstStep()), instead of the refusal ending in "no output".
      const bool stationFirst = !wifi && g_ownWifi && WiFi.getMode() != WIFI_MODE_NULL && stage != Stage::Off;
      if (wifi) {
        if (stage != Stage::Off) {
          audio::Player::get().radioDrop();
          stop();
        }
        Lease lease;
        if (lease.held()) wifiOff("Wi-Fi off: a play was refused for memory");
      } else if (stationFirst) {
        Lease lease;
        if (lease.held()) {
          wifiOffForStreamFirst("Wi-Fi off: a play was refused for memory: the earbuds' stream starts first, the "
                                "station's Wi-Fi after it");
          g_first.asked = true;
          g_first.opened = true;
          g_first.t0 = g_first.openMs = millis();  // asked for again in 1 s (Retry::Freed); waited 15 s, as above
          g_first.want = 0;
        }
      }
      audio::log::line("radio: a play was refused for memory (%s): %s, asked again in 1 s | internal RAM free %u, "
                       "largest %u", ls.startRefused,
                       wifi           ? "Wi-Fi off"
                       : stationFirst ? "the station's Wi-Fi off, the earbuds' stream first"
                                      : "nothing of the radio's to free",
                       static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                       static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
      return;
    }
    case Retry::Freed:
      if (now - atMs < 1000) return;
      state = Retry::Asked;
      atMs = now;
      memLine("a play refused for memory: asked again once");
      link->startStream();
      return;
    case Retry::Asked:
      if (now - atMs < 3000) return;  // its answer (the stream start's ask for memory waits up to 5 s; it is shown then)
      state = Retry::Shown;
      // 7a-21: a quiet restart and the play goes on from the record (network/NetSession.h restartForPlay(); it does not
      // return when it restarts). Not allowed now (a start-up made for a play, within 60 s of a quiet restart, a
      // station): the refusal shows, as before.
      audio::log::line("radio: the play is still refused for memory after the retry");
      net::restartForPlay(ls.startRefused);
      audio::g_leRefusalRetry.store(false);
      return;
    case Retry::Shown:
      return;
  }
}

// Main task, every pass: whether downloads wait for the earbud link (published for the download task), and a line when
// a wait begins and ends.
void earbudsTick() {
  dl::EarbudsGate& gate = big().earbudsGate;
  const bool claimed = leaudio::radioClaimed();
  const bool settling = dl::earbudsSettling(claimed, fast::controllerOn(), leaudio::busy());
  const bool was = gate.waiting();
  const uint32_t now = millis();
  const bool wait = gate.update(now, settling, claimed);
  g_earbudsWait.store(wait);
  // Said only while a download works (the gate follows every search, a download or not).
  const bool downloading = bg::busy();
  if (wait && !was && downloading) {
    audio::log::line("radio: downloads wait: the earbud link is %s", fast::controllerOn() ? "looking for the earbuds"
                                                                                       : "starting");
  }
  const dl::EarbudsGate::End end = gate.ended();
  if (end != dl::EarbudsGate::End::None && downloading) {
    audio::log::line("radio: downloads go on after %lu ms (%s): %s", static_cast<unsigned long>(now - gate.sinceMs()),
                     end == dl::EarbudsGate::End::Calm         ? "the earbud link settled"
                     : end == dl::EarbudsGate::End::NotClaimed ? "the earbuds' radio did not start"
                                                               : "waited long enough",
                     dl::modeName(fast::modeNow()));
  }
}

// Main task, Join: Wi-Fi beside the earbuds; then the reader goes on with the stream (and a logo on the card).
// 7a-20: a pass at a time (joinPass()): the screen stays alive while the earbuds' stream starts and Wi-Fi joins.
void joinStage() {
  char error[64] = "";
  if (!buffers()) {
    giveUp("no memory for the buffers");
    return;
  }
  const JoinNow j = joinPass(true, "a station", error, sizeof(error));
  if (j == JoinNow::Joining) return;
  if (j == JoinNow::Failed) {
    giveUp(error);
    return;
  }
  {
    audio::SpinLock::Guard guard(g_lock);
    g_hs.joined();
  }
  wake();
}

}  // namespace

// ---- The module's face ----

bool logoRef(const Station& s, audio::CoverRef& out) {
  static const char* kExt[] = {"jpg", "png"};
  for (int i = 0; i < 2; i++) {
    char path[96];
    logoPath(s, kExt[i], path, sizeof(path));
    if (!Storage.exists(path)) continue;
    HalFile f = Storage.open(path, O_RDONLY);
    if (!f) continue;
    const size_t size = f.fileSize();
    f.close();
    if (size == 0) continue;
    out = audio::CoverRef{};
    snprintf(out.path, sizeof(out.path), "%s", path);
    out.offset = 0;
    out.length = static_cast<uint32_t>(size);
    out.type = i == 0 ? audio::CoverType::Jpeg : audio::CoverType::Png;
    return true;
  }
  return false;
}

bool fetch(const char* path, const char*& body, size_t& length, char* error, const size_t errorCap) {
  body = "";
  length = 0;
  if (!buffers()) {
    snprintf(error, errorCap, "No memory");
    return false;
  }
  if (!g_apiBody) g_apiBody = static_cast<char*>(heap_caps_malloc(kApiMax + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!g_apiBody) {
    snprintf(error, errorCap, "No memory");
    return false;
  }
  // 7a-2: one connection at a time. 7a-1 opened the directory beside the station's stream; with about 5 KB of
  // internal RAM free there was no room for it, three servers were tried for 7 s each and the stream starved.
  // The reader closes the station's connection for the question (after the piece being read, for a station in
  // pieces), what is buffered plays on, and the station is opened again after the answer (giveLease()).
  bool wasStream;
  {
    audio::SpinLock::Guard guard(g_lock);
    wasStream = g_hs.stage == Stage::Stream;
  }
  // 7a-24 (item 3): the directory borrows the network from a station that plays as Find does: only with its sound in
  // hand covering it, and cut at the floor in any step (it had neither: a 12 s read beside a station could take it dry).
  Borrow borrow;
  if (!borrowReady(nullptr, borrow, error, errorCap)) {
    snprintf(error, errorCap, "The station list did not answer");
    return false;
  }
  Lease lease(&borrowDryNow);
  if (!lease.held() || borrowDryNow()) {
    snprintf(error, errorCap, "The station list did not answer");
    return false;
  }
  // The earbuds' stream first, as for a station: the station chosen from this list then uses the same Wi-Fi.
  if (!join(error, errorCap, &borrowDryNow, true, "the station list")) return false;
  const uint32_t t0 = millis();
  bool open = false;
  g_api.waiting = &borrowDryNow;
  for (const char* host : kApiHosts) {
    char url[520];
    snprintf(url, sizeof(url), "http://%s%s", host, path);
    borrowLimit(g_api.limit);
    const bool up = g_api.get(url, false);
    g_api.limit.clear();
    if (up) {
      open = true;
      break;
    }
    audio::log::line("radio: directory %s: %s", host, g_api.error);
    if (wasStream || borrowDryNow()) break;  // a station is waiting: one try
  }
  g_api.waiting = nullptr;
  size_t n = 0;
  if (open) {
    const uint32_t deadline = millis() + (wasStream ? 12000 : 20000);
    while (n < kApiMax && static_cast<int32_t>(deadline - millis()) > 0) {
      if (borrowDryNow()) break;  // 7a-24: at the station's floor: what came so far is not a whole answer
      const int got = g_api.read(reinterpret_cast<uint8_t*>(g_apiBody) + n, kApiMax - n);
      if (got < 0) break;
      if (got == 0) {
        delay(4);
        continue;
      }
      n += static_cast<size_t>(got);
    }
  }
  g_api.close();
  if (!open || g_borrowDry) {
    snprintf(error, errorCap, "The station list did not answer");
    return false;
  }
  g_apiBody[n] = '\0';
  body = g_apiBody;
  length = n;
  g_lastUseMs = millis();
  char what[96];
  snprintf(what, sizeof(what), "directory answered %u bytes in %lu ms", static_cast<unsigned>(n),
           static_cast<unsigned long>(millis() - t0));
  memLine(what);
  if (n == 0) {
    snprintf(error, errorCap, "The station list did not answer");
    return false;
  }
  return true;
}

namespace {
// 7a-23: fetchUrl()'s caller's cut(), asked after the borrow's floor (urlCut()).
const char* (*g_urlCut)() = nullptr;
const char* urlCut() {
  if (const char* dry = borrowDryNow()) return dry;
  return g_urlCut ? g_urlCut() : nullptr;
}
}  // namespace

bool fetchUrl(const char* url, const size_t cap, const uint32_t limitMs, const char* (*callerCut)(),
              bool (*enough)(void*, const char*, size_t), void* ctx, const char*& body, size_t& length, char* error,
              const size_t errorCap) {
  body = "";
  length = 0;
  g_urlCut = callerCut;
  const auto cut = &urlCut;
  if (!g_apiBody) g_apiBody = static_cast<char*>(heap_caps_malloc(kApiMax + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!g_apiBody) {
    snprintf(error, errorCap, "No memory");
    return false;
  }
  // 7a-19: only while a station that plays has the sound in hand to cover it.
  Borrow borrow;
  if (!borrowReady(callerCut, borrow, error, errorCap)) return false;
  // As fetch(): the reader lets go of the network first (a station's buffered sound plays on). 7a-18: a download
  // holding it gives way at its next piece; the screen's input is read meanwhile (cut()).
  Lease lease(cut);
  if (!lease.held() || borrowDryNow()) {
    snprintf(error, errorCap, "%s", borrowDryNow() ? kBorrowDryWords : cut() ? "cut" : "the network is busy");
    return false;
  }
  if (!join(error, errorCap, cut, false, "Find")) {
    if (borrowDryNow()) snprintf(error, errorCap, "%s", kBorrowDryWords);  // 7a-23: a failure, not a press
    return false;
  }
  const size_t want = cap < kApiMax ? cap : kApiMax;
  const uint32_t t0 = millis();
  g_api.waiting = cut;
  g_api.memoryFloor = true;  // 7a-15: no handshake into too little internal RAM ("Could not load" instead)
  borrowLimit(g_api.limit);  // 7a-23
  const bool open = g_api.get(url, false);
  const bool dry = !open && borrowWentDry(g_api);
  g_api.limit.clear();
  g_api.memoryFloor = false;
  g_api.waiting = nullptr;
  const char* cutBy = open || dry ? nullptr : g_api.cut;
  size_t n = 0;
  if (open) {
    const uint32_t deadline = millis() + limitMs;
    while (n < want && static_cast<int32_t>(deadline - millis()) > 0) {
      if ((cutBy = cut()) != nullptr) break;
      const int got = g_api.read(reinterpret_cast<uint8_t*>(g_apiBody) + n, want - n);
      if (got < 0) break;
      if (got == 0) {
        delay(4);
        continue;
      }
      n += static_cast<size_t>(got);
      if (enough && enough(ctx, g_apiBody, n)) break;
    }
  }
  g_api.close();
  g_lastUseMs = millis();
  // 7a-23: cut for the station's sound: a failure ("Could not load"), not a press.
  if (dry || (cutBy && g_borrowDry)) {
    snprintf(error, errorCap, "%s", kBorrowDryWords);
    return false;
  }
  if (cutBy) {
    snprintf(error, errorCap, "cut");
    return false;
  }
  if (!open) {
    snprintf(error, errorCap, "%s", g_api.error);
    return false;
  }
  g_apiBody[n] = '\0';
  body = g_apiBody;
  length = n;
  char what[96];
  snprintf(what, sizeof(what), "find: %u bytes in %lu ms", static_cast<unsigned>(n),
           static_cast<unsigned long>(millis() - t0));
  memLine(what);
  return true;
}

namespace {
// 7a-15: the request fetchStream() runs (under the lease: one at a time), and when its cut() was last asked.
const card::StreamAsk* g_stream = nullptr;
uint32_t g_streamAskedMs = 0;
bool g_streamYield = false;  // 7a-18: it stopped because the main task wants the network

// Asked again and again while the request waits and reads: the caller's cut() at most every 20 ms (it may read the
// screen's input). 7a-18: on the download task, the main task waiting for the network ends it too (it gives way).
const char* streamCut() {
  const card::StreamAsk* a = g_stream;
  if (!a) return nullptr;
  if (const char* dry = borrowDryNow()) return dry;  // 7a-23: a borrow at the station's floor
  if (g_mainWaits.load() > 0 && bg::onTask()) {
    g_streamYield = true;
    return "the network is wanted";
  }
  if (!a->cut) return nullptr;
  const uint32_t now = millis();
  if (now - g_streamAskedMs < 20) return nullptr;
  g_streamAskedMs = now;
  return a->cut(a->ctx) ? "cut" : nullptr;
}

// While fetchStream() waits for the network or a join: the caller's own cut() only (7a-23: and a borrow's floor).
const char* waitCut() {
  if (const char* dry = borrowDryNow()) return dry;
  const card::StreamAsk* a = g_stream;
  return a && a->cut && a->cut(a->ctx) ? "cut" : nullptr;
}
}  // namespace

card::StreamResult fetchStream(const card::StreamAsk& a) {
  card::StreamResult r;
  const auto fail = [&r](const card::End e, const char* why) {
    r.end = e;
    snprintf(r.error, sizeof(r.error), "%s", why);
    return r;
  };
  g_stream = &a;
  g_streamAskedMs = 0;
  g_streamYield = false;
  struct Done {
    ~Done() { g_stream = nullptr; }
  } done;
  char error[64] = "";
  // 7a-18: the download task asks the main task for the join before it takes the network (the main task may be
  // waiting for the network itself, and cannot join meanwhile).
  if (bg::onTask() && !joinForTask(error, sizeof(error), &waitCut)) {
    return fail(strcmp(error, "cut") == 0 ? card::End::Cut : card::End::NoWifi, error);
  }
  // 7a-19: a request of the main task's (Find) only while a station that plays has the sound in hand to cover it.
  Borrow borrow;
  if (!bg::onTask() && !borrowReady(&waitCut, borrow, error, sizeof(error))) {
    return fail(strcmp(error, "cut") == 0 ? card::End::Cut : card::End::Busy, error);
  }
  // As fetch(): the reader lets go of the network first (a station's buffered sound plays on).
  Lease lease(&waitCut);
  // 7a-23: a borrow at the station's floor is a request that got no answer ("Could not load"), not a press.
  if (borrowDryNow()) return fail(card::End::Floor, kBorrowDryWords);
  if (!lease.held()) return fail(waitCut() ? card::End::Cut : card::End::Busy, "the network is busy");
  if (!g_apiBody) g_apiBody = static_cast<char*>(heap_caps_malloc(kApiMax + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!g_apiBody) return fail(card::End::NoMemory, "No memory");
  // The earbuds do not wait for this Wi-Fi while the main task uses it (leaudio::memoryHeld(); loop() says it again
  // once this is over): a Bluetooth start short of memory is refused at once instead of waiting for an answer. 7a-19: a
  // download's (the download task's) steps aside for them instead (loop(), giveWifiForEarbuds()).
  if (!bg::onTask()) leaudio::memoryHeld(false);
  if (bg::onTask() ? !online() : !join(error, sizeof(error), &waitCut, false, "Find")) {
    if (borrowDryNow()) return fail(card::End::Floor, kBorrowDryWords);  // 7a-23
    if (!bg::onTask() && strcmp(error, "cut") == 0) return fail(card::End::Cut, "cut");  // 7a-20: a press, not Wi-Fi
    // 7a-19: let go for the earbuds' radio between the join and the lease: the download goes on once they settle.
    if (bg::onTask() && g_earbudsWait.load()) return fail(card::End::Yielded, "Wi-Fi let go for the earbuds");
    return fail(card::End::NoWifi, error[0] ? error : "Wi-Fi dropped");
  }
  // 7a-18: this connection's settings (FastDownload.h): with Bluetooth off, power saving off and a wide window.
  fast::Scope settings(a.mode);
  static_assert(2 * card::kPieceBytes <= kApiMax, "two pieces fit the directory's buffer");
  // rc3: a smaller piece when asked (a feed read only up to what is new: its parser may stop sooner).
  const size_t pieceCap = a.pieceBytes > 0 && a.pieceBytes < card::kPieceBytes ? a.pieceBytes : card::kPieceBytes;
  // PSRAM: the pieces are not held in internal RAM. Two in turn when the caller writes one while the next is read.
  uint8_t* const pieces[2] = {reinterpret_cast<uint8_t*>(g_apiBody),
                              reinterpret_cast<uint8_t*>(g_apiBody) + (a.twoPieces ? card::kPieceBytes : 0)};
  int turn = 0;
  // The caller's last piece is on the card before the buffers are let go (the lease ends after this).
  struct Settle {
    const card::StreamAsk& a;
    ~Settle() {
      if (a.settle) a.settle(a.ctx);
    }
  } settle{a};
  const uint32_t t0 = millis();
  g_api.waiting = &streamCut;
  g_api.memoryFloor = true;
  g_api.partialOk = a.partial;
  g_api.lowest = 0;
  // 7a-23: the widgets' POST (never redirected: it carries a key) and a longer wait for a slow server's answer.
  const bool post = a.method && strcmp(a.method, "POST") == 0;
  g_api.method = a.method;
  g_api.send = a.send;
  g_api.sendLen = a.sendLen;
  g_api.headWaitMs = a.headWaitMs;
  borrowLimit(g_api.limit);  // 7a-23: a borrow's connect, handshake and head end before the station's floor
  const bool open = g_api.get(a.url, false, a.extra ? a.extra : "", post ? 0 : card::kMaxRedirects);
  const bool dry = !open && borrowWentDry(g_api);
  g_api.limit.clear();
  g_api.method = nullptr;
  g_api.send = nullptr;
  g_api.sendLen = 0;
  g_api.headWaitMs = 0;
  r.headLate = !open && g_api.headLate;
  g_api.waiting = nullptr;
  g_api.memoryFloor = false;
  g_api.partialOk = false;
  uint32_t lowest = g_api.lowest;
  const auto noteRam = [&lowest]() {
    const uint32_t f = static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    if (lowest == 0 || f < lowest) lowest = f;
  };
  noteRam();
  if (!open) {
    const card::End e = dry                                       ? card::End::Floor
                        : g_streamYield                            ? card::End::Yielded
                        : g_api.cut                                ? card::End::Cut
                        : g_api.lowMemory                          ? card::End::LowMemory
                        : strncmp(g_api.error, "answered", 8) == 0 ? card::End::Refused
                                                                   : card::End::NoAnswer;
    r.code = e == card::End::Refused ? g_api.code : 0;
    r.lowestInternal = lowest;
    g_api.close();
    g_lastUseMs = millis();
    return fail(e, dry ? kBorrowDryWords : g_api.error);
  }
  r.code = g_api.code;
  card::Answer answer;
  answer.code = g_api.code;
  answer.length = g_api.length;
  answer.rangeFirst = g_api.rangeFirst;
  answer.rangeTotal = g_api.rangeTotal;
  snprintf(answer.version, sizeof(answer.version), "%s",
           g_api.etag[0] && !g_api.etagWeak ? g_api.etag : g_api.lastModified);
  snprintf(answer.etag, sizeof(answer.etag), "%s", g_api.etag);  // rc3: a feed's conditional request
  snprintf(answer.lastModified, sizeof(answer.lastModified), "%s", g_api.lastModified);
  answer.acceptRanges = g_api.acceptRanges;
  r.end = card::End::Stopped;  // head() or body() said no, unless the loop ends otherwise
  size_t held = 0;
  // The piece to the caller, then the next is read into the other one. False: body() wants no more.
  const auto hand = [&]() -> bool {
    if (held == 0) return true;
    const bool more = !a.body || a.body(a.ctx, pieces[turn], held);
    r.bytes += held;
    held = 0;
    turn ^= 1;
    g_lastUseMs = millis();  // a transfer that runs is use: the 3-minute rule starts again from its end
    noteRam();
    return more;
  };
  uint32_t lastByteMs = millis();
  uint32_t pieceSinceMs = lastByteMs;
  bool go = !a.head || a.head(a.ctx, answer);
  while (go) {
    if (streamCut()) {
      // 7a-23: at a borrow's floor the transfer failed (its part kept, as for a dropped connection).
      r.end = g_streamYield ? card::End::Yielded : g_borrowDry ? card::End::Floor : card::End::Cut;
      if (g_borrowDry) snprintf(r.error, sizeof(r.error), "%s", kBorrowDryWords);
      break;
    }
    const int got = g_api.read(pieces[turn] + held, pieceCap - held);
    const uint32_t now = millis();
    if (got < 0) {
      if (hand()) r.end = g_api.ended() ? card::End::Whole : card::End::Short;
      break;
    }
    if (got > 0) {
      if (held == 0) pieceSinceMs = now;
      held += static_cast<size_t>(got);
      lastByteMs = now;
      if (held == pieceCap) go = hand();
      continue;
    }
    // Nothing now. What is held goes on after a second (a slow host still moves the screen's percentage).
    if (held > 0 && now - pieceSinceMs >= 1000) {
      go = hand();
      continue;
    }
    if (now - lastByteMs >= card::kStallMs) {
      if (hand()) r.end = card::End::Stalled;
      break;
    }
    delay(4);
  }
  g_api.close();
  g_lastUseMs = millis();
  r.lowestInternal = lowest;
  const uint32_t ms = millis() - t0;
  char what[120];
  snprintf(what, sizeof(what), "stream: %llu bytes in %lu ms (%lu B/s), %s", static_cast<unsigned long long>(r.bytes),
           static_cast<unsigned long>(ms), static_cast<unsigned long>(ms ? r.bytes * 1000ull / ms : 0),
           card::endName(r.end));
  memLine(what);
  return r;
}

bool joinWifi(char* error, const size_t errorCap) {
  // 7a-18: from the download task, the main task joins (joinForTask()).
  if (bg::onTask()) return joinForTask(error, errorCap, nullptr);
  Lease lease;
  if (!lease.held()) {
    snprintf(error, errorCap, "the network is busy");
    return false;
  }
  return join(error, errorCap);
}

// 7a-19: also while the downloads wait for the earbud link (a download that gave way waits on, CardDownload.cpp).
bool networkWanted() { return g_mainWaits.load() > 0 || g_mainHolds.load() || g_earbudsWait.load(); }

bool earbudsWait() { return g_earbudsWait.load(); }

void wifiOffNow() {
  stop();
  Lease lease;
  if (!lease.held()) return;
  if (g_ownWifi) wifiOff("Wi-Fi off: asked from the console");
  else memLine("console: Wi-Fi is not the radio's, or is off");
}

// TEST (7a-17 speed test): the console turns Wi-Fi's power saving off and on, to measure what it costs in speed.
// On by default: nothing changes unless the console says so.
void testPowerSave(const bool on) { fast::setPowerSaving(on); }

// 7a-18 TEST: the speed test's reading, and SPEEDCARD's: each 32 KB piece written to a scratch file on the card as
// CardDownload writes (8 KB writes, the audio ring looked at before each), the network's time and the card's apart.
// The read size, the wait between empty reads and the write size are the console's (CMD:RADIO FAST), else as before.
namespace {
constexpr const char* kSpeedScratch = "/.crosspoint/speedcard.tmp";

void speedRun(const char* url, const bool toCard) {
  const char* label = toCard ? "speed card" : "speed test";
  char error[64] = "";
  if (!buffers()) {
    audio::log::line("radio: %s: no memory", label);
    return;
  }
  const size_t chunk = fast::readChunk(kChunk);
  const uint32_t waitMs = fast::idleWaitMs(2);
  const size_t writeBytes = fast::cardWrite(8 * 1024);
  uint8_t* buf = g_buf;
  if (chunk > kChunk || toCard) {
    if (!g_apiBody) g_apiBody = static_cast<char*>(heap_caps_malloc(kApiMax + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!g_apiBody) {
      audio::log::line("radio: %s: no memory", label);
      return;
    }
    buf = reinterpret_cast<uint8_t*>(g_apiBody);  // PSRAM, as fetchStream()'s pieces
  }
  stop();
  Lease lease;
  if (!lease.held()) return;
  if (!join(error, sizeof(error))) {
    audio::log::line("radio: %s: %s", label, error);
    return;
  }
  HalFile file;
  if (toCard) {
    file = Storage.open(kSpeedScratch, O_WRONLY | O_CREAT | O_TRUNC);
    if (!file) {
      audio::log::line("radio: %s: %s could not be made", label, kSpeedScratch);
      return;
    }
  }
  const uint32_t openAt = millis();
  if (!g_api.get(url, false)) {
    audio::log::line("radio: %s: %s", label, g_api.error);
    if (toCard) {
      file.close();
      Storage.remove(kSpeedScratch);
    }
    return;
  }
  const uint32_t t0 = millis();
  uint32_t mark = t0;
  uint64_t readUs = 0, idleUs = 0, cardUs = 0, ringUs = 0;
  uint32_t reads = 0, idles = 0, writes = 0;
  size_t total = 0;
  size_t window = 0;
  size_t held = 0;
  bool cardFailed = false;
  uint32_t lowest = static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  // The piece to the card, as CardDownload's onBody(): the audio ring first, then writes of writeBytes.
  const auto writePiece = [&]() {
    for (size_t at = 0; at < held && !cardFailed;) {
      const size_t w = std::min(writeBytes, held - at);
      const uint32_t r0 = micros();
      for (uint32_t waited = 0; !audio::cover::cardWorkAllowed() && waited < 30000; waited += 20) delay(20);
      const uint32_t w0 = micros();
      ringUs += w0 - r0;
      if (file.write(buf + at, w) != w) cardFailed = true;
      cardUs += micros() - w0;
      writes++;
      at += w;
    }
    held = 0;
  };
  while (millis() - t0 < 15000 && !cardFailed) {
    const size_t want = toCard ? std::min(chunk, card::kPieceBytes - held) : chunk;
    const uint32_t r0 = micros();
    const int got = g_api.read(buf + held, want);
    readUs += micros() - r0;
    if (got < 0) break;
    if (got == 0) {
      const uint32_t w0 = micros();
      delay(waitMs);
      idleUs += micros() - w0;
      idles++;
    } else {
      reads++;
      total += static_cast<size_t>(got);
      window += static_cast<size_t>(got);
      if (toCard) {
        held += static_cast<size_t>(got);
        if (held >= card::kPieceBytes) writePiece();
      }
    }
    const uint32_t freeNow = static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    if (freeNow < lowest) lowest = freeNow;
    if (millis() - mark >= 3000) {
      audio::log::line("radio: %s: %u B/s over the last 3 s", label, static_cast<unsigned>(window * 1000 / (millis() - mark)));
      mark = millis();
      window = 0;
    }
  }
  if (toCard && held > 0) writePiece();
  g_api.close();
  const uint32_t ms = millis() - t0;
  if (toCard) {
    file.close();
    Storage.remove(kSpeedScratch);
  }
  const auto msOf = [](const uint64_t us) { return static_cast<unsigned long>(us / 1000); };
  const auto rate = [](const size_t bytes, const uint64_t us) {
    return static_cast<unsigned long>(us ? bytes * 1000000ull / us : 0);
  };
  char setup[200];
  fast::describeNow(setup, sizeof(setup));
  audio::log::line("radio: %s: in force: %s", label, setup);
  fast::describeSetup(setup, sizeof(setup));
  audio::log::line("radio: %s: %s", label, setup);
  audio::log::line("radio: %s: %lu ms: network %lu (reads %lu in %lu, idle waits %lu in %lu) = %lu B/s while on it | "
                   "opening %lu ms",
                   label, static_cast<unsigned long>(ms), msOf(readUs + idleUs), msOf(readUs),
                   static_cast<unsigned long>(reads), msOf(idleUs), static_cast<unsigned long>(idles),
                   rate(total, readUs + idleUs), static_cast<unsigned long>(t0 - openAt));
  if (toCard) {
    audio::log::line("radio: %s: card %lu ms in %lu writes of %u = %lu B/s while writing | audio ring %lu ms%s", label,
                     msOf(cardUs), static_cast<unsigned long>(writes), static_cast<unsigned>(writeBytes),
                     rate(total, cardUs), msOf(ringUs), cardFailed ? " | A WRITE FAILED" : "");
  }
  audio::log::line("radio: %s: internal RAM lowest during it %u%s", label, static_cast<unsigned>(lowest),
                   toCard ? " | the scratch file is removed" : "");
  char what[96];
  snprintf(what, sizeof(what), "%s: %u bytes in %lu ms = %u B/s, Wi-Fi %d dBm", label, static_cast<unsigned>(total),
           static_cast<unsigned long>(ms), static_cast<unsigned>(ms ? total * 1000ull / ms : 0), static_cast<int>(WiFi.RSSI()));
  memLine(what);
  g_lastUseMs = millis();
}
}  // namespace

void speedTest(const char* url) { speedRun(url, false); }
void speedCard(const char* url) { speedRun(url, true); }

void start(const Station& s) {
  const uint32_t now = millis();
  big().ui = s;
  {
    audio::SpinLock::Guard guard(g_lock);
    g_want = s;
    g_hs.start(now);
    g_song[0] = '\0';
  }
  g_ring.close();
  g_rebuffer = false;
  g_lastUseMs = now;
  if (!ensureTask()) {
    audio::log::line("radio: %s: given up (no memory for the reader task)", s.name);
    audio::SpinLock::Guard guard(g_lock);
    g_hs.taken(g_hs.gen);
    g_hs.joinFailed();
    return;
  }
  wake();
}

void stop() {
  const uint32_t now = millis();
  {
    audio::SpinLock::Guard guard(g_lock);
    if (!g_hs.stop(now)) return;
    if (!g_task) g_hs.taken(g_hs.gen);  // no reader: nothing to close
  }
  g_ring.close();
  g_rebuffer = false;
  g_lastUseMs = now;
  wake();
}

// 7a-20: the station list counts as a station's use (its 3-minute rule); a Find screen as any other use.
void browsing() {
  g_lastUseMs = millis();
  g_stationUseMs = millis();
}
void findShown() { g_lastUseMs = millis(); }

bool aheadWanted() { return !g_aheadSession && g_aheadOkNow; }

void logosAhead(const StationList& stations) {
  g_aheadSession = true;  // looked at once per Wi-Fi session, whatever comes of it
  if (!ensureTask()) return;
  Big& b = big();
  {
    audio::SpinLock::Guard guard(g_lock);
    if (b.aheadPosted) return;  // the reader still has the last one (it is let go at Wi-Fi off)
  }
  // The reader does not look at the list until it is posted: it is this task's to fill.
  b.ahead.clear();
  b.aheadAt = b.aheadFetched = b.aheadNot = b.aheadHad = 0;
  if (!b.ahead.reserve(stations.count() > 0 ? stations.count() : 1)) return;
  for (int i = 0; i < stations.count(); i++) {
    const Station& s = stations.at(i);
    if (!isHttp(s.logo)) continue;
    const uint32_t h = hashOf(s.id[0] ? s.id : s.url);  // as logoPath(): one logo file per station
    bool twice = false;
    for (int k = 0; k < b.ahead.count() && !twice; k++) {
      const Station& t = b.ahead.at(k);
      twice = hashOf(t.id[0] ? t.id : t.url) == h;
    }
    if (!twice) b.ahead.add(s);
  }
  if (b.ahead.count() == 0) return;
  audio::log::line("radio: logos ahead: %d stations of Favorites and recently played to look at", b.ahead.count());
  {
    audio::SpinLock::Guard guard(g_lock);
    b.aheadPosted = true;
  }
  wake();
}

Phase phase() {
  audio::SpinLock::Guard guard(g_lock);
  return g_hs.phase;
}
void song(char* out, const size_t cap) {
  if (cap == 0) return;
  const Big& b = big();
  audio::SpinLock::Guard guard(g_lock);
  const size_t n = std::min(strlen(b.song), cap - 1);
  memcpy(out, b.song, n);
  out[n] = '\0';
}
bool takeChanged() {
  audio::SpinLock::Guard guard(g_lock);
  return g_hs.takeChanged();
}
bool takeFailed() {
  audio::SpinLock::Guard guard(g_lock);
  return g_hs.takeFailed();
}
bool holdsWifi() {
  bool wanted;
  {
    audio::SpinLock::Guard guard(g_lock);
    wanted = g_hs.stage != Stage::Off;
  }
  return g_ownWifi && wanted && WiFi.getMode() != WIFI_MODE_NULL;
}

bool borrowOk() {
  uint32_t left = 0;
  const bool drains = stationDrains(left);
  return handoff::borrowPlan(drains, left, handoff::kBorrowWaitMs) == handoff::Borrow::Go;
}

void updateBegins() { g_updateWaits.begin(); }
bool stationWanted() {
  uint32_t inHand = 0;
  return stationSound(inHand) != handoff::StationSound::None;
}

void loop() {
  // 7a-5: the https library's one-time set-up at start-up. Done at the first https connection instead, its few small
  // lasting pieces (locks) landed in the middle of the internal RAM left beside the earbuds and Wi-Fi: the largest
  // free block after Wi-Fi off fell from 15 KB to 8.7 KB, and the earbuds' stream needs 8 KB to start.
  static bool tlsEarly = false;
  if (!tlsEarly) {
    tlsEarly = true;
    if (tlsReady()) wolfSSL_Init();
  }
  // 7a-18: a join the download task asked for, a step a pass.
  joinStep();
  // 7a-27: the station's recent peak of sound in hand (stationSound() notes it), looked at twice a second.
  {
    static uint32_t peakLookMs = 0;
    if (millis() - peakLookMs >= 500) {
      peakLookMs = millis();
      uint32_t inHand = 0;
      stationSound(inHand);
    }
  }
  audio::Player& player = audio::Player::get();
  // 7a-2: paused with the engine on the stream, the station is read on until the buffer is full, so play goes on
  // at once. Paused for longer than kHeldMaxMs, the stream is let go and play opens the station again.
  const bool held = player.radioHeld();
  g_heldNow = held;
  g_engineOnNow = player.radioEngineOn();
  // Only this task posts commands, so a turn seen here as the main task's stays so until it acts.
  Stage stage;
  bool mine;
  bool reading;
  bool dropped;
  bool logoFetched = false;
  bool logo;
  {
    audio::SpinLock::Guard guard(g_lock);
    stage = g_hs.stage;
    mine = g_hs.mainsTurn();
    reading = g_hs.reading();
    dropped = g_hs.takeDropped();
    logo = g_hs.takeLogo(logoFetched);
  }
  if (dropped) wifiOff("Wi-Fi off after the drop");
  if (logo) logoPicture(logoFetched);
  // 7a-11: the radio's idle Wi-Fi is given back only when the earbuds' first stream start would otherwise be refused
  // for internal RAM: the start asks (leaudio::memoryAsked()) and checks again once this answers. A song started while
  // the earbuds stream, or on the wired route, leaves it to the 3-minute rule below. (7a-9 turned it off for every new
  // source: a song started while the earbuds streamed dropped it, and back on the station a minute later the join
  // took 17 s.)
  // 7a-19: a download's Wi-Fi is held for them too: it steps aside (giveWifiForEarbuds()).
  earbudsTick();
  censusTick();
  refusalRetryTick();
  if (stage != Stage::Off) g_stationUseMs = millis();
  // 7a-20: a join's end nobody took (a Find request cut by a press while it joined): nothing waits for it any more.
  if (stage == Stage::Off && !bg::busy()) {
    JoinAsk end = JoinAsk::Joined;
    if (!g_joinAsk.compare_exchange_strong(end, JoinAsk::None)) {
      end = JoinAsk::Failed;
      g_joinAsk.compare_exchange_strong(end, JoinAsk::None);
    }
  }
  const bool wifiOn = WiFi.getMode() != WIFI_MODE_NULL;
  // 7a-20 (1a): a paused station gives its Wi-Fi too (handoff::memoryGive()).
  const handoff::Give give =
      handoff::memoryGive(g_ownWifi, wifiOn, stage, net::running(), bg::busy(), g_mainHolds.load(),
                          g_joinAsk.load() != JoinAsk::None, held);
  leaudio::memoryHeld(give != handoff::Give::Nothing);
  // 7a-15: the earbuds ask for it as their Bluetooth starts too (leaudio/manager.cpp ensureRadio()).
  if (leaudio::memoryAsked()) {
    leaudio::memoryGivenBack(give == handoff::Give::Idle            ? releaseIdleWifi("the earbuds ask for it")
                             : give == handoff::Give::Download      ? giveWifiForEarbuds()
                             : give == handoff::Give::PausedStation ? releasePausedStation()
                                                                    : false);
    if (give == handoff::Give::PausedStation) return;
  }
  if (stage == Stage::Off) {
    // 7a-23: a download running or between its files, the join it asked for, a network session (Home's update on this
    // Wi-Fi, Podcasts') and a request of the main task's are use while they last: the 3-minute rule (and the 20 s one)
    // count from their end. 7a-21 switched Wi-Fi off 140 ms into a download's join, the timer still at the use before.
    if (netBusy() || g_mainHolds.load()) g_lastUseMs = millis();
    const uint32_t sinceUse = millis() - g_lastUseMs.load();
    const bool stationRecent = g_stationUseMs != 0 && millis() - g_stationUseMs < kIdleOffMs;
    if (mine && g_ownWifi && static_cast<int32_t>(sinceUse) >= static_cast<int32_t>(kIdleOffMs)) {
      // 7a-13: the reader may be fetching a logo ahead of time: it lets go of the network first.
      aheadSay(false, stage);
      Lease lease;
      if (lease.held()) wifiOff("Wi-Fi off: radio not used for 3 minutes");
      return;
    }
    if (mine && handoff::quietOff(g_ownWifi, wifiOn, stage, netBusy(), g_mainHolds.load(), sinceUse, stationRecent)) {
      aheadSay(false, stage);
      Lease lease;
      if (lease.held()) wifiOff("Wi-Fi off: no download or Find has used it for 20 s, and no station wants it");
      return;
    }
    aheadSay(mine && handoff::wifiGivable(g_ownWifi, WiFi.getMode() != WIFI_MODE_NULL, stage, netBusy()) && online(),
             stage);
    return;
  }
  aheadSay(false, stage);
  coextest::note();
  if (held && player.radioHeldMs() >= kHeldMaxMs) {
    player.radioDrop();
    stop();
    return;
  }
  if (!player.radioWanted() && !held) {
    stop();
    return;
  }
  if (mine && stage == Stage::Join) {
    joinStage();
    return;
  }
  if (!reading) return;
  const uint32_t now = millis();
  audio::NowPlaying np;
  player.snapshot(np);
  const uint32_t startBytes = g_startBytes.load();
  // Enough is buffered and the engine is not on the stream (the start, or after a gap the decoder gave up on).
  if (!player.radioEngineOn() && g_ring.fill() >= startBytes) {
    audio::setRadioSource(&g_ring);
    audio::setRadioBufferedProbe(&bufferedNowMs);  // 7a-13: for the AAC decoder's fallback rule
    player.radioStreamReady(g_mp3.load() ? "mp3" : "aac");
    g_playStartMs.store(millis());  // 7a-20: the song details are asked for a few seconds after this
    char what[80];
    snprintf(what, sizeof(what), "%lu KB buffered: the player starts",
             static_cast<unsigned long>(g_ring.fill() / 1024));
    memLine(what);
  }
  // What is still to be heard: the decoded sound in the output's ring and the station's bytes in ours.
  if (player.radioEngineOn() && !held) {
    audio::Output& out = audio::Output::get();
    const uint32_t rate = out.leRate() ? out.leRate() : 48000;
    const uint32_t pcmMs = static_cast<uint32_t>(static_cast<uint64_t>(out.ring().available()) * 1000 / (rate * 4));
    const uint32_t perSecond = startBytes / kStartSeconds ? startBytes / kStartSeconds : 16000;
    const uint32_t leftMs = pcmMs + static_cast<uint32_t>(static_cast<uint64_t>(g_ring.fill()) * 1000 / perSecond);
    if (!g_rebuffer && np.radioLive && leftMs < kRebufferLowMs) {
      g_rebuffer = true;
      g_rebufferMs = now;
      player.radioRebuffer(true);
      audio::log::line("radio: the buffer ran out (%lu ms left): the sound waits while it fills",
                       static_cast<unsigned long>(leftMs));
    } else if (g_rebuffer && (leftMs >= kRebufferSeconds * 1000 || g_ring.room() < kChunk * 4)) {
      g_rebuffer = false;
      player.radioRebuffer(false);
      audio::log::line("radio: %lu ms buffered after %lu ms: the sound goes on", static_cast<unsigned long>(leftMs),
                       static_cast<unsigned long>(now - g_rebufferMs));
    }
  } else {
    g_rebuffer = false;
  }
  audio::SpinLock::Guard guard(g_lock);
  g_hs.showing(np.radioLive);
}

}  // namespace radio::device

#else

namespace radio::device {
bool holdsWifi() { return false; }
bool borrowOk() { return true; }
void updateBegins() {}
bool stationWanted() { return false; }
bool earbudsWait() { return false; }
}  // namespace radio::device

#endif  // CF_RADIO
