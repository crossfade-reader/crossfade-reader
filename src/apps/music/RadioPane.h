#pragma once

/**
 * Radio inside Music (7a): the lists above the wheel between the Music menu's "Radio" row and Now Playing. A menu
 * (Favourites, Popular, Genres, Countries, Search, Now Playing), lists of genres and countries, and station lists
 * with two lines a row: the name, and its genre and country under it. The stations come from radio::Service; a
 * list that needs the network is fetched on a tick after the screen has said so.
 * MusicApp owns the title bar, the wheel and Now Playing, and passes the wheel's moves here while its level is Radio.
 */

#include "apps/AppCanvas.h"
#include "radio/RadioService.h"

namespace apps::music {

class RadioPane {
 public:
  enum class Act : uint8_t { None, Leave, NowPlaying, Keyboard };

  // From the Music menu: the Radio menu, as it was left.
  void enter();
  const char* title() const;
  // bottom: where the list's room ends (the wheel's line, or the screen's foot with the wheel off).
  void setRoom(int top, int bottom) {
    top_ = top;
    bottom_ = bottom;
  }
  void move(int delta);
  // Keys alone (8a): one row on or back; wrap (a press) goes round at the ends, a held key stops there. True: moved.
  bool step(int delta, bool wrap);
  // True: the page (or the cursor on it) moved.
  bool page(int direction);
  Act select();
  Act back();
  // A long press: the station under the cursor becomes a favourite, or stops being one. True: redraw.
  bool longPress();
  // A tap at y in the list's room: the cursor goes to that row. False: no row there.
  bool cursorTo(int y);
  // targetBase >= 0: each row is also a tap target (the wheel-off screens), ids targetBase + row.
  void draw(AppCanvas& d, int width, int targetBase);
  // True: redraw (a list arrived, or could not be had).
  bool tick();
  bool busy() const { return job_ != Job::None; }
  // Keys alone (8a): Back on "Loading…" before its fetch has started (the main task is free, so it has not): the list
  // is not fetched and the level it was for is left. False: nothing was waiting.
  bool cancel();
  // Keys alone: where the lists stand (the level shown and how deep), to tell a press that changed nothing.
  int depth() const { return depth_; }
  int rowHeightNow() const { return rowHeight(); }
  // The keyboard's text (Search).
  void searchFor(const char* text);
  // Now Playing's station as a favourite or not (a long press there).
  static bool toggleCurrentFavourite();
  // The heart drawn beside a favourite (Now Playing draws it too, as an outline for a station that is not one).
  static void drawHeart(AppCanvas& d, int x, int y, int size, bool black, bool outline = false);

 private:
  enum class Level : uint8_t { Menu, Favourites, Popular, Genres, GenreStations, Countries, CountryStations, Results };
  enum class Job : uint8_t { None, Popular, Genre, Country, Search, Countries };
  struct Frame {
    Level level;
    int cursor;
    int top;
  };
  Frame& cur() { return stack_[depth_]; }
  const Frame& cur() const { return stack_[depth_]; }
  void push(Level level);
  int count() const;
  int rowHeight() const;
  int visible() const;
  bool stationLevel() const;
  const radio::Station* stationAt(int i) const;
  void clamp();

  Frame stack_[4] = {{Level::Menu, 0, 0}};
  int depth_ = 0;
  int top_ = 56;
  int bottom_ = 400;
  Job job_ = Job::None;
  bool jobShown_ = false;
  bool failed_ = false;  // the list could not be had: the service's words are shown
  radio::StationList list_;
  radio::NamedList countries_;
  char named_[48] = {};   // the genre or country chosen (the list's title)
  char key_[40] = {};     // its tag or code
  char query_[64] = {};
};

}  // namespace apps::music
