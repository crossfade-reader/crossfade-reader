#pragma once

// The Index Home theme's shortcuts (R2-Index-D.dc.html): up to six plain words in the right column of its numbered
// table, each opening an app or a page. Settings > Display > Home index (CfHomeIndexActivity) edits the list; it is
// kept as text, one id a line, in /.crosspoint/crossfade/home-index.txt.
//
// The list's rules and the table's two columns are plain logic (the host tests build CfIndexShortcuts.cpp with
// CF_HOST_TEST); what can be a shortcut and the file are the device's side (CfIndexStore.cpp).

#include <cstddef>
#include <cstdint>

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

namespace cf::home::index {

constexpr int kMaxShortcuts = 6;
constexpr int kIdMax = 16;  // an app's id ("wordsearch"), "horoscope" or "weather"
constexpr int kSections = 6;

// The two pages that are not apps.
constexpr const char* kHoroscope = "horoscope";
constexpr const char* kWeather = "weather";
constexpr const char* kCalendar = "calendar";

struct Shortcuts {
  char id[kMaxShortcuts][kIdMax] = {};
  uint8_t count = 0;
};

bool has(const Shortcuts& s, const char* id);
// Appends id. False when the list is full, the id is empty or too long, or it is on the list already.
bool add(Shortcuts& s, const char* id);
// Takes entry `index` out. False when there is none.
bool remove(Shortcuts& s, int index);
// Moves entry `index` up (delta -1) or down (+1). False at an end.
bool move(Shortcuts& s, int index, int delta);

// The file's text into a list: one id a line, blank lines and lines starting with # skipped, repeats and anything
// past six dropped. keep(id), when given, says whether an id is one this build can open; others are dropped.
void parse(const char* text, size_t length, Shortcuts& out, bool (*keep)(const char* id) = nullptr);
// The list as the file's text. Returns the bytes written (without the NUL); 0 when it does not fit.
size_t format(const Shortcuts& s, char* out, size_t cap);

// One row of the table: its number as shown ("01" is 1), and what it is.
struct Cell {
  uint8_t number;
  bool shortcut;  // false: a section (index 0 Books ... 5 Settings); true: shortcut `index`
  uint8_t index;
};
// The table for a number of shortcuts. With none the six sections split three and three across the columns; with
// one or more the sections fill the left column and the shortcuts (07 onward) the right.
struct Table {
  Cell left[kSections];
  Cell right[kMaxShortcuts];
  uint8_t nLeft = 0;
  uint8_t nRight = 0;
};
Table table(int shortcutCount);

#if CROSSFADE_AUDIO
// --- The device's side (CfIndexStore.cpp) --------------------------------------------------------------------------

// The saved list (loaded on first use; empty when nothing is saved). Entries this build cannot open are dropped.
Shortcuts& shortcuts();
void save();
// Everything that can be a shortcut, in the order the chooser shows it: the apps and games of the registry that
// are not audio apps, then Horoscope and Weather. Returns the count.
int targets(const char** out, int max);
bool isTarget(const char* id);
// The word shown for an id ("To-do", "Horoscope"); "" for an id that is not a target.
const char* targetName(const char* id);
#endif

}  // namespace cf::home::index

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
