#pragma once

#include <cstddef>
#include <cstdint>

#include "CardRules.h"

// 7a-15: files from the internet to the card, on the radio's Wi-Fi and network code (RadioDevice.h): Wi-Fi joined
// beside the earbud link with the radio's sharing set-up, the network taken from the radio's reader task under a
// lease (one secure connection at a time, its memory in PSRAM), nothing shut down and no restart. Podcasts' Update and
// episode downloads use it (apps/podcasts/PodcastSync.cpp); book downloads (EPUBs to /books) and audiobook chapters
// (to /audiobooks/<Title>/) can call download() the same way.
//
// The main task or the download task (radio/BackgroundTask.h, 7a-18). A call returns when its transfer is over;
// cancel() is asked every few ms meanwhile, on the calling task (a screen may read its input there). While a transfer
// runs the radio's Wi-Fi counts as in use: its 3-minute rule starts again when it ends. Before every write to the card
// the audio's ring is waited for while sound plays from the card (audio::CoverGate, as the covers do); a station plays
// from memory and is not waited for. A station that plays loses the network for as long as a call takes (its
// buffered sound plays on): callers keep long transfers for when none plays.
// 7a-18: each connection of a download gets the settings of the moment (radio/DownloadRules.h): fast with Bluetooth
// off, as before beside it; when that changes (the user turned Bluetooth off for speed, or a play turned it on) the
// connection closes at its next piece and the rest of the file is asked for with the new settings, from the part on
// the card. The card is written while the next piece is read (a writer task of its own, two pieces in PSRAM in
// turn). Every download logs its settings, bytes, time and speed, where the time went (network, card, the audio's
// ring) and the lowest internal RAM it saw. A download on the download task that the main task wants the network
// from stops at its next piece and goes on from its part once the main task is done.
// 7a-19: on the download task, a connection is opened only once the earbud link has settled (RadioDevice.h
// earbudsWait(): its radio starting or looking for the earbuds, 50 s at most), so it opens fast after a search that found
// nothing or beside Bluetooth once the earbuds are connected; and a download whose Wi-Fi the earbuds' radio asked for
// steps aside at its next piece (its part kept) and goes on the same way. A request of the main task's (Find) borrows
// the network from a station that plays only while the station's sound in hand covers it (RadioHandoff.h
// borrowPlan(); Result::Busy when it does not: nothing was asked, ask again a moment later).
// The simulator answers from files on its card (/sim-find/index.txt, as Find's stand-in, apps/podcasts/FindNet.cpp).
// Builds without the radio: available() is false and every call says NotAvailable.
namespace radio::card {

enum class Result : uint8_t {
  Done,          // download(): the whole file is at path; fetch(): the whole body was handed over
  Cancelled,     // cancel() said so
  NoWifi,        // no saved network joined (or Wi-Fi is another screen's)
  Busy,          // the network could not be had
  LowMemory,     // internal RAM under the floor for a secure connection (CardRules.h secureMayStart()): not started
  TooLarge,      // over maxBytes: stopped (nothing kept)
  Refused,       // the server answered with an error (httpStatus)
  Failed,        // no answer, the connection dropped, nothing came for 30 s, or the card was kept busy by the audio
  CardError,     // the card could not be written
  NotAvailable,  // a build without the radio's network code
  Yielded,       // 7a-18, fetch() on the download task: the main task wanted the network; nothing kept, ask again later
};
const char* resultName(Result r);

struct Request {
  const char* url = nullptr;
  const char* path = nullptr;  // where the file goes; it comes in as "<path>.part" (and "<path>.part.len")
  bool resume = true;          // a part left by an earlier try is gone on from (a Range); kept after a failure
  uint64_t maxBytes = 0;       // 0: no limit
  void* ctx = nullptr;
  bool (*cancel)(void* ctx) = nullptr;                                   // true: stop now (the part is kept)
  void (*progress)(void* ctx, uint64_t have, uint64_t total) = nullptr;  // after each piece; total 0: not known
  // 7a-27: a part of a file whose size is not said may be gone on from when the answer named the file's version and
  // took ranges (CardRules.h resumeFromTagged(); kept in "<path>.part.tag", the rest asked with If-Range). The
  // calendars' pieces across borrows (crossfade/calendar/CalendarFetch.cpp).
  bool byPieces = false;
};

struct Outcome {
  Result result = Result::Failed;
  dl::Mode mode = dl::Mode::BesideBluetooth;  // 7a-18: the settings its last connection had
  int httpStatus = 0;     // the last answer's status; 0: none came
  uint64_t bytes = 0;     // download(): on the card (the file, or the part kept); fetch(): handed over
  uint64_t total = 0;     // the whole file's size when the server said it
  bool partKept = false;  // a part is on the card for the next try
  char reason[64] = "";   // in a few words, for a log line
  // 7a-27: the part kept can be gone on from (its size, or its version with ranges, is on the card); the last
  // connection was cut at a station's floor (End::Floor); a request from a part's end that the server answered with
  // the whole file (it changed, or ignored the range: the part began again).
  bool resumable = false;
  bool floorCut = false;
  bool begunAgain = false;
};

// 7a-27: what download() leaves for `path` (its part, size and version) removed.
void dropPart(const char* path);

bool available();

// 7a-18: the main task waits for the radio's network or holds it (a download on the download task gives way to it).
bool networkWanted();

// Wi-Fi joined (or already up) beside the earbud link, as a station's join. False: why says why.
bool join(char* why, size_t cap);

// url to the card at path.
Outcome download(const Request& r);

// GET url, its body handed to body(ctx, bytes, n) as it comes, never held whole (a podcast feed may be several MB).
// False from body() stops it (Result Cancelled). maxBytes 0: no limit.
struct Fetch {
  const char* url = nullptr;
  uint64_t maxBytes = 0;
  void* ctx = nullptr;
  bool (*cancel)(void* ctx) = nullptr;
  bool (*body)(void* ctx, const uint8_t* p, size_t n) = nullptr;
  // 7a-23 (Home's widgets, crossfade/cosmos/CosmosFetch.cpp): more request lines, each "Name: value\r\n" (an Accept
  // line replaces the default "*/*"; nothing of them is logged), and "POST" with `send` as its body (no redirect is
  // followed then). nullptr: GET.
  const char* extra = "";
  const char* method = nullptr;
  const uint8_t* send = nullptr;
  size_t sendLen = 0;
  // rc3 (podcast feeds): the answer's head as it comes (its ETag and Last-Modified), and smaller pieces for body()
  // (0: kPieceBytes). A 304 answer (a conditional request) ends with Result::Refused, httpStatus 304, no head.
  void (*head)(void* ctx, const Answer& a) = nullptr;
  size_t pieceBytes = 0;
};
Outcome fetch(const Fetch& f);

}  // namespace radio::card
