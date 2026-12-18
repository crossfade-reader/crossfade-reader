#pragma once

// 6t test, development builds only (CROSSFADE_AUDIO_LE && CF_TEST_TOOLS): does an internet radio stream over Wi-Fi fit
// beside a running earbud stream? Serial commands (main.cpp):
//   CMD:WIFITEST [<http url>]  join the saved network with the earbud link left up, open the station and read it
//                              (the sound is thrown away); default: a 128 kbit/s MP3 station
//   CMD:WIFITEST BURST ON|OFF  read until caught up with the station, then 20 s of no reading, and again
//   CMD:WIFITEST STOP          close the stream and switch Wi-Fi off
//   CMD:WIFITEST PLAY [<http address of an HLS list>]  6t-8: play the station through the earbuds (default: BBC 6
//                              Music, 320 kbit/s AAC); what was playing comes back at STOP
//   CMD:WIFITEST CORE 0|1|LIB  6t-5: the core for Wi-Fi's own task at the next start (LIB = as the framework sets it)
//   CMD:WIFITEST COEX ...      6t-5: show or change the radio-sharing timetables (leaudio/CoexTables.h)
// Every 5 s a "wtest:" line gives the bytes read, internal RAM and PSRAM; the earbud link logs its own [LINK] and
// [AUDIO] lines as always.
namespace wifitest {

void command(const char* args);  // main task
void loop();                     // main task, every pass of the main loop; nothing while idle

}  // namespace wifitest
