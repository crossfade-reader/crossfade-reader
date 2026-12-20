#pragma once

/**
 * Checkers for CrossFade, played by touch.
 *
 * Adapted from SUMI's src/plugins/Checkers.h (SUMI 0.6.4, https://github.com/psychoplath9450/SUMI) by
 * psychoplath9450. Copyright (c) 2025-2026 SUMI Contributors. MIT License; see NOTICE.
 * The rules are CheckersRules.h (mandatory capture, chains end on crowning, game over only for the side to
 * move: fixes to SUMI's). The page is CrossFade's own: full screen, Inter faces, the board across the width.
 * Tap one of your pieces (its legal squares get dots), then the square to move to. The AI is SUMI's: a random
 * legal move. A saved game lives under /.crosspoint/apps/checkers/.
 *
 * Keys alone (8a, GameKeys.h), as the older button firmware's Checkers (WriteInk, branch `picco`): a cursor on the
 * board (a heavy frame inside its square, kept in the save's cursorR/cursorC) moved by the direction keys, stopping
 * at the edges; Confirm picks up the piece under it and puts it on the square (as the taps); Back puts the piece
 * down, then goes to the menu.
 */

#include <Arduino.h>
#include <I18n.h>
#include <Logging.h>

#include <algorithm>

#include "CheckersRules.h"
#include "apps/App.h"
#include "apps/AppCanvas.h"
#include "apps/AppStorage.h"
#include "apps/GameKit.h"

namespace apps::checkers {

using namespace apps::games;

constexpr const char* APP_ID = "checkers";
constexpr const char* SAVE_FILE = "game.bin";

struct CheckersSave {
  static constexpr uint32_t kMagic = 0x43484B31;  // "CHK1"
  uint32_t magic = kMagic;
  Board board;
  int8_t cursorR = 5, cursorC = 0;  // the keys' cursor (touch readers leave it as it is)
  int8_t chainR = -1, chainC = -1;  // piece in the middle of a multi-jump
  int8_t aiFromR = -1, aiFromC = -1, aiToR = -1, aiToC = -1;
  uint8_t reserved[8] = {};
};

class CheckersApp final : public App {
 public:
  explicit CheckersApp(AppCanvas& canvas) : d_(canvas) {}

  void init(const int, const int) override {
    hasSaved_ = storage::load(APP_ID, SAVE_FILE, &game_, sizeof(game_)) && game_.magic == CheckersSave::kMagic &&
                game_.board.valid();
    if (hasSaved_) clampLoaded();
    screen_ = Screen::Menu;
  }

  void exit() override {
    if (screen_ == Screen::Playing) save();
  }

  bool fullScreen() const override { return true; }
  bool wantsTouch() const override { return true; }
  bool keyConfirm() const override { return false; }
  bool takeFullRefresh() override {
    return change_.take(help_.isOpen() ? 0 : static_cast<uint8_t>(screen_) + 1);
  }

  bool handleInput(const AppButton btn) override {
    if (btn != AppButton::Back) return true;
    if (help_.isOpen()) {
      help_.back();
      return true;
    }
    switch (screen_) {
      case Screen::Menu:
        return false;
      case Screen::Playing:
        if (selR_ >= 0 && game_.chainR < 0) {
          selR_ = selC_ = -1;  // Back first puts the piece down, then leaves
          return true;
        }
        save();
        selR_ = selC_ = -1;
        screen_ = Screen::Menu;
        return true;
      case Screen::Over:
        screen_ = Screen::Menu;
        return true;
    }
    return true;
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
      case Screen::Menu:
        return tapMenu(id);
      case Screen::Over:
        if (id == kHitDialogA) newGame();
        else if (id == kHitDialogB) screen_ = Screen::Menu;
        return true;
      case Screen::Playing:
        return tapBoard(x, y);
    }
    return false;
  }

  // Keys alone (GameKeys.h): the menu and the game-over dialog take a ring, the board a cursor.
  bool takesFocusKeys() const override { return true; }
  KeyResult focusKey(const ui::FocusKey& key) override {
    using K = ui::FocusKey::Kind;
    if (key.release) return KeyResult::None;
    if (help_.isOpen()) {
      if (key.kind == K::Back) return handleInput(AppButton::Back) ? KeyResult::Redraw : KeyResult::Close;
      return help_.key(key) ? KeyResult::Redraw : KeyResult::None;
    }
    if (screen_ != Screen::Playing) return pageResult(*this, pageKey(focus_, key, hits_), hits_);
    if (key.kind == K::Back) return handleInput(AppButton::Back) ? KeyResult::Redraw : KeyResult::Close;
    if (key.kind == K::Confirm) {
      select(game_.cursorR, game_.cursorC);
      return KeyResult::Redraw;
    }
    int r = game_.cursorR;
    int c = game_.cursorC;
    if (!keys::moveOnBoard(r, c, 8, 8, key.kind)) return KeyResult::None;
    game_.cursorR = static_cast<int8_t>(r);
    game_.cursorC = static_cast<int8_t>(c);
    return KeyResult::Redraw;
  }

  void draw() override {
    clearPage(d_);
    hits_.clear();
    if (help_.isOpen()) {
      help_.draw(d_, hits_);
      return;
    }
    focus_.begin(static_cast<int>(screen_));
    switch (screen_) {
      case Screen::Menu:
        drawMenu();
        break;
      case Screen::Playing:
        drawPlaying();
        break;
      case Screen::Over:
        header(d_, tr(STR_GAME_MENU));
        drawBoard();
        dialog(d_, hits_, 330, playerWon_ ? tr(STR_GAME_CHECKERS_YOU_WIN) : tr(STR_GAME_CHECKERS_YOU_LOSE), nullptr,
               nullptr, tr(STR_GAME_NEW_GAME), tr(STR_GAME_MENU));
        break;
    }
    if (screen_ != Screen::Playing) ring(d_, focus_, hits_);
  }

 private:
  enum class Screen : uint8_t { Menu, Playing, Over };
  static constexpr int kCell = 58;
  static int boardX() { return (pageW() - 8 * kCell) / 2; }  // the board centred on the screen
  static constexpr int kBoardY = kTop + 14;

  AppCanvas& d_;
  CheckersSave game_;
  Screen screen_ = Screen::Menu;
  bool hasSaved_ = false;
  bool playerWon_ = false;
  int selR_ = -1, selC_ = -1;
  ScreenChange change_;
  Help help_;
  ui::HitTable hits_;
  keys::GameFocus focus_;

  void clampLoaded() {
    const auto clamp8 = [](int8_t& v, const int8_t lo) {
      v = static_cast<int8_t>(std::max<int>(lo, std::min<int>(7, v)));
    };
    clamp8(game_.cursorR, 0);
    clamp8(game_.cursorC, 0);
    for (int8_t* v : {&game_.chainR, &game_.chainC, &game_.aiFromR, &game_.aiFromC, &game_.aiToR, &game_.aiToC}) {
      clamp8(*v, -1);
    }
    if (game_.chainR < 0 || game_.chainC < 0 || !isPlayer(game_.board.cells[game_.chainR][game_.chainC])) {
      game_.chainR = game_.chainC = -1;
    }
  }

  void newGame() {
    game_ = CheckersSave();
    game_.board.reset();
    selR_ = selC_ = -1;
    screen_ = Screen::Playing;
    storage::remove(APP_ID, SAVE_FILE);
    hasSaved_ = false;
  }

  void save() {
    if (storage::save(APP_ID, SAVE_FILE, &game_, sizeof(game_))) {
      hasSaved_ = true;
    } else {
      LOG_ERR("CHECKERS", "Save failed");
    }
  }

  void endGame(const bool playerWon) {
    playerWon_ = playerWon;
    screen_ = Screen::Over;
    selR_ = selC_ = -1;
    storage::remove(APP_ID, SAVE_FILE);
    hasSaved_ = false;
  }

  // Menu rows: [Continue], New game, How to play.
  enum class MenuItem : uint8_t { Continue, NewGame, HowTo };
  int menuCount() const { return hasSaved_ ? 3 : 2; }
  MenuItem menuItem(const int row) const { return static_cast<MenuItem>(hasSaved_ ? row : row + 1); }
  static const char* menuLabel(const MenuItem item) {
    switch (item) {
      case MenuItem::Continue:
        return tr(STR_GAME_CONTINUE);
      case MenuItem::NewGame:
        return tr(STR_GAME_NEW_GAME);
      case MenuItem::HowTo:
        return tr(STR_GAME_HOW_TO_PLAY);
    }
    return "";
  }

  bool tapMenu(const int id) {
    if (id < kHitRow || id >= kHitRow + menuCount()) return false;
    switch (menuItem(id - kHitRow)) {
      case MenuItem::Continue:
        // A saved chain keeps its piece selected.
        selR_ = game_.chainR;
        selC_ = game_.chainC;
        screen_ = Screen::Playing;
        break;
      case MenuItem::NewGame:
        newGame();
        break;
      case MenuItem::HowTo:
        if (keysOnly()) {
          // 8a: the paragraphs on taps in the keys' words (GameKeys.h keysHowTo()).
          help_.open(keys::keysHowTo(tr(STR_GAME_CHECKERS_HOWTO), {{3, tr(STR_GAME_CHECKERS_HOWTO_PLAY_KEYS)}}, 4));
        } else {
          help_.open(tr(STR_GAME_CHECKERS_HOWTO));
        }
        break;
    }
    return true;
  }

  bool tapBoard(const int x, const int y) {
    if (x < boardX() || y < kBoardY || x >= boardX() + 8 * kCell || y >= kBoardY + 8 * kCell) return false;
    select((y - kBoardY) / kCell, (x - boardX()) / kCell);
    return true;
  }

  void select(const int r, const int c) {
    if (selR_ < 0) {
      if (isPlayer(game_.board.cells[r][c])) {
        selR_ = r;
        selC_ = c;
      }
      return;
    }
    if (r == selR_ && c == selC_ && game_.chainR < 0) {
      selR_ = selC_ = -1;  // tap the piece again to put it down
      return;
    }
    const Step step{static_cast<int8_t>(selR_), static_cast<int8_t>(selC_), static_cast<int8_t>(r),
                    static_cast<int8_t>(c)};
    if (!game_.board.isLegal(true, step, game_.chainR, game_.chainC)) {
      // Mid-chain the piece stays selected; otherwise pick another piece.
      if (game_.chainR < 0) {
        const bool own = isPlayer(game_.board.cells[r][c]);
        selR_ = own ? r : -1;
        selC_ = own ? c : -1;
      }
      return;
    }
    const StepResult res = game_.board.apply(step);
    if (game_.board.chainContinues(step, res)) {
      game_.chainR = step.tr;
      game_.chainC = step.tc;
      selR_ = step.tr;
      selC_ = step.tc;
      return;
    }
    game_.chainR = game_.chainC = -1;
    selR_ = selC_ = -1;
    if (!game_.board.hasMove(false)) {
      endGame(true);
      return;
    }
    aiTurn();
    if (!game_.board.hasMove(true)) endGame(false);
    else save();
  }

  // SUMI's AI: a random legal move (captures are mandatory, so a random capture when one exists), then random
  // follow-up jumps.
  void aiTurn() {
    Step steps[48];
    int n = std::min(game_.board.legalSteps(false, steps, 48), 48);
    if (n == 0) return;
    Step step = steps[random(n)];
    game_.aiFromR = step.fr;
    game_.aiFromC = step.fc;
    StepResult res = game_.board.apply(step);
    while (game_.board.chainContinues(step, res)) {
      n = std::min(game_.board.legalSteps(false, steps, 48, step.tr, step.tc), 48);
      if (n == 0) break;
      step = steps[random(n)];
      res = game_.board.apply(step);
    }
    game_.aiToR = step.tr;
    game_.aiToC = step.tc;
  }

  // ==========================================================================
  // Drawing
  // ==========================================================================
  void drawMenu() {
    header(d_, tr(STR_GAME_BACK));
    int y = pageTitle(d_, kTop, tr(STR_GAME_CHECKERS)) + 20;
    // A black king and a white man as the title art.
    const int r = 42;
    drawPiece(pageW() / 2 - r - 14, y + r, r, C_BLACK_K);
    drawPiece(pageW() / 2 + r + 14, y + r, r, C_RED);
    y += 2 * r + 36;
    for (int i = 0; i < menuCount(); i++) y = menuRow(d_, hits_, kHitRow + i, y, menuLabel(menuItem(i)));
  }

  void drawPlaying() {
    const char* status = game_.chainR >= 0               ? tr(STR_GAME_CHECKERS_KEEP_JUMPING)
                         : game_.board.sideCanJump(true) ? tr(STR_GAME_CHECKERS_MUST_JUMP)
                                                         : tr(STR_GAME_CHECKERS_YOUR_TURN);
    header(d_, tr(STR_GAME_MENU), status);
    drawBoard();
    int mine = 0;
    int theirs = 0;
    for (const auto& row : game_.board.cells) {
      for (const uint8_t p : row) {
        mine += isPlayer(p) ? 1 : 0;
        theirs += isAI(p) ? 1 : 0;
      }
    }
    char counts[48];
    snprintf(counts, sizeof(counts), tr(STR_GAME_CHECKERS_COUNTS_FORMAT), mine, theirs);
    statusLine(d_, kBoardY + 8 * kCell + 14, 40, counts);
    const cf::Face f = cf::face::note();
    // What to do next: tap on a touch reader, choose with the keys on one without a touchscreen (8a).
    const char* hint = selR_ < 0
                           ? (keysOnly() ? tr(STR_GAME_CHECKERS_TAP_PIECE_KEYS) : tr(STR_GAME_CHECKERS_TAP_PIECE))
                           : (keysOnly() ? tr(STR_GAME_CHECKERS_TAP_SQUARE_KEYS) : tr(STR_GAME_CHECKERS_TAP_SQUARE));
    cf::textCenter(d_.gfx(), f, pageW() / 2, cf::baseline(f, kBoardY + 8 * kCell + 62), hint, cf::kInk,
                   pageW() - 2 * kSide);
  }

  bool isTarget(const int r, const int c) const {
    if (selR_ < 0 || std::abs(r - selR_) != std::abs(c - selC_)) return false;
    const Step step{static_cast<int8_t>(selR_), static_cast<int8_t>(selC_), static_cast<int8_t>(r),
                    static_cast<int8_t>(c)};
    return game_.board.isLegal(true, step, game_.chainR, game_.chainC);
  }

  void drawBoard() {
    const int cs = kCell;
    const bool playing = screen_ == Screen::Playing;
    for (int r = 0; r < 8; r++) {
      for (int c = 0; c < 8; c++) {
        const int x = boardX() + c * cs;
        const int y = kBoardY + r * cs;
        const bool selected = playing && r == selR_ && c == selC_;
        if (selected) {
          d_.fillRect(x, y, cs, cs, GxEPD_BLACK);
        } else if ((r + c) % 2 == 1) {
          cf::fill(d_.gfx(), x, y, cs, cs, cf::kLight);
        }
        const uint8_t p = game_.board.cells[r][c];
        if (p != C_EMPTY) {
          drawPiece(x + cs / 2, y + cs / 2, cs * 2 / 5, p);
          if (r == game_.aiToR && c == game_.aiToC) drawCorners(x, y, cs);
        } else if (r == game_.aiFromR && c == game_.aiFromC) {
          // Where the AI's last move started: an empty ring.
          d_.fillCircle(x + cs / 2, y + cs / 2, cs / 6 + 1, GxEPD_WHITE);
          d_.drawCircle(x + cs / 2, y + cs / 2, cs / 6, GxEPD_BLACK);
          d_.drawCircle(x + cs / 2, y + cs / 2, cs / 6 - 1, GxEPD_BLACK);
        }
        if (playing && p == C_EMPTY && isTarget(r, c)) drawTargetDot(x, y, cs);
      }
    }
    cf::frame(d_.gfx(), boardX() - 2, kBoardY - 2, 8 * cs + 4, 8 * cs + 4, 2);
    // Keys alone: the cursor.
    if (playing && keysOnly()) {
      const bool onSelected = game_.cursorR == selR_ && game_.cursorC == selC_;
      boardCursor(d_, boardX() + game_.cursorC * cs, kBoardY + game_.cursorR * cs, cs, onSelected);
    }
  }

  // A legal target: a black dot in a white ring, readable on any square.
  void drawTargetDot(const int x, const int y, const int cell) {
    const int r = std::max(5, cell / 6);
    d_.fillCircle(x + cell / 2, y + cell / 2, r + 2, GxEPD_WHITE);
    d_.fillCircle(x + cell / 2, y + cell / 2, r, GxEPD_BLACK);
  }

  // A piece of radius R centred on (cx, cy), on a white halo so it reads on
  // any square: black = solid with a white inner ring, white = white with a
  // double black ring; kings carry a crown.
  void drawPiece(const int cx, const int cy, const int R, const uint8_t p) {
    const bool black = isAI(p);
    const int ri = R * 7 / 10;
    const int stroke = std::max(2, R / 12);
    d_.fillCircle(cx, cy, R + 3, GxEPD_WHITE);
    d_.fillCircle(cx, cy, R, GxEPD_BLACK);
    if (black) {
      d_.fillCircle(cx, cy, ri, GxEPD_WHITE);
      d_.fillCircle(cx, cy, ri - stroke, GxEPD_BLACK);
    } else {
      d_.fillCircle(cx, cy, R - 3, GxEPD_WHITE);
      d_.fillCircle(cx, cy, ri, GxEPD_BLACK);
      d_.fillCircle(cx, cy, ri - stroke, GxEPD_WHITE);
    }
    if (isKing(p)) drawCrown(cx, cy + 1, std::max(8, (ri - stroke) * 3 / 2), black ? GxEPD_WHITE : GxEPD_BLACK);
  }

  // A three-pointed crown w wide, centred on (cx, cy).
  void drawCrown(const int cx, const int cy, const int w, const bool color) {
    const int h = w * 5 / 8;
    const int x0 = cx - w / 2;
    const int x1 = x0 + w - 1;
    const int y0 = cy - h / 2;
    const int band = y0 + h * 3 / 5;  // Where the points start
    const int shoulder = y0 + h / 4;
    const int ball = std::max(2, w / 9);
    d_.fillRect(x0, band, w, y0 + h - band, color);
    d_.fillTriangle(x0, shoulder, x0, band, x0 + w * 3 / 10, band, color);
    d_.fillTriangle(x0 + w * 3 / 10, band, cx, y0, x1 - w * 3 / 10, band, color);
    d_.fillTriangle(x1, shoulder, x1, band, x1 - w * 3 / 10, band, color);
    d_.fillCircle(x0, shoulder - ball + 1, ball, color);
    d_.fillCircle(cx, y0 - ball + 1, ball, color);
    d_.fillCircle(x1, shoulder - ball + 1, ball, color);
  }

  // The AI's last move ended here: corner brackets.
  void drawCorners(const int x, const int y, const int cs) {
    const int len = cs / 4;
    const int m = 2;
    for (int t = 0; t < 2; t++) {
      d_.drawFastHLine(x + m, y + m + t, len, GxEPD_BLACK);
      d_.drawFastVLine(x + m + t, y + m, len, GxEPD_BLACK);
      d_.drawFastHLine(x + cs - m - len, y + m + t, len, GxEPD_BLACK);
      d_.drawFastVLine(x + cs - m - 1 - t, y + m, len, GxEPD_BLACK);
      d_.drawFastHLine(x + m, y + cs - m - 1 - t, len, GxEPD_BLACK);
      d_.drawFastVLine(x + m + t, y + cs - m - len, len, GxEPD_BLACK);
      d_.drawFastHLine(x + cs - m - len, y + cs - m - 1 - t, len, GxEPD_BLACK);
      d_.drawFastVLine(x + cs - m - 1 - t, y + cs - m - len, len, GxEPD_BLACK);
    }
  }
};

}  // namespace apps::checkers
