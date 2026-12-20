#pragma once

/**
 * Word Search for CrossFade, played by touch. Puzzles are generated on the device from the themed word lists
 * in WordSearchThemes.h and a random seed, so they never run out and a saved game is only (theme, level,
 * seed, found words).
 *
 * Origin: WriteInk's Word Search app (written for CrossInk, no third-party code). The page is CrossFade's
 * own: full screen, Inter faces. Drag from a word's first letter to its last, or tap the first letter and
 * then the last one. A grey band shows the word being marked; found words are ringed in the grid and struck
 * through in the list.
 *
 * Keys alone (8a, GameKeys.h), as the older button firmware's Word Search (WriteInk, branch `picco`): a cursor on the
 * grid (a heavy frame inside the square) moved by the direction keys, stopping at the edges; Confirm on a word's first
 * letter, then on its last; Back drops the first letter, then goes to the menu. On the menu the level is one stop of
 * the ring and Confirm moves it on (the older firmware's "Level" row); Theme opens the list of themes.
 */

#include <Arduino.h>
#include <I18n.h>
#include <Logging.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "WordSearchGen.h"
#include "apps/App.h"
#include "apps/AppCanvas.h"
#include "apps/AppStorage.h"
#include "apps/GameKit.h"

namespace apps::wordsearch {

using namespace apps::games;

constexpr const char* kAppId = "wordsearch";
constexpr const char* kSaveFile = "game.bin";
constexpr const char* kSettingsFile = "settings.bin";
constexpr uint8_t kAnyTheme = 0xFF;
constexpr int kLevelCount = 3;

inline const char* levelName(const Level level) {
  switch (level) {
    case Level::Easy:
      return tr(STR_GAME_WORDSEARCH_EASY);
    case Level::Normal:
      return tr(STR_GAME_WORDSEARCH_NORMAL);
    case Level::Hard:
      return tr(STR_GAME_WORDSEARCH_HARD);
  }
  return "";
}

struct SaveData {
  uint32_t magic = 0x57534731;  // "WSG1"
  uint8_t theme = 0;
  uint8_t level = 1;
  uint8_t row = 0;
  uint8_t col = 0;
  uint32_t seed = 0;
  uint16_t found = 0;
  int8_t anchorRow = -1;
  int8_t anchorCol = -1;
  uint32_t elapsed = 0;
  bool valid() const { return magic == 0x57534731; }
};

struct Settings {
  uint32_t magic = 0x57535331;  // "WSS1"
  uint8_t theme = kAnyTheme;
  uint8_t level = 1;
  uint16_t solved = 0;
  bool valid() const { return magic == 0x57535331; }
};

class WordSearchApp final : public App {
 public:
  explicit WordSearchApp(AppCanvas& canvas) : d_(canvas) {}

  void init(const int, const int) override {
    if (!storage::load(kAppId, kSettingsFile, &settings_, sizeof(settings_)) || !settings_.valid()) {
      settings_ = Settings();
    }
    if (settings_.theme != kAnyTheme && settings_.theme >= kThemeCount) settings_.theme = kAnyTheme;
    if (settings_.level >= kLevelCount) settings_.level = 1;
    SaveData s;
    hasSaved_ = storage::load(kAppId, kSaveFile, &s, sizeof(s)) && s.valid();
  }

  void exit() override {
    if (screen_ == Screen::Playing) save();
  }

  bool fullScreen() const override { return true; }
  bool wantsTouch() const override { return true; }
  bool keyConfirm() const override { return false; }
  bool takeFullRefresh() override { return change_.take(help_.isOpen() ? 0 : static_cast<uint8_t>(screen_)); }

  bool handleInput(const AppButton btn) override {
    if (btn != AppButton::Back) return true;
    if (help_.isOpen()) {
      help_.back();
      return true;
    }
    switch (screen_) {
      case Screen::Menu:
        return false;
      case Screen::Themes:
        screen_ = Screen::Menu;
        return true;
      case Screen::Playing:
        if (anchored()) {
          anchorRow_ = anchorCol_ = -1;  // Back first drops the first letter, then leaves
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
    if (help_.isOpen()) {
      if (kind == AppTouch::Tap) {
        const ui::Hit* hit = hits_.find(x, y);
        help_.tap(hit ? hit->id : -1);
        return true;
      }
      return false;
    }
    if (screen_ != Screen::Playing) {
      if (kind != AppTouch::Tap) return false;
      const ui::Hit* hit = hits_.find(x, y);
      const int id = hit ? hit->id : -1;
      if (screen_ == Screen::Menu) return tapMenu(id);
      if (screen_ == Screen::Themes) return tapThemes(id);
      if (id == kHitDialogA) newGame();
      else if (id == kHitDialogB) openMenu();
      return true;
    }
    int r = 0;
    int c = 0;
    const bool onGrid = cellAt(x, y, r, c);
    switch (kind) {
      case AppTouch::Down:
        // A drag whose release was not reported ends where it was last.
        if (dragged_ && anchored()) endWord();
        touchDown_ = onGrid;
        dragged_ = false;
        if (!onGrid) return false;
        touchRow_ = row_ = r;
        touchCol_ = col_ = c;
        status_ = nullptr;
        return true;
      case AppTouch::Move:
        if (!touchDown_ || !onGrid) return false;
        if (!dragged_) {
          if (r == touchRow_ && c == touchCol_) return false;
          dragged_ = true;
          anchorRow_ = touchRow_;
          anchorCol_ = touchCol_;
        }
        if (r == row_ && c == col_) return false;
        row_ = r;
        col_ = c;
        return true;
      case AppTouch::Tap:
        if (!onGrid) return false;
        status_ = nullptr;
        row_ = r;
        col_ = c;
        if (!anchored()) {
          anchorRow_ = r;
          anchorCol_ = c;
        } else if (r == anchorRow_ && c == anchorCol_) {
          anchorRow_ = anchorCol_ = -1;
        } else {
          endWord();
        }
        return true;
      case AppTouch::Up:
        touchDown_ = false;
        if (!dragged_) return false;
        dragged_ = false;
        if (anchored()) endWord();
        return true;
      case AppTouch::LongPress:
        return false;
    }
    return false;
  }

  // Keys alone (GameKeys.h): the menu, the themes and the won dialog take a ring, the grid a cursor.
  bool takesFocusKeys() const override { return true; }
  KeyResult focusKey(const ui::FocusKey& key) override {
    using K = ui::FocusKey::Kind;
    using A = keys::GameFocus::Act::Kind;
    if (key.release) return KeyResult::None;
    if (help_.isOpen()) {
      if (key.kind == K::Back) return handleInput(AppButton::Back) ? KeyResult::Redraw : KeyResult::Close;
      return help_.key(key) ? KeyResult::Redraw : KeyResult::None;
    }
    switch (screen_) {
      case Screen::Playing:
        return gridKey(key);
      case Screen::Themes: {
        const keys::GameFocus::Act act = pageKey(focus_, key, hits_, &themePage_, themePages());
        if (act.kind == A::Tap || act.kind == A::Back) menuFirst_ = themeRowId();  // back on the Theme row
        return pageResult(*this, act, hits_);
      }
      case Screen::Menu: {
        const keys::GameFocus::Act act = pageKey(focus_, key, hits_);
        if (act.kind == A::Tap && act.id == kHitLevel) {
          settings_.level = static_cast<uint8_t>(keys::nextChoice(settings_.level, kLevelCount));  // the "Level" row
          saveSettings();
          return KeyResult::Redraw;
        }
        return pageResult(*this, act, hits_);
      }
      case Screen::Won:
        return pageResult(*this, pageKey(focus_, key, hits_), hits_);
    }
    return KeyResult::None;
  }

  void draw() override {
    clearPage(d_);
    hits_.clear();
    if (help_.isOpen()) {
      help_.draw(d_, hits_);
      return;
    }
    const int chosenTheme = kHitTheme + (settings_.theme == kAnyTheme ? 0 : settings_.theme + 1);
    focus_.begin(static_cast<int>(screen_), screen_ == Screen::Themes ? chosenTheme
                                            : screen_ == Screen::Menu ? menuFirst_
                                                                      : -1);
    menuFirst_ = -1;
    switch (screen_) {
      case Screen::Menu:
        drawMenu();
        break;
      case Screen::Themes:
        drawThemes();
        break;
      case Screen::Playing:
      case Screen::Won:
        drawPuzzle();
        if (screen_ == Screen::Won) drawWon();
        break;
    }
    if (screen_ != Screen::Playing) ring(d_, focus_, hits_);
  }

 private:
  enum class Screen : uint8_t { Menu, Themes, Playing, Won };
  enum class MenuItem : uint8_t { Continue, NewPuzzle, Theme, HowTo };

  // Hit ids: the level segments, the theme rows (+ 0 Any, 1.. themes).
  static constexpr int kHitLevel = 600;  // + 0..2
  static constexpr int kHitTheme = 610;  // + 0 Any, 1 + theme index
  static constexpr int kHitPrev = 650;
  static constexpr int kHitNextPage = 651;
  static constexpr int kThemesPerPage = 8;

  AppCanvas& d_;
  Screen screen_ = Screen::Menu;
  ScreenChange change_;
  Help help_;
  ui::HitTable hits_;
  Settings settings_;
  bool hasSaved_ = false;
  int themePage_ = 0;

  Puzzle puzzle_;
  uint16_t found_ = 0;
  int row_ = 0;
  int col_ = 0;
  int anchorRow_ = -1;
  int anchorCol_ = -1;
  const char* status_ = nullptr;
  uint32_t elapsedBase_ = 0;
  uint32_t startMs_ = 0;
  bool running_ = false;
  // Touch drag state: where the finger went down, and whether it has moved to another square (then the drag's
  // end selects the word).
  bool touchDown_ = false;
  bool dragged_ = false;
  int touchRow_ = 0;
  int touchCol_ = 0;
  // Keys alone: the ring on the menu, the themes and the dialog; the menu's row it comes back to (-1: the first).
  keys::GameFocus focus_;
  int menuFirst_ = -1;

  int themeRowId() const { return kHitRow + (hasSaved_ ? 2 : 1); }

  // Keys alone, on the grid (the older firmware's handlePlaying()): every key clears the "Not a word" note.
  KeyResult gridKey(const ui::FocusKey& key) {
    using K = ui::FocusKey::Kind;
    const bool hadNote = status_ != nullptr;
    status_ = nullptr;
    if (key.kind == K::Back) return handleInput(AppButton::Back) ? KeyResult::Redraw : KeyResult::Close;
    if (key.kind == K::Confirm) {
      if (!anchored()) {
        anchorRow_ = row_;
        anchorCol_ = col_;
      } else if (row_ == anchorRow_ && col_ == anchorCol_) {
        anchorRow_ = anchorCol_ = -1;  // on the first letter again: dropped, as a tap there does
      } else {
        endWord();
      }
      return KeyResult::Redraw;
    }
    if (keys::moveOnBoard(row_, col_, puzzle_.size, puzzle_.size, key.kind)) return KeyResult::Redraw;
    return hadNote ? KeyResult::Redraw : KeyResult::None;
  }

  bool anchored() const { return anchorRow_ >= 0; }
  int foundCount() const { return __builtin_popcount(found_); }
  uint32_t elapsed() const { return elapsedBase_ + (running_ ? (millis() - startMs_) / 1000 : 0); }

  void newGame() {
    const uint8_t theme = settings_.theme == kAnyTheme ? static_cast<uint8_t>(random(kThemeCount)) : settings_.theme;
    puzzle_.generate(theme, static_cast<Level>(settings_.level), static_cast<uint32_t>(1 + random(0x7FFFFFFE)));
    found_ = 0;
    row_ = col_ = puzzle_.size / 2;
    anchorRow_ = anchorCol_ = -1;
    status_ = nullptr;
    elapsedBase_ = 0;
    startMs_ = millis();
    running_ = true;
    screen_ = Screen::Playing;
    save();
  }

  bool load() {
    SaveData s;
    if (!storage::load(kAppId, kSaveFile, &s, sizeof(s)) || !s.valid()) return false;
    puzzle_.generate(s.theme, static_cast<Level>(std::min<int>(s.level, kLevelCount - 1)), s.seed);
    found_ = s.found & static_cast<uint16_t>((1u << puzzle_.count) - 1);
    row_ = std::min<int>(s.row, puzzle_.size - 1);
    col_ = std::min<int>(s.col, puzzle_.size - 1);
    const bool anchorOk =
        s.anchorRow >= 0 && s.anchorRow < puzzle_.size && s.anchorCol >= 0 && s.anchorCol < puzzle_.size;
    anchorRow_ = anchorOk ? s.anchorRow : -1;
    anchorCol_ = anchorOk ? s.anchorCol : -1;
    elapsedBase_ = s.elapsed;
    startMs_ = millis();
    running_ = true;
    status_ = nullptr;
    return true;
  }

  void save() {
    SaveData s;
    s.theme = puzzle_.theme;
    s.level = static_cast<uint8_t>(puzzle_.level);
    s.row = static_cast<uint8_t>(row_);
    s.col = static_cast<uint8_t>(col_);
    s.seed = puzzle_.seed;
    s.found = found_;
    s.anchorRow = static_cast<int8_t>(anchorRow_);
    s.anchorCol = static_cast<int8_t>(anchorCol_);
    s.elapsed = elapsed();
    hasSaved_ = storage::save(kAppId, kSaveFile, &s, sizeof(s));
  }

  void saveSettings() { storage::save(kAppId, kSettingsFile, &settings_, sizeof(settings_)); }

  void openMenu() {
    if (screen_ == Screen::Playing) {
      elapsedBase_ = elapsed();
      running_ = false;
      save();
    }
    screen_ = Screen::Menu;
  }

  void endWord() {
    const int w = puzzle_.match(anchorRow_, anchorCol_, row_, col_, found_);
    anchorRow_ = anchorCol_ = -1;
    if (w < 0) {
      status_ = tr(STR_GAME_WORDSEARCH_NOT_A_WORD);
      return;
    }
    found_ |= static_cast<uint16_t>(1u << w);
    if (foundCount() < puzzle_.count) {
      save();
      return;
    }
    elapsedBase_ = elapsed();
    running_ = false;
    if (settings_.solved < 0xFFFF) settings_.solved++;
    saveSettings();
    storage::remove(kAppId, kSaveFile);
    hasSaved_ = false;
    screen_ = Screen::Won;
  }

  // ------------------------------------------------------------------ menu
  int menuCount() const { return hasSaved_ ? 4 : 3; }
  MenuItem menuItem(const int row) const { return static_cast<MenuItem>(hasSaved_ ? row : row + 1); }

  bool tapMenu(const int id) {
    if (id >= kHitLevel && id < kHitLevel + kLevelCount) {
      settings_.level = static_cast<uint8_t>(id - kHitLevel);
      saveSettings();
      return true;
    }
    if (id < kHitRow || id >= kHitRow + menuCount()) return false;
    switch (menuItem(id - kHitRow)) {
      case MenuItem::Continue:
        if (load()) screen_ = Screen::Playing;
        break;
      case MenuItem::NewPuzzle:
        newGame();
        break;
      case MenuItem::Theme:
        themePage_ = settings_.theme == kAnyTheme ? 0 : (settings_.theme + 1) / kThemesPerPage;
        screen_ = Screen::Themes;
        break;
      case MenuItem::HowTo:
        if (keysOnly()) {
          // 8a: the paragraphs on taps in the keys' words (GameKeys.h keysHowTo()).
          help_.open(keys::keysHowTo(tr(STR_GAME_WORDSEARCH_HOWTO), {{1, tr(STR_GAME_WORDSEARCH_HOWTO_PLAY_KEYS)}}, 2));
        } else {
          help_.open(tr(STR_GAME_WORDSEARCH_HOWTO));
        }
        break;
    }
    return true;
  }

  static int themePages() { return (kThemeCount + 1 + kThemesPerPage - 1) / kThemesPerPage; }

  bool tapThemes(const int id) {
    if (id == kHitPrev) {
      themePage_ = std::max(0, themePage_ - 1);
      return true;
    }
    if (id == kHitNextPage) {
      themePage_ = std::min(themePages() - 1, themePage_ + 1);
      return true;
    }
    if (id < kHitTheme || id > kHitTheme + kThemeCount) return false;
    settings_.theme = id == kHitTheme ? kAnyTheme : static_cast<uint8_t>(id - kHitTheme - 1);
    saveSettings();
    screen_ = Screen::Menu;
    return true;
  }

  // ------------------------------------------------------------------ layout
  static constexpr int kGridX = 30;  // clear of the Back swipe's strip at the left edge
  // As wide as the screen allows, and on a short screen no taller than leaves the word list and the status line.
  int cell() const {
    const int n = puzzle_.size;
    const int line = cf::lineBox(cf::face::rowLabel()) + 8;
    const int room = pageH() - gridY() - 18 - ((puzzle_.count + 2) / 3 + 1) * line - 8;
    return std::min(std::min(46, (pageW() - kGridX - 10) / n), room / n);
  }
  int gridY() const { return kTop + 8; }
  // The square under a screen point, false when it is off the grid.
  bool cellAt(const int x, const int y, int& r, int& c) const {
    const int cs = cell();
    const int n = puzzle_.size;
    if (x < kGridX || y < gridY() || x >= kGridX + n * cs || y >= gridY() + n * cs) return false;
    c = (x - kGridX) / cs;
    r = (y - gridY()) / cs;
    return true;
  }

  // ------------------------------------------------------------------ drawing
  // A filled capsule: the band between two cell centres with round ends.
  void fillCapsule(const int x0, const int y0, const int x1, const int y1, const int r, const bool color) {
    d_.fillCircle(x0, y0, r, color);
    d_.fillCircle(x1, y1, r, color);
    const float dx = static_cast<float>(x1 - x0);
    const float dy = static_cast<float>(y1 - y0);
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 1.0f) return;
    const int nx = static_cast<int>(std::lround(-dy / len * r));
    const int ny = static_cast<int>(std::lround(dx / len * r));
    d_.fillTriangle(x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, color);
    d_.fillTriangle(x0 + nx, y0 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny, color);
  }

  // The grey band of the word being marked: a 25% dither inside the capsule.
  void ditherCapsule(const int x0, const int y0, const int x1, const int y1, const int r) {
    const int left = std::min(x0, x1) - r;
    const int right = std::max(x0, x1) + r;
    const int top = std::min(y0, y1) - r;
    const int bottom = std::max(y0, y1) + r;
    const int64_t dx = x1 - x0;
    const int64_t dy = y1 - y0;
    const int64_t len2 = dx * dx + dy * dy;
    for (int y = top; y <= bottom; y++) {
      for (int x = left + ((left + y) & 1); x <= right; x += 2) {
        if ((y & 1) != 0) continue;
        // Distance from (x, y) to the segment, squared, against r squared.
        const int64_t px = x - x0;
        const int64_t py = y - y0;
        int64_t t = len2 ? (px * dx + py * dy) : 0;
        t = std::clamp<int64_t>(t, 0, len2);
        const int64_t qx = len2 ? px * len2 - t * dx : px;
        const int64_t qy = len2 ? py * len2 - t * dy : py;
        const int64_t scale = len2 ? len2 : 1;
        if (qx * qx + qy * qy <= static_cast<int64_t>(r) * r * scale * scale) d_.drawPixel(x, y, GxEPD_BLACK);
      }
    }
  }

  void drawPuzzle() {
    char caption[48];
    snprintf(caption, sizeof(caption), tr(STR_GAME_WORDSEARCH_PROGRESS_FORMAT), kThemes[puzzle_.theme].name,
             foundCount(), puzzle_.count);
    header(d_, tr(STR_GAME_MENU), caption);
    const GfxRenderer& g = d_.gfx();
    const int cs = cell();
    const int gx = kGridX;
    const int gy = gridY();
    const int n = puzzle_.size;
    const auto cx = [&](const int c) { return gx + c * cs + cs / 2; };
    const auto cy = [&](const int r) { return gy + r * cs + cs / 2; };
    const int r = cs * 2 / 5;
    const int ring = cs >= 30 ? 3 : 2;

    // Found words: every outer capsule first, then every inner one, so crossing rings merge instead of cutting
    // each other.
    for (int pass = 0; pass < 2; pass++) {
      for (int i = 0; i < puzzle_.count; i++) {
        if (!(found_ & (1u << i))) continue;
        const Placement& p = puzzle_.placed[i];
        const int er = p.row + p.dr * (p.length - 1);
        const int ec = p.col + p.dc * (p.length - 1);
        fillCapsule(cx(p.col), cy(p.row), cx(ec), cy(er), pass == 0 ? r : r - ring,
                    pass == 0 ? GxEPD_BLACK : GxEPD_WHITE);
      }
    }
    if (anchored()) ditherCapsule(cx(anchorCol_), cy(anchorRow_), cx(col_), cy(row_), r);

    const cf::Face lf = cs >= 38 ? cf::face::cardTitle() : cf::face::bodyStrong();
    for (int rr = 0; rr < n; rr++) {
      for (int c = 0; c < n; c++) {
        const char letter[2] = {puzzle_.grid[rr][c], '\0'};
        cf::textCenter(g, lf, cx(c), centredBase(lf, gy + rr * cs, cs), letter, cf::kInk);
      }
    }
    if (screen_ == Screen::Playing && anchored()) {
      for (int i = 0; i < 3; i++)
        d_.drawRect(gx + anchorCol_ * cs + i, gy + anchorRow_ * cs + i, cs - 2 * i, cs - 2 * i, GxEPD_BLACK);
    }
    // Keys alone: the cursor (the older firmware's: 4 px inside the square).
    if (screen_ == Screen::Playing && keysOnly()) {
      for (int i = 0; i < 4; i++) d_.drawRect(gx + col_ * cs + i, gy + row_ * cs + i, cs - 2 * i, cs - 2 * i, GxEPD_BLACK);
    }

    // The word list, struck through when found.
    const cf::Face wf = cf::face::rowLabel();
    const int cols = 3;
    const int colW = (pageW() - 2 * kSide) / cols;
    const int listY = gy + n * cs + 18;
    const int line = cf::lineBox(wf) + 8;
    for (int i = 0; i < puzzle_.count; i++) {
      char name[16];
      titleCase(puzzle_.word(i), name, sizeof(name));
      const int x = kSide + (i % cols) * colW;
      const int top = listY + (i / cols) * line;
      cf::text(g, wf, x, cf::baseline(wf, top), name, cf::kInk);
      if (found_ & (1u << i)) {
        d_.fillRect(x - 2, top + cf::lineBox(wf) / 2 + 1, cf::textWidth(g, wf, name) + 4, 2, GxEPD_BLACK);
      }
    }
    if (status_) {
      const int y = listY + ((puzzle_.count + cols - 1) / cols) * line + 4;
      cf::textCenter(g, cf::face::rowLabel(), pageW() / 2, cf::baseline(cf::face::rowLabel(), y), status_, cf::kInk,
                     pageW() - 2 * kSide);
    }
  }

  static void titleCase(const char* word, char* out, const size_t n) {
    size_t i = 0;
    for (; word[i] && i + 1 < n; i++) out[i] = i == 0 ? word[i] : static_cast<char>(word[i] - 'A' + 'a');
    out[i] = '\0';
  }

  void drawWon() {
    char t[16];
    const uint32_t s = elapsed();
    snprintf(t, sizeof(t), "%u:%02u", static_cast<unsigned>(s / 60), static_cast<unsigned>(s % 60));
    char result[64];
    snprintf(result, sizeof(result), tr(STR_GAME_WORDSEARCH_RESULT_FORMAT), puzzle_.count, t);
    dialog(d_, hits_, 400, tr(STR_GAME_WORDSEARCH_ALL_FOUND), result, nullptr, tr(STR_GAME_WORDSEARCH_NEW), tr(STR_GAME_MENU));
  }

  // A tiny search grid with one ringed word, the game's emblem.
  void drawEmblem(const int x, const int y, const int cs) {
    static constexpr const char* kRows[3] = {"WORD", "SEEK", "FIND"};
    const cf::Face f = cf::face::cardTitle();
    fillCapsule(x + cs / 2, y + cs / 2, x + 3 * cs + cs / 2, y + cs / 2, cs / 2, GxEPD_BLACK);
    fillCapsule(x + cs / 2, y + cs / 2, x + 3 * cs + cs / 2, y + cs / 2, cs / 2 - 3, GxEPD_WHITE);
    for (int r = 0; r < 3; r++)
      for (int c = 0; c < 4; c++) {
        const char letter[2] = {kRows[r][c], '\0'};
        cf::textCenter(d_.gfx(), f, x + c * cs + cs / 2, centredBase(f, y + r * cs, cs), letter, cf::kInk);
      }
  }

  void drawMenu() {
    header(d_, tr(STR_GAME_BACK));
    int y = pageTitle(d_, kTop, tr(STR_GAME_WORDSEARCH)) + 12;
    const int cs = 34;
    drawEmblem((pageW() - 4 * cs) / 2, y, cs);
    y += 3 * cs + 22;
    for (int i = 0; i < menuCount(); i++) {
      char label[64];
      switch (menuItem(i)) {
        case MenuItem::Continue:
          snprintf(label, sizeof(label), "%s", tr(STR_GAME_CONTINUE));
          break;
        case MenuItem::NewPuzzle:
          snprintf(label, sizeof(label), "%s", tr(STR_GAME_WORDSEARCH_NEW));
          break;
        case MenuItem::Theme:
          snprintf(label, sizeof(label), tr(STR_GAME_WORDSEARCH_THEME_FORMAT),
                   settings_.theme == kAnyTheme ? tr(STR_GAME_WORDSEARCH_ANY_THEME) : kThemes[settings_.theme].name);
          break;
        case MenuItem::HowTo:
          snprintf(label, sizeof(label), "%s", tr(STR_GAME_HOW_TO_PLAY));
          break;
      }
      y = menuRow(d_, hits_, kHitRow + i, y, label, nullptr, menuItem(i) == MenuItem::NewPuzzle);
      if (menuItem(i) == MenuItem::Theme) {
        y = label_(y);
      }
    }
    char solved[48];
    snprintf(solved, sizeof(solved), tr(STR_GAME_WORDSEARCH_SOLVED_FORMAT), static_cast<unsigned>(settings_.solved));
    const cf::Face f = cf::face::note();
    cf::textCenter(d_.gfx(), f, pageW() / 2, cf::baseline(f, y + 2), solved, cf::kInk, pageW() - 2 * kSide);
  }

  // The level control (a label and three segments) under the Theme row.
  int label_(int y) {
    y = label(d_, y + 4, tr(STR_GAME_WORDSEARCH_LEVEL));
    const char* names[3] = {levelName(Level::Easy), levelName(Level::Normal), levelName(Level::Hard)};
    int segX[4] = {};
    ui::segmented(d_.gfx(), kSide, y, pageW() - 2 * kSide, kRowH, names, 3, settings_.level, cf::face::bodyStrong(),
                  segX, false, /*mirror=*/false);
    for (int i = 0; i < 3; i++) hits_.add(segX[i], y, segX[i + 1] - segX[i], kRowH, kHitLevel + i);
    focus_.join(kHitLevel, 3);  // keys alone: one stop, Confirm moves it on
    return y + kRowH + kRowGap + 6;
  }

  void drawThemes() {
    char caption[32];
    snprintf(caption, sizeof(caption), tr(STR_GAME_PAGE_FORMAT), themePage_ + 1, themePages());
    header(d_, tr(STR_GAME_BACK), caption);
    int y = pageTitle(d_, kTop, tr(STR_GAME_WORDSEARCH_CHOOSE_THEME)) + 8;
    for (int k = 0; k < kThemesPerPage; k++) {
      const int i = themePage_ * kThemesPerPage + k;  // 0 = Any
      if (i > kThemeCount) break;
      const bool chosen = i == 0 ? settings_.theme == kAnyTheme : settings_.theme == i - 1;
      y = menuRow(d_, hits_, kHitTheme + i, y, i == 0 ? tr(STR_GAME_WORDSEARCH_ANY_THEME) : kThemes[i - 1].name,
                  nullptr, chosen);
    }
    const int by = pageH() - kButtonH - 20;
    const int bw = (pageW() - 2 * kSide - 12) / 2;
    button(d_, hits_, kHitPrev, kSide, by, bw, kButtonH, tr(STR_GAME_PREVIOUS), false);
    button(d_, hits_, kHitNextPage, kSide + bw + 12, by, bw, kButtonH, tr(STR_GAME_NEXT), themePage_ + 1 < themePages());
    focus_.passOver(kHitPrev, kHitNextPage);  // keys alone: Left/Right turn the pages
  }

};

}  // namespace apps::wordsearch
