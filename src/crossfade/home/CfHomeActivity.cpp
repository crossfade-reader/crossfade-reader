#include "crossfade/ui/CfDates.h"
#include "CfHomeActivity.h"

#if CROSSFADE_AUDIO

#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <Xtc.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>

#include "CfMoreActivity.h"
#include "CfNotInstalledActivity.h"
#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "RecentBooksStore.h"
#include "apps/AppRegistry.h"
#include "apps/AudioApps.h"
#include <cstdlib>

#include <HalClock.h>
#include <esp_heap_caps.h>

#include <ctime>

#include "CfHoroscopeActivity.h"
#include "CfIndexShortcuts.h"
#include "CfRowWrap.h"
#include "CfTiles.h"
#include "CfWeatherActivity.h"
#include "CfWeatherParts.h"
#include "crossfade/settings/CfAudioSettingsActivity.h"
#include "crossfade/ui/CfGlyphs.h"
#include "crossfade/calendar/CalendarData.h"
#include "crossfade/calendar/CalendarPages.h"
#include "crossfade/calendar/CalendarStore.h"
#include "crossfade/cosmos/CosmosData.h"
#include "crossfade/cosmos/CosmosSettingsActivity.h"
#include "crossfade/cosmos/TransitPages.h"
#include "apps/AppWidgets.h"
#include "activities/settings/SettingsSection.h"
#include "audio/AudioDevice.h"
#include "audio/PodcastLibrary.h"
#include "audio/AudioPlayer.h"
#include "crossfade/recent/RecentLedger.h"
#include "crossfade/recent/RecentMerge.h"
#include "network/NetSession.h"
#include "util/BookProgress.h"
#include "util/ButtonNavigator.h"

// The word menu fades from black to light grey in six steps, as the mock-up (#000, #1f1f1f, #3d3d3d, #5c5c5c,
// #7a7a7a, #949494): the steps between the native greys are dithered. Build with -DCF_HOME_MENU_NATIVE_PAIRS=1 to
// use only the native greys, two words each (black, black, #555, #555, #aaa, #aaa).
#ifndef CF_HOME_MENU_NATIVE_PAIRS
#define CF_HOME_MENU_NATIVE_PAIRS 0
#endif

namespace cf::home {

namespace {

// The carousel theme on the Picco's 480 x 800. A larger screen's Home scales each of these (ui::homeScale(),
// CfScale.h): at 540 x 960 the carousel is 278 px from y 50, the rule at 424, the words from 436.
constexpr int kCarouselTop = 42;  // 30 px top bar + 12
constexpr int kCarouselH = 232;
constexpr int kTitleLineTop = 286;  // carousel end + 12
constexpr int kRuleY = 353;
constexpr int kMenuTop = 363;
constexpr int kMenuRowH = 58;
constexpr int kMenuAir = 23;  // under the six rows, over the now-playing bar (89 px with it on the Picco's 800)

struct CarouselLayout {
  int top;       // the carousel's top
  int h;         // its height, and the centre slot's size
  int slotX;     // the centre slot, centred on the screen (124 on the Picco's 480 px)
  int titleTop;  // the centre item's title line
  int ruleY;
  int menuTop;
  int rowH;      // the word rows
};

// push: how far the rule and the words move down, for the empty Home's note on more than one line (6p); the rows
// then close up to keep their room above the now-playing bar.
CarouselLayout carouselLayout(const ui::Scale& s, const int push = 0) {
  CarouselLayout l{};
  l.top = s.px(kCarouselTop);
  l.h = s.px(kCarouselH);
  l.slotX = (ui::screenW() - l.h) / 2;
  l.titleTop = s.px(kTitleLineTop);
  l.ruleY = s.px(kRuleY) + push;
  l.menuTop = s.px(kMenuTop) + push;
  // The six rows share the room down to the now-playing bar and its air: 58 px on the Picco, closer on a screen too
  // short to keep that room (552 x 768), never more than a quarter over the scaled 58 on a tall one (71 at 960).
  const int room = ui::screenH() - ui::kNowPlayingH - s.px(kMenuAir) - l.menuTop;
  l.rowH = std::min(s.px(kMenuRowH) * 5 / 4, room / 6);
  return l;
}

// The size the centre slot's pictures are made at (232 on the Picco; the Tiles theme fits the same ones).
int thumbSlot() { return ui::homeScale().px(kCarouselH); }

constexpr uint8_t kMenuPairs[6] = {kInk, kInk, kGrey, kGrey, kLight, kLight};
// Six steps with the 3 pixel pattern: black, then 8, 7, 6, 5 and 4 ninths (5e, to try on the Picco).
constexpr uint8_t kMenuSix[6] = {kInk, ninths(8), ninths(7), ninths(6), ninths(5), ninths(4)};
// 7a-23, the default (the owner's "F", 2026-12-16): the plain 4x4 pattern at 16, 14, 12, 10, 8 and 6 sixteenths.
constexpr uint8_t kMenuEighths[6] = {kInk, eighths(7), eighths(6), eighths(5), eighths(4), eighths(3)};
constexpr uint8_t kMenuSteps[6] = {inkFor(0x00), inkFor(0x1f), inkFor(0x3d), inkFor(0x5c), inkFor(0x7a), inkFor(0x94)};
#ifdef SIMULATOR
// Simulator only: CF_PREVIEW_PAIRS=1 shows the pairs without a rebuild.
const uint8_t* const kMenuInk = getenv("CF_PREVIEW_PAIRS") ? kMenuPairs : kMenuSteps;
#elif CF_HOME_MENU_NATIVE_PAIRS
constexpr const uint8_t* kMenuInk = kMenuPairs;
#else
constexpr const uint8_t* kMenuInk = kMenuSteps;
#endif

std::atomic<bool> g_carouselWipe{false};
// 8a: the target the keys' focus was on when Home was left, so that Back from a section lands on it again.
ui::Hit g_homeFocus{};
bool g_homeFocusSet = false;
std::atomic<bool> g_fullCleanNext{false};  // a player screen has just closed: Home's next frame is a full refresh
std::atomic<MenuFade> g_menuFade{MenuFade::Eighths};  // the Home words (CMD:FADE EIGHTHS|SIX|PAIRS)
bool carouselWipe() { return g_carouselWipe.load(); }

uint8_t menuLevel(const GfxRenderer& r, const int i) {
#ifdef SIMULATOR
  // Simulator only: CF_PREVIEW_MENU="16,14,12,10,8,6" tries other steps without a rebuild.
  static uint8_t tried[6];
  static const bool have = [] {
    const char* v = getenv("CF_PREVIEW_MENU");
    if (!v) return false;
    int a[6];
    if (sscanf(v, "%d,%d,%d,%d,%d,%d", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5]) != 6) return false;
    for (int k = 0; k < 6; ++k) tried[k] = static_cast<uint8_t>(a[k]);
    return true;
  }();
  if (have) return tried[i];
#endif
  if (SETTINGS.cfHomeTheme == CrossPointSettings::CF_HOME_SOLID) return kInk;
  if (trueGreys(r)) return kMenuPairs[i];
  switch (g_menuFade.load()) {
    case MenuFade::Eighths:
      return kMenuEighths[i];
    case MenuFade::Six:
      return kMenuSix[i];
    case MenuFade::Pairs:
      break;
  }
  return kMenuInk[i];
}

const char* menuLabel(const int i) {
  switch (i) {
    case 0:
      return tr(STR_CF_BOOKS);
    case 1:
      return tr(STR_APP_MUSIC);
    case 2:
      return tr(STR_CF_AUDIOBOOKS);
    case 3:
      return tr(STR_CF_PODCASTS);
    case 4:
      return tr(STR_CF_MORE);
    default:
      return tr(STR_SETTINGS_TITLE);
  }
}

}  // namespace

void CfHomeActivity::onEnter() {
  Activity::onEnter();
  // No Wi-Fi page is open any more; what one paused without a restart following plays on (6o).
  net::wifiPagesLeft();
  cleanNext_ = true;  // arriving from a book or an app: their pages leave ghosts
  movesSinceClean_ = 0;
  if (!items_) {
    void* mem = heap_caps_calloc(kMaxItems, sizeof(recent::Item), MALLOC_CAP_SPIRAM);
    items_ = static_cast<recent::Item*>(mem);
  }
  buildList();
  centre_ = 0;
  loadVisibleThumbs();
  np_.read();
  if (SETTINGS.cfHomeTheme == CrossPointSettings::CF_HOME_TILES) {
    // The new-episodes tile counts from the podcast index: read it once if that tile is on Home.
    const tiles::Layout& layout = tiles::layout();
    for (int i = 0; i < layout.count; ++i) {
      if (layout.e[i].kind == tiles::Kind::NewEpisodes && !audio::podcast::Library::get().loaded()) {
        audio::podcast::Library::get().load();
      }
    }
  }
  if (SETTINGS.cfHomeTheme == CrossPointSettings::CF_HOME_TILES ||
      SETTINGS.cfHomeTheme == CrossPointSettings::CF_HOME_INDEX) {
    // Tiles: the widgets' data. Index: the masthead's weather.
    cosmos::load();
    cosmos::updateLocal();
    cosmosVersion_ = cosmos::version();
    cosmosTickMs_ = millis();
  }
  // The calendar: its saved events (the Index theme's "upcoming" row), and what its Update buttons do: the widget
  // fetch, which takes the calendars along in its one Wi-Fi session and restarts afterwards.
  calendar::load();
  calendarVersion_ = calendar::version();
#ifdef SIMULATOR
  // No Wi-Fi there: straight to the calendars (they are read from the sample card).
  calendar::setUpdateHandler([]() { calendar::fetchAll(); });
#else
  // A Wi-Fi session (network/NetSession.h) that comes back to the Calendar page after its restart.
  // 7b2: the calendars only (the Calendar page's and Settings > Calendars' own part).
  calendar::setUpdateHandler(
      []() { cosmos::refresh(cosmos::kFetchCalendars, nullptr, static_cast<uint8_t>(net::Screen::Calendar)); });
#endif
  if (SETTINGS.cfHomeTheme == CrossPointSettings::CF_HOME_INDEX) index::shortcuts();
  memset(tilePage_, 0, sizeof(tilePage_));
  lastMinute_ = -1;
  // 8a, keys: the focus where it was when Home was left; at first the cover (Fade, Solid) or Continue.
  const bool carousel = SETTINGS.cfHomeTheme == CrossPointSettings::CF_HOME_FADE ||
                        SETTINGS.cfHomeTheme == CrossPointSettings::CF_HOME_SOLID;
  if (g_homeFocusSet) {
    focus_.focus().focusOn(g_homeFocus.id, g_homeFocus.value);
  } else {
    focus_.focus().focusOn(carousel ? HitCentre : HitRecent, 0);
  }
  requestUpdate();
}

void CfHomeActivity::onExit() {
  Activity::onExit();
  // (The activity manager holds the render lock here.)
  g_homeFocusSet = focus_.focus().current(g_homeFocus) || g_homeFocusSet;
  for (auto& t : thumbs_) t.release();
  free(items_);
  items_ = nullptr;
  count_ = 0;
  recent::saveLedger();
}

void CfHomeActivity::buildList() {
  count_ = 0;
  if (!items_) return;
  // 7a: each provider's whole list is looked at (seen) and one of each kind of audio place kept from it (audio).
  // The music provider has the most: 8 albums and 6 stations.
  constexpr int kSeen = 16;
  // Books, as CrossPoint's recents keep them (most recently opened first, missing files skipped).
  auto* books = static_cast<recent::Item*>(heap_caps_calloc(kMaxItems, sizeof(recent::Item), MALLOC_CAP_SPIRAM));
  auto* audio =
      static_cast<recent::Item*>(heap_caps_calloc(recent::kAudioPlaces, sizeof(recent::Item), MALLOC_CAP_SPIRAM));
  auto* seen = static_cast<recent::Item*>(heap_caps_calloc(kSeen, sizeof(recent::Item), MALLOC_CAP_SPIRAM));
  if (!books || !audio || !seen) {
    free(books);
    free(audio);
    free(seen);
    LOG_ERR("CFHOME", "OOM: recent lists");
    return;
  }
  recent::LedgerTable& ledger = recent::ledger();
  int8_t percents[kMaxItems];  // how far each book is read; -1 when not known
  int nb = 0;
  for (const RecentBook& book : RECENT_BOOKS.getBooks()) {
    if (nb >= kMaxItems) break;
    if (RecentBooksStore::isMissing(book)) continue;
    if (nb == 0) ledger.touchBookIfNew(book.path.c_str());  // the book read last, stamped once
    recent::Item& item = books[nb++];
    item.kind = recent::Kind::Book;
    snprintf(item.key, sizeof(item.key), "%s", book.path.c_str());
    const char* title = book.title.c_str();
    if (book.title.empty()) {
      const size_t slash = book.path.find_last_of('/');
      title = book.path.c_str() + (slash == std::string::npos ? 0 : slash + 1);
    }
    snprintf(item.title, sizeof(item.title), "%s", title);
    const int pct = loadBookProgress(book.path);
    percents[nb - 1] = static_cast<int8_t>(pct);
    if (!book.author.empty() && pct >= 0) {
      snprintf(item.subtitle, sizeof(item.subtitle), "%s \xC2\xB7 %d%%", book.author.c_str(), pct);
    } else if (!book.author.empty()) {
      snprintf(item.subtitle, sizeof(item.subtitle), "%s", book.author.c_str());
    } else if (pct >= 0) {
      snprintf(item.subtitle, sizeof(item.subtitle), "%d%%", pct);
    }
    std::string cover = book.coverBmpPath;
    if (cover.empty()) {
      // Constructors only derive the cache paths (as HomeActivity::resolveGridCoverPaths).
      if (FsHelpers::hasReflowableBookExtension(book.path)) {
        if (auto epub = makeUniqueNoThrow<Epub>(book.path, "/.crosspoint")) cover = epub->getThumbBmpPath();
      } else if (FsHelpers::hasXtcExtension(book.path)) {
        if (auto xtc = makeUniqueNoThrow<Xtc>(book.path, "/.crosspoint")) cover = xtc->getThumbBmpPath();
      }
    }
    snprintf(item.cover.path, sizeof(item.cover.path), "%s", cover.c_str());
    item.stamp = ledger.stampOf(item.key);
  }
  // Audio, from every provider that runs here.
  int na = 0;
  const bool booksOnly = SETTINGS.homeCarousel == CrossPointSettings::HOME_CAROUSEL_BOOKS;
  if (!booksOnly) {
    for (int p = 0; p < recent::providerCount() && na < recent::kAudioPlaces; ++p) {
      recent::AudioProvider* provider = recent::provider(p);
      if (!provider->available()) continue;
      // 7a: one of each kind, the latest used: music's album and its Shuffle Songs entry, the radio's chosen and its
      // browsed station, an audiobook and a podcast; six places at most (RecentMerge.h).
      const int got = provider->list(seen, kSeen);
      na += recent::pickAudio(seen, got, audio + na, recent::kAudioPlaces - na);
    }
  }
  // Books take the places audio leaves (four at least); the cut comes before the merge, so audio is never pushed out.
  count_ = recent::homeList(books, nb, audio, na, booksOnly, items_, kMaxItems);
  // The Index theme's progress line under Continue: known for a book only.
  continuePercent_ = -1;
  for (int i = 0; i < nb && count_ > 0 && items_[0].kind == recent::Kind::Book; ++i) {
    if (strcmp(books[i].key, items_[0].key) == 0) continuePercent_ = percents[i];
  }
#ifdef SIMULATOR
  // Simulator only: CF_PREVIEW_PROGRESS=34 draws the Index theme's progress line without a book read that far.
  if (const char* v = getenv("CF_PREVIEW_PROGRESS")) continuePercent_ = count_ > 0 ? atoi(v) : -1;
#endif
  free(books);
  free(audio);
  free(seen);
  recent::saveLedger();
  for (int i = 0; i < kMaxItems; ++i) {
    thumbs_[i].release();
    thumbTried_[i] = false;
    thumbWanted_[i] = false;
  }
}

void CfHomeActivity::placements(int& centre, int left[3], int right[3]) const {
  for (int d = 0; d < 3; ++d) left[d] = right[d] = -1;
  centre = count_ > 0 ? centre_ : -1;
  if (count_ <= 1) return;
  const int nLeft = std::min(3, (count_ - 1) / 2);
  const int nRight = std::min(3, count_ - 1 - nLeft);
  for (int d = 0; d < nLeft; ++d) left[d] = wrap(centre_ - 1 - d);
  for (int d = 0; d < nRight; ++d) right[d] = wrap(centre_ + 1 + d);
}

void CfHomeActivity::loadVisibleThumbs() {
  int c, left[3], right[3];
  placements(c, left, right);
  const int visible[7] = {c, left[0], right[0], left[1], right[1], left[2], right[2]};
  const int slot = thumbSlot();
  for (const int i : visible) {
    if (i < 0 || thumbTried_[i]) continue;
    thumbTried_[i] = true;
    char path[256];
    if (thumbPath(items_[i], path, sizeof(path), slot)) {
      Thumb t;
      if (loadThumb(path, t)) {
        RenderLock lock(*this);
        thumbs_[i].release();
        thumbs_[i] = t;
        continue;
      }
    }
    // Made after the first frame, one per loop pass (makeOneThumb).
    const bool hasPicture = items_[i].kind == recent::Kind::Book || items_[i].cover.type != 0;
    thumbWanted_[i] = hasPicture;
  }
}

bool CfHomeActivity::makeOneThumb() {
  const int slot = thumbSlot();
  for (int i = 0; i < count_; ++i) {
    if (!thumbWanted_[i]) continue;
    if (!makeThumb(items_[i], slot)) {
      if (thumbPutOff()) return false;  // the audio ring is low: try again on a later pass
      thumbWanted_[i] = false;
      return true;
    }
    thumbWanted_[i] = false;
    char path[256];
    Thumb t;
    if (thumbPath(items_[i], path, sizeof(path), slot) && loadThumb(path, t)) {
      RenderLock lock(*this);
      thumbs_[i].release();
      thumbs_[i] = t;
    }
    return true;
  }
  return false;
}

void CfHomeActivity::move(const int delta) {
  if (count_ <= 1) return;
  {
    RenderLock lock(*this);
    centre_ = wrap(centre_ + delta);
  }
  // Covers leave ghosts behind on fast refreshes: every fifth move cleans the screen, the others are fast.
  // (5d cleaned a second after the last move; swiping at a normal pace, that was a full flash on every swipe.)
  if (++movesSinceClean_ >= 5) {
    movesSinceClean_ = 0;
    cleanNext_ = true;
  }
  wipeNext_ = true;
  loadVisibleThumbs();
  requestUpdate();
}

void CfHomeActivity::resumeCentre() {
  if (count_ <= 0) return;
  const recent::Item& item = items_[centre_];
  if (item.kind == recent::Kind::Book) {
    recent::ledger().touch(item.key);
    recent::saveLedger();
    activityManager.goToReader(item.key);
    return;
  }
  for (int p = 0; p < recent::providerCount(); ++p) {
    recent::AudioProvider* provider = recent::provider(p);
    if (provider->kind() == item.kind && provider->available() && provider->resume(item)) {
      // Straight to the app's player; a swipe from left to right there comes back here.
      const char* app = item.kind == recent::Kind::Audiobook ? "audiobooks"
                        : item.kind == recent::Kind::Episode ? "podcasts"
                                                             : "music";
      if (apps::findApp(app) && apps::audio_apps::openNowPlaying(app)) return;
      np_.read();
      requestUpdate();
      return;
    }
  }
}

void CfHomeActivity::openMenu(const Menu m) {
  switch (m) {
    case Menu::Books:
      activityManager.goToLibrary();
      break;
    case Menu::Music:
      apps::audio_apps::open("music");
      break;
    case Menu::Audiobooks:
    case Menu::Podcasts: {
      const char* id = m == Menu::Audiobooks ? "audiobooks" : "podcasts";
      if (apps::findApp(id)) {
        apps::audio_apps::open(id);
      } else {
        startActivityForResult(
            std::make_unique<CfNotInstalledActivity>(renderer, mappedInput, menuLabel(static_cast<int>(m))),
            [this](const ActivityResult&) { requestUpdate(); });
      }
      break;
    }
    case Menu::More:
      startActivityForResult(std::make_unique<CfMoreActivity>(renderer, mappedInput), [this](const ActivityResult&) {
        np_.read();
        requestUpdate();
      });
      break;
    case Menu::Settings:
      activityManager.goToSettings();
      break;
    case Menu::Count:
      break;
  }
}

void CfHomeActivity::loop() {
#ifdef SIMULATOR
  // Simulator only: CF_PREVIEW_OPEN=transit opens the Transit page once, for shots of it before the Apps list
  // that leads to it is merged.
  static bool previewOpened = false;
  if (!previewOpened && getenv("CF_PREVIEW_OPEN") && strcmp(getenv("CF_PREVIEW_OPEN"), "transit") == 0) {
    previewOpened = true;
    if (auto page = cosmos::makeTransitPage(renderer, mappedInput)) {
      startActivityForResult(std::move(page), [this](const ActivityResult&) { requestUpdate(); });
      return;
    }
  }
#endif
  // Back from a Wi-Fi session's quiet restart (network/NetSession.h). Its jobs are still to run (the restart came
  // first, memory was short): they run now, the tiles saying so. Or they are done: the page it was started from.
  // 6o: a session started on a page comes back ON that page, on both restarts. Home is not drawn under it (render()
  // leaves the panel alone until the page is open), and the page runs the jobs itself, as Podcasts does. A page
  // that could not be opened leaves them to Home, on the next pass here.
  const bool jobsDue = net::bootJobsDue(net::Screen::Home);
  const net::Screen bootPage = net::takeBootPage();
  if (net::pageScreen(bootPage) && net::bootPageFromApps()) {
    // It was opened from More > Apps: back through them, so that its Back goes where it went.
    if (auto more = makeUniqueNoThrow<CfMoreActivity>(renderer, mappedInput, static_cast<uint8_t>(bootPage), jobsDue)) {
      startActivityForResult(std::move(more), [this](const ActivityResult&) {
        cosmosVersion_ = cosmos::version();
        np_.read();
        cleanNext_ = true;
        requestUpdate();
      });
      return;
    }
  }
  switch (bootPage) {
    case net::Screen::Weather:
      openWeather(jobsDue);
      return;
    case net::Screen::Calendar:
      openCalendar(0, jobsDue);
      return;
    case net::Screen::Horoscope:
      openHoroscope(jobsDue);
      return;
    case net::Screen::Transit:
      openTransit(jobsDue);
      return;
    case net::Screen::More:
      // A Wi-Fi page opened from More was left (its restart): back on More.
      openMenu(Menu::More);
      return;
    case net::Screen::AudioSettings:
      // The restart for the earbuds after wired audio, asked in Settings > Audio: back on it.
      if (auto page = makeUniqueNoThrow<settings::CfAudioSettingsActivity>(renderer, mappedInput)) {
        startActivityForResult(std::move(page), [this](const ActivityResult&) {
          np_.read();
          cleanNext_ = true;
          requestUpdate();
        });
      }
      return;
    default:
      break;
  }
  if (jobsDue) {
    tiles::setUpdating(true);
    requestUpdateAndWait();
    net::run(net::bootScreen());
    tiles::setUpdating(false);
    cosmosVersion_ = cosmos::version();
    cleanNext_ = true;
    requestUpdate();
    return;
  }

  // 8a: a reader without a touchscreen works Home with the keys.
  if (ui::focusShown() && homeKeys()) return;

  // Carousel: a sideways swipe above the rule moves one item.
  int sx = 0;
  int sy = 0;
  const auto swipe = mappedInput.wasSwipe(&sx, &sy);
  const bool sideways = swipe == MappedInputManager::SwipeDir::Left || swipe == MappedInputManager::SwipeDir::Right;
  const uint8_t theme = SETTINGS.cfHomeTheme;
  if (sideways && theme == CrossPointSettings::CF_HOME_TILES) {
    swipeTile(sx, sy, swipe == MappedInputManager::SwipeDir::Left ? 1 : -1);
    return;
  }
  if (sideways && theme != CrossPointSettings::CF_HOME_INDEX && sy < carouselLayout(ui::homeScale()).ruleY) {
    move(swipe == MappedInputManager::SwipeDir::Left ? 1 : -1);
    return;
  }

  int tx = 0;
  int ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty)) {
    ui::Hit hit{};
    bool found = false;
    {
      RenderLock lock(*this);
      if (const ui::Hit* h = hits_.find(tx, ty)) {
        hit = *h;
        found = true;
      }
    }
    if (found) {
      haptic_feedback::touchAction();
      if (hit.id >= HitCentre && hit.id <= HitCalendar) {
        tapHit(hit);
        return;
      }
    }
  }

  // The Moon and the sky are worked out here, about once a minute; any change redraws the tiles
  // (on the Index theme: the masthead's weather after an Update on the weather page).
  if ((theme == CrossPointSettings::CF_HOME_TILES || theme == CrossPointSettings::CF_HOME_INDEX) &&
      millis() - cosmosTickMs_ > 60000) {
    cosmosTickMs_ = millis();
    cosmos::updateLocal();
    const uint32_t v = cosmos::version();
    if (v != cosmosVersion_) {
      cosmosVersion_ = v;
      requestUpdate();
    }
  }

  // The to-do and focus tiles follow their apps (a task ticked elsewhere, the timer's minute).
  if (theme == CrossPointSettings::CF_HOME_TILES) {
    const uint32_t v = apps::widgets::version();
    if (v != widgetVersion_) {
      const bool first = widgetVersion_ == 0;
      widgetVersion_ = v;
      if (!first) requestUpdate();
    }
  }

  // A date tile and a Transit tile follow the clock: one redraw when the minute changes.
  if (theme == CrossPointSettings::CF_HOME_TILES && halClock.isAvailable()) {
    struct tm now {};
    if (halClock.localTime(now) && now.tm_min != lastMinute_) {
      const bool first = lastMinute_ < 0;
      lastMinute_ = now.tm_min;
      bool hasClock = false;
      const tiles::Layout& layout = tiles::layout();
      // A Transit tile counts minutes to its arrivals: it follows the clock too.
      for (int i = 0; i < layout.count; ++i) {
        const tiles::Kind k = layout.e[i].kind;
        // So does a Calendar tile: an event starts ("Now") or ends and drops off.
        hasClock = hasClock || k == tiles::Kind::DateTime || k == tiles::Kind::Stop1 || k == tiles::Kind::Stop2 ||
                   k == tiles::Kind::Calendar;
      }
      if (hasClock && !first) requestUpdate();
    }
  }
  // The Index masthead's date: one redraw when the day changes (lastMinute_ holds the day of the month here).
  if (theme == CrossPointSettings::CF_HOME_INDEX && halClock.isAvailable()) {
    struct tm now {};
    if (halClock.localTime(now) && now.tm_mday != lastMinute_) {
      const bool first = lastMinute_ < 0;
      lastMinute_ = now.tm_mday;
      if (!first) requestUpdate();
    }
  }
  // The Index theme's "upcoming" row and the Tiles theme's Calendar tile follow the calendar's events.
  if ((theme == CrossPointSettings::CF_HOME_INDEX || theme == CrossPointSettings::CF_HOME_TILES) &&
      calendar::version() != calendarVersion_) {
    calendarVersion_ = calendar::version();
    requestUpdate();
  }

  // The side buttons of a touch reader turn the carousel and Confirm resumes its centre (keys alone: homeKeys()).
  if (!ui::focusShown()) {
    if (theme == CrossPointSettings::CF_HOME_FADE || theme == CrossPointSettings::CF_HOME_SOLID) {
      ButtonNavigator::onNextPress([this] { move(1); });
      ButtonNavigator::onPreviousPress([this] { move(-1); });
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      resumeCentre();
      return;
    }
  }

  // The now-playing bar follows the player (a song change, pause, the end).
  if (np_.poll()) requestUpdate();


  // Missing pictures, after the first frame is up.
  if (firstRenderDone_ && makeOneThumb()) {
    bool more = false;
    for (int i = 0; i < count_ && !more; ++i) more = thumbWanted_[i];
    if (!more) {
      // Covers made after the first frame are drawn over their grey tiles: after a full clean, keep it clean.
      if (coversCleanDue_) cleanNext_ = true;
      coversCleanDue_ = false;
      requestUpdate();
    }
  }
}

void CfHomeActivity::render(RenderLock&&) {
  // A Wi-Fi session's restart that comes back on a page (loop() opens it next): the panel still shows that page,
  // and Home is not drawn over it first.
  if (net::bootPagePending()) return;
  // Optional (CMD:WIPE ON): before a moved carousel is drawn, its area goes white with a fast refresh of its own,
  // so the old cover's black pixels are pushed to white before the new cover lands on them.
  if (wipeNext_.exchange(false) && carouselWipe() && firstRenderDone_) {
    const CarouselLayout l = carouselLayout(ui::homeScale());
    renderer.fillRect(0, l.top, ui::screenW(), l.h, false);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }
  renderer.clearScreen();
  hits_.clear();
  ringBoxes_.clear();
  ui::statusBar(renderer);
  {
    // A larger screen's Home has its text one size up (CfScale.h); the top bar and the now-playing bar keep theirs.
    const face::SizeUp bigger(ui::homeScale().fontStep);
    switch (SETTINGS.cfHomeTheme) {
      case CrossPointSettings::CF_HOME_TILES:
        renderTiles();
        break;
      case CrossPointSettings::CF_HOME_INDEX:
        renderIndex();
        break;
      default:
        renderCarousel();
        break;
    }
  }

  const bool keys = ui::focusShown();
  np_.draw(renderer, hits_, HitNowPlaying, HitPlayPause, HitClosePlayer, keys ? &ringBoxes_ : nullptr);
  if (keys) focus_.ring(renderer, hits_, &ringBoxes_);

  const bool clean = cleanNext_.exchange(false);
  // Back from a player (the wheel's rings and the cover ghost through a half refresh): one full refresh.
  if (g_fullCleanNext.exchange(false)) {
    renderer.displayBuffer(HalDisplay::FULL_REFRESH);
    firstRenderDone_ = true;
    coversCleanDue_ = true;
    return;
  }
  renderer.displayBuffer(clean || (cleanInitialRefresh_ && !firstRenderDone_) ? HalDisplay::HALF_REFRESH
                                                                     : HalDisplay::FAST_REFRESH);
  firstRenderDone_ = true;
}

void CfHomeActivity::renderCarousel() {
  // Carousel: far faces first, so the nearer ones overlap them; the centre slot last.
  CarouselLayout l = carouselLayout(ui::homeScale());
  int c, left[3], right[3];
  placements(c, left, right);
  for (int d = 2; d >= 0; --d) {
    if (left[d] >= 0) {
      const int i = left[d];
      drawSide(renderer, thumbs_[i], items_[i].kind == recent::Kind::Book, -1, d, l.top, l.h,
               d == 1 ? kGrey : kLight);
    }
    if (right[d] >= 0) {
      const int i = right[d];
      drawSide(renderer, thumbs_[i], items_[i].kind == recent::Kind::Book, 1, d, l.top, l.h, d == 1 ? kGrey : kLight);
    }
  }
  const int sx = l.slotX;
  const int midX = ui::screenW() / 2;
  if (left[0] >= 0) hits_.add(0, l.top, sx, l.h, HitLeft);
  if (right[0] >= 0) hits_.add(sx + l.h, l.top, ui::screenW() - sx - l.h, l.h, HitRight);

  const Face titleFace = face::homeTitle();
  const Face subFace = face::body();
  // The title and its line end clear of the rule at every text size: at Large they start a little higher, into the
  // carousel's 12 px of air.
  const int titleTop = std::max(l.top + l.h + 4, std::min(l.titleTop, l.ruleY - 4 - (lineBox(titleFace) - 2) -
                                                                          lineBox(subFace)));
  if (c >= 0) {
    renderer.fillRect(sx, l.top, l.h, l.h, false);
    drawCentre(renderer, thumbs_[c], items_[c], sx, l.top, l.h);
    hits_.add(sx, l.top, l.h, l.h, HitCentre);
    if (ui::focusShown()) {
      // The keys' ring hugs the cover as drawn, in the slot's air (clear of the side stacks).
      int bx = 0, by = 0, bw = 0, bh = 0;
      centreBox(thumbs_[c], items_[c], sx, l.top, l.h, bx, by, bw, bh);
      const int out = std::min(ui::kFocusOut, std::max(ui::kFocusLine, bx - sx));
      ringBoxes_.add(bx - out, by - out, bw + 2 * out, bh + 2 * out, HitCentre);
    }
    const int maxW = ui::screenW() - 2 * ui::kStatusSide;
    textCenter(renderer, titleFace, midX, baseline(titleFace, titleTop), items_[c].title, kInk, maxW);
    textCenter(renderer, subFace, midX, baseline(subFace, titleTop + lineBox(titleFace) - 2), items_[c].subtitle, kGrey,
               maxW);
  } else {
    // Nothing read or played yet.
    frame(renderer, sx, l.top, l.h, l.h, 2, kLight);
    const int maxW = ui::screenW() - 2 * ui::kStatusSide;
    textCenter(renderer, titleFace, midX, baseline(titleFace, titleTop), tr(STR_CF_NOTHING_YET), kInk, maxW);
    // The note a size down when it is wider than the screen at the larger text sizes; still wider (a longer
    // language), it wraps, up to three lines, and the rule and the words move down under it (6p).
    const char* note = tr(STR_CF_NOTHING_YET_NOTE);
    const Face nf = textWidth(renderer, subFace, note) > maxW ? face::smaller(subFace, 1) : subFace;
    const int noteTop = titleTop + lineBox(titleFace) - 2;
    if (textWidth(renderer, nf, note) <= maxW) {
      textCenter(renderer, nf, midX, baseline(subFace, noteTop), note, kGrey, maxW);
    } else {
      const auto lines = renderer.wrappedText(nf.id, note, maxW, 3, nf.style);
      int base = baseline(subFace, noteTop);
      for (const auto& line : lines) {
        textCenter(renderer, nf, midX, base, line.c_str(), kGrey, maxW);
        base += lineBox(nf);
      }
      const int noteBottom = noteTop + lineBox(subFace) + (static_cast<int>(lines.size()) - 1) * lineBox(nf);
      if (noteBottom + 4 > l.ruleY) l = carouselLayout(ui::homeScale(), noteBottom + 4 - l.ruleY);
    }
  }

  const int innerW = ui::screenW() - 2 * ui::kStatusSide;
  renderer.fillRect(ui::kStatusSide, l.ruleY, innerW, 2, true);

  const Face word = face::menuWord();
  const int rowH = l.rowH;
  for (int i = 0; i < static_cast<int>(Menu::Count); ++i) {
    const int top = l.menuTop + i * rowH;
    const int tw = ui::textFrom(renderer, word, ui::kStatusSide, baseline(word, top + (rowH - lineBox(word)) / 2),
                                menuLabel(i), menuLevel(renderer, i), innerW);
    hits_.add(ui::kStatusSide, top, innerW, rowH, HitMenu, i);
    // The keys' ring goes around the word, not the whole row.
    if (ui::focusShown()) {
      constexpr int kPadX = 10;
      const int w = std::min(tw, innerW) + 2 * kPadX;
      ringBoxes_.add(ui::mx(ui::kStatusSide - kPadX, w), top + 2, w, rowH - 4, HitMenu, i);
    }
  }
}

// --- Tiles: the Continue block, then the grid (CfTiles.h) --------------------------------------------------------

void CfHomeActivity::renderTiles() {
  // The Picco's measures, scaled on a larger screen (CfScale.h): at 540 x 960 a 118 x 168 cover and 118 px tiles
  // from y 233.
  const ui::Scale s = ui::homeScale();
  const int continueTop = s.px(40);
  const int coverW = s.px(98);
  const int coverH = s.px(140);
  const int gridTop = s.px(194);
  const int x = 32;
  const int textX = x + coverW + s.px(14);
  const int textW = ui::screenW() - 32 - textX;
  const Face lf = face::label();
  const Face tf = face::cardTitle();
  const Face sf = face::body();
  char label[96];
  upper(tr(STR_CF_TILE_CONTINUE), label, sizeof(label));
  if (count_ > 0) {
    const recent::Item& item = items_[0];
    drawFit(renderer, thumbs_[0], item, x, continueTop, coverW, coverH);
    int y = continueTop + s.px(6);
    ui::textStart(renderer, lf, textX, textW, baseline(lf, y), label);
    y += lineBox(lf) + s.px(4);
    y += paragraph(renderer, tf, textX, baseline(tf, y), textW, lineBox(tf), item.title, 2) * lineBox(tf) + s.px(2);
    ui::textStart(renderer, sf, textX, textW, baseline(sf, y), item.subtitle, kInk, textW);
    hits_.add(x, continueTop, ui::screenW() - 2 * x, coverH, HitRecent, 0);
    if (ui::focusShown()) {
      const int out = ui::kFocusOut;
      ringBoxes_.add(x - out, continueTop - out, ui::screenW() - 2 * x + 2 * out, coverH + 2 * out, HitRecent, 0);
    }
  } else {
    frame(renderer, x, continueTop, coverW, coverH, 2, kLight);
    ui::textStart(renderer, tf, textX, textW, baseline(tf, continueTop + s.px(30)), tr(STR_CF_NOTHING_YET), kInk,
                  textW);
    paragraph(renderer, sf, textX, baseline(sf, continueTop + s.px(30) + lineBox(tf) + s.px(4)), textW,
              lineBox(sf) + s.px(2), tr(STR_CF_NOTHING_YET_NOTE), 3);
  }
  const tiles::Layout& layout = tiles::layout();
  tiles::Placed placed[tiles::kMaxEntries];
  const int n = tiles::place(layout, gridTop, placed, tiles::kMaxEntries, ui::screenW() - 2 * tiles::kGridX,
                             s.px(tiles::kTileH), s.px(tiles::kGap));
  // The grid holds five rows only with nothing playing or when the last row clears the bar: a tile that would
  // run under the now-playing bar is not drawn.
  auto* c = static_cast<tiles::Content*>(heap_caps_malloc(sizeof(tiles::Content), MALLOC_CAP_SPIRAM));
  if (!c) return;
  for (int i = 0; i < n; ++i) {
    const tiles::Placed& p = placed[i];
    if (np_.shown() && p.y + p.h > ui::nowPlayingTop() - 4) continue;
    const tiles::Entry& e = layout.e[p.index];
    tiles::content(e, tilePage_[p.index], *c);
    tiles::draw(renderer, p, e, *c, tilePage_[p.index]);
    hits_.add(p.x, p.y, p.w, p.h, HitTile, p.index);
    // The keys' ring: round the tile and its border, whatever its size.
    if (ui::focusShown()) {
      ringBoxes_.add(p.x - ui::kFocusOut, p.y - ui::kFocusOut, p.w + 2 * ui::kFocusOut, p.h + 2 * ui::kFocusOut, HitTile,
                     p.index);
    }
  }
  free(c);
}

// --- Index (R2-Index-D.dc.html): no pictures ------------------------------------------------------------------------

namespace {
// The Index theme's rows measure their lines in their own face (CfRowWrap.h).
struct RowFace {
  const GfxRenderer* renderer;
  Face face;
};
int measureRow(const void* context, const char* text) {
  const auto* f = static_cast<const RowFace*>(context);
  return textWidth(*f->renderer, f->face, text);
}
}  // namespace

int CfHomeActivity::drawListRow(const int x, const int y, const int w, const char* tag, const char* name,
                                const char* tail) {
  const ui::Scale s = ui::homeScale();
  const int kRowH = s.px(38);
  const Face rf = face::bodyStrong();
  const Face kf = face::tag();
  renderer.fillRect(x, y, w, 1, true);
  char upperTag[96];
  upper(tag, upperTag, sizeof(upperTag));
  const int kw = ui::textTo(renderer, kf, x + w, baseline(kf, y + (kRowH - lineBox(kf)) / 2), upperTag);
  // 6q: the name wraps onto a second line rather than being cut (only one that needs a third ends in "..."); the
  // tail, an event's time, is never cut. The tag stays beside the first line.
  const int room = w - kw - s.px(12);
  const RowFace measure{&renderer, rf};
  auto* lines = static_cast<rowwrap::Lines*>(heap_caps_malloc(sizeof(rowwrap::Lines), MALLOC_CAP_SPIRAM));
  if (!lines) return kRowH;
  new (lines) rowwrap::Lines();
  rowwrap::layout(name, tail, room, measureRow, &measure, *lines);
  const int top = y + (kRowH - lineBox(rf)) / 2;
  for (int i = 0; i < lines->count; ++i) {
    ui::textFrom(renderer, rf, x, baseline(rf, top + i * lineBox(rf)), lines->line[i], kInk, room);
  }
  const int h = kRowH + std::max(0, lines->count - 1) * lineBox(rf);
  free(lines);
  return h;
}

// The Index theme's "upcoming" row: the next calendar event within a week, when there is one. Returns y below it.
int CfHomeActivity::drawUpcomingRow(const int x, int y, const int w) {
  auto* ev = static_cast<calendar::Event*>(heap_caps_malloc(sizeof(calendar::Event), MALLOC_CAP_SPIRAM));
  if (!ev) return y;
  new (ev) calendar::Event();
  if (calendar::next(*ev)) {
    static const StrId kDays[7] = {StrId::STR_CAL_DAY_1, StrId::STR_CAL_DAY_2, StrId::STR_CAL_DAY_3,
                                   StrId::STR_CAL_DAY_4, StrId::STR_CAL_DAY_5, StrId::STR_CAL_DAY_6,
                                   StrId::STR_CAL_DAY_7};
    // "Dentist · Wed 3:15 pm"; today's without its day ("Meeting with John · 11:30 am"), an all-day one with its
    // day alone ("Market day · Sat", "· Today").
    calendar::DateTime now;
    const bool today = calendar::today(now) && now.year == ev->start.year && now.month == ev->start.month &&
                       now.day == ev->start.day;
    const char* day = today ? tr(STR_CAL_TODAY) : I18N.get(kDays[ev->start.weekday % 7]);
    char when[48];
    if (ev->allDay) {
      snprintf(when, sizeof(when), " \xC2\xB7 %s", day);
    } else {
      char clock[16];
      calendar::store::formatTime(ev->start.hour, ev->start.minute, clock, sizeof(clock));
      if (today) {
        snprintf(when, sizeof(when), " \xC2\xB7 %s", clock);
      } else {
        snprintf(when, sizeof(when), " \xC2\xB7 %s %s", day, clock);
      }
    }
    const int h = drawListRow(x, y, w, tr(STR_CF_TAG_UPCOMING), ev->title, when);
    hits_.add(x, y, w, h, HitCalendar);
    y += h;
  }
  ev->~Event();
  free(ev);
  return y;
}

void CfHomeActivity::renderIndex() {
  const int x = ui::kStatusSide;
  const int w = ui::screenW() - 2 * x;
  const Face lf = face::smallLabel();
  const Face sf = face::body();
  // The Picco's measures, scaled on a larger screen (CfScale.h).
  const ui::Scale s = ui::homeScale();

  // The masthead, 67 px high from 48: the day number, the weekday over the month, and at the right the weather. The
  // day number's face has no larger size, so on a larger screen the masthead keeps its 67 px from the scaled top.
  const int kMastTop = s.px(48);
  const int kMastBottom = kMastTop + 67;
  {
    struct tm now {};
    if (halClock.isAvailable() && halClock.localTime(now)) {
      const Face nf = face::dayNumber();
      const Face wf = face::spacedStrong();
      const Face mf = face::spaced();
      char day[4];
      char name[96];
      snprintf(day, sizeof(day), "%d", now.tm_mday);
      // The digits stand on the masthead's bottom line (their line box is 0.8 em, so they have no room under them).
      const int dw = ui::textFrom(renderer, nf, x - 3, kMastBottom - 3, day);
      const int tx = x - 3 + dw + s.px(12);
      snprintf(name, sizeof(name), "%s", cf::dates::dayFull(now.tm_wday));
      upper(name, name, sizeof(name));
      const int monthTop = kMastBottom - 1 - lineBox(mf);
      ui::textFrom(renderer, wf, tx, baseline(wf, monthTop - lineBox(wf)), name);
      snprintf(name, sizeof(name), "%s", cf::dates::monthFull(now.tm_mon));
      upper(name, name, sizeof(name));
      const int mw = ui::textFrom(renderer, mf, tx, baseline(mf, monthTop), name);
      // The date opens the calendar once calendars are set up.
      const int dateW = tx - x + std::max(mw, s.px(150));
      if (calendar::configured()) hits_.add(ui::mx(x, dateW), kMastTop, dateW, kMastBottom - kMastTop, HitCalendar);
    }
    // The weather: only with a city set and a forecast fetched. A tap opens the weather page.
    auto* wthr = static_cast<cosmos::Weather*>(heap_caps_malloc(sizeof(cosmos::Weather), MALLOC_CAP_SPIRAM));
    if (wthr) {
      new (wthr) cosmos::Weather();
      if (cosmos::weather(*wthr)) {
        cosmos::Sun sun;
        cosmos::sun(sun);
        const Face tf = face::cardTitle();
        const Face cf = face::tiny();
        const int kSymbol = s.px(30);
        char t[12];
        char line[64];
        snprintf(t, sizeof(t), "%d\xC2\xB0", wthr->temperature);
        snprintf(line, sizeof(line), "%s \xC2\xB7 %d\xC2\xB0 / %d\xC2\xB0", wthr->words, wthr->high, wthr->low);
        const int lineTop = kMastBottom - lineBox(cf);
        const int rowTop = lineTop - std::max(kSymbol, lineBox(tf));
        const int lw = ui::textTo(renderer, cf, x + w, baseline(cf, lineTop), line, kInk, s.px(200));
        const int tw = ui::textTo(renderer, tf, x + w, baseline(tf, rowTop + (kSymbol - lineBox(tf)) / 2), t);
        glyph::weather(renderer, wthr->condition, wx::nightThen(*wthr, sun),
                       ui::mx(x + w - tw - s.px(6) - kSymbol, kSymbol), rowTop, kSymbol);
        const int hw = std::max(lw, tw + s.px(6) + kSymbol);
        hits_.add(ui::mx(x + w - hw, hw), rowTop, hw, kMastBottom - rowTop, HitWeather);
      }
      wthr->~Weather();
      free(wthr);
    }
  }

  // One heavy rule; CONTINUE: the title, its line, and how far it is read when that is known.
  int y = kMastBottom + s.px(18);
  renderer.fillRect(x, y, w, 2, true);
  y += 2;
  const Face tf = face::homeTitle();
  char label[96];
  upper(tr(STR_CF_TILE_CONTINUE), label, sizeof(label));
  if (count_ > 0) {
    const int top = y;
    y += s.px(14);
    ui::textFrom(renderer, face::tag(), x, baseline(lf, y), label);
    y += lineBox(lf) + s.px(4);
    const int titleStep = (tf.cssPx * 115 + 50) / 100;
    y += paragraph(renderer, tf, x, baseline(tf, y + (titleStep - lineBox(tf)) / 2), w, titleStep, items_[0].title, 2) *
         titleStep;
    y += s.px(2);
    ui::textFrom(renderer, sf, x, baseline(sf, y), items_[0].subtitle, kInk, w);
    y += lineBox(sf);
    if (continuePercent_ >= 0) {
      y += s.px(10);
      renderer.fillRect(x, y, std::max(3, w * std::min(100, continuePercent_) / 100), 3, true);
      y += 3;
    }
    y += s.px(12);
    hits_.add(x, top, w, y - top, HitRecent, 0);
    // The next two recent items, a row each (two lines where a title needs them), with what they are at the right.
    y = drawUpcomingRow(x, y, w);
    for (int i = 1; i < count_ && i < 3; ++i) {
      const char* kind = items_[i].kind == recent::Kind::Book        ? tr(STR_CF_TAG_BOOK)
                         : items_[i].kind == recent::Kind::Audiobook ? tr(STR_CF_TAG_AUDIOBOOK)
                         : items_[i].kind == recent::Kind::Episode   ? tr(STR_CF_TAG_PODCAST)
                                                                     : tr(STR_APP_MUSIC);
      // An album with its artist ("Pilgrim · Enya"); the others by their title alone.
      char row[200];
      if (items_[i].kind == recent::Kind::Album && items_[i].subtitle[0]) {
        snprintf(row, sizeof(row), "%s \xC2\xB7 %s", items_[i].title, items_[i].subtitle);
      } else {
        snprintf(row, sizeof(row), "%s", items_[i].title);
      }
      const int h = drawListRow(x, y, w, kind, row, "");
      hits_.add(x, y, w, h, HitRecent, i);
      y += h;
    }
  } else {
    y += s.px(14);
    ui::textFrom(renderer, tf, x, baseline(tf, y), tr(STR_CF_NOTHING_YET), kInk, w);
    y += lineBox(tf) + s.px(2);
    // Two lines rather than cut at the larger text sizes.
    y += std::max(1, wrapText(renderer, sf, ui::mx(x, w), baseline(sf, y), w, lineBox(sf), tr(STR_CF_NOTHING_YET_NOTE),
                              2, kInk, true)) *
         lineBox(sf);
    y += s.px(12);
    y = drawUpcomingRow(x, y, w);
  }

  // One heavy rule; the numbered table: the sections, and the shortcuts when there are any.
  y += s.px(26);
  renderer.fillRect(x, y, w, 2, true);
  y += 2 + s.px(6);
  const int kColGap = s.px(28);
  const int kNumberW = s.px(36);
  const int colW = (w - kColGap) / 2;
  const Face nf = face::smallLabel();
  const Face mf = face::rowLabel();
  const index::Shortcuts& shortcuts = index::shortcuts();
  const index::Table table = index::table(shortcuts.count);
  // 46 px rows (55 at 540 x 960), closer where the now-playing bar leaves less room.
  const int rows = std::max<int>(table.nLeft, table.nRight);
  const int bottom = np_.shown() ? ui::nowPlayingTop() - 4 : ui::screenH() - s.px(8);
  const int rowH = std::max(lineBox(mf) + 6, std::min(s.px(46), (bottom - y) / std::max(1, rows)));
  for (int col = 0; col < 2; ++col) {
    const index::Cell* cells = col == 0 ? table.left : table.right;
    const int n = col == 0 ? table.nLeft : table.nRight;
    const int cx = x + col * (colW + kColGap);
    for (int i = 0; i < n; ++i) {
      const index::Cell& cell = cells[i];
      const int top = y + i * rowH;
      if (top + rowH > bottom + 4) break;
      const int base = baseline(mf, top + (rowH - lineBox(mf)) / 2);
      char number[4];
      snprintf(number, sizeof(number), "%02d", cell.number);
      ui::textFrom(renderer, nf, cx, base, number);
      const char* name = cell.shortcut ? index::targetName(shortcuts.id[cell.index]) : menuLabel(cell.index);
      // A name too long for its column at this text size (Russian at Large) steps down a size instead of being cut;
      // only one that fits at none is shortened.
      const Face steps[3] = {mf, face::bodyMedium(), face::tiny()};
      int k = 0;
      while (k < 2 && textWidth(renderer, steps[k], name) > colW - kNumberW) ++k;
      const int nameBase = k == 0 ? base : baseline(steps[k], top + (rowH - lineBox(steps[k])) / 2);
      ui::textFrom(renderer, steps[k], cx + kNumberW, nameBase, name, kInk, colW - kNumberW);
      hits_.add(ui::mx(cx, colW), top, colW, rowH, cell.shortcut ? HitShortcut : HitMenu, cell.index);
      if (ui::focusShown()) {
        // The keys' ring: the cell's band, a little wider (the rule above the table stays clear).
        constexpr int kPad = 8;
        ringBoxes_.add(ui::mx(cx - kPad, colW + 2 * kPad), top, colW + 2 * kPad, rowH,
                       cell.shortcut ? HitShortcut : HitMenu, cell.index);
      }
    }
  }
}

void CfHomeActivity::resumeItem(const int index) {
  if (index < 0 || index >= count_) return;
  {
    RenderLock lock(*this);
    centre_ = index;
  }
  resumeCentre();
}

void CfHomeActivity::openWeather(const bool update) {
  net::pageFromApps(false);
  auto page = makeUniqueNoThrow<CfWeatherActivity>(renderer, mappedInput);
  if (!page) return;
  if (update) page->updateOnOpen();
  startActivityForResult(std::move(page), [this](const ActivityResult&) {
    // An Update there may have brought new data.
    cosmosVersion_ = cosmos::version();
    np_.read();
    cleanNext_ = true;
    requestUpdate();
  });
}

void CfHomeActivity::openCalendar(const int startDay, const bool update) {
  net::pageFromApps(false);
  auto page = calendar::makeCalendarPage(renderer, mappedInput, nullptr, startDay, update);
  if (!page) return;
  startActivityForResult(std::move(page), [this](const ActivityResult&) {
    calendarVersion_ = calendar::version();
    np_.read();
    cleanNext_ = true;
    requestUpdate();
  });
}

void CfHomeActivity::openTransit(const bool update) {
  net::pageFromApps(false);
  auto page = cosmos::makeTransitPage(renderer, mappedInput, tr(STR_CF_HOME), update);
  if (!page) return;
  startActivityForResult(std::move(page), [this](const ActivityResult&) {
    cosmosVersion_ = cosmos::version();
    np_.read();
    cleanNext_ = true;
    requestUpdate();
  });
}

void CfHomeActivity::openHoroscope(const bool update) {
  net::pageFromApps(false);
  auto page = makeUniqueNoThrow<CfHoroscopeActivity>(renderer, mappedInput);
  if (!page) return;
  if (update) page->updateOnOpen();
  startActivityForResult(std::move(page), [this](const ActivityResult&) {
    np_.read();
    cleanNext_ = true;
    requestUpdate();
  });
}

void CfHomeActivity::openShortcut(const int index) {
  const index::Shortcuts& s = index::shortcuts();
  if (index < 0 || index >= s.count) return;
  const char* id = s.id[index];
  if (strcmp(id, index::kWeather) == 0) {
    openWeather();
  } else if (strcmp(id, index::kHoroscope) == 0) {
    openHoroscope();
  } else if (strcmp(id, index::kCalendar) == 0) {
    openCalendar();
  } else if (apps::findApp(id)) {
    apps::audio_apps::openOver(*this, id);
  }
}

void CfHomeActivity::tapTile(const int index) {
  const tiles::Layout& layout = tiles::layout();
  if (index < 0 || index >= layout.count) return;
  const tiles::Kind kind = layout.e[index].kind;
  if (tiles::isSection(kind)) {
    openMenu(static_cast<Menu>(static_cast<int>(kind) - 1));
    return;
  }
  if (tiles::tapWidget(kind)) {
    requestUpdate();
    return;
  }
  switch (kind) {
    case tiles::Kind::LeAudio:
      activityManager.goToSettings(SettingsSection::Audio);
      break;
    case tiles::Kind::NewEpisodes: {
      // To the show of the episode the tile is showing.
      char folder[64];
      if (tiles::podcastShowAt(tilePage_[index], folder, sizeof(folder))) apps::audio_apps::requestPodcastsShow(folder);
      openMenu(Menu::Podcasts);
      break;
    }
    case tiles::Kind::Weather:
      // The weather page; its Update button fetches (a tap on the tile no longer does).
      openWeather();
      break;
    case tiles::Kind::Sign:
      if (!cosmos::configured(cosmos::Kind::Reading)) {
        // Not set up: to the horoscope's set-up (the key and the birth details), with Home as the way back.
        if (auto page = makeUniqueNoThrow<cosmos::CosmosSettingsActivity>(renderer, mappedInput, 1, tr(STR_CF_HOME), true)) {
          startActivityForResult(std::move(page), [this](const ActivityResult&) {
            cleanNext_ = true;
            requestUpdate();
          });
        }
        break;
      }
      openHoroscope();
      break;
    case tiles::Kind::DateTime:
      if (calendar::configured()) openCalendar();
      break;
    case tiles::Kind::Stop1:
    case tiles::Kind::Stop2: {
      if (!tiles::stopTileSetUp(kind)) {
        // Not set up: to the Transit set-up (Home widgets > Transit), with Home as the way back.
        if (auto page = cosmos::makeTransitSetupPage(renderer, mappedInput, tr(STR_CF_HOME))) {
          startActivityForResult(std::move(page), [this](const ActivityResult&) {
            cleanNext_ = true;
            requestUpdate();
          });
        }
        break;
      }
      // A tap fetches now (the arrivals, and whatever else is set up).
      fetchWidgets();
      break;
    }
    case tiles::Kind::Todo:
      if (apps::findApp("todo")) apps::audio_apps::openOver(*this, "todo");
      break;
    case tiles::Kind::Calendar: {
      int day = 0;
      switch (tiles::calendarTap(layout.e[index], tilePage_[index], day)) {
        case tiles::CalendarTap::SetUp:
          // "Set up ›": Settings > Calendars.
          if (auto page = calendar::makeSettingsPage(renderer, mappedInput, tr(STR_CF_HOME))) {
            startActivityForResult(std::move(page), [this](const ActivityResult&) {
              calendarVersion_ = calendar::version();
              cleanNext_ = true;
              requestUpdate();
            });
          }
          break;
        case tiles::CalendarTap::Fetch:
          // "Tap to load", "Tap to retry": the only taps on the tile that fetch.
          fetchCalendars(index);
          break;
        case tiles::CalendarTap::Open:
          openCalendar(day);
          break;
      }
      break;
    }
    default:
      break;
  }
}

// The widget fetch, as a Wi-Fi session: it runs at once even over music, and ends with a quiet restart back to Home.
// The tiles say "Updating" meanwhile.
void CfHomeActivity::fetchWidgets() {
  tiles::setUpdating(true);
  requestUpdateAndWait();
  const cosmos::RefreshResult result = cosmos::refresh();
  tiles::setUpdating(false);
  LOG_INF("CFHOME", "widgets refresh: %s", cosmos::resultText(result));
  (void)net::takeLeave();  // 7b2: Back or Home on Home ended it; Home stays
  cleanNext_ = true;
  requestUpdate();
}

// The calendars, for the Calendar tile at `tileIndex` (its first page afterwards). The tiles say "Updating" meanwhile.
void CfHomeActivity::fetchCalendars(const int tileIndex) {
  tiles::setUpdating(true);
  requestUpdateAndWait();
#ifdef SIMULATOR
  // No Wi-Fi there: straight to the calendars (they are read from the sample card).
  calendar::fetchAll();
#else
  // The widget fetch takes the calendars along in its one Wi-Fi session, and ends with a quiet restart back to Home.
  const cosmos::RefreshResult result = cosmos::refresh();
  LOG_INF("CFHOME", "calendar tile refresh: %s", cosmos::resultText(result));
  (void)net::takeLeave();  // 7b2: Back or Home on Home ended it; Home stays
#endif
  tiles::setUpdating(false);
  calendarVersion_ = calendar::version();
  if (tileIndex >= 0 && tileIndex < static_cast<int>(sizeof(tilePage_))) tilePage_[tileIndex] = 0;
  cleanNext_ = true;
  requestUpdate();
}

void CfHomeActivity::tapHit(const ui::Hit& hit) {
  switch (hit.id) {
    case HitCentre:
      resumeCentre();
      return;
    case HitLeft:
      move(-1);
      return;
    case HitRight:
      move(1);
      return;
    case HitMenu:
      openMenu(static_cast<Menu>(hit.value));
      return;
    case HitPlayPause:
      np_.tapButton();
      requestUpdate();
      return;
    case HitClosePlayer:
      np_.tapClose();
      cleanNext_ = true;  // the bar leaves a ghost where it was
      requestUpdate();
      return;
    case HitNowPlaying:
      NowPlayingBar::tapText();
      return;
    case HitTile:
      tapTile(hit.value);
      return;
    case HitRecent:
      resumeItem(hit.value);
      return;
    case HitWeather:
      openWeather();
      return;
    case HitShortcut:
      openShortcut(hit.value);
      return;
    case HitCalendar:
      openCalendar();
      return;
    default:
      return;
  }
}

// --- 8a: the keys (a reader without a touchscreen) ------------------------------------------------------------------

bool CfHomeActivity::skipTarget(const ui::Hit& hit, const void*) {
  // The carousel's side stacks: Left and Right turn the carousel.
  return hit.id == HitLeft || hit.id == HitRight;
}

// The walk's order on Tiles and Index (CfFocus.h walkStep(); within a rank, top to bottom, then from the start edge).
int CfHomeActivity::walkRank(const ui::Hit& hit, const void*) {
  constexpr int kBar = 3000;
  const bool bar = hit.id == HitNowPlaying || hit.id == HitPlayPause || hit.id == HitClosePlayer;
  if (bar) return kBar;
  if (SETTINGS.cfHomeTheme == CrossPointSettings::CF_HOME_TILES) {
    // The Continue block first, then the tiles.
    return hit.id == HitRecent ? 0 : 1;
  }
  // Index: the table's cells by their printed number ("01" is 1), after everything over the table.
  if (hit.id == HitShortcut || hit.id == HitMenu) {
    const index::Table table = index::table(index::shortcuts().count);
    const bool shortcut = hit.id == HitShortcut;
    for (int col = 0; col < 2; ++col) {
      const index::Cell* cells = col == 0 ? table.left : table.right;
      const int n = col == 0 ? table.nLeft : table.nRight;
      for (int i = 0; i < n; ++i) {
        if (cells[i].shortcut == shortcut && cells[i].index == hit.value) return 1000 + cells[i].number;
      }
    }
    return 1999;
  }
  return 0;
}

bool CfHomeActivity::homeKeys() {
  const uint8_t theme = SETTINGS.cfHomeTheme;
  const bool carousel = theme == CrossPointSettings::CF_HOME_FADE || theme == CrossPointSettings::CF_HOME_SOLID;
  // Tiles: Confirm held refreshes the focused tile; its release is then no tap (wasLongPressed() takes it). Held on
  // anything else (the Continue block, the now-playing bar): what a short Confirm there does, rather than nothing.
  if (theme == CrossPointSettings::CF_HOME_TILES &&
      mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, kTileRefreshMs)) {
    ui::Hit hit{};
    bool onTile = false;
    bool onOther = false;
    {
      RenderLock lock(*this);
      onTile = focus_.focus().current(hit) && hit.id == HitTile;
      if (!onTile) {
        const int i = focus_.focus().find(hits_, skipTarget, this);
        if (i >= 0) {
          hit = hits_.at(i);
          onOther = true;
        }
      }
    }
    if (onTile) {
      refreshTile(hit.value);
    } else if (onOther) {
      tapHit(hit);
    }
    return true;
  }
  if (!carousel) {
    // Tiles and Index: Up/Down walk the outline block to block; Left/Right turn the outlined tile's pages.
    using Key = ui::FocusKey::Kind;
    const ui::FocusKey key = walkKeys_.poll(mappedInput, millis());
    if (key.kind == Key::None) return false;
    if (key.kind == Key::Back) return true;  // Home is where Back ends
    ui::Hit at{};
    bool onBar = false;
    {
      RenderLock lock(*this);
      const int i = focus_.focus().find(hits_, skipTarget, this);
      if (i < 0) {
        // Nothing outlined yet: the first block is the move.
        if (focus_.focus().settle(hits_, skipTarget, this) >= 0) requestUpdate();
        return true;
      }
      at = hits_.at(i);
      onBar = at.id == HitNowPlaying || at.id == HitPlayPause || at.id == HitClosePlayer;
      if (key.kind == Key::Up || key.kind == Key::Down) {
        const int to = ui::walkStep(hits_, i, key.kind == Key::Down ? 1 : -1, !key.repeat, rtl(), walkRank, this,
                                    skipTarget, this);
        if (to < 0 || to == i) return true;
        focus_.focus().focusOn(hits_.at(to).id, hits_.at(to).value);
        requestUpdate();
        return true;
      }
      if ((key.kind == Key::Left || key.kind == Key::Right) && onBar) {
        // The now-playing bar: Left/Right move along it, as before.
        if (focus_.focus().move(hits_, key.kind == Key::Right ? ui::FocusDir::Right : ui::FocusDir::Left, false,
                                skipTarget, this) >= 0) {
          requestUpdate();
        }
        return true;
      }
    }
    switch (key.kind) {
      case Key::Left:
      case Key::Right:
        // The outlined tile's pages, in place and round (Right the next, as a swipe to the left; not mirrored, as the
        // swipe is not). A block of one page: nothing.
        if (at.id == HitTile) turnTilePage(at.value, key.kind == Key::Right ? 1 : -1);
        return true;
      case Key::Confirm:
        tapHit(at);
        return true;
      default:
        return true;
    }
  }
  // Fade and Solid: Left and Right turn the carousel, except in the now-playing bar, where they move along it.
  bool onBar = false;
  {
    RenderLock lock(*this);
    ui::Hit hit{};
    onBar = focus_.focus().current(hit) &&
            (hit.id == HitNowPlaying || hit.id == HitPlayPause || hit.id == HitClosePlayer);
  }
  const ui::FocusPass p = focus_.pass(mappedInput, hits_, !carousel || onBar);
  switch (p.kind) {
    case ui::FocusPass::Kind::Moved:
      requestUpdate();
      return true;
    case ui::FocusPass::Kind::Side:
      // The carousel is not mirrored right to left: Right brings in the right stack, as a tap on it does.
      if (carousel && !onBar) move(p.right ? 1 : -1);
      return true;
    case ui::FocusPass::Kind::Tap:
      tapHit(p.hit);
      return true;
    case ui::FocusPass::Kind::Back:
      return true;  // Home is where Back ends
    case ui::FocusPass::Kind::None:
      break;
  }
  return false;
}

// Confirm held on a Tiles tile: a widget whose data comes over Wi-Fi fetches it now (the calendars for the Calendar
// tile), as its own Update or "Tap to load" would; any other tile is drawn again on a clean refresh.
void CfHomeActivity::refreshTile(const int index) {
  const tiles::Layout& layout = tiles::layout();
  if (index < 0 || index >= layout.count) return;
  const tiles::Kind kind = layout.e[index].kind;
  if (kind == tiles::Kind::Calendar) {
    fetchCalendars(index);
  } else if (tiles::needsWifi(kind)) {
    fetchWidgets();
  } else {
    cleanNext_ = true;
    requestUpdate();
  }
}

// A sideways stroke that began on a widget tile with more than one page turns its page: to the left the next one,
// to the right the one before.
bool CfHomeActivity::swipeTile(const int x, const int y, const int delta) {
  ui::Hit hit{};
  {
    RenderLock lock(*this);
    const ui::Hit* h = hits_.find(x, y);
    if (!h || h->id != HitTile) return false;
    hit = *h;
  }
  return turnTilePage(hit.value, delta);
}

bool CfHomeActivity::turnTilePage(const int index, const int delta) {
  const tiles::Layout& layout = tiles::layout();
  if (index < 0 || index >= layout.count || !tiles::isWidget(layout.e[index].kind)) return false;
  auto* c = static_cast<tiles::Content*>(heap_caps_malloc(sizeof(tiles::Content), MALLOC_CAP_SPIRAM));
  if (!c) return false;
  tiles::content(layout.e[index], 0, *c);
  const int pages = c->pages;
  free(c);
  if (pages <= 1) return false;
  {
    RenderLock lock(*this);
    tilePage_[index] = static_cast<uint8_t>((tilePage_[index] % pages + pages + delta) % pages);
  }
  if (++movesSinceClean_ >= 5) {
    movesSinceClean_ = 0;
    cleanNext_ = true;
  }
  requestUpdate();
  return true;
}

void setCarouselWipe(const bool on) { g_carouselWipe = on; }
void fullCleanOnNextHome() { g_fullCleanNext = true; }
void setMenuFade(const MenuFade fade) { g_menuFade = fade; }

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
