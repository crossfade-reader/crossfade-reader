#pragma once

/**
 * Music, in the Classic look: the top half is a small "player screen"
 * (title bar with the play state and battery, a list with a solid highlight
 * bar, or Now Playing), the bottom half a touch wheel: drag round the ring to
 * scroll (one row per ~30 degrees, each step drawn at once since c.9.9), tap the
 * centre to select, MENU to go back, the left/right of the ring to skip and the
 * bottom to play or pause. On Now Playing dragging the ring scrubs through the
 * song (c.8.1). The side buttons are volume keys on every screen (a card shows
 * the level for a moment where the screen does not). Settings > Wheel: Off
 * shows full-screen lists with the usual tap bar instead; there ◀ ▶ page.
 *
 * Songs come from /music through audio::MusicLibrary's index; playback is
 * audio::Player's, so it goes on after the app closes.
 */

#include <Controls.h>

#include <atomic>
#include <cstdint>
#include <vector>

#include "apps/App.h"
#include "apps/AppCanvas.h"
#include "RadioPane.h"
#include "apps/audioui/AudioKeys.h"
#include "apps/audioui/AudioUi.h"
#include "audio/AudioPlayer.h"

namespace apps::music {

class MusicApp final : public App {
 public:
  explicit MusicApp(AppCanvas& canvas) : d_(canvas) {}

  void init(int width, int height) override;
  bool handleInput(AppButton button) override;
  void draw() override;
  bool tick() override;
  bool keepAwake() const override { return busy_ != Busy::None; }
  bool fullScreen() const override;
  bool themeHeader() const override { return false; }
  bool fullRefreshGrays() const override { return false; }
  bool takeFullRefresh() override;
  bool wantsTouch() const override { return wheel_; }
  bool handleTouch(AppTouch kind, int x, int y) override;
  bool takeCloseRequest() override {
    const bool r = closeRequested_;
    closeRequested_ = false;
    return r;
  }
  AppTap tapTarget(int id, int x, int y, bool held) override;
  // Touch: a sideways swipe only turns pages here (App::swipePages()).
  bool swipePages() const override { return busy_ == Busy::None && !blank() && cur().level != Level::NowPlaying; }
  Activity* takeScreen() override;
  void screenDone(const ActivityResult& result) override;
  AppHints hints() const override;
  bool sideButtonsRepeat() const override { return true; }
  void volumeKey(int direction, bool repeat) override;
  // Keys alone (8a, apps/audioui/AudioKeys.h): every screen drawn as on a touch reader (the wheel as the setting
  // has it), the lists one row a press, a ring on Now Playing's stops.
  bool takesFocusKeys() const override { return true; }
  KeyResult focusKey(const cf::ui::FocusKey& key) override;
  // Confirm held on a station: it becomes a favourite or stops being one (the long touch's stand-in).
  unsigned long confirmHoldMs() const override { return kKeyHoldMs; }

 private:
  static constexpr unsigned long kKeyHoldMs = 650;  // as long as a long touch (MusicApp.cpp kHoldMs)
  enum class Level : uint8_t {
    Menu,
    Playlists,
    PlaylistSongs,
    Artists,
    ArtistAlbums,
    Albums,
    AlbumSongs,
    Songs,
    Settings,
    NowPlaying,
    Radio,  // 7a: RadioPane's lists
  };
  enum class Busy : uint8_t { None, Check, Scan, Queue };
  struct Frame {
    Level level;
    int cursor;
    int top;
    uint32_t param;  // artist / album / playlist index
  };

  // Lists.
  int rowCount() const;
  void rowLabel(int i, char* out, size_t cap);
  void select();
  void back();
  bool atRoot() const { return depth_ == 0; }
  Frame& cur() { return stack_[depth_]; }
  const Frame& cur() const { return stack_[depth_]; }
  void push(Level level, uint32_t param);
  void moveCursor(int delta);
  int visibleRows() const;
  const char* levelTitle() const;
  void loadIds();  // ids_ for the song lists
  void playFrom(int index, bool shuffle);
  void wheelTapAt(int x, int y);
  void applyScrub();

  // Drawing.
  void drawTitleBar(const char* title);
  void drawList();
  void drawNowPlaying();
  void drawWheel();
  void drawBusy();
  void drawNoMusic();
  void drawRadioPlaying();
  // No music on the card and no radio in this build: the one screen that says how to add music.
  bool blank() const { return noMusic_ && !radio::Service::available(); }
  bool radioPlaying() const { return np_.source == audio::Source::Radio; }
  void radioAct(RadioPane::Act act);
  void radioRoom();
  RadioPane radio_;
  // 7a-2: a finger held still for kHoldMs is a long press (the touch layer sends this app none: AppActivity.cpp).
  bool radioHold(int x, int y);
  unsigned long pressMs_ = 0;
  int pressX_ = 0;
  int pressY_ = 0;
  bool pressLive_ = false;  // down, and not moved away since
  bool heldDone_ = false;   // the hold was acted on: the tap that follows its release is not
  Activity* pendingScreen_ = nullptr;

  AppCanvas& d_;
  int width_ = 480;
  int height_ = 800;
  bool wheel_ = true;
  bool full_ = true;  // the next frame is a full refresh
  Busy busy_ = Busy::Check;
  bool busyShown_ = false;
  unsigned long busyDrawn_ = 0;
  bool noMusic_ = false;
  Frame stack_[8];
  int depth_ = 0;
  audio::SongIds ids_;  // song ids of the current song list (PSRAM, as the player's queue)
  Level idsFor_ = Level::Menu;
  uint32_t idsParam_ = UINT32_MAX;
  audio::NowPlaying np_;
  // Wheel drag.
  bool openOnPlayer_ = false;  // opened from Home's carousel or now-playing bar: show Now Playing first
  bool fromHome_ = false;      // ...and Back from that Now Playing leaves the app
  void enterPlayerIfAsked();
  // 7a-11: opened on the player, the card's listing was put off; it runs when the app's own lists are first shown.
  bool checkOwed_ = false;
  void checkIfOwed();
  bool dragging_ = false;
  bool dragMoved_ = false;
  float lastAngle_ = 0.0f;
  float angleAcc_ = 0.0f;
  int turnDir_ = 0;  // the way the ring is being turned (+1 / -1), 0 before it has moved
  bool dirty_ = false;
  unsigned long lastMove_ = 0;
  int scrubSteps_ = 0;  // Now Playing: ring steps not yet sought to
  // Volume keys (volumeKey(), no render lock): applied at once; the screen
  // catches up from tick() when it is free.
  audioui::VolumeKeys volumeKeys_;
  bool cardShown_ = false;      // the volume card (side buttons)
  audioui::CoverMaker covers_;  // Now Playing drew a placeholder: the thumbnail is made on a tick
  uint32_t drawnPosMs_ = 0;     // the song position the times on screen were drawn for
  // c.9.9: wheel steps ask for a frame at once (audio::WheelFrames); a frame asked for by a step or by the times
  // redraws only the player screen above the wheel (the wheel is already in the framebuffer).
  audio::WheelFrames wheelFrames_;
  bool topOnlyFrame_ = false;
  void logWheelFrame();
  bool closeRequested_ = false;  // MENU at the top level: leave the app
  int pendingQueue_ = -1;
  bool pendingShuffle_ = false;
  // Keys alone: Now Playing's targets as drawn and the ring's place among them; Left/Right held scrub (keyScrub_:
  // the seek waits for the key to be let go). wheelRingShown_: the last frame drew the ring on the wheel (MENU or its
  // centre).
  audioui::KeyPage keys_;
  cf::ui::SideHold hold_;
  bool keyScrub_ = false;
  bool wheelRingShown_ = false;
  // Where the ring starts on Now Playing: the wheel's centre, or with the wheel off play / pause.
  int restingKey() const;
  void menuTap();  // the wheel's MENU tapped
  KeyResult playerKey(const cf::ui::FocusKey& key);
  KeyResult listKey(const cf::ui::FocusKey& key);
  KeyResult radioKey(const cf::ui::FocusKey& key);
  // Keys alone: a station list has just come after a fetch that held the main task. A Confirm already down then was
  // pressed on "Loading…", not on the list: it chooses nothing until Confirm has been seen up (tick()).
  bool confirmUpSeen_ = true;
};

}  // namespace apps::music
