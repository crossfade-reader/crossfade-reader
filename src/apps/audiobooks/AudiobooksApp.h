#pragma once

/**
 * Audiobooks: books from /audiobooks on the SD card (audio::BookLibrary), played by audio::Player, so a book goes
 * on after the app closes.
 *
 * Library (design Audiobooks-Library): a Continue card for the book listened to last (cover, title, "Ch. 7 · name",
 * time left, a play button), then every book A-Z with its progress ("62%", "New", "Finished"). A tap opens a book
 * where it was left and plays it; a swipe up or down turns the page.
 *
 * Player (design Audiobooks-Player, the Music app's wheel layout): "Chapter 7 of 23" and the time left in the book,
 * the cover with title, author and chapter, the Speed button (0.8, 1.0, 1.2, 1.5, 1.75, 2.0x; remembered for every
 * audiobook) and the sleep timer's state, the chapter's progress and times, the volume. The ring scrubs through the
 * book (30 s steps, growing as one drag turns on), left / right are the previous / next chapter, the bottom is play /
 * pause, MENU a list: Chapters, Speed, Sleep timer, Library. The side buttons are the volume everywhere.
 */

#include <Controls.h>

#include <cstdint>
#include <vector>

#include "apps/App.h"
#include "apps/AppCanvas.h"
#include "apps/audioui/AudioUi.h"
#include "apps/audioui/WheelUi.h"
#include "audio/AudioPlayer.h"
#include "audio/BookLibrary.h"

namespace apps::audiobooks {

class AudiobooksApp final : public App {
 public:
  explicit AudiobooksApp(AppCanvas& canvas) : d_(canvas) {}

  void init(int width, int height) override;
  bool handleInput(AppButton button) override;
  void draw() override;
  bool tick() override;
  void exit() override;
  bool keepAwake() const override { return busy_ != Busy::None; }
  bool fullScreen() const override { return true; }
  bool themeHeader() const override { return false; }
  bool takeFullRefresh() override;
  bool wantsTouch() const override { return true; }
  bool handleTouch(AppTouch kind, int x, int y) override;
  bool takeCloseRequest() override {
    const bool r = closeRequested_;
    closeRequested_ = false;
    return r;
  }
  bool keyConfirm() const override { return false; }
  bool sideButtonsRepeat() const override { return true; }
  void volumeKey(int direction, bool repeat) override;

 private:
  enum class Screen : uint8_t { Library, Player, Menu, Chapters, Speeds, Sleeps };
  enum class Busy : uint8_t { None, Scan, Open };

  // Library
  void scan();
  void drawLibrary();
  void drawBusy();
  int libraryRowTop() const;
  int libraryRows() const;
  void libraryTap(int x, int y);
  void openBook(int index, bool continueCard);
  void refreshContinue();
  // Player and its lists
  void drawPlayer();
  void drawList();
  int listCount() const;
  void listLabel(int i, char* out, int cap) const;
  void listSelect();
  void openSleeps();
  void wheelTap(int x, int y);
  void setScreen(Screen s);
  void applyScrub();
  void markDirty(bool topOnly);

  AppCanvas& d_;
  int width_ = 480;
  int height_ = 800;
  Screen screen_ = Screen::Library;
  Busy busy_ = Busy::Scan;
  bool busyShown_ = false;
  bool full_ = true;
  bool noBooks_ = false;
  bool closeRequested_ = false;
  std::vector<audio::BookEntry> books_;
  int continueIndex_ = -1;
  int contChapter_ = 0;
  char contChapterTitle_[72] = {};
  uint32_t contLeftMs_ = 0;
  int libTop_ = 0;  // first row on the page
  int pendingOpen_ = -1;
  bool pendingContinue_ = false;
  // Touch
  bool fromHome_ = false;  // opened on the player from Home: Back from it leaves the app
  int downX_ = 0;
  int downY_ = 0;
  bool downOnRing_ = false;
  audioui::RingDrag ring_;
  int scrubNet_ = 0;  // net ring steps of the drag on the player
  uint32_t scrubFromMs_ = 0;
  unsigned long lastStepMs_ = 0;
  bool listMoved_ = false;
  // Lists
  int cursor_ = 0;
  int top_ = 0;
  // Player
  audio::NowPlaying np_;
  uint32_t drawnPosMs_ = 0;
  bool topOnly_ = false;
  audioui::VolumeKeys volumeKeys_;
  bool cardShown_ = false;
  audioui::CoverMaker covers_;
  audio::WheelFrames frames_;
};

}  // namespace apps::audiobooks
