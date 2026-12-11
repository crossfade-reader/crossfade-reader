#pragma once

/**
 * Checkers (American draughts) rules for the Checkers app (no drawing, no
 * Arduino: host-tested).
 *
 * Adapted from SUMI's src/plugins/Checkers.h (SUMI 0.6.4,
 * https://github.com/psychoplath9450/SUMI) by psychoplath9450.
 * Copyright (c) 2025-2026 SUMI Contributors. MIT License; see NOTICE.
 *
 * Changes from SUMI (rule fixes): captures are mandatory for both sides
 * (SUMI only forced the follow-up jumps of a chain); a chain ends when the
 * piece is crowned; a chain must continue with the same piece; and a game
 * ends when the side to move has no move (SUMI also ended it when the side
 * that had just moved was blocked).
 *
 * Row 0 is the top. The player's pieces (SUMI's "red", drawn white) start at
 * the bottom and move up; the AI's ("black") start at the top.
 */

#include <cstdint>
#include <cstdlib>

namespace apps::checkers {

enum Piece : uint8_t { C_EMPTY = 0, C_RED = 1, C_RED_K = 2, C_BLACK = 3, C_BLACK_K = 4 };

struct Step {
  int8_t fr, fc, tr, tc;
  bool jump() const { return std::abs(tr - fr) == 2; }
};

struct StepResult {
  bool jumped = false;
  bool crowned = false;
};

inline bool isPlayer(const uint8_t p) { return p == C_RED || p == C_RED_K; }
inline bool isAI(const uint8_t p) { return p == C_BLACK || p == C_BLACK_K; }
inline bool isKing(const uint8_t p) { return p == C_RED_K || p == C_BLACK_K; }
inline bool onBoard(const int r, const int c) { return r >= 0 && r < 8 && c >= 0 && c < 8; }

struct Board {
  uint8_t cells[8][8] = {};

  void reset() {
    for (int r = 0; r < 8; r++) {
      for (int c = 0; c < 8; c++) {
        const bool dark = (r + c) % 2 == 1;
        cells[r][c] = !dark ? C_EMPTY : r < 3 ? C_BLACK : r > 4 ? C_RED : C_EMPTY;
      }
    }
  }

  // Geometry only: a diagonal step or a jump over an opponent onto an empty
  // square, in a direction the piece may move. No forced-capture rule.
  bool isStep(const int fr, const int fc, const int tr, const int tc) const {
    if (!onBoard(fr, fc) || !onBoard(tr, tc) || cells[tr][tc] != C_EMPTY) return false;
    const uint8_t p = cells[fr][fc];
    if (p == C_EMPTY) return false;
    const int dr = tr - fr;
    const int dc = tc - fc;
    if (std::abs(dr) != std::abs(dc) || (std::abs(dr) != 1 && std::abs(dr) != 2)) return false;
    if (!isKing(p) && (isPlayer(p) ? dr > 0 : dr < 0)) return false;  // Men move forward only
    if (std::abs(dr) == 1) return true;
    const uint8_t over = cells[fr + dr / 2][fc + dc / 2];
    return isPlayer(p) ? isAI(over) : isPlayer(over);
  }

  bool canJumpFrom(const int r, const int c) const {
    static constexpr int8_t kJumps[4][2] = {{-2, -2}, {-2, 2}, {2, -2}, {2, 2}};
    for (const auto& d : kJumps) {
      if (isStep(r, c, r + d[0], c + d[1])) return true;
    }
    return false;
  }

  bool ownedBy(const uint8_t p, const bool player) const { return player ? isPlayer(p) : isAI(p); }

  bool sideCanJump(const bool player) const {
    for (int r = 0; r < 8; r++) {
      for (int c = 0; c < 8; c++) {
        if (ownedBy(cells[r][c], player) && canJumpFrom(r, c)) return true;
      }
    }
    return false;
  }

  // Legal steps for a side. chainR/chainC >= 0: mid-chain, only further
  // jumps by that piece. Returns the count (at most max written).
  int legalSteps(const bool player, Step* out, const int max, const int chainR = -1, const int chainC = -1) const {
    static constexpr int8_t kDirs[8][2] = {{-1, -1}, {-1, 1}, {1, -1}, {1, 1}, {-2, -2}, {-2, 2}, {2, -2}, {2, 2}};
    const bool mustJump = chainR >= 0 || sideCanJump(player);
    int n = 0;
    for (int r = 0; r < 8; r++) {
      for (int c = 0; c < 8; c++) {
        if (!ownedBy(cells[r][c], player)) continue;
        if (chainR >= 0 && (r != chainR || c != chainC)) continue;
        for (const auto& d : kDirs) {
          const bool jump = std::abs(d[0]) == 2;
          if (jump != mustJump || !isStep(r, c, r + d[0], c + d[1])) continue;
          if (n < max)
            out[n] = Step{static_cast<int8_t>(r), static_cast<int8_t>(c), static_cast<int8_t>(r + d[0]),
                          static_cast<int8_t>(c + d[1])};
          n++;
        }
      }
    }
    return n;
  }

  bool isLegal(const bool player, const Step& s, const int chainR = -1, const int chainC = -1) const {
    if (!ownedBy(cells[s.fr][s.fc], player) || !isStep(s.fr, s.fc, s.tr, s.tc)) return false;
    if (chainR >= 0) return s.fr == chainR && s.fc == chainC && s.jump();
    return s.jump() || !sideCanJump(player);
  }

  bool hasMove(const bool player) const {
    Step unused[1];
    return legalSteps(player, unused, 0) > 0;
  }

  StepResult apply(const Step& s) {
    StepResult res;
    const uint8_t p = cells[s.fr][s.fc];
    if (s.jump()) {
      cells[s.fr + (s.tr - s.fr) / 2][s.fc + (s.tc - s.fc) / 2] = C_EMPTY;
      res.jumped = true;
    }
    cells[s.fr][s.fc] = C_EMPTY;
    cells[s.tr][s.tc] = p;
    if (p == C_RED && s.tr == 0) {
      cells[s.tr][s.tc] = C_RED_K;
      res.crowned = true;
    } else if (p == C_BLACK && s.tr == 7) {
      cells[s.tr][s.tc] = C_BLACK_K;
      res.crowned = true;
    }
    return res;
  }

  // A chain continues after a jump unless the piece was just crowned.
  bool chainContinues(const Step& s, const StepResult& res) const {
    return res.jumped && !res.crowned && canJumpFrom(s.tr, s.tc);
  }

  bool valid() const {
    for (const auto& row : cells) {
      for (const uint8_t p : row) {
        if (p > C_BLACK_K) return false;
      }
    }
    return true;
  }
};

}  // namespace apps::checkers
