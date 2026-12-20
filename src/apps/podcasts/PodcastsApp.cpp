#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalStorage.h>
#include <I18n.h>
#include <PsramAlloc.h>
#include <TrustedTime.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <new>
#include <string>
#include <variant>

#include "PodcastDownloads.h"
#include "PodcastSync.h"
#include "PodcastsApp.h"
#include "StatusLine.h"
#include "radio/CardDownload.h"
#include "radio/DownloadRules.h"
#include "radio/FastDownload.h"
#include "radio/RadioDevice.h"
#include "activities/ActivityResult.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "apps/AudioApps.h"
#include "audio/AudioLog.h"
#include "audio/AudioSettings.h"
#include "audio/ListenRules.h"
#include "audio/PodcastLibrary.h"
#include "crossfade/ui/CfDates.h"
#include "crossfade/ui/CfGfx.h"

// The firmware's renderer and input, defined in main.cpp.
extern GfxRenderer renderer;
extern MappedInputManager mappedInputManager;

namespace apps::podcasts {

using namespace apps::audioui;
using audio::Player;
using audio::PlayState;
using audio::podcast::Library;
using audio::podcast::Row;

namespace {

constexpr int kSegH = 44;
// The approved mock-up's sizes (R2-Podcasts-Expanded): 96 px rows, a 64 px cover, a 52 px button.
constexpr int kRowH = 96;
constexpr int kRowCover = 64;
constexpr int kRowButton = 52;
constexpr int kNoteH = 70;  // the note at the foot of the list
// On device with a Downloading group (6i): a section label over each part, and the group's Download now button.
constexpr int kLabelH = 32;
constexpr int kGroupButtonH = 44;
constexpr int kGroupButtonBlock = 8 + kGroupButtonH + 8;
// The session's record keeps the tab and the page in one byte.
constexpr uint8_t kArgTabMask = 0x03;
constexpr int kArgPageShift = 2;
constexpr int kArgMaxPage = 0xFF >> kArgPageShift;
// The open row: a 2 px frame 10 px wider than the list on each side, 12 px above the cover, 10 to the title, 8 to
// the description, 12 to the two 44 px buttons, 12 below them.
constexpr int kOpenOutset = 10;
constexpr int kOpenTop = 14;  // frame + 12
constexpr int kOpenButtonH = 44;
constexpr int kOpenBottom = 14;
constexpr int kOpenMaxH = 400;  // about half the screen
constexpr int kOpenTitleLines = 6;
constexpr unsigned long kRestMs = 280;
constexpr uint32_t kTimesEveryMs = 5000;
constexpr int kSwipe = 60;

constexpr audio::SleepTimer kSleeps[] = {audio::SleepTimer::Off,   audio::SleepTimer::Min15,
                                         audio::SleepTimer::Min30, audio::SleepTimer::Min45,
                                         audio::SleepTimer::Min60, audio::SleepTimer::EndOfChapter};
constexpr int kSleepCount = 5;  // no chapters in an episode: "End of chapter" is not offered

enum MenuItem : int { kMenuSpeed, kMenuSleep, kMenuEpisodes, kMenuCount };

void* psram(const size_t n) {
  void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  return p ? p : malloc(n);
}

const char* sleepName(const audio::SleepTimer t) {
  switch (t) {
    case audio::SleepTimer::Off:
      return tr(STR_STATE_OFF);
    case audio::SleepTimer::Min15:
      return tr(STR_AUDIO_SLEEP_15);
    case audio::SleepTimer::Min30:
      return tr(STR_AUDIO_SLEEP_30);
    case audio::SleepTimer::Min45:
      return tr(STR_AUDIO_SLEEP_45);
    case audio::SleepTimer::Min60:
      return tr(STR_AUDIO_SLEEP_60);
    case audio::SleepTimer::EndOfChapter:
      return tr(STR_AUDIO_SLEEP_END_OF_CHAPTER);
  }
  return "";
}

uint16_t speedX100(const audio::NowPlaying& np) { return static_cast<uint16_t>(np.speed * 100.0f + 0.5f); }

// "28 Nov", "Nov 28, 2025" for another year than the clock's, "Today" (UTC, like dateLabel()). "" when unknown.
// 6p: in the UI language's own form (cf::dates): English keeps the month's name, other languages are numeric
// ("28.11.", "28/11", "11. 28.").
void shortDate(const int64_t published, char* out, const size_t cap) {
  if (cap == 0) return;
  out[0] = '\0';
  if (published <= 0) return;
  const time_t at = static_cast<time_t>(published);
  struct tm p {};
  if (!gmtime_r(&at, &p)) return;
  // The firmware's trusted clock (the RTC or a time sync); 0 while it has none: then no "Today" and no year.
  const int64_t trusted = trustedtime::trustedNow();
  const time_t now = static_cast<time_t>(trusted);
  struct tm t {};
  const bool clockSet = trusted > 0 && gmtime_r(&now, &t) != nullptr;
  if (clockSet && published / 86400 == trusted / 86400) {
    snprintf(out, cap, "%s", tr(STR_PODCAST_TODAY));
  } else {
    cf::dates::utcDate(published, out, cap, clockSet && p.tm_year != t.tm_year);
  }
}

// The mock-up's sizes in the faces there are: 19 px bold (row titles, the open row's buttons, the tabs) is the
// 10-point bold face; the show's name above a title is the smallest face in capitals.
Face rowTitle() { return label(); }

int showLabel(AppCanvas& d, const int x, const int y, const char* s, const int maxW) {
  // 6p: capitals in any script (cf::upper), not only a to z.
  char caps[100];
  cf::upper(s, caps, sizeof(caps));
  return textFrom(d, sansMini(), x, y, caps, maxW);
}

// The list's lines of a paragraph (the open row's description): against the right edge when it reads right to left
// (cf::rtlText of the whole), else at the left, as the CrossFade pages set a paragraph.
void paragraphLine(AppCanvas& d, const Face f, const int x, const int w, const int y, const char* line, const bool right) {
  if (right) {
    textRight(d, f, x + w, y, line);
  } else {
    text(d, f, x, y, line);
  }
}

}  // namespace

void PodcastsApp::init(const int width, const int height) {
  width_ = width;
  height_ = height;
  Library::setAllocator(&psram, &free);
  Player::get().prepareOutput();  // not the wired USB host: that starts with the first play
  Player::get().snapshot(np_);
  busy_ = true;
  busyShown_ = false;
  fromHome_ = false;
  if (audio_apps::takeOpenOnPlayer("podcasts") && np_.source == audio::Source::Podcast) {
    screen_ = Screen::Player;
    fromHome_ = true;
  }
  // Keys alone: the ring starts on the player's resting place (the wheel's centre), or on the list's first row.
  if (screen_ == Screen::Player) {
    keys_.focusOn(kKeyWheel);
  } else {
    keys_.focusOn(kKeyRow, 0);
  }
  // Reopened by the restart that ends a Wi-Fi session: what that did is still to be said, and the list goes back
  // to the show, tab and page the session ended on (once per start-up).
  if (!note_[0]) snprintf(note_, sizeof(note_), "%s", sync::lastSummary());
  static bool returned = false;
  restartReturn_ = false;
  if (!returned && net::bootHas() && net::bootScreen() == net::Screen::Podcasts) {
    returned = true;
    returnPending_ = true;
    restartReturn_ = true;
    const uint8_t arg = net::bootArg();
    tab_ = static_cast<Tab>(std::min<int>(arg & kArgTabMask, static_cast<int>(Tab::Device)));
    returnPage_ = arg >> kArgPageShift;
  }
  if (apps::audio_apps::podcastsShowRequested()) returnPending_ = true;  // from Home's Podcasts tile
  // 7a-18: what the download task changes in the index and the group, taken in as it happens (work::watch()).
  if (radio::card::available()) work::watch(&PodcastsApp::workChanged, this);
  full_ = true;
}

void* PodcastsApp::operator new(const std::size_t bytes) {
  void* p = psram::alloc(bytes);
  if (!p) std::abort();  // what the toolchain's operator new does in this build (no exceptions)
  return p;
}
void* PodcastsApp::operator new(const std::size_t bytes, const std::nothrow_t&) noexcept { return psram::alloc(bytes); }
void PodcastsApp::operator delete(void* p) noexcept { std::free(p); }
void PodcastsApp::operator delete(void* p, const std::nothrow_t&) noexcept { std::free(p); }

PodcastsApp::~PodcastsApp() {
  if (radio::card::available()) work::watch(nullptr, nullptr);
}

void PodcastsApp::exit() {
  if (radio::card::available()) work::watch(nullptr, nullptr);
  PodcastSyncActivity::setHost({});
  FindPane::destroy(find_);
  find_ = nullptr;
  Player::get().saveNow();
  delete pendingScreen_;
  pendingScreen_ = nullptr;
}

bool PodcastsApp::takeFullRefresh() {
  const bool r = full_;
  full_ = false;
  return r;
}

void PodcastsApp::volumeKey(const int direction, const bool repeat) { volumeKeys_.key(direction, repeat); }

void PodcastsApp::note(const char* text) { snprintf(note_, sizeof(note_), "%s", text ? text : ""); }

void PodcastsApp::setScreen(const Screen s) {
  const bool wasWheel =
      screen_ == Screen::Player || screen_ == Screen::Menu || screen_ == Screen::Speeds || screen_ == Screen::Sleeps;
  const bool wheel = s == Screen::Player || s == Screen::Menu || s == Screen::Speeds || s == Screen::Sleeps;
  screen_ = s;
  if (wheel && wasWheel) {
    topOnly_ = true;
  } else {
    full_ = true;
  }
  covers_.clear();
  if (s == Screen::Player && !wasWheel) keys_.focusOn(kKeyWheel);  // keys alone: the player opens on its resting place
}

// --- The list ----------------------------------------------------------------------

void PodcastsApp::reload() {
  Library::get().load();
  downloads::load();
  downloads::reconcile();
  buildRows();
}

int PodcastsApp::rowFor(const net::DownloadRef& ref) const {
  const Library& lib = Library::get();
  for (int s = 0; s < lib.showCount(); s++) {
    if (strcmp(lib.show(s).folder, ref.folder) == 0) return lib.findRow(static_cast<uint16_t>(s), ref.id);
  }
  return -1;
}

// The rows again when the Downloading group changed since they were built (the session changes it between two
// frames: a download that starts, ends or fails). Under the render lock, as everything that reads the rows.
void PodcastsApp::freshRows() {
  if (rowsVersion_ != downloads::version()) buildRows();
}

void PodcastsApp::buildRows() {
  rowsVersion_ = downloads::version();
  items_.clear();
  groupCount_ = 0;
  const Library& lib = Library::get();
  if (screen_ == Screen::List && tab_ == Tab::Device) {
    // The Downloading group first: the one coming in, then the queued, the waiting and the paused ones (each in the
    // order they were added, which is the order they download in); then what is on the card (and a part no longer
    // in the group).
    const dl::List& group = downloads::list();
    static constexpr dl::State kOrder[] = {dl::State::Running, dl::State::Queued, dl::State::Waiting,
                                           dl::State::Paused};
    for (const dl::State state : kOrder) {
      for (int g = 0; g < group.count(); g++) {
        if (group.stateAt(g) != state) continue;
        const int row = rowFor(group.at(g).ref);
        if (row >= 0) items_.push_back(row);
      }
    }
    groupCount_ = static_cast<int>(items_.size());
    for (int i = 0; i < lib.rowCount(); i++) {
      const Row& r = lib.row(i);
      if (!r.downloaded() && !(r.flags & Row::kPartial)) continue;
      if (group.contains(lib.show(r.show).folder, r.id)) continue;
      items_.push_back(i);
    }
  } else if (screen_ == Screen::List && tab_ == Tab::Shows) {
    for (int s = 0; s < lib.showCount(); s++) items_.push_back(s);
    // Saved addresses that never became a show (mistyped, or not updated yet): listed so they can be removed.
    for (int f = 0; f < lib.feedCount(); f++) {
      if (lib.showForFeed(lib.feedUrl(f)) < 0) items_.push_back(-2 - f);
    }
    items_.push_back(-1);  // Add feed
  } else {
    for (int i = 0; i < lib.rowCount(); i++) {
      const Row& r = lib.row(i);
      if (screen_ == Screen::ShowEpisodes) {
        if (r.show == show_) items_.push_back(i);
      } else if (tab_ == Tab::New) {
        if (!r.played()) items_.push_back(i);
      }
    }
  }
  snapTop();
  const int rows = pageSize(top_);
  // The open row stays open only while it is on the page shown.
  bool openShown = false;
  for (int i = top_; i < top_ + rows && i < static_cast<int>(items_.size()); i++) {
    if (items_[i] == open_ && !(screen_ == Screen::List && tab_ == Tab::Shows)) openShown = true;
  }
  if (!openShown) open_ = -1;
}

int PodcastsApp::rowsTop() const {
  if (screen_ == Screen::ShowEpisodes) return kPageHeaderBottom + 16;
  // 7a-14: the Shows tab's Find row is over the rows on every page.
  return kPageHeaderBottom + 16 + kSegH + 8 + (findRowShown() ? FindPane::kFindRowH : 0);
}

int PodcastsApp::pageRows() const { return std::max(1, (height_ - kNoteH - rowsTop()) / kRowH); }

bool PodcastsApp::labelled() const { return screen_ == Screen::List && tab_ == Tab::Device && groupCount_ > 0; }

// A section label over the row at `index` on a page that starts at `first`: the part it is in, at the top of the
// page and where the downloaded part begins.
int PodcastsApp::blockAbove(const int index, const int first) const {
  return labelled() && (index == first || index == groupCount_) ? kLabelH : 0;
}

// Under the group's last row: its Download now button, while it is shown; 7a-18: while its downloads run with
// Bluetooth on and nothing playing, "Download faster · disconnects Bluetooth" in its place.
int PodcastsApp::blockBelow(const int index) const {
  if (!labelled() || index != groupCount_ - 1) return 0;
  if (groupButtonShown()) return kGroupButtonBlock;
  return fasterShown() ? 8 + fasterH() + 8 : 0;
}

bool PodcastsApp::fasterShown() const {
  if (!radio::card::available() || fasterAsked_ || !sessionUp_) return false;
  const dl::List& group = downloads::list();
  const bool active = group.any(dl::State::Running) || group.any(dl::State::Queued);
  return radio::dl::fasterRowShown(radio::fast::bluetoothOn(), np_.state == PlayState::Playing, active);
}

// 7a-20: an outlined button as Download now: "Download faster" in bold, "Disconnects Bluetooth" smaller under it.
int PodcastsApp::fasterH() const {
  return std::max(kGroupButtonH, lineHeight(d_, sansBodyBold()) + 2 + lineHeight(d_, sansTiny()) + 14);
}

// How many rows the page that starts at `start` holds (with no row open).
int PodcastsApp::pageSize(const int start) const {
  if (!labelled()) return pageRows();
  const int n = static_cast<int>(items_.size());
  const int room = height_ - kNoteH - rowsTop();
  int y = 0;
  int k = 0;
  for (int i = start; i < n; i++) {
    const int h = blockAbove(i, start) + kRowH + blockBelow(i);
    if (k > 0 && y + h > room) break;
    y += h;
    k++;
  }
  return std::max(1, k);
}

int PodcastsApp::pageStartBefore(const int start) const {
  int s = 0;
  for (;;) {
    const int next = s + pageSize(s);
    if (next >= start) return s;
    s = next;
  }
}

int PodcastsApp::pageIndex() const {
  int s = 0;
  int k = 0;
  while (s < top_) {
    s += pageSize(s);
    k++;
  }
  return k;
}

int PodcastsApp::pageStartOf(const int index) const {
  const int n = static_cast<int>(items_.size());
  int s = 0;
  for (int k = 0; k < index; k++) {
    const int next = s + pageSize(s);
    if (next >= n) break;
    s = next;
  }
  return s;
}

// top_ on the start of the page that holds it (the last page when the list got shorter).
void PodcastsApp::snapTop() {
  const int n = static_cast<int>(items_.size());
  if (n == 0 || top_ <= 0) {
    top_ = 0;
    return;
  }
  if (top_ >= n) top_ = n - 1;
  int s = 0;
  for (;;) {
    const int next = s + pageSize(s);
    if (next > top_ || next >= n) break;
    s = next;
  }
  top_ = s;
}

bool PodcastsApp::turnPage(const int dir) {
  const int n = static_cast<int>(items_.size());
  const int before = top_;
  if (dir > 0) {
    const int next = top_ + pageSize(top_);
    if (next < n) top_ = next;
  } else if (top_ > 0) {
    top_ = pageStartBefore(top_);
  }
  if (top_ == before) return false;
  open_ = -1;
  fullSet_ = false;
  full_ = true;
  return true;
}

// How far a part on the card is, 0..99; -1: no part (or its size is not known).
int PodcastsApp::partPercent(const int libRow) const {
  const Row& r = Library::get().row(libRow);
  if (!(r.flags & Row::kPartial) || r.sizeBytes == 0 || r.partBytes == 0) return -1;
  return static_cast<int>(std::min<uint64_t>(99, static_cast<uint64_t>(r.partBytes) * 100 / r.sizeBytes));
}

bool PodcastsApp::fullRow(const int libRow) const {
  if (!fullSet_) return false;
  const Library& lib = Library::get();
  const Row& r = lib.row(libRow);
  return net::sameDownload(fullRef_, lib.show(r.show).folder, r.id);
}

// "28 Nov · 24 min · 12 min left". A row of the Downloading group (inGroup, On device) says only its state:
// "Downloading · 40%", "Queued", "Paused · 40%", "Waiting for audio to pause". Elsewhere a row in the group adds
// "Queued" or "Paused · 40%" to its date, or says "Waiting for audio to pause" alone; the one coming in keeps its
// date and length (its percentage is in its button). 6p: when the line with the length and what follows it would be
// wider than maxW (a longer language: "28/11 · 24 min · encore 12 min"), the length is left out, as a paused row does,
// rather than the line being cut.
void PodcastsApp::metaLine(const int libRow, char* out, const size_t cap, const bool inGroup, const int maxW) const {
  const Row& r = Library::get().row(libRow);
  const RowDl dl = rowDl(libRow);
  const int part = partPercent(libRow);
  if (inGroup) {
    switch (dl) {
      case RowDl::Running: {
        if (sessionUp_ && session_.percent >= 0) {
          snprintf(out, cap, tr(STR_PODCAST_DOWNLOADING_PERCENT_FORMAT), session_.percent);
        } else {
          snprintf(out, cap, "%s", tr(STR_PODCAST_DOWNLOADING));
        }
        // 7a-18: its time left once the speed is known, where the line has room for it ("Downloading · 40% · About
        // 3 min left", else "40% · About 3 min left").
        uint32_t seconds = 0;
        char left[64] = "";
        if (radio::card::available() && work::timeLeft(seconds)) {
          radio::dl::leftText(radio::dl::leftOf(seconds), tr(STR_DL_LEFT_MIN_FORMAT), tr(STR_DL_LEFT_HOURS_FORMAT),
                              tr(STR_DL_LEFT_HOURS_MIN_FORMAT), left, sizeof(left));
        }
        if (left[0]) {
          char both[160];
          snprintf(both, sizeof(both), "%s \xC2\xB7 %s", out, left);
          if (maxW <= 0 || textWidth(d_, sansSmall(), both) <= maxW) {
            snprintf(out, cap, "%s", both);
          } else if (session_.percent >= 0) {
            snprintf(both, sizeof(both), "%d%% \xC2\xB7 %s", session_.percent, left);
            if (textWidth(d_, sansSmall(), both) <= maxW) snprintf(out, cap, "%s", both);
          }
        }
        return;
      }
      case RowDl::Waiting:
        snprintf(out, cap, "%s", tr(STR_PODCAST_WAITING_FOR_AUDIO));
        return;
      case RowDl::Paused:
        if (part >= 0) {
          snprintf(out, cap, tr(STR_PODCAST_PAUSED_PERCENT_FORMAT), part);
        } else {
          snprintf(out, cap, "%s", tr(STR_PODCAST_PAUSED));
        }
        return;
      case RowDl::Queued:
      case RowDl::None:
        snprintf(out, cap, "%s", tr(STR_PODCAST_QUEUED));
        return;
    }
  }
  if (fullRow(libRow)) {
    snprintf(out, cap, "%s", tr(STR_PODCAST_DOWNLOADS_FULL));
    return;
  }
  if (dl == RowDl::Waiting) {
    snprintf(out, cap, "%s", tr(STR_PODCAST_WAITING_FOR_AUDIO));
    return;
  }
  char date[24], len[24];
  shortDate(r.published, date, sizeof(date));
  // 6p: the length in the UI language ("31 דק'", not "31 min", which a right-to-left line set as "min 31").
  audio::rules::lengthLabel(r.durationS, len, sizeof(len), durationWords());
  snprintf(out, cap, "%s%s%s", date, date[0] && len[0] ? " \xC2\xB7 " : "", len);
  char extra[48] = {};
  if (dl == RowDl::Queued) {
    snprintf(extra, sizeof(extra), "%s", tr(STR_PODCAST_QUEUED));
  } else if (dl == RowDl::Paused) {
    // In place of the length (the line has no room for both).
    if (part >= 0) {
      snprintf(extra, sizeof(extra), tr(STR_PODCAST_PAUSED_PERCENT_FORMAT), part);
    } else {
      snprintf(extra, sizeof(extra), "%s", tr(STR_PODCAST_PAUSED));
    }
    snprintf(out, cap, "%s", date);
  } else if (dl == RowDl::Running) {
    // Its date and length: the percentage is in its button, the bar under the text.
  } else if (r.played()) {
    snprintf(extra, sizeof(extra), "%s", tr(STR_PODCAST_PLAYED));
  } else if (r.positionMs > 0 && r.durationS > 0) {
    audio::rules::timeLeftLabel(r.durationS * 1000 > r.positionMs ? r.durationS * 1000 - r.positionMs : 0, extra,
                                sizeof(extra), durationWords());
  } else if (part >= 0) {
    // A part on the card that is not in the group (left by an earlier build): in place of the length.
    snprintf(extra, sizeof(extra), tr(STR_PODCAST_PART_FORMAT), part);
    snprintf(out, cap, "%s", date);
  }
  if (extra[0]) {
    const size_t n = strlen(out);
    snprintf(out + n, cap - n, "%s%s", out[0] ? " \xC2\xB7 " : "", extra);
    if (maxW > 0 && len[0] && textWidth(d_, sansSmall(), out) > maxW) {
      snprintf(out, cap, "%s%s%s", date, date[0] ? " \xC2\xB7 " : "", extra);
    }
  }
}

PodcastsApp::RowDl PodcastsApp::rowDl(const int libRow) const {
  const Library& lib = Library::get();
  if (libRow < 0 || libRow >= lib.rowCount()) return RowDl::None;
  const Row& r = lib.row(libRow);
  dl::State s;
  if (!downloads::list().stateOf(lib.show(r.show).folder, r.id, s)) return RowDl::None;
  switch (s) {
    case dl::State::Queued:
      return RowDl::Queued;
    case dl::State::Running:
      return RowDl::Running;
    case dl::State::Waiting:
      return RowDl::Waiting;
    case dl::State::Paused:
      return RowDl::Paused;
  }
  return RowDl::None;
}

// While no session runs and the group has rows: one button for them all. Audio playing: "Download now · stops
// audio" (the audio stops, then they download); nothing playing (paused rows left by a session that ended):
// "Download now".
bool PodcastsApp::groupButtonShown() const { return !sessionUp_ && !pendingScreen_ && groupCount_ > 0; }

// How far the download that runs is: a thin bar under the row's text (nothing while its size is not known).
void PodcastsApp::drawDownloadBar(const int x, const int y, const int w) const {
  if (!sessionUp_ || session_.percent < 0) return;
  d_.drawRect(x, y, w, 6, true);
  d_.fillRect(x, y, std::max(2, w * session_.percent / 100), 6, true);
}

// The button at a row's right end. One job, by the episode's state: not on the card, download (an arrow down onto a
// line); in the Downloading group, the same filled (a white arrow on black); coming in, its percentage; on the card,
// play (a triangle). A row of the group on the On device tab (inGroup): an X, which cancels it.
void PodcastsApp::drawRowButton(const int x, const int y, const int libRow, const bool inGroup) {
  const int ox = x + (kRowButton - 22) / 2;  // the mock-up's 22-unit drawings
  const int oy = y + (kRowButton - 22) / 2;
  if (inGroup) {
    d_.fillRect(x, y, kRowButton, kRowButton, false);
    thickRect(d_, x, y, kRowButton, kRowButton, 2, true);
    thickLine(d_, ox + 4, oy + 4, ox + 18, oy + 18, 2);
    thickLine(d_, ox + 18, oy + 4, ox + 4, oy + 18, 2);
    return;
  }
  const RowDl dl = rowDl(libRow);
  const bool downloaded = Library::get().row(libRow).downloaded();
  const bool filled = !downloaded && (dl == RowDl::Queued || dl == RowDl::Waiting || dl == RowDl::Paused);
  d_.fillRect(x, y, kRowButton, kRowButton, filled);
  thickRect(d_, x, y, kRowButton, kRowButton, 2, true);
  if (dl == RowDl::Running && !downloaded) {
    char pct[12];
    if (sessionUp_ && session_.percent >= 0) {
      snprintf(pct, sizeof(pct), "%d%%", session_.percent);
    } else {
      snprintf(pct, sizeof(pct), "\xE2\x80\xA6");
    }
    const Face f = rowTitle();
    textCenter(d_, f, x + kRowButton / 2, y + (kRowButton - lineHeight(d_, f)) / 2, pct);
  } else if (downloaded) {
    d_.fillTriangle(ox + 6, oy + 3, ox + 19, oy + 11, ox + 6, oy + 19, true);
  } else {
    const bool ink = !filled;
    thickLine(d_, ox + 11, oy + 3, ox + 11, oy + 14, 2, ink);
    thickLine(d_, ox + 6, oy + 10, ox + 11, oy + 15, 2, ink);
    thickLine(d_, ox + 16, oy + 10, ox + 11, oy + 15, 2, ink);
    thickLine(d_, ox + 4, oy + 19, ox + 18, oy + 19, 2, ink);
  }
}

// A closed row: the show's name, the title cut to one line, "date · length". Right to left (the whole list is
// mirrored, AudioUi.h) the cover and text are at the right and the button at the left.
void PodcastsApp::drawEpisodeRow(const int y, const int libRow, const bool inGroup) {
  const Library& lib = Library::get();
  const Row& r = lib.row(libRow);
  const audio::podcast::ShowEntry& s = lib.show(r.show);
  audio::CoverRef ref;
  lib.showCover(r.show, ref);
  if (!cover(d_, ref, mirrorX(d_, kPageMargin, kRowCover), y + (kRowH - kRowCover) / 2, kRowCover, false,
             audio::blankart::Kind::Podcast))
    covers_.want(ref, kRowCover);
  const int tx = kPageMargin + kRowCover + 14;
  const int right = width_ - kPageMargin;
  const int tw = right - kRowButton - 14 - tx;
  showLabel(d_, tx, y + 15, s.rec.title, tw);
  textFrom(d_, rowTitle(), tx, y + 34, r.title, tw);
  char meta[120];
  metaLine(libRow, meta, sizeof(meta), inGroup, tw);
  textFrom(d_, sansSmall(), tx, y + 59, meta, tw);
  if (rowDl(libRow) == RowDl::Running) drawDownloadBar(mirrorX(d_, tx, tw), y + kRowH - 10, tw);
  drawRowButton(mirrorX(d_, right - kRowButton, kRowButton), y + (kRowH - kRowButton) / 2, libRow, inGroup);
}

// Keys alone (PodcastsKeys.cpp): a row's targets as drawn: the row (its text; a tap opens or closes it) and the
// button at its end; `index` its place in items_.
void PodcastsApp::addRowKeys(const int y, const int h, const int buttonY, const int index) {
  // The row's ring ends 8 px short of the button (a row's ring runs kFocusRowOut px past its box).
  const int textW = width_ - 2 * kPageMargin - kRowButton - 8 - cf::ui::kFocusRowOut;
  keys_.add(mirrorX(d_, kPageMargin, textW), y, textW, h, kKeyRow, index);
  keys_.add(mirrorX(d_, width_ - kPageMargin - kRowButton, kRowButton), buttonY, kRowButton, kRowButton, kKeyRowButton,
            index);
}

// The open row's text, wrapped, and the frame's height: never over maxH (the description is cut with "…").
void PodcastsApp::measureOpen(const int libRow, const int maxH, OpenText& out) {
  const Row& r = Library::get().row(libRow);
  const int w = width_ - 2 * kPageMargin;
  out.title = wrapCut(d_, sansLarge(), r.title, w, kOpenTitleLines);
  const int titleH = static_cast<int>(out.title.size()) * (lineStep(d_, sansLarge()) + 4);
  const int fixed = kOpenTop + kRowCover + 10 + titleH + 12 + kOpenButtonH + kOpenBottom;
  const int step = lineHeight(d_, sansSmall());
  out.description = wrapCut(d_, sansSmall(), openDesc_, w, (maxH - fixed - 8) / std::max(1, step));
  out.h = fixed + (out.description.empty() ? 0 : 8 + static_cast<int>(out.description.size()) * step);
}

// The row tapped open, downward in a frame: the cover, the show and "date · length" beside it and the row's button;
// the whole title; the description; Mark played / Mark not played and, for an episode with a file on the card (or
// part of one), Delete download.
void PodcastsApp::drawOpenRow(const RowBox& box, const OpenText& open) {
  const Library& lib = Library::get();
  const int libRow = box.item;
  const Row& r = lib.row(libRow);
  const audio::podcast::ShowEntry& s = lib.show(r.show);
  const int y = box.y;
  thickRect(d_, kPageMargin - kOpenOutset, y, width_ - 2 * (kPageMargin - kOpenOutset), box.h, 2, true);
  audio::CoverRef ref;
  lib.showCover(r.show, ref);
  if (!cover(d_, ref, mirrorX(d_, kPageMargin, kRowCover), y + kOpenTop, kRowCover, false,
             audio::blankart::Kind::Podcast))
    covers_.want(ref, kRowCover);
  const int tx = kPageMargin + kRowCover + 14;
  const int right = width_ - kPageMargin;
  const int tw = right - kRowButton - 14 - tx;
  showLabel(d_, tx, y + kOpenTop + 10, s.rec.title, tw);
  char meta[120];
  const bool inGroup = groupRow(box.index);
  metaLine(libRow, meta, sizeof(meta), inGroup, tw);
  textFrom(d_, sansSmall(), tx, y + kOpenTop + 30, meta, tw);
  if (rowDl(libRow) == RowDl::Running) drawDownloadBar(mirrorX(d_, tx, tw), y + kOpenTop + kRowCover - 6, tw);
  drawRowButton(mirrorX(d_, right - kRowButton, kRowButton), y + kOpenTop + (kRowCover - kRowButton) / 2, libRow,
                inGroup);
  int ty = y + kOpenTop + kRowCover + 10;
  const int w = width_ - 2 * kPageMargin;
  for (const auto& l : open.title) {
    textFrom(d_, sansLarge(), kPageMargin, ty, l.c_str());
    ty += lineStep(d_, sansLarge()) + 4;
  }
  if (!open.description.empty()) {
    ty += 8;
    const bool rtlParagraph = cf::rtlText(openDesc_);
    for (const auto& l : open.description) {
      paragraphLine(d_, sansSmall(), kPageMargin, w, ty, l.c_str(), rtlParagraph);
      ty += lineHeight(d_, sansSmall());
    }
  }
  const int by = y + box.h - kOpenBottom - kOpenButtonH;
  const int bw = (w - 10) / 2;
  const Face bf = rowTitle();
  const int textY = by + (kOpenButtonH - lineHeight(d_, bf)) / 2;
  // Mark played first (right to left at the right), Delete download beside it.
  const int markX = mirrorX(d_, kPageMargin, bw);
  thickRect(d_, markX, by, bw, kOpenButtonH, 2, true);
  keys_.add(markX, by, bw, kOpenButtonH, kKeyMark, box.index);  // keys alone
  textCenter(d_, bf, markX + bw / 2, textY, r.played() ? tr(STR_PODCAST_MARK_UNPLAYED) : tr(STR_PODCAST_MARK_PLAYED),
             bw - 12);
  if (r.downloaded() || (r.flags & Row::kPartial)) {
    const int deleteX = mirrorX(d_, kPageMargin + bw + 10, bw);
    thickRect(d_, deleteX, by, bw, kOpenButtonH, 2, true);
    keys_.add(deleteX, by, bw, kOpenButtonH, kKeyDeleteDl, box.index);  // keys alone
    textCenter(d_, bf, deleteX + bw / 2, textY, tr(STR_PODCAST_DELETE_DOWNLOAD), bw - 12);
  }
}

// The rows on screen now, top to bottom. With a row open the page holds fewer: rows above it leave first, so the
// open one is whole; those below that no longer fit wait until it is closed. On device with a Downloading group, a
// row may have a section label over it (above) or the group's button under it (below).
int PodcastsApp::layoutRows(RowBox* out, const int cap, OpenText& open) {
  const int y0 = rowsTop();
  const int bottom = height_ - kNoteH;
  const int n = static_cast<int>(items_.size());
  const int end = std::min(n, top_ + pageSize(top_));
  const bool episodes = !(screen_ == Screen::List && tab_ == Tab::Shows);
  int openAt = -1;
  for (int i = top_; episodes && open_ >= 0 && i < end; i++) {
    if (items_[i] == open_) openAt = i;
  }
  int openH = 0;
  if (openAt >= 0) {
    measureOpen(open_, std::min(kOpenMaxH, bottom - y0 - (labelled() ? kLabelH : 0)), open);
    openH = open.h;
  }
  const auto blockH = [&](const int i, const int first) {
    return blockAbove(i, first) + (i == openAt ? openH : kRowH) + blockBelow(i);
  };
  int first = top_;
  while (openAt >= 0 && first < openAt) {
    int h = 0;
    for (int i = first; i <= openAt; i++) h += blockH(i, first);
    if (h <= bottom - y0) break;
    first++;
  }
  int y = y0;
  int count = 0;
  for (int i = first; i < end && count < cap; i++) {
    const int above = blockAbove(i, first);
    const int h = i == openAt ? openH : kRowH;
    const int below = blockBelow(i);
    if (y + above + h + below > bottom && count > 0) break;
    out[count].item = items_[i];
    out[count].y = y + above;
    out[count].h = h;
    out[count].open = i == openAt;
    out[count].index = i;
    out[count].above = above;
    out[count].below = below;
    count++;
    y += above + h + below;
  }
  return count;
}

void PodcastsApp::drawShowRow(const int y, const int show) {
  const Library& lib = Library::get();
  const audio::podcast::ShowEntry& s = lib.show(show);
  audio::CoverRef ref;
  lib.showCover(show, ref);
  if (!cover(d_, ref, mirrorX(d_, kPageMargin, kRowCover), y + (kRowH - kRowCover) / 2, kRowCover, false,
             audio::blankart::Kind::Podcast))
    covers_.want(ref, kRowCover);
  const int tx = kPageMargin + kRowCover + 14;
  const int tw = width_ - kPageMargin - 30 - tx;
  textFrom(d_, sansLarge(), tx, y + 18, s.rec.title, tw);
  char buf[80];
  snprintf(buf, sizeof(buf), tr(STR_PODCAST_SHOW_COUNTS_FORMAT), s.episodes, s.downloaded);
  textFrom(d_, sansSmall(), tx, y + 52, buf, tw);
  // The chevron at the row's end, pointing on: right to left at the left, pointing left.
  icon(d_, cf::rtl() ? Icon::ChevronLeft : Icon::ChevronRight, mirrorX(d_, width_ - kPageMargin - 20, 20),
       y + kRowH / 2 - 10, 20);
}

// A saved address with no show: the podcast tile, the show's name saved with it (Find, 7a-14) or else the address,
// "Not loaded yet", and a Remove button at the right.
void PodcastsApp::drawFeedRow(const int y, const int feed) {
  const Library& lib = Library::get();
  if (feed < 0 || feed >= lib.feedCount()) return;
  const char* remove = tr(STR_PODCAST_REMOVE);
  const int bw = textWidth(d_, sansBodyBold(), remove) + 28;
  const int bx = width_ - kPageMargin - bw;
  const int shownBx = mirrorX(d_, bx, bw);
  thickRect(d_, shownBx, y + (kRowH - 44) / 2, bw, 44, 2, true);
  keys_.add(shownBx, y + (kRowH - 44) / 2, bw, 44, kKeyRemove, feed);  // keys alone: its one target
  textCenter(d_, sansBodyBold(), shownBx + bw / 2, y + (kRowH - lineHeight(d_, sansBodyBold())) / 2, remove);
  cover(d_, audio::CoverRef{}, mirrorX(d_, kPageMargin, kRowCover), y + (kRowH - kRowCover) / 2, kRowCover, false,
        audio::blankart::Kind::Podcast);
  const char* url = lib.feedUrl(feed);
  const char* shown = strstr(url, "://");
  shown = shown ? shown + 3 : url;
  if (lib.feedName(feed)[0]) shown = lib.feedName(feed);
  const int tx = kPageMargin + kRowCover + 14;
  const int tw = bx - 12 - tx;
  textFrom(d_, sansLarge(), tx, y + 18, shown, tw);
  textFrom(d_, sansSmall(), tx, y + 52, tr(STR_PODCAST_NOT_LOADED), tw);
}

void PodcastsApp::drawAddFeedRow(const int y) {
  const int bx = mirrorX(d_, kPageMargin, kRowCover);
  const int by = y + (kRowH - kRowCover) / 2;
  thickRect(d_, bx, by, kRowCover, kRowCover, 2, true);
  thickLine(d_, bx + 18, by + 30, bx + 42, by + 30, 3);
  thickLine(d_, bx + 30, by + 18, bx + 30, by + 42, 3);
  textFrom(d_, sansLarge(), kPageMargin + kRowCover + 14, y + 18, tr(STR_PODCAST_ADD_FEED));
  textFrom(d_, sansSmall(), kPageMargin + kRowCover + 14, y + 52, tr(STR_PODCAST_ADD_FEED_HINT),
           width_ - 2 * kPageMargin - kRowCover - 14);
}

// What the last action did ("Download failed. Please try again."); nothing otherwise. At the foot of the page,
// never above minTop (under the page count and the rows): only the lines that fit there, the last cut with "…".
status::Line PodcastsApp::statusLine() const {
#ifdef SIMULATOR
  // CF_PREVIEW_PODCAST_STATUS=checking:3:11 | downloading:1:2 | connecting: the line as it is during the work (a shot
  // of every form at every size, without timing one).
  if (const char* v = getenv("CF_PREVIEW_PODCAST_STATUS")) {
    status::Line l;
    l.kind = strncmp(v, "checking", 8) == 0       ? status::Kind::Checking
             : strncmp(v, "downloading", 11) == 0 ? status::Kind::Downloading
             : strncmp(v, "connecting", 10) == 0  ? status::Kind::Connecting
                                                  : status::Kind::None;
    const char* c = strchr(v, ':');
    if (c) l.n = atoi(c + 1);
    if (c && (c = strchr(c + 1, ':'))) l.of = atoi(c + 1);
    return l;
  }
#endif
  if (!sessionUp_ || !radio::card::available()) return status::Line{};
  return status::of(session_.job, session_.step, session_.steps, net::kJobFeeds, net::kJobDownloads,
                    radio::device::earbudsWait());
}

void PodcastsApp::statusText(char* out, const size_t cap) const {
  out[0] = '\0';
  const status::Line l = statusLine();
  if (l.kind == status::Kind::Checking) snprintf(out, cap, tr(STR_PODCAST_CHECKING_FORMAT), l.n, l.of);
  if (l.kind == status::Kind::Downloading) snprintf(out, cap, tr(STR_PODCAST_DOWNLOADING_EPISODES_FORMAT), l.n, l.of);
  if (l.kind == status::Kind::Connecting) snprintf(out, cap, "%s", tr(STR_CONNECTING));
}

void PodcastsApp::drawNote(const int minTop) {
  // rc3: while the download task works, its status line instead (one line, never wrapped or cut): the words in the
  // note's face, else a size smaller, else the count alone. Nothing while it joins the network.
  const status::Line l = statusLine();
  char text[64];
  statusText(text, sizeof(text));
  snprintf(statusShown_, sizeof(statusShown_), "%s", text);  // as drawn now ("" too: tick() compares with it)
  if (l.kind != status::Kind::None || (sessionUp_ && radio::card::available())) {
    if (!text[0]) return;
    char count[24];
    snprintf(count, sizeof(count), "%d / %d", l.n, l.of);
    if (l.kind == status::Kind::Connecting) snprintf(count, sizeof(count), "%s", text);
    const Face faces[3] = {sansBodyBold(), sansSmall(), sansBodyBold()};
    const char* forms[3] = {text, text, count};
    int widths[3];
    for (int i = 0; i < 3; i++) widths[i] = textWidth(d_, faces[i], forms[i]);
    const int pick = status::choose(widths, 3, width_ - 2 * kPageMargin);
#ifdef SIMULATOR
    if (getenv("CF_PREVIEW_PODCAST_STATUS")) {
      fprintf(stderr, "status line \"%s\": %d px of %d (form %d)\n", text, widths[pick], width_ - 2 * kPageMargin, pick);
    }
#endif
    const int lh = lineHeight(d_, faces[pick]);
    if (height_ - 4 - minTop < lh) return;
    textFrom(d_, faces[pick], kPageMargin, std::max(minTop, height_ - 22 - lh), forms[pick]);
    return;
  }
  if (!note_[0]) return;
  const Face fc = sansBodyBold();
  const int lh = lineHeight(d_, fc);
  const int lines = std::min(3, std::max(0, (height_ - 4 - minTop) / std::max(1, lh)));
  if (lines <= 0) return;
  const auto wrapped = wrapCut(d_, fc, note_, width_ - 2 * kPageMargin, lines);
  int y = std::max(minTop, height_ - 22 - static_cast<int>(wrapped.size()) * lh);
  for (const auto& l : wrapped) {
    textFrom(d_, fc, kPageMargin, y, l.c_str());
    y += lh;
  }
}

void PodcastsApp::updateLabel(char* out, const size_t cap, bool& filled) const {
  const int group = downloads::list().count();
  // "Updating", filled and not taking taps, while a session fetches the feeds or the widgets.
  bool updating = sessionUp_ && (session_.job == net::kJobFeeds || session_.job == net::kJobWidgets);
#ifdef SIMULATOR
  // CF_PREVIEW_UPDATING=1: the button as it is while an update runs (a shot cannot be taken during one).
  static const bool previewUpdating = getenv("CF_PREVIEW_UPDATING") != nullptr;
  updating = updating || previewUpdating;
#endif
  filled = group > 0 || updating;
  if (group > 0) {
    snprintf(out, cap, tr(STR_PODCAST_DOWNLOADING_COUNT_FORMAT), group);
  } else {
    // rc3c (the owner): "Updating" while it runs, filled and not taking taps, as Weather's, Transit's and the
    // Horoscope's Update buttons.
    snprintf(out, cap, "%s", updating ? tr(STR_CF_TILE_UPDATING) : tr(STR_UPDATE));
  }
}

int PodcastsApp::updateButtonW() const {
  char label[48];
  bool filled = false;
  updateLabel(label, sizeof(label), filled);
  return textWidth(d_, sansBodyBold(), label) + 32;
}

void PodcastsApp::drawList() {
  freshRows();
  const Library& lib = Library::get();
  const bool showPage = screen_ == Screen::ShowEpisodes && show_ >= 0 && show_ < lib.showCount();
  // The button beside the title: Update; Updating (filled) while a session fetches; "Downloading n" while the
  // Downloading group has rows (it opens On device). Filled, with white words, as the Weather, Horoscope, Transit and Calendar
  // pages' while busy. The title is cut to the room the button leaves.
  char upd[48];
  bool filled = false;
  updateLabel(upd, sizeof(upd), filled);
  const int uw = textWidth(d_, sansBodyBold(), upd) + 32;
  const int ux = width_ - kPageMargin - uw;
  const int uy = kPageHeaderBottom - 44;
  drawPageHeader(d_, width_, showPage ? lib.show(show_).rec.title : tr(STR_APP_PODCASTS),
                 showPage ? tr(STR_APP_PODCASTS) : nullptr, width_ - 2 * kPageMargin - uw - 12);
  // Right to left the button is at the left (the list is mirrored, AudioUi.h).
  const int shownUx = mirrorX(d_, ux, uw);
  if (filled) {
    d_.fillRect(shownUx, uy, uw, 44, true);
  } else {
    thickRect(d_, shownUx, uy, uw, 44, 2, true);
  }
  textCenter(d_, sansBodyBold(), shownUx + uw / 2, uy + (44 - lineHeight(d_, sansBodyBold())) / 2, upd, 0, !filled);
  keys_.add(shownUx, uy, uw, 44, kKeyUpdate);  // keys alone
  if (!showPage) {
    // New | Shows | On device (right to left: New at the right)
    const int sy = kPageHeaderBottom + 16;
    const int sw = width_ - 2 * kPageMargin;
    thickRect(d_, kPageMargin, sy, sw, kSegH, 2, true);
    // Keys alone: the bar is one target (Left/Right switch the tab); its ring stands clear of the bar's frame.
    keys_.add(kPageMargin, sy - cf::ui::kFocusOut, sw, kSegH + 2 * cf::ui::kFocusOut, kKeyTabs);
    // "On device", as the approved mock-up has it: "On this device" does not fit its third of the bar. 6p: where even
    // "On device" does not fit (Russian "На устройстве" was cut with "…"), the shorter "Downloaded" when that fits.
    const char* device = tr(STR_PODCAST_TAB_ON_DEVICE);
    const int tabMaxW = sw - sw * 2 / 3 - 8;
    if (textWidth(d_, rowTitle(), device) > tabMaxW &&
        textWidth(d_, rowTitle(), tr(STR_PODCAST_TAB_DOWNLOADED)) <= tabMaxW) {
      device = tr(STR_PODCAST_TAB_DOWNLOADED);
    }
    const char* labels[3] = {tr(STR_PODCAST_TAB_NEW), tr(STR_PODCAST_TAB_SHOWS), device};
    for (int i = 0; i < 3; i++) {
      const int cx = kPageMargin + sw * i / 3;
      const int cw = sw * (i + 1) / 3 - sw * i / 3;
      const int shownCx = mirrorX(d_, cx, cw);
      const bool sel = static_cast<int>(tab_) == i;
      if (sel) d_.fillRect(shownCx, sy, cw, kSegH, true);
      if (i > 0 && !sel && static_cast<int>(tab_) != i - 1) d_.drawFastVLine(mirrorX(d_, cx, 1), sy, kSegH, true);
      textCenter(d_, rowTitle(), shownCx + cw / 2, sy + (kSegH - lineHeight(d_, rowTitle())) / 2, labels[i], cw - 8,
                 !sel);
    }
    if (findRowShown()) {
      FindPane::drawFindRow(d_, width_, rowsTop() - FindPane::kFindRowH);
      keys_.add(kPageMargin, rowsTop() - FindPane::kFindRowH, width_ - 2 * kPageMargin, FindPane::kFindRowH, kKeyFind);
    }
  }
  const int y0 = rowsTop();
  const int rows = pageRows();
  const int n = static_cast<int>(items_.size());
  int listEnd = y0;
  if (n == 0) {
    const char* empty = tr(STR_PODCAST_EMPTY_UPDATE);
    if (lib.feedCount() == 0 && lib.showCount() == 0) empty = tr(STR_PODCAST_EMPTY_NO_FEEDS);
    if (!showPage && tab_ == Tab::Device && lib.rowCount() > 0) empty = tr(STR_PODCAST_EMPTY_DEVICE);
    if (!showPage && tab_ == Tab::New && lib.rowCount() > 0) empty = tr(STR_PODCAST_EMPTY_ALL_PLAYED);
    const Face fc = sansBody();
    d_.setFace(fc.id, fc.style);
    int y = y0 + 24;
    for (const auto& l : d_.wrapText(empty, width_ - 2 * kPageMargin, 10)) {
      textFrom(d_, fc, kPageMargin, y, l.c_str());
      y += lineHeight(d_, fc);
    }
    listEnd = y;
  }
  RowBox boxes[kMaxBoxes];
  OpenText open;
  const int shown = layoutRows(boxes, kMaxBoxes, open);
  for (int b = 0; b < shown; b++) {
    const RowBox& box = boxes[b];
    const int y = box.y;
    const int item = box.item;
    listEnd = y + box.h + box.below;
    if (box.above > 0) {
      // "DOWNLOADING" over the group, "DOWNLOADED" over what is on the card.
      const Face lf = label();
      sectionLabel(d_, width_, y - lineHeight(d_, lf) - 6,
                   box.index < groupCount_ ? tr(STR_PODCAST_SECTION_DOWNLOADING) : tr(STR_PODCAST_SECTION_DOWNLOADED));
    }
    if (!showPage && tab_ == Tab::Shows) {
      if (item <= -2) {
        drawFeedRow(y, -2 - item);
      } else if (item < 0) {
        drawAddFeedRow(y);
        keys_.add(kPageMargin, y, width_ - 2 * kPageMargin, kRowH, kKeyRow, box.index);  // keys alone
      } else {
        drawShowRow(y, item);
        keys_.add(kPageMargin, y, width_ - 2 * kPageMargin, kRowH, kKeyRow, box.index);  // keys alone
      }
    } else if (box.open) {
      drawOpenRow(box, open);
      addRowKeys(y, kOpenTop + kRowCover, y + kOpenTop + (kRowCover - kRowButton) / 2, box.index);
    } else {
      drawEpisodeRow(y, item, groupRow(box.index));
      addRowKeys(y, kRowH, y + (kRowH - kRowButton) / 2, box.index);
    }
    if (box.below > 0 && groupButtonShown()) {
      // The group's one button: the audio stops, then they download.
      const int by = y + box.h + 8;
      const int bw = width_ - 2 * kPageMargin;
      thickRect(d_, kPageMargin, by, bw, kGroupButtonH, 2, true);
      keys_.add(kPageMargin, by, bw, kGroupButtonH, kKeyGroup, box.index);  // keys alone
      const char* now =
          np_.state == PlayState::Playing ? tr(STR_PODCAST_DOWNLOAD_NOW_STOPS_AUDIO) : tr(STR_PODCAST_DOWNLOAD_NOW);
      textCenter(d_, sansBodyBold(), kPageMargin + bw / 2, by + (kGroupButtonH - lineHeight(d_, sansBodyBold())) / 2,
                 now, bw - 16);
    } else if (box.below > 0) {
      // 7a-18: a tap turns Bluetooth off for speed. 7a-20: an outlined button as Download now, "Disconnects
      // Bluetooth" smaller under its label.
      const int by = y + box.h + 8;
      const int bw = width_ - 2 * kPageMargin;
      const int fh = fasterH();
      thickRect(d_, kPageMargin, by, bw, fh, 2, true);
      keys_.add(kPageMargin, by, bw, fh, kKeyGroup, box.index);  // keys alone
      const Face f = sansBodyBold();
      const Face n = sansTiny();
      const int ty = by + (fh - (lineHeight(d_, f) + 2 + lineHeight(d_, n))) / 2;
      textCenter(d_, f, kPageMargin + bw / 2, ty, tr(STR_DL_FASTER), bw - 16);
      textCenter(d_, n, kPageMargin + bw / 2, ty + lineHeight(d_, f) + 2, tr(STR_DL_FASTER_NOTE), bw - 16);
    }
    // A 1 px rule between two closed rows; the open row has its frame, a label or the button parts them otherwise.
    if (b + 1 < shown && !box.open && !boxes[b + 1].open && box.below == 0 && boxes[b + 1].above == 0) {
      d_.drawFastHLine(kPageMargin, y + kRowH - 1, width_ - 2 * kPageMargin, true);
    }
  }
  // The page count, under the rows; the note under it (it never runs over the count).
  int footTop = listEnd + 6;
  if (labelled()) {
    if (shown > 0 && (top_ > 0 || boxes[shown - 1].index + 1 < n)) {
      char buf[32];
      snprintf(buf, sizeof(buf), "%d\xE2\x80\x93%d / %d", boxes[0].index + 1, boxes[shown - 1].index + 1, n);
      textTo(d_, sansTiny(), width_ - kPageMargin, listEnd + 2, buf);
      footTop = listEnd + 2 + lineHeight(d_, sansTiny()) + 6;
    }
  } else if (n > rows && listEnd <= y0 + rows * kRowH) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%d\xE2\x80\x93%d / %d", top_ + 1, std::min(n, top_ + rows), n);
    textTo(d_, sansTiny(), width_ - kPageMargin, y0 + rows * kRowH + 2, buf);
    footTop = y0 + rows * kRowH + 2 + lineHeight(d_, sansTiny()) + 6;
  }
  drawNote(footTop);
}

// The tab and the page, for the session's record: the restart comes back to them.
uint8_t PodcastsApp::packArg() const {
  return static_cast<uint8_t>((static_cast<uint8_t>(tab_) & kArgTabMask) |
                              (std::min(pageIndex(), kArgMaxPage) << kArgPageShift));
}

// A Wi-Fi session for everything that waits (network/NetSession.h), driven by PodcastSyncActivity over this app:
// the list stays on screen and keeps working. It ends with the device's quiet restart back into this list when
// Wi-Fi was used (7a-15: not on builds with the radio's network code, net::runOnRadio(): the list is simply there
// again). Every row of the Downloading group goes with it, oldest first.
void PodcastsApp::startSession(const uint8_t jobs) {
  if (radio::card::available()) {
    // 7a-18: on the download task, in the background: nothing opens over the list, and the screen on show stays.
    if (jobs & net::kJobDownloads) {
      downloads::list().startAll();
      downloads::save();
      audio::log::line("podcasts: downloads asked for: %d episodes queued%s", downloads::list().count(),
                       work::running() ? " (the run that is on takes them)" : "");  // 7a-20: every tap logs
    }
    work::start(jobs);
    note_[0] = '\0';
    fullSet_ = false;
    takeWork();
    buildRows();
    return;
  }
  if (pendingScreen_ || sessionUp_) return;
  if (jobs & net::kJobFeeds) net::request(net::kJobFeeds, net::Trigger::User);
  // From the player (waiting rows start when playback pauses): the list is where a session is shown, on the On
  // device tab, where the downloads that start are.
  if (screen_ != Screen::List && screen_ != Screen::ShowEpisodes) openDeviceTab();
  if (downloads::fillSession()) net::request(net::kJobDownloads, net::Trigger::User);
  const Library& lib = Library::get();
  const char* show = screen_ == Screen::ShowEpisodes && show_ >= 0 && show_ < lib.showCount() ? lib.show(show_).folder : "";
  buildRows();
  Activity* screen = new (std::nothrow) PodcastSyncActivity(renderer, mappedInputManager, show, packArg());
  if (!screen) return;
  pendingScreen_ = screen;
  waiting_ = Waiting::Sync;
  note_[0] = '\0';
  fullSet_ = false;
  sessionUp_ = true;
  session_ = net::Progress{};
  feedsRunning_ = false;
  feedsPainted_ = false;
  leaving_ = false;
  audioWins_ = false;
  PodcastSyncActivity::Host host;
  host.context = this;
  host.paint = &PodcastsApp::paintSession;
  host.progress = &PodcastsApp::sessionProgress;
  host.touch = &PodcastsApp::sessionTouch;
  host.back = &PodcastsApp::sessionBack;
  host.ending = &PodcastsApp::sessionEnding;
  PodcastSyncActivity::setHost(host);
  buildRows();  // the group's button goes while the session runs
  full_ = true;
}

// A tap on a row's download control (owner's decisions 2 and 3, DownloadList.h): it joins the Downloading group
// (nothing playing: it downloads now, or after the one coming in; audio playing: it waits for the audio to pause), or,
// in the group already, leaves it. While a session runs nothing plays: a row added goes into that session.
void PodcastsApp::downloadTap(const int libRow) {
  const Library& lib = Library::get();
  if (libRow < 0 || libRow >= lib.rowCount()) return;
  const Row& r = lib.row(libRow);
  const char* folder = lib.show(r.show).folder;
  const bool radioWork = radio::card::available();
  const auto tap = downloads::list().tap(folder, r.id, (radioWork || !sessionUp_) && Player::get().playing());
  full_ = true;
  note_[0] = '\0';
  switch (tap) {
    case dl::List::Tap::Full:
      // Nothing changes; the row says the group is full until the next tap.
      snprintf(fullRef_.folder, sizeof(fullRef_.folder), "%s", folder);
      fullRef_.id = r.id;
      fullSet_ = true;
      return;
    case dl::List::Tap::Ignored:
      return;
    case dl::List::Tap::Removed:
      downloads::save();
      if (sessionUp_) downloads::sessionRemove(folder, r.id);
      buildRows();
      return;
    case dl::List::Tap::Waits:
      downloads::save();
      buildRows();
      return;
    case dl::List::Tap::Starts:
      downloads::save();
      if (radioWork) {
        // 7a-18: the download task takes it now, or after the one coming in.
        work::start(net::kJobDownloads);
        takeWork();
        buildRows();
      } else if (sessionUp_) {
        downloads::sessionAdd(folder, r.id);
        buildRows();
      } else {
        startSession();
      }
      return;
  }
}

// The X on a row of the Downloading group: it leaves the group and its part is deleted; the one coming in stops
// first (the download job deletes its part once the transfer has let go of the file).
void PodcastsApp::cancelTap(const int libRow) {
  Library& lib = Library::get();
  if (libRow < 0 || libRow >= lib.rowCount()) return;
  const Row& r = lib.row(libRow);
  const char* folder = lib.show(r.show).folder;
  const uint32_t id = r.id;
  const auto c = downloads::list().cancel(folder, id);
  if (c == dl::List::Cancel::None) return;
  if (c == dl::List::Cancel::StopRunning) {
    downloads::cancelRunning(folder, id);
    if (radio::card::available()) {
      work::stopRunning();  // 7a-18: the download task stops it at its next piece; its part goes then
    } else {
      sessionAsk_ |= PodcastSyncActivity::kStopRunning;
    }
  } else {
    if (sessionUp_) downloads::sessionRemove(folder, id);
    lib.deleteDownload(libRow);
  }
  downloads::save();
  note_[0] = '\0';
  buildRows();
  full_ = true;
}

// Play on a downloaded row. While episodes download, audio wins (decision 8): the session stops, what it was
// downloading waits for the audio, and the episode plays once the session is over (after its restart).
void PodcastsApp::playTap(const int libRow) {
  // 7a-18: on the download task, a play stops the downloads by itself at their next piece (they wait for the audio).
  if (!sessionUp_ || radio::card::available()) {
    play(libRow);
    return;
  }
  const Library& lib = Library::get();
  const Row& r = lib.row(libRow);
  downloads::keepPlayForReturn(lib.show(r.show).folder, r.id);
  audioWins_ = true;
  sessionAsk_ |= PodcastSyncActivity::kStopSession;
}

// The group's Download now: the audio stops (its place is kept; nothing resumes it after the session), then every
// row of the group downloads.
void PodcastsApp::groupButtonTap() {
  if (sessionUp_ || pendingScreen_) return;
  Player& p = Player::get();
  if (p.playing()) {
    p.pause();
    p.saveNow();
  }
  p.snapshot(np_);
  audioWasPlaying_ = false;
  startSession();
}

void PodcastsApp::openDeviceTab() {
  screen_ = Screen::List;
  tab_ = Tab::Device;
  top_ = 0;
  open_ = -1;
  covers_.clear();
  buildRows();
  full_ = true;
}

// After a session that a play stopped: that episode plays now (once).
void PodcastsApp::playAfterSession() {
  net::DownloadRef ref{};
  if (!downloads::takePlayForReturn(ref)) return;
  const int row = rowFor(ref);
  if (row < 0 || !Library::get().row(row).downloaded()) return;
  // The rows say what waits for this audio; "Download stopped" at the foot would say less.
  note_[0] = '\0';
  play(row);
}

// 7a-18: what the download task is doing, as the list shows it (sessionUp_ and session_ are the session's words for
// it, as on the builds that keep PodcastSyncActivity).
void PodcastsApp::takeWork() {
  if (!radio::card::available()) return;
  sessionUp_ = work::running();
  session_ = sessionUp_ ? work::progress() : net::Progress{};
}

// The download task changed the index or the group (main task, the render lock held, PodcastSync.cpp work::watch()):
// the rows are made again and the open row found again by its show and id (the index's rows move).
void PodcastsApp::workChanged(void* self) {
  auto* app = static_cast<PodcastsApp*>(self);
  Library& lib = Library::get();
  char openFolder[64] = {};
  uint32_t openId = 0;
  if (app->open_ >= 0 && app->open_ < lib.rowCount()) {
    const Row& r = lib.row(app->open_);
    snprintf(openFolder, sizeof(openFolder), "%s", lib.show(r.show).folder);
    openId = r.id;
  }
  const int was = app->open_;
  app->open_ = -1;
  for (int s = 0; openId && s < lib.showCount(); s++) {
    if (strcmp(lib.show(s).folder, openFolder) == 0) app->open_ = lib.findRow(static_cast<uint16_t>(s), openId);
  }
  if (app->show_ >= lib.showCount()) {
    app->show_ = -1;
    app->screen_ = app->screen_ == Screen::ShowEpisodes ? Screen::List : app->screen_;
  }
  app->takeWork();
  app->buildRows();
  if (app->open_ >= 0 && app->open_ != was) app->readOpenDescription();
}

// From PodcastSyncActivity's render (the render task, its lock held; the main task is in the session).
uint8_t PodcastsApp::paintSession(void* self) {
  auto* app = static_cast<PodcastsApp*>(self);
  if (app->feedsRunning_ && app->feedsPainted_) return PodcastSyncActivity::kPaintNone;
  if (app->screen_ != Screen::List && app->screen_ != Screen::ShowEpisodes) return PodcastSyncActivity::kPaintNone;
  // The rows' text and the open row's lines go to PSRAM: the internal RAM is the TLS transfer's.
  psram::Scope psramFirst;
  const bool full = app->takeFullRefresh();
  app->d_.fillRect(0, 0, app->width_, app->height_, false);
  app->covers_.clear();
  app->drawList();
  if (app->feedsRunning_) app->feedsPainted_ = true;
  return full ? PodcastSyncActivity::kPaintFull : PodcastSyncActivity::kPaintFast;
}

// Main task, the render lock held.
void PodcastsApp::sessionProgress(void* self, const net::Progress& progress) {
  auto* app = static_cast<PodcastsApp*>(self);
  app->session_ = progress;
  if (progress.job == net::kJobFeeds && !app->feedsRunning_) {
    app->feedsRunning_ = true;
    app->feedsPainted_ = false;
    app->open_ = -1;  // its row may move
  }
}

// A touch while the session runs (main task, the render lock held): the list works as it does without one (pages,
// tabs, shows, rows, downloads); what needs the session to act comes back as PodcastSyncActivity::Ask. Nothing
// reacts while the feeds rebuild the index the list is drawn from.
uint8_t PodcastsApp::sessionTouch(void* self, const uint8_t kind, const int x, const int y) {
  auto* app = static_cast<PodcastsApp*>(self);
  if (app->feedsRunning_) return 0;
  if (app->screen_ != Screen::List && app->screen_ != Screen::ShowEpisodes) return 0;
  app->sessionAsk_ = 0;
  const bool redraw = app->handleTouch(static_cast<AppTouch>(kind), x, y);
  uint8_t ask = app->sessionAsk_;
  app->sessionAsk_ = 0;
  if (app->closeRequested_) {
    // "‹ Home" on the main list: the app is left; the downloads pause.
    app->closeRequested_ = false;
    app->leaving_ = true;
    ask |= PodcastSyncActivity::kStopSession;
  }
  if (redraw) ask |= PodcastSyncActivity::kRedraw;
  return ask;
}

// Back or the home gesture while the session runs (main task, the render lock held). On a show's page Back goes to
// the main list; on the main list (and the home gesture anywhere) it leaves the app: the downloads pause, the
// restart goes Home, and they go on when Podcasts is next opened (decision 7; no question asked, decision 6). Back
// during an update stops it, as before, and the restart comes back here.
uint8_t PodcastsApp::sessionBack(void* self, const bool home) {
  auto* app = static_cast<PodcastsApp*>(self);
  if (!home && app->feedsRunning_) return PodcastSyncActivity::kStopSession;
  if (!home && app->screen_ == Screen::ShowEpisodes) {
    app->screen_ = Screen::List;
    app->top_ = 0;
    app->open_ = -1;
    app->fullSet_ = false;
    app->covers_.clear();
    app->buildRows();
    app->full_ = true;
    return PodcastSyncActivity::kRedraw;
  }
  app->leaving_ = true;
  return PodcastSyncActivity::kStopSession;
}

// As the session ends, before its restart (main task, the render lock held): what it left undone pauses (or waits
// for the audio a play asked for), and the restart comes back to the show, tab and page on screen now; Home when the
// app was left; with nothing resumed over the play that was asked for.
void PodcastsApp::sessionEnding(void* self, net::Return& out) {
  auto* app = static_cast<PodcastsApp*>(self);
  downloads::list().sessionEnded(app->audioWins_);
  downloads::save();
  if (app->leaving_) {
    out.leave = true;
    return;
  }
  const Library& lib = Library::get();
  const bool showPage = app->screen_ == Screen::ShowEpisodes && app->show_ >= 0 && app->show_ < lib.showCount();
  out.arg = app->packArg();
  snprintf(out.show, sizeof(out.show), "%s", showPage ? lib.show(app->show_).folder : "");
  if (app->audioWins_) out.resume = false;
}

void PodcastsApp::readOpenDescription() {
  openDesc_[0] = '\0';
  if (open_ < 0) return;
  const Library& lib = Library::get();
  if (lib.readDescription(open_, openDesc_, sizeof(openDesc_))) return;
  // Episodes fetched by a build that stored no descriptions: the next feed update brings them, so the description's
  // place says what does that. (Nothing is fetched by opening a row.)
  if (!lib.showHasDescriptions(open_)) snprintf(openDesc_, sizeof(openDesc_), "%s", tr(STR_PODCAST_TAP_UPDATE));
}

void PodcastsApp::openRow(const int libRow) {
  open_ = libRow;
  readOpenDescription();
  full_ = true;
}

void PodcastsApp::play(const int libRow) {
  Library& lib = Library::get();
  if (libRow < 0 || libRow >= lib.rowCount()) return;
  const Row& r = lib.row(libRow);
  auto* e = static_cast<audio::EpisodeToPlay*>(psram(sizeof(audio::EpisodeToPlay)));
  if (!e) return;
  new (e) audio::EpisodeToPlay();
  if (lib.audioPath(libRow, e->path, sizeof(e->path))) {
    const audio::podcast::ShowEntry& s = lib.show(r.show);
    snprintf(e->title, sizeof(e->title), "%s", r.title);
    snprintf(e->show, sizeof(e->show), "%s", s.rec.title);
    snprintf(e->folder, sizeof(e->folder), "%s", s.folder);
    e->published = r.published;
    e->id = r.id;
    e->durationMs = r.durationS * 1000;
    lib.showCover(r.show, e->cover);
    if (Player::get().playEpisode(*e)) {
      Player::get().snapshot(np_);
      if (np_.state == PlayState::Paused) Player::get().resume();
      setScreen(Screen::Player);
    }
  }
  free(e);
  Player::get().snapshot(np_);
}

int PodcastsApp::playingRow() const {
  if (np_.source != audio::Source::Podcast) return -1;
  const Library& lib = Library::get();
  for (int s = 0; s < lib.showCount(); s++) {
    if (strcmp(lib.show(s).folder, np_.podcastFolder) == 0) return lib.findRow(static_cast<uint16_t>(s), np_.episodeId);
  }
  return -1;
}

void PodcastsApp::rowTap(const int item, const int x) {
  const Library& lib = Library::get();
  // While a session runs the subscriptions stay as they are (an update may be reading them; the keyboard is a
  // screen of its own): Remove and Add feed wait. A show still opens.
  if (sessionUp_ && item < 0) return;
  if (item <= -2) {
    // A feed with no show: only its Remove button acts.
    if (x < width_ - kPageMargin - 130) return;
    const int feed = -2 - item;
    char url[512];
    snprintf(url, sizeof(url), "%s", feed < lib.feedCount() ? lib.feedUrl(feed) : "");
    note(Library::get().removeFeed(url) ? tr(STR_PODCAST_FEED_REMOVED) : tr(STR_PODCAST_FEED_NOT_REMOVED));
    reload();
    full_ = true;
    return;
  }
  if (item < 0) {
    pendingScreen_ = new (std::nothrow) KeyboardEntryActivity(renderer, mappedInputManager, tr(STR_PODCAST_ADD_FEED),
                                                              "https://", 500, InputType::Url);
    if (pendingScreen_) waiting_ = Waiting::Keyboard;
    return;
  }
  show_ = item;
  screen_ = Screen::ShowEpisodes;
  top_ = 0;
  open_ = -1;
  buildRows();
  full_ = true;
}

// A tap on an episode's row. Its button: download, or play. Anywhere else: the row opens, or closes when it is the
// open one; in the open row the two buttons under the description act.
void PodcastsApp::episodeTap(const RowBox& box, const int x, const int y) {
  Library& lib = Library::get();
  const int row = box.item;
  if (row < 0 || row >= lib.rowCount()) return;
  const Row& r = lib.row(row);
  const int right = width_ - kPageMargin;
  const int buttonTop = box.open ? box.y + kOpenTop : box.y;
  const int buttonH = box.open ? kRowCover : kRowH;
  if (x >= right - kRowButton - 12 && y >= buttonTop && y < buttonTop + buttonH) {
    if (groupRow(box.index)) {
      cancelTap(row);
    } else if (r.downloaded()) {
      playTap(row);
    } else {
      downloadTap(row);
    }
    return;
  }
  if (!box.open) {
    note_[0] = '\0';
    openRow(row);
    return;
  }
  const int by = box.y + box.h - kOpenBottom - kOpenButtonH;
  if (y >= by - 6) {
    const int bw = (width_ - 2 * kPageMargin - 10) / 2;
    if (x < kPageMargin + bw + 5) {
      const bool played = !r.played();
      if (row == playingRow()) {
        Player::get().markEpisodePlayed(played);  // the one in the player: it stops there when marked played
        Player::get().snapshot(np_);
      } else {
        lib.setPlayed(row, played);
      }
      note_[0] = '\0';
    } else if (rowDl(row) != RowDl::None) {
      // A row of the Downloading group: Delete download is its X.
      cancelTap(row);
      return;
    } else if (r.downloaded() || (r.flags & Row::kPartial)) {
      if (row == playingRow()) Player::get().stop();
      note(lib.deleteDownload(row) ? tr(STR_PODCAST_DOWNLOAD_DELETED) : tr(STR_DOWNLOAD_FAILED));
      Player::get().snapshot(np_);
    } else {
      return;
    }
    // The row may leave the list (New: played; On this device: no file): buildRows() closes it then.
    buildRows();
    full_ = true;
    return;
  }
  open_ = -1;
  full_ = true;
}

void PodcastsApp::listTap(const int tapX, const int y) {
  if (homeLinkHit(tapX, y)) {
    if (screen_ == Screen::ShowEpisodes) {
      screen_ = Screen::List;
      top_ = 0;
      open_ = -1;
      buildRows();
      full_ = true;
    } else {
      closeRequested_ = true;
    }
    return;
  }
  // The list is drawn mirrored right to left (AudioUi.h): from here its taps are tested against the left-to-right
  // boxes (the Update button, the tabs, a row's button, the open row's buttons, a feed's Remove).
  const int x = cf::ui::mirrorTap(tapX, width_, cf::rtl());
  freshRows();
  // A row that said the group is full says it until the next tap.
  fullSet_ = false;
  // Update; "Downloading n": the On device tab (no update until the group is empty).
  const int uw = updateButtonW();
  if (y >= kPageHeaderBottom - 50 && y < kPageHeaderBottom + 6 && x >= width_ - kPageMargin - uw - 8) {
    if (!downloads::list().empty()) {
      openDeviceTab();
    } else if (!sessionUp_) {
      if (radio::card::available()) work::updateTapped();  // rc3: the earbud search's 5 s (EarbudTurn.h)
      startSession(net::kJobFeeds);
    }
    return;
  }
  if (screen_ == Screen::List) {
    const int sy = kPageHeaderBottom + 16;
    if (y >= sy && y < sy + kSegH) {
      const int sw = width_ - 2 * kPageMargin;
      const int i = std::max(0, std::min(2, (x - kPageMargin) * 3 / sw));
      if (static_cast<int>(tab_) != i) {
        tab_ = static_cast<Tab>(i);
        top_ = 0;
        open_ = -1;
        note_[0] = '\0';
        covers_.clear();
        buildRows();
        full_ = true;
      }
      return;
    }
  }
  // 7a-14: the Find row; not while a session runs (the subscriptions stay as they are, as for Add feed).
  if (findRowShown() && y >= rowsTop() - FindPane::kFindRowH && y < rowsTop()) {
    // 7a-18: Find's requests take the network in turn with the download task: Find opens while downloads run.
    if ((!sessionUp_ || radio::card::available()) && !pendingScreen_) openFind();
    return;
  }
  RowBox boxes[kMaxBoxes];
  OpenText open;
  const int shown = layoutRows(boxes, kMaxBoxes, open);
  for (int b = 0; b < shown; b++) {
    // The group's Download now (7a-18: or Download faster), under its last row.
    const int by = boxes[b].y + boxes[b].h + 8;
    if (boxes[b].below > 0 && y >= by - 4 && y < by + boxes[b].below - 4) {
      if (groupButtonShown()) {
        groupButtonTap();
      } else if (fasterShown()) {
        // Bluetooth off the way Settings > Audio's Disconnect does it; the episode goes on from where it is with the
        // fast settings once it is off (radio/CardDownload.h).
        audio::log::line("podcasts: Download faster: Bluetooth goes off");
        radio::fast::bluetoothOff();
        fasterAsked_ = true;
        buildRows();
        full_ = true;
      }
      return;
    }
  }
  for (int b = 0; b < shown; b++) {
    if (y < boxes[b].y || y >= boxes[b].y + boxes[b].h) continue;
    if (screen_ == Screen::List && tab_ == Tab::Shows) {
      rowTap(boxes[b].item, x);
    } else {
      episodeTap(boxes[b], x, y);
    }
    return;
  }
}

Activity* PodcastsApp::takeScreen() {
  Activity* s = pendingScreen_;
  pendingScreen_ = nullptr;
  return s;
}

void PodcastsApp::screenDone(const ActivityResult& result) {
  const Waiting was = waiting_;
  waiting_ = Waiting::None;
  full_ = true;
  if (was == Waiting::FindKeyboard) {
    if (result.isCancelled || !find_) return;
    const auto* text = std::get_if<KeyboardResult>(&result.data);
    if (text) find_->searchFor(text->text.c_str());
    return;
  }
  if (was == Waiting::Keyboard) {
    if (result.isCancelled) return;
    const auto* text = std::get_if<KeyboardResult>(&result.data);
    if (!text) return;
    if (Library::get().addFeed(text->text.c_str())) {
      note(tr(STR_PODCAST_FEED_ADDED));
    } else {
      note(tr(STR_PODCAST_FEED_NOT_ADDED));
    }
    reload();
    return;
  }
  if (was == Waiting::Sync) {
    PodcastSyncActivity::setHost({});
    sessionUp_ = false;
    feedsRunning_ = false;
    // A session that never got going (no saved network, nothing to do) had no ending: what it was to download
    // pauses here (the same as its ending did, when it had one).
    downloads::list().sessionEnded(audioWins_);
    downloads::save();
    // The index is rebuilt and its rows move: the open row is found again by its show and id.
    char openFolder[64] = {};
    uint32_t openId = 0;
    if (open_ >= 0 && open_ < Library::get().rowCount()) {
      const Row& r = Library::get().row(open_);
      snprintf(openFolder, sizeof(openFolder), "%s", Library::get().show(r.show).folder);
      openId = r.id;
    }
    open_ = -1;
    Library::get().load();
    downloads::reconcile();
    for (int s = 0; openId && s < Library::get().showCount(); s++) {
      if (strcmp(Library::get().show(s).folder, openFolder) == 0) {
        open_ = Library::get().findRow(static_cast<uint16_t>(s), openId);
      }
    }
    const int reopen = open_;
    buildRows();
    if (open_ >= 0 && open_ == reopen) readOpenDescription();
    // What was done (what the session paused has been resumed by it).
    snprintf(note_, sizeof(note_), "%s", sync::lastSummary());
    Player::get().snapshot(np_);
    audioWasPlaying_ = Player::get().playing();
    // No restart came (the simulator, or Wi-Fi never started): what the restart would have done is done here.
    if (leaving_) {
      leaving_ = false;
      closeRequested_ = true;  // AppActivity closes the app after this
      return;
    }
    if (audioWins_) {
      audioWins_ = false;
      playAfterSession();
    }
  }
}

// --- Find (7a-14) -----------------------------------------------------------------------------

bool PodcastsApp::findRowShown() const { return screen_ == Screen::List && tab_ == Tab::Shows && findnet::available(); }

void PodcastsApp::openFind() {
  if (!find_) find_ = FindPane::make(covers_, keys_);
  if (!find_) {
    audio::log::line("find: no memory for it");
    return;
  }
  find_->open();
  screen_ = Screen::Find;
  note_[0] = '\0';
  covers_.clear();
  full_ = true;
}

// Back on the Shows tab, at its first page: a show subscribed to meanwhile is there, by its name (Library::addFeed()
// keeps the list of feeds up to date; its episodes come with the next Update).
void PodcastsApp::closeFind() {
  screen_ = Screen::List;
  tab_ = Tab::Shows;
  top_ = 0;
  open_ = -1;
  keys_.focusOn(kKeyFind);  // keys alone: the ring back on the Find row
  covers_.clear();
  buildRows();
  full_ = true;
}

void PodcastsApp::findAct(const FindPane::Act act) {
  switch (act) {
    case FindPane::Act::Leave:
      closeFind();
      break;
    case FindPane::Act::Keyboard:
      if (!pendingScreen_ && find_) {
        pendingScreen_ = new (std::nothrow)
            KeyboardEntryActivity(renderer, mappedInputManager, tr(STR_SEARCH), find_->query(), 60, InputType::Text);
        if (pendingScreen_) waiting_ = Waiting::FindKeyboard;
      }
      break;
    case FindPane::Act::Subscribed:
    case FindPane::Act::None:
      break;
  }
}

// Find's tick: its requests and covers, then the volume card and the covers' thumbnails (only once the page's
// pictures are all on the card: one redraw for them all).
bool PodcastsApp::findTick() {
  findnet::shown();  // 7a-20: Wi-Fi stays on while Find shows
  FindPane::Act act = FindPane::Act::None;
  const bool changed = find_->tick(act);
  if (act != FindPane::Act::None) findAct(act);
  if (changed || act != FindPane::Act::None) {
    full_ = true;
    return true;
  }
  if (volumeKeys_.takeRedraw()) {
    Player::get().snapshot(np_);
    cardShown_ = true;
    return true;
  }
  if (cardShown_ && volumeKeys_.cardTimeUp()) {
    cardShown_ = false;
    return true;
  }
  if (!find_->busy() && covers_.tick()) return true;
  return false;
}

// --- The player and its lists -------------------------------------------------------------

int PodcastsApp::listCount() const {
  switch (screen_) {
    case Screen::Menu:
      return kMenuCount;
    case Screen::Speeds:
      return audio::rules::kSpeedStepCount;
    case Screen::Sleeps:
      return kSleepCount;
    default:
      return 0;
  }
}

void PodcastsApp::listLabel(const int i, char* out, const int cap) const {
  char v[24];
  switch (screen_) {
    case Screen::Menu:
      if (i == kMenuSpeed) {
        audio::rules::speedLabel(speedX100(np_), v, sizeof(v));
        snprintf(out, cap, "%s: %s", tr(STR_AUDIO_SPEED), v);
      } else if (i == kMenuSleep) {
        snprintf(out, cap, "%s: %s", tr(STR_AUDIO_SLEEP_TIMER), sleepName(np_.sleep));
      } else {
        snprintf(out, cap, "%s", tr(STR_PODCAST_EPISODES));
      }
      return;
    case Screen::Speeds:
      audio::rules::speedLabel(audio::rules::kSpeedSteps[i], v, sizeof(v));
      snprintf(out, cap, "%s%s", audio::rules::kSpeedSteps[i] == speedX100(np_) ? "\xE2\x80\xA2 " : "", v);
      return;
    case Screen::Sleeps:
      snprintf(out, cap, "%s%s", kSleeps[i] == np_.sleep ? "\xE2\x80\xA2 " : "", sleepName(kSleeps[i]));
      return;
    default:
      out[0] = '\0';
  }
}

void PodcastsApp::listSelect() {
  Player& p = Player::get();
  switch (screen_) {
    case Screen::Menu:
      if (cursor_ == kMenuSpeed) {
        setScreen(Screen::Speeds);
        cursor_ = audio::rules::speedIndex(speedX100(np_));
      } else if (cursor_ == kMenuSleep) {
        openSleeps();
        break;
      } else {
        screen_ = Screen::List;
        buildRows();
        full_ = true;
      }
      wtop_ = listTopFor(cursor_, 0, wheelListRows(), listCount());
      break;
    case Screen::Speeds:
      p.setSpeed(audio::rules::kSpeedSteps[cursor_] / 100.0f);
      setScreen(Screen::Player);
      break;
    case Screen::Sleeps:
      p.setSleepTimer(kSleeps[cursor_]);
      setScreen(Screen::Player);
      break;
    default:
      break;
  }
  p.snapshot(np_);
}

int PodcastsApp::menuRowFor(const Screen list) { return list == Screen::Speeds ? kMenuSpeed : kMenuSleep; }

// The sleep timer's list with its cursor on the timer set (MENU > Sleep timer, the player's moon button).
void PodcastsApp::openSleeps() {
  setScreen(Screen::Sleeps);
  cursor_ = 0;
  for (int i = 0; i < kSleepCount; i++) {
    if (kSleeps[i] == np_.sleep) cursor_ = i;
  }
  wtop_ = listTopFor(cursor_, 0, wheelListRows(), listCount());
}

void PodcastsApp::drawPlayer() {
  drawTitleBar(d_, width_, tr(STR_MUSIC_NOW_PLAYING),
               np_.source == audio::Source::Podcast ? np_.state : PlayState::Stopped);
  if (np_.source != audio::Source::Podcast) {
    textCenter(d_, sansBody(), width_ / 2, 150, tr(STR_PODCAST_NOTHING_PLAYING), width_ - 40);
    return;
  }
  // The show and the date line: right to left the show at the right. The cover, the controls and the bars keep
  // their places; the title beside the cover sits by its own direction (AudioUi.h textOwn).
  textFrom(d_, sansBody(), 20, 58, np_.artist, 280);
  // 6p: the episode's date in the UI language's form ("Nov 30, 2026", "30.11.2026"), not the player's English one.
  char date[32];
  cf::dates::utcDate(np_.published, date, sizeof(date), true);
  textTo(d_, sansBody(), width_ - 20, 58, date[0] ? date : np_.album);
  if (!cover(d_, np_.cover, 20, 96, kPlayerCover, false, audio::blankart::Kind::Podcast)) covers_.want(np_.cover, kPlayerCover);
  noteNoCover(d_, np_, kPlayerCover);
  // The title on up to three lines; 6p: under the output note when there is one, on as many as still fit above
  // the Speed button.
  const Face tf = sansLarge();
  const int noteTitleY = outputNoteTitleY(d_, width_, np_);
  int y = noteTitleY ? noteTitleY : 98;
  int maxLines = 3;
  if (noteTitleY) {
    maxLines = 0;
    while (maxLines < 3 && fitsColumn(y + maxLines * (lineStep(d_, tf) + 4))) ++maxLines;
  }
  d_.setFace(tf.id, tf.style);
  const bool rtlTitle = cf::rtlText(np_.title);
  const int columnW = width_ - 20 - 188;  // a title set right to left ends at the right margin
  const auto lines = d_.wrapText(np_.title, rtlTitle ? columnW : 276, std::max(1, maxLines));
  for (const auto& l : lines) {
    if (rtlTitle) {
      textRight(d_, tf, 188 + columnW, y, l.c_str());
    } else {
      text(d_, tf, 188, y, l.c_str(), 276);
    }
    y += lineStep(d_, tf) + 4;
  }
  drawPlayerButtons(d_, width_, speedX100(np_), np_);
  uint32_t pos = np_.positionMs;
  if (scrubNet_ != 0) pos = audio::rules::scrubLanding(scrubFromMs_, scrubNet_, np_.durationMs);
  drawProgressAndVolume(d_, width_, pos, np_.durationMs, np_.volume);
  drawOutputNote(d_, width_, np_);
  addPlayerKeys();  // keys alone
}

// The tab as drawn (right to left mirrored), tapped at its centre.
void PodcastsApp::tabTap(const int tab) {
  const int sw = width_ - 2 * kPageMargin;
  const int cx = kPageMargin + sw * tab / 3;
  const int cw = sw * (tab + 1) / 3 - sw * tab / 3;
  listTap(mirrorX(d_, cx, cw) + cw / 2, kPageHeaderBottom + 16 + kSegH / 2);
}

void PodcastsApp::drawMenuList() {
  const char* title = tr(STR_APP_PODCASTS);
  if (screen_ == Screen::Speeds) title = tr(STR_AUDIO_SPEED);
  if (screen_ == Screen::Sleeps) title = tr(STR_AUDIO_SLEEP_TIMER);
  drawTitleBar(d_, width_, title, np_.source == audio::Source::Podcast ? np_.state : PlayState::Stopped);
  wtop_ = listTopFor(cursor_, wtop_, wheelListRows(), listCount());
  drawWheelList(
      d_, width_, listCount(), cursor_, wtop_,
      [](void* ctx, const int i, char* out, const int cap) {
        static_cast<const PodcastsApp*>(ctx)->listLabel(i, out, cap);
      },
      this, screen_ == Screen::Menu);
}

void PodcastsApp::draw() {
  width_ = d_.width();
  height_ = d_.height();
  const bool wheel = !busy_ && (screen_ == Screen::Player || screen_ == Screen::Menu || screen_ == Screen::Speeds ||
                                screen_ == Screen::Sleeps);
  const bool topOnly = topOnly_ && wheel && d_.pass() == AppPass::Update;
  topOnly_ = false;
  d_.fillRect(0, 0, width_, topOnly ? kWheelTop : height_, false);
  frames_.drawn(millis());
  drawnPosMs_ = np_.positionMs;
  covers_.clear();
  keys_.clear();
  if (busy_) {
    busyShown_ = true;
    drawPageHeader(d_, width_, tr(STR_APP_PODCASTS));
    textCenter(d_, sansLarge(), width_ / 2, 260, tr(STR_LOADING), width_ - 40);
  } else if (screen_ == Screen::List || screen_ == Screen::ShowEpisodes) {
    drawList();
  } else if (screen_ == Screen::Find && find_) {
    find_->draw(d_);
  } else if (screen_ == Screen::Player) {
    drawPlayer();
    addWheelKeys(keys_, d_, kKeyMenu, kKeyWheel);  // keys alone: MENU and the centre
  } else {
    drawMenuList();
  }
  // Keys alone: a ring on MENU or the centre is in the wheel's part of the screen, which a frame that keeps the wheel
  // does not draw; such a frame draws the wheel again when the ring comes onto it or leaves it.
  const bool ringOnWheel = wheel && screen_ == Screen::Player && keys_.focusFrom(kWheelTop);
  if (wheel && (!topOnly || ringOnWheel != wheelRingShown_)) {
    if (topOnly) d_.fillRect(0, kWheelTop, width_, height_ - kWheelTop, false);
    drawWheel(d_, width_, Icon::Back30, Icon::Fwd30,
              "\xE2\x80\x93"
              "15",
              "+30");
  }
  wheelRingShown_ = ringOnWheel;
  // Keys alone: the ring on the list's, Find's or the player's target (the lists over the wheel have their solid
  // row).
  if (!busy_ && (screen_ == Screen::List || screen_ == Screen::ShowEpisodes || screen_ == Screen::Player ||
                 (screen_ == Screen::Find && find_))) {
    keys_.ring(d_);
  }
  if (cardShown_) {
    const int top = wheel ? (kWheelTop - kVolumeCardH) / 2 + 16 : (height_ - kVolumeCardH) / 2;
    volumeCard(d_, width_ / 2, top, np_.volume);
  }
}

void PodcastsApp::applyScrub() {
  if (scrubNet_ == 0) return;
  Player::get().snapshot(np_);
  if (np_.source == audio::Source::Podcast && np_.durationMs > 0) {
    Player::get().seekInItem(audio::rules::scrubLanding(scrubFromMs_, scrubNet_, np_.durationMs));
  }
  scrubNet_ = 0;
  Player::get().snapshot(np_);
}

bool PodcastsApp::tick() {
  if (screen_ != Screen::Find) {
    // 7a-21: a quiet restart comes back to this tab and show (not from Find: it waits until Find is left).
    const Library& lib = Library::get();
    net::returnPoint(net::Screen::Podcasts, packArg(),
                     screen_ == Screen::ShowEpisodes && show_ >= 0 && show_ < lib.showCount() ? lib.show(show_).folder : "");
  }
  if (busy_) {
    if (!busyShown_) return false;
    reload();
    busy_ = false;
    full_ = true;
    if (returnPending_) {
      // Back from a session's restart: the show whose episodes were on screen, and the page it ended on (6i).
      returnPending_ = false;
      const Library& lib = Library::get();
      char want[64];
      if (!apps::audio_apps::takePodcastsShow(want, sizeof(want))) snprintf(want, sizeof(want), "%s", net::bootShow());
      for (int s = 0; want[0] && s < lib.showCount(); s++) {
        if (strcmp(lib.show(s).folder, want) != 0) continue;
        show_ = s;
        screen_ = Screen::ShowEpisodes;
      }
      top_ = 0;
      buildRows();
      if (restartReturn_) {
        top_ = pageStartOf(returnPage_);
        buildRows();
      }
    }
    if (restartReturn_) {
      // A play asked for during the session that ended in this restart: it plays now. Nothing else starts by itself
      // on this return (what the session left is paused, or waits for that audio).
      playAfterSession();
    } else {
      // Opened by the user: a play kept for some other return is not this one's.
      net::DownloadRef stale{};
      downloads::takePlayForReturn(stale);
    }
    audioWasPlaying_ = Player::get().playing();
    return true;
  }
  // 7a-18: the download task's state; what it changed is drawn (a fast refresh), the running row every few seconds.
  if (radio::card::available()) {
    if (fasterAsked_ && !radio::fast::bluetoothOn()) fasterAsked_ = false;  // off now: the row may come again later
    const bool wasUp = sessionUp_;
    takeWork();
    const bool listShown = screen_ == Screen::List || screen_ == Screen::ShowEpisodes;
    if (workSeen_ != work::version() || wasUp != sessionUp_) {
      workSeen_ = work::version();
      if (wasUp && !sessionUp_) snprintf(note_, sizeof(note_), "%s", sync::lastSummary());
      buildRows();
      workPending_ = workPending_ || listShown;
    }
    // rc3: the status line's words changed (the next show, the next episode, or the work ended: drawn once more).
    if (listShown) {
      char now[64];
      statusText(now, sizeof(now));
      if (strcmp(now, statusShown_) != 0) {
        workPending_ = true;
        snprintf(statusShown_, sizeof(statusShown_), "%s", now);  // once: the repaint below draws it
      }
    }
    if (sessionUp_ && listShown && millis() - progressMs_ >= 3000) workPending_ = true;
    // rc3: what the work changed is drawn at most once a second (the page's fast refresh).
    if (listShown && status::repaintDue(workPending_, millis(), workPaintMs_)) {
      workPending_ = false;
      workPaintMs_ = millis();
      progressMs_ = workPaintMs_;
      return true;
    }
  }
  // Find has the screen: nothing starts by itself meanwhile (downloads that wait for a pause start once it is left).
  if (screen_ == Screen::Find && find_) return findTick();
  if (waiting_ == Waiting::None && !pendingScreen_ && !sessionUp_) {
    // The restart came before the jobs (memory was short): they run now, from here.
    if (net::bootJobsDue(net::Screen::Podcasts)) {
      startSession();
      return true;
    }
    const bool playingNow = Player::get().playing();
    // 7a-20 (the owner's decision, replacing decision 7): opening Podcasts starts nothing; a paused group waits for
    // Download now.
    // The audio went from playing to paused or stopped: rows that waited for it start (and the paused ones with
    // them). Seen as that change only: a play still connecting the earbuds is never taken for a pause. 7a-18: on the
    // download task the background's own rule does it, wherever the reader is (PodcastSync.cpp work::).
    const bool wasPlaying = audioWasPlaying_;
    audioWasPlaying_ = playingNow;
    if (!radio::card::available() && wasPlaying && !playingNow && downloads::list().audioPaused()) {
      startSession();
      return true;
    }
  }
  if (volumeKeys_.takeRedraw()) {
    Player::get().snapshot(np_);
    cardShown_ = screen_ != Screen::Player;
    topOnly_ = screen_ != Screen::List && screen_ != Screen::ShowEpisodes;
    return true;
  }
  if (cardShown_ && volumeKeys_.cardTimeUp()) {
    cardShown_ = false;
    topOnly_ = screen_ != Screen::List && screen_ != Screen::ShowEpisodes;
    return true;
  }
  if (covers_.tick()) return true;
  if (scrubNet_ != 0 && !keyScrub_ && millis() - lastStepMs_ >= kRestMs) {
    applyScrub();
    topOnly_ = true;
    return true;
  }
  if (listMoved_ && millis() - lastStepMs_ >= kRestMs) {
    listMoved_ = false;
    topOnly_ = true;
    return true;
  }
  audio::NowPlaying now;
  Player::get().snapshot(now);
  const bool changed = now.version != np_.version || now.state != np_.state;
  np_ = now;
  if (changed) {
    topOnly_ = screen_ != Screen::List && screen_ != Screen::ShowEpisodes;
    // The list's "12 min left" and ticks follow what the player saved (pause, end).
    if (!topOnly_) buildRows();
    return true;
  }
  if (screen_ == Screen::Player && np_.state == PlayState::Playing && scrubNet_ == 0 &&
      audio::timesDue(drawnPosMs_, np_.positionMs, kTimesEveryMs)) {
    drawnPosMs_ = np_.positionMs;
    topOnly_ = true;
    return true;
  }
  return false;
}

bool PodcastsApp::handleInput(const AppButton button) {
  if (button == AppButton::Up || button == AppButton::Down) return true;  // volume keys: volumeKey()
  if (busy_) return button != AppButton::Back;
  if (screen_ == Screen::Find && find_) {
    if (button == AppButton::Back) {
      findAct(find_->back());
      full_ = true;
    } else if (button == AppButton::Left || button == AppButton::Right) {
      if (find_->turn(button == AppButton::Left ? -1 : 1)) full_ = true;
    }
    return true;
  }
  switch (button) {
    case AppButton::Back:
      if (screen_ == Screen::List) return false;
      if (screen_ == Screen::Player && fromHome_) return false;  // back to Home
      if (screen_ == Screen::ShowEpisodes || screen_ == Screen::Player) {
        screen_ = Screen::List;
        buildRows();
        full_ = true;
      } else {
        setScreen(screen_ == Screen::Menu ? Screen::Player : Screen::Menu);
      }
      return true;
    case AppButton::Left:
    case AppButton::Right: {
      const int dir = button == AppButton::Left ? -1 : 1;
      if (screen_ == Screen::List || screen_ == Screen::ShowEpisodes) {
        turnPage(dir);
        full_ = true;
      } else {
        Player::get().jump(dir < 0 ? -15 : 30);
        Player::get().snapshot(np_);
      }
      return true;
    }
    case AppButton::Confirm:
      if (screen_ == Screen::Player) Player::get().togglePause();
      if (screen_ == Screen::Menu || screen_ == Screen::Speeds || screen_ == Screen::Sleeps) listSelect();
      return true;
    default:
      return true;
  }
}

void PodcastsApp::wheelTap(const int x, const int y) {
  Player& p = Player::get();
  switch (wheelZone(x, y)) {
    case WheelZone::Menu:
      if (screen_ == Screen::Player) {
        setScreen(Screen::Menu);
        cursor_ = 0;
        wtop_ = 0;
      } else if (screen_ == Screen::Menu) {
        setScreen(Screen::Player);
      } else {
        cursor_ = screen_ == Screen::Speeds ? kMenuSpeed : kMenuSleep;
        setScreen(Screen::Menu);
      }
      break;
    case WheelZone::Left:
      p.jump(-15);
      break;
    case WheelZone::Right:
      p.jump(30);
      break;
    case WheelZone::Bottom:
      p.togglePause();
      break;
    case WheelZone::Centre:
      if (screen_ == Screen::Player) {
        p.togglePause();
      } else {
        listSelect();
      }
      break;
    case WheelZone::None:
      break;
  }
  p.snapshot(np_);
  topOnly_ = screen_ != Screen::List && screen_ != Screen::ShowEpisodes;
}

bool PodcastsApp::handleTouch(const AppTouch kind, const int x, const int y) {
  if (busy_) {
    if (kind == AppTouch::Tap && homeLinkHit(x, y)) closeRequested_ = true;
    return false;
  }
  if (screen_ == Screen::Find && find_) {
    switch (kind) {
      case AppTouch::Down:
        downX_ = x;
        downY_ = y;
        return false;
      case AppTouch::Up: {
        const int dy = y - downY_;
        if (std::abs(dy) < kSwipe || std::abs(dy) < std::abs(x - downX_)) return false;
        if (!find_->turn(dy < 0 ? 1 : -1)) return false;
        full_ = true;
        return true;
      }
      case AppTouch::Tap:
        findAct(find_->tap(x, y));
        full_ = true;
        return true;
      default:
        return false;
    }
  }
  if (screen_ == Screen::List || screen_ == Screen::ShowEpisodes) {
    switch (kind) {
      case AppTouch::Down:
        downX_ = x;
        downY_ = y;
        return false;
      case AppTouch::Up: {
        // A swipe turns the page; it never touches a download (6i).
        const int dy = y - downY_;
        if (std::abs(dy) < kSwipe || std::abs(dy) < std::abs(x - downX_)) return false;
        return turnPage(dy < 0 ? 1 : -1);
      }
      case AppTouch::Tap:
        listTap(x, y);
        return true;
      default:
        return false;
    }
  }
  switch (kind) {
    case AppTouch::Down:
      ring_.begin(x, y);
      return false;
    case AppTouch::Move: {
      const int steps = ring_.move(x, y);
      if (steps == 0) return false;
      lastStepMs_ = millis();
      if (screen_ == Screen::Player) {
        if (np_.source != audio::Source::Podcast) return false;
        if (scrubNet_ == 0) {
          Player::get().snapshot(np_);
          scrubFromMs_ = np_.positionMs;
        }
        scrubNet_ += steps;
      } else {
        cursor_ = std::max(0, std::min(listCount() - 1, cursor_ + steps));
        listMoved_ = true;
      }
      if (frames_.step(millis())) {
        topOnly_ = true;
        return true;
      }
      return false;
    }
    case AppTouch::Up:
      ring_.end();
      if (scrubNet_ != 0) {
        applyScrub();
        topOnly_ = true;
        return true;
      }
      if (listMoved_) {
        listMoved_ = false;
        topOnly_ = true;
        return true;
      }
      return false;
    case AppTouch::Tap:
      if (ring_.moved()) return false;
      if (y >= kWheelTop) {
        wheelTap(x, y);
        return true;
      }
      if (screen_ == Screen::Player) {
        if (np_.source != audio::Source::Podcast) return false;
        // The Speed button steps the speed; the moon opens the sleep timer's list.
        const PlayerButton b = playerButtonAt(d_, width_, speedX100(np_), np_, x, y);
        if (b == PlayerButton::Speed) Player::get().setSpeed(audio::rules::nextSpeed(speedX100(np_)) / 100.0f);
        if (b == PlayerButton::Sleep) openSleeps();
        if (b == PlayerButton::None) return false;
        Player::get().snapshot(np_);
        topOnly_ = true;
        return true;
      }
      if (y >= kListTop && y < kWheelTop) {
        const int r = (y - kListTop) / kListRowH;
        if (wtop_ + r < listCount()) {
          cursor_ = wtop_ + r;
          listSelect();
          topOnly_ = screen_ != Screen::List && screen_ != Screen::ShowEpisodes;
          return true;
        }
      }
      return false;
    case AppTouch::LongPress:
      return false;
  }
  return false;
}

}  // namespace apps::podcasts

#endif  // CROSSFADE_AUDIO
