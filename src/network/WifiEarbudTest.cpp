#include "WifiEarbudTest.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO_LE && CF_TEST_TOOLS && !defined(SIMULATOR)

#include <Arduino.h>
#include <WiFi.h>
#include <esp_heap_caps.h>

#include <cstdlib>
#include <cstring>
#include <strings.h>

#include "NetSession.h"
#include <AudioFile.h>

#include <atomic>

#include "audio/AudioLog.h"
#include "audio/AudioPlayer.h"
#include "audio/RadioSource.h"
#include "audio/LeLc3.h"
#include "leaudio/CoexTables.h"
#include "leaudio/LeAudioRadio.h"

namespace wifitest {
namespace {

constexpr const char* kDefaultUrl = "http://ice2.somafm.com/groovesalad-128-mp3";  // 128 kbit/s MP3, plain http
constexpr uint32_t kReportMs = 5000;
constexpr uint32_t kHeadTimeoutMs = 5000;
constexpr int32_t kConnectTimeoutMs = 5000;
constexpr uint32_t kCaughtUpMs = 500;      // burst: no data for this long while reading = caught up with the station
constexpr uint32_t kBurstPauseMs = 20000;  // burst: then this long without reading
constexpr size_t kChunk = 2048;
constexpr int kReadsPerPass = 8;

// ---- 6t-8: the station played. Its address is a list (HLS) of pieces of about 6 s, each an MPEG transport stream
// with AAC in ADTS frames inside. The main loop follows the list, takes the AAC out of each piece and puts it in a
// ring in PSRAM; the engine's decode task reads the ring (audio/RadioSource.h). ----
constexpr const char* kDefaultStation =
    "http://as-hls-ww-live.akamaized.net/pool_81827798/live/ww/bbc_6music/bbc_6music.isml/"
    "bbc_6music-audio=320000.norewind.m3u8";
constexpr uint32_t kRingBytes = 2 * 1024 * 1024;  // a power of two; 320 kbit/s is 40 KB/s, so about 50 s
constexpr uint32_t kStartBytes = 160 * 1024;      // about 4 s in the ring before the player is asked to play
constexpr uint32_t kHoldBytes = 1100 * 1024;      // above this no new piece is fetched
constexpr size_t kListMax = 6 * 1024;
constexpr uint32_t kPollMs = 2000;
constexpr uint32_t kSourceWaitMs = 20000;  // the decoder waits this long for sound before it calls the stream ended
constexpr uint32_t kPieceStallMs = 10000;
constexpr int kPieceReadsPerPass = 16;

class RadioRing : public audio::AudioFile {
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
  uint32_t room() const { return kRingBytes - fill(); }

  // Main loop.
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

RadioRing g_ring;
char g_host[96] = "";
uint16_t g_port = 80;
char g_listPath[256] = "";
char g_dir[256] = "";  // the list's folder, with its last '/'
char g_piecePath[384] = "";
char* g_list = nullptr;  // PSRAM, kListMax + 1
uint64_t g_nextSeq = 0;
bool g_haveSeq = false;
bool g_pieceOpen = false;
long g_pieceLength = -1;
long g_pieceGot = 0;
uint32_t g_nextPollMs = 0;
uint32_t g_pieces = 0;
uint32_t g_skipped = 0;
uint32_t g_listFails = 0;
bool g_playing = false;
uint8_t g_ts[188];
uint32_t g_tsFill = 0;
int g_audioPid = -1;
uint32_t g_tsDropped = 0;

enum class State : uint8_t { Idle, Reading, Paused, Playing };

State g_state = State::Idle;
bool g_burst = false;
WiFiClient g_client;
uint8_t* g_buf = nullptr;  // PSRAM, kChunk; kept once made
uint32_t g_startMs = 0;
uint32_t g_lastReportMs = 0;
uint32_t g_lastDataMs = 0;
uint32_t g_pauseUntilMs = 0;
uint32_t g_windowBytes = 0;
uint32_t g_totalBytes = 0;
uint32_t g_burstBytes = 0;

void memLine(const char* what) {
  char coex[96];
  coextest::describe(coex, sizeof(coex));
  audio::log::line("wtest: %s | %s | internal RAM free %u, largest %u, lowest since start %u | PSRAM free %u", what, coex,
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

void stopAll(const char* why) {
  g_ring.close();  // 6t-8: the decoder's read ends, the player goes back to what it played
  g_pieceOpen = false;
  g_playing = false;
  g_client.stop();
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }
  leaudio::setWifiBesideLink(false);
  g_state = State::Idle;
  char what[96];
  snprintf(what, sizeof(what), "%s; Wi-Fi off after %lu s, %lu KB read", why,
           static_cast<unsigned long>((millis() - g_startMs) / 1000), static_cast<unsigned long>(g_totalBytes / 1024));
  memLine(what);
}

// One line of the response head, without its line end. False: nothing more within the time.
bool readLine(char* out, const size_t len, const uint32_t deadline) {
  size_t n = 0;
  while (static_cast<int32_t>(deadline - millis()) > 0) {
    if (g_client.available() <= 0) {
      if (!g_client.connected()) return false;
      delay(5);
      continue;
    }
    const int c = g_client.read();
    if (c < 0) continue;
    if (c == '\n') {
      if (n > 0 && out[n - 1] == '\r') n--;
      out[n] = '\0';
      return true;
    }
    if (n + 1 < len) out[n++] = static_cast<char>(c);
  }
  return false;
}

// "http://host[:port]/path". False: not a plain http address.
bool splitUrl(const char* url, char* host, const size_t hostLen, uint16_t& port, const char*& path) {
  constexpr const char* kScheme = "http://";
  if (strncasecmp(url, kScheme, strlen(kScheme)) != 0) return false;
  const char* h = url + strlen(kScheme);
  const char* slash = strchr(h, '/');
  path = slash ? slash : "/";
  const size_t hostPart = slash ? static_cast<size_t>(slash - h) : strlen(h);
  const char* colon = static_cast<const char*>(memchr(h, ':', hostPart));
  const size_t nameLen = colon ? static_cast<size_t>(colon - h) : hostPart;
  if (nameLen == 0 || nameLen >= hostLen) return false;
  memcpy(host, h, nameLen);
  host[nameLen] = '\0';
  port = colon ? static_cast<uint16_t>(atoi(colon + 1)) : 80;
  return port != 0;
}

// Connects and reads the response head; one redirect to another http address is followed.
bool openStream(const char* url, const int redirectsLeft) {
  char host[96];
  uint16_t port = 80;
  const char* path = "/";
  if (!splitUrl(url, host, sizeof(host), port, path)) {
    audio::log::line("wtest: not a plain http address (https is not part of this test): %s", url);
    return false;
  }
  if (!g_client.connect(host, port, kConnectTimeoutMs)) {
    audio::log::line("wtest: could not connect to %s:%u", host, (unsigned)port);
    return false;
  }
  g_client.printf("GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: CrossFade-test\r\nIcy-MetaData: 0\r\nConnection: close\r\n\r\n",
                  path, host);
  const uint32_t deadline = millis() + kHeadTimeoutMs;
  char line[256];
  if (!readLine(line, sizeof(line), deadline)) {
    audio::log::line("wtest: %s sent no answer", host);
    return false;
  }
  const char* space = strchr(line, ' ');
  const int code = space ? atoi(space + 1) : 0;
  char location[200] = "";
  char type[48] = "?";
  char bitrate[16] = "?";
  while (readLine(line, sizeof(line), deadline) && line[0] != '\0') {
    const char* value = strchr(line, ':');
    if (!value) continue;
    value++;
    while (*value == ' ') value++;
    if (strncasecmp(line, "location:", 9) == 0) snprintf(location, sizeof(location), "%s", value);
    if (strncasecmp(line, "content-type:", 13) == 0) snprintf(type, sizeof(type), "%s", value);
    if (strncasecmp(line, "icy-br:", 7) == 0) snprintf(bitrate, sizeof(bitrate), "%s", value);
  }
  if (code >= 300 && code < 400 && location[0] != '\0' && redirectsLeft > 0) {
    audio::log::line("wtest: %s answered %d, to %s", host, code, location);
    g_client.stop();
    return openStream(location, redirectsLeft - 1);
  }
  audio::log::line("wtest: %s answered %d, %s, %s kbit/s", host, code, type, bitrate);
  return code == 200;
}

// ---- 6t-8 ----
// One transport-stream packet: the audio stream's payload goes to the ring, without the packet and PES headers.
void tsPacket(const uint8_t* p) {
  const int pid = ((p[1] & 0x1F) << 8) | p[2];
  const int field = (p[3] >> 4) & 3;
  if (!(field & 1)) return;  // no payload
  uint32_t off = 4;
  if (field & 2) off += 1u + p[4];
  if (off >= 188) return;
  const uint8_t* pay = p + off;
  uint32_t n = 188 - off;
  if (p[1] & 0x40) {  // a PES packet (or a table) starts here
    if (n < 9 || pay[0] != 0 || pay[1] != 0 || pay[2] != 1) return;
    if (g_audioPid < 0 && pay[3] >= 0xC0 && pay[3] <= 0xDF) g_audioPid = pid;
    if (pid != g_audioPid) return;
    const uint32_t skip = 9u + pay[8];
    if (skip >= n) return;
    pay += skip;
    n -= skip;
  } else if (pid != g_audioPid) {
    return;
  }
  if (g_ring.write(pay, n) != n) g_tsDropped++;
}

void tsFeed(const uint8_t* d, uint32_t n) {
  while (n > 0) {
    if (g_tsFill == 0 && d[0] != 0x47) {  // not at a packet start: look for the next one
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

// GET on the station's host; the response head is read. length: Content-Length, or -1.
bool httpOpen(const char* path, long& length) {
  g_client.stop();
  if (!g_client.connect(g_host, g_port, kConnectTimeoutMs)) {
    audio::log::line("wtest: could not connect to %s:%u", g_host, (unsigned)g_port);
    return false;
  }
  g_client.printf("GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: CrossFade-test\r\nConnection: close\r\n\r\n", path, g_host);
  const uint32_t deadline = millis() + kHeadTimeoutMs;
  char line[256];
  if (!readLine(line, sizeof(line), deadline)) {
    audio::log::line("wtest: %s sent no answer", g_host);
    g_client.stop();
    return false;
  }
  const char* space = strchr(line, ' ');
  const int code = space ? atoi(space + 1) : 0;
  length = -1;
  while (readLine(line, sizeof(line), deadline) && line[0] != '\0') {
    if (strncasecmp(line, "content-length:", 15) == 0) length = atol(line + 15);
  }
  if (code != 200) {
    audio::log::line("wtest: %s answered %d", g_host, code);
    g_client.stop();
    return false;
  }
  return true;
}

// Reads the station's list. 1: g_piecePath is the next piece; 0: it is not listed yet; -1: the list could not be read.
int nextPiece() {
  long length = -1;
  if (!httpOpen(g_listPath, length)) return -1;
  if (!g_list) g_list = static_cast<char*>(heap_caps_malloc(kListMax + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!g_list) return -1;
  size_t n = 0;
  const uint32_t deadline = millis() + kHeadTimeoutMs;
  while (n < kListMax && static_cast<int32_t>(deadline - millis()) > 0) {
    const int ready = g_client.available();
    if (ready <= 0) {
      if (!g_client.connected()) break;
      delay(5);
      continue;
    }
    const size_t want = static_cast<size_t>(ready) < kListMax - n ? static_cast<size_t>(ready) : kListMax - n;
    const int got = g_client.read(reinterpret_cast<uint8_t*>(g_list) + n, want);
    if (got > 0) n += static_cast<size_t>(got);
  }
  g_client.stop();
  g_list[n] = '\0';
  if (n == kListMax) {  // cut off: the last line may be half a name
    char* lastLine = strrchr(g_list, '\n');
    if (lastLine) *lastLine = '\0';
  }
  constexpr int kMaxPieces = 48;
  const char* names[kMaxPieces];
  int count = 0;
  uint64_t first = 0;
  char* save = nullptr;
  for (char* line = strtok_r(g_list, "\n", &save); line; line = strtok_r(nullptr, "\n", &save)) {
    for (size_t len = strlen(line); len > 0 && (line[len - 1] == '\r' || line[len - 1] == ' '); len--) line[len - 1] = '\0';
    if (strncmp(line, "#EXT-X-MEDIA-SEQUENCE:", 22) == 0) first = strtoull(line + 22, nullptr, 10);
    if (line[0] == '#' || line[0] == '\0') continue;
    if (count < kMaxPieces) names[count++] = line;
  }
  if (count == 0) return -1;
  if (!g_haveSeq) {
    g_nextSeq = first + static_cast<uint64_t>(count > 3 ? count - 3 : 0);  // three pieces back: about 19 s to start with
    g_haveSeq = true;
  }
  if (g_nextSeq < first) {
    g_skipped += static_cast<uint32_t>(first - g_nextSeq);
    audio::log::line("wtest: fell behind the station: %lu pieces skipped", static_cast<unsigned long>(first - g_nextSeq));
    g_nextSeq = first;
  }
  if (g_nextSeq >= first + static_cast<uint64_t>(count)) return 0;
  const char* name = names[g_nextSeq - first];
  if (strncasecmp(name, "http", 4) == 0) {
    audio::log::line("wtest: the list names another host; not part of this test");
    return -1;
  }
  if (name[0] == '/')
    snprintf(g_piecePath, sizeof(g_piecePath), "%s", name);
  else
    snprintf(g_piecePath, sizeof(g_piecePath), "%s%s", g_dir, name);
  return 1;
}

void playLoop(const uint32_t now) {
  if (WiFi.status() != WL_CONNECTED) {
    stopAll("Wi-Fi dropped");
    return;
  }
  if (g_pieceOpen) {
    for (int i = 0; i < kPieceReadsPerPass; i++) {
      if (g_ring.room() < kChunk + 188) break;
      const int ready = g_client.available();
      if (ready <= 0) break;
      const int got = g_client.read(g_buf, ready < static_cast<int>(kChunk) ? static_cast<size_t>(ready) : kChunk);
      if (got <= 0) break;
      tsFeed(g_buf, static_cast<uint32_t>(got));
      g_pieceGot += got;
      g_windowBytes += got;
      g_totalBytes += got;
      g_lastDataMs = now;
    }
    const bool whole = g_pieceLength >= 0 && g_pieceGot >= g_pieceLength;
    const bool closed = !g_client.connected() && g_client.available() <= 0;
    const bool stalled = g_ring.room() >= kChunk + 188 && now - g_lastDataMs >= kPieceStallMs;
    if (whole || closed || stalled) {
      if (!whole && g_pieceLength >= 0)
        audio::log::line("wtest: piece %s after %ld of %ld bytes", stalled ? "stalled" : "cut short", g_pieceGot,
                         g_pieceLength);
      g_client.stop();
      g_pieceOpen = false;
      g_pieces++;
      g_nextSeq++;
      g_nextPollMs = now;
    }
  } else if (g_ring.fill() < kHoldBytes && static_cast<int32_t>(now - g_nextPollMs) >= 0) {
    const int next = nextPiece();
    g_nextPollMs = millis() + kPollMs;
    if (next < 0) {
      if (++g_listFails >= 10) {
        stopAll("the station's list could not be read 10 times");
        return;
      }
    } else {
      g_listFails = 0;
    }
    if (next == 1 && httpOpen(g_piecePath, g_pieceLength)) {
      g_pieceOpen = true;
      g_pieceGot = 0;
      g_tsFill = 0;
      g_lastDataMs = millis();
    }
  }
  if (!g_playing && g_ring.fill() >= kStartBytes) {
    g_playing = true;
    audio::setRadioSource(&g_ring);
    audio::Player::get().playRadioTest();
    audio::log::line("wtest: %lu KB in the buffer: the player is asked to play the station",
                     static_cast<unsigned long>(g_ring.fill() / 1024));
  }
  if (now - g_lastReportMs >= kReportMs) {
    const uint32_t rate = g_windowBytes * 1000 / (now - g_lastReportMs);
    char what[128];
    snprintf(what, sizeof(what), "%lu s %s, buffer %lu KB, %lu pieces (%lu skipped, %lu lost packets), read %lu B/s, Wi-Fi %d dBm",
             static_cast<unsigned long>((now - g_startMs) / 1000), g_playing ? "playing" : "filling",
             static_cast<unsigned long>(g_ring.fill() / 1024), static_cast<unsigned long>(g_pieces),
             static_cast<unsigned long>(g_skipped), static_cast<unsigned long>(g_tsDropped),
             static_cast<unsigned long>(rate), static_cast<int>(WiFi.RSSI()));
    memLine(what);
    g_lastReportMs = now;
    g_windowBytes = 0;
  }
}

// The station's address taken apart, and the ring made ready. False: not an address this test can play.
bool preparePlay(const char* url) {
  const char* path = "/";
  if (!splitUrl(url, g_host, sizeof(g_host), g_port, path)) {
    audio::log::line("wtest: not a plain http address (https is not part of this test): %s", url);
    return false;
  }
  snprintf(g_listPath, sizeof(g_listPath), "%s", path);
  snprintf(g_dir, sizeof(g_dir), "%s", path);
  char* slash = strrchr(g_dir, '/');
  if (slash) slash[1] = '\0';
  if (!g_ring.make()) {
    audio::log::line("wtest: no PSRAM for the station's buffer");
    return false;
  }
  g_ring.reset();
  g_haveSeq = false;
  g_pieceOpen = false;
  g_playing = false;
  g_pieces = g_skipped = g_listFails = g_tsDropped = 0;
  g_tsFill = 0;
  g_audioPid = -1;
  return true;
}

void start(const char* url, const bool play) {
  if (g_state != State::Idle) {
    audio::log::line("wtest: already running (CMD:WIFITEST STOP first)");
    return;
  }
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    audio::log::line("wtest: Wi-Fi is already on: switch it off first (its set-up must be the test's)");
    return;
  }
  if (!g_buf) g_buf = static_cast<uint8_t*>(heap_caps_malloc(kChunk, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!g_buf) {
    audio::log::line("wtest: no PSRAM for the read buffer");
    return;
  }
  if (play && !preparePlay(url)) return;
  g_startMs = millis();
  g_totalBytes = 0;
  memLine(leaudio::radioClaimed() ? "start, earbud link in use" : "start, earbud link NOT in use");
  leaudio::setWifiBesideLink(true);
  audio::leWifiJoinMode(true);  // 6t-7
  const bool joined = net::joinForTest();
  audio::leWifiJoinMode(false);
  if (!joined) {
    stopAll("no saved network joined");
    return;
  }
  WiFi.setSleep(WIFI_PS_MIN_MODEM);  // power saving: Wi-Fi leaves the radio between beacons
  char what[64];
  snprintf(what, sizeof(what), "joined in %lu ms, %d dBm, power saving on",
           static_cast<unsigned long>(millis() - g_startMs), static_cast<int>(WiFi.RSSI()));
  memLine(what);
  if (play) {  // 6t-8
    g_state = State::Playing;
    g_lastReportMs = g_lastDataMs = g_nextPollMs = millis();
    g_windowBytes = 0;
    return;
  }
  if (!openStream(url, 1)) {
    stopAll("the station did not open");
    return;
  }
  memLine(g_burst ? "stream open, reading in bursts" : "stream open, reading as it comes");
  g_state = State::Reading;
  g_lastReportMs = g_lastDataMs = millis();
  g_windowBytes = g_burstBytes = 0;
}

}  // namespace

void command(const char* args) {
  char a[200];
  snprintf(a, sizeof(a), "%s", args ? args : "");
  char* s = a;
  while (*s == ' ') s++;
  for (size_t n = strlen(s); n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\r'); n--) s[n - 1] = '\0';
  if (strcasecmp(s, "STOP") == 0) {
    if (g_state == State::Idle)
      audio::log::line("wtest: not running");
    else
      stopAll("stopped (CMD:WIFITEST STOP)");
    return;
  }
  if (strncasecmp(s, "BURST", 5) == 0) {
    g_burst = strcasecmp(s + 5, " ON") == 0;
    audio::log::line("wtest: reading %s", g_burst ? "in bursts (20 s pauses once caught up)" : "as it comes");
    if (!g_burst && g_state == State::Paused) g_state = State::Reading;
    return;
  }
  if (strncasecmp(s, "COEX", 4) == 0) {
    coextest::command(s + 4);
    return;
  }
  if (strncasecmp(s, "CORE", 4) == 0) {
    if (g_state != State::Idle) {
      audio::log::line("wtest: running: CMD:WIFITEST STOP first");
      return;
    }
    const char* v = s + 4;
    while (*v == ' ') v++;
    const int core = (*v == '0' || *v == '1') ? *v - '0' : -1;
    leaudio::setWifiTestCore(core);
    if (core < 0)
      audio::log::line("wtest: Wi-Fi task core as the framework sets it");
    else
      audio::log::line("wtest: Wi-Fi task on core %d at the next start", core);
    return;
  }
  if (strncasecmp(s, "PLAY", 4) == 0) {  // 6t-8: PLAY [http address of an HLS list]
    const char* url = s + 4;
    while (*url == ' ') url++;
    start(*url ? url : kDefaultStation, true);
    return;
  }
  start(*s ? s : kDefaultUrl, false);
}

void loop() {
  if (g_state == State::Idle) return;
  coextest::note();
  if (g_state == State::Playing) {
    playLoop(millis());
    return;
  }
  const uint32_t now = millis();
  if (WiFi.status() != WL_CONNECTED) {
    stopAll("Wi-Fi dropped");
    return;
  }
  if (!g_client.connected() && g_client.available() <= 0) {
    stopAll("the station closed the stream");
    return;
  }
  if (g_state == State::Paused) {
    if (static_cast<int32_t>(now - g_pauseUntilMs) >= 0) {
      g_state = State::Reading;
      g_lastDataMs = now;
      g_burstBytes = 0;
      audio::log::line("wtest: reading again");
    }
  } else {
    for (int i = 0; i < kReadsPerPass; i++) {
      const int ready = g_client.available();
      if (ready <= 0) break;
      const int got = g_client.read(g_buf, ready < static_cast<int>(kChunk) ? static_cast<size_t>(ready) : kChunk);
      if (got <= 0) break;
      g_windowBytes += got;
      g_totalBytes += got;
      g_burstBytes += got;
      g_lastDataMs = now;
    }
    if (g_burst && now - g_lastDataMs >= kCaughtUpMs) {
      audio::log::line("wtest: caught up after %lu KB; %lu s without reading", static_cast<unsigned long>(g_burstBytes / 1024),
                       static_cast<unsigned long>(kBurstPauseMs / 1000));
      g_state = State::Paused;
      g_pauseUntilMs = now + kBurstPauseMs;
    }
  }
  if (now - g_lastReportMs >= kReportMs) {
    const uint32_t rate = g_windowBytes * 1000 / (now - g_lastReportMs);
    char what[96];
    snprintf(what, sizeof(what), "%lu s %s, read %lu B/s, %lu KB in all, Wi-Fi %d dBm",
             static_cast<unsigned long>((now - g_startMs) / 1000), g_state == State::Paused ? "paused" : "reading",
             static_cast<unsigned long>(rate), static_cast<unsigned long>(g_totalBytes / 1024),
             static_cast<int>(WiFi.RSSI()));
    memLine(what);
    g_lastReportMs = now;
    g_windowBytes = 0;
  }
}

}  // namespace wifitest

#else

namespace wifitest {
void command(const char*) {}
void loop() {}
}  // namespace wifitest

#endif
