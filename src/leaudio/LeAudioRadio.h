#pragma once

#include <cstddef>
#include <cstdint>

// The Bluetooth LE Audio radio (src/leaudio) as the rest of the firmware sees it. The audio engine reaches it
// through audio::LeLink (src/audio/LeAudioLink.h, the link returned by audio::defaultLeLink()); these are the few
// calls from outside the audio engine. Only in builds with CROSSFADE_AUDIO_LE.
//
// One NimBLE stack, two users: the earbud link and CrossPoint's Bluetooth page turner (lib/BlePageTurner). They
// never run together. From the moment the earbud link is asked to start until it has been shut down again
// (Disconnect or Forget in Settings, the wired output chosen, sleep, Wi-Fi, LEA OFF) it holds the radio: the page turner is
// stopped first and kept off. After the shutdown the page turner starts again by its own rules.
namespace leaudio {

// Full sleep: stop the stream, let the earbuds go and stop the stack (blocks for up to about 4 s).
void beforeSleep();

// Wi-Fi is about to start: the earbud link is shut down first, and stays off until Wi-Fi has stopped. The radio is
// shared and no CIS was ever run next to Wi-Fi. Blocks up to about 4 s. Called from the esp_wifi_start wrap.
void beforeWifi();
// Wi-Fi has stopped (the esp_wifi_stop and esp_wifi_deinit wraps): the earbuds may be connected again (4c).
void afterWifi(const char* how);
// 6m: Wi-Fi's last set-up was refused because internal memory was too short for it (a restart frees it).
bool wifiRefusedForMemory();
// 6n: before Wi-Fi is touched: shuts the earbud link down (waits for it), then checks the memory. False: do not
// start Wi-Fi (wifiRefusedForMemory() is then true). Use net::wifiMayStart() (network/WifiStart.h).
bool prepareForWifi();

// A serial line "LEA <command>" (main.cpp): the diagnostic console for test sessions.
void consoleLine(const char* line);

// The output route changed (AudioPlayer): the wired route shuts the earbud link down.
void routeChanged(bool earbuds);

// Bluetooth needs a restart before it can start (never in this build).
bool needsRestart();
// Wi-Fi has been started at least once since this start-up. Read by Settings > Audio for its wording only (an
// earbud link that will not start after Wi-Fi asks for a restart); nothing in the link acts on it.
bool wifiRanSinceStart();

// Main loop, every pass: true while the earbud link holds or wants the radio. The loop then keeps the page turner
// off and reports whether it is down (not running, not starting, not stopping).
bool radioClaimed();
void pageTurnerDown(bool down);

// A search or a connection is being set up.
bool busy();

// Settings > Audio: look for the earbuds, connect and pair them, and stop there - no stream is set up (never
// blocks); shut the link down (never blocks). What the link is doing is read through
// audio::defaultLeLink()->status().
void connectAndPair();
void off();

// An audio player's screen (Music, Audiobooks, Podcasts) opened (true) or none is open any more (false). Never
// blocks. With the Bluetooth LE output chosen, a remembered device, Wi-Fi off and the link not in use, the link
// connects and sets up the earbuds in the background as Connect does, so a play finds them ready; nothing found, or
// the player left without a play, and the radio goes off again by itself (src/leaudio/open_connect_pure.h).
void playerScreen(bool open);

// Settings > Audio > Earbud link changed (audio::settings().earbudLink): the stream's radio speed and packet size
// follow from the next connect. With earbuds connected the link is shut down first (blocks up to about 4 s, as a
// route change does) and connected again; whatever was playing stops.
void linkModeChanged();

// 6j test command: the earbud links' transmit power (0, 3, 6, 9, 12, 15, 18 or 20 dBm) until the next restart;
// applied at once to live links and the stream. False for any other value.
bool setTxPower(int dbm);

}  // namespace leaudio
