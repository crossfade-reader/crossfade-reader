#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

// Podcasts worked with the keys alone (8a: a reader without a touchscreen; apps/audioui/AudioKeys.h). The list puts
// its targets in keys_ as it draws them (PodcastsApp.cpp drawList()) and Confirm taps the ringed one where it is
// drawn, so a key does what a tap does. The player is drawn as on a touch reader, wheel and all; its stops are Speed,
// the sleep timer, the volume row, the wheel's MENU and its centre (addPlayerKeys(), addWheelKeys()). The lists over
// the wheel (MENU's, Speed, Sleep timer) move their solid row.

#include <algorithm>

#include "PodcastsApp.h"
#include "audio/ListenRules.h"

namespace apps::podcasts {

using namespace apps::audioui;
using audio::Player;
using audio::PlayState;
using Kind = cf::ui::FocusKey::Kind;

namespace {

uint16_t speedX100(const audio::NowPlaying& np) { return static_cast<uint16_t>(np.speed * 100.0f + 0.5f); }

}  // namespace

// The player's stops above the wheel, as drawn (nothing is drawn here): Speed and the sleep timer (their rings tight:
// the title column's ink ends 3 px above them; on a solid button a line of paper inside its edge too) and the volume
// row.
void PodcastsApp::addPlayerKeys() {
  if (np_.source != audio::Source::Podcast) return;
  const PlayerButtons b = playerButtons(d_, width_, speedX100(np_), np_);
  keys_.add(b.speedX, kPlayerButtonsY, b.speedW, 44, kKeySpeed, 0,
            speedX100(np_) != 100 ? KeyPage::Ring::TightDark : KeyPage::Ring::Tight);
  keys_.add(b.sleepX, kPlayerButtonsY, b.sleepW, 44, kKeySleep, 0,
            b.left[0] ? KeyPage::Ring::TightDark : KeyPage::Ring::Tight);
  addVolumeRow(keys_, width_, kKeyVolume);
}

App::KeyResult PodcastsApp::focusKey(const cf::ui::FocusKey& key) {
  if (busy_) {
    if (key.kind == Kind::Back) return handleInput(AppButton::Back) ? KeyResult::Redraw : KeyResult::Close;
    return KeyResult::None;
  }
  switch (screen_) {
    case Screen::Player:
      return playerKey(key);
    case Screen::Menu:
    case Screen::Speeds:
    case Screen::Sleeps:
      return menuKey(key);
    case Screen::List:
    case Screen::ShowEpisodes:
      return listKey(key);
    case Screen::Find:
      return findKey(key);
  }
  return KeyResult::None;
}

// Find: its pane takes the keys (FindPane.h key()); what it asks for (the keyboard, leaving) as a tap's.
App::KeyResult PodcastsApp::findKey(const cf::ui::FocusKey& key) {
  if (!find_) return KeyResult::None;
  bool redraw = false;
  bool turned = false;
  const FindPane::Act act = find_->key(key, redraw, turned);
  if (act != FindPane::Act::None) findAct(act);  // Leave: closeFind() puts the ring on the Find row
  if (!redraw && act == FindPane::Act::None) return KeyResult::None;
  // Another page or level drawn whole, as after a tap or a swipe; the ring moved on the page: a fast refresh.
  if (turned || act != FindPane::Act::None) full_ = true;
  return KeyResult::Redraw;
}

// --- The player ---------------------------------------------------------------------------------------------------

// The list the player was left for: the ring on the episode's row when it is on the page shown.
void PodcastsApp::focusOffPlayer() {
  const int playing = playingRow();
  keys_.reset();
  for (int i = top_; i < static_cast<int>(items_.size()); i++) {
    if (items_[i] == playing) keys_.focusOn(kKeyRow, i);
  }
}

// The player (AudioKeys.h): Up/Down walk the ring through its stops top to bottom, a press going round at the ends;
// Left/Right are the wheel's left and right wherever the ring is (-15 / +30 s, held a scrub through the episode), on
// the volume row the volume; Confirm does what a tap on the ringed stop does (the centre: play / pause).
App::KeyResult PodcastsApp::playerKey(const cf::ui::FocusKey& key) {
  Player& p = Player::get();
  cf::ui::Hit at{};
  const bool on = keys_.current(at);
  switch (key.kind) {
    case Kind::Back: {
      hold_.cancel();
      keyScrub_ = false;
      applyScrub();
      if (!handleInput(AppButton::Back)) return KeyResult::Close;  // opened from Home: back there
      focusOffPlayer();
      return KeyResult::Redraw;
    }
    case Kind::Up:
    case Kind::Down:
      return keys_.walk(key.kind == Kind::Down ? 1 : -1, !key.repeat) < 0 ? KeyResult::None : KeyResult::Redraw;
    case Kind::Left:
    case Kind::Right: {
      const bool right = key.kind == Kind::Right;
      if (on && at.id == kKeyVolume && !hold_.holding()) {
        // A level: the press and its repeats step it (5 %), as the side keys do on a touch reader; nothing on the
        // release. The frame changes only the part above the wheel, as a volume key's does.
        if (key.release) return KeyResult::None;
        hold_.cancel();
        volumeKeys_.key(right ? 1 : -1, key.repeat);
        volumeKeys_.takeRedraw();  // drawn now: no second frame from tick()
        p.snapshot(np_);
        topOnly_ = true;
        return KeyResult::Redraw;
      }
      const cf::ui::SideHoldStep s = hold_.update(key);
      switch (s.kind) {
        case cf::ui::SideHoldStep::Kind::Tap:
          // The wheel's left or right (as drawn: -15 at the left, right to left too).
          p.jump(s.right ? 30 : -15);
          p.snapshot(np_);
          topOnly_ = true;
          return KeyResult::Redraw;
        case cf::ui::SideHoldStep::Kind::Hold:
          // Through the episode, in the ring's steps (30 s, growing as the hold goes on).
          if (np_.source != audio::Source::Podcast || np_.durationMs == 0) return KeyResult::None;
          if (scrubNet_ == 0) {
            p.snapshot(np_);
            scrubFromMs_ = np_.positionMs;
          }
          scrubNet_ += s.right ? 1 : -1;
          keyScrub_ = true;
          lastStepMs_ = millis();
          topOnly_ = true;  // as a wheel step's frame
          return KeyResult::Redraw;
        case cf::ui::SideHoldStep::Kind::End:
          if (!keyScrub_) return KeyResult::None;
          keyScrub_ = false;
          applyScrub();
          topOnly_ = true;
          return KeyResult::Redraw;
        case cf::ui::SideHoldStep::Kind::None:
          break;
      }
      return KeyResult::None;
    }
    case Kind::Confirm: {
      if (!on) return KeyResult::None;
      switch (at.id) {
        case kKeySpeed:
          if (np_.source != audio::Source::Podcast) return KeyResult::None;
          p.setSpeed(audio::rules::nextSpeed(speedX100(np_)) / 100.0f);  // as a tap: the next speed
          topOnly_ = true;
          break;
        case kKeySleep:
          if (np_.source != audio::Source::Podcast) return KeyResult::None;
          listFromMenu_ = false;
          openSleeps();
          break;
        case kKeyMenu:
          // As a tap on MENU: its list, on its first row.
          setScreen(Screen::Menu);
          cursor_ = 0;
          wtop_ = 0;
          break;
        case kKeyWheel:
          p.togglePause();  // the centre's press
          topOnly_ = true;
          break;
        default:
          return KeyResult::None;
      }
      p.snapshot(np_);
      return KeyResult::Redraw;
    }
    default:
      return KeyResult::None;
  }
}

// MENU's list (Speed, Sleep timer, Episodes), Speed and Sleep timer: the solid row is the cursor. Back: from MENU's
// list the player; from a list MENU's list opened, MENU's list again with its row on it (as MENU does there on a touch
// reader); from the sleep button's, the player.
App::KeyResult PodcastsApp::menuKey(const cf::ui::FocusKey& key) {
  const int n = listCount();
  switch (key.kind) {
    case Kind::Back:
      if (screen_ != Screen::Menu && listFromMenu_) {
        cursor_ = menuRowFor(screen_);
        setScreen(Screen::Menu);
        wtop_ = listTopFor(cursor_, 0, wheelListRows(), listCount());
      } else {
        setScreen(Screen::Player);
      }
      listFromMenu_ = false;
      return KeyResult::Redraw;
    case Kind::Up:
    case Kind::Down: {
      const int to = listStep(cursor_, n, key.kind == Kind::Down ? 1 : -1, key.repeat);
      if (to < 0 || to == cursor_) return KeyResult::None;
      cursor_ = to;
      wtop_ = listTopFor(cursor_, wtop_, wheelListRows(), n);
      topOnly_ = true;  // the list's part above the wheel, as a step of the wheel's
      return KeyResult::Redraw;
    }
    case Kind::Left:
    case Kind::Right: {
      if (key.release) return KeyResult::None;
      const int before = cursor_;
      const int beforeTop = wtop_;
      cursor_ = listPage(cursor_, wtop_, wheelListRows(), n, cf::ui::sideStep(key.kind == Kind::Right, cf::rtl()));
      if (cursor_ == before && wtop_ == beforeTop) return KeyResult::None;
      topOnly_ = true;
      return KeyResult::Redraw;
    }
    case Kind::Confirm: {
      // A speed or a timer chosen: back on the player, the ring still on the stop that opened the list.
      const Screen before = screen_;
      listSelect();
      const bool list = screen_ == Screen::Speeds || screen_ == Screen::Sleeps;
      listFromMenu_ = before == Screen::Menu && list;  // from MENU's list: Back comes back to it
      if (screen_ == Screen::List) focusOffPlayer();      // MENU > Episodes: as Back from the player
      return KeyResult::Redraw;
    }
    default:
      return KeyResult::None;
  }
}

// --- The list -------------------------------------------------------------------------------------------------------

App::KeyResult PodcastsApp::listKey(const cf::ui::FocusKey& key) {
  cf::ui::Hit at{};
  const bool on = keys_.current(at);
  const bool rowish = on && (at.id == kKeyRow || at.id == kKeyRowButton || at.id == kKeyMark ||
                             at.id == kKeyDeleteDl || at.id == kKeyRemove || at.id == kKeyGroup);
  switch (key.kind) {
    case Kind::Back: {
      // An open row closes first (as a sheet does); then Back is the page's back link.
      if (open_ >= 0) {
        open_ = -1;
        full_ = true;
        return KeyResult::Redraw;
      }
      const bool episodes = screen_ == Screen::ShowEpisodes;
      const int show = show_;
      if (!handleInput(AppButton::Back)) return KeyResult::Close;
      if (episodes && screen_ == Screen::List) {
        // The Shows tab again: the ring on the show's row when it is on the page shown.
        keys_.reset();
        for (int i = top_; i < static_cast<int>(items_.size()); i++) {
          if (tab_ == Tab::Shows && items_[i] == show) keys_.focusOn(kKeyRow, i);
        }
      }
      return KeyResult::Redraw;
    }
    case Kind::Up:
    case Kind::Down: {
      const bool down = key.kind == Kind::Down;
      const int from = keys_.find();
      // A row a press (its button, an open row's buttons after it), the page following: past the last row on a page
      // the next page's first; before the first the previous page's last.
      if (rowish && from >= 0) {
        const bool more = cf::ui::walkStep(keys_.hits(), from, down ? 1 : -1, false, cf::rtl()) >= 0;
        if (down && !more && turnPage(1)) {
          keys_.focusOn(kKeyRow, top_);
          return KeyResult::Redraw;
        }
        if (down && !more && !key.repeat && !items_.empty()) {
          // Past the last row of all, a press goes round to the first (the Audiobooks list does the same).
          if (top_ > 0) {
            top_ = 0;
            open_ = -1;
            full_ = true;
          }
          keys_.focusOn(kKeyRow, 0);
          return KeyResult::Redraw;
        }
        if (!down && at.id == kKeyRow && at.value == top_ && top_ > 0 && turnPage(-1)) {
          keys_.focusOn(kKeyRow, top_ + pageSize(top_) - 1);
          return KeyResult::Redraw;
        }
      }
      return keys_.walk(down ? 1 : -1, !key.repeat) < 0 ? KeyResult::None : KeyResult::Redraw;
    }
    case Kind::Left:
    case Kind::Right: {
      if (key.release) return KeyResult::None;
      const int step = cf::ui::sideStep(key.kind == Kind::Right, cf::rtl());
      if (screen_ == Screen::List) {
        // New / Shows / On device: the tab before or after (a press goes round); a row's ring goes to the new tab's
        // first row, the bar's stays on it.
        const int tab = static_cast<int>(tab_);
        const int to = cf::ui::focusStep(tab, 3, step, !key.repeat);
        if (to < 0 || to == tab) return KeyResult::None;
        tabTap(to);
        if (rowish) keys_.focusOn(kKeyRow, 0);
        return KeyResult::Redraw;
      }
      // A show's episodes: a plain list, Left/Right turn its page.
      if (!turnPage(step)) return KeyResult::None;
      if (rowish) keys_.focusOn(kKeyRow, top_);
      return KeyResult::Redraw;
    }
    case Kind::Confirm: {
      if (!on || at.id == kKeyTabs) return KeyResult::None;  // the chosen tab tapped again does nothing
      const Screen before = screen_;
      listTap(at.x + at.w / 2, at.y + at.h / 2);
      if (screen_ == Screen::Player) {
        keys_.focusOn(kKeyWheel);  // the player opens on its resting place
      } else if (screen_ == Screen::ShowEpisodes && before == Screen::List) {
        keys_.focusOn(kKeyRow, 0);  // a show's episodes open with the ring on the first
      }
      return closeRequested_ ? KeyResult::Close : KeyResult::Redraw;
    }
    default:
      return KeyResult::None;
  }
}

}  // namespace apps::podcasts

#endif  // CROSSFADE_AUDIO
