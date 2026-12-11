#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include "apps/chess/ChessEngine.h"

using namespace apps::chess;

namespace {

// Minimal FEN reader (board, side, castling, en passant file).
Position fromFen(const char* fen) {
  Position pos;
  memset(pos.board, 0, sizeof(pos.board));
  int r = 0, c = 0;
  const char* p = fen;
  for (; *p && *p != ' '; p++) {
    if (*p == '/') {
      r++;
      c = 0;
    } else if (*p >= '1' && *p <= '8') {
      c += *p - '0';
    } else {
      const char* kinds = "prnbqk";
      const char lower = static_cast<char>(*p | 0x20);
      const int idx = static_cast<int>(strchr(kinds, lower) - kinds);
      static constexpr int8_t kTypes[] = {1, 2, 3, 4, 5, 6};
      const int8_t type = kTypes[idx];
      pos.board[r][c++] = static_cast<int8_t>(*p == lower ? -type : type);
    }
  }
  p++;
  pos.whiteTurn = *p == 'w';
  p += 2;
  pos.wCastleK = pos.wCastleQ = pos.bCastleK = pos.bCastleQ = false;
  for (; *p && *p != ' '; p++) {
    if (*p == 'K') pos.wCastleK = true;
    if (*p == 'Q') pos.wCastleQ = true;
    if (*p == 'k') pos.bCastleK = true;
    if (*p == 'q') pos.bCastleQ = true;
  }
  p++;
  pos.epCol = static_cast<int8_t>(*p == '-' ? -1 : *p - 'a');
  return pos;
}

uint64_t perft(const Position& pos, const int depth) {
  Move moves[256];
  const int n = generateMoves(pos, moves, 256);
  if (depth == 1) return static_cast<uint64_t>(n);
  uint64_t total = 0;
  for (int i = 0; i < n; i++) {
    Position next = pos;
    applyMove(next, moves[i]);
    total += perft(next, depth - 1);
  }
  return total;
}

uint32_t nowMs() {
  using namespace std::chrono;
  return static_cast<uint32_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

}  // namespace

// Reference counts from chessprogramming.org (no underpromotions at these depths).
TEST(ChessEngine, PerftStartPosition) {
  Position pos;
  pos.setStart();
  EXPECT_EQ(perft(pos, 1), 20u);
  EXPECT_EQ(perft(pos, 2), 400u);
  EXPECT_EQ(perft(pos, 3), 8902u);
  EXPECT_EQ(perft(pos, 4), 197281u);
}

TEST(ChessEngine, PerftKiwipeteCastlingAndEnPassant) {
  const Position pos = fromFen("r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq -");
  EXPECT_EQ(perft(pos, 1), 48u);
  EXPECT_EQ(perft(pos, 2), 2039u);
  EXPECT_EQ(perft(pos, 3), 97862u);
}

TEST(ChessEngine, PerftPosition3) {
  const Position pos = fromFen("8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - -");
  EXPECT_EQ(perft(pos, 4), 43238u);
}

TEST(ChessEngine, CastlingMovesTheRookAndEnPassantRemovesThePawn) {
  Position pos = fromFen("r3k2r/8/8/8/8/8/8/R3K2R w KQkq -");
  Move moves[64];
  const int n = generateMoves(pos, moves, 64);
  bool castled = false;
  for (int i = 0; i < n; i++) {
    if (moves[i].special != MOVE_CASTLE_KING) continue;
    applyMove(pos, moves[i]);
    castled = true;
  }
  ASSERT_TRUE(castled);
  EXPECT_EQ(pos.board[7][6], W_KING);
  EXPECT_EQ(pos.board[7][5], W_ROOK);
  EXPECT_EQ(pos.board[7][7], EMPTY);
  EXPECT_FALSE(pos.wCastleK);
  EXPECT_FALSE(pos.wCastleQ);

  Position ep = fromFen("4k3/8/8/3pP3/8/8/8/4K3 w - d");
  const int m = generateMoves(ep, moves, 64);
  bool took = false;
  for (int i = 0; i < m; i++) {
    if (moves[i].special != MOVE_EN_PASSANT) continue;
    EXPECT_EQ(moves[i].captured, B_PAWN);
    applyMove(ep, moves[i]);
    took = true;
  }
  ASSERT_TRUE(took);
  EXPECT_EQ(ep.board[3][3], EMPTY);
  EXPECT_EQ(ep.board[2][3], W_PAWN);
}

TEST(ChessEngine, PawnPushOnTheEnPassantFileIsAPlainMove) {
  // SUMI marked this as en passant and "captured" the pusher's own pawn.
  const Position pos = fromFen("4k3/8/8/8/3p4/8/3P4/4K3 w - d");
  Move moves[64];
  const int n = movesFrom(pos, 6, 3, moves, 64);
  ASSERT_GT(n, 0);
  for (int i = 0; i < n; i++) {
    EXPECT_EQ(moves[i].special, MOVE_NORMAL);
    EXPECT_EQ(moves[i].captured, EMPTY);
  }
}

TEST(ChessEngine, PromotesToQueen) {
  Position pos = fromFen("7k/P7/8/8/8/8/8/K7 w - -");
  Move moves[64];
  const int n = movesFrom(pos, 1, 0, moves, 64);
  ASSERT_EQ(n, 1);
  EXPECT_EQ(moves[0].special, MOVE_PROMOTION);
  applyMove(pos, moves[0]);
  EXPECT_EQ(pos.board[0][0], W_QUEEN);
}

TEST(ChessEngine, DetectsMateStalemateAndBareKings) {
  const Position mate = fromFen("R5k1/5ppp/8/8/8/8/8/6K1 b - -");
  EXPECT_FALSE(hasLegalMove(mate));
  EXPECT_TRUE(kingInCheck(mate, false));
  const Position stale = fromFen("7k/5Q2/6K1/8/8/8/8/8 b - -");
  EXPECT_FALSE(hasLegalMove(stale));
  EXPECT_FALSE(kingInCheck(stale, false));
  EXPECT_TRUE(insufficientMaterial(fromFen("8/8/3k4/8/8/2NK4/8/8 w - -")));
  EXPECT_FALSE(insufficientMaterial(fromFen("8/8/3k4/8/8/2RK4/8/8 w - -")));
}

TEST(ChessEngine, SearchFindsMateInOneAndTakesAHangingQueen) {
  auto searcher = std::make_unique<Searcher>();
  SearchLimits limits;
  limits.maxDepth = 2;
  limits.clockMs = nowMs;
  const Position mateIn1 = fromFen("6k1/5ppp/8/8/8/8/8/R5K1 w - -");
  const SearchResult r = searcher->search(mateIn1, limits);
  EXPECT_EQ(r.best.tr, 0);
  EXPECT_EQ(r.best.tc, 0);

  const Position hanging = fromFen("4k3/8/8/3q4/8/8/3R4/4K3 w - -");
  const SearchResult r2 = searcher->search(hanging, limits);
  EXPECT_EQ(r2.best.tr, 3);
  EXPECT_EQ(r2.best.tc, 3);
}

TEST(ChessEngine, QuiescenceAvoidsADefendedPawn) {
  // Qxd5 wins a pawn but loses the queen to ...exd5; depth 1 + captures sees it.
  auto searcher = std::make_unique<Searcher>();
  SearchLimits limits;
  limits.maxDepth = 1;
  limits.quiescence = 2;
  const Position pos = fromFen("4k3/8/4p3/3p4/8/8/3Q4/4K3 w - -");
  const SearchResult r = searcher->search(pos, limits);
  EXPECT_FALSE(r.best.tr == 3 && r.best.tc == 3);
}

// Reports the work per difficulty from a middlegame position; the device
// (ESP32-C3) is roughly 20-50x slower than a desktop core.
TEST(ChessEngine, SearchWorkPerDifficulty) {
  auto searcher = std::make_unique<Searcher>();
  const Position pos = fromFen("r1bq1rk1/pp2bppp/2n1pn2/3p4/2PP4/2N2N2/PP2BPPP/R1BQ1RK1 w - -");
  for (int depth = 1; depth <= 4; depth++) {
    SearchLimits limits;
    limits.maxDepth = depth;
    limits.quiescence = depth == 1 ? 0 : 2;
    limits.budgetMs = 100000;
    limits.clockMs = nowMs;
    const SearchResult r = searcher->search(pos, limits);
    EXPECT_EQ(r.depth, depth);
    EXPECT_TRUE(r.best.valid());
    printf("depth %d: %u nodes, %u ms (host)\n", depth, static_cast<unsigned>(r.nodes),
           static_cast<unsigned>(r.elapsedMs));
  }
}

TEST(ChessEngine, BudgetStopsDeeperIterationsButKeepsAMove) {
  auto searcher = std::make_unique<Searcher>();
  static uint32_t fakeNow = 0;
  SearchLimits limits;
  limits.maxDepth = 4;
  limits.budgetMs = 1;
  limits.clockMs = [] { return fakeNow += 1; };  // Each read advances 1 ms
  Position pos;
  pos.setStart();
  const SearchResult r = searcher->search(pos, limits);
  EXPECT_TRUE(r.best.valid());
  EXPECT_GE(r.depth, 1);
  EXPECT_LT(r.depth, 4);
}
