#pragma once

/**
 * Klondike Solitaire for CrossFade, played by touch.
 *
 * Adapted from SUMI's src/plugins/Solitaire.h (SUMI 0.6.4, https://github.com/psychoplath9450/SUMI) by
 * psychoplath9450. Copyright (c) 2025-2026 SUMI Contributors. MIT License; see NOTICE.
 * The rules are Klondike.h (via WriteInk's port). The page is CrossFade's own: full screen, Inter faces,
 * tap a pile to pick up its face-up run and tap another pile (or the foundations) to place it; tap the stock
 * to draw. Cards, suits and the card back are drawn (no artwork files). A saved game lives under
 * /.crosspoint/apps/solitaire/.
 *
 * Keys alone (8a, GameKeys.h), as the older button firmware's Solitaire (WriteInk, branch `picco`): a cursor on one
 * slot (the stock, the waste, the four foundations as one, or a pile), a heavy rounded frame round it. Left/Right step
 * through the slots in their order, Up goes from a pile to the slot above it and Down back; Confirm draws from the
 * stock, picks up and places as a tap there does; Back puts the cards back, then goes to the menu.
 */

#include <Arduino.h>
#include <I18n.h>
#include <Logging.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "Klondike.h"
#include "apps/App.h"
#include "apps/AppCanvas.h"
#include "apps/AppStorage.h"
#include "apps/GameKit.h"

namespace apps::solitaire {

using namespace apps::games;

constexpr const char* APP_ID = "solitaire";
constexpr const char* SAVE_FILE = "game.bin";
constexpr const char* SETTINGS_FILE = "settings.bin";

// Slots a tap can name: the top row, then the seven tableau piles.
constexpr int SLOT_STOCK = 0;
constexpr int SLOT_WASTE = 1;
constexpr int SLOT_FOUNDATION = 2;
constexpr int SLOT_PILE0 = 3;
static_assert(SLOT_STOCK == keys::kSlotStock && SLOT_WASTE == keys::kSlotWaste &&
                  SLOT_FOUNDATION == keys::kSlotFoundation && SLOT_PILE0 == keys::kSlotPile0,
              "the keys' cursor steps through the taps' slots");

class SolitaireApp final : public App {
 public:
  explicit SolitaireApp(AppCanvas& canvas) : d_(canvas) {}

  void init(const int, const int) override {
    computeLayout();
    hasSaved_ = storage::load(APP_ID, SAVE_FILE, &game_, sizeof(game_)) && game_.validate();
    if (!hasSaved_) game_ = Klondike();
    uint8_t hints = 1;
    if (storage::load(APP_ID, SETTINGS_FILE, &hints, sizeof(hints))) hints_ = hints != 0;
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
        if (held_ != kFromNone) {
          held_ = kFromNone;
        } else {
          openMenu();
        }
        return true;
      case Screen::Won:
        openMenu();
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
      case Screen::Won:
        if (id == kHitDialogA) newGame();
        else if (id == kHitDialogB) openMenu();
        return true;
      case Screen::Playing:
        return tapTable(x, y);
    }
    return false;
  }

  // Keys alone (GameKeys.h): the menu and the won dialog take a ring, the table a cursor.
  bool takesFocusKeys() const override { return true; }
  KeyResult focusKey(const ui::FocusKey& key) override {
    using K = ui::FocusKey::Kind;
    if (key.release) return KeyResult::None;
    if (help_.isOpen()) {
      if (key.kind == K::Back) return handleInput(AppButton::Back) ? KeyResult::Redraw : KeyResult::Close;
      return help_.key(key) ? KeyResult::Redraw : KeyResult::None;
    }
    if (screen_ != Screen::Playing) return pageResult(*this, pageKey(focus_, key, hits_), hits_);
    // Every key clears the note of a refused drop (the older firmware's handlePlaying()).
    const bool hadNote = status_ != nullptr;
    status_ = nullptr;
    if (key.kind == K::Back) return handleInput(AppButton::Back) ? KeyResult::Redraw : KeyResult::Close;
    if (key.kind == K::Confirm) {
      select(cursor_);
      return KeyResult::Redraw;
    }
    const int slot = keys::solitaireStep(cursor_, lastPile_, key.kind);
    if (slot == cursor_) return hadNote ? KeyResult::Redraw : KeyResult::None;
    cursor_ = slot;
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
        drawTable();
        break;
      case Screen::Won:
        drawTable();
        drawWon();
        break;
    }
    if (screen_ != Screen::Playing) ring(d_, focus_, hits_);
  }

 private:
  enum class Screen : uint8_t { Menu, Playing, Won };

  AppCanvas& d_;
  Klondike game_;
  Screen screen_ = Screen::Menu;
  bool hasSaved_ = false;
  int8_t held_ = kFromNone;
  const char* status_ = nullptr;  // a note in the bottom bar ("Can't place there")
  ScreenChange change_;
  Help help_;
  ui::HitTable hits_;
  bool hints_ = true;  // where the held card can go, in the bottom bar
  // Keys alone: the ring on the menu and the dialog; the cursor's slot on the table and the pile Up last left.
  keys::GameFocus focus_;
  int cursor_ = SLOT_PILE0;
  int lastPile_ = 0;

  // Layout
  int startX_ = 0, pitch_ = 0, cardW_ = 0, cardH_ = 0;
  int topY_ = 0, tableauY_ = 0;
  int strip_ = 0;    // visible height of a covered face-up card
  int downGap_ = 0;  // visible height of a covered face-down card
  int lift_ = 0;     // how far held cards rise out of their pile
  int barY_ = 0, barH_ = 0;

  void computeLayout() {
    const int gap = 6;
    cardW_ = (pageW() - 16 - (kPiles - 1) * gap) / kPiles;
    pitch_ = cardW_ + gap;
    startX_ = (pageW() - (kPiles * pitch_ - gap)) / 2;
    strip_ = 36;
    downGap_ = 12;
    cardH_ = cardW_ * 7 / 5;
    lift_ = 10;
    topY_ = kTop + 14;
    tableauY_ = topY_ + cardH_ + lift_ + 16;
    barH_ = 52;
    barY_ = pageH() - barH_ - 12;
  }

  // ==========================================================================
  // Game flow
  // ==========================================================================
  void newGame() {
    int8_t deck[52];
    for (int i = 0; i < 52; i++) deck[i] = static_cast<int8_t>(i);
    for (int i = 51; i > 0; i--) std::swap(deck[i], deck[random(i + 1)]);  // Fisher-Yates
    game_.deal(deck);
    held_ = kFromNone;
    status_ = nullptr;
    cursor_ = SLOT_PILE0;  // the keys' cursor on the first pile
    lastPile_ = 0;
    screen_ = Screen::Playing;
    storage::remove(APP_ID, SAVE_FILE);
    hasSaved_ = false;
  }

  void save() {
    if (storage::save(APP_ID, SAVE_FILE, &game_, sizeof(game_))) {
      hasSaved_ = true;
    } else {
      LOG_ERR("SOLITAIRE", "Save failed");
    }
  }

  void openMenu() {
    held_ = kFromNone;
    status_ = nullptr;
    if (screen_ == Screen::Playing) save();
    screen_ = Screen::Menu;
  }

  // Menu rows: [Continue], New game, Hints, How to play.
  enum class MenuItem : uint8_t { Continue, NewGame, Hints, HowTo };
  int menuCount() const { return hasSaved_ ? 4 : 3; }
  MenuItem menuItem(const int row) const { return static_cast<MenuItem>(hasSaved_ ? row : row + 1); }
  const char* menuLabel(const MenuItem item) const {
    switch (item) {
      case MenuItem::Continue:
        return tr(STR_GAME_CONTINUE);
      case MenuItem::NewGame:
        return tr(STR_GAME_NEW_GAME);
      case MenuItem::Hints:
        return hints_ ? tr(STR_GAME_SOLITAIRE_HINTS_ON) : tr(STR_GAME_SOLITAIRE_HINTS_OFF);
      case MenuItem::HowTo:
        return tr(STR_GAME_HOW_TO_PLAY);
    }
    return "";
  }

  bool tapMenu(const int id) {
    if (id < kHitRow || id >= kHitRow + menuCount()) return false;
    switch (menuItem(id - kHitRow)) {
      case MenuItem::Continue:
        held_ = kFromNone;
        status_ = nullptr;
        cursor_ = SLOT_PILE0;  // the keys' cursor on the first pile
        screen_ = Screen::Playing;
        break;
      case MenuItem::NewGame:
        newGame();
        break;
      case MenuItem::Hints: {
        hints_ = !hints_;
        const uint8_t hints = hints_ ? 1 : 0;
        storage::save(APP_ID, SETTINGS_FILE, &hints, sizeof(hints));
        break;
      }
      case MenuItem::HowTo:
        if (keysOnly()) {
          // 8a: the paragraphs on taps in the keys' words (GameKeys.h keysHowTo()).
          help_.open(keys::keysHowTo(tr(STR_GAME_SOLITAIRE_HOWTO),
                                     {{2, tr(STR_GAME_SOLITAIRE_HOWTO_DECK_KEYS)},
                                      {3, tr(STR_GAME_SOLITAIRE_HOWTO_PLAY_KEYS)}},
                                     4));
        } else {
          help_.open(tr(STR_GAME_SOLITAIRE_HOWTO));
        }
        break;
    }
    return true;
  }

  // The slot under a tap, or -1.
  int slotAt(const int x, const int y) const {
    if (y >= barY_) return -1;
    const int col = (x - (startX_ - (pitch_ - cardW_) / 2)) / pitch_;
    if (x < startX_ - (pitch_ - cardW_) / 2 || col < 0 || col >= kPiles) return -1;
    if (y < tableauY_ - lift_ - 8) {
      if (y < topY_ - lift_ - 8) return -1;
      if (col == 0) return SLOT_STOCK;
      if (col == 1) return SLOT_WASTE;
      if (col >= 3) return SLOT_FOUNDATION;
      return -1;
    }
    return SLOT_PILE0 + col;
  }

  bool tapTable(const int x, const int y) {
    status_ = nullptr;
    const int slot = slotAt(x, y);
    if (slot < 0) {
      if (held_ != kFromNone && y < barY_) held_ = kFromNone;  // a tap on bare cloth puts the cards back
      return true;
    }
    select(slot);
    return true;
  }

  void select(const int slot) {
    if (slot == SLOT_STOCK) {
      // Drawing drops anything held (a card can't go onto the stock).
      held_ = kFromNone;
      game_.drawFromStock();
      return;
    }
    if (slot == SLOT_WASTE) {
      if (held_ == kFromNone) {
        if (game_.wasteCount > 0) held_ = kFromWaste;
      } else if (held_ == kFromWaste) {
        held_ = kFromNone;  // put it back
      } else {
        refuseDrop();
      }
      return;
    }
    if (slot == SLOT_FOUNDATION) {
      if (held_ == kFromNone) return;
      if (!game_.moveToFoundation(held_)) {
        refuseDrop();
        return;
      }
      held_ = kFromNone;
      checkWin();
      return;
    }
    const int pile = slot - SLOT_PILE0;
    if (held_ == kFromNone) {
      if (game_.size[pile] > game_.faceDown[pile]) held_ = static_cast<int8_t>(pile);
      return;
    }
    if (held_ == pile) {
      held_ = kFromNone;  // put it back
      return;
    }
    if (!game_.moveToTableau(held_, pile)) {
      refuseDrop();
      return;
    }
    held_ = kFromNone;
  }

  // An illegal drop keeps the cards in hand and says why nothing moved.
  void refuseDrop() { status_ = tr(STR_GAME_SOLITAIRE_CANT_PLACE); }

  void checkWin() {
    if (!game_.won()) return;
    screen_ = Screen::Won;
    storage::remove(APP_ID, SAVE_FILE);
    hasSaved_ = false;
  }

  // ==========================================================================
  // Drawing
  // ==========================================================================
  void drawMenu() {
    header(d_, tr(STR_GAME_BACK));
    int y = pageTitle(d_, kTop, tr(STR_GAME_SOLITAIRE)) + 18;
    // The four suits, as on an empty table.
    const int icon = 56;
    const int iconGap = 28;
    const int rowW = 4 * icon + 3 * iconGap;
    for (int s = 0; s < 4; s++) {
      drawSuit(s, (pageW() - rowW) / 2 + s * (icon + iconGap) + icon / 2, y + icon / 2, icon);
    }
    y += icon + 36;
    for (int i = 0; i < menuCount(); i++) y = menuRow(d_, hits_, kHitRow + i, y, menuLabel(menuItem(i)));
  }

  int slotX(const int col) const { return startX_ + col * pitch_; }

  void drawTable() {
    char caption[32];
    snprintf(caption, sizeof(caption), tr(STR_GAME_SOLITAIRE_MOVES_FORMAT), game_.moves);
    header(d_, tr(STR_GAME_MENU), caption);
    // Top row: stock, waste, gap, four foundations.
    const int stockX = slotX(0);
    const int wasteX = slotX(1);
    if (game_.stockCount > 0) {
      drawCardBack(stockX, topY_);
    } else {
      drawEmptyPile(stockX, topY_);
      if (game_.wasteCount > 0) {
        // Turn-over mark: an open ring.
        const int r = cardW_ / 4;
        d_.drawCircle(stockX + cardW_ / 2, topY_ + cardH_ / 2, r, GxEPD_BLACK);
        d_.drawCircle(stockX + cardW_ / 2, topY_ + cardH_ / 2, r - 1, GxEPD_BLACK);
      }
    }
    if (game_.wasteCount > 0) {
      const bool held = held_ == kFromWaste;
      const int y = held ? topY_ - lift_ : topY_;
      if (held && game_.wasteCount > 1) drawCardFace(game_.waste[game_.wasteCount - 2], wasteX, topY_, true);
      drawCardFace(game_.waste[game_.wasteCount - 1], wasteX, y, true);
      if (held) drawHeldFrame(wasteX, y, cardH_);
    } else {
      drawEmptyPile(wasteX, topY_);
    }
    for (int s = 0; s < 4; s++) {
      const int x = slotX(3 + s);
      if (game_.foundationTop[s] >= 0) {
        drawCardFace(s * 13 + game_.foundationTop[s], x, topY_, true);
      } else {
        drawEmptyPile(x, topY_);
        drawSuit(s, x + cardW_ / 2, topY_ + cardH_ / 2, cardW_ / 2);
      }
    }
    if (cursorShown() && (cursor_ == SLOT_STOCK || cursor_ == SLOT_WASTE)) {
      const int top = cursor_ == SLOT_WASTE && held_ == kFromWaste ? topY_ - lift_ : topY_;
      drawFocus(slotX(cursor_), top, cardW_, topY_ + cardH_ - top);
    } else if (cursorShown() && cursor_ == SLOT_FOUNDATION) {
      drawFocus(slotX(3), topY_, 4 * pitch_ - (pitch_ - cardW_), cardH_);
    }
    for (int p = 0; p < kPiles; p++) drawPile(p);
    if (status_) {
      drawBar(status_, -1, nullptr);
    } else if (held_ != kFromNone) {
      drawHoldingBar();
    }
  }

  // Squeeze a tall pile into the space above the bar.
  void pileSpacing(const int pile, int& downGap, int& upGap) const {
    const int avail = barY_ - 8 - tableauY_;
    const int down = game_.faceDown[pile];
    const int up = std::max(0, game_.size[pile] - down - 1);
    downGap = downGap_;
    upGap = strip_;
    if (down * downGap + up * upGap + cardH_ <= avail) return;
    downGap = std::min(downGap_, 4);
    if (up > 0) upGap = std::max(8, std::min(strip_, (avail - cardH_ - down * downGap) / up));
  }

  void drawPile(const int pile) {
    const int x = slotX(pile);
    const bool focused = cursorShown() && cursor_ == SLOT_PILE0 + pile;
    if (game_.size[pile] == 0) {
      drawEmptyPile(x, tableauY_);
      if (focused) drawFocus(x, tableauY_, cardW_, cardH_);
      return;
    }
    int downGap, upGap;
    pileSpacing(pile, downGap, upGap);
    const bool held = held_ == pile;
    const int lift = held ? lift_ : 0;
    int y = tableauY_;
    int heldTop = -1;
    for (int i = 0; i < game_.size[pile]; i++) {
      const bool last = i == game_.size[pile] - 1;
      if (i < game_.faceDown[pile]) {
        drawCardBack(x, y);
        y += downGap;
        continue;
      }
      if (heldTop < 0) heldTop = y - lift;
      drawCardFace(game_.tableau[pile][i], x, y - lift, last);
      if (!last) y += upGap;
    }
    if (held) drawHeldFrame(x, heldTop, y - lift + cardH_ - heldTop);
    if (focused) {
      const int top = heldTop >= 0 ? std::min(tableauY_, heldTop) : tableauY_;
      drawFocus(x, top, cardW_, y - lift + cardH_ - top);
    }
  }

  // Keys alone: the cursor is drawn while a game is played.
  bool cursorShown() const { return screen_ == Screen::Playing && keysOnly(); }

  // The keys' cursor (the older firmware's): a heavy rounded frame a pixel clear of the cards' own edge.
  void drawFocus(const int x, const int y, const int w, const int h) {
    for (int i = 0; i < 4; i++) {
      d_.drawRoundRect(x - 5 + i, y - 5 + i, w + 10 - 2 * i, h + 10 - 2 * i, 9 - i, GxEPD_BLACK);
    }
  }

  // --- Cards ---

  static const char* rankName(const int rank) {
    static constexpr const char* RANKS[] = {"A", "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K"};
    return RANKS[rank];
  }

  // White card with a rounded 2 px edge.
  void drawCardBlank(const int x, const int y) {
    const int r = 6;
    d_.fillRoundRect(x, y, cardW_, cardH_, r, GxEPD_BLACK);
    d_.fillRoundRect(x + 2, y + 2, cardW_ - 4, cardH_ - 4, r - 2, GxEPD_WHITE);
  }

  // Rank and small suit along the top strip (seen when covered); full: the large suit below, on the
  // uncovered card.
  void drawCardFace(const int card, const int x, const int y, const bool full) {
    drawCardBlank(x, y);
    const cf::Face f = cf::face::rowTitle();
    cf::text(d_.gfx(), f, x + 6, cf::baseline(f, y + 4), rankName(rankOf(card)), cf::kInk);
    const int small = 16;
    drawSuit(suitOf(card), x + cardW_ - 6 - small / 2, y + 7 + small / 2, small);
    if (full) {
      const int big = cardW_ * 3 / 5;
      const int top = y + 34;
      drawSuit(suitOf(card), x + cardW_ / 2, top + (y + cardH_ - top) / 2, big);
    }
  }

  // Face down: the card edge round a light dither.
  void drawCardBack(const int x, const int y) {
    drawCardBlank(x, y);
    cf::fill(d_.gfx(), x + 5, y + 5, cardW_ - 10, cardH_ - 10, cf::kLight);
  }

  // An empty pile: a dashed outline.
  void drawEmptyPile(const int x, const int y) {
    constexpr int kDash = 5;
    for (int k = 0; k < cardW_; k += 2 * kDash) {
      const int len = std::min(kDash, cardW_ - k);
      d_.fillRect(x + k, y, len, 2, GxEPD_BLACK);
      d_.fillRect(x + k, y + cardH_ - 2, len, 2, GxEPD_BLACK);
    }
    for (int k = 0; k < cardH_; k += 2 * kDash) {
      const int len = std::min(kDash, cardH_ - k);
      d_.fillRect(x, y + k, 2, len, GxEPD_BLACK);
      d_.fillRect(x + cardW_ - 2, y + k, 2, len, GxEPD_BLACK);
    }
  }

  // Cards in hand: lifted, with a 3 px frame.
  void drawHeldFrame(const int x, const int y, const int h) {
    for (int i = 1; i <= 3; i++) d_.drawRoundRect(x - i, y - i, cardW_ + 2 * i, h + 2 * i, 6 + i, GxEPD_BLACK);
  }

  // --- Suits: drawn shapes, solid for spades and clubs, outlined for the
  // red suits. s is the height; (cx, cy) the centre. ---

  void fillSuitShape(const int suit, const int cx, const int cy, const int s, const bool color) {
    if (s < 4) return;
    const int top = cy - s / 2;
    const int bottom = top + s - 1;
    switch (suit) {
      case 0: {  // Spade: an upside-down heart on a flared stem
        const int r = s * 27 / 100;
        const int ly = top + s * 58 / 100;
        const int lx = s / 2 - r;
        d_.fillCircle(cx - lx, ly, r, color);
        d_.fillCircle(cx + lx, ly, r, color);
        d_.fillTriangle(cx, top, cx - s / 2 + 1, ly - r / 3, cx + s / 2 - 1, ly - r / 3, color);
        d_.fillTriangle(cx, ly, cx - s / 5, bottom, cx + s / 5, bottom, color);
        break;
      }
      case 1: {  // Heart
        const int r = s * 27 / 100;
        const int ly = top + r;
        const int lx = s / 2 - r;
        d_.fillCircle(cx - lx, ly, r, color);
        d_.fillCircle(cx + lx, ly, r, color);
        d_.fillTriangle(cx - s / 2 + 1, ly + r / 3, cx + s / 2 - 1, ly + r / 3, cx, bottom, color);
        break;
      }
      case 2: {  // Diamond
        const int hw = s * 38 / 100;
        d_.fillTriangle(cx, top, cx - hw, cy, cx + hw, cy, color);
        d_.fillTriangle(cx, bottom, cx - hw, cy, cx + hw, cy, color);
        break;
      }
      default: {  // Club: three leaves on a flared stem
        const int r = s * 23 / 100;
        const int my = top + s * 55 / 100;
        d_.fillCircle(cx, top + r, r, color);
        d_.fillCircle(cx - s / 2 + r, my, r, color);
        d_.fillCircle(cx + s / 2 - r, my, r, color);
        d_.fillCircle(cx, my - r / 3, r * 3 / 4, color);
        d_.fillTriangle(cx, my - r / 2, cx - s / 5, bottom, cx + s / 5, bottom, color);
        break;
      }
    }
  }

  // Is (px, py) inside the heart (suit 1) or diamond (suit 2) that
  // fillSuitShape draws at height s round (cx, cy)?
  static bool inRedSuit(const int suit, const int cx, const int cy, const int s, const int px, const int py) {
    const int top = cy - s / 2;
    const int bottom = top + s - 1;
    if (suit == 2) {
      const float hw = s * 38 / 100.0f;
      const float hh = (bottom - top) / 2.0f;
      return std::abs(px - cx) / hw + std::abs(py - (top + hh)) / hh <= 1.0f;
    }
    const int r = s * 27 / 100;
    const int ly = top + r;
    const int lx = s / 2 - r;
    for (const int ox : {cx - lx, cx + lx}) {
      if ((px - ox) * (px - ox) + (py - ly) * (py - ly) <= r * r) return true;
    }
    // The point of the heart: a triangle from the lobes down to (cx, bottom).
    const int ty = ly + r / 3;
    if (py < ty || py > bottom) return false;
    const float half = (s / 2 - 1) * static_cast<float>(bottom - py) / std::max(1, bottom - ty);
    return std::abs(px - cx) <= half;
  }

  // Hearts and diamonds are outlined: every pixel of the shape within
  // `stroke` of its edge (an exact erosion, so the notch of the heart stays
  // a clean line). The shape is first sampled once into a 1-bit mask.
  void drawHollowSuit(const int suit, const int cx, const int cy, int s, const bool color) {
    constexpr int kMaxSide = 120;
    s = std::min(s, kMaxSide - 2);
    if (s < 4) return;
    const int stroke = std::max(2, s / 9);
    const int side = s + 2;  // One pixel of outside on each edge
    const int x0 = cx - s / 2 - 1;
    const int y0 = cy - s / 2 - 1;
    uint8_t mask[kMaxSide * kMaxSide / 8] = {};
    const auto at = [&](const int x, const int y) -> bool {
      if (x < 0 || y < 0 || x >= side || y >= side) return false;
      const int i = y * side + x;
      return (mask[i >> 3] >> (i & 7)) & 1;
    };
    for (int y = 0; y < side; y++) {
      for (int x = 0; x < side; x++) {
        if (inRedSuit(suit, cx, cy, s, x0 + x, y0 + y)) mask[(y * side + x) >> 3] |= 1 << ((y * side + x) & 7);
      }
    }
    for (int y = 0; y < side; y++) {
      for (int x = 0; x < side; x++) {
        if (!at(x, y)) continue;
        bool edge = false;
        for (int dy = -stroke; dy <= stroke && !edge; dy++) {
          for (int dx = -stroke; dx <= stroke; dx++) {
            if (dx * dx + dy * dy <= stroke * stroke && !at(x + dx, y + dy)) {
              edge = true;
              break;
            }
          }
        }
        if (edge) d_.drawPixel(x0 + x, y0 + y, color);
      }
    }
  }

  // Black suits (spades, clubs) solid, red suits (hearts, diamonds) outlined.
  void drawSuit(const int suit, const int cx, const int cy, const int s, const bool color = GxEPD_BLACK) {
    if (suit == 1 || suit == 2)
      drawHollowSuit(suit, cx, cy, s, color);
    else
      fillSuitShape(suit, cx, cy, s, color);
  }

  // --- The bar under the table: what is held and where it can go, or why a drop failed. ---

  void drawHoldingBar() {
    int base = -1;
    int last = -1;
    if (held_ == kFromWaste) {
      base = last = game_.topCard(kFromWaste);
    } else if (held_ >= 0 && game_.size[held_] > 0) {
      base = game_.tableau[held_][game_.faceDown[held_]];
      last = game_.topCard(held_);
    }
    if (base < 0) return;
    char rule[48];
    const int rank = rankOf(base);
    if (rank == 12) {
      snprintf(rule, sizeof(rule), "%s", tr(STR_GAME_SOLITAIRE_GOES_ON_EMPTY));
    } else if (rank == 0) {
      snprintf(rule, sizeof(rule), "%s", tr(STR_GAME_SOLITAIRE_GOES_ON_FOUNDATION));
    } else {
      snprintf(rule, sizeof(rule),
               isRed(base) ? tr(STR_GAME_SOLITAIRE_GOES_ON_BLACK) : tr(STR_GAME_SOLITAIRE_GOES_ON_RED),
               rankName(rank + 1));
    }
    // With hints off the bar still shows what is held, not where it goes.
    drawBar(tr(STR_GAME_SOLITAIRE_HOLDING), base, hints_ ? rule : nullptr, last != base ? last : -1);
  }

  // A framed bar: `lead`, then optionally the card `card` (rank and suit), a dash and the card `to`, and
  // " · rule". The rule is dropped when the line would not fit.
  void drawBar(const char* lead, const int card, const char* rule, const int to = -1) {
    const GfxRenderer& r = d_.gfx();
    const cf::Face f = cf::face::rowLabel();
    const int base = centredBase(f, barY_, barH_);
    const int suitH = 18;
    const int space = 8;
    const auto chipW = [&](const int c) { return c < 0 ? 0 : cf::textWidth(r, f, rankName(rankOf(c))) + 4 + suitH; };
    const int dashW = cf::textWidth(r, f, "-");
    const int cardsW = card < 0 ? 0 : space + chipW(card) + (to >= 0 ? space + dashW + space + chipW(to) : 0);
    char tail[64] = "";
    if (rule) snprintf(tail, sizeof(tail), "  \xC2\xB7  %s", rule);
    const int w = pageW() - 2 * kSide;
    int total = cf::textWidth(r, f, lead) + cardsW;
    if (rule && total + cf::textWidth(r, f, tail) <= w - 24) total += cf::textWidth(r, f, tail);
    else tail[0] = '\0';
    cf::frame(r, kSide, barY_, w, barH_, 2);
    int x = kSide + std::max(12, (w - total) / 2);
    x += cf::text(r, f, x, base, lead, cf::kInk);
    const auto chip = [&](const int c) {
      x += cf::text(r, f, x, base, rankName(rankOf(c)), cf::kInk) + 4;
      drawSuit(suitOf(c), x + suitH / 2, base - suitH / 2 + 2, suitH);
      x += suitH;
    };
    if (card >= 0) {
      x += space;
      chip(card);
      if (to >= 0) {
        x += space;
        x += cf::text(r, f, x, base, "-", cf::kInk) + space;
        chip(to);
      }
    }
    if (tail[0]) cf::text(r, f, x, base, tail, cf::kInk);
  }

  void drawWon() {
    char stats[32];
    snprintf(stats, sizeof(stats), tr(STR_GAME_SOLITAIRE_MOVES_FORMAT), game_.moves);
    dialog(d_, hits_, 400, tr(STR_GAME_SOLITAIRE_WIN), stats, nullptr, tr(STR_GAME_NEW_GAME), tr(STR_GAME_MENU));
  }
};

}  // namespace apps::solitaire
