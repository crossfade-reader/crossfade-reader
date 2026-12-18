#pragma once

#include "CardRules.h"
#include "RadioService.h"
#include "audio/BookLibrary.h"

// The device half of the radio service (RadioDevice.cpp, CF_RADIO builds): Wi-Fi, the directory's answers, the
// logo files and the stream. The service (RadioService.cpp) holds the lists and talks to the player. Everything here
// is called from the main task (7a-18: fetchStream() and joinWifi() from the download task too, BackgroundTask.h);
// the stream itself is read on a task of its own.
namespace radio::device {

// GET `path` on the directory. The answer's text is in a buffer the module keeps (valid until the next call).
bool fetch(const char* path, const char*& body, size_t& length, char* error, size_t errorCap);

// 7a-14, Podcasts' Find (apps/podcasts/FindNet.cpp): GET any http or https address, under a lease and on the radio's
// Wi-Fi as fetch() is. The answer's first `cap` bytes (at most fetch()'s buffer) are in the same buffer. Reading
// ends limitMs after the answer's head, at cap, or when enough(ctx, body, n) says the caller has what it wants. cut():
// asked again and again while it waits (the handshake, the head, the body); words back end it, and error is "cut".
bool fetchUrl(const char* url, size_t cap, uint32_t limitMs, const char* (*cut)(),
              bool (*enough)(void* ctx, const char* body, size_t n), void* ctx, const char*& body, size_t& length,
              char* error, size_t errorCap);

// 7a-15, Podcasts' Update and downloads (CardDownload.h): GET ask.url under a lease on the radio's Wi-Fi as
// fetchUrl(), the answer's body handed to ask.body() as it comes, at most card::kPieceBytes at a time (never held
// whole). Up to card::kMaxRedirects redirects, across hosts and from http to https. No secure connection is started
// under card::secureMayStart()'s floor of internal RAM (fetchUrl() keeps the same floor). The radio's Wi-Fi counts as
// in use while it runs. 7a-18: the main task or the download task (BackgroundTask.h; Wi-Fi joined for it by the
// main loop, step by step); ask.mode's settings for its connection (FastDownload.h); two pieces in turn when
// ask.twoPieces; on the download task it gives way to the main task at a piece (End::Yielded).
card::StreamResult fetchStream(const card::StreamAsk& ask);
// 7a-15: Wi-Fi joined (or already up) under a lease, as fetch() joins it. False: error says why. 7a-18: from the
// download task, the main loop joins for it.
bool joinWifi(char* error, size_t errorCap);
// 7a-18: the main task waits for the radio's network or holds it. 7a-19: or the downloads wait for the earbud link.
bool networkWanted();
// 7a-19: downloads on the download task wait before they open a connection, and the radio joins no Wi-Fi for them: the
// earbud link is starting or looking for the earbuds, or a download just let Wi-Fi go for the earbuds' radio (it goes
// on once the link has settled: fast when no earbuds were found and the radio went off, else beside Bluetooth). Any
// task; builds without the radio: false.
bool earbudsWait();
// 7a-19: a Find request may borrow the network now: no station's sound is being played, or the sound in hand covers a
// borrow (RadioHandoff.h borrowPlan()). Covers are asked for only then; a list or a page waits a moment for it inside
// its request. Main task; builds without the radio: true.
bool borrowOk();
// 7a-27: an update (Home's widgets on the radio's Wi-Fi) begins: its borrows' wait for the station is fresh again
// (RadioHandoff.h UpdateWaits). Main task; no effect without the radio.
void updateBegins();
// 7a-28: a station is wanted now (it plays, or fills to play): what an update borrows comes out of its sound. Main
// task; false without the radio.
bool stationWanted();

// The station to play: the join (in loop()), then its stream (on the reader task) follow; its logo comes from the card
// at once, or from the network once the sound plays with plenty buffered (7a-11). Replaces what was playing. Does
// not wait.
void start(const Station& s);
// Ends the stream (pause, stop, something else plays). Wi-Fi stays for a few minutes. Does not wait.
void stop();
// Main loop: Wi-Fi's join and its time-out, the player's start and refills on the stream that is read.
void loop();
void browsing();
// 7a-20: a Find screen shows (called on its every pass): the radio's Wi-Fi counts as in use, and does not turn itself
// off 20 s after its last request (RadioHandoff.h quietOff()) while it does. Main task.
void findShown();

// 7a-13, logos ahead of time: true when the radio's own Wi-Fi is on and idle and the logos of the Favorites and of
// recently played have not been looked at since it came on. logosAhead(): those stations, the most wanted first;
// the ones with no logo on the card (and no mark) get theirs one at a time on the reader task while the radio stays
// idle, never keeping Wi-Fi on. Main task.
bool aheadWanted();
void logosAhead(const StationList& stations);

Phase phase();
// The station's own words for what is on ("Artist - Title"), "" when it does not say.
void song(char* out, size_t cap);
// True once after the song or the logo changed.
bool takeChanged();
// True once when the station was given up on.
bool takeFailed();
// The Wi-Fi that is on is the radio's own and a station is wanted (not a download, sync or the web server's).
// Builds without radio: false.
bool holdsWifi();

// Test console: reads `url` as fast as it comes for 15 s and logs the speed (the station that plays is stopped).
void speedTest(const char* url);
// 7a-18 TEST console: as speedTest(), each 32 KB piece also written to a scratch file on the card (removed after),
// with the network's time and the card's logged apart.
void speedCard(const char* url);
// TEST console: Wi-Fi power saving on (the default) or off.
void testPowerSave(bool on);
// Test console: the station is stopped and the radio's Wi-Fi is turned off now; the memory left is logged.
// (7a-11: loop() does the same without the stop when the earbuds' first stream start is short of internal RAM and
// the radio's Wi-Fi is idle: leaudio::memoryAsked().)
void wifiOffNow();

// The station's logo on the card, when one was fetched.
bool logoRef(const Station& s, audio::CoverRef& out);

}  // namespace radio::device
