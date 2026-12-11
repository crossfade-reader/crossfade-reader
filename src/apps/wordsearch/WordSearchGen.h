#pragma once

#include <cstdint>
#include <cstring>

#include "WordSearchThemes.h"

// Word Search puzzles generated on the device from a theme and a seed: the
// same (theme, level, seed) always gives the same grid, so a saved game only
// stores those and which words are found.
namespace apps::wordsearch {

constexpr int kMaxGrid = 14;
constexpr int kMaxWords = 14;

enum class Level : uint8_t { Easy, Normal, Hard };

struct LevelSpec {
  uint8_t size;
  uint8_t words;
  uint8_t dirs;  // how many entries of kDirs are allowed
};
// Easy: across and down only. Normal: plus the two downward diagonals and
// up-right. Hard: all eight, backwards included.
constexpr LevelSpec kLevels[] = {{10, 8, 2}, {12, 10, 5}, {14, 12, 8}};
constexpr int8_t kDirs[8][2] = {{0, 1}, {1, 0}, {1, 1}, {-1, 1}, {1, -1}, {0, -1}, {-1, 0}, {-1, -1}};

inline const LevelSpec& spec(const Level level) { return kLevels[static_cast<int>(level)]; }

struct Rng {
  uint32_t state;
  explicit Rng(const uint32_t seed) : state(seed ? seed : 0x2545F491u) {}
  uint32_t next() {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
  }
  int below(const int n) { return n <= 1 ? 0 : static_cast<int>(next() % static_cast<uint32_t>(n)); }
};

struct Placement {
  uint8_t word;  // index into the theme's words
  uint8_t row;
  uint8_t col;
  int8_t dr;
  int8_t dc;
  uint8_t length;
};

struct Puzzle {
  uint8_t theme = 0;
  Level level = Level::Normal;
  uint32_t seed = 0;
  uint8_t size = 0;
  char grid[kMaxGrid][kMaxGrid] = {};
  Placement placed[kMaxWords] = {};
  uint8_t count = 0;

  const char* word(const int i) const { return kThemes[theme].words[placed[i].word]; }

  // Fills grid and placed. Words are taken in a seeded shuffle of the theme
  // and dropped when they do not fit (at most 300 tries each); the rest of
  // the grid is filled with random letters.
  void generate(const uint8_t themeIndex, const Level lvl, const uint32_t seedValue) {
    theme = themeIndex < kThemeCount ? themeIndex : 0;
    level = lvl;
    seed = seedValue;
    const LevelSpec& s = spec(level);
    size = s.size;
    count = 0;
    memset(grid, 0, sizeof(grid));
    Rng rng(seed);
    const Theme& t = kThemes[theme];
    uint8_t order[64];
    const int n = t.count < 64 ? t.count : 64;
    for (int i = 0; i < n; i++) order[i] = static_cast<uint8_t>(i);
    for (int i = n - 1; i > 0; i--) {
      const int j = rng.below(i + 1);
      const uint8_t tmp = order[i];
      order[i] = order[j];
      order[j] = tmp;
    }
    for (int k = 0; k < n && count < s.words; k++) {
      const char* w = t.words[order[k]];
      const int len = static_cast<int>(strlen(w));
      if (len > size) continue;
      for (int attempt = 0; attempt < 300; attempt++) {
        const int d = rng.below(s.dirs);
        const int dr = kDirs[d][0];
        const int dc = kDirs[d][1];
        const int r = rng.below(size);
        const int c = rng.below(size);
        if (!fits(w, len, r, c, dr, dc)) continue;
        for (int i = 0; i < len; i++) grid[r + dr * i][c + dc * i] = w[i];
        placed[count++] = {order[k],
                           static_cast<uint8_t>(r),
                           static_cast<uint8_t>(c),
                           static_cast<int8_t>(dr),
                           static_cast<int8_t>(dc),
                           static_cast<uint8_t>(len)};
        break;
      }
    }
    // Filler letters skew to common ones so the grid reads like words.
    static constexpr char kFill[] = "AABCDEEEFGHIIKLLMNNOOPRRSSTTUWY";
    for (int r = 0; r < size; r++)
      for (int c = 0; c < size; c++)
        if (!grid[r][c]) grid[r][c] = kFill[rng.below(sizeof(kFill) - 1)];
  }

  // The placed word spelled from (r0, c0) to (r1, c1) in a straight line
  // (either way round), not yet in `found`; -1 when there is none.
  int match(const int r0, const int c0, const int r1, const int c1, const uint16_t found) const {
    const int dr = sign(r1 - r0);
    const int dc = sign(c1 - c0);
    const int spanR = r1 > r0 ? r1 - r0 : r0 - r1;
    const int spanC = c1 > c0 ? c1 - c0 : c0 - c1;
    if (dr != 0 && dc != 0 && spanR != spanC) return -1;
    const int len = (spanR > spanC ? spanR : spanC) + 1;
    if (len < 2) return -1;
    for (int i = 0; i < count; i++) {
      if (found & (1u << i)) continue;
      const char* w = word(i);
      if (static_cast<int>(strlen(w)) != len) continue;
      bool forward = true;
      bool backward = true;
      for (int k = 0; k < len; k++) {
        const char ch = grid[r0 + dr * k][c0 + dc * k];
        forward = forward && ch == w[k];
        backward = backward && ch == w[len - 1 - k];
      }
      if (forward || backward) return i;
    }
    return -1;
  }

 private:
  static int sign(const int v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); }

  bool fits(const char* w, const int len, const int r, const int c, const int dr, const int dc) const {
    const int er = r + dr * (len - 1);
    const int ec = c + dc * (len - 1);
    if (er < 0 || ec < 0 || er >= size || ec >= size) return false;
    int fresh = 0;  // a word lying wholly inside another could never be marked apart
    for (int i = 0; i < len; i++) {
      const char ch = grid[r + dr * i][c + dc * i];
      if (ch && ch != w[i]) return false;
      fresh += ch ? 0 : 1;
    }
    return fresh > 0;
  }
};

}  // namespace apps::wordsearch
