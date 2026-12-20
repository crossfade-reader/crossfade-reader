#include "TransitSetupActivity.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <new>
#include <string>
#include <vector>

#include "CosmosData.h"
#include "CosmosStore.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "TransitPages.h"
#include "crossfade/ui/CfGlyphs.h"
#include "util/ButtonNavigator.h"

namespace cf::cosmos {

namespace tr_ = ::cosmos::transit;

namespace {

constexpr int kMaxRows = 12;        // station rows a screen can show
constexpr int kMaxLines = 24;       // lines at one station (Times Sq-42 St has 12)
constexpr int kMaxDirections = 8;   // directions of one line at one station
constexpr int kQueryMax = 24;
constexpr int kNearbyRows = 8;
constexpr float kNearbyKm = 60.0f;  // a "nearby" list is only shown when its nearest station is this close
constexpr int kMarkH = 22;

const char* const kLetters[3] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
const char* const kDigits = "1234567890";

// A key of the search keyboard: a character, or one of the named keys.
enum : char { KeyNone = 0, KeyShift = 1, KeyDelete = 2, KeyDigits = 3, KeyDone = 4 };

struct KeyBox {
  int x, y, w, h;
  char key;
};

// The keyboard's keys for a screen `width` wide with its top at `top`: three rows of letters (the first shows
// digits in the 123 layer), then 123, the space bar and Done. Returns the count.
int layoutKeys(const int width, const int top, const bool digits, KeyBox* out) {
  constexpr int kGap = 5;
  constexpr int kPad = 6;
  constexpr int kKeyH = 48;
  constexpr int kRowGap = 6;
  const int keyW = (width - 2 * kPad - 9 * kGap) / 10;
  int n = 0;
  int y = top + 2 + 8;
  for (int row = 0; row < 3; ++row) {
    const char* letters = row == 0 && digits ? kDigits : kLetters[row];
    const int count = static_cast<int>(strlen(letters));
    const int wide = row == 2 ? (width - 2 * kPad - count * keyW - (count + 1) * kGap) / 2 : 0;
    const int rowW = count * keyW + (count - 1) * kGap + (row == 2 ? 2 * (wide + kGap) : 0);
    int x = (width - rowW) / 2;
    if (row == 2) {
      out[n++] = {x, y, wide, kKeyH, KeyShift};
      x += wide + kGap;
    }
    for (int i = 0; i < count; ++i) {
      out[n++] = {x, y, keyW, kKeyH, letters[i]};
      x += keyW + kGap;
    }
    if (row == 2) out[n++] = {x, y, wide, kKeyH, KeyDelete};
    y += kKeyH + kRowGap;
  }
  const int rowW = 10 * keyW + 9 * kGap;
  const int left = (width - rowW) / 2;
  const int digitsW = keyW * 2 - 4;
  const int doneW = keyW * 2 + 16;
  out[n++] = {left, y, digitsW, kKeyH, KeyDigits};
  out[n++] = {left + digitsW + kGap, y, rowW - digitsW - doneW - 2 * kGap, kKeyH, ' '};
  out[n++] = {left + rowW - doneW, y, doneW, kKeyH, KeyDone};
  return n;
}
constexpr int kKeyboardH = 2 + 8 + 4 * 48 + 3 * 6 + 10;
constexpr int kMaxKeys = 40;

int readList(void* context, const uint32_t offset, char* out, const int cap) {
  auto* file = static_cast<HalFile*>(context);
  if (!file->seek(offset)) return -1;
  return file->read(out, static_cast<size_t>(cap));
}

void copy(char* out, const size_t cap, const char* text) { snprintf(out, cap, "%s", text ? text : ""); }

}  // namespace

// What the screens list, in PSRAM (about 9 KB).
struct TransitSetupActivity::Work {
  Settings settings;
  int slot = 0;
  // Systems.
  setup::SystemItem items[setup::kMaxSystemItems];
  int itemCount = 0;
  int systemPages = 0;
  char nearLabel[48] = {};
  // Stations.
  const tr_::SystemInfo* system = nullptr;
  List list = List::None;
  char query[kQueryMax + 1] = {};  // as typed
  bool keyboard = false;
  bool shift = false;
  bool digits = false;
  bool nearby = false;
  tr_::StationRow rows[kMaxRows];
  int rowCount = 0;
  int total = 0;  // stations matching the query
  int perPage = kNearbyRows;
  // The station, line and direction being chosen.
  uint32_t stationAt = 0;
  tr_::StationInfo station;
  tr_::LineInfo lines[kMaxLines];
  int lineCount = 0;
  int line = 0;
  bool lineSkipped = false;
  tr_::DirectionInfo directions[kMaxDirections];
  int directionCount = 0;
};

std::unique_ptr<Activity> makeTransitSetupPage(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                               const char* backLabel) {
  return std::unique_ptr<Activity>(new (std::nothrow) TransitSetupActivity(
      renderer, mappedInput, backLabel ? backLabel : tr(STR_COSMOS_SETTINGS_TITLE)));
}

TransitSetupActivity::TransitSetupActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                           const char* backLabel)
    : Activity("TransitSetup", renderer, mappedInput), backLabel_(backLabel) {}

TransitSetupActivity::~TransitSetupActivity() {
  if (w_) {
    w_->~Work();
    free(w_);
  }
}

void TransitSetupActivity::onEnter() {
  Activity::onEnter();
  load();
  if (!w_) {
    void* memory = heap_caps_malloc(sizeof(Work), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!memory) memory = malloc(sizeof(Work));
    if (memory) w_ = new (memory) Work();
  }
  if (!w_) {
    LOG_ERR("TRANSIT", "No memory for the set-up screens");
    finish();
    return;
  }
  {
    RenderLock lock(*this);
    w_->settings = store::settings();
    screen_ = Screen::Slots;
    page_ = 0;
  }
  requestUpdate();
}

void TransitSetupActivity::onExit() {
  closeList();
  Activity::onExit();
}

void TransitSetupActivity::closeList() {
  // Closing a file that was never opened stops the device (HalFile::close asserts); the simulator lets it pass.
  if (file_) file_.close();
  if (w_) w_->list = List::None;
}

tr_::ByteSource TransitSetupActivity::source() {
  tr_::ByteSource s;
  s.context = &file_;
  s.read = &readList;
  return s;
}

// --- Measures ---------------------------------------------------------------------------------------------------

int TransitSetupActivity::rowHeight() const { return std::max(52, lineBox(face::rowTitle()) + 20); }

int TransitSetupActivity::tallRowHeight() const {
  return std::max(72, lineBox(face::rowTitle()) + 2 + lineBox(face::note()) + 24);
}

int TransitSetupActivity::keyboardTop() const { return renderer.getScreenHeight() - kKeyboardH; }

// The rows of height rowH between top and the footer's rule.
int TransitSetupActivity::rowsPerPage(const int top, const int rowH) const {
  return std::max(1, (ui::footerTop() - top) / rowH);
}

int TransitSetupActivity::pageCount() const {
  if (!w_) return 1;
  int rows = 0;
  int per = 1;
  switch (screen_) {
    case Screen::Systems:
      return std::max(1, w_->systemPages);
    case Screen::Stations:
      if (w_->keyboard || w_->nearby || w_->list != List::Ready) return 1;
      rows = w_->total;
      per = w_->perPage;
      break;
    case Screen::Lines:
      rows = w_->lineCount;
      per = rowsPerPage(listTop_, std::max(64, rowHeight()));
      break;
    case Screen::Directions:
      rows = w_->directionCount;
      per = rowsPerPage(listTop_, tallRowHeight());
      break;
    default:
      return 1;
  }
  return std::max(1, (rows + per - 1) / per);
}

// --- Steps ------------------------------------------------------------------------------------------------------

void TransitSetupActivity::openSystems(const int slot) {
  RenderLock lock(*this);
  w_->slot = slot;
  float latitude = 0;
  float longitude = 0;
  const bool hasPlace = store::placePosition(latitude, longitude);
  char place[32];
  store::placeNameFor(w_->settings.location, place, sizeof(place));
  snprintf(w_->nearLabel, sizeof(w_->nearLabel), tr(STR_TRANSIT_NEAR_FORMAT), place[0] ? place : w_->settings.location);
  // The header's height is the same on every screen: the rows share what is left above the footer.
  const int top = ui::kBackTop + ui::kBackH + lineBox(face::pageTitle());
  const int labelH = 18 + lineBox(face::label()) + 4;
  w_->itemCount = setup::planSystems(hasPlace, latitude, longitude, ui::footerTop() - top, rowHeight(), labelH,
                                     w_->items, setup::kMaxSystemItems, w_->systemPages);
  screen_ = Screen::Systems;
  page_ = 0;
}

void TransitSetupActivity::openSystem(const tr_::SystemInfo& info) {
  closeList();
  char path[64];
  List list = List::Missing;
  if (tr_::stationListPath(info, path, sizeof(path)) && Storage.exists(path)) {
    list = List::Unreadable;
    tr_::ListHeader header;
    if (Storage.openFileForRead("TRANSIT", path, file_) && tr_::readListHeader(source(), header) &&
        strcmp(header.key, info.key) == 0) {
      list = List::Ready;
      LOG_INF("TRANSIT", "%s: station list of %s, %u stations", info.key, header.built,
              static_cast<unsigned>(header.stations));
    } else {
      LOG_ERR("TRANSIT", "%s is not a station list for %s", path, info.key);
      if (file_) file_.close();
    }
  } else {
    LOG_INF("TRANSIT", "%s: no station list on the card (%s)", info.key, path);
  }
  {
    RenderLock lock(*this);
    w_->system = &info;
    w_->list = list;
    w_->query[0] = '\0';
    w_->keyboard = w_->shift = w_->digits = false;
    w_->rowCount = w_->total = 0;
    screen_ = Screen::Stations;
    page_ = 0;
  }
  findStations();
}

// The rows for what is typed (or, with nothing typed, the stations near the weather place, else the first of the
// list) and the page.
void TransitSetupActivity::findStations() {
  if (w_->list != List::Ready) return;
  char query[kQueryMax + 1];
  tr_::foldQuery(w_->query, query, sizeof(query));
  RenderLock lock(*this);
  // Where drawStations() starts its rows: under the header, the field and the label (or, with the keyboard up,
  // a gap).
  const int top = ui::kBackTop + ui::kBackH + lineBox(face::pageTitle()) +
                  (w_->system && w_->system->unofficial ? 2 + lineBox(face::rowValue()) : 0) + 14 + 52 +
                  (w_->keyboard ? 12 : 18 + lineBox(face::label()) + 4);
  const int rowH = rowHeight();
  w_->nearby = false;
  int count = -1;
  if (!query[0] && !w_->keyboard) {
    float latitude = 0;
    float longitude = 0;
    if (store::placePosition(latitude, longitude)) {
      count = tr_::nearestStations(source(), latitude, longitude, w_->rows, kNearbyRows);
      if (count > 0 && w_->rows[0].km <= kNearbyKm) {
        w_->nearby = true;
        w_->total = count;
      } else {
        count = -1;
      }
    }
  }
  if (!w_->nearby) {
    const int room = w_->keyboard ? (keyboardTop() - 12 - top) / rowH : rowsPerPage(top, rowH);
    w_->perPage = std::clamp(room, 1, kMaxRows);
    count = tr_::searchStations(source(), query, w_->keyboard ? 0 : page_ * w_->perPage, w_->rows, w_->perPage,
                                &w_->total);
  }
  if (count < 0) {
    LOG_ERR("TRANSIT", "The station list could not be read");
    w_->list = List::Unreadable;
    count = 0;
  }
  w_->rowCount = count;
}

void TransitSetupActivity::openStation(const int row) {
  if (row < 0 || row >= w_->rowCount) return;
  const uint32_t at = w_->rows[row].offset;
  tr_::StationInfo station;
  if (!tr_::readStation(source(), at, station) || station.lines == 0) {
    LOG_ERR("TRANSIT", "The station at %u could not be read", static_cast<unsigned>(at));
    return;
  }
  {
    RenderLock lock(*this);
    w_->stationAt = at;
    w_->station = station;
    w_->lineCount = 0;
    for (int i = 0; i < station.lines && i < kMaxLines; ++i) {
      if (tr_::readLine(source(), at, i, w_->lines[w_->lineCount])) ++w_->lineCount;
    }
    w_->keyboard = false;
    w_->lineSkipped = w_->lineCount == 1;
    screen_ = Screen::Lines;
    page_ = 0;
  }
  // A station with one line: straight to its directions.
  if (w_->lineCount == 1) openLine(0);
}

void TransitSetupActivity::openLine(const int line) {
  if (line < 0 || line >= w_->lineCount) return;
  {
    RenderLock lock(*this);
    w_->line = line;
    w_->directionCount = 0;
    for (int i = 0; i < w_->lines[line].directions && i < kMaxDirections; ++i) {
      if (tr_::readDirection(source(), w_->stationAt, line, i, w_->directions[w_->directionCount])) ++w_->directionCount;
    }
    screen_ = Screen::Directions;
    page_ = 0;
  }
  // A line with one way to go needs no choosing.
  if (w_->directionCount == 1) choose(0);
}

void TransitSetupActivity::choose(const int direction) {
  if (direction < 0 || direction >= w_->directionCount || !w_->system) return;
  {
    RenderLock lock(*this);
    const tr_::DirectionInfo* other = w_->directionCount == 2 ? &w_->directions[1 - direction] : nullptr;
    setup::makeStop(*w_->system, w_->station, w_->lines[w_->line], w_->directions[direction], other,
                    w_->settings.stops[w_->slot]);
    screen_ = Screen::Slots;
    page_ = 0;
  }
  const Stop& stop = w_->settings.stops[w_->slot];
  LOG_INF("TRANSIT", "Stop %d: %s, %s, line \"%s\", direction \"%s\"", w_->slot + 1, w_->system->key, stop.name, stop.line,
          stop.direction);
  if (!store::saveSettings(w_->settings)) LOG_ERR("TRANSIT", "Could not save the settings");
  closeList();
}

void TransitSetupActivity::back() {
  RenderLock lock(*this);
  page_ = 0;
  switch (screen_) {
    case Screen::Slots:
      break;
    case Screen::Systems:
    case Screen::Credits:
      screen_ = Screen::Slots;
      break;
    case Screen::Stations:
      if (w_->keyboard) {
        w_->keyboard = false;
        break;
      }
      screen_ = Screen::Systems;
      for (int i = 0; i < w_->itemCount; ++i) {
        if (w_->items[i].info == w_->system) page_ = w_->items[i].page;
      }
      break;
    case Screen::Lines:
      screen_ = Screen::Stations;
      break;
    case Screen::Directions:
      screen_ = w_->lineSkipped ? Screen::Stations : Screen::Lines;
      break;
  }
}

void TransitSetupActivity::turnPage(const int by) {
  const int pages = pageCount();
  if (pages <= 1) return;
  {
    RenderLock lock(*this);
    page_ = (page_ + by + pages) % pages;
  }
  if (screen_ == Screen::Stations) findStations();
  requestUpdate();
}

void TransitSetupActivity::type(const char c) {
  {
    RenderLock lock(*this);
    size_t n = strlen(w_->query);
    switch (c) {
      case KeyShift:
        w_->shift = !w_->shift;
        break;
      case KeyDigits:
        w_->digits = !w_->digits;
        break;
      case KeyDelete:
        if (n > 0) w_->query[n - 1] = '\0';
        break;
      case KeyDone:
        w_->keyboard = false;
        break;
      default:
        if (n < kQueryMax && !(c == ' ' && (n == 0 || w_->query[n - 1] == ' '))) {
          w_->query[n] = w_->shift && c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c;
          w_->query[n + 1] = '\0';
          w_->shift = false;
        }
        break;
    }
    page_ = 0;
  }
  if (c != KeyShift && c != KeyDigits) findStations();
}

bool TransitSetupActivity::keyTap(const int x, const int y) {
  if (screen_ != Screen::Stations || !w_->keyboard || y < keyboardTop()) return false;
  KeyBox keys[kMaxKeys];
  const int n = layoutKeys(renderer.getScreenWidth(), keyboardTop(), w_->digits, keys);
  for (int i = 0; i < n; ++i) {
    const KeyBox& k = keys[i];
    // The gaps between keys belong to the key on their left and above: no dead strips.
    if (x >= k.x && x < k.x + k.w + 5 && y >= k.y && y < k.y + k.h + 6) {
      haptic_feedback::touchAction();
      type(k.key);
      requestUpdate();
      return true;
    }
  }
  return true;  // on the keyboard, between keys
}

void TransitSetupActivity::onTap(const ui::Hit& hit) {
  switch (hit.id) {
    case HitSlot: {
      const int slot = hit.value;
      if (!w_->settings.stops[slot].configured()) {
        openSystems(slot);
        break;
      }
      const std::vector<std::string> options = {tr(STR_TRANSIT_CHANGE), tr(STR_TRANSIT_REMOVE)};
      popup_.asActions();
      popup_.show(slot == 0 ? StrId::STR_CF_TILE_STOP1 : StrId::STR_CF_TILE_STOP2, options, 0, [this, slot](const int choice) {
        if (choice == 0) {
          pendingSlot_ = static_cast<int8_t>(slot);
        } else if (choice == 1) {
          {
            RenderLock lock(*this);
            w_->settings.stops[slot] = Stop{};
          }
          if (!store::saveSettings(w_->settings)) LOG_ERR("TRANSIT", "Could not save the settings");
        }
      });
      break;
    }
    case HitCredits: {
      RenderLock lock(*this);
      screen_ = Screen::Credits;
      page_ = 0;
      break;
    }
    case HitSystem:
      if (hit.value >= 0 && hit.value < w_->itemCount && w_->items[hit.value].info &&
          w_->items[hit.value].info->support == tr_::Support::Ready) {
        openSystem(*w_->items[hit.value].info);
      }
      break;
    case HitFooter:
      turnPage(1);
      return;
    case HitField: {
      if (w_->list != List::Ready) return;
      {
        RenderLock lock(*this);
        w_->keyboard = true;
        page_ = 0;
      }
      findStations();
      break;
    }
    case HitClear: {
      {
        RenderLock lock(*this);
        w_->query[0] = '\0';
        page_ = 0;
      }
      findStations();
      break;
    }
    case HitStation:
      openStation(hit.value);
      break;
    case HitLine:
      openLine(hit.value);
      break;
    case HitDirection:
      choose(hit.value);
      break;
    default:
      return;
  }
  requestUpdate();
}

void TransitSetupActivity::loop() {
  if (!w_) return;
  if (popup_.isActive()) {
    popup_.handleInput(mappedInput, [this] { requestUpdate(); });
    return;
  }
  if (pendingSlot_ >= 0) {
    const int slot = pendingSlot_;
    pendingSlot_ = -1;
    openSystems(slot);
    requestUpdate();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (screen_ == Screen::Slots) {
      finish();
      return;
    }
    const bool wasSearch = screen_ == Screen::Stations && w_->keyboard;
    const bool toStations = screen_ == Screen::Lines || (screen_ == Screen::Directions && w_->lineSkipped);
    if (wasSearch && ui::focusShown()) {
      RenderLock lock(*this);
      focus_.focus().focusOn(HitField, 0);  // keys: the keyboard goes, the ring back on the field
    }
    back();
    if (wasSearch || toStations) findStations();
    requestUpdate();
    return;
  }
  if (ui::focusShown() && keys()) return;
  // Pages: a vertical swipe or the side buttons (keys alone: keys()).
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up) {
    turnPage(1);
    return;
  }
  if (swipe == MappedInputManager::SwipeDir::Down) {
    turnPage(-1);
    return;
  }
  bool turned = false;
  if (!ui::focusShown()) {
    ButtonNavigator::onNextPress([&] {
      turnPage(1);
      turned = true;
    });
    ButtonNavigator::onPreviousPress([&] {
      turnPage(-1);
      turned = true;
    });
  }
  if (turned) return;
  int tx = 0;
  int ty = 0;
  if (!mappedInput.wasScreenTapped(tx, ty)) return;
  if (keyTap(tx, ty)) return;
  ui::Hit hit{};
  bool found = false;
  {
    RenderLock lock(*this);
    if (const ui::Hit* h = hits_.find(tx, ty)) {
      hit = *h;
      found = true;
    }
  }
  if (!found) return;
  haptic_feedback::touchAction();
  onTap(hit);
}

// 8a, a reader without a touchscreen: the keys move the ring over the screen's targets and turn its pages at their
// ends (a new page of stations is looked up, as turnPage() does); Confirm is a tap on the ringed target. The search's
// keyboard is worked the same way: its keys are targets (by direction, as the rows), Confirm types the ringed one.
bool TransitSetupActivity::skipTarget(const ui::Hit& hit, const void*) { return hit.id == HitFooter; }

bool TransitSetupActivity::keys() {
  const int pages = pageCount();
  const int before = page_;
  const ui::FocusPass p = focus_.pass(mappedInput, hits_, true, &page_, &pages);
  switch (p.kind) {
    case ui::FocusPass::Kind::Moved:
      if (page_ != before && screen_ == Screen::Stations) findStations();
      requestUpdate();
      return true;
    case ui::FocusPass::Kind::Tap:
      if (p.hit.id == HitKey) {
        // A key of the search keyboard, as a tap on it. Done closes the keyboard: the ring to the first station.
        KeyBox keyBoxes[kMaxKeys];
        const int n = layoutKeys(renderer.getScreenWidth(), keyboardTop(), w_->digits, keyBoxes);
        if (p.hit.value < 0 || p.hit.value >= n) return true;
        const char key = keyBoxes[p.hit.value].key;
        type(key);
        if (key == KeyDone) {
          RenderLock lock(*this);
          focus_.focus().focusOn(HitStation, 0);
        }
        requestUpdate();
        return true;
      }
      if (p.hit.id == HitField && !w_->keyboard && w_->list == List::Ready) {
        // The keyboard comes up with the ring on its first key.
        RenderLock lock(*this);
        focus_.focus().focusOn(HitKey, 0);
      }
      onTap(p.hit);
      return true;
    case ui::FocusPass::Kind::Side:
      return true;
    case ui::FocusPass::Kind::Back:
    case ui::FocusPass::Kind::None:
      break;
  }
  return false;
}

// --- Drawing ----------------------------------------------------------------------------------------------------

// The back link and the title (with a line's mark before it, or a smaller line under it). Returns the y under it.
int TransitSetupActivity::drawHeader(const char* back, const char* title, const char* sub, const char* mark) {
  const GfxRenderer& r = renderer;
  int y = ui::pageHeader(r, ui::kBackTop, back, mark ? "" : title);
  if (mark && w_->system) {
    const Face tf = face::pageTitle();
    const int top = ui::kBackTop + ui::kBackH;
    constexpr int kH = 34;
    const tr_::MarkStyle style = w_->system->mark;
    const glyph::LineMark m = glyph::lineMark(static_cast<int>(style), style == tr_::MarkStyle::Bar ? mark : w_->lines[w_->line].id, mark);
    const int mw = glyph::lineMarkWidth(r, m, kH, false);
    glyph::lineMark(r, m, ui::mx(ui::kSide, mw), top + (lineBox(tf) - kH) / 2, kH, false);
    const int x = ui::kSide + (mw > 0 ? mw + 12 : 0);
    ui::textFrom(r, tf, x, baseline(tf, top), title, kInk, r.getScreenWidth() - ui::kSide - x);
  }
  if (sub && *sub) {
    const Face sf = face::rowValue();
    ui::textFrom(r, sf, ui::kSide, baseline(sf, y + 2), sub, kInk, r.getScreenWidth() - 2 * ui::kSide);
    y += 2 + lineBox(sf);
  }
  return y;
}

void TransitSetupActivity::footer(const int pages, const char* more) {
  if (pages <= 1) return;
  // The last page's link leads back to the first, and says so (as the Settings pages).
  ui::pageFooter(renderer, page_, pages, page_ + 1 < pages ? more : tr(STR_CF_FIRST_PAGE));
  const int w = renderer.getScreenWidth();
  hits_.add(ui::mx(w / 2, w / 2), ui::footerTop() + 2, w / 2, 52, HitFooter);
}

// A station's line marks, right-aligned at `right`, as many as fit in maxW. Returns the width they take.
int TransitSetupActivity::drawMarks(const char* marks, const int right, const int y, const int h, const int maxW) {
  if (!w_->system) return 0;
  const GfxRenderer& r = renderer;
  // London's lines are listed by their three letters here (their names are for the tile): the plain bar.
  const int style = w_->system->mark == tr_::MarkStyle::London ? 4 : static_cast<int>(w_->system->mark);
  // Measure first: the row shows the first marks that fit, in the list's order.
  glyph::LineMark list[12];
  int widths[12];
  int n = 0;
  int total = 0;
  for (const char* p = marks; *p && n < 12;) {
    while (*p == ' ') ++p;
    if (!*p) break;
    char code[8];
    size_t len = 0;
    while (p[len] && p[len] != ' ' && len + 1 < sizeof(code)) ++len;
    memcpy(code, p, len);
    code[len] = '\0';
    while (*p && *p != ' ') ++p;
    const glyph::LineMark m = glyph::lineMark(style, code, code);
    const int mw = glyph::lineMarkWidth(r, m, h, false);
    if (mw <= 0) continue;
    if (total + mw + (n > 0 ? 3 : 0) > maxW) break;
    total += mw + (n > 0 ? 3 : 0);
    list[n] = m;
    widths[n] = mw;
    ++n;
  }
  // The marks keep their order; right to left the block of them sits at the left end.
  int x = ui::mx(right - total, total);
  for (int i = 0; i < n; ++i) {
    glyph::lineMark(r, list[i], x, y, h, false);
    x += widths[i] + 3;
  }
  return total;
}

void TransitSetupActivity::drawSlots() {
  const GfxRenderer& r = renderer;
  const int w = r.getScreenWidth() - 2 * ui::kSide;
  int y = drawHeader(backLabel_, tr(STR_COSMOS_SEC_STOPS));
  for (int slot = 0; slot < kStops; ++slot) {
    y = ui::sectionLabel(r, y, 22, 4, slot == 0 ? tr(STR_CF_TILE_STOP1) : tr(STR_CF_TILE_STOP2));
    hairline(r, ui::kSide, y, w);
    const Stop& stop = w_->settings.stops[slot];
    if (stop.configured()) {
      // "New York Subway · Times Sq-42 St" on one line where it fits, else the station on a line of its own;
      // under it the line and direction.
      char title[96];
      char detail[80];
      setup::slotTitle(stop, title, sizeof(title));
      setup::slotDetail(stop, detail, sizeof(detail));
      const Face tf = face::rowTitle();
      const Face df = face::note();
      const int room = w - 22;
      const bool oneLine = textWidth(r, tf, title) <= room;
      const tr_::SystemInfo* info = tr_::findSystem(stop.system);
      const int block = (oneLine ? 1 : 2) * lineBox(tf) + 2 + lineBox(df);
      const int h = std::max(tallRowHeight(), block + 24);
      int ty = y + (h - block) / 2;
      if (oneLine) {
        ui::textFrom(r, tf, ui::kSide, baseline(tf, ty), title, kInk, room);
      } else {
        ui::textFrom(r, tf, ui::kSide, baseline(tf, ty), info ? info->name : "", kInk, room);
        ty += lineBox(tf);
        ui::textFrom(r, tf, ui::kSide, baseline(tf, ty), stop.name[0] ? stop.name : stop.id, kInk, room);
      }
      ty += lineBox(tf) + 2;
      ui::textFrom(r, df, ui::kSide, baseline(df, ty), detail, kGrey, room);
      ui::chevronNext(r, r.getScreenWidth() - ui::kSide - 10, y + (h - 16) / 2);
      hairline(r, ui::kSide, y + h - 1, w);
      hits_.add(ui::kSide, y, w, h, HitSlot, slot);
      y += h;
    } else {
      const int h = rowHeight();
      ui::listRow(r, y, h, tr(STR_CF_TILE_NOT_YET), nullptr, true, true);
      hits_.add(ui::kSide, y, w, h, HitSlot, slot);
      y += h;
    }
  }
  // Credits, at the foot of the screen.
  const int h = rowHeight();
  const int cy = r.getScreenHeight() - 24 - h;
  hairline(r, ui::kSide, cy, w);
  ui::listRow(r, cy, h, tr(STR_TRANSIT_CREDITS), nullptr, true, true);
  hits_.add(ui::kSide, cy, w, h, HitCredits);
}

void TransitSetupActivity::drawSystems() {
  const GfxRenderer& r = renderer;
  const int w = r.getScreenWidth() - 2 * ui::kSide;
  const int right = r.getScreenWidth() - ui::kSide;
  int y = drawHeader(tr(STR_COSMOS_SEC_STOPS), tr(STR_TRANSIT_SYSTEMS));
  listTop_ = y;
  const int h = rowHeight();
  const Face nf = face::rowTitle();
  const Face pf = face::note();
  for (int i = 0; i < w_->itemCount; ++i) {
    const setup::SystemItem& item = w_->items[i];
    if (item.page != page_) continue;
    if (!item.info) {
      y = ui::sectionLabel(r, y, 18, 4, item.near ? w_->nearLabel : tr_::regionName(item.region));
      hairline(r, ui::kSide, y, w);
      continue;
    }
    const bool ready = item.info->support == tr_::Support::Ready;
    const char* side = ready ? item.info->place : tr(STR_TRANSIT_NOT_SUPPORTED);
    const int sideW = *side ? textWidth(r, pf, side) + 12 : 0;
    ui::textFrom(r, nf, ui::kSide, baseline(nf, y + (h - lineBox(nf)) / 2), item.info->name, ready ? kInk : kGrey,
                 w - sideW);
    if (*side) ui::textTo(r, pf, right, baseline(pf, y + (h - lineBox(pf)) / 2), side, kGrey);
    hairline(r, ui::kSide, y + h - 1, w);
    if (ready) hits_.add(ui::kSide, y, w, h, HitSystem, i);
    y += h;
  }
  footer(w_->systemPages, tr(STR_TRANSIT_MORE_SYSTEMS));
}

void TransitSetupActivity::drawStations() {
  const GfxRenderer& r = renderer;
  const int w = r.getScreenWidth() - 2 * ui::kSide;
  const int right = r.getScreenWidth() - ui::kSide;
  // An unofficial source says so under the system's name, where its station list is used.
  int y = drawHeader(tr(STR_TRANSIT_SYSTEMS), w_->system ? w_->system->name : "",
                     w_->system && w_->system->unofficial ? tr(STR_CF_RS_UNOFFICIAL) : nullptr);
  if (w_->list != List::Ready) {
    // No list to search: say so, in a few words.
    const Face f = face::rowLabel();
    ui::textFrom(r, f, ui::kSide, baseline(f, y + 30),
                 w_->list == List::Unreadable ? tr(STR_TRANSIT_LIST_BAD) : tr(STR_TRANSIT_LIST_MISSING), kInk, w);
    return;
  }
  // The search field: a magnifier, what is typed (with the cursor while the keyboard is up), and the X to clear.
  // Right to left the field is mirrored: the magnifier at the right, the text against it (a Latin name keeps its
  // order; the cursor is at its end), the X at the left. The keyboard below stays as it is.
  y += 14;
  constexpr int kFieldH = 52;
  frame(r, ui::kSide, y, w, kFieldH, 2);
  const int cy = y + kFieldH / 2;
  {
    // The lens's centre and the handle's two ends, mirrored as points (a point is a 1 px box).
    const int lens = ui::mx(ui::kSide + 23, 1);
    disc(r, lens, cy - 2, 8, true);
    disc(r, lens, cy - 2, 6, false);
    stroke(r, ui::mx(ui::kSide + 28, 1), cy + 3, ui::mx(ui::kSide + 34, 1), cy + 9, 2);
  }
  const int tx = ui::kSide + 46;
  if (w_->query[0] || w_->keyboard) {
    const Face f = face::rowTitle();
    const int base = baseline(f, y + (kFieldH - lineBox(f)) / 2);
    const int tw = ui::textFrom(r, f, tx, base, w_->query, kInk, w - 46 - 50);
    if (w_->keyboard) {
      // At the end of what is typed: after a left-to-right text, before a right-to-left one.
      int caretX = tx + tw + 2;
      if (rtl()) caretX = rtlText(w_->query) ? ui::mx(tx, 0) - tw - 4 : ui::mx(tx, 0) + 2;
      r.fillRect(caretX, y + 13, 2, kFieldH - 26, true);
    }
    if (w_->query[0]) {
      const int cx = ui::mx(right - 26, 1);
      stroke(r, cx - 7, cy - 7, cx + 7, cy + 7, 2);
      stroke(r, cx + 7, cy - 7, cx - 7, cy + 7, 2);
      hits_.add(ui::mx(right - 52, 52), y, 52, kFieldH, HitClear);
    }
  } else {
    const Face f = face::rowValue();
    ui::textFrom(r, f, tx, baseline(f, y + (kFieldH - lineBox(f)) / 2), tr(STR_TRANSIT_SEARCH), kGrey);
  }
  const int fieldW = w - (w_->query[0] ? 52 : 0);
  hits_.add(ui::mx(ui::kSide, fieldW), y, fieldW, kFieldH, HitField);
  y += kFieldH;
  if (w_->keyboard) {
    y += 12;
  } else {
    y = ui::sectionLabel(r, y, 18, 4, w_->nearby ? tr(STR_TRANSIT_NEARBY) : tr(STR_TRANSIT_STATIONS));
  }
  listTop_ = y;
  const int h = rowHeight();
  const Face nf = face::rowTitle();
  if (w_->rowCount == 0) {
    const Face f = face::rowLabel();
    ui::textFrom(r, f, ui::kSide, baseline(f, y + 14), tr(STR_TRANSIT_NO_MATCH), kGrey, w);
  } else {
    hairline(r, ui::kSide, y, w);
  }
  const int limit = w_->keyboard ? keyboardTop() - 8 : ui::footerTop();
  // Keys alone (review minor 5): the keyboard's keys and Done are targets too, 31 or so of the table's 40 places with
  // the field, Clear and the rows. The keys go into the table before the rows (the keyboard sits under them, so the
  // picture is the same), and a row is drawn only while it can still be a target: a panel with room for more rows
  // never leaves Done, or a row it shows, out of the keys' reach.
  const bool keysFirst = w_->keyboard && ui::focusShown();
  if (keysFirst) drawKeyboard();
  for (int i = 0; i < w_->rowCount && y + h <= limit && !(keysFirst && hits_.full()); ++i) {
    const tr_::StationRow& row = w_->rows[i];
    // The marks at the right: all that fit beside the whole name, and never less than half the row's worth.
    const int nameW = textWidth(r, nf, row.name);
    const int marksW = drawMarks(row.marks, right, y + (h - kMarkH) / 2, kMarkH, std::max(w / 2, w - nameW - 12));
    ui::textFrom(r, nf, ui::kSide, baseline(nf, y + (h - lineBox(nf)) / 2), row.name, kInk,
                 w - marksW - (marksW ? 12 : 0));
    hairline(r, ui::kSide, y + h - 1, w);
    hits_.add(ui::kSide, y, w, h, HitStation, i);
    y += h;
  }
  if (w_->keyboard) {
    if (!keysFirst) drawKeyboard();
  } else {
    footer(pageCount(), tr(STR_TRANSIT_MORE_STATIONS));
  }
}

void TransitSetupActivity::drawKeyboard() {
  const GfxRenderer& r = renderer;
  const int top = keyboardTop();
  r.fillRect(0, top, r.getScreenWidth(), kKeyboardH, false);
  r.fillRect(0, top, r.getScreenWidth(), 2, true);
  KeyBox keys[kMaxKeys];
  const int n = layoutKeys(r.getScreenWidth(), top, w_->digits, keys);
  const Face f = face::rowTitle();
  const Face sf = face::bodyStrong();
  for (int i = 0; i < n; ++i) {
    const KeyBox& k = keys[i];
    const int cx = k.x + k.w / 2;
    const int cy = k.y + k.h / 2;
    if (k.key == KeyDone) {
      r.fillRect(k.x, k.y, k.w, k.h, true);
      textWhite(r, sf, cx - textWidth(r, sf, tr(STR_DONE)) / 2, baseline(sf, k.y + (k.h - lineBox(sf)) / 2), tr(STR_DONE));
      if (ui::focusShown()) hits_.add(k.x, k.y, k.w, k.h, HitKey, i);
      continue;
    }
    const bool held = (k.key == KeyShift && w_->shift) || (k.key == KeyDigits && w_->digits);
    // 8a, keys alone: the key is a target (drawn as on a touch reader; the keys' ring goes round it).
    if (ui::focusShown()) hits_.add(k.x, k.y, k.w, k.h, HitKey, i);
    frame(r, k.x, k.y, k.w, k.h, held ? 3 : 1);
    switch (k.key) {
      case KeyShift:
        // An arrow up: the head and its stem.
        stroke(r, cx, cy - 9, cx - 9, cy, 2);
        stroke(r, cx, cy - 9, cx + 9, cy, 2);
        stroke(r, cx - 9, cy, cx + 9, cy, 2);
        r.fillRect(cx - 4, cy, 9, 8, true);
        break;
      case KeyDelete:
        // An arrow to the left with a cross in it.
        stroke(r, cx - 13, cy, cx - 5, cy - 9, 2);
        stroke(r, cx - 13, cy, cx - 5, cy + 9, 2);
        stroke(r, cx - 5, cy - 9, cx + 13, cy - 9, 2);
        stroke(r, cx - 5, cy + 9, cx + 13, cy + 9, 2);
        stroke(r, cx + 13, cy - 9, cx + 13, cy + 9, 2);
        stroke(r, cx - 1, cy - 4, cx + 7, cy + 4, 2);
        stroke(r, cx + 7, cy - 4, cx - 1, cy + 4, 2);
        break;
      case KeyDigits:
        textCenter(r, sf, cx, baseline(sf, k.y + (k.h - lineBox(sf)) / 2), w_->digits ? "abc" : "123");
        break;
      case ' ':
        break;
      default: {
        const char label[2] = {w_->shift && k.key >= 'a' && k.key <= 'z' ? static_cast<char>(k.key - 32) : k.key, '\0'};
        textCenter(r, f, cx, baseline(f, k.y + (k.h - lineBox(f)) / 2), label);
        break;
      }
    }
  }
}

void TransitSetupActivity::drawLines() {
  const GfxRenderer& r = renderer;
  const int w = r.getScreenWidth() - 2 * ui::kSide;
  int y = drawHeader(w_->system ? w_->system->name : "", w_->station.name);
  y = ui::sectionLabel(r, y, 18, 4, tr(STR_TRANSIT_LINES));
  listTop_ = y;
  hairline(r, ui::kSide, y, w);
  const int h = std::max(64, rowHeight());
  const int per = rowsPerPage(y, h);
  const Face nf = face::rowTitle();
  constexpr int kH = 34;
  const tr_::MarkStyle style = w_->system ? w_->system->mark : tr_::MarkStyle::Bar;
  // The marks share a column as wide as the widest, so the names line up.
  int markW = kH;
  for (int i = 0; i < w_->lineCount; ++i) {
    const tr_::LineInfo& line = w_->lines[i];
    const glyph::LineMark m = glyph::lineMark(static_cast<int>(style), style == tr_::MarkStyle::London ? line.id : line.mark, line.mark);
    markW = std::max(markW, glyph::lineMarkWidth(r, m, kH, false));
  }
  for (int i = page_ * per; i < w_->lineCount && i < (page_ + 1) * per; ++i) {
    const tr_::LineInfo& line = w_->lines[i];
    const glyph::LineMark m = glyph::lineMark(static_cast<int>(style), style == tr_::MarkStyle::London ? line.id : line.mark, line.mark);
    // Right to left the marks' column is at the right end, each mark against its right edge.
    const int markX = cf::rtl() ? ui::screenW() - ui::kSide - glyph::lineMarkWidth(r, m, kH, false) : ui::kSide;
    glyph::lineMark(r, m, markX, y + (h - kH) / 2, kH, false);
    ui::textFrom(r, nf, ui::kSide + markW + 16, baseline(nf, y + (h - lineBox(nf)) / 2), line.name, kInk,
                 w - markW - 16);
    hairline(r, ui::kSide, y + h - 1, w);
    hits_.add(ui::kSide, y, w, h, HitLine, i);
    y += h;
  }
  footer(pageCount(), tr(STR_TRANSIT_MORE));
}

void TransitSetupActivity::drawDirections() {
  const GfxRenderer& r = renderer;
  const int w = r.getScreenWidth() - 2 * ui::kSide;
  const tr_::LineInfo& line = w_->lines[w_->line];
  // A station with one line shows the station, with its line under it; else the line, with its mark before it.
  int y = w_->lineSkipped ? drawHeader(w_->system ? w_->system->name : "", w_->station.name, line.name)
                          : drawHeader(w_->station.name, line.name, nullptr, line.mark);
  y = ui::sectionLabel(r, y, 22, 4, tr(STR_TRANSIT_DIRECTIONS));
  listTop_ = y;
  hairline(r, ui::kSide, y, w);
  const int h = tallRowHeight();
  const int per = rowsPerPage(y, h);
  for (int i = page_ * per; i < w_->directionCount && i < (page_ + 1) * per; ++i) {
    const tr_::DirectionInfo& d = w_->directions[i];
    // The line under the name says where the trains end, unless that is the name itself.
    ui::listRow(r, y, h, d.label, strcmp(d.detail, d.label) == 0 ? nullptr : d.detail, false, true);
    hits_.add(ui::kSide, y, w, h, HitDirection, i);
    y += h;
  }
  footer(pageCount(), tr(STR_TRANSIT_MORE));
}

void TransitSetupActivity::drawCredits() {
  const GfxRenderer& r = renderer;
  const int w = r.getScreenWidth() - 2 * ui::kSide;
  int y = drawHeader(tr(STR_COSMOS_SEC_STOPS), tr(STR_TRANSIT_CREDITS));
  const Face f = face::rowValue();
  const tr_::SystemInfo* shown[kStops] = {};
  int n = 0;
  for (int i = 0; i < kStops; ++i) {
    const tr_::SystemInfo* info = tr_::findSystem(w_->settings.stops[i].system);
    if (!info || !w_->settings.stops[i].configured() || (n > 0 && shown[0] == info)) continue;
    shown[n++] = info;
    y = ui::sectionLabel(r, y, 22, 4, info->name);
    const int lines = paragraph(r, f, ui::kSide, baseline(f, y + 2), w, lineBox(f) + 3, info->credit, 3);
    y += 2 + lines * (lineBox(f) + 3) + 12;
    hairline(r, ui::kSide, y - 1, w);
  }
  if (n == 0) ui::textFrom(r, f, ui::kSide, baseline(f, y + 30), tr(STR_CF_TILE_NOT_YET), kGrey, w);
}

void TransitSetupActivity::render(RenderLock&&) {
  // Keys (8a): under a popup the page is drawn again without its ring, so that only the popup's shows (as the Library
  // and Settings do).
  const bool keysUnderPopup = ui::focusShown() && popup_.isActive();
  if (!keysUnderPopup && popup_.processRender(renderer, mappedInput)) return;
  renderer.clearScreen();
  hits_.clear();
  if (!w_) return;
  ui::statusBar(renderer);
  switch (screen_) {
    case Screen::Slots:
      drawSlots();
      break;
    case Screen::Systems:
      drawSystems();
      break;
    case Screen::Stations:
      drawStations();
      break;
    case Screen::Lines:
      drawLines();
      break;
    case Screen::Directions:
      drawDirections();
      break;
    case Screen::Credits:
      drawCredits();
      break;
  }
  // The keys: a screen of its own starts on its first target.
  if (screen_ != ringScreen_) {
    ringScreen_ = screen_;
    focus_.focus().reset();
  }
  if (keysUnderPopup) {
    popup_.processRender(renderer, mappedInput);
    return;
  }
  ring();
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

// Render task: the keys' ring, a key's (keyRing(): in the gap round it; on a black key a line of paper inside) or a
// target's as PageFocus draws it.
void TransitSetupActivity::ring() {
  if (!ui::focusShown()) return;
  const int at = focus_.settle(hits_);
  if (at < 0) return;
  const ui::Hit& h = hits_.at(at);
  if (h.id != HitKey) {
    ui::ringOn(renderer, h);
    return;
  }
  KeyBox keyBoxes[kMaxKeys];
  const int n = layoutKeys(renderer.getScreenWidth(), keyboardTop(), w_->digits, keyBoxes);
  if (h.value < 0 || h.value >= n) return;
  const KeyBox& k = keyBoxes[h.value];
  ui::keyRing(renderer, k.x, k.y, k.w, k.h, k.key == KeyDone);
}

}  // namespace cf::cosmos

#endif  // CROSSFADE_AUDIO
