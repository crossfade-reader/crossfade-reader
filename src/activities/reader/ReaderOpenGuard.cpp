#include "ReaderOpenGuard.h"

#include <Arduino.h>
#ifndef SIMULATOR
#include <esp_system.h>
#endif

namespace readerOpenGuard {

namespace {
RTC_NOINIT_ATTR uint32_t g_mark;
}  // namespace

void begin() { g_mark = kOpening; }

void end() { g_mark = 0; }

bool takeInterrupted() {
#ifdef SIMULATOR
  const bool ownRestart = true;  // the simulator never resets
#else
  const bool ownRestart = esp_reset_reason() == ESP_RST_SW;
#endif
  const bool was = interrupted(g_mark, ownRestart);
  g_mark = 0;
  return was;
}

}  // namespace readerOpenGuard
