#pragma once

#include <cstddef>

// 6t-5 TEST ONLY: the radio-sharing timetables for Wi-Fi beside the earbud stream, changeable from the console.
// Until a command changes one they hold the library's own bytes.
namespace coextest {
// "" = show | "LIB" = the library's own again | "CONN|JOIN|SCAN <wifi %> [period] [turns]".
void command(const char* args);
// What the chip is using now: which table, its period byte, phases, and the library's time unit.
void describe(char* out, size_t size);
// 6t-6: one log line whenever the chip has moved to another table (called while joining and while reading).
void note();
}  // namespace coextest
