#pragma once

/**
 * Crossword for CrossFade, played by touch: American-style puzzles from the bank on the SD card
 * (/crossword/puzzles.txt, made by scripts/crossword_bank.py; format in CrosswordPuzzle.h). The bank is
 * indexed when the app opens (8 bytes per puzzle) and one puzzle at a time is read into a block held only
 * while it is played (about 9 KB).
 *
 * Origin: WriteInk's Crossword app (written for CrossInk, no third-party code; the clues in the bank were
 * written for that project, see crossword/README.md). The page is CrossFade's own: full screen, Inter faces.
 * Tap a square to select its word, tap it again to turn between across and down. Type (or a tap on the clue
 * bar) opens the reader's on-screen keyboard with the word so far ('.' for an empty square); the letters
 * typed fill the word. Clues lists every clue, Tools checks the grid or reveals a letter or a word.
 *
 * Keys alone (8a, GameKeys.h), as the older button firmware's Crossword (WriteInk, branch `picco`): the selected
 * square is the cursor, moved by the direction keys past blocks; pressed across the word's direction it first turns
 * the word that way. Confirm opens the keyboard on the word. Type, Clues and Tools under the grid are a press of Down
 * from its foot away (the older firmware had Clues and the tools in its pause menu); Left/Right move along them, Up
 * goes back to the grid. Back goes to the menu, as the back link does.
 */

#include <Arduino.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <variant>

#include "CrosswordPuzzle.h"
#include "activities/ActivityResult.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "apps/App.h"
#include "apps/AppCanvas.h"
#include "apps/AppStorage.h"
#include "apps/GameKit.h"

// The firmware's renderer and input, defined in main.cpp (the keyboard screen needs them).
extern GfxRenderer renderer;
extern MappedInputManager mappedInputManager;

namespace apps::crossword {

using namespace apps::games;

constexpr const char* kAppId = "crossword";
constexpr const char* kBankPath = "/crossword/puzzles.txt";
constexpr const char* kSaveFile = "game.bin";
constexpr const char* kProgressFile = "progress.bin";
constexpr int kMaxPuzzles = 128;

// Square marks: Check found the letter wrong; the letter was revealed.
constexpr uint8_t kMarkWrong = 1;
constexpr uint8_t kMarkRevealed = 2;

struct SaveData {
  uint32_t magic = 0x58575331;  // "XWS1"
  uint16_t puzzle = 0;
  uint8_t rows = 0;
  uint8_t cols = 0;
  uint32_t offset = 0;  // the puzzle's place in the bank: a changed bank drops the save
  char entries[kMaxSize][kMaxSize] = {};
  uint8_t marks[kMaxSize][kMaxSize] = {};
  uint8_t row = 0;
  uint8_t col = 0;
  uint8_t dir = 0;
  uint8_t percent = 0;  // shown on the menu's Continue row
  uint32_t elapsed = 0;
  bool valid() const { return magic == 0x58575331; }
};

struct Progress {
  uint32_t magic = 0x58575031;  // "XWP1"
  uint8_t solved[kMaxPuzzles / 8] = {};
  uint16_t seconds[kMaxPuzzles] = {};  // solving time, capped at 65535
  bool valid() const { return magic == 0x58575031; }
  bool isSolved(const int i) const { return i >= 0 && i < kMaxPuzzles && (solved[i / 8] >> (i % 8)) & 1; }
  void markSolved(const int i, const uint32_t secs) {
    if (i < 0 || i >= kMaxPuzzles) return;
    solved[i / 8] |= static_cast<uint8_t>(1u << (i % 8));
    const uint16_t s = static_cast<uint16_t>(std::min<uint32_t>(secs, 0xFFFF));
    if (seconds[i] == 0 || s < seconds[i]) seconds[i] = s;
  }
};

class CrosswordApp final : public App {
 public:
  explicit CrosswordApp(AppCanvas& canvas) : d_(canvas) {}

  void init(const int, const int) override {
    if (!storage::load(kAppId, kProgressFile, &progress_, sizeof(progress_)) || !progress_.valid()) {
      progress_ = Progress();
    }
    scan();
    checkSaved();
  }

  void exit() override {
    if (inGame()) save();
  }

  bool fullScreen() const override { return true; }
  bool wantsTouch() const override { return true; }
  bool keyConfirm() const override { return false; }
  bool takeFullRefresh() override {
    if (help_.isOpen()) return change_.take(0);
    switch (screen_) {
      case Screen::Menu:
      case Screen::List:
        return change_.take(0);
      case Screen::Playing:
      case Screen::Solved:
        return change_.take(1);
      case Screen::Tools:
        return change_.take(2);
      case Screen::Clues:
        return change_.take(3);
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
      case Screen::Menu:
        return false;
      case Screen::List:
        screen_ = Screen::Menu;
        return true;
      case Screen::Playing:
      case Screen::Solved:
        toMenu();
        return true;
      case Screen::Tools:
      case Screen::Clues:
        screen_ = Screen::Playing;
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
      case Screen::List:
        return tapList(id);
      case Screen::Playing:
        return tapPlaying(id, x, y);
      case Screen::Tools:
        return tapTools(id);
      case Screen::Clues:
        return tapClues(id);
      case Screen::Solved:
        if (id == kHitDialogA) startPuzzle(nextUnsolved(current_ + 1));
        else if (id == kHitDialogB) toMenu();
        return true;
    }
    return false;
  }

  // The keyboard, over the app: the word typed comes back through screenDone().
  Activity* takeScreen() override {
    Activity* s = pendingScreen_;
    pendingScreen_ = nullptr;
    return s;
  }

  void screenDone(const ActivityResult& result) override {
    if (result.isCancelled || !puzzle_) return;
    const auto* text = std::get_if<KeyboardResult>(&result.data);
    if (!text) return;
    const int w = currentWord();
    if (w < 0) return;
    char before[kMaxSize + 1];
    wordText(*puzzle_, entries_, w, before);
    fillWord(*puzzle_, entries_, w, text->text.c_str());
    clearMarksWhereChanged(w, before);
    afterChange();
  }

  // Keys alone (GameKeys.h): the menu, the lists, Tools and the solved dialog take a ring, the grid a cursor.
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
      case Screen::List: {
        const keys::GameFocus::Act act = pageKey(focus_, key, hits_, &listPage_, listPages());
        if (act.kind == A::Back) menuFirst_ = kHitRow + (hasSaved_ ? 2 : 1);  // back on "Choose a puzzle"
        return pageResult(*this, act, hits_);
      }
      case Screen::Clues:
        return pageResult(*this, pageKey(focus_, key, hits_, &cluePage_, cluePages()), hits_);
      case Screen::Menu:
      case Screen::Tools:
      case Screen::Solved:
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
    // Keys alone: where the ring starts on a page: the next unsolved puzzle, the clue of the word being played.
    int first = -1;
    if (screen_ == Screen::Menu) first = menuFirst_;
    if (screen_ == Screen::List) first = kHitListRow + std::max(0, nextUnsolved(0));
    if (screen_ == Screen::Clues && puzzle_) first = kHitClueRow + std::max(0, currentWord());
    focus_.begin(static_cast<int>(screen_), first);
    menuFirst_ = -1;
    if (screen_ != Screen::Playing) button_ = -1;
    switch (screen_) {
      case Screen::Menu:
        drawMenu();
        break;
      case Screen::List:
        drawList();
        break;
      case Screen::Playing:
        drawPlaying();
        break;
      case Screen::Tools:
        drawTools();
        break;
      case Screen::Clues:
        drawClues();
        break;
      case Screen::Solved:
        drawPlaying();
        focus_.passOver(kHitType, kHitTools);  // keys alone: the dialog's buttons, not the page's under it
        drawSolved();
        break;
    }
    if (screen_ != Screen::Playing) ring(d_, focus_, hits_);
  }

 private:
  enum class Screen : uint8_t { Menu, List, Playing, Tools, Clues, Solved };
  enum class MenuItem : uint8_t { Continue, Next, Choose, HowTo };

  // Hit ids.
  static constexpr int kHitType = 400;
  static constexpr int kHitClues = 401;
  static constexpr int kHitTools = 402;
  static constexpr int kHitPrev = 403;
  static constexpr int kHitNextPage = 404;
  static constexpr int kHitTool = 410;       // + 0 Check, 1 Reveal letter, 2 Reveal word, 3 Back to puzzle
  static constexpr int kHitListRow = 500;    // + puzzle index (page rows)
  static constexpr int kHitClueRow = 700;    // + word index
  static constexpr int kListPerPage = 9;

  AppCanvas& d_;
  Screen screen_ = Screen::Menu;
  ScreenChange change_;
  Help help_;
  ui::HitTable hits_;
  Activity* pendingScreen_ = nullptr;

  BankEntry index_[kMaxPuzzles] = {};
  int count_ = 0;
  Progress progress_;
  bool hasSaved_ = false;
  int savedPuzzle_ = -1;
  int savedPercent_ = 0;
  int listPage_ = 0;
  int cluePage_ = 0;

  // The puzzle being played: ~9 KB, allocated by startPuzzle()/resume and released on the way back to the menu.
  std::unique_ptr<Puzzle> puzzle_;
  int current_ = -1;
  char entries_[kMaxSize][kMaxSize] = {};
  uint8_t marks_[kMaxSize][kMaxSize] = {};
  int row_ = 0;
  int col_ = 0;
  Dir dir_ = Dir::Across;
  const char* status_ = nullptr;
  char statusBuf_[64] = {};
  uint32_t elapsedBase_ = 0;
  uint32_t startMs_ = 0;
  bool running_ = false;
  // Where drawPlaying() put the grid, for the taps.
  int gridX_ = 0;
  int gridY_ = 0;
  int gridCs_ = 1;
  // Keys alone: the ring on the menu, the lists, Tools and the dialog, and the menu's row it comes back to (-1: the
  // first); on the playing page the button the ring is on under the grid (-1: the cursor is on the grid).
  keys::GameFocus focus_;
  int menuFirst_ = -1;
  int button_ = -1;
  static constexpr int kButtons = 3;  // Type, Clues, Tools
  static constexpr int kButtonIds[kButtons] = {kHitType, kHitClues, kHitTools};

  // The buttons under the grid as drawPlaying() puts them.
  int buttonsY() const { return pageH() - kButtonH - 16; }
  static int buttonW() { return (pageW() - 2 * kSide - 24) / 3; }
  static int buttonX(const int i) { return kSide + i * (buttonW() + 12); }

  // Keys alone, on the playing page (the older firmware's handlePlaying()).
  KeyResult gridKey(const ui::FocusKey& key) {
    using K = ui::FocusKey::Kind;
    if (key.kind == K::Back) {
      button_ = -1;
      return handleInput(AppButton::Back) ? KeyResult::Redraw : KeyResult::Close;
    }
    if (!puzzle_) return KeyResult::None;
    if (button_ >= 0) {
      switch (key.kind) {
        case K::Up:
          button_ = -1;
          return KeyResult::Redraw;
        case K::Left:
        case K::Right: {
          const int next = keys::buttonStep(button_, kButtons, key.kind);
          if (next == button_) return KeyResult::None;
          button_ = next;
          return KeyResult::Redraw;
        }
        case K::Confirm: {
          const int id = kButtonIds[button_];
          button_ = -1;  // the grid again after the keyboard, Clues or Tools
          return tapRinged(*this, hits_, id) ? KeyResult::Redraw : KeyResult::None;
        }
        default:
          return KeyResult::None;
      }
    }
    if (key.kind == K::Confirm) {
      openKeyboard();
      return KeyResult::Redraw;
    }
    const bool hadNote = status_ != nullptr;
    status_ = nullptr;
    const keys::GridMove move = keys::crosswordMove(*puzzle_, row_, col_, dir_, key.kind);
    if (move != keys::GridMove::Edge) return KeyResult::Redraw;
    // Down at the foot of the grid, on a press: to the button under the cursor's column (the nearest).
    if (key.kind == K::Down && !key.repeat) {
      const int cx = gridX_ + col_ * gridCs_ + gridCs_ / 2;
      button_ = 0;
      for (int i = 1; i < kButtons; i++) {
        if (std::abs(buttonX(i) + buttonW() / 2 - cx) < std::abs(buttonX(button_) + buttonW() / 2 - cx)) button_ = i;
      }
      return KeyResult::Redraw;
    }
    return hadNote ? KeyResult::Redraw : KeyResult::None;
  }

  // ------------------------------------------------------------------ bank
  void scan() {
    count_ = 0;
    HalFile file;
    if (!Storage.openFileForRead("XWORD", kBankPath, file)) {
      LOG_INF("XWORD", "No bank at %s", kBankPath);
      return;
    }
    count_ = scanBank(file, index_, kMaxPuzzles);
    LOG_INF("XWORD", "%d puzzles in the bank", count_);
  }

  // Reads puzzle i into a fresh block. False (and logs why) on failure.
  bool loadPuzzle(const int i) {
    if (i < 0 || i >= count_) return false;
    if (!puzzle_) {
      puzzle_ = makeUniqueNoThrow<Puzzle>();
      if (!puzzle_) {
        LOG_ERR("XWORD", "No memory for a puzzle (%u bytes)", static_cast<unsigned>(sizeof(Puzzle)));
        status_ = tr(STR_GAME_CROSSWORD_NO_MEMORY);
        return false;
      }
    }
    HalFile file;
    if (!Storage.openFileForRead("XWORD", kBankPath, file) || !file.seekSet(index_[i].offset)) {
      status_ = tr(STR_GAME_CROSSWORD_NO_BANK);
      puzzle_.reset();
      return false;
    }
    const ParseResult r = parsePuzzle(file, *puzzle_, index_[i].offset);
    if (r != ParseResult::Ok) {
      LOG_ERR("XWORD", "Puzzle %d does not parse (%d)", i + 1, static_cast<int>(r));
      status_ = tr(STR_GAME_CROSSWORD_BAD_PUZZLE);
      puzzle_.reset();
      return false;
    }
    current_ = i;
    return true;
  }

  int solvedCount() const {
    int n = 0;
    for (int i = 0; i < count_; i++) n += progress_.isSolved(i) ? 1 : 0;
    return n;
  }

  int nextUnsolved(const int from) const {
    for (int k = 0; k < count_; k++) {
      const int i = (from + k) % count_;
      if (!progress_.isSolved(i)) return i;
    }
    return count_ > 0 ? from % count_ : -1;
  }

  // ------------------------------------------------------------------ saves
  void checkSaved() {
    hasSaved_ = false;
    SaveData s;
    if (!storage::load(kAppId, kSaveFile, &s, sizeof(s)) || !s.valid()) return;
    if (s.puzzle >= count_ || index_[s.puzzle].offset != s.offset) return;
    hasSaved_ = true;
    savedPuzzle_ = s.puzzle;
    savedPercent_ = std::min<int>(s.percent, 99);
  }

  bool resumeSaved() {
    SaveData s;
    if (!storage::load(kAppId, kSaveFile, &s, sizeof(s)) || !s.valid()) return false;
    if (s.puzzle >= count_ || index_[s.puzzle].offset != s.offset || !loadPuzzle(s.puzzle)) return false;
    memcpy(entries_, s.entries, sizeof(entries_));
    memcpy(marks_, s.marks, sizeof(marks_));
    for (int r = 0; r < kMaxSize; r++)
      for (int c = 0; c < kMaxSize; c++) {
        const bool white = r < puzzle_->rows && c < puzzle_->cols && !puzzle_->block(r, c);
        if (!white || entries_[r][c] < 'A' || entries_[r][c] > 'Z') entries_[r][c] = '\0';
        if (!white) marks_[r][c] = 0;
      }
    row_ = std::min<int>(s.row, puzzle_->rows - 1);
    col_ = std::min<int>(s.col, puzzle_->cols - 1);
    if (puzzle_->block(row_, col_)) firstWhite(row_, col_);
    dir_ = s.dir ? Dir::Down : Dir::Across;
    fixDir();
    elapsedBase_ = s.elapsed;
    startClock();
    status_ = nullptr;
    screen_ = Screen::Playing;
    return true;
  }

  void save() {
    if (!puzzle_ || current_ < 0) return;
    SaveData s;
    s.puzzle = static_cast<uint16_t>(current_);
    s.rows = puzzle_->rows;
    s.cols = puzzle_->cols;
    s.offset = index_[current_].offset;
    memcpy(s.entries, entries_, sizeof(entries_));
    memcpy(s.marks, marks_, sizeof(marks_));
    s.row = static_cast<uint8_t>(row_);
    s.col = static_cast<uint8_t>(col_);
    s.dir = dir_ == Dir::Down ? 1 : 0;
    s.percent = static_cast<uint8_t>(percentDone());
    s.elapsed = elapsed();
    if (storage::save(kAppId, kSaveFile, &s, sizeof(s))) {
      hasSaved_ = true;
      savedPuzzle_ = current_;
      savedPercent_ = percentDone();
    }
  }

  // ------------------------------------------------------------------ game
  bool inGame() const {
    return puzzle_ && (screen_ == Screen::Playing || screen_ == Screen::Tools || screen_ == Screen::Clues);
  }
  uint32_t elapsed() const { return elapsedBase_ + (running_ ? (millis() - startMs_) / 1000 : 0); }
  void startClock() {
    startMs_ = millis();
    running_ = true;
  }
  void stopClock() {
    elapsedBase_ = elapsed();
    running_ = false;
  }

  void startPuzzle(const int i) {
    if (hasSaved_ && i == savedPuzzle_ && resumeSaved()) return;
    if (!loadPuzzle(i)) return;
    memset(entries_, 0, sizeof(entries_));
    memset(marks_, 0, sizeof(marks_));
    firstWhite(row_, col_);
    dir_ = Dir::Across;
    fixDir();
    elapsedBase_ = 0;
    startClock();
    status_ = nullptr;
    screen_ = Screen::Playing;
    save();
  }

  void toMenu() {
    if (inGame()) {
      stopClock();
      save();
    }
    puzzle_.reset();
    screen_ = Screen::Menu;
    status_ = nullptr;
  }

  void firstWhite(int& r, int& c) const {
    for (r = 0; r < puzzle_->rows; r++)
      for (c = 0; c < puzzle_->cols; c++)
        if (!puzzle_->block(r, c)) return;
    r = c = 0;
  }

  // Keeps the direction on a word through the cursor's square.
  void fixDir() {
    if (puzzle_->wordIndex(dir_, row_, col_) >= 0) return;
    dir_ = dir_ == Dir::Across ? Dir::Down : Dir::Across;
  }

  int currentWord() const { return puzzle_ ? puzzle_->wordIndex(dir_, row_, col_) : -1; }

  int percentDone() const {
    if (!puzzle_) return savedPercent_;
    int filled = 0;
    int white = 0;
    for (int r = 0; r < puzzle_->rows; r++)
      for (int c = 0; c < puzzle_->cols; c++) {
        if (puzzle_->block(r, c)) continue;
        white++;
        filled += entries_[r][c] ? 1 : 0;
      }
    return white ? filled * 100 / white : 0;
  }

  void clearMarksWhereChanged(const int w, const char* before) {
    const Word& word = puzzle_->words[w];
    const int dr = word.dir == Dir::Down ? 1 : 0;
    const int dc = word.dir == Dir::Across ? 1 : 0;
    for (int i = 0; i < word.length; i++) {
      const int r = word.row + dr * i;
      const int c = word.col + dc * i;
      const char now = entries_[r][c] ? entries_[r][c] : '.';
      if (now != before[i]) marks_[r][c] &= static_cast<uint8_t>(~kMarkWrong);
    }
  }

  // After letters change: solved, all filled but wrong, or just save.
  void afterChange() {
    int empty = 0;
    int wrong = 0;
    for (int r = 0; r < puzzle_->rows; r++)
      for (int c = 0; c < puzzle_->cols; c++) {
        if (puzzle_->block(r, c)) continue;
        if (!entries_[r][c]) {
          empty++;
        } else if (entries_[r][c] != puzzle_->solution[r][c]) {
          wrong++;
        }
      }
    status_ = nullptr;
    if (empty == 0 && wrong == 0) {
      stopClock();
      progress_.markSolved(current_, elapsed());
      storage::save(kAppId, kProgressFile, &progress_, sizeof(progress_));
      storage::remove(kAppId, kSaveFile);
      hasSaved_ = false;
      screen_ = Screen::Solved;
      return;
    }
    if (empty == 0) status_ = tr(STR_GAME_CROSSWORD_ALL_FILLED_WRONG);
    save();
  }

  void checkPuzzle() {
    int wrong = 0;
    for (int r = 0; r < puzzle_->rows; r++)
      for (int c = 0; c < puzzle_->cols; c++) {
        if (puzzle_->block(r, c) || !entries_[r][c] || entries_[r][c] == puzzle_->solution[r][c]) continue;
        marks_[r][c] |= kMarkWrong;
        wrong++;
      }
    if (wrong == 0) {
      status_ = tr(STR_GAME_CROSSWORD_ALL_CORRECT);
    } else {
      snprintf(statusBuf_, sizeof(statusBuf_), tr(STR_GAME_CROSSWORD_WRONG_FORMAT), wrong);
      status_ = statusBuf_;
    }
  }

  void reveal(const int r, const int c) {
    if (entries_[r][c] == puzzle_->solution[r][c]) return;
    entries_[r][c] = puzzle_->solution[r][c];
    marks_[r][c] = kMarkRevealed;
  }

  void revealWord() {
    const int w = currentWord();
    if (w < 0) return;
    const Word& word = puzzle_->words[w];
    for (int i = 0; i < word.length; i++)
      reveal(word.row + (word.dir == Dir::Down ? i : 0), word.col + (word.dir == Dir::Across ? i : 0));
  }

  // ------------------------------------------------------------------ taps
  int menuCount() const { return hasSaved_ ? 4 : 3; }
  MenuItem menuItem(const int row) const { return static_cast<MenuItem>(hasSaved_ ? row : row + 1); }

  bool tapMenu(const int id) {
    if (id < kHitRow || id >= kHitRow + menuCount()) return false;
    status_ = nullptr;
    switch (menuItem(id - kHitRow)) {
      case MenuItem::Continue:
        if (!resumeSaved()) status_ = tr(STR_GAME_CROSSWORD_BAD_PUZZLE);
        break;
      case MenuItem::Next:
        if (count_ == 0) {
          status_ = tr(STR_GAME_CROSSWORD_NO_BANK);
        } else {
          startPuzzle(nextUnsolved(0));
        }
        break;
      case MenuItem::Choose:
        if (count_ == 0) {
          status_ = tr(STR_GAME_CROSSWORD_NO_BANK);
        } else {
          listPage_ = std::max(0, nextUnsolved(0)) / kListPerPage;
          screen_ = Screen::List;
        }
        break;
      case MenuItem::HowTo:
        if (keysOnly()) {
          // 8a: the paragraphs on taps in the keys' words (GameKeys.h keysHowTo()).
          help_.open(keys::keysHowTo(tr(STR_GAME_CROSSWORD_HOWTO),
                                     {{1, tr(STR_GAME_CROSSWORD_HOWTO_SELECT_KEYS)},
                                      {2, tr(STR_GAME_CROSSWORD_HOWTO_TYPE_KEYS)},
                                      {3, tr(STR_GAME_CROSSWORD_HOWTO_CLUES_KEYS)}},
                                     4));
        } else {
          help_.open(tr(STR_GAME_CROSSWORD_HOWTO));
        }
        break;
    }
    return true;
  }

  int listPages() const { return std::max(1, (count_ + kListPerPage - 1) / kListPerPage); }

  bool tapList(const int id) {
    if (id == kHitPrev) {
      listPage_ = std::max(0, listPage_ - 1);
      return true;
    }
    if (id == kHitNextPage) {
      listPage_ = std::min(listPages() - 1, listPage_ + 1);
      return true;
    }
    if (id >= kHitListRow && id < kHitListRow + count_) {
      startPuzzle(id - kHitListRow);
      return true;
    }
    return false;
  }

  bool tapPlaying(const int id, const int x, const int y) {
    if (id == kHitType) {
      openKeyboard();
      return true;
    }
    if (id == kHitClues) {
      cluePage_ = pageOfClue(std::max(0, currentWord()));
      screen_ = Screen::Clues;
      return true;
    }
    if (id == kHitTools) {
      screen_ = Screen::Tools;
      return true;
    }
    if (!puzzle_ || x < gridX_ || y < gridY_) return false;
    const int c = (x - gridX_) / gridCs_;
    const int r = (y - gridY_) / gridCs_;
    if (r >= puzzle_->rows || c >= puzzle_->cols || puzzle_->block(r, c)) return false;
    status_ = nullptr;
    if (r == row_ && c == col_) {
      const Dir other = dir_ == Dir::Across ? Dir::Down : Dir::Across;
      if (puzzle_->wordIndex(other, row_, col_) >= 0) dir_ = other;
    } else {
      row_ = r;
      col_ = c;
      fixDir();
    }
    return true;
  }

  bool tapTools(const int id) {
    if (id < kHitTool || id > kHitTool + 3) return false;
    screen_ = Screen::Playing;
    switch (id - kHitTool) {
      case 0:
        checkPuzzle();
        save();
        break;
      case 1:
        reveal(row_, col_);
        afterChange();
        break;
      case 2:
        revealWord();
        afterChange();
        break;
      default:
        break;
    }
    return true;
  }

  bool tapClues(const int id) {
    if (id == kHitPrev) {
      cluePage_ = std::max(0, cluePage_ - 1);
      return true;
    }
    if (id == kHitNextPage) {
      cluePage_ = std::min(cluePages() - 1, cluePage_ + 1);
      return true;
    }
    if (id < kHitClueRow || id >= kHitClueRow + puzzle_->wordCount) return false;
    const Word& w = puzzle_->words[id - kHitClueRow];
    row_ = w.row;
    col_ = w.col;
    dir_ = w.dir;
    screen_ = Screen::Playing;
    return true;
  }

  // The word under the cursor on the on-screen keyboard.
  void openKeyboard() {
    const int w = currentWord();
    if (w < 0 || pendingScreen_) return;
    const Word& word = puzzle_->words[w];
    char title[64];
    snprintf(title, sizeof(title), tr(STR_GAME_CROSSWORD_TYPE_TITLE_FORMAT), word.number,
             word.dir == Dir::Across ? tr(STR_GAME_CROSSWORD_ACROSS) : tr(STR_GAME_CROSSWORD_DOWN), word.length);
    char initial[kMaxSize + 1];
    wordText(*puzzle_, entries_, w, initial);
    if (strspn(initial, ".") == strlen(initial)) initial[0] = '\0';
    pendingScreen_ = new (std::nothrow) KeyboardEntryActivity(renderer, mappedInputManager, title, initial, word.length);
  }

  // ------------------------------------------------------------------ drawing
  // A corner of a filled crossword spelling the game, the menu's emblem.
  void drawEmblem(const int x, const int y, const int cs) {
    static constexpr const char* kRows[5] = {"WORD#", "O#A#C", "RIDGE", "D#E#U", "#CLUE"};
    const cf::Face f = cf::face::bodyStrong();
    for (int r = 0; r < 5; r++)
      for (int c = 0; c < 5; c++) {
        const char ch = kRows[r][c];
        const int cx = x + c * cs;
        const int cy = y + r * cs;
        if (ch == '#') {
          d_.fillRect(cx, cy, cs + 1, cs + 1, GxEPD_BLACK);
          continue;
        }
        d_.drawRect(cx, cy, cs + 1, cs + 1, GxEPD_BLACK);
        const char s[2] = {ch, '\0'};
        cf::textCenter(d_.gfx(), f, cx + cs / 2, centredBase(f, cy, cs), s, cf::kInk);
      }
    d_.drawRect(x - 1, y - 1, 5 * cs + 3, 5 * cs + 3, GxEPD_BLACK);
  }

  void drawMenu() {
    header(d_, tr(STR_GAME_BACK));
    int y = pageTitle(d_, kTop, tr(STR_GAME_CROSSWORD)) + 14;
    const int emblem = 28;
    drawEmblem((pageW() - 5 * emblem) / 2, y, emblem);
    y += 5 * emblem + 26;
    for (int i = 0; i < menuCount(); i++) {
      char note[64] = {};
      const char* label = "";
      switch (menuItem(i)) {
        case MenuItem::Continue:
          label = tr(STR_GAME_CONTINUE);
          snprintf(note, sizeof(note), tr(STR_GAME_CROSSWORD_CONTINUE_FORMAT), savedPuzzle_ + 1, savedPercent_);
          break;
        case MenuItem::Next: {
          label = tr(STR_GAME_CROSSWORD_NEXT);
          const int next = nextUnsolved(0);
          if (count_ > 0) {
            snprintf(note, sizeof(note), tr(STR_GAME_CROSSWORD_PUZZLE_SIZE_FORMAT), next + 1, index_[next].rows,
                     index_[next].cols);
          }
          break;
        }
        case MenuItem::Choose:
          label = tr(STR_GAME_CROSSWORD_CHOOSE);
          snprintf(note, sizeof(note), tr(STR_GAME_CROSSWORD_SOLVED_FORMAT), solvedCount(), count_);
          break;
        case MenuItem::HowTo:
          label = tr(STR_GAME_HOW_TO_PLAY);
          break;
      }
      y = menuRow(d_, hits_, kHitRow + i, y, label, note[0] ? note : nullptr);
    }
    const char* msg = status_ ? status_ : (count_ == 0 ? tr(STR_GAME_CROSSWORD_NO_BANK) : nullptr);
    if (msg) drawWrapped(d_, cf::face::note(), kSide, y + 4, pageW() - 2 * kSide, 2, msg);
  }

  void drawPager(const int pages, const int page) {
    const int by = pageH() - kButtonH - 20;
    const int bw = (pageW() - 2 * kSide - 12) / 2;
    button(d_, hits_, kHitPrev, kSide, by, bw, kButtonH, tr(STR_GAME_PREVIOUS), false);
    button(d_, hits_, kHitNextPage, kSide + bw + 12, by, bw, kButtonH, tr(STR_GAME_NEXT), page + 1 < pages);
  }

  void drawList() {
    char caption[32];
    snprintf(caption, sizeof(caption), tr(STR_GAME_PAGE_FORMAT), listPage_ + 1, listPages());
    header(d_, tr(STR_GAME_BACK), caption);
    int y = pageTitle(d_, kTop, tr(STR_GAME_CROSSWORD_CHOOSE)) + 8;
    const cf::Face lf = cf::face::rowLabel();
    focus_.passOver(kHitPrev, kHitNextPage);  // keys alone: Left/Right turn the pages
    for (int k = 0; k < kListPerPage; k++) {
      const int i = listPage_ * kListPerPage + k;
      if (i >= count_) break;
      const int h = 52;
      cf::frame(d_.gfx(), kSide, y, pageW() - 2 * kSide, h, 2);
      char label[48];
      snprintf(label, sizeof(label), tr(STR_GAME_CROSSWORD_PUZZLE_SIZE_FORMAT), i + 1, index_[i].rows, index_[i].cols);
      cf::text(d_.gfx(), lf, kSide + 16, centredBase(lf, y, h), label, cf::kInk, 240);
      char right[32] = {};
      if (progress_.isSolved(i)) {
        const unsigned s = progress_.seconds[i];
        snprintf(right, sizeof(right), tr(STR_GAME_CROSSWORD_SOLVED_TIME_FORMAT), s / 60, s % 60);
      } else if (hasSaved_ && i == savedPuzzle_) {
        snprintf(right, sizeof(right), "%d%%", savedPercent_);
      }
      cf::textRight(d_.gfx(), lf, pageW() - kSide - 16, centredBase(lf, y, h), right, cf::kInk, 160);
      hits_.add(kSide, y, pageW() - 2 * kSide, h, kHitListRow + i);
      y += h + 8;
    }
    drawPager(listPages(), listPage_);
  }

  // "<clue> (<length>)"
  void clueWithLength(const Word& w, char* out, const size_t n) const {
    snprintf(out, n, "%s (%d)", puzzle_->clue(w), w.length);
  }

  void activeClueText(const int w, char* out, const size_t n) const {
    const Word& word = puzzle_->words[w];
    char clue[kLineBytes + 16];
    clueWithLength(word, clue, sizeof(clue));
    snprintf(out, n, "%d %s \xC2\xB7 %s", word.number,
             word.dir == Dir::Across ? tr(STR_GAME_CROSSWORD_ACROSS) : tr(STR_GAME_CROSSWORD_DOWN), clue);
  }

  void drawPlaying() {
    char caption[32];
    snprintf(caption, sizeof(caption), tr(STR_GAME_CROSSWORD_DONE_FORMAT), percentDone());
    header(d_, tr(STR_GAME_MENU), caption);
    const GfxRenderer& r = d_.gfx();
    const cf::Face cf_ = cf::face::rowLabel();
    const int w = currentWord();
    int y = kTop + 8;  // under the back link's touch pad
    if (w >= 0) {
      char text[kLineBytes + 48];
      activeClueText(w, text, sizeof(text));
      const int step = cf::lineBox(cf_) + 3;
      // Two lines always (the longest clue in the bank takes two), so the grid does not move between clues.
      const int barH = 2 * step + 18;
      cf::frame(r, kSide, y, pageW() - 2 * kSide, barH, 2);
      drawWrapped(d_, cf_, kSide + 14, y + 9, pageW() - 2 * kSide - 28, 2, text, step);
      hits_.add(kSide, y, pageW() - 2 * kSide, barH, kHitType);
      y += barH + 10;
    }
    const int rows = puzzle_->rows;
    const int cols = puzzle_->cols;
    // As wide as the screen allows, and on a short screen (552 x 768) no taller than leaves the crossing clue's two
    // lines and the buttons under it.
    const int by = pageH() - kButtonH - 16;
    const int room = by - 12 - 2 * cf::lineBox(cf::face::note()) - 8 - y;
    const int cs = std::min(std::min(52, (pageW() - 16) / cols), room / rows);
    gridX_ = (pageW() - cols * cs) / 2;
    gridY_ = y;
    gridCs_ = cs;
    drawGrid(gridX_, gridY_, cs, w);
    y += rows * cs + 12;

    // The crossing word's clue, or a status line.
    const cf::Face nf = cf::face::note();
    if (status_) {
      drawWrapped(d_, nf, kSide, y, pageW() - 2 * kSide, 2, status_);
    } else {
      const Dir other = dir_ == Dir::Across ? Dir::Down : Dir::Across;
      const int cross = puzzle_->wordIndex(other, row_, col_);
      if (cross >= 0) {
        const Word& cw = puzzle_->words[cross];
        char clue[kLineBytes + 16];
        clueWithLength(cw, clue, sizeof(clue));
        char text[kLineBytes + 48];
        snprintf(text, sizeof(text), "%s: %d \xC2\xB7 %s",
                 other == Dir::Across ? tr(STR_GAME_CROSSWORD_ACROSS) : tr(STR_GAME_CROSSWORD_DOWN), cw.number, clue);
        drawWrapped(d_, nf, kSide, y, pageW() - 2 * kSide, 2, text);
      }
    }
    const int bw = (pageW() - 2 * kSide - 24) / 3;
    button(d_, hits_, kHitType, kSide, by, bw, kButtonH, tr(STR_GAME_CROSSWORD_TYPE), true);
    button(d_, hits_, kHitClues, kSide + bw + 12, by, bw, kButtonH, tr(STR_GAME_CROSSWORD_CLUE_LIST), false);
    button(d_, hits_, kHitTools, kSide + 2 * (bw + 12), by, bw, kButtonH, tr(STR_GAME_CROSSWORD_TOOLS), false);
    // Keys alone: the ring on the button the keys are on.
    if (keysOnly() && screen_ == Screen::Playing && button_ >= 0) {
      ringAround(d_, buttonX(button_), buttonsY(), buttonW(), kButtonH);
    }
  }

  void drawGrid(const int gx, const int gy, const int cs, const int activeWord) {
    const Puzzle& p = *puzzle_;
    const GfxRenderer& r = d_.gfx();
    const Word* aw = activeWord >= 0 ? &p.words[activeWord] : nullptr;
    const auto inActive = [&](const int rr, const int c) {
      if (!aw) return false;
      if (aw->dir == Dir::Across) return rr == aw->row && c >= aw->col && c < aw->col + aw->length;
      return c == aw->col && rr >= aw->row && rr < aw->row + aw->length;
    };
    const cf::Face nf = cf::face::label();
    const cf::Face lf = cs >= 40 ? cf::face::cardTitle() : cf::face::bodyStrong();
    for (int rr = 0; rr < p.rows; rr++) {
      for (int c = 0; c < p.cols; c++) {
        const int x = gx + c * cs;
        const int y = gy + rr * cs;
        if (p.block(rr, c)) {
          d_.fillRect(x, y, cs + 1, cs + 1, GxEPD_BLACK);
          continue;
        }
        const bool cursor = rr == row_ && c == col_;
        const bool active = inActive(rr, c);
        if (active && !cursor) cf::fill(r, x + 1, y + 1, cs - 1, cs - 1, cf::kLight);
        d_.drawRect(x, y, cs + 1, cs + 1, GxEPD_BLACK);
        // The selected square: a heavy frame inside it (a block is solid black, so a solid square would read as one).
        if (cursor) {
          for (int i = 1; i <= 4; i++) d_.drawRect(x + i, y + i, cs + 1 - 2 * i, cs + 1 - 2 * i, GxEPD_BLACK);
        }
        // A white tab behind the number and the letter keeps them readable on the dither.
        if (p.number[rr][c]) {
          char num[4];
          snprintf(num, sizeof(num), "%d", p.number[rr][c]);
          const int nw = cf::textWidth(r, nf, num) + 3;
          const int nh = cf::lineBox(nf) - 3;
          if (active && !cursor) d_.fillRect(x + 1, y + 1, nw, nh, GxEPD_WHITE);
          if (cursor) d_.fillRect(x + 5, y + 5, nw, nh, GxEPD_WHITE);
          cf::text(r, nf, cursor ? x + 6 : x + 2, cursor ? cf::baseline(nf, y + 5) : cf::baseline(nf, y), num, cf::kInk);
        }
        if (entries_[rr][c]) {
          const char s[2] = {entries_[rr][c], '\0'};
          const int top = y + (cs - cf::lineBox(lf)) / 2 + (cs >= 40 ? 5 : 2);
          const int tw = cf::textWidth(r, lf, s);
          if (active && !cursor) d_.fillRect(x + (cs - tw) / 2 - 2, top + 2, tw + 4, cf::lineBox(lf) - 2, GxEPD_WHITE);
          cf::text(r, lf, x + (cs - tw) / 2, cf::baseline(lf, top), s, cf::kInk);
        }
        const bool ink = true;
        if (marks_[rr][c] & kMarkWrong) d_.drawLine(x + 3, y + cs - 3, x + cs - 3, y + 3, ink);
        if (marks_[rr][c] & kMarkRevealed) {
          const int t = std::max(8, cs / 4);
          d_.fillTriangle(x + cs, y + cs - t, x + cs, y + cs, x + cs - t, y + cs, ink);
        }
      }
    }
    cf::frame(r, gx - 2, gy - 2, p.cols * cs + 5, p.rows * cs + 5, 2);
  }

  void drawTools() {
    header(d_, tr(STR_GAME_CROSSWORD_GRID));
    int y = pageTitle(d_, kTop, tr(STR_GAME_CROSSWORD_TOOLS)) + 14;
    y = menuRow(d_, hits_, kHitTool + 0, y, tr(STR_GAME_CROSSWORD_CHECK), tr(STR_GAME_CROSSWORD_CHECK_DESC));
    y = menuRow(d_, hits_, kHitTool + 1, y, tr(STR_GAME_CROSSWORD_REVEAL_LETTER));
    y = menuRow(d_, hits_, kHitTool + 2, y, tr(STR_GAME_CROSSWORD_REVEAL_WORD));
    menuRow(d_, hits_, kHitTool + 3, y, tr(STR_GAME_CROSSWORD_BACK_TO_PUZZLE), nullptr, true);
  }

  // --- clue list pages: an "Across" heading, its clues, a "Down" heading, its clues; a clue wraps to at most
  // two lines. ---
  int clueLines(const int i) const {
    char text[kLineBytes + 16];
    clueWithLength(puzzle_->words[i], text, sizeof(text));
    return std::min(2, countLines(d_.gfx(), cf::face::rowLabel(), text, pageW() - 2 * kSide - 64));
  }
  int clueRowH(const int i) const { return std::max(52, clueLines(i) * (cf::lineBox(cf::face::rowLabel()) + 3) + 18); }
  static constexpr int kHeadingH = 34;
  bool startsSection(const int i) const { return i == 0 || i == puzzle_->acrossCount; }

  // Calls fn(page, i, y, heading) for every clue in order: its page, its top and whether a section heading goes
  // above it (a section's first clue, and the first clue of every page, so a page always says Across or Down).
  template <typename Fn>
  void walkClues(Fn&& fn) const {
    const int top = kTop + 6;
    const int bottom = pageH() - kButtonH - 32;
    int page = 0;
    int y = top;
    for (int i = 0; i < puzzle_->wordCount; i++) {
      bool heading = startsSection(i) || y == top;
      const int need = clueRowH(i) + (heading ? kHeadingH : 0);
      if (y + need > bottom && y > top) {
        page++;
        y = top;
        heading = true;
      }
      if (!fn(page, i, y, heading)) return;
      y += clueRowH(i) + 6 + (heading ? kHeadingH : 0);
    }
  }

  int pageOfClue(const int target) const {
    int found = 0;
    walkClues([&](const int page, const int i, int, bool) {
      if (i == target) found = page;
      return i < target;
    });
    return found;
  }
  int cluePages() const {
    int last = 0;
    walkClues([&](const int page, int, int, bool) {
      last = page;
      return true;
    });
    return last + 1;
  }

  void drawClues() {
    cluePage_ = std::clamp(cluePage_, 0, cluePages() - 1);
    char caption[32];
    snprintf(caption, sizeof(caption), tr(STR_GAME_PAGE_FORMAT), cluePage_ + 1, cluePages());
    header(d_, tr(STR_GAME_CROSSWORD_GRID), caption);
    const GfxRenderer& r = d_.gfx();
    const cf::Face lf = cf::face::rowLabel();
    const cf::Face hf = cf::face::rowTitle();
    const int target = cluePage_;
    focus_.passOver(kHitPrev, kHitNextPage);  // keys alone: Left/Right turn the pages
    walkClues([&](const int page, const int i, int y, const bool heading) {
      if (page < target) return true;
      if (page > target) return false;
      if (heading) {
        cf::text(r, hf, kSide, centredBase(hf, y, kHeadingH),
                 i < puzzle_->acrossCount ? tr(STR_GAME_CROSSWORD_ACROSS) : tr(STR_GAME_CROSSWORD_DOWN), cf::kInk);
        y += kHeadingH;
      }
      const Word& w = puzzle_->words[i];
      const int rowH = clueRowH(i);
      cf::frame(r, kSide, y, pageW() - 2 * kSide, rowH, 2);
      char num[8];
      snprintf(num, sizeof(num), "%d", w.number);
      cf::text(r, cf::face::bodyStrong(), kSide + 12, cf::baseline(cf::face::bodyStrong(), y + 9), num, cf::kInk);
      char text[kLineBytes + 16];
      clueWithLength(w, text, sizeof(text));
      drawWrapped(d_, lf, kSide + 52, y + 9, pageW() - 2 * kSide - 64, 2, text, cf::lineBox(lf) + 3);
      hits_.add(kSide, y, pageW() - 2 * kSide, rowH, kHitClueRow + i);
      return true;
    });
    drawPager(cluePages(), cluePage_);
  }

  void drawSolved() {
    const uint32_t s = elapsed();
    char result[64];
    snprintf(result, sizeof(result), tr(STR_GAME_CROSSWORD_RESULT_FORMAT), current_ + 1, static_cast<unsigned>(s / 60),
             static_cast<unsigned>(s % 60));
    int revealed = 0;
    for (int r = 0; r < puzzle_->rows; r++)
      for (int c = 0; c < puzzle_->cols; c++) revealed += (marks_[r][c] & kMarkRevealed) ? 1 : 0;
    char help[48];
    if (revealed) {
      snprintf(help, sizeof(help), tr(STR_GAME_CROSSWORD_REVEALED_FORMAT), revealed);
    } else {
      snprintf(help, sizeof(help), "%s", tr(STR_GAME_CROSSWORD_NO_HELP));
    }
    dialog(d_, hits_, 400, tr(STR_GAME_CROSSWORD_SOLVED), result, help, tr(STR_GAME_CROSSWORD_NEXT), tr(STR_GAME_MENU));
  }
};

}  // namespace apps::crossword
