#pragma once

// The reader's guard against a book that takes the device down while it loads (5j).
//
// Until 5i the reader cleared APP_STATE.openEpubPath and saved state.json when it was entered, and set it and saved
// again once the first page was drawn: a reset in between left no "open book" on the card, so no start-up went
// back into the book that had just failed. That was two card writes per open; under earbud audio the first one
// alone held the reader for about 3.5 s before the book began to load (5i hardware run: "reader enter" at
// 161.385 s, "[EBP] Loading ePub" at 164.925 s, the decoder waiting 3471 ms for the card meanwhile).
//
// Now the "a book is loading" mark is a word in RTC memory, which a crash, a watchdog reset and deep sleep keep.
// The reader still clears openEpubPath in memory (every screen sees what it saw before) but does not save. A
// start-up that finds the mark, and is not a restart the firmware made itself, clears the path on the card then:
// one write, only after a reset during a load. A book opened again, drawn and left costs no state write at all
// (the text saved is the text on the card: PersistableStore's memo).
//
// Not kept across a power loss during a load (RTC memory is gone): the start-up then sees the book that was last
// drawn, and main.cpp's own guard (clear, count, then open) still allows it one attempt only.

#include <cstdint>

namespace readerOpenGuard {

constexpr uint32_t kOpening = 0x4F50454Eu;  // "OPEN"; RTC memory holds anything at all after a power-on

// Pure: was a load cut short by a reset? A restart the firmware made itself (ESP.restart(): the quiet restarts,
// "restart into this book") is not one: whoever asked for it saved the state it wants.
constexpr bool interrupted(const uint32_t mark, const bool ownRestart) { return mark == kOpening && !ownRestart; }

// The reader is entered: a book starts to load.
void begin();
// Its first page is drawn, or the reader was left in good order.
void end();
// At start-up, once: true when the last run ended in a reset while a book was loading. Clears the mark.
bool takeInterrupted();

}  // namespace readerOpenGuard
