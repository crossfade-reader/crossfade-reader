#pragma once

#include <cstddef>
#include <cstdint>

// 7a-18 TEST ONLY: the "fast download" experiment's switches (radio builds: CF_DEV_TOOLS), kept for measuring; set only
// from the serial console's CMD:RADIO FAST (CF_TEST_TOOLS builds). Nothing
// here changes anything until the console sets it (CMD:RADIO FAST <name> <value> ...); CMD:RADIO FAST RESET puts every
// setting back. What a download uses without them is chosen by the state (radio/FastDownload.h, product code).
//
//   Wi-Fi set-up (at the radio's next Wi-Fi start, and only with the earbud link not in use; CMD:RADIO WIFIOFF first):
//     srx drx txbuf stx dtx ctx ampdurx rxwin ampdutx psram core
//   Wi-Fi power saving (at the next join, and now if joined): ps off|min|max
//   lwIP (connections opened after the change; builds with CF_FAST_WIFI_WRAPS): wnd <bytes>, mbox <count>. Set, they
//     apply to every connection (FastDownload.cpp's wraps), as in the 7a-18 tests; unset, fast downloads get theirs.
//   The speed tests (CMD:RADIO SPEED / SPEEDCARD): chunk <bytes> (read size), wait <ms> (between empty reads),
//     cardw <bytes> (SPEEDCARD's write size)
//   "<name> -" puts one setting back. Several pairs on one line set them together.
namespace radio::fast {

// "" shows the settings; "RESET"; or "<name> <value>" pairs.
void command(const char* args);

// The radio's join (RadioDevice.cpp join()): the Wi-Fi set-up settings apply only between these two calls, and only
// when linkInUse is false. Outside them the set-up is only looked at (for describe()).
void beforeJoin(bool linkInUse);
void afterJoin();

// Wi-Fi's power saving after the radio's join: the console's choice, or `usual` (a wifi_ps_type_t) when none.
int sleepMode(int usual);

// The speed tests' read size, wait between two empty reads, and SPEEDCARD's write size: the console's, or `usual`.
size_t readChunk(size_t usual);
uint32_t idleWaitMs(uint32_t usual);
size_t cardWrite(size_t usual);

// The console's lwIP settings (FastDownload.cpp's wraps): -1 when not set.
int consoleWindow();
int consoleMbox();

// CMD:RADIO PS on|off: Wi-Fi's power saving off (as "ps off") or back to the radio's usual.
void setPowerSaving(bool on);

// Lines for the speed test's log: the Wi-Fi set-up as the last start made it, and the rest in force now.
void describeSetup(char* out, size_t cap);
void describeNow(char* out, size_t cap);

}  // namespace radio::fast
