#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include "ChessEngine.h"

#include <cstring>
#include <initializer_list>

// Adapted from SUMI's src/plugins/ChessGame.h (SUMI 0.6.4, MIT); see
// ChessEngine.h for what changed.

namespace apps::chess {

namespace {

constexpr int kInf = 32000;
constexpr int kValues[7] = {0, 100, 500, 320, 330, 900, 0};  // SUMI's, king excluded

constexpr int8_t kKnight[8][2] = {{-2, -1}, {-2, 1}, {-1, -2}, {-1, 2}, {1, -2}, {1, 2}, {2, -1}, {2, 1}};
// Rook directions first, then bishop directions.
constexpr int8_t kSlide[8][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-1, -1}, {-1, 1}, {1, -1}, {1, 1}};

inline bool onBoard(const int r, const int c) { return r >= 0 && r < 8 && c >= 0 && c < 8; }

// Pseudo-legal move sink with a capacity.
struct Sink {
  Move* out;
  int max;
  int n = 0;
  bool capturesOnly = false;

  void add(const Position& pos, const int fr, const int fc, const int tr, const int tc,
           const int8_t special = MOVE_NORMAL) {
    Move m;
    m.fr = static_cast<int8_t>(fr);
    m.fc = static_cast<int8_t>(fc);
    m.tr = static_cast<int8_t>(tr);
    m.tc = static_cast<int8_t>(tc);
    m.movedPiece = pos.board[fr][fc];
    m.captured = special == MOVE_EN_PASSANT ? pos.board[fr][tc] : pos.board[tr][tc];
    m.special = special;
    if (capturesOnly && m.captured == EMPTY && special != MOVE_PROMOTION) return;
    if (n < max) out[n++] = m;
  }
};

void genPawn(const Position& pos, const int r, const int c, const bool white, Sink& s) {
  const int dir = white ? -1 : 1;
  const int nr = r + dir;
  if (!onBoard(nr, c)) return;
  const bool promotes = nr == 0 || nr == 7;
  if (pos.board[nr][c] == EMPTY) {
    s.add(pos, r, c, nr, c, promotes ? MOVE_PROMOTION : MOVE_NORMAL);
    if (r == (white ? 6 : 1) && pos.board[nr + dir][c] == EMPTY) s.add(pos, r, c, nr + dir, c);
  }
  for (int dc = -1; dc <= 1; dc += 2) {
    const int nc = c + dc;
    if (!onBoard(nr, nc)) continue;
    const int8_t target = pos.board[nr][nc];
    if (target != EMPTY && isWhitePiece(target) != white) {
      s.add(pos, r, c, nr, nc, promotes ? MOVE_PROMOTION : MOVE_NORMAL);
    } else if (target == EMPTY && nc == pos.epCol && r == (white ? 3 : 4)) {
      s.add(pos, r, c, nr, nc, MOVE_EN_PASSANT);
    }
  }
}

void genSteps(const Position& pos, const int r, const int c, const bool white, const int8_t (*dirs)[2], const int count,
              const bool slide, Sink& s) {
  for (int d = 0; d < count; d++) {
    for (int dist = 1; dist < 8; dist++) {
      const int nr = r + dirs[d][0] * dist;
      const int nc = c + dirs[d][1] * dist;
      if (!onBoard(nr, nc)) break;
      const int8_t target = pos.board[nr][nc];
      if (target == EMPTY) {
        s.add(pos, r, c, nr, nc);
      } else {
        if (isWhitePiece(target) != white) s.add(pos, r, c, nr, nc);
        break;
      }
      if (!slide) break;
    }
  }
}

void genCastles(const Position& pos, const int r, const int c, const bool white, Sink& s) {
  const int home = white ? 7 : 0;
  if (r != home || c != 4 || s.capturesOnly) return;
  const int8_t rook = white ? W_ROOK : B_ROOK;
  const bool canK = white ? pos.wCastleK : pos.bCastleK;
  const bool canQ = white ? pos.wCastleQ : pos.bCastleQ;
  if (!canK && !canQ) return;
  if (squareAttacked(pos, home, 4, !white)) return;
  const auto* b = pos.board[home];
  if (canK && b[7] == rook && b[5] == EMPTY && b[6] == EMPTY && !squareAttacked(pos, home, 5, !white) &&
      !squareAttacked(pos, home, 6, !white)) {
    s.add(pos, r, c, home, 6, MOVE_CASTLE_KING);
  }
  if (canQ && b[0] == rook && b[3] == EMPTY && b[2] == EMPTY && b[1] == EMPTY &&
      !squareAttacked(pos, home, 3, !white) && !squareAttacked(pos, home, 2, !white)) {
    s.add(pos, r, c, home, 2, MOVE_CASTLE_QUEEN);
  }
}

void genPiece(const Position& pos, const int r, const int c, Sink& s) {
  const int8_t piece = pos.board[r][c];
  const bool white = isWhitePiece(piece);
  switch (pieceType(piece)) {
    case 1:
      genPawn(pos, r, c, white, s);
      break;
    case 2:
      genSteps(pos, r, c, white, kSlide, 4, true, s);
      break;
    case 3:
      genSteps(pos, r, c, white, kKnight, 8, false, s);
      break;
    case 4:
      genSteps(pos, r, c, white, kSlide + 4, 4, true, s);
      break;
    case 5:
      genSteps(pos, r, c, white, kSlide, 8, true, s);
      break;
    case 6:
      genSteps(pos, r, c, white, kSlide, 8, false, s);
      genCastles(pos, r, c, white, s);
      break;
    default:
      break;
  }
}

// Keeps the moves that do not leave the mover's king in check.
int keepLegal(const Position& pos, Move* moves, const int count) {
  int n = 0;
  for (int i = 0; i < count; i++) {
    Position next = pos;
    applyMove(next, moves[i]);
    if (!kingInCheck(next, pos.whiteTurn)) moves[n++] = moves[i];
  }
  return n;
}

// Captures by victim value then cheapest attacker, promotions first.
int orderKey(const Move& m) {
  int key = 0;
  if (m.special == MOVE_PROMOTION) key += 8000;
  if (m.captured != EMPTY) key += 10 * kValues[pieceType(m.captured)] + 7 - pieceType(m.movedPiece);
  return key;
}

void orderMoves(Move* moves, const int n) {
  for (int i = 1; i < n; i++) {
    const Move m = moves[i];
    const int key = orderKey(m);
    int j = i - 1;
    while (j >= 0 && orderKey(moves[j]) < key) {
      moves[j + 1] = moves[j];
      j--;
    }
    moves[j + 1] = m;
  }
}

int sideEval(const Position& pos) { return pos.whiteTurn ? evaluate(pos) : -evaluate(pos); }

}  // namespace

void Position::setStart() {
  static constexpr int8_t kBack[8] = {2, 3, 4, 5, 6, 4, 3, 2};
  memset(board, 0, sizeof(board));
  for (int c = 0; c < 8; c++) {
    board[0][c] = static_cast<int8_t>(-kBack[c]);
    board[1][c] = B_PAWN;
    board[6][c] = W_PAWN;
    board[7][c] = kBack[c];
  }
  whiteTurn = true;
  wCastleK = wCastleQ = bCastleK = bCastleQ = true;
  epCol = -1;
}

bool Position::valid() const {
  int wKings = 0, bKings = 0;
  for (int r = 0; r < 8; r++) {
    for (int c = 0; c < 8; c++) {
      const int8_t p = board[r][c];
      if (p < B_KING || p > W_KING) return false;
      if (pieceType(p) == 1 && (r == 0 || r == 7)) return false;
      if (p == W_KING) wKings++;
      if (p == B_KING) bKings++;
    }
  }
  return wKings == 1 && bKings == 1 && epCol >= -1 && epCol < 8;
}

bool squareAttacked(const Position& pos, const int r, const int c, const bool byWhite) {
  const int8_t sign = byWhite ? 1 : -1;
  const int pawnRow = r + (byWhite ? 1 : -1);
  for (int dc = -1; dc <= 1; dc += 2) {
    if (onBoard(pawnRow, c + dc) && pos.board[pawnRow][c + dc] == sign * W_PAWN) return true;
  }
  for (const auto& d : kKnight) {
    const int nr = r + d[0], nc = c + d[1];
    if (onBoard(nr, nc) && pos.board[nr][nc] == sign * W_KNIGHT) return true;
  }
  for (int d = 0; d < 8; d++) {
    const bool straight = d < 4;
    for (int dist = 1; dist < 8; dist++) {
      const int nr = r + kSlide[d][0] * dist, nc = c + kSlide[d][1] * dist;
      if (!onBoard(nr, nc)) break;
      const int8_t p = pos.board[nr][nc];
      if (p == EMPTY) continue;
      if (isWhitePiece(p) != byWhite) break;
      const int type = pieceType(p);
      if (type == 5 || (type == 2 && straight) || (type == 4 && !straight) || (type == 6 && dist == 1)) return true;
      break;
    }
  }
  return false;
}

bool kingInCheck(const Position& pos, const bool white) {
  const int8_t king = white ? W_KING : B_KING;
  for (int r = 0; r < 8; r++) {
    for (int c = 0; c < 8; c++) {
      if (pos.board[r][c] == king) return squareAttacked(pos, r, c, !white);
    }
  }
  return false;
}

int generateMoves(const Position& pos, Move* out, const int max, const bool capturesOnly) {
  Sink sink{out, max};
  sink.capturesOnly = capturesOnly;
  for (int r = 0; r < 8; r++) {
    for (int c = 0; c < 8; c++) {
      const int8_t p = pos.board[r][c];
      if (p != EMPTY && isWhitePiece(p) == pos.whiteTurn) genPiece(pos, r, c, sink);
    }
  }
  return keepLegal(pos, out, sink.n);
}

int movesFrom(const Position& pos, const int r, const int c, Move* out, const int max) {
  const int8_t p = pos.board[r][c];
  if (p == EMPTY || isWhitePiece(p) != pos.whiteTurn) return 0;
  Sink sink{out, max};
  genPiece(pos, r, c, sink);
  return keepLegal(pos, out, sink.n);
}

bool hasLegalMove(const Position& pos) {
  Move buf[32];  // One piece: a queen has at most 27 moves, a king 10
  for (int r = 0; r < 8; r++) {
    for (int c = 0; c < 8; c++) {
      if (movesFrom(pos, r, c, buf, 32) > 0) return true;
    }
  }
  return false;
}

void applyMove(Position& pos, const Move& m) {
  const int8_t piece = pos.board[m.fr][m.fc];
  const bool white = isWhitePiece(piece);
  switch (m.special) {
    case MOVE_CASTLE_KING:
      pos.board[m.fr][6] = piece;
      pos.board[m.fr][5] = pos.board[m.fr][7];
      pos.board[m.fr][4] = pos.board[m.fr][7] = EMPTY;
      break;
    case MOVE_CASTLE_QUEEN:
      pos.board[m.fr][2] = piece;
      pos.board[m.fr][3] = pos.board[m.fr][0];
      pos.board[m.fr][4] = pos.board[m.fr][0] = EMPTY;
      break;
    case MOVE_EN_PASSANT:
      pos.board[m.tr][m.tc] = piece;
      pos.board[m.fr][m.fc] = pos.board[m.fr][m.tc] = EMPTY;
      break;
    default:
      pos.board[m.tr][m.tc] = m.special == MOVE_PROMOTION ? (white ? W_QUEEN : B_QUEEN) : piece;
      pos.board[m.fr][m.fc] = EMPTY;
      break;
  }
  // Castling rights: lost when the king moves, or anything leaves or lands
  // on a rook's home square.
  if (piece == W_KING) pos.wCastleK = pos.wCastleQ = false;
  if (piece == B_KING) pos.bCastleK = pos.bCastleQ = false;
  for (const int sq : {m.fr * 8 + m.fc, m.tr * 8 + m.tc}) {
    if (sq == 63) pos.wCastleK = false;
    if (sq == 56) pos.wCastleQ = false;
    if (sq == 7) pos.bCastleK = false;
    if (sq == 0) pos.bCastleQ = false;
  }
  pos.epCol = (pieceType(piece) == 1 && (m.tr - m.fr == 2 || m.fr - m.tr == 2)) ? m.fc : -1;
  pos.whiteTurn = !pos.whiteTurn;
}

bool insufficientMaterial(const Position& pos) {
  int minors = 0;
  for (const auto& row : pos.board) {
    for (const int8_t p : row) {
      const int type = pieceType(p);
      if (type == 1 || type == 2 || type == 5) return false;
      if (type == 3 || type == 4) minors++;
    }
  }
  return minors <= 1;
}

int evaluate(const Position& pos) {
  int score = 0;
  for (int r = 0; r < 8; r++) {
    for (int c = 0; c < 8; c++) {
      const int8_t p = pos.board[r][c];
      if (p == EMPTY) continue;
      const bool white = isWhitePiece(p);
      const int type = pieceType(p);
      int val = kValues[type];
      if (type == 1) val += (white ? 6 - r : r - 1) * 10;
      if (type != 6) {
        if (r >= 3 && r <= 4 && c >= 3 && c <= 4) {
          val += 15;
        } else if (r >= 2 && r <= 5 && c >= 2 && c <= 5) {
          val += 5;
        }
      }
      score += white ? val : -val;
    }
  }
  return score;
}

void notation(const Move& m, char out[8]) {
  if (m.special == MOVE_CASTLE_KING) {
    strcpy(out, "O-O");
    return;
  }
  if (m.special == MOVE_CASTLE_QUEEN) {
    strcpy(out, "O-O-O");
    return;
  }
  static constexpr char kLetters[7] = {0, 0, 'R', 'N', 'B', 'Q', 'K'};
  const int type = pieceType(m.movedPiece);
  int i = 0;
  if (type >= 2 && type <= 6) out[i++] = kLetters[type];
  if (m.captured != EMPTY) {
    if (type == 1) out[i++] = static_cast<char>('a' + m.fc);
    out[i++] = 'x';
  }
  out[i++] = static_cast<char>('a' + m.tc);
  out[i++] = static_cast<char>('8' - m.tr);
  if (m.special == MOVE_PROMOTION && i <= 5) {
    out[i++] = '=';
    out[i++] = 'Q';
  }
  out[i] = '\0';
}

// =============================================================================
// Search
// =============================================================================

bool Searcher::timeUp() {
  if ((nodes_ & 2047) == 0 && limits_->poll) limits_->poll();
  if (!canAbort_ || !limits_->clockMs || (nodes_ & 255) != 0) return aborted_;
  if (limits_->clockMs() - start_ >= limits_->budgetMs) aborted_ = true;
  return aborted_;
}

int Searcher::quiesce(const Position& pos, int alpha, const int beta, const int ply, const int qdepth, const int sp) {
  nodes_++;
  if (timeUp()) return 0;
  const int stand = sideEval(pos);
  if (qdepth == 0 || stand >= beta) return stand;
  if (stand > alpha) alpha = stand;
  const int n = generateMoves(pos, &moves_[sp], kMoveStack - sp, true);
  const int stored = n < kMoveStack - sp ? n : kMoveStack - sp;
  orderMoves(&moves_[sp], stored);
  for (int i = 0; i < stored; i++) {
    Position next = pos;
    applyMove(next, moves_[sp + i]);
    const int score = -quiesce(next, -beta, -alpha, ply + 1, qdepth - 1, sp + stored);
    if (aborted_) return 0;
    if (score >= beta) return score;
    if (score > alpha) alpha = score;
  }
  return alpha;
}

int Searcher::negamax(const Position& pos, const int depth, int alpha, const int beta, const int ply, const int sp) {
  if (depth <= 0) return quiesce(pos, alpha, beta, ply, limits_->quiescence, sp);
  nodes_++;
  if (timeUp()) return 0;
  const int n = generateMoves(pos, &moves_[sp], kMoveStack - sp);
  const int stored = n < kMoveStack - sp ? n : kMoveStack - sp;
  if (stored == 0) return kingInCheck(pos, pos.whiteTurn) ? -(kMate - ply) : 0;
  orderMoves(&moves_[sp], stored);
  for (int i = 0; i < stored; i++) {
    Position next = pos;
    applyMove(next, moves_[sp + i]);
    const int score = -negamax(next, depth - 1, -beta, -alpha, ply + 1, sp + stored);
    if (aborted_) return 0;
    if (score >= beta) return score;
    if (score > alpha) alpha = score;
  }
  return alpha;
}

SearchResult Searcher::search(const Position& pos, const SearchLimits& limits) {
  SearchResult res;
  limits_ = &limits;
  nodes_ = 0;
  aborted_ = false;
  canAbort_ = false;
  start_ = limits.clockMs ? limits.clockMs() : 0;

  const int total = generateMoves(pos, moves_, kMaxRootMoves);
  const int n = total < kMaxRootMoves ? total : kMaxRootMoves;
  if (n == 0) return res;
  for (int i = 0; i < n; i++) {
    rootNoise_[i] =
        static_cast<int16_t>(limits.noise > 0 && limits.random ? limits.random(-limits.noise, limits.noise + 1) : 0);
  }
  orderMoves(moves_, n);
  res.best = moves_[0];

  int maxDepth = limits.maxDepth < 1 ? 1 : limits.maxDepth > kMaxDepth ? kMaxDepth : limits.maxDepth;
  for (int depth = 1; depth <= maxDepth; depth++) {
    canAbort_ = depth > 1;  // Depth 1 always completes, so there is always a move
    int alpha = -kInf;
    int bestIdx = -1;
    int bestScore = 0;
    for (int i = 0; i < n; i++) {
      Position next = pos;
      applyMove(next, moves_[i]);
      // Searching for score + noise > alpha, i.e. score > alpha - noise.
      const int floor = bestIdx < 0 ? -kInf : alpha - rootNoise_[i];
      const int score = -negamax(next, depth - 1, -kInf, -floor, 1, n);
      if (aborted_) break;
      if (bestIdx < 0 || score + rootNoise_[i] > alpha) {
        alpha = score + rootNoise_[i];
        bestIdx = i;
        bestScore = score;
      }
    }
    if (aborted_ || bestIdx < 0) break;
    res.best = moves_[bestIdx];
    res.depth = depth;
    res.score = bestScore;
    // Search the best move first next time (keeps its noise with it).
    const Move m = moves_[bestIdx];
    const int16_t noise = rootNoise_[bestIdx];
    for (int i = bestIdx; i > 0; i--) {
      moves_[i] = moves_[i - 1];
      rootNoise_[i] = rootNoise_[i - 1];
    }
    moves_[0] = m;
    rootNoise_[0] = noise;
    if (bestScore > kMate - 100 || bestScore < -(kMate - 100)) break;  // Mate found
  }
  res.nodes = nodes_;
  res.elapsedMs = limits.clockMs ? limits.clockMs() - start_ : 0;
  return res;
}

}  // namespace apps::chess

#endif  // CROSSFADE_AUDIO
