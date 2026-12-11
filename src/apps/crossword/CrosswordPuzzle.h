#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "apps/AppLineReader.h"

// One crossword from the bank (/crossword/puzzles.txt) and the rules the app
// needs on it: American numbering, which word a square belongs to, and
// cursor movement. No drawing, no SD access: the parser reads any File with
// `int read(void*, size_t)` so the host tests feed it strings.
//
// Bank format (scripts/crossword_bank.py writes it):
//   P|<title>|<rows>x<cols>     starts a puzzle
//   G|<row>                     one per row, A-Z or '#' for a block
//   A|<number>|<clue>           across clues
//   D|<number>|<clue>           down clues
// '#' lines and blank lines are ignored. The device numbers the grid itself;
// the numbers on A/D lines must match a word that starts there.
namespace apps::crossword {

constexpr int kMaxSize = 15;
constexpr int kMaxWords = 96;        // a 15 x 15 American grid has at most ~80
constexpr size_t kClueBytes = 7168;  // all clue texts of one puzzle, NUL-separated
constexpr size_t kLineBytes = 200;   // longest bank line read
constexpr size_t kTitleBytes = 40;

enum class Dir : uint8_t { Across, Down };

struct Word {
  uint8_t number;
  uint8_t row;
  uint8_t col;
  uint8_t length;
  Dir dir;
  uint16_t clue;  // offset into Puzzle::clueText; kNoClue until its line is read
};
constexpr uint16_t kNoClue = 0xFFFF;

enum class ParseResult : uint8_t { Ok, NotFound, BadHeader, BadGrid, TooManyWords, BadClue, MissingClue, TooLong };

struct Puzzle {
  char title[kTitleBytes] = {};
  uint8_t rows = 0;
  uint8_t cols = 0;
  char solution[kMaxSize][kMaxSize] = {};  // 'A'-'Z', or '#' for a block
  uint8_t number[kMaxSize][kMaxSize] = {};
  // wordAt[dir][r][c]: index into words of the word through the square, 0xFF for none.
  uint8_t wordAt[2][kMaxSize][kMaxSize] = {};
  Word words[kMaxWords] = {};
  uint8_t wordCount = 0;
  uint8_t acrossCount = 0;  // words[0, acrossCount) are across, in number order; downs follow
  char clueText[kClueBytes] = {};
  size_t clueUsed = 0;

  bool block(const int r, const int c) const { return solution[r][c] == '#'; }
  bool inside(const int r, const int c) const { return r >= 0 && c >= 0 && r < rows && c < cols; }
  int whiteCount() const {
    int n = 0;
    for (int r = 0; r < rows; r++)
      for (int c = 0; c < cols; c++) n += block(r, c) ? 0 : 1;
    return n;
  }
  const char* clue(const Word& w) const { return w.clue == kNoClue ? "" : clueText + w.clue; }
  int wordIndex(const Dir dir, const int r, const int c) const {
    if (!inside(r, c)) return -1;
    const uint8_t i = wordAt[static_cast<int>(dir)][r][c];
    return i == 0xFF ? -1 : i;
  }
  int findWord(const Dir dir, const int num) const {
    const int from = dir == Dir::Across ? 0 : acrossCount;
    const int to = dir == Dir::Across ? acrossCount : wordCount;
    for (int i = from; i < to; i++)
      if (words[i].number == num) return i;
    return -1;
  }

  // Numbers the grid and lists its words (across first, then down, each in
  // number order). False when a run is shorter than 2 or there are too many.
  bool layout() {
    memset(number, 0, sizeof(number));
    memset(wordAt, 0xFF, sizeof(wordAt));
    wordCount = 0;
    int n = 0;
    for (int r = 0; r < rows; r++) {
      for (int c = 0; c < cols; c++) {
        if (block(r, c)) continue;
        const bool across = (c == 0 || block(r, c - 1)) && c + 1 < cols && !block(r, c + 1);
        const bool down = (r == 0 || block(r - 1, c)) && r + 1 < rows && !block(r + 1, c);
        if (across || down) number[r][c] = static_cast<uint8_t>(++n);
      }
    }
    for (int pass = 0; pass < 2; pass++) {
      const Dir dir = pass == 0 ? Dir::Across : Dir::Down;
      for (int r = 0; r < rows; r++) {
        for (int c = 0; c < cols; c++) {
          if (!number[r][c]) continue;
          const int dr = dir == Dir::Down ? 1 : 0;
          const int dc = dir == Dir::Across ? 1 : 0;
          const bool starts = dir == Dir::Across ? (c == 0 || block(r, c - 1)) : (r == 0 || block(r - 1, c));
          if (!starts) continue;
          int len = 0;
          while (inside(r + dr * len, c + dc * len) && !block(r + dr * len, c + dc * len)) len++;
          if (len < 2) continue;
          if (wordCount >= kMaxWords) return false;
          words[wordCount] = {
              number[r][c], static_cast<uint8_t>(r), static_cast<uint8_t>(c), static_cast<uint8_t>(len), dir, kNoClue};
          for (int i = 0; i < len; i++) wordAt[pass][r + dr * i][c + dc * i] = wordCount;
          wordCount++;
        }
      }
      if (pass == 0) acrossCount = wordCount;
    }
    return wordCount > 0;
  }
};

// Where a puzzle starts in the bank and its size, for the puzzle list.
struct BankEntry {
  uint32_t offset;
  uint8_t rows;
  uint8_t cols;
};

namespace detail {

inline int parseNumber(const char*& p) {
  int v = 0;
  int digits = 0;
  while (*p >= '0' && *p <= '9' && digits < 4) {
    v = v * 10 + (*p - '0');
    p++;
    digits++;
  }
  return digits ? v : -1;
}

// "P|<title>|<rows>x<cols>": the size, false when malformed or out of range.
inline bool parseHeaderSize(const char* line, int& rows, int& cols) {
  const char* bar = strchr(line + 2, '|');
  if (!bar) return false;
  const char* p = bar + 1;
  rows = parseNumber(p);
  if (*p != 'x') return false;
  p++;
  cols = parseNumber(p);
  return rows >= 3 && cols >= 3 && rows <= kMaxSize && cols <= kMaxSize;
}

}  // namespace detail

// The puzzles in a bank ("P|" lines with a valid size), in file order.
template <typename File>
int scanBank(File& file, BankEntry* entries, const int maxPuzzles) {
  LineReader<File> reader(file);
  char line[kLineBytes];
  typename LineReader<File>::Line info{};
  int count = 0;
  while (count < maxPuzzles && reader.next(line, sizeof(line), info)) {
    int rows = 0;
    int cols = 0;
    if (line[0] != 'P' || line[1] != '|' || !detail::parseHeaderSize(line, rows, cols)) continue;
    entries[count++] = {info.offset, static_cast<uint8_t>(rows), static_cast<uint8_t>(cols)};
  }
  return count;
}

// Reads the puzzle whose "P|" line is the next line of `file` (seek there
// first; `offset` keeps LineReader's offsets absolute). Stops at the next
// "P|" line or the end of the file.
template <typename File>
ParseResult parsePuzzle(File& file, Puzzle& out, const uint32_t offset = 0) {
  LineReader<File> reader(file, offset);
  char line[kLineBytes];
  typename LineReader<File>::Line info{};
  out = Puzzle{};
  if (!reader.next(line, sizeof(line), info) || line[0] != 'P' || line[1] != '|') return ParseResult::NotFound;
  {
    const char* title = line + 2;
    const char* bar = strchr(title, '|');
    if (!bar) return ParseResult::BadHeader;
    const size_t len = static_cast<size_t>(bar - title) < kTitleBytes - 1 ? bar - title : kTitleBytes - 1;
    memcpy(out.title, title, len);
    out.title[len] = '\0';
    int rows = 0;
    int cols = 0;
    if (!detail::parseHeaderSize(line, rows, cols)) return ParseResult::BadHeader;
    out.rows = static_cast<uint8_t>(rows);
    out.cols = static_cast<uint8_t>(cols);
  }
  int gridRows = 0;
  bool laidOut = false;
  while (reader.next(line, sizeof(line), info)) {
    if (line[0] == '\0' || line[0] == '#') continue;
    if (line[1] != '|') return ParseResult::BadClue;
    if (line[0] == 'P') break;
    if (line[0] == 'G') {
      if (laidOut || gridRows >= out.rows || strlen(line + 2) != out.cols) return ParseResult::BadGrid;
      for (int c = 0; c < out.cols; c++) {
        const char ch = line[2 + c];
        const char up = (ch >= 'a' && ch <= 'z') ? static_cast<char>(ch - 32) : ch;
        if (up != '#' && (up < 'A' || up > 'Z')) return ParseResult::BadGrid;
        out.solution[gridRows][c] = up;
      }
      gridRows++;
      continue;
    }
    if (line[0] != 'A' && line[0] != 'D') return ParseResult::BadClue;
    if (!laidOut) {
      if (gridRows != out.rows) return ParseResult::BadGrid;
      if (!out.layout()) return ParseResult::TooManyWords;
      laidOut = true;
    }
    const char* p = line + 2;
    const int num = detail::parseNumber(p);
    if (num < 0 || *p != '|') return ParseResult::BadClue;
    const int w = out.findWord(line[0] == 'A' ? Dir::Across : Dir::Down, num);
    if (w < 0) return ParseResult::BadClue;
    const size_t len = strlen(p + 1);
    if (out.clueUsed + len + 1 > kClueBytes) return ParseResult::TooLong;
    memcpy(out.clueText + out.clueUsed, p + 1, len + 1);
    out.words[w].clue = static_cast<uint16_t>(out.clueUsed);
    out.clueUsed += len + 1;
  }
  if (!laidOut) return ParseResult::BadGrid;
  for (int i = 0; i < out.wordCount; i++)
    if (out.words[i].clue == kNoClue) return ParseResult::MissingClue;
  return ParseResult::Ok;
}

// --- Play state rules (kept here so the host tests cover them) ---

// The next white square from (r, c) one step at a time in (dr, dc), skipping
// blocks; stays put at the edge.
inline void step(const Puzzle& p, int& r, int& c, const int dr, const int dc) {
  int nr = r + dr;
  int nc = c + dc;
  while (p.inside(nr, nc) && p.block(nr, nc)) {
    nr += dr;
    nc += dc;
  }
  if (!p.inside(nr, nc)) return;
  r = nr;
  c = nc;
}

// Writes typed text into word w of `entries`: letters fill the squares in
// order, '.', '?', '_' and spaces leave a square empty, squares past the end of
// the text are emptied. Lower case is folded. Returns the number of letters set.
inline int fillWord(const Puzzle& p, char entries[kMaxSize][kMaxSize], const int w, const char* text) {
  const Word& word = p.words[w];
  const int dr = word.dir == Dir::Down ? 1 : 0;
  const int dc = word.dir == Dir::Across ? 1 : 0;
  int set = 0;
  const char* t = text;
  for (int i = 0; i < word.length; i++) {
    char ch = (t && *t) ? *t++ : '\0';
    if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 32);
    const bool letter = ch >= 'A' && ch <= 'Z';
    entries[word.row + dr * i][word.col + dc * i] = letter ? ch : '\0';
    set += letter ? 1 : 0;
  }
  return set;
}

// The word's current letters, '.' for an empty square, NUL-terminated.
inline void wordText(const Puzzle& p, const char entries[kMaxSize][kMaxSize], const int w, char* out) {
  const Word& word = p.words[w];
  const int dr = word.dir == Dir::Down ? 1 : 0;
  const int dc = word.dir == Dir::Across ? 1 : 0;
  for (int i = 0; i < word.length; i++) {
    const char ch = entries[word.row + dr * i][word.col + dc * i];
    out[i] = ch ? ch : '.';
  }
  out[word.length] = '\0';
}

}  // namespace apps::crossword
