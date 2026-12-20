#pragma once

#include <atomic>

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <cstdint>

#include "CfCovers.h"
#include "CfNowPlaying.h"
#include "activities/Activity.h"
#include "crossfade/recent/RecentItems.h"
#include "crossfade/recent/RecentMerge.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfUi.h"

namespace cf::home {

// The CrossFade Home (B-Home.dc.html): top bar, a cover carousel of recent books and audio, the centre item's
// title and grey line, a 2 px rule, the word menu (Books, Music, Audiobooks, Podcasts, More, Settings) and the
// now-playing bar while audio is loaded. Two more themes draw the same recent items and sections another way:
// Tiles (a Continue block over a grid of tiles, CfTiles.h) and Index (R2-Index-D.dc.html: a masthead with the day
// and the weather, Continue and two more recent items, and a numbered table of the sections and up to six
// shortcuts, CfIndexShortcuts.h).
//
// Carousel: swipe left / right (or tap a side stack, or the side buttons) moves one item with one refresh; tapping
// the centre resumes it. The list wraps around, so both stacks are filled once there are enough items.
// All card work (listing, thumbnail reads and making) runs on the main task; render() draws from memory.
// For trying on a device (serial "CMD:WIPE ON|OFF", until restart): a white wipe of the carousel before each move.
void setCarouselWipe(bool on);
// A player screen closed: the next Home frame is a full refresh (AppActivity::onExit).
void fullCleanOnNextHome();
// Serial "CMD:FADE EIGHTHS|SIX|PAIRS", until restart: the Home words in six steps of the 4x4 pattern (7a-23's default,
// the owner's "F": 16, 14, 12, 10, 8 and 6 sixteenths), in six steps of the 3 pixel pattern, or three tones in pairs.
enum class MenuFade : uint8_t { Eighths, Six, Pairs };
void setMenuFade(MenuFade fade);

class CfHomeActivity final : public Activity {
 public:
  CfHomeActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool cleanInitialRefresh)
      : Activity("Home", renderer, mappedInput), cleanInitialRefresh_(cleanInitialRefresh) {}
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool isHomeActivity() const override { return true; }

 private:
  std::atomic<bool> cleanNext_{false};  // the next frame is a cleaning (half) refresh
  bool coversCleanDue_ = false;         // covers still being made after a full clean get a half refresh
  int movesSinceClean_ = 0;             // carousel moves since the last cleaning refresh
  std::atomic<bool> wipeNext_{false};   // the carousel moved: wipe its area first, if that is switched on
  static constexpr int kMaxItems = recent::kHomePlaces;  // 7a: ten (RecentMerge.h has the rule)
  enum Hit : int16_t { HitCentre = 1, HitLeft, HitRight, HitMenu, HitPlayPause, HitNowPlaying, HitClosePlayer,
                       HitTile, HitRecent, HitWeather, HitShortcut, HitCalendar };
  enum class Menu : uint8_t { Books, Music, Audiobooks, Podcasts, More, Settings, Count };

  void buildList();
  void move(int delta);
  int wrap(int i) const { return count_ ? ((i % count_) + count_) % count_ : 0; }
  // Which items sit at each place now: centre, then left 0..2 and right 0..2 (-1 = empty).
  void placements(int& centre, int left[3], int right[3]) const;
  void loadVisibleThumbs();
  bool makeOneThumb();
  void resumeCentre();
  void openMenu(Menu m);
  // The three Home layouts (Settings > Display > Home theme). Fade and Solid are the carousel.
  void renderCarousel();
  void renderTiles();
  void renderIndex();
  void resumeItem(int index);
  void tapTile(int index);
  // The weather page and the Horoscope page, over Home.
  // update: the page runs its Update by itself when it opens (a Wi-Fi session's jobs, after its restart).
  void openWeather(bool update = false);
  void openHoroscope(bool update = false);
  void openTransit(bool update);
  // startDay: the agenda opens at that day (days after today).
  void openCalendar(int startDay = 0, bool update = false);
  int drawUpcomingRow(int x, int y, int w);
  // One row of the Index list from y: name (and tail, never cut) wrapped onto two lines where needed, the tag at the
  // right. Returns its height.
  int drawListRow(int x, int y, int w, const char* tag, const char* name, const char* tail);
  // An Index shortcut: an app, or one of the two pages.
  void openShortcut(int index);
  int continuePercent_ = -1;  // how far the first recent item is read (a book), 0-100; -1 when not known
  bool swipeTile(int x, int y, int delta);
  // What a tap on one of Home's targets does (a tap, or Confirm on the keys' focus).
  void tapHit(const ui::Hit& hit);
  // A Tiles widget fetches (the Transit tile's tap, the Calendar tile's "Tap to load"): one Wi-Fi session.
  void fetchWidgets();
  void fetchCalendars(int tileIndex);
  // 8a, a reader without a touchscreen (crossfade/ui/CfFocus.h). The keys' pass; true when it took the pass.
  // Fade and Solid: Up/Down move through the cover and the words, Left/Right turn the carousel. Tiles and Index (the
  // owner's mapping, after the older button firmware's Cosmos home): Up/Down walk the outline block to block, one a
  // press (walkRank(): Tiles the Continue block, the tiles across each row and down, the now-playing bar; Index the
  // blocks over the table top to bottom, then the table by its printed numbers, the bar); Left/Right turn the
  // outlined tile's pages in place (a tile of one page: nothing; in the now-playing bar they move along it, as
  // before); on Tiles Confirm held kTileRefreshMs refreshes the outlined tile.
  bool homeKeys();
  static int walkRank(const ui::Hit& hit, const void* ctx);
  ui::FocusKeys walkKeys_;  // Tiles and Index: their keys (Fade and Solid use focus_'s own)
  // The widget tile's page, turned by delta (round); false when it has one page only.
  bool turnTilePage(int index, int delta);
  void refreshTile(int index);
  static constexpr unsigned long kTileRefreshMs = 3000;
  // The keys' focus and the boxes its ring goes around where they are not the tap targets (the words, the cover,
  // the now-playing bar's buttons). Render task fills ringBoxes_, as hits_.
  ui::PageFocus focus_{skipTarget};
  ui::HitTable ringBoxes_;
  static bool skipTarget(const ui::Hit& hit, const void* ctx);
  uint8_t tilePage_[10] = {};  // the page each widget tile shows
  uint32_t calendarVersion_ = 0;  // cf::calendar::version() last drawn
  uint32_t cosmosVersion_ = 0;  // cf::cosmos::version() last drawn
  uint32_t cosmosTickMs_ = 0;
  uint32_t widgetVersion_ = 0;  // apps::widgets::version() last drawn
  int lastMinute_ = -1;        // the clock tile redraws when the minute changes

  const bool cleanInitialRefresh_;
  bool firstRenderDone_ = false;
  recent::Item* items_ = nullptr;  // PSRAM, kMaxItems
  int count_ = 0;
  int centre_ = 0;
  Thumb thumbs_[kMaxItems];
  bool thumbTried_[kMaxItems] = {};  // looked for on the card (and made, or failed to)
  bool thumbWanted_[kMaxItems] = {};
  ui::HitTable hits_;
  NowPlayingBar np_;
};

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
