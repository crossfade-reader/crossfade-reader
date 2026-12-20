#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

// Audiobooks worked with the keys alone (8a: a reader without a touchscreen; apps/audioui/AudioKeys.h). The list and
// the book page put their targets in keys_ as they draw them (AudiobooksPages.cpp) and Confirm taps the ringed one
// where it is drawn, so a key does what a tap does. The player is drawn as on a touch reader, wheel and all; its stops
// are Speed, the sleep timer, the volume row, the wheel's MENU and its centre (addPlayerKeys(), addWheelKeys()). The
// lists over the wheel (MENU's, Chapters, Speed, Sleep timer) move their solid row.

#include <I18n.h>

#include <algorithm>

#include "AudiobooksApp.h"
#include "audio/ListenRules.h"

namespace apps::audiobooks {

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
void AudiobooksApp::addPlayerKeys() {
  if (np_.source != audio::Source::Book) return;
  const PlayerButtons b = playerButtons(d_, width_, speedX100(np_), np_);
  // Solid while not at 1.0x, and while a timer runs (WheelUi.cpp drawPlayerButtons()).
  keys_.add(b.speedX, kPlayerButtonsY, b.speedW, 44, kKeySpeed, 0,
            speedX100(np_) != 100 ? KeyPage::Ring::TightDark : KeyPage::Ring::Tight);
  keys_.add(b.sleepX, kPlayerButtonsY, b.sleepW, 44, kKeySleep, 0,
            b.left[0] ? KeyPage::Ring::TightDark : KeyPage::Ring::Tight);
  addVolumeRow(keys_, width_, kKeyVolume);
}

App::KeyResult AudiobooksApp::focusKey(const cf::ui::FocusKey& key) {
  if (busy_ != Busy::None) {
    if (key.kind == Kind::Back) return handleInput(AppButton::Back) ? KeyResult::Redraw : KeyResult::Close;
    return KeyResult::None;
  }
  switch (screen_) {
    case Screen::Player:
      return playerKey(key);
    case Screen::Menu:
    case Screen::Chapters:
    case Screen::Speeds:
    case Screen::Sleeps:
      return listKey(key);
    case Screen::Library:
      return libraryKey(key);
    case Screen::Book:
      return bookKey(key);
    case Screen::Find:
      return findKey(key);  // AudiobooksFind.cpp
    case Screen::Downloads:
      return downloadsKey(key);  // AudiobooksDownloads.cpp
  }
  return KeyResult::None;
}

// --- The player ---------------------------------------------------------------------------------------------------

// Back on the book page or the list: the ring on the book's Resume button, Listen on a LibriVox page, or the book's
// row (its cover in the covers view, which draws kKeyCell targets: as bookKey()'s Back).
void AudiobooksApp::focusOffPlayer() {
  if (screen_ == Screen::Book) {
    keys_.focusOn(kKeyResume);
  } else if (screen_ == Screen::Find) {
    keys_.focusOn(kKeyFindButton);
  } else if (screen_ == Screen::Library) {
    keys_.reset();
    for (int k = 0; k < entryCount() - libTop_; k++) {
      if (openInPlayer(entry(libTop_ + k))) keys_.focusOn(prefs_.grid ? kKeyCell : kKeyRow, k);
    }
  }
}

// The player (AudioKeys.h): Up/Down walk the ring through its stops top to bottom, a press going round at the ends;
// Left/Right are the wheel's left and right wherever the ring is (the previous / next chapter as the wheel's, held a
// scrub through the book), on the volume row the volume; Confirm does what a tap on the ringed stop does (the centre:
// play / pause).
App::KeyResult AudiobooksApp::playerKey(const cf::ui::FocusKey& key) {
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
        markDirty(true);
        return KeyResult::Redraw;
      }
      const cf::ui::SideHoldStep s = hold_.update(key);
      switch (s.kind) {
        case cf::ui::SideHoldStep::Kind::Tap:
          // The wheel's left or right (as drawn: the previous chapter at the left, right to left too).
          p.skip(s.right ? 1 : -1);
          p.snapshot(np_);
          markDirty(true);
          return KeyResult::Redraw;
        case cf::ui::SideHoldStep::Kind::Hold:
          // Through the whole book, in the ring's steps (30 s, growing as the hold goes on).
          if (np_.source != audio::Source::Book || np_.bookDurationMs == 0) return KeyResult::None;
          if (scrubNet_ == 0) {
            p.snapshot(np_);
            scrubFromMs_ = np_.bookPositionMs;
          }
          scrubNet_ += s.right ? 1 : -1;
          keyScrub_ = true;
          lastStepMs_ = millis();
          markDirty(true);  // as a wheel step's frame
          return KeyResult::Redraw;
        case cf::ui::SideHoldStep::Kind::End:
          if (!keyScrub_) return KeyResult::None;
          keyScrub_ = false;
          applyScrub();
          markDirty(true);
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
          if (np_.source != audio::Source::Book) return KeyResult::None;
          p.setSpeed(audio::rules::nextSpeed(speedX100(np_)) / 100.0f);  // as a tap: the next speed
          markDirty(true);
          break;
        case kKeySleep:
          if (np_.source != audio::Source::Book) return KeyResult::None;
          listFromMenu_ = false;
          openSleeps();
          break;
        case kKeyMenu:
          // As a tap on MENU: its list, on its first row.
          setScreen(Screen::Menu);
          cursor_ = 0;
          top_ = 0;
          break;
        case kKeyWheel:
          p.togglePause();  // the centre's press
          markDirty(true);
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

// MENU's list (Chapters, Speed, Sleep timer, Back to Library), Chapters, Speed and Sleep timer: the solid row is the
// cursor. Back: from MENU's list the player; from a list MENU's list opened, MENU's list again with its row on it (as
// MENU does there on a touch reader); from the sleep button's, the player.
App::KeyResult AudiobooksApp::listKey(const cf::ui::FocusKey& key) {
  const int n = listCount();
  switch (key.kind) {
    case Kind::Back:
      if (screen_ != Screen::Menu && listFromMenu_) {
        const Screen from = screen_;
        setScreen(Screen::Menu);
        cursor_ = menuRowFor(from);
        top_ = listTopFor(cursor_, 0, wheelListRows(), listCount());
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
      top_ = listTopFor(cursor_, top_, wheelListRows(), n);
      markDirty(true);  // the list's part above the wheel, as a step of the wheel's
      return KeyResult::Redraw;
    }
    case Kind::Left:
    case Kind::Right: {
      if (key.release) return KeyResult::None;
      const int before = cursor_;
      const int beforeTop = top_;
      cursor_ = listPage(cursor_, top_, wheelListRows(), n, cf::ui::sideStep(key.kind == Kind::Right, cf::rtl()));
      if (cursor_ == before && top_ == beforeTop) return KeyResult::None;
      markDirty(true);
      return KeyResult::Redraw;
    }
    case Kind::Confirm: {
      const Screen before = screen_;
      listSelect();
      if (screen_ == before) return KeyResult::Redraw;  // a chapter not on the card yet: nothing
      const bool list = screen_ == Screen::Chapters || screen_ == Screen::Speeds || screen_ == Screen::Sleeps;
      listFromMenu_ = before == Screen::Menu && list;  // from MENU's list: Back comes back to it
      if (!list && screen_ != Screen::Player) focusOffPlayer();  // Back to Library: as Back from the player
      return KeyResult::Redraw;
    }
    default:
      return KeyResult::None;
  }
}

// --- The list and the book page ----------------------------------------------------------------------------------

void AudiobooksApp::keyTap(const cf::ui::Hit& hit) {
  if (hit.id == kKeySegments) {
    segmentTap(static_cast<int>(prefs_.sort));  // the chosen one again: its order turned round
    return;
  }
  const int x = hit.x + hit.w / 2;
  const int y = hit.y + hit.h / 2;
  if (screen_ == Screen::Book) {
    bookTap(x, y);
  } else {
    libraryTap(x, y);
  }
}

// The segment as drawn (right to left mirrored), tapped at its centre.
void AudiobooksApp::segmentTap(const int segment) {
  const int sw = width_ - 2 * kPageMargin;
  const int cx = kPageMargin + sw * segment / model::kSortCount;
  const int cw = sw * (segment + 1) / model::kSortCount - sw * segment / model::kSortCount;
  libraryTap(mirrorX(d_, cx, cw) + cw / 2, model::segTop() + model::kSegH / 2);
}

App::KeyResult AudiobooksApp::libraryKey(const cf::ui::FocusKey& key) {
  cf::ui::Hit at{};
  const bool on = keys_.current(at);
  const int n = entryCount();
  const int per = perPage();
  const int cellId = prefs_.grid ? kKeyCell : kKeyRow;
  const auto rowTarget = [](const int id) { return id == kKeyRow || id == kKeyRowPlay || id == kKeyCell; };
  switch (key.kind) {
    case Kind::Back:
      return handleInput(AppButton::Back) ? KeyResult::Redraw : KeyResult::Close;
    case Kind::Up:
    case Kind::Down: {
      const bool down = key.kind == Kind::Down;
      const int from = keys_.find();
      // One book a press, the page following it (the Library's keys): past the last book on a page the next page's
      // first; before the first the previous page's last; from the last book of all round to the first (a press).
      if (on && from >= 0 && rowTarget(at.id)) {
        const bool more = cf::ui::walkStep(keys_.hits(), from, down ? 1 : -1, false, cf::rtl()) >= 0;
        if (down && !more) {
          if (libTop_ + per < n) {
            turnLibraryPage(1);
          } else if (!key.repeat && libTop_ > 0) {
            libTop_ = 0;
            covers_.clear();
            full_ = true;
          } else if (!key.repeat) {
            keys_.focusOn(cellId, 0);
            return KeyResult::Redraw;
          } else {
            return KeyResult::None;
          }
          keys_.focusOn(cellId, 0);
          return KeyResult::Redraw;
        }
        if (!down && at.value == 0 && at.id != kKeyRowPlay && libTop_ > 0) {
          turnLibraryPage(-1);
          keys_.focusOn(cellId, std::min(per, n - libTop_) - 1);
          return KeyResult::Redraw;
        }
      }
      return keys_.walk(down ? 1 : -1, !key.repeat) < 0 ? KeyResult::None : KeyResult::Redraw;
    }
    case Kind::Left:
    case Kind::Right: {
      if (key.release) return KeyResult::None;
      // Recent / Title / Author as tabs: the one before or after (a press goes round); a book's ring goes to the new
      // order's first book, the bar's stays on it.
      const int sel = static_cast<int>(prefs_.sort);
      const int to = cf::ui::focusStep(sel, model::kSortCount, cf::ui::sideStep(key.kind == Kind::Right, cf::rtl()),
                                       !key.repeat);
      if (to < 0 || to == sel) return KeyResult::None;
      segmentTap(to);
      if (on && rowTarget(at.id)) keys_.focusOn(cellId, 0);
      return KeyResult::Redraw;
    }
    case Kind::Confirm: {
      if (!on) return KeyResult::None;
      keyTap(at);
      if (screen_ == Screen::Book) keys_.focusOn(kKeyResume);  // a book's page opens with the ring on its button
      return closeRequested_ ? KeyResult::Close : KeyResult::Redraw;
    }
    default:
      return KeyResult::None;
  }
}

App::KeyResult AudiobooksApp::bookKey(const cf::ui::FocusKey& key) {
  if (!page_) return key.kind == Kind::Back ? KeyResult::Close : KeyResult::None;
  cf::ui::Hit at{};
  const bool on = keys_.current(at);
  switch (key.kind) {
    case Kind::Back: {
      const bool question = sheet_;
      const int booksIndex = pageBook();
      handleInput(AppButton::Back);
      if (question) {
        keys_.focusOn(kKeyBin);  // the question goes: the ring back on the bin
      } else {
        // The list: the ring on this book's row.
        keys_.reset();
        for (int k = 0; libTop_ + k < entryCount(); k++) {
          if (order_[libTop_ + k] == booksIndex) keys_.focusOn(prefs_.grid ? kKeyCell : kKeyRow, k);
        }
      }
      return KeyResult::Redraw;
    }
    case Kind::Up:
    case Kind::Down: {
      const bool down = key.kind == Kind::Down;
      const int from = keys_.find();
      if (!sheet_ && on && from >= 0 && at.id == kKeyChapter) {
        // The chapters one a press, their pages following.
        const bool more = cf::ui::walkStep(keys_.hits(), from, down ? 1 : -1, false, cf::rtl()) >= 0;
        if (down && !more && turnChapterPage(1)) {
          keys_.focusOn(kKeyChapter, pageChapterTop());
          return KeyResult::Redraw;
        }
        if (!down && at.value == pageChapterTop() && pageChapterTop() > 0) {
          const int last = pageChapterTop() - 1;
          if (turnChapterPage(-1)) {
            keys_.focusOn(kKeyChapter, last);
            return KeyResult::Redraw;
          }
        }
      }
      return keys_.walk(down ? 1 : -1, !key.repeat) < 0 ? KeyResult::None : KeyResult::Redraw;
    }
    case Kind::Left:
    case Kind::Right: {
      if (key.release) return KeyResult::None;
      const int step = cf::ui::sideStep(key.kind == Kind::Right, cf::rtl());
      if (sheet_) return keys_.walk(step, true) < 0 ? KeyResult::None : KeyResult::Redraw;  // Cancel | Delete
      // A plain list: Left/Right turn the chapters' page, a chapter's ring to the new page's first.
      if (!turnChapterPage(step)) return KeyResult::None;
      if (on && at.id == kKeyChapter) keys_.focusOn(kKeyChapter, pageChapterTop());
      return KeyResult::Redraw;
    }
    case Kind::Confirm: {
      if (!on) return KeyResult::None;
      keyTap(at);
      if (sheet_) keys_.focusOn(kKeyCancel);  // the question opens on Cancel
      if (screen_ == Screen::Player) keys_.focusOn(kKeyWheel);  // the player opens on its resting place
      return KeyResult::Redraw;
    }
    default:
      return KeyResult::None;
  }
}

}  // namespace apps::audiobooks

#endif  // CROSSFADE_AUDIO
