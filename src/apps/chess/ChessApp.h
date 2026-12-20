#pragma once

/**
 * Chess against the AI for CrossFade, played by touch.
 *
 * Adapted from SUMI's src/plugins/ChessGame.h (SUMI 0.6.4, https://github.com/psychoplath9450/SUMI) by
 * psychoplath9450. Copyright (c) 2025-2026 SUMI Contributors. MIT License; see NOTICE.
 * Rules and AI: ChessEngine.h/.cpp (legal AI moves, castling, en passant, promotion to a queen, a bounded
 * search). Pieces: ChessPieces.h, drawn from the Noto Sans Symbols 2 chess glyphs (SIL OFL 1.1, see NOTICE).
 * The page is CrossFade's own: full screen, Inter faces, the board across the width, finely dithered dark
 * squares. Tap one of your pieces (its moves show as dots, captures as rings), then a dot to move; tap the
 * piece again to put it down. The computer's move runs on a later tick after "thinking" has been drawn.
 * Saves under /.crosspoint/apps/chess/.
 *
 * Fixes kept from the WriteInk port: undo restores the whole position before your last move; a game saved
 * while the AI was to move resumes with the AI's move; bare kings (or one minor piece) are a draw.
 * Left out of the touch version: the settings page (board style, show-legal-moves and last-move switches,
 * the statistics) and the in-game menu; the difficulty and your colour are chosen on the New game page.
 *
 * Keys alone (8a, GameKeys.h), as the older button firmware's Chess (WriteInk, branch `picco`): a cursor on the
 * board, starting on your king's square, moved by the direction keys as they point on the board as drawn (seen from
 * Black too), stopping at the edges, and hidden while the computer thinks; Confirm picks up a piece and moves it;
 * Back puts it down, then goes to the menu. Undo, under the board, is a press of Down from the bottom row away (the
 * older firmware had it in its in-game menu); Up comes back. On the New game page the colour is one stop of the ring
 * and Confirm turns it (the older firmware's "Play as" row).
 */

#include <Arduino.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

#include "ChessEngine.h"
#include "ChessPieces.h"
#include "apps/App.h"
#include "apps/AppBitmap.h"
#include "apps/AppCanvas.h"
#include "apps/AppStorage.h"
#include "apps/GameKit.h"
#include "util/TaskWatchdog.h"

namespace apps::chess {

using namespace apps::games;

constexpr const char* APP_ID = "chess";
constexpr const char* SAVE_FILE = "game.bin";
constexpr const char* SETTINGS_FILE = "settings.bin";

enum Difficulty : uint8_t { DIFF_BEGINNER = 1, DIFF_INTERMEDIATE = 2, DIFF_ADVANCED = 3 };

// AI strength per difficulty. Depth in plies; quiescence = extra capture-only plies at the leaves; noise =
// SUMI's random score spread. Advanced stops deepening after kAiBudgetMs and plays the deepest completed
// search (always at least depth 1).
struct AiLevel {
  int depth;
  int quiescence;
  int noise;
};
constexpr AiLevel kAiLevels[] = {{1, 0, 50}, {2, 2, 20}, {4, 2, 3}};
constexpr uint32_t kAiBudgetMs = 3000;

inline const char* difficultyName(const int diff) {
  switch (diff) {
    case DIFF_BEGINNER:
      return tr(STR_GAME_CHESS_BEGINNER);
    case DIFF_ADVANCED:
      return tr(STR_GAME_CHESS_ADVANCED);
    default:
      return tr(STR_GAME_CHESS_INTERMEDIATE);
  }
}

struct ChessSettings {
  static constexpr uint32_t kMagic = 0x43485345;  // "CHSE"
  uint32_t magic = kMagic;
  uint8_t difficulty = DIFF_INTERMEDIATE;
  bool playerBlack = false;  // the colour chosen last time on the New game page
  uint8_t reserved[16] = {};
};

constexpr int kHistoryMax = 50;

// The saved game (and the undo snapshot).
struct ChessGameState {
  static constexpr uint32_t kMagic = 0x43484733;  // "CHG3"
  uint32_t magic = kMagic;
  Position pos;
  bool playerIsWhite = false;
  uint8_t difficulty = DIFF_INTERMEDIATE;
  int16_t moveNum = 1;
  Move lastMove;
  int8_t whiteCaptured[16] = {};  // pieces White has taken
  int8_t blackCaptured[16] = {};
  uint8_t whiteCapturedCount = 0;
  uint8_t blackCapturedCount = 0;
  char history[kHistoryMax][8] = {};
  uint8_t historyCount = 0;
  uint16_t historyDropped = 0;  // older plies scrolled out of history
  uint8_t reserved[8] = {};
};

class ChessApp final : public App {
 public:
  explicit ChessApp(AppCanvas& canvas) : d_(canvas) {}

  void init(const int, const int) override {
    searcher_ = makeUniqueNoThrow<Searcher>();
    if (!searcher_) LOG_ERR("CHESS", "No memory for the AI (%u bytes)", static_cast<unsigned>(sizeof(Searcher)));
    if (!storage::load(APP_ID, SETTINGS_FILE, &settings_, sizeof(settings_)) ||
        settings_.magic != ChessSettings::kMagic) {
      settings_ = ChessSettings();
    }
    settings_.difficulty = std::clamp<uint8_t>(settings_.difficulty, DIFF_BEGINNER, DIFF_ADVANCED);
    hasSaved_ = storage::exists(APP_ID, SAVE_FILE);
    screen_ = Screen::MainMenu;
  }

  void exit() override {
    if (screen_ == Screen::Playing && !gameOver_) saveGame();
  }

  bool fullScreen() const override { return true; }
  bool wantsTouch() const override { return true; }
  bool keyConfirm() const override { return false; }
  bool takeFullRefresh() override {
    if (help_.isOpen()) return change_.take(0);
    switch (screen_) {
      case Screen::MainMenu:
      case Screen::NewGame:
        return change_.take(0);
      case Screen::Playing:
        return change_.take(gameOver_ ? 2 : 1);
    }
    return false;
  }

  bool handleInput(const AppButton btn) override {
    if (btn != AppButton::Back) return true;
    if (help_.isOpen()) {
      help_.back();
      return true;
    }
    switch (screen_) {
      case Screen::MainMenu:
        return false;
      case Screen::NewGame:
        screen_ = Screen::MainMenu;
        return true;
      case Screen::Playing:
        if (hasSel_) {
          clearSelection();  // Back first puts the piece down, then leaves
          return true;
        }
        if (!gameOver_) saveGame();
        aiState_ = AiState::Idle;
        screen_ = Screen::MainMenu;
        return true;
    }
    return true;
  }

  // The computer's turn, in two polls: the first redraws with "thinking", the second (once that frame is
  // drawn) searches and plays the move.
  bool tick() override {
    switch (aiState_) {
      case AiState::Idle:
        return false;
      case AiState::Requested:
        aiState_ = AiState::Showing;
        thinkingDrawn_ = false;
        return true;
      case AiState::Showing:
        if (!thinkingDrawn_) return false;
        playAiMove();
        aiState_ = AiState::Idle;
        return true;
    }
    return false;
  }

  bool handleTouch(const AppTouch kind, const int x, const int y) override {
    if (kind != AppTouch::Tap) return false;
    const ui::Hit* hit = hits_.find(x, y);
    const int id = hit ? hit->id : -1;
    if (help_.isOpen()) {
      help_.tap(id);
      return true;
    }
    switch (screen_) {
      case Screen::MainMenu:
        return tapMainMenu(id);
      case Screen::NewGame:
        return tapNewGame(id);
      case Screen::Playing:
        return tapPlaying(id, x, y);
    }
    return false;
  }

  // Keys alone (GameKeys.h): the menus and the game-over dialog take a ring, the board a cursor.
  bool takesFocusKeys() const override { return true; }
  KeyResult focusKey(const ui::FocusKey& key) override {
    using K = ui::FocusKey::Kind;
    if (key.release) return KeyResult::None;
    if (key.kind == K::Back && (!searcher_ || help_.isOpen() || screen_ == Screen::Playing)) {
      undoFocused_ = false;
      return handleInput(AppButton::Back) ? KeyResult::Redraw : KeyResult::Close;
    }
    if (!searcher_) return KeyResult::None;
    if (help_.isOpen()) return help_.key(key) ? KeyResult::Redraw : KeyResult::None;
    if (screen_ == Screen::Playing && !gameOver_) return boardKey(key);
    const keys::GameFocus::Act act = pageKey(focus_, key, hits_);
    if (act.kind == keys::GameFocus::Act::Kind::Tap && act.id == kHitColour) {
      newGamePlayerWhite_ = !newGamePlayerWhite_;  // the older firmware's "Play as" row
      return KeyResult::Redraw;
    }
    return pageResult(*this, act, hits_);
  }

  void draw() override {
    clearPage(d_);
    hits_.clear();
    if (!searcher_) {
      header(d_, tr(STR_GAME_BACK));
      statusLine(d_, 300, 60, tr(STR_GAME_NO_MEMORY));
      return;
    }
    if (help_.isOpen()) {
      help_.draw(d_, hits_);
      return;
    }
    focus_.begin(static_cast<int>(screen_) * 2 + (screen_ == Screen::Playing && gameOver_ ? 1 : 0));
    switch (screen_) {
      case Screen::MainMenu:
        drawMainMenu();
        break;
      case Screen::NewGame:
        drawNewGame();
        break;
      case Screen::Playing:
        drawPlaying();
        if (aiState_ == AiState::Showing) thinkingDrawn_ = true;
        break;
    }
    if (screen_ != Screen::Playing || gameOver_) ring(d_, focus_, hits_);
  }

 private:
  enum class Screen : uint8_t { MainMenu, NewGame, Playing };
  enum class AiState : uint8_t { Idle, Requested, Showing };
  enum class Result : uint8_t { None, Checkmate, Stalemate, NoMaterial };

  // Hit ids: the board, Undo, and the New game page's segments and difficulty rows.
  static constexpr int kHitUndo = 300;
  static constexpr int kHitColour = 310;  // + 0 White, 1 Black
  static constexpr int kHitDiff = 320;    // + 1..3
  static constexpr int kHitStart = 330;

  static constexpr int kCell = 58;
  static int boardX() { return (pageW() - 8 * kCell) / 2; }  // the board centred on the screen
  static constexpr int kBoardY = kTop + 12;
  static constexpr int kCapturedY = kBoardY + 8 * kCell + 14;

  AppCanvas& d_;
  std::unique_ptr<Searcher> searcher_;
  ChessSettings settings_;
  ChessGameState game_;
  ChessGameState undo_;
  bool canUndo_ = false;
  bool hasSaved_ = false;

  Screen screen_ = Screen::MainMenu;
  bool newGamePlayerWhite_ = true;
  uint8_t newGameDifficulty_ = DIFF_INTERMEDIATE;

  // Play state (derived from game_.pos after every move)
  int curR_ = 6, curC_ = 4;
  int selR_ = -1, selC_ = -1;
  bool hasSel_ = false;
  bool validMoves_[8][8] = {};
  bool inCheck_ = false;
  bool gameOver_ = false;
  Result result_ = Result::None;
  bool playerLost_ = false;
  AiState aiState_ = AiState::Idle;
  bool thinkingDrawn_ = false;
  ScreenChange change_;
  Help help_;
  ui::HitTable hits_;
  keys::GameFocus focus_;
  bool undoFocused_ = false;  // keys alone: the ring is on Undo rather than the cursor on the board

  // Keys alone, on the board (the older firmware's handlePlaying()); nothing while the computer thinks.
  KeyResult boardKey(const ui::FocusKey& key) {
    using K = ui::FocusKey::Kind;
    if (aiState_ != AiState::Idle || !playerToMove()) return KeyResult::None;
    const bool undoShown = canUndo_;  // drawn while the game runs and the computer does not think
    if (!undoShown) undoFocused_ = false;
    if (undoFocused_) {
      if (key.kind == K::Up) {
        undoFocused_ = false;
        return KeyResult::Redraw;
      }
      if (key.kind != K::Confirm) return KeyResult::None;
      undoFocused_ = false;
      performUndo();
      return KeyResult::Redraw;
    }
    if (key.kind == K::Confirm) {
      selectSquare();
      return KeyResult::Redraw;
    }
    // Down at the bottom row: to Undo, on a press (a held key stops at the edge).
    if (key.kind == K::Down && undoShown && !key.repeat && keys::chessOnBottomRow(curR_, game_.playerIsWhite)) {
      undoFocused_ = true;
      return KeyResult::Redraw;
    }
    return keys::chessMove(curR_, curC_, game_.playerIsWhite, key.kind) ? KeyResult::Redraw : KeyResult::None;
  }

  // ==========================================================================
  // Persistence
  // ==========================================================================
  void saveSettings() { storage::save(APP_ID, SETTINGS_FILE, &settings_, sizeof(settings_)); }

  void saveGame() {
    if (storage::save(APP_ID, SAVE_FILE, &game_, sizeof(game_))) {
      hasSaved_ = true;
    } else {
      LOG_ERR("CHESS", "Save failed");
    }
  }

  void deleteSavedGame() {
    storage::remove(APP_ID, SAVE_FILE);
    hasSaved_ = false;
  }

  bool loadGame() {
    ChessGameState loaded;
    if (!storage::load(APP_ID, SAVE_FILE, &loaded, sizeof(loaded)) || loaded.magic != ChessGameState::kMagic ||
        !loaded.pos.valid()) {
      deleteSavedGame();
      return false;
    }
    // Clamp everything that indexes an array.
    loaded.difficulty = std::clamp<uint8_t>(loaded.difficulty, DIFF_BEGINNER, DIFF_ADVANCED);
    loaded.whiteCapturedCount = std::min<uint8_t>(loaded.whiteCapturedCount, 16);
    loaded.blackCapturedCount = std::min<uint8_t>(loaded.blackCapturedCount, 16);
    loaded.historyCount = std::min<uint8_t>(loaded.historyCount, kHistoryMax);
    for (auto& entry : loaded.history) entry[7] = '\0';
    if (loaded.lastMove.fr < 0 || loaded.lastMove.fr > 7 || loaded.lastMove.fc < 0 || loaded.lastMove.fc > 7 ||
        loaded.lastMove.tr < 0 || loaded.lastMove.tr > 7 || loaded.lastMove.tc < 0 || loaded.lastMove.tc > 7) {
      loaded.lastMove = Move();
    }
    game_ = loaded;
    canUndo_ = false;
    startPlaying();
    return true;
  }

  // ==========================================================================
  // Game flow
  // ==========================================================================
  bool playerToMove() const { return game_.pos.whiteTurn == game_.playerIsWhite; }

  void setupNewGame() {
    game_ = ChessGameState();
    game_.pos.setStart();
    game_.playerIsWhite = newGamePlayerWhite_;
    game_.difficulty = newGameDifficulty_;
    canUndo_ = false;
    deleteSavedGame();
    startPlaying();
  }

  // Shared by new and loaded games: state derived from the position, the AI to move if it is its turn.
  void startPlaying() {
    // The keys' cursor on your king's square (touch moves it to each tap).
    curR_ = keys::chessStartRow(game_.playerIsWhite);
    curC_ = keys::kChessStartCol;
    undoFocused_ = false;
    clearSelection();
    gameOver_ = false;
    result_ = Result::None;
    updateGameState();
    aiState_ = (!gameOver_ && !playerToMove()) ? AiState::Requested : AiState::Idle;
    screen_ = Screen::Playing;
  }

  void clearSelection() {
    hasSel_ = false;
    selR_ = selC_ = -1;
    memset(validMoves_, 0, sizeof(validMoves_));
  }

  void updateGameState() {
    const Position& pos = game_.pos;
    inCheck_ = kingInCheck(pos, pos.whiteTurn);
    if (!hasLegalMove(pos)) {
      gameOver_ = true;
      result_ = inCheck_ ? Result::Checkmate : Result::Stalemate;
    } else if (insufficientMaterial(pos)) {
      gameOver_ = true;
      result_ = Result::NoMaterial;
    }
    // The side to move is the one mated.
    playerLost_ = result_ == Result::Checkmate && playerToMove();
  }

  // Notation, captured pieces, the move itself, then game-over bookkeeping.
  void playMove(const Move& move) {
    if (game_.historyCount == kHistoryMax) {
      memmove(game_.history[0], game_.history[1], sizeof(game_.history[0]) * (kHistoryMax - 1));
      game_.historyCount--;
      game_.historyDropped++;
    }
    notation(move, game_.history[game_.historyCount++]);
    if (move.captured != EMPTY) {
      if (isWhitePiece(move.movedPiece)) {
        if (game_.whiteCapturedCount < 16) game_.whiteCaptured[game_.whiteCapturedCount++] = move.captured;
      } else if (game_.blackCapturedCount < 16) {
        game_.blackCaptured[game_.blackCapturedCount++] = move.captured;
      }
    }
    applyMove(game_.pos, move);
    if (game_.pos.whiteTurn) game_.moveNum++;
    game_.lastMove = move;
    updateGameState();
    if (gameOver_) deleteSavedGame();
  }

  void playPlayerMove(const Move& move) {
    undo_ = game_;
    canUndo_ = true;
    clearSelection();
    playMove(move);
    if (gameOver_) return;
    saveGame();
    aiState_ = AiState::Requested;
  }

  static uint32_t clockMs() { return millis(); }
  static long randomRange(const long lo, const long hi) { return lo + random(hi - lo); }
  // Called every 2048 nodes (~0.1 s on the ESP32-C3): lets the idle task
  // run and feeds the watchdog during a long search.
  static void pollDuringSearch() {
    resetTaskWatchdogIfSubscribed();
    vTaskDelay(1);
  }

  void playAiMove() {
    if (gameOver_ || playerToMove()) return;
    if (!searcher_) {
      LOG_ERR("CHESS", "AI unavailable (no memory)");
      return;
    }
    const AiLevel& level = kAiLevels[game_.difficulty - DIFF_BEGINNER];
    SearchLimits limits;
    limits.maxDepth = level.depth;
    limits.quiescence = level.quiescence;
    limits.noise = level.noise;
    limits.budgetMs = kAiBudgetMs;
    limits.clockMs = clockMs;
    limits.poll = pollDuringSearch;
    limits.random = randomRange;
    const SearchResult res = searcher_->search(game_.pos, limits);
    LOG_INF("CHESS", "AI depth %d/%d, %u nodes, %u ms", res.depth, level.depth, static_cast<unsigned>(res.nodes),
            static_cast<unsigned>(res.elapsedMs));
    if (!res.best.valid()) return;
    playMove(res.best);
    if (!gameOver_) saveGame();
  }

  void performUndo() {
    if (!canUndo_) return;
    game_ = undo_;
    canUndo_ = false;
    clearSelection();
    gameOver_ = false;
    result_ = Result::None;
    updateGameState();
    saveGame();
  }

  void selectPiece(const int r, const int c) {
    memset(validMoves_, 0, sizeof(validMoves_));
    Move moves[32];
    const int n = std::min(movesFrom(game_.pos, r, c, moves, 32), 32);
    for (int i = 0; i < n; i++) validMoves_[moves[i].tr][moves[i].tc] = true;
    selR_ = r;
    selC_ = c;
    hasSel_ = true;
  }

  void selectSquare() {
    if (!hasSel_) {
      const int8_t piece = game_.pos.board[curR_][curC_];
      if (piece == EMPTY || isWhitePiece(piece) != game_.playerIsWhite) return;
      selectPiece(curR_, curC_);
      return;
    }
    if (curR_ == selR_ && curC_ == selC_) {
      clearSelection();
      return;
    }
    if (validMoves_[curR_][curC_]) {
      Move moves[32];
      const int n = std::min(movesFrom(game_.pos, selR_, selC_, moves, 32), 32);
      for (int i = 0; i < n; i++) {
        if (moves[i].tr == curR_ && moves[i].tc == curC_) {
          playPlayerMove(moves[i]);
          return;
        }
      }
      return;
    }
    const int8_t piece = game_.pos.board[curR_][curC_];
    if (piece != EMPTY && isWhitePiece(piece) == game_.playerIsWhite) selectPiece(curR_, curC_);
  }

  // ==========================================================================
  // Taps
  // ==========================================================================
  int displayRow(const int r) const { return game_.playerIsWhite ? r : 7 - r; }
  int displayCol(const int c) const { return game_.playerIsWhite ? c : 7 - c; }

  bool tapMainMenu(const int id) {
    // Rows: [Continue], New game, How to play.
    const int count = hasSaved_ ? 3 : 2;
    if (id < kHitRow || id >= kHitRow + count) return false;
    const int row = id - kHitRow + (hasSaved_ ? 0 : 1);  // 0 Continue, 1 New game, 2 How to play
    if (row == 0) {
      if (!loadGame()) hasSaved_ = false;
    } else if (row == 1) {
      newGamePlayerWhite_ = !settings_.playerBlack;
      newGameDifficulty_ = settings_.difficulty;
      screen_ = Screen::NewGame;
    } else {
      if (keysOnly()) {
        // 8a: the paragraphs on taps in the keys' words (GameKeys.h keysHowTo()).
        help_.open(keys::keysHowTo(tr(STR_GAME_CHESS_HOWTO), {{2, tr(STR_GAME_CHESS_HOWTO_PLAY_KEYS)}}, 4));
      } else {
        help_.open(tr(STR_GAME_CHESS_HOWTO));
      }
    }
    return true;
  }

  bool tapNewGame(const int id) {
    if (id == kHitColour || id == kHitColour + 1) {
      newGamePlayerWhite_ = id == kHitColour;
    } else if (id > kHitDiff && id <= kHitDiff + 3) {
      newGameDifficulty_ = static_cast<uint8_t>(id - kHitDiff);
    } else if (id == kHitStart) {
      settings_.difficulty = newGameDifficulty_;
      settings_.playerBlack = !newGamePlayerWhite_;
      saveSettings();
      setupNewGame();
    } else {
      return false;
    }
    return true;
  }

  bool tapPlaying(const int id, const int x, const int y) {
    if (gameOver_) {
      if (id == kHitDialogA) {
        newGamePlayerWhite_ = !settings_.playerBlack;
        newGameDifficulty_ = settings_.difficulty;
        screen_ = Screen::NewGame;
      } else if (id == kHitDialogB) {
        screen_ = Screen::MainMenu;
      }
      return true;
    }
    if (aiState_ != AiState::Idle) return false;
    if (id == kHitUndo) {
      performUndo();
      return true;
    }
    if (x < boardX() || y < kBoardY || x >= boardX() + 8 * kCell || y >= kBoardY + 8 * kCell) return false;
    curC_ = displayCol((x - boardX()) / kCell);
    curR_ = displayRow((y - kBoardY) / kCell);
    selectSquare();
    return true;
  }

  // ==========================================================================
  // Drawing
  // ==========================================================================
  void drawPiece(const int x, const int y, const int8_t piece, const int size, const bool halo = true) {
    const int type = pieceType(piece);
    if (type < 1 || type > 6 || size < 4) return;
    const bool large = size >= PIECE_BOX_LARGE || size >= PIECE_BOX_SMALL * 3 / 2;
    const PieceArt& art = large ? PIECES_LARGE[type] : PIECES_SMALL[type];
    const int box = large ? PIECE_BOX_LARGE : PIECE_BOX_SMALL;
    const uint8_t* ink = isWhitePiece(piece) ? art.line : art.body;
    if (size >= box) {
      const int ox = x + (size - box) / 2;
      const int oy = y + (size - box) / 2;
      if (halo || isWhitePiece(piece)) d_.drawBitmap(ox, oy, art.halo, box, box, GxEPD_WHITE);
      d_.drawBitmap(ox, oy, ink, box, box, GxEPD_BLACK);
      return;
    }
    // Smaller than the art: scaled down (nearest neighbour).
    if (halo || isWhitePiece(piece)) drawBitmapScaled(d_, x, y, art.halo, box, box, size, size, GxEPD_WHITE);
    drawBitmapScaled(d_, x, y, ink, box, box, size, size, GxEPD_BLACK);
  }

  void drawMainMenu() {
    header(d_, tr(STR_GAME_BACK));
    int y = pageTitle(d_, kTop, tr(STR_GAME_CHESS)) + 20;
    // A white king and a black queen as the title art.
    drawPiece(pageW() / 2 - 54 - 14, y, W_KING, PIECE_BOX_LARGE);
    drawPiece(pageW() / 2 + 14, y, B_QUEEN, PIECE_BOX_LARGE);
    y += PIECE_BOX_LARGE + 36;
    if (hasSaved_) y = menuRow(d_, hits_, kHitRow, y, tr(STR_GAME_CONTINUE), tr(STR_GAME_CHESS_CONTINUE_DESC));
    y = menuRow(d_, hits_, kHitRow + (hasSaved_ ? 1 : 0), y, tr(STR_GAME_NEW_GAME), tr(STR_GAME_CHESS_NEW_GAME_DESC));
    menuRow(d_, hits_, kHitRow + (hasSaved_ ? 2 : 1), y, tr(STR_GAME_HOW_TO_PLAY));
  }

  void drawNewGame() {
    header(d_, tr(STR_GAME_BACK));
    int y = pageTitle(d_, kTop, tr(STR_GAME_NEW_GAME)) + 12;
    y = label(d_, y, tr(STR_GAME_CHESS_PLAY_AS));
    const char* colours[2] = {tr(STR_GAME_CHESS_WHITE), tr(STR_GAME_CHESS_BLACK)};
    int segX[3] = {};
    ui::segmented(d_.gfx(), kSide, y, pageW() - 2 * kSide, kRowH, colours, 2, newGamePlayerWhite_ ? 0 : 1,
                  cf::face::bodyStrong(), segX, false, /*mirror=*/false);
    hits_.add(segX[0], y, segX[1] - segX[0], kRowH, kHitColour);
    hits_.add(segX[1], y, segX[2] - segX[1], kRowH, kHitColour + 1);
    focus_.join(kHitColour, 2);  // keys alone: one stop, Confirm turns it
    y += kRowH + 22;
    y = label(d_, y, tr(STR_GAME_CHESS_DIFFICULTY));
    const char* descs[] = {tr(STR_GAME_CHESS_BEGINNER_DESC), tr(STR_GAME_CHESS_INTERMEDIATE_DESC),
                           tr(STR_GAME_CHESS_ADVANCED_DESC)};
    for (int i = 1; i <= 3; i++) {
      y = menuRow(d_, hits_, kHitDiff + i, y, difficultyName(i), descs[i - 1], newGameDifficulty_ == i);
    }
    y += 6;
    button(d_, hits_, kHitStart, kSide, y, pageW() - 2 * kSide, kRowH, tr(STR_GAME_CHESS_START), true);
  }

  void drawPlaying() {
    const int8_t* aiCapt = game_.playerIsWhite ? game_.blackCaptured : game_.whiteCaptured;
    const int aiCount = game_.playerIsWhite ? game_.blackCapturedCount : game_.whiteCapturedCount;
    const int8_t* myCapt = game_.playerIsWhite ? game_.whiteCaptured : game_.blackCaptured;
    const int myCount = game_.playerIsWhite ? game_.whiteCapturedCount : game_.blackCapturedCount;

    char status[64];
    if (gameOver_) {
      snprintf(status, sizeof(status), "%s", resultText());
    } else {
      const char* format = aiState_ != AiState::Idle ? tr(STR_GAME_CHESS_STATUS_THINKING)
                           : inCheck_                ? tr(STR_GAME_CHESS_STATUS_CHECK)
                                                     : tr(STR_GAME_CHESS_STATUS_YOUR_MOVE);
      snprintf(status, sizeof(status), format, game_.moveNum);
    }
    header(d_, tr(STR_GAME_MENU), status);
    drawBoard();
    drawCapturedRow(kCapturedY, tr(STR_GAME_CHESS_YOU_TOOK), myCapt, myCount);
    drawCapturedRow(kCapturedY + 38, tr(STR_GAME_CHESS_AI_TOOK), aiCapt, aiCount);
    if (canUndo_ && !gameOver_ && aiState_ == AiState::Idle) {
      button(d_, hits_, kHitUndo, kSide, kCapturedY + 38 + 56, pageW() - 2 * kSide, kButtonH, tr(STR_GAME_CHESS_UNDO), false);
      if (keysOnly() && undoFocused_) ringAround(d_, kSide, kCapturedY + 38 + 56, pageW() - 2 * kSide, kButtonH);
    }
    if (gameOver_) {
      dialog(d_, hits_, 330, resultText(), resultReason(), nullptr, tr(STR_GAME_NEW_GAME), tr(STR_GAME_MENU));
    }
  }

  // "You took: ..." under the board's left edge, the pieces at their small size.
  void drawCapturedRow(const int y, const char* label, const int8_t* pieces, const int count) {
    const GfxRenderer& r = d_.gfx();
    const cf::Face f = cf::face::note();
    const int base = centredBase(f, y, 30);
    int x = boardX();
    x += cf::text(r, f, x, base, label, cf::kInk) + 8;
    if (count == 0) {
      cf::text(r, f, x, base, tr(STR_GAME_CHESS_NONE), cf::kInk);
      return;
    }
    const int step = PIECE_BOX_SMALL * 3 / 4;
    for (int i = 0; i < count && x + PIECE_BOX_SMALL <= pageW(); i++) {
      drawPiece(x, y + (30 - PIECE_BOX_SMALL) / 2, pieces[i], PIECE_BOX_SMALL, false);
      x += step;
    }
  }

  const char* resultText() const {
    switch (result_) {
      case Result::Checkmate:
        return playerLost_ ? tr(STR_GAME_CHESS_YOU_LOSE) : tr(STR_GAME_CHESS_YOU_WIN);
      case Result::Stalemate:
      case Result::NoMaterial:
        return tr(STR_GAME_CHESS_DRAW);
      case Result::None:
        break;
    }
    return "";
  }

  const char* resultReason() const {
    switch (result_) {
      case Result::Checkmate:
        return tr(STR_GAME_CHESS_CHECKMATE);
      case Result::Stalemate:
        return tr(STR_GAME_CHESS_STALEMATE);
      case Result::NoMaterial:
        return tr(STR_GAME_CHESS_NO_MATERIAL);
      case Result::None:
        break;
    }
    return "";
  }

  void drawBoard() {
    const int cs = kCell;
    for (int dr = 0; dr < 8; dr++) {
      for (int dc = 0; dc < 8; dc++) {
        const int r = displayRow(dr);
        const int c = displayCol(dc);
        const int x = boardX() + dc * cs;
        const int y = kBoardY + dr * cs;
        const bool dark = (r + c) % 2 == 1;
        const bool selected = hasSel_ && r == selR_ && c == selC_;
        if (selected) {
          d_.fillRect(x, y, cs, cs, GxEPD_BLACK);
        } else if (dark) {
          cf::fill(d_.gfx(), x, y, cs, cs, cf::kLight);
        }
        if (!selected && game_.lastMove.valid() &&
            ((r == game_.lastMove.fr && c == game_.lastMove.fc) ||
             (r == game_.lastMove.tr && c == game_.lastMove.tc))) {
          drawCorners(x, y, GxEPD_BLACK);
        }
        const int8_t piece = game_.pos.board[r][c];
        if (piece != EMPTY) drawPiece(x, y, piece, cs);
        if (validMoves_[r][c]) {
          const int cx = x + cs / 2;
          const int cy = y + cs / 2;
          if (piece != EMPTY) {
            // Capture: a ring around the target.
            const int ring = cs / 2 - 2;
            d_.drawCircle(cx, cy, ring, GxEPD_BLACK);
            d_.drawCircle(cx, cy, ring - 1, GxEPD_WHITE);
            d_.drawCircle(cx, cy, ring - 2, GxEPD_BLACK);
          } else {
            const int rr = std::max(5, cs / 6);
            d_.fillCircle(cx, cy, rr + 2, GxEPD_WHITE);
            d_.fillCircle(cx, cy, rr, GxEPD_BLACK);
          }
        }
      }
    }
    cf::frame(d_.gfx(), boardX() - 2, kBoardY - 2, 8 * cs + 4, 8 * cs + 4, 2);
    // Keys alone: the cursor, while it is your move (the older firmware's), not while the ring is on Undo.
    if (keysOnly() && !gameOver_ && aiState_ == AiState::Idle && !undoFocused_) {
      const bool onBlack = hasSel_ && curR_ == selR_ && curC_ == selC_;
      boardCursor(d_, boardX() + displayCol(curC_) * cs, kBoardY + displayRow(curR_) * cs, cs, onBlack);
    }
  }

  // SUMI's last-move marker: corner brackets.
  void drawCorners(const int x, const int y, const bool ink) {
    const int m = 2;
    const int len = kCell / 4;
    const int cs = kCell;
    for (int t = 0; t < 2; t++) {
      d_.drawFastHLine(x + m, y + m + t, len, ink);
      d_.drawFastVLine(x + m + t, y + m, len, ink);
      d_.drawFastHLine(x + cs - m - len, y + m + t, len, ink);
      d_.drawFastVLine(x + cs - m - 1 - t, y + m, len, ink);
      d_.drawFastHLine(x + m, y + cs - m - 1 - t, len, ink);
      d_.drawFastVLine(x + m + t, y + cs - m - len, len, ink);
      d_.drawFastHLine(x + cs - m - len, y + cs - m - 1 - t, len, ink);
      d_.drawFastVLine(x + cs - m - 1 - t, y + cs - m - len, len, ink);
    }
  }
};

}  // namespace apps::chess
