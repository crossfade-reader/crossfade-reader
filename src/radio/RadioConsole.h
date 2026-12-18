#pragma once

// Test console for the radio (development builds): "CMD:RADIO <words>" on the serial line does what the Music app's
// radio screens do, so a build can be checked on the device from the cable, with the log for its eyes and ears.
//   POPULAR | SEARCH <text> | GENRE <tag> | COUNTRY <code>   a list, printed with numbers
//   PLAY <n>                 the list's station n (1 = first)
//   URL <address> [name]     a station by its address
//   PAUSE | RESUME | STOP | NEXT | PREV | FAV | STATUS
//   SPEED <address>          reads the address as fast as it comes for 15 s and says how fast that was
//   AWAKE <minutes>          no auto-sleep for this long (every command also gives 30 minutes)
namespace radio {

void console(const char* words);
// True while a console session is on: the reader does not go to sleep on its own.
bool consoleAwake();

}  // namespace radio
