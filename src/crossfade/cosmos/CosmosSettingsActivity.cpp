#include "CosmosSettingsActivity.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "CosmosData.h"
#include "CosmosStore.h"
#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "TransitPages.h"
#include "activities/ActivityResult.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "crossfade/calendar/CalendarPages.h"
#include "util/ButtonNavigator.h"

namespace cf::cosmos {

namespace {

constexpr const char* kDot = " \xC2\xB7 ";
constexpr const char* kDash = "\xE2\x80\x94";
constexpr int kPages = 2;
// Under the back link and the 34 px title (ui::pageHeader at ui::kBackTop).
constexpr int kTitleBottom = 121;

// What a typed text is for.
enum TextTarget : uint8_t { TextCity, TextBirthCity, TextKey };

const char* monthName(const int month) {
  static const StrId kIds[12] = {StrId::STR_COSMOS_MONTH_1,  StrId::STR_COSMOS_MONTH_2,  StrId::STR_COSMOS_MONTH_3,
                                 StrId::STR_COSMOS_MONTH_4,  StrId::STR_COSMOS_MONTH_5,  StrId::STR_COSMOS_MONTH_6,
                                 StrId::STR_COSMOS_MONTH_7,  StrId::STR_COSMOS_MONTH_8,  StrId::STR_COSMOS_MONTH_9,
                                 StrId::STR_COSMOS_MONTH_10, StrId::STR_COSMOS_MONTH_11, StrId::STR_COSMOS_MONTH_12};
  return month >= 1 && month <= 12 ? I18N.get(kIds[month - 1]) : "";
}

int daysInMonth(const int year, const int month) {
  static const int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
  return month == 2 && leap ? 29 : kDays[(month - 1 + 12) % 12];
}

void copyField(char* out, const size_t size, const char* text) { snprintf(out, size, "%s", text ? text : ""); }

// "9:05 am" / "09:05".
void timeText(const int hour, const int minute, char* out, const size_t cap) {
  if (SETTINGS.clockFormat == 1) {
    snprintf(out, cap, "%d:%02d %s", hour % 12 == 0 ? 12 : hour % 12, minute, hour >= 12 ? tr(STR_COSMOS_PM) : tr(STR_COSMOS_AM));
  } else {
    snprintf(out, cap, "%02d:%02d", hour, minute);
  }
}

}  // namespace

void CosmosSettingsActivity::onEnter() {
  Activity::onEnter();
  load();
  {
    RenderLock lock(*this);
    settings_ = store::settings();
    haveKey_ = store::haveKey();
    store::keyTail(keyTail_, sizeof(keyTail_));
    store::placeNameFor(settings_.location, placeName_, sizeof(placeName_));
    page_ = startPage_ > 0 && startPage_ < kPages ? startPage_ : 0;
    picker_ = Picker{};
  }
  requestUpdate();
}

int CosmosSettingsActivity::rowHeight() const {
  // Tall enough for the row's text at the chosen size, and 20 px of air (as the Settings pages).
  return std::max(54, lineBox(face::rowLabel()) + 20);
}

void CosmosSettingsActivity::save() {
  if (!store::saveSettings(settings_)) LOG_ERR("COSMOSSET", "Could not save the settings");
  requestUpdate();
}

// --- Choices ----------------------------------------------------------------------------------------------------

void CosmosSettingsActivity::typeText(const char* title, const char* initial, const size_t maxLength,
                                      const bool password, const uint8_t target) {
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, title, initial ? initial : "",
                                                           maxLength, password ? InputType::Password : InputType::Text);
  if (!keyboard) {
    LOG_ERR("COSMOSSET", "Cannot open the keyboard");
    return;
  }
  startActivityForResult(std::move(keyboard), [this, target](const ActivityResult& result) {
    const auto* typed = std::get_if<KeyboardResult>(&result.data);
    if (!result.isCancelled && typed) {
      std::string value = typed->text;
      while (!value.empty() && value.front() == ' ') value.erase(value.begin());
      while (!value.empty() && value.back() == ' ') value.pop_back();
      onText(target, value.c_str());
      std::fill(value.begin(), value.end(), '\0');  // it may be the key
    }
    requestUpdate();
  });
}

void CosmosSettingsActivity::onText(const uint8_t target, const char* text) {
  switch (target) {
    case TextCity: {
      RenderLock lock(*this);
      copyField(settings_.location, sizeof(settings_.location), text);
      store::placeNameFor(settings_.location, placeName_, sizeof(placeName_));
      break;
    }
    case TextBirthCity: {
      RenderLock lock(*this);
      copyField(settings_.birth.city, sizeof(settings_.birth.city), text);
      break;
    }
    case TextKey: {
      if (!*text) return;
      const bool ok = store::saveKey(text);
      RenderLock lock(*this);
      haveKey_ = store::haveKey();
      store::keyTail(keyTail_, sizeof(keyTail_));
      if (!ok) pendingMessage_ = true;
      return;  // not a settings.txt field
    }
    default:
      return;
  }
  save();
}

void CosmosSettingsActivity::chooseKey() {
  if (!haveKey_) {
    typeText(tr(STR_COSMOS_KEY_PROMPT), "", 128, true, TextKey);
    return;
  }
  const std::vector<std::string> options = {tr(STR_COSMOS_KEY_TYPE_NEW), tr(STR_COSMOS_KEY_REMOVE)};
  popup_.asActions();
  popup_.show(StrId::STR_COSMOS_KEY_PROMPT, options, 0, [this](const int choice) {
    if (choice == 0) {
      pendingKeyboardKey_ = true;
    } else if (choice == 1) {
      store::removeKey();
      RenderLock lock(*this);
      haveKey_ = store::haveKey();
      keyTail_[0] = '\0';
    }
  });
}

// --- The date and time editor -----------------------------------------------------------------------------------

void CosmosSettingsActivity::openPicker(const bool time) {
  const auto& b = settings_.birth;
  RenderLock lock(*this);
  picker_ = Picker{};
  picker_.active = true;
  picker_.time = time;
  if (time) {
    const int hour = b.hour >= 0 ? b.hour : 12;
    picker_.values[0] = hour % 12 == 0 ? 12 : hour % 12;
    picker_.values[1] = b.hour >= 0 ? b.minute : 0;
    picker_.values[2] = hour >= 12 ? 1 : 0;
    picker_.unknown = b.year != 0 && b.hour < 0;
  } else {
    picker_.values[0] = b.day ? b.day : 1;
    picker_.values[1] = b.month ? b.month : 1;
    picker_.values[2] = b.year ? b.year : 2000;
  }
}

void CosmosSettingsActivity::adjustPicker(const int field, const int delta) {
  RenderLock lock(*this);
  int* v = picker_.values;
  if (picker_.time) {
    switch (field) {
      case 0:
        v[0] = (v[0] - 1 + delta + 12) % 12 + 1;
        break;
      case 1:
        v[1] = (v[1] + delta + 60) % 60;
        break;
      default:
        v[2] = 1 - v[2];
        break;
    }
    picker_.unknown = false;  // setting a time means it is known
  } else {
    switch (field) {
      case 0: {
        const int days = daysInMonth(v[2], v[1]);
        v[0] = (v[0] - 1 + delta + days) % days + 1;
        break;
      }
      case 1:
        v[1] = (v[1] - 1 + delta + 12) % 12 + 1;
        break;
      default:
        v[2] = std::clamp(v[2] + delta, 1900, 2030);
        break;
    }
    v[0] = std::min(v[0], daysInMonth(v[2], v[1]));
  }
}

void CosmosSettingsActivity::savePicker() {
  {
    RenderLock lock(*this);
    auto& b = settings_.birth;
    const int* v = picker_.values;
    if (picker_.time) {
      if (picker_.unknown) {
        b.hour = -1;
        b.minute = 0;
      } else {
        b.hour = static_cast<int8_t>(v[0] % 12 + (v[2] ? 12 : 0));
        b.minute = static_cast<uint8_t>(v[1]);
      }
      if (b.year == 0) {
        // A time before a date: kept, with the date still to set (shown as 1 Jan 2000 until then).
        b.year = 2000;
        b.month = 1;
        b.day = 1;
      }
    } else {
      b.day = static_cast<uint8_t>(v[0]);
      b.month = static_cast<uint8_t>(v[1]);
      b.year = static_cast<uint16_t>(v[2]);
    }
    picker_.active = false;
  }
  save();
}

// --- Input ------------------------------------------------------------------------------------------------------

void CosmosSettingsActivity::onTap(const ui::Hit& hit) {
  switch (hit.id) {
    case HitCity:
      typeText(tr(STR_COSMOS_CITY_PROMPT), settings_.location, sizeof(settings_.location) - 1, false, TextCity);
      return;
    case HitUnits: {
      const char units = hit.value == 1 ? 'C' : 'F';
      if (units == settings_.units) return;
      {
        RenderLock lock(*this);
        settings_.units = units;
      }
      save();
      return;
    }
    case HitStops:
      // The stops have their own screens: system, station, line, direction (TransitSetupActivity).
      if (auto page = makeTransitSetupPage(renderer, mappedInput, tr(STR_COSMOS_SETTINGS_TITLE))) {
        startActivityForResult(std::move(page), [this](const ActivityResult&) {
          {
            RenderLock lock(*this);
            settings_ = store::settings();
          }
          requestUpdate();
        });
      } else {
        LOG_ERR("COSMOS", "Cannot open the transit set-up");
      }
      return;
    case HitBirthDate:
      openPicker(false);
      break;
    case HitBirthTime:
      openPicker(true);
      break;
    case HitBirthCity:
      typeText(tr(STR_COSMOS_BIRTH_CITY_PROMPT), settings_.birth.city, sizeof(settings_.birth.city) - 1, false,
               TextBirthCity);
      return;
    case HitKey:
      chooseKey();
      break;
    case HitFooter: {
      RenderLock lock(*this);
      page_ = (page_ + 1) % kPages;
      break;
    }
    case HitCalendars:
      if (auto page = calendar::makeSettingsPage(renderer, mappedInput, tr(STR_COSMOS_SETTINGS_TITLE))) {
        startActivityForResult(std::move(page), [this](const ActivityResult&) { requestUpdate(); });
      } else {
        LOG_ERR("COSMOS", "Cannot open the calendar settings");
      }
      return;
    case HitPickerPlus:
    case HitPickerMinus:
      adjustPicker(hit.value, hit.id == HitPickerPlus ? 1 : -1);
      break;
    case HitPickerUnknown: {
      RenderLock lock(*this);
      picker_.unknown = !picker_.unknown;
      break;
    }
    case HitPickerCancel: {
      RenderLock lock(*this);
      picker_.active = false;
      break;
    }
    case HitPickerSave:
      savePicker();
      break;
    default:
      return;
  }
  requestUpdate();
}

void CosmosSettingsActivity::loop() {
  if (popup_.isActive()) {
    popup_.handleInput(mappedInput, [this] { requestUpdate(); });
    return;
  }
  // Follow-ups of a pop-up, opened once its callback has returned.
  if (pendingKeyboardKey_) {
    pendingKeyboardKey_ = false;
    typeText(tr(STR_COSMOS_KEY_PROMPT), "", 128, true, TextKey);
    return;
  }
  if (pendingMessage_) {
    pendingMessage_ = false;
    const char* options[1] = {tr(STR_DONE)};
    popup_.showMessage(tr(STR_COSMOS_KEY), tr(STR_COSMOS_KEY_NOT_SAVED), options, 1, 0, [](int) {});
    requestUpdate();
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (picker_.active) {
      {
        RenderLock lock(*this);
        picker_.active = false;
      }
      requestUpdate();
      return;
    }
    finish();
    return;
  }
  if (ui::focusShown() && keys()) return;
  if (!picker_.active && !ui::focusShown()) {
    // Screens: a vertical swipe or the side buttons (keys alone: keys()).
    int page = page_;
    const auto swipe = mappedInput.wasSwipe();
    if (swipe == MappedInputManager::SwipeDir::Up) page = std::min(page + 1, kPages - 1);
    if (swipe == MappedInputManager::SwipeDir::Down) page = std::max(page - 1, 0);
    ButtonNavigator::onNextPress([&] { page = std::min(page + 1, kPages - 1); });
    ButtonNavigator::onPreviousPress([&] { page = std::max(page - 1, 0); });
    if (page != page_) {
      {
        RenderLock lock(*this);
        page_ = page;
      }
      requestUpdate();
      return;
    }
  }
  int tx = 0;
  int ty = 0;
  if (!mappedInput.wasScreenTapped(tx, ty)) return;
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
  // While the editor is open only its own targets answer.
  if (picker_.active && hit.id < HitPickerPlus) return;
  if (hit.id == HitPickerBox) return;
  haptic_feedback::touchAction();
  onTap(hit);
}

// --- 8a: the keys (a reader without a touchscreen) ------------------------------------------------------------------

bool CosmosSettingsActivity::skipTarget(const ui::Hit& hit, const void* ctx) {
  const auto* self = static_cast<const CosmosSettingsActivity*>(ctx);
  // The footer (the keys turn the screens), the editor's backdrop, the page under the editor, and the units
  // control's second segment (the control is one target: Left/Right choose).
  if (hit.id == HitFooter || hit.id == HitPickerBox) return true;
  if (self->picker_.active && hit.id < HitPickerPlus) return true;
  return hit.id == HitUnits && hit.value != 0;
}

bool CosmosSettingsActivity::keys() {
  bool onUnits = false;
  bool picker = false;
  {
    RenderLock lock(*this);
    ui::Hit hit{};
    onUnits = focus_.focus().current(hit) && hit.id == HitUnits;
    picker = picker_.active;
  }
  static constexpr int kPageCount = kPages;
  const ui::FocusPass p = focus_.pass(mappedInput, hits_, !onUnits, picker ? nullptr : &page_, &kPageCount);
  const int16_t units = settings_.units == 'C' ? 1 : 0;
  switch (p.kind) {
    case ui::FocusPass::Kind::Moved:
      requestUpdate();
      return true;
    case ui::FocusPass::Kind::Side: {
      // The units: the option on that side of the chosen one (right to left the first is at the right).
      const int target = units + p.step;
      if (onUnits && (target == 0 || target == 1) && target != units) {
        onTap(ui::Hit{0, 0, 0, 0, HitUnits, static_cast<int16_t>(target)});
      }
      return true;
    }
    case ui::FocusPass::Kind::Tap:
      // Confirm on the units takes the other one, as a tap on it does.
      onTap(p.hit.id == HitUnits ? ui::Hit{0, 0, 0, 0, HitUnits, static_cast<int16_t>(1 - units)} : p.hit);
      return true;
    case ui::FocusPass::Kind::Back:
    case ui::FocusPass::Kind::None:
      break;
  }
  return false;
}

// --- Drawing ----------------------------------------------------------------------------------------------------

void CosmosSettingsActivity::drawPage0(int y) {
  const GfxRenderer& r = renderer;
  const int w = ui::contentW();
  const int h = rowHeight();
  char value[96];

  y = ui::sectionLabel(r, y, 16, 4, tr(STR_COSMOS_SEC_LOCATION));
  if (!settings_.location[0]) {
    snprintf(value, sizeof(value), "%s", tr(STR_COSMOS_NOT_SET));
  } else if (placeName_[0] && strcmp(placeName_, settings_.location) != 0) {
    snprintf(value, sizeof(value), "%s%s%s", settings_.location, kDot, placeName_);
  } else {
    snprintf(value, sizeof(value), "%s", settings_.location);
  }
  ui::valueRow(r, y, h, tr(STR_COSMOS_CITY), value, true);
  hits_.add(ui::kSide, y, w, h, HitCity);
  y += h;
  {
    const int rowH = std::max(60, h);
    const Face lf = face::rowLabel();
    ui::textFrom(r, lf, ui::kSide, baseline(lf, y + (rowH - lineBox(lf)) / 2), tr(STR_COSMOS_UNITS), kInk, 180);
    const char* labels[2] = {tr(STR_COSMOS_FAHRENHEIT), tr(STR_COSMOS_CELSIUS)};
    const int segW = 160;
    const int sx = ui::mx(ui::contentRight() - segW, segW);
    int segX[3];
    ui::segmented(r, sx, y + (rowH - 44) / 2, segW, 44, labels, 2, settings_.units == 'C' ? 1 : 0, face::bodyStrong(),
                  segX);
    ringBoxes_.add(sx - ui::kFocusOut, y + (rowH - 44) / 2 - ui::kFocusOut, segW + 2 * ui::kFocusOut,
                   44 + 2 * ui::kFocusOut, HitUnits, 0);
    for (int k = 0; k < 2; ++k) {
      int kx = 0;
      int kw = 0;
      ui::segmentSpan(segX, 2, k, kx, kw);
      hits_.add(kx, y, kw, rowH, HitUnits, k);
    }
    y += rowH;
  }

  // Transit: one row that leads to the stops' own screens.
  y = ui::sectionLabel(r, y, 24, 4, tr(STR_COSMOS_SEC_STOPS));
  {
    const Stop& first = settings_.stops[0];
    const Stop& second = settings_.stops[1];
    const Stop* shown = first.configured() ? &first : second.configured() ? &second : nullptr;
    snprintf(value, sizeof(value), "%s", shown ? (shown->name[0] ? shown->name : shown->id) : tr(STR_CF_TILE_NOT_YET));
    ui::valueRow(r, y, h, tr(STR_TRANSIT_STOPS), value, false);
    hits_.add(ui::kSide, y, w, h, HitStops);
    y += h;
  }

  // The calendar settings: a row of its own, set off from the stop's rows (a label over it would say the same word).
  y += 18;
  hairline(r, ui::kSide, y - 1, w);
  ui::chevronRow(r, y, h, tr(STR_CAL_CALENDARS), nullptr, true);
  hits_.add(ui::kSide, y, w, h, HitCalendars);
  y += h;
}

void CosmosSettingsActivity::drawPage1(int y) {
  const GfxRenderer& r = renderer;
  const int w = ui::contentW();
  const int h = rowHeight();
  char value[96];
  const auto& b = settings_.birth;

  y = ui::sectionLabel(r, y, 16, 4, tr(STR_COSMOS_SEC_ASTROLOGY));
  if (b.year != 0 && b.month >= 1 && b.month <= 12) {
    snprintf(value, sizeof(value), "%u %s %u", b.day, monthName(b.month), b.year);
  } else {
    snprintf(value, sizeof(value), "%s", tr(STR_COSMOS_NOT_SET));
  }
  ui::valueRow(r, y, h, tr(STR_COSMOS_BIRTH_DATE), value, true);
  hits_.add(ui::kSide, y, w, h, HitBirthDate);
  y += h;
  if (b.year == 0) {
    snprintf(value, sizeof(value), "%s", tr(STR_COSMOS_NOT_SET));
  } else if (b.hour < 0) {
    snprintf(value, sizeof(value), "%s", tr(STR_COSMOS_TIME_UNKNOWN));
  } else {
    timeText(b.hour, b.minute, value, sizeof(value));
  }
  ui::valueRow(r, y, h, tr(STR_COSMOS_BIRTH_TIME), value, true);
  hits_.add(ui::kSide, y, w, h, HitBirthTime);
  y += h;
  ui::valueRow(r, y, h, tr(STR_COSMOS_BIRTH_CITY), b.city[0] ? b.city : tr(STR_COSMOS_NOT_SET), true);
  hits_.add(ui::kSide, y, w, h, HitBirthCity);
  y += h;
  // The key, last, with the address to get one under it.
  if (haveKey_) {
    snprintf(value, sizeof(value), tr(STR_COSMOS_KEY_SAVED_FORMAT), keyTail_);
  } else {
    snprintf(value, sizeof(value), "%s", tr(STR_COSMOS_NOT_SET));
  }
  ui::valueRow(r, y, h, tr(STR_COSMOS_KEY), value, false);
  hits_.add(ui::kSide, y, w, h, HitKey);
  y += h;
  const Face nf = face::note();
  // Wrapped, so the address is whole. The key is long to type here: the Set-up web page takes it pasted.
  const int noteStep = lineBox(nf) + 2;
  y += 2 + noteStep * paragraph(r, nf, ui::kSide, baseline(nf, y + 2), w, noteStep, tr(STR_COSMOS_KEY_SIGNUP), 2);
  y += noteStep * paragraph(r, nf, ui::kSide, baseline(nf, y), w, noteStep, tr(STR_COSMOS_KEY_WEB), 3);
  // 6p: what the readings are and where the birth details go, at the foot of the page over the footer (straight
  // under the key's notes where those reach down that far). Wrapped whole: as many lines as they take.
  constexpr int kFootLines = 6;
  const char* disclaimer = tr(STR_COSMOS_DISCLAIMER);
  const char* dataNote = tr(STR_COSMOS_DATA_NOTE);
  const int footLines = static_cast<int>(r.wrappedText(nf.id, disclaimer, w, kFootLines, nf.style).size() +
                                         r.wrappedText(nf.id, dataNote, w, kFootLines, nf.style).size());
  y = std::max(y + 14, ui::footerTop() - 10 - footLines * noteStep);
  y += noteStep * paragraph(r, nf, ui::kSide, baseline(nf, y), w, noteStep, disclaimer, kFootLines);
  paragraph(r, nf, ui::kSide, baseline(nf, y), w, noteStep, dataNote, kFootLines);
}

void CosmosSettingsActivity::drawPicker() {
  const GfxRenderer& r = renderer;
  const int x = ui::kSide;
  const int w = ui::contentW();
  const int inner = 20;
  const Face tf = face::cardTitle();
  const Face lf = face::label();
  const Face vf = face::rowTitle();
  const int gap = 12;
  const int colW = (w - 2 * inner - 2 * gap) / 3;
  const int btnH = 48;
  const int boxH = std::max(56, lineBox(vf) + 24);
  const int unknownH = picker_.time ? 56 : 0;
  const int height = 2 + 18 + lineBox(tf) + 16 + lineBox(lf) + 6 + btnH + boxH + btnH + 20 + unknownH +
                     (picker_.time ? 16 : 0) + btnH + 20 + 2;
  // The page under the title (its rows and footer) gives way to the editor: a framed box just under the title.
  // Taps anywhere but on its targets do nothing; Back or Cancel closes it.
  const int top = kTitleBottom + 14;
  r.fillRect(0, kTitleBottom, ui::screenW(), ui::screenH() - kTitleBottom, false);
  frame(r, x, top, w, height, 2);
  hits_.add(0, 0, ui::screenW(), ui::screenH(), HitPickerBox);

  int y = top + 2 + 18;
  ui::textFrom(r, tf, x + inner, baseline(tf, y),
               I18N.get(picker_.time ? StrId::STR_COSMOS_BIRTH_TIME : StrId::STR_COSMOS_BIRTH_DATE), kInk,
               w - 2 * inner);
  y += lineBox(tf) + 16;
  static const StrId kDateLabels[3] = {StrId::STR_COSMOS_DAY, StrId::STR_COSMOS_MONTH, StrId::STR_COSMOS_YEAR};
  static const StrId kTimeLabels[3] = {StrId::STR_COSMOS_HOUR, StrId::STR_COSMOS_MINUTE, StrId::STR_COSMOS_AM};
  const bool dim = picker_.time && picker_.unknown;
  for (int i = 0; i < 3; ++i) {
    // Right to left the date's columns read day, month, year from the right; a time keeps its hour before its
    // minute, AM/PM at their left (ui::pickerColumn). Each column's label, buttons and taps go with it.
    const int cx = x + inner + ui::pickerColumn(i, picker_.time, rtl()) * (colW + gap);
    if (!(picker_.time && i == 2)) {
      char up[96];
      upper(I18N.get(picker_.time ? kTimeLabels[i] : kDateLabels[i]), up, sizeof(up));
      textCenter(r, lf, cx + colW / 2, baseline(lf, y), up, kGrey, colW);
    }
    int by = y + lineBox(lf) + 6;
    // + above, the value, - below; each a 44 px or taller target.
    frame(r, cx, by, colW, btnH, 2);
    stroke(r, cx + colW / 2 - 9, by + btnH / 2, cx + colW / 2 + 9, by + btnH / 2, 3);
    stroke(r, cx + colW / 2, by + btnH / 2 - 9, cx + colW / 2, by + btnH / 2 + 9, 3);
    hits_.add(cx, by, colW, btnH, HitPickerPlus, i);
    ringBoxes_.add(cx + 3, by + 3, colW - 6, btnH - 6, HitPickerPlus, i);  // the keys' ring, inside the touching cells
    by += btnH;
    frame(r, cx, by - 2, colW, boxH + 4, 2);
    char value[16];
    if (picker_.time) {
      if (dim) {
        snprintf(value, sizeof(value), "%s", kDash);
      } else if (i == 2) {
        snprintf(value, sizeof(value), "%s", picker_.values[2] ? tr(STR_COSMOS_PM) : tr(STR_COSMOS_AM));
      } else {
        snprintf(value, sizeof(value), i == 1 ? "%02d" : "%d", picker_.values[i]);
      }
    } else if (i == 1) {
      snprintf(value, sizeof(value), "%s", monthName(picker_.values[1]));
    } else {
      snprintf(value, sizeof(value), "%d", picker_.values[i]);
    }
    textCenter(r, vf, cx + colW / 2, baseline(vf, by + (boxH - lineBox(vf)) / 2), value, kInk, colW - 8);
    by += boxH;
    frame(r, cx, by, colW, btnH, 2);
    stroke(r, cx + colW / 2 - 9, by + btnH / 2, cx + colW / 2 + 9, by + btnH / 2, 3);
    hits_.add(cx, by, colW, btnH, HitPickerMinus, i);
    ringBoxes_.add(cx + 3, by + 3, colW - 6, btnH - 6, HitPickerMinus, i);  // the keys' ring, inside the touching cells
  }
  y += lineBox(lf) + 6 + btnH + boxH + btnH + 20;
  if (picker_.time) {
    // "I don't know": a switch row inside the box.
    const Face rf = face::rowLabel();
    ui::textFrom(r, rf, x + inner, baseline(rf, y + (unknownH - lineBox(rf)) / 2), tr(STR_COSMOS_TIME_UNKNOWN), kInk,
                 w - 2 * inner - 56);
    ui::switchBox(r, ui::mx(x + w - inner - 44, 44), y + (unknownH - 24) / 2, picker_.unknown);
    hits_.add(x + inner, y, w - 2 * inner, unknownH, HitPickerUnknown);
    y += unknownH + 16;
  }
  const int bw = (w - 2 * inner - gap) / 2;
  // Right to left Cancel is at the right and Save at the left.
  const int cancelX = ui::mx(x + inner, bw);
  const int saveX = ui::mx(x + inner + bw + gap, bw);
  ui::button(r, cancelX, y, bw, btnH, tr(STR_CANCEL));
  hits_.add(cancelX, y, bw, btnH, HitPickerCancel);
  ui::button(r, saveX, y, bw, btnH, tr(STR_COSMOS_SAVE), true);
  hits_.add(saveX, y, bw, btnH, HitPickerSave);
}

void CosmosSettingsActivity::render(RenderLock&&) {
  // Keys (8a): under a popup the page is drawn again without its ring, so that only the popup's shows (as the Library
  // and Settings do).
  const bool keysUnderPopup = ui::focusShown() && popup_.isActive();
  if (!keysUnderPopup && popup_.processRender(renderer, mappedInput)) return;
  renderer.clearScreen();
  hits_.clear();
  ringBoxes_.clear();
  ui::statusBar(renderer);
  // 6p: opened for one screen, the title is that screen's, not "Home widgets": the place page is the Weather app's
  // set-up, so it has the app's name (the word on its tile); the other is the sign's.
  const char* title = !pageTitles_ ? tr(STR_COSMOS_SETTINGS_TITLE)
                      : page_ == 0 ? tr(STR_CF_TILE_WEATHER)
                                   : tr(STR_CF_TILE_SIGN);
  const int y = ui::pageHeader(renderer, ui::kBackTop, backLabel_ ? backLabel_ : tr(STR_CAT_DISPLAY), title);
  if (page_ == 0) {
    drawPage0(y);
  } else {
    drawPage1(y);
  }
  ui::pageFooter(renderer, page_, kPages, page_ + 1 < kPages ? tr(STR_CF_MORE_SETTINGS) : tr(STR_CF_FIRST_PAGE));
  hits_.add(ui::mx(ui::screenW() / 2, ui::screenW() / 2), ui::footerTop() + 2, ui::screenW() / 2, 52, HitFooter);
  if (picker_.active) drawPicker();
  // The keys: the ring goes into the editor when it opens and back to its row when it closes.
  if (picker_.active != pickerShown_) {
    pickerShown_ = picker_.active;
    if (pickerShown_) {
      pickerTime_ = picker_.time;
      focus_.focus().reset();
    } else {
      focus_.focus().focusOn(pickerTime_ ? HitBirthTime : HitBirthDate, 0);
    }
  }
  if (keysUnderPopup) {
    popup_.processRender(renderer, mappedInput);
    return;
  }
  focus_.ring(renderer, hits_, &ringBoxes_);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

}  // namespace cf::cosmos

#endif  // CROSSFADE_AUDIO
