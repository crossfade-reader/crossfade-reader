#pragma once

/**
 * Audiobooks' list and book page, the parts that are arithmetic and words (7a redesign, mock-up "Audiobooks & Find"
 * frames 1a-1e, 2a-2c): the order of the books, a row's second line, the pages. Pure, so the host tests check it
 * (test/audiobooks); AudiobooksApp draws from it.
 *
 * Order (frames 1a, 1c), as the Library's segments: Recent, Title, Author; the active one tapped again reverses it.
 *  - Recent, newest first: the books listened to, the one listened to last first; then the others by their date on
 *    the card, the newest first.
 *  - Title, A to Z: the Library's title order (library::fold: case and accents ignored; a leading "The", "A" or "An"
 *    is part of the title there too, so "The Count of Monte Cristo" is under T in both).
 *  - Author, A to Z by surname (library::surnameKey, the Library's); books with no author last.
 *  Ties: by title, then by path, so the order never changes between visits. Reversed is exactly backwards.
 *
 * A row's second line (frames 1a, 1c, Podcasts' 6p rule): "Author · 4 h 51 min left" in progress (the percentage
 * at the right), "Author · 13 h 7 min" not started, "Author · Finished" finished. Whole when it fits; with the title on
 * one line, "· 4 h 51 min left" goes under the author; otherwise the author alone. Never cut inside the time.
 */

#include <cstddef>
#include <cstdint>

namespace apps::audiobooks::model {

// --- Order ---------------------------------------------------------------------------------------------------------

enum class Sort : uint8_t { Recent = 0, Title = 1, Author = 2 };
constexpr int kSortCount = 3;

// What the order needs of a book.
struct Facts {
  const char* path = "";
  const char* title = "";
  const char* author = "";
  uint32_t lastPlayed = 0;  // the play counter when it was last played; 0: never
  uint32_t arrival = 0;     // its date on the card (larger = newer); 0: unknown
};

// order[0..n) gets the indexes into books in the order shown. reversed: the other way round from the natural one
// (newest first for Recent, A to Z for Title and Author).
void sortBooks(const Facts* books, int n, Sort sort, bool reversed, uint16_t* order);

// The segment's direction mark, as the Library draws it: pointing down for newest first and Z to A, up for oldest
// first and A to Z.
inline bool markPointsDown(const Sort sort, const bool reversed) { return sort == Sort::Recent ? !reversed : reversed; }

// What is remembered (the Library keeps its view the same way): the segment, each segment's direction, the view.
struct Prefs {
  Sort sort = Sort::Recent;
  uint8_t reversed = 0;  // bit n: segment n reversed
  bool grid = false;     // covers three across instead of rows
  bool isReversed(const Sort s) const { return (reversed >> static_cast<int>(s)) & 1u; }
  void flip(const Sort s) { reversed ^= static_cast<uint8_t>(1u << static_cast<int>(s)); }
};
// Two bytes on the card ("AB" mark, then the bits); anything else reads as the defaults.
struct PrefsBlob {
  uint8_t mark[2];
  uint8_t bits;
  uint8_t check;
};
PrefsBlob packPrefs(const Prefs& p);
Prefs unpackPrefs(const PrefsBlob& b);

// --- A row ---------------------------------------------------------------------------------------------------------

enum class State : uint8_t { NotStarted, InProgress, Finished };
inline State stateOf(const bool started, const bool finished) {
  return finished ? State::Finished : started ? State::InProgress : State::NotStarted;
}

// The words a row is written in (the UI language's).
struct Words {
  const char* minutes = "%d min";
  const char* hoursMinutes = "%d h %d min";
  const char* left = "%s left";
  const char* finished = "Finished";
};

// The part after the author: the time left at the listening speed in progress ("4 h 51 min left"), the length not
// started ("13 h 7 min"), "Finished". Empty when there is nothing to say (no length known, nothing left).
void detail(State state, uint32_t positionMs, uint32_t totalMs, uint16_t speedX100, const Words& w, char* out,
            size_t cap);
// The percentage at the right of a row in progress (0..99, never 100 before the book is finished); -1: none shown.
int percentShown(State state, uint32_t positionMs, uint32_t totalMs);

// The second line set in the room there is (`width` px, measured by `measure`).
using Measure = int (*)(void* ctx, const char* s);
enum class MetaFit : uint8_t { Whole, Wrapped, AuthorOnly };
struct MetaLines {
  MetaFit fit = MetaFit::Whole;
  char first[200] = {};   // the whole line, the author (Wrapped, AuthorOnly), or the detail when there is no author
  char second[100] = {};  // Wrapped: "· 4 h 51 min left"
  int lines() const { return second[0] ? 2 : 1; }
};
// titleLines: the lines the title takes in the row (1 or 2).
void metaLines(const char* author, const char* detailText, int titleLines, int width, Measure measure, void* ctx,
               MetaLines& out);

// --- Pages ---------------------------------------------------------------------------------------------------------

// The list's frame (frames 1a, 8a-8c): status, "‹ Home", the title with the view button, the segments at y 143
// (44 high), 8 px, the Find row when it is shown, the rows, and 70 px at the foot for the count.
constexpr int kHeaderBottom = 127;
constexpr int kSegGap = 16;
constexpr int kSegH = 44;
constexpr int kRowsGap = 8;
constexpr int kFoot = 70;
constexpr int kMinRowH = 96;      // the Podcasts row (five a page at 480 x 800, Medium)
constexpr int kMinFindRowH = 52;  // the Podcasts Find row
constexpr int kCover = 64;

// A book row: its title on up to two lines and one line under it, 6 px clear above and below (as Podcasts' Find).
inline int rowHeight(const int titleStep, const int metaLineH) {
  const int h = 2 * titleStep + 2 + metaLineH + 12;
  return h > kMinRowH ? h : kMinRowH;
}
// 7a-19 (A5): a book coming in shows its download's words and a 6 px bar 7 px under them: when its title takes two
// lines the row grows to hold them with kComingInPad clear above the title and under the bar (Podcasts' rows draw their
// bar 4 px above the row's foot), never shorter than a row. The few px more (comingInExtra()) come out of the foot under
// the rows (kFoot): the page keeps its count of rows.
constexpr int kComingInPad = 4;
inline int comingInBlock(const int titleStep, const int titleLines, const int metaLines, const int metaLineH) {
  return titleLines * titleStep + 2 + metaLines * metaLineH + 7 + 6;
}
inline int comingInRowHeight(const int rowH, const int titleStep, const int titleLines, const int metaLines,
                             const int metaLineH) {
  const int h = comingInBlock(titleStep, titleLines, metaLines, metaLineH) + 2 * kComingInPad;
  return h > rowH ? h : rowH;
}
inline int comingInExtra(const int rowH, const int titleStep, const int metaLineH) {
  return comingInRowHeight(rowH, titleStep, 2, 1, metaLineH) - rowH;
}
// The Find row: one line of the row title's face with 12 px above and below.
inline int findRowHeight(const int titleLineH) {
  const int h = titleLineH + 24;
  return h > kMinFindRowH ? h : kMinFindRowH;
}
inline int segTop() { return kHeaderBottom + kSegGap; }
inline int rowsTop(const bool findRow, const int findRowH) {
  return kHeaderBottom + kSegGap + kSegH + kRowsGap + (findRow ? findRowH : 0);
}
inline int pageRows(const int screenH, const int top, const int rowH) {
  const int n = rowH > 0 ? (screenH - kFoot - top) / rowH : 1;
  return n > 1 ? n : 1;
}

// The cover view (frame 1d): square covers three across, the title on two lines under each, and a meter (or
// "Finished") under that; 22 px between rows, or 12 when that makes room for one more.
struct Grid {
  int cols = 3;
  int gap = 26;
  int cell = 124;  // a cover's side
  int pitch = 0;   // from one row's top to the next
  int rows = 1;
};
Grid gridLayout(int screenW, int screenH, int top, int belowCover);

// The book page's chapters (frame 2a): rows from `top` to 20 px over the foot.
inline int chapterRows(const int screenH, const int top, const int rowH) {
  const int n = rowH > 0 ? (screenH - 20 - top) / rowH : 1;
  return n > 1 ? n : 1;
}
// The first index of the page that holds `index`.
inline int pageStart(const int index, const int perPage) {
  if (perPage <= 0 || index <= 0) return 0;
  return index / perPage * perPage;
}

}  // namespace apps::audiobooks::model
