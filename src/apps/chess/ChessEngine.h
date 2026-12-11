#pragma once

/**
 * Chess rules and AI for the Chess app (no drawing, no Arduino: host-tested).
 *
 * Adapted from SUMI's src/plugins/ChessGame.h (SUMI 0.6.4,
 * https://github.com/psychoplath9450/SUMI) by psychoplath9450.
 * Copyright (c) 2025-2026 SUMI Contributors. MIT License; see NOTICE.
 *
 * Changes from SUMI: one legal move generator (with castling, en passant
 * and promotion) shared by the player's moves, game-over detection and the
 * AI, so the AI's own castling, en passant and promotions are carried out
 * correctly (SUMI's AI moved only the king when castling, left the captured
 * pawn on an en passant and never promoted); the search is a negamax
 * alpha-beta with iterative deepening, a fixed maximum depth, a short
 * capture-only extension and a time budget, on copies of the position (no
 * make/unmake on the shown board), with its move lists in one buffer the
 * app allocates. Recursion depth is at most kMaxDepth + kMaxQuiescence
 * frames of ~150 bytes. SUMI's evaluation (material, pawn advance, centre)
 * is kept, minus the king's centre bonus.
 *
 * Board: row 0 is Black's back rank (a8..h8), row 7 White's; positive
 * pieces are White. Promotion is always to a queen (as in SUMI).
 */

#include <cstdint>

namespace apps::chess {

enum Piece : int8_t {
  EMPTY = 0,
  W_PAWN = 1,
  W_ROOK = 2,
  W_KNIGHT = 3,
  W_BISHOP = 4,
  W_QUEEN = 5,
  W_KING = 6,
  B_PAWN = -1,
  B_ROOK = -2,
  B_KNIGHT = -3,
  B_BISHOP = -4,
  B_QUEEN = -5,
  B_KING = -6
};

enum MoveSpecial : int8_t {
  MOVE_NORMAL = 0,
  MOVE_CASTLE_KING = 1,
  MOVE_CASTLE_QUEEN = 2,
  MOVE_EN_PASSANT = 3,
  MOVE_PROMOTION = 4,
};

// SUMI's Move layout (it is part of the save file).
struct Move {
  int8_t fr = -1, fc = -1, tr = -1, tc = -1;
  int8_t captured = EMPTY;  // Piece taken (the pawn, for en passant)
  int8_t special = MOVE_NORMAL;
  int8_t movedPiece = EMPTY;
  bool valid() const { return fr >= 0; }
};

struct Position {
  int8_t board[8][8] = {};
  bool whiteTurn = true;
  bool wCastleK = true, wCastleQ = true, bCastleK = true, bCastleQ = true;
  int8_t epCol = -1;  // File a pawn just double-stepped on, -1 if none

  void setStart();
  // Bounds-checks a loaded copy (pieces in range, one king each, epCol).
  bool valid() const;
};

inline int pieceType(const int8_t p) { return p < 0 ? -p : p; }
inline bool isWhitePiece(const int8_t p) { return p > 0; }

bool squareAttacked(const Position& pos, int r, int c, bool byWhite);
bool kingInCheck(const Position& pos, bool white);

// Legal moves for the side to move, capped at max (returns the full count).
int generateMoves(const Position& pos, Move* out, int max, bool capturesOnly = false);
// Legal moves of the piece on (r, c), which must belong to the side to move.
int movesFrom(const Position& pos, int r, int c, Move* out, int max);
void applyMove(Position& pos, const Move& move);
// Whether the side to move has any legal move (uses ~224 bytes of stack).
bool hasLegalMove(const Position& pos);

// Only kings, or kings and one knight or bishop: nobody can mate.
bool insufficientMaterial(const Position& pos);
// SUMI's evaluation, from White's point of view.
int evaluate(const Position& pos);

// SUMI-style algebraic notation (no disambiguation), up to 7 chars + NUL.
void notation(const Move& move, char out[8]);

struct SearchLimits {
  int maxDepth = 2;          // Plies, 1..kMaxDepth
  int quiescence = 0;        // Extra capture-only plies at the leaves, 0..kMaxQuiescence
  int noise = 0;             // +-random score per root move (SUMI's "mistakes")
  uint32_t budgetMs = 2500;  // Deeper iterations stop once this has passed
  uint32_t (*clockMs)() = nullptr;
  void (*poll)() = nullptr;                    // Called every few thousand nodes (watchdog)
  long (*random)(long lo, long hi) = nullptr;  // [lo, hi); nullptr: no noise
};

struct SearchResult {
  Move best;
  int depth = 0;  // Deepest iteration that completed
  int score = 0;
  uint32_t nodes = 0;
  uint32_t elapsedMs = 0;
};

class Searcher {
 public:
  static constexpr int kMaxDepth = 4;
  static constexpr int kMaxQuiescence = 2;
  static constexpr int kMoveStack = 640;     // Moves on the current search path (~6 plies)
  static constexpr int kMaxRootMoves = 256;  // More than any legal position has (218)
  static constexpr int kMate = 30000;

  SearchResult search(const Position& pos, const SearchLimits& limits);

 private:
  int negamax(const Position& pos, int depth, int alpha, int beta, int ply, int sp);
  int quiesce(const Position& pos, int alpha, int beta, int ply, int qdepth, int sp);
  bool timeUp();

  Move moves_[kMoveStack];
  int16_t rootNoise_[kMaxRootMoves];
  const SearchLimits* limits_ = nullptr;
  uint32_t start_ = 0;
  uint32_t nodes_ = 0;
  bool aborted_ = false;
  bool canAbort_ = false;
};

}  // namespace apps::chess
