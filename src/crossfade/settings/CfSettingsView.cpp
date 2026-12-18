#include "CfSettingsView.h"

#if CROSSFADE_AUDIO

#include <BlePageTurner.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalFrontlight.h>
#include <I18n.h>
#include <KOReaderCredentialStore.h>
#include <WiFi.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "CfAudioStatus.h"
#include "CfPaginate.h"
#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "WifiCredentialStore.h"
#include "crossfade/about/CfAboutText.h"
#include "crossfade/about/CfVersion.h"
#include "activities/settings/SettingsActivity.h"
#include "audio/AudioDevice.h"
#include "fontIds.h"
#include "util/ButtonNavigator.h"
#include "util/SlideSwitch.h"
#if CROSSFADE_AUDIO_LE
#include "audio/LeAudioLink.h"
#include "leaudio/LeAudioRadio.h"
#endif

namespace cf::settings {

namespace {

constexpr auto NONE = StrId::STR_NONE_OPT;

enum class Kind : uint8_t { Auto, Segmented, Card, Bar, LightSwitch };

// One named row of a CrossFade page. Rows are found by their settings key or, for action rows, by their action.
// page End hides a row (the Controls group screens, whose rows this layout lists on one page). A setting may be
// named on two pages (Night mode: Display and Reader); each page uses its own entry.
struct Spec {
  SettingsSection page;
  StrId heading;  // the section label above it; NONE = the section of the row before
  const char* key;
  SettingAction action;
  StrId label;  // the mock-up's shorter label; NONE = the firmware's own
  Kind kind;
  StrId subtitle;
};

using S = SettingsSection;
using A = SettingAction;
using K = Kind;

// clang-format off
constexpr Spec kSpecs[] = {
    // General (Settings-General): Device, Clock, About.
    {S::General, StrId::STR_CF_SEC_DEVICE, nullptr, A::Language, NONE, K::Auto, NONE},
    {S::General, NONE, "sleepTimeoutMinutes", A::None, StrId::STR_CF_SLEEP_AFTER, K::Auto, NONE},
    {S::General, NONE, "quickResumeSleepScreen", A::None, StrId::STR_CF_QUICK_RESUME, K::Auto, NONE},
    {S::General, NONE, nullptr, A::KeyboardLayouts, NONE, K::Auto, NONE},
    {S::General, StrId::STR_CLOCK, nullptr, A::ClockSettings, StrId::STR_CF_TIME_ZONE, K::Auto, NONE},
    {S::General, NONE, "clockFormat", A::None, StrId::STR_CF_CLOCK_FORMAT, K::Segmented, NONE},
    {S::General, NONE, "clockShowHeader", A::None, StrId::STR_CF_SHOW_CLOCK, K::Auto, NONE},
    // About: "Device info" with CrossFade's version at the right (the mark, the whole version and the note head the
    // Device info page it opens), then the update rows where the reader offers them.
    {S::General, StrId::STR_ABOUT, nullptr, A::About, StrId::STR_CF_DEVICE_INFO, K::Auto, NONE},
    {S::General, NONE, nullptr, A::CheckForUpdates, NONE, K::Auto, NONE},
    {S::General, NONE, nullptr, A::SdFirmwareUpdate, NONE, K::Auto, NONE},
    // Display (Apps-Display-*): Screen, Home, Light, Sleep screen.
    {S::Display, StrId::STR_CF_SEC_SCREEN, "cfHomeTheme", A::None, StrId::STR_CF_HOME_THEME, K::Segmented, NONE},
    {S::Display, NONE, "cfTextSize", A::None, StrId::STR_CF_TEXT_SIZE, K::Segmented, NONE},
    {S::Display, NONE, "screenInverted", A::None, StrId::STR_CF_NIGHT_MODE, K::Auto, NONE},
    {S::Display, NONE, "refreshFrequency", A::None, StrId::STR_CF_REFRESH_FREQUENCY, K::Auto, NONE},
    {S::Display, NONE, "hideBatteryPercentage", A::None, StrId::STR_CF_HIDE_BATTERY, K::Auto, NONE},
    {S::Display, NONE, "fadingFix", A::None, NONE, K::Auto, NONE},
    // Home: the theme's own row where it has one, and App set-up on every theme. Each names the heading, so the
    // first one a theme shows starts the section.
    {S::Display, StrId::STR_CF_HOME, nullptr, A::HomeTiles, NONE, K::Auto, NONE},
    {S::Display, StrId::STR_CF_HOME, nullptr, A::HomeIndex, NONE, K::Auto, NONE},
    {S::Display, StrId::STR_CF_HOME, nullptr, A::AppSetup, NONE, K::Auto, NONE},
    {S::Display, StrId::STR_CF_SEC_LIGHT, "frontlightOn", A::None, StrId::STR_CF_FRONT_LIGHT, K::LightSwitch, NONE},
    {S::Display, NONE, "frontlightBrightness", A::None, StrId::STR_BRIGHTNESS, K::Bar, NONE},
    {S::Display, NONE, "frontlightWarmth", A::None, StrId::STR_WARMTH, K::Bar, NONE},
    {S::Display, NONE, "frontlightSchedule", A::None, StrId::STR_CF_LIGHT_SCHEDULE, K::Auto, NONE},
    {S::Display, NONE, "frontlightRestoreOnWake", A::None, StrId::STR_CF_RESTORE_LIGHT, K::Auto, NONE},
    {S::Display, StrId::STR_CF_SEC_SLEEP_SCREEN, "sleepScreen", A::None, StrId::STR_CF_SLEEP_SHOW, K::Auto, NONE},
    {S::Display, NONE, "sleepTilesLayout", A::None, StrId::STR_LAYOUT, K::Auto, NONE},  // with Tiles only
    {S::Display, NONE, "sleepScreenCoverMode", A::None, StrId::STR_CF_COVER_FIT, K::Auto, NONE},
    {S::Display, NONE, "sleepScreenCoverFilter", A::None, StrId::STR_CF_COVER_FILTER, K::Auto, NONE},
    // Reader (Settings-Reader): Text, Page, then the rest on the next screen.
    {S::Reader, StrId::STR_CF_SEC_TEXT, "fontFamily", A::None, StrId::STR_CF_FONT, K::Auto, NONE},
    {S::Reader, NONE, "fontSize", A::None, StrId::STR_CF_SIZE, K::Auto, NONE},
    {S::Reader, NONE, "lineHeight", A::None, StrId::STR_LINE_SPACING, K::Auto, NONE},
    {S::Reader, NONE, "screenMargin", A::None, StrId::STR_CF_MARGINS, K::Auto, NONE},
    {S::Reader, NONE, "paragraphAlignment", A::None, StrId::STR_CF_ALIGNMENT, K::Auto, NONE},
    {S::Reader, NONE, "hyphenationEnabled", A::None, NONE, K::Auto, NONE},
    {S::Reader, NONE, nullptr, A::TextSettings, StrId::STR_CF_MORE_TEXT_SETTINGS, K::Auto, NONE},
    {S::Reader, StrId::STR_CF_SEC_PAGE, "orientation", A::None, StrId::STR_CF_ORIENTATION, K::Auto, NONE},
    {S::Reader, NONE, "autoPageTurn", A::None, NONE, K::Auto, NONE},
    {S::Reader, NONE, "screenInverted", A::None, NONE, K::Auto, NONE},  // also on Display
    {S::Reader, NONE, "imageRendering", A::None, NONE, K::Auto, NONE},
    {S::Reader, NONE, nullptr, A::CustomiseStatusBar, StrId::STR_CF_STATUS_BAR, K::Auto, NONE},
    // More: each names the heading, so the first one shown starts the section (the dictionary rows only show with a
    // dictionary on the card, the last two not with a book open).
    {S::Reader, StrId::STR_CF_SEC_MORE, "dictionaryName", A::None, NONE, K::Auto, NONE},
    {S::Reader, StrId::STR_CF_SEC_MORE, "vocabularyHistoryEnabled", A::None, NONE, K::Auto, NONE},
    {S::Reader, StrId::STR_CF_SEC_MORE, nullptr, A::DownloadFonts, NONE, K::Auto, NONE},
    {S::Reader, StrId::STR_CF_SEC_MORE, nullptr, A::ClearCache, NONE, K::Auto, NONE},
    // Controls (Settings-Controls): Touch, Buttons, Feedback, Bluetooth page turner, on one page.
    {S::Controls, StrId::STR_CF_SEC_TOUCH, "touchReaderControls", A::None, StrId::STR_CF_TOUCH_TURNS, K::Auto, NONE},
    {S::Controls, NONE, "pageTurnGesture", A::None, StrId::STR_CF_NEXT_PAGE, K::Auto, NONE},
    {S::Controls, NONE, "previousPageGesture", A::None, StrId::STR_CF_PREVIOUS_PAGE, K::Auto, NONE},
    {S::Controls, NONE, "tapForReaderMenu", A::None, StrId::STR_CF_OPEN_READER_MENU, K::Auto, NONE},
    {S::Controls, NONE, "tiltPageTurn", A::None, StrId::STR_CF_TILT, K::Auto, NONE},
    {S::Controls, StrId::STR_CF_SEC_BUTTONS, "longPressButtonBehavior", A::None, StrId::STR_CF_LONG_PRESS, K::Auto, NONE},
    {S::Controls, NONE, "sideButtonLayout", A::None, NONE, K::Auto, NONE},
    {S::Controls, NONE, "sideButtonFollowOrientation", A::None, StrId::STR_CF_SIDE_FOLLOW, K::Auto, NONE},
    {S::Controls, NONE, "frontButtonFollowOrientation", A::None, NONE, K::Auto, NONE},
    {S::Controls, NONE, "longPressMenuFunction", A::None, NONE, K::Auto, NONE},
    {S::Controls, NONE, "shortPwrBtn", A::None, NONE, K::Auto, NONE},
    {S::Controls, NONE, "doublePwrBtn", A::None, NONE, K::Auto, NONE},
    {S::Controls, NONE, "pwrBtnFootnoteBack", A::None, NONE, K::Auto, NONE},
    {S::Controls, NONE, "backShortToFileBrowser", A::None, NONE, K::Auto, NONE},
    {S::Controls, NONE, "slideSwitchAction", A::None, NONE, K::Auto, NONE},
    {S::Controls, NONE, nullptr, A::HomeButton, NONE, K::Auto, NONE},
    {S::Controls, StrId::STR_CF_SEC_FEEDBACK, "vibration", A::None, StrId::STR_CF_HAPTIC, K::Auto, NONE},
    {S::Controls, NONE, "hapticIntensity", A::None, StrId::STR_CF_HAPTIC_STRENGTH, K::Auto, NONE},
    {S::Controls, StrId::STR_BT_PAGE_TURNER, nullptr, A::Bluetooth, StrId::STR_CF_PAGE_TURNER, K::Auto, NONE},
    {S::End, NONE, nullptr, A::ControlsPower, NONE, K::Auto, NONE},
    {S::End, NONE, nullptr, A::ControlsFront, NONE, K::Auto, NONE},
    {S::End, NONE, nullptr, A::ControlsSide, NONE, K::Auto, NONE},
    {S::End, NONE, nullptr, A::ControlsTouch, NONE, K::Auto, NONE},
    // Library (Settings-Library): Books, Home carousel, Files, Plugins.
    {S::Library, StrId::STR_CF_SEC_BOOKS, "libraryUseMetadata", A::None, StrId::STR_CF_USE_DETAILS, K::Auto,
     StrId::STR_CF_USE_DETAILS_NOTE},
    {S::Library, NONE, "moveFinishedToReadFolder", A::None, StrId::STR_CF_MOVE_FINISHED, K::Auto,
     StrId::STR_CF_MOVE_FINISHED_NOTE},
    {S::Library, NONE, "removeReadBooksFromRecents", A::None, StrId::STR_CF_DROP_FINISHED, K::Auto,
     StrId::STR_CF_DROP_FINISHED_NOTE},
    {S::Library, NONE, "libraryRecentOpenedOnly", A::None, NONE, K::Auto, NONE},
    {S::Library, NONE, nullptr, A::RefreshLibrary, NONE, K::Auto, NONE},
    {S::Library, StrId::STR_CF_HOME_CAROUSEL, "homeCarousel", A::None, StrId::STR_CF_SHOW, K::Segmented, NONE},
    {S::Library, StrId::STR_CF_SEC_FILES, "showHiddenFiles", A::None, StrId::STR_CF_SHOW_HIDDEN, K::Auto, NONE},
    {S::Library, NONE, "showFileExtensions", A::None, StrId::STR_CF_SHOW_EXTENSIONS, K::Auto, NONE},
    {S::Library, StrId::STR_PLUGINS, nullptr, A::Plugins, StrId::STR_CF_ALLOW_PLUGINS, K::Auto, NONE},
    // Network (Settings-Network): Wi-Fi, Sync, Catalogs.
    {S::Network, StrId::STR_CF_SEC_WIFI, nullptr, A::Network, NONE, K::Card, NONE},
    {S::Network, StrId::STR_CF_SEC_SYNC, nullptr, A::KOReaderSync, StrId::STR_CF_POSITION_SYNC, K::Auto, NONE},
    {S::Network, StrId::STR_CF_SEC_CATALOGS, nullptr, A::OPDSBrowser, StrId::STR_CF_ONLINE_CATALOGS, K::Auto, NONE},
    {S::Network, NONE, "opdsFilenameFormat", A::None, StrId::STR_CF_FILE_NAMES, K::Auto, NONE},
};
// clang-format on
constexpr int kSpecCount = sizeof(kSpecs) / sizeof(kSpecs[0]);

bool matches(const Spec& spec, const SettingInfo& s) {
  if (spec.key) return s.key && strcmp(s.key, spec.key) == 0;
  return s.type == SettingType::ACTION && s.action == spec.action;
}

// The entry naming s on `page`, else its first entry on another page; -1 when none names it.
int specIndex(const SettingInfo& s, const SettingsSection page) {
  int elsewhere = -1;
  for (int i = 0; i < kSpecCount; ++i) {
    if (!matches(kSpecs[i], s)) continue;
    if (kSpecs[i].page == page) return i;
    if (elsewhere < 0) elsewhere = i;
  }
  return elsewhere;
}

// The Home theme's own rows: "Home tiles" belongs to the Tiles theme, "Home index" to the Index theme. A row of
// another theme is not shown. ("App set-up" is on every theme.)
bool actionForTheme(const SettingAction action) {
  const uint8_t theme = SETTINGS.cfHomeTheme;
  if (action == A::HomeTiles) return theme == CrossPointSettings::CF_HOME_TILES;
  if (action == A::HomeIndex) return theme == CrossPointSettings::CF_HOME_INDEX;
  return true;
}

// Rows pulled onto a page from elsewhere follow the board as their own screens would.
bool allowedHere(const Spec& spec) {
  if (!spec.key) return actionForTheme(spec.action);
  if (strcmp(spec.key, "frontlightOn") == 0 || strcmp(spec.key, "frontlightBrightness") == 0 ||
      strcmp(spec.key, "frontlightSchedule") == 0)
    return Frontlight.present();
  if (strcmp(spec.key, "frontlightWarmth") == 0) return Frontlight.present() && Frontlight.hasColorTemperature();
  // The Tiles sleep screen's layout, under Tiles only (as SettingsActivity's showOnDevice()).
  if (strcmp(spec.key, "sleepTilesLayout") == 0) {
    return SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::TILES;
  }
  if (strcmp(spec.key, "pwrBtnFootnoteBack") == 0) {
    return SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::FOOTNOTES ||
           (CrossPointSettings::hasPowerDoubleClick() && SETTINGS.doublePwrBtn == CrossPointSettings::FOOTNOTES);
  }
  return true;
}

// Action rows a page shows that another section makes.
bool actionRow(const SettingAction action, SettingInfo& out) {
  switch (action) {
    case A::Bluetooth:
      if (!bleturner::status().compiledIn) return false;
      out = SettingInfo::Action(StrId::STR_BT_PAGE_TURNER, action);
      return true;
    case A::Plugins:
      out = SettingInfo::Action(StrId::STR_PLUGINS, action);
      return true;
    case A::HomeTiles:
      out = SettingInfo::Action(StrId::STR_CF_HOME_TILES, action);
      return true;
    case A::HomeIndex:
      out = SettingInfo::Action(StrId::STR_CF_HOME_INDEX_PAGE, action);
      return true;
    case A::ClockSettings:
      if (!halClock.isAvailable()) return false;
      out = SettingInfo::Action(StrId::STR_CLOCK, action);
      return true;
    default:
      return false;
  }
}

bool isCheckbox(const SettingInfo& s) {
  const auto labels = s.enumLabels();
  return s.type == SettingType::TOGGLE ||
         (s.type == SettingType::ENUM && s.enumStringValues.empty() && labels.size() == 2 &&
          labels[0] == StrId::STR_STATE_OFF && labels[1] == StrId::STR_STATE_ON);
}

int currentValue(const SettingInfo& s) {
  if (s.valuePtr) return SETTINGS.*(s.valuePtr);
  if (s.valueGetter) return s.valueGetter();
  return 0;
}

const char* optionLabel(const SettingInfo& s, const int i) {
  if (!s.enumStringValues.empty()) return i < static_cast<int>(s.enumStringValues.size()) ? s.enumStringValues[i].c_str() : "";
  const auto labels = s.enumLabels();
  return i < static_cast<int>(labels.size()) ? I18N.get(labels[i]) : "";
}

int optionCount(const SettingInfo& s) {
  return s.enumStringValues.empty() ? static_cast<int>(s.enumLabels().size())
                                    : static_cast<int>(s.enumStringValues.size());
}

// A segmented control's height and its row's, from the segment face's line box (44 and 60 at 6l's sizes).
int segmentH() { return std::max(44, lineBox(face::bodyStrong()) + 16); }
int segmentRowH() { return std::max(60, segmentH() + 16); }
// The label column of a segmented row and of a level row: the row label face's share of the content width.
int segmentLabelW() { return ui::contentW() - (ui::contentW() * 13) / 24; }

// What one row looks like, worked out from its setting and spec.
struct RowLook {
  Kind kind = Kind::Auto;
  const char* label = "";
  const char* subtitle = nullptr;
  StrId heading = NONE;
  bool startsSection = false;
  int height = 50;
};

char dynSubtitle[64];

const char* dynamicSubtitle(const SettingInfo& s) {
  if (s.type != SettingType::ACTION) return nullptr;
  if (s.action == A::Bluetooth) {
#if CROSSFADE_AUDIO_LE
    if (leaudio::radioClaimed()) return tr(STR_CF_PAGE_TURNER_OFF_EARBUDS);
#endif
    return nullptr;
  }
  if (s.action == A::KOReaderSync) return KOREADER_STORE.hasCredentials() ? tr(STR_CF_SET_UP) : tr(STR_CF_NOT_SET_UP);
  (void)dynSubtitle;
  return nullptr;
}

// A row's value: the firmware's, or for "Device info" CrossFade's version, short (CfAboutText.h shortVersion).
char aboutVersion[24];
const char* rowValue(const SettingInfo& s, const std::vector<std::string>& values, const int i) {
  if (s.type == SettingType::ACTION && s.action == A::About) {
    return about::shortVersion(about::crossfadeVersion(), aboutVersion, sizeof(aboutVersion));
  }
  return i < static_cast<int>(values.size()) && !values[i].empty() ? values[i].c_str() : nullptr;
}

int cardHeight(const GfxRenderer& r, const SettingInfo&) {
  int btn = 0;
  // Wi-Fi: the card and the note under it.
  return ui::card(r, 0, tr(STR_CF_NO_NETWORK), tr(STR_STATE_OFF), tr(STR_CF_WIFI_CARD_NOTE), tr(STR_CF_CHOOSE_NETWORK),
                  btn, true) +
         10 + 40;
}

void look(const GfxRenderer& r, const SettingsSection section, const std::vector<SettingInfo>& settings, const int i,
          const StrId previousHeading, const char* value, RowLook& out) {
  const SettingInfo& s = settings[i];
  const int si = specIndex(s, section);
  const Spec* spec = si >= 0 && kSpecs[si].page == section ? &kSpecs[si] : nullptr;
  out = RowLook{};
  out.label = I18N.get(spec && spec->label != NONE ? spec->label : s.nameId);
  out.kind = spec ? spec->kind : Kind::Auto;
  out.subtitle = spec && spec->subtitle != NONE ? I18N.get(spec->subtitle) : dynamicSubtitle(s);
  if (spec) {
    out.heading = spec->heading != NONE ? spec->heading : previousHeading;
  } else {
    out.heading = StrId::STR_CF_SEC_MORE;
  }
  // Segments for two options only: a tap on the other one is the firmware's own toggle (more would open a popup).
  if (out.kind == Kind::Segmented && (s.type != SettingType::ENUM || optionCount(s) != 2)) out.kind = Kind::Auto;
  out.startsSection = i == 0 || out.heading != previousHeading;
  switch (out.kind) {
    case Kind::Segmented:
      out.height = segmentRowH();
      break;
    case Kind::Bar:
      out.height = std::max(58, ui::rowHeight());
      break;
    case Kind::Card:
      out.height = cardHeight(r, s);
      break;
    case Kind::LightSwitch:
      // The front light's row can gain a line at draw time (the slide switch has the light).
      out.height = ui::switchRowHeight(r, out.label, tr(STR_CF_SLIDE_SWITCH_OWNS));
      break;
    default:
      // As tall as its text at the chosen size, drawn as draw() will draw it.
      if (isCheckbox(s) && (s.valuePtr || s.valueGetter)) {
        out.height = ui::switchRowHeight(r, out.label, out.subtitle);
      } else if ((s.type == SettingType::ACTION && !value) || out.subtitle) {
        out.height = ui::chevronRowHeight(r, out.label, out.subtitle);
      } else {
        out.height = ui::valueRowHeight(r, out.label, value);
      }
      break;
  }
}

// A section label as draw() places it: its padding and the label face's line at the chosen text size.
int labelHeight(const RowLook& l) { return (l.kind == Kind::Card ? 18 + 8 : 16 + 4) + lineBox(face::label()); }

constexpr int kMaxScreens = 8;
constexpr int kMaxRows = 64;  // more than any section has
// Render task only (SectionView::draw).
RowLook* scratchLooks = nullptr;
PageRow* scratchRows = nullptr;
constexpr int kHeaderBottom = 121;  // the back link and the 34 px title under the top bar
int bottomAlone() { return ui::screenH() - 8; }
int bottomPaged() { return ui::footerTop() - 4; }

// The Reader page's sample (Settings-Reader): a bordered card set in the reader's own font family and size (6p): a
// family from the SD card where one is chosen, else the built-in Noto Sans, which is also what the reader falls back
// to when the card's font could not be loaded. The font is loaded on the main task (SettingsActivity); here, on the
// render task, only the sample's glyphs are made ready, as TextSettingsPreview does. Returns its bottom; draw false
// only measures.
int readerPreview(const GfxRenderer& r, const int top, const bool draw) {
  const int font = SETTINGS.getReaderFontId();
  const char* sample = tr(STR_CF_READER_SAMPLE);
  if (auto* fcm = r.getFontCacheManager()) fcm->prewarmCache(font, sample, 0x01);
  const int x = ui::kSide;
  const int w = ui::contentW();
  const int lh = r.getLineHeight(font);
  const auto lines = r.wrappedText(font, sample, w - 4 - 32, 2);
  const int h = 2 + 14 + lh * static_cast<int>(lines.size()) + 14 + 2;
  if (!draw) return top + h;
  frame(r, x, top, w, h, 2);
  int y = top + 2 + 14;
  for (const auto& line : lines) {
    // Right to left each line keeps to the card's right margin.
    const int lx = rtl() ? x + w - 2 - 16 - r.getTextWidth(font, line.c_str()) : x + 2 + 16;
    r.drawText(font, lx, y, line.c_str(), true);
    y += lh;
  }
  return top + h;
}

int firstRowTop(const SettingsSection section, const GfxRenderer& r, const bool measureOnly) {
  if (section != S::Reader) return kHeaderBottom;
  return readerPreview(r, kHeaderBottom + 14, !measureOnly);
}

}  // namespace

// --- arrange ---------------------------------------------------------------------------------------------------

void arrange(const SettingsSection section, std::vector<SettingInfo>& settings, std::vector<SettingInfo>& all) {
  // Rows that live on another page go.
  settings.erase(std::remove_if(settings.begin(), settings.end(),
                                [section](const SettingInfo& s) {
                                  const int i = specIndex(s, section);
                                  return i >= 0 && kSpecs[i].page != section;
                                }),
                 settings.end());
  // Rows of a Home theme that is not the chosen one go too.
  settings.erase(std::remove_if(settings.begin(), settings.end(),
                                [](const SettingInfo& s) {
                                  return s.type == SettingType::ACTION && !actionForTheme(s.action);
                                }),
                 settings.end());
  // Rows this page names that another section (or no section) holds come over.
  for (const Spec& spec : kSpecs) {
    if (spec.page != section || !allowedHere(spec)) continue;
    if (std::any_of(settings.begin(), settings.end(), [&](const SettingInfo& s) { return matches(spec, s); })) continue;
    if (spec.key) {
      const auto it = std::find_if(all.begin(), all.end(), [&](const SettingInfo& s) { return matches(spec, s); });
      if (it != all.end()) settings.push_back(*it);
    } else {
      SettingInfo row;
      if (actionRow(spec.action, row)) settings.push_back(std::move(row));
    }
  }
  // A book open under these pages (Reader settings from the swipe-down panel): no clearing of its cache and no
  // font downloads (Wi-Fi) next to it.
  if (section == S::Reader && activityManager.isReaderActivity()) {
    settings.erase(std::remove_if(settings.begin(), settings.end(),
                                  [](const SettingInfo& s) {
                                    return s.type == SettingType::ACTION &&
                                           (s.action == A::ClearCache || s.action == A::DownloadFonts);
                                  }),
                   settings.end());
  }
  // The layout's order; rows it does not name keep theirs, after it. Insertion sort in place: stable, and no
  // second list on the heap (a page holds a few dozen rows).
  const auto key = [section](const SettingInfo& s) {
    const int i = specIndex(s, section);
    return i >= 0 ? i : kSpecCount;
  };
  for (size_t i = 1; i < settings.size(); ++i) {
    const int k = key(settings[i]);
    size_t j = i;
    while (j > 0 && key(settings[j - 1]) > k) --j;
    if (j == i) continue;
    SettingInfo moving = std::move(settings[i]);
    for (size_t m = i; m > j; --m) settings[m] = std::move(settings[m - 1]);
    settings[j] = std::move(moving);
  }
}

// --- SectionView -----------------------------------------------------------------------------------------------

void SectionView::draw(const GfxRenderer& r, const SettingsSection section, const std::vector<SettingInfo>& settings,
                       const std::vector<std::string>& values) {
  hits_.clear();
  r.clearScreen();
  ui::statusBar(r);
  ui::pageHeader(r, ui::kBackTop, tr(STR_SETTINGS_TITLE), I18N.get(SETTINGS_SECTION_TITLES[static_cast<size_t>(section)]));

  // Per-row layout, in PSRAM for the frame (the internal heap is short while earbuds stream).
  const int n = std::min(static_cast<int>(settings.size()), kMaxRows);
  if (!scratchLooks) scratchLooks = static_cast<RowLook*>(heap_caps_malloc(sizeof(RowLook) * kMaxRows, MALLOC_CAP_SPIRAM));
  if (!scratchRows) scratchRows = static_cast<PageRow*>(heap_caps_malloc(sizeof(PageRow) * kMaxRows, MALLOC_CAP_SPIRAM));
  if (!scratchLooks || !scratchRows) return;
  RowLook* looks = scratchLooks;
  PageRow* rows = scratchRows;
  StrId heading = NONE;
  for (int i = 0; i < n; ++i) {
    look(r, section, settings, i, heading, rowValue(settings[i], values, i), looks[i]);
    heading = looks[i].heading;
    rows[i] = PageRow{looks[i].height, labelHeight(looks[i]), looks[i].startsSection};
  }
  int starts[kMaxScreens];
  const int firstTopMeasured = firstRowTop(section, r, true);
  // Reader: a section's first row is not left alone at a screen's foot (Page starts the second screen). Screens
  // come out even at the section breaks rather than full and a stub (7b2).
  pages_ = paginate(rows, n, firstTopMeasured, kHeaderBottom, bottomAlone(), bottomPaged(), starts, kMaxScreens,
                    section == S::Reader ? 2 : 1, /*even=*/true);
  page_ = std::min(page_, pages_ - 1);
  const int from = starts[page_];
  const int to = page_ + 1 < pages_ ? starts[page_ + 1] : n;
  int y = page_ == 0 ? firstRowTop(section, r, false) : kHeaderBottom;
  const int bottom = pages_ > 1 ? bottomPaged() : bottomAlone();

  for (int i = from; i < to; ++i) {
    const RowLook& l = looks[i];
    const SettingInfo& s = settings[i];
    if (i == from || l.startsSection) {
      const bool card = l.kind == Kind::Card;
      y = ui::sectionLabel(r, y, card ? 18 : 16, card ? 8 : 4, I18N.get(l.heading));
    }
    if (y + l.height > bottom + 8) break;  // never draw past the footer (a row taller than a screen)
    // The rule under a row is left out before a new section, as in the mock-ups.
    const bool separator = i + 1 < to && !looks[i + 1].startsSection;
    const char* value = rowValue(s, values, i);
    switch (l.kind) {
      case Kind::Segmented: {
        const int count = optionCount(s);
        const char* labels[4];
        for (int k = 0; k < count; ++k) labels[k] = optionLabel(s, k);
        const Face lf = face::rowLabel();
        const int w = ui::contentW() - segmentLabelW();
        ui::textFrom(r, lf, ui::kSide, baseline(lf, y + (l.height - lineBox(lf)) / 2), l.label, kInk,
                     segmentLabelW() - 12);
        const int sx = ui::mx(ui::contentRight() - w, w);
        int segX[5];
        const int sh = segmentH();
        ui::segmented(r, sx, y + (l.height - sh) / 2, w, sh, labels, count, currentValue(s), face::bodyStrong(), segX);
        for (int k = 0; k < count; ++k) {
          int kx = 0;
          int kw = 0;
          ui::segmentSpan(segX, count, k, kx, kw);
          hits_.add(kx, y, kw, l.height, HitSegment, i * 8 + k);
        }
        if (separator) hairline(r, ui::kSide, y + l.height - 1, ui::contentW());
        break;
      }
      case Kind::Bar: {
        const bool brightness = s.key && strcmp(s.key, "frontlightBrightness") == 0;
        const int level = brightness ? Frontlight.brightness() : Frontlight.warmth();
        ui::levelRow(r, y, l.height, l.label, level, separator, barX_, barW_);
        hits_.add(barX_, y, barW_, l.height, HitBar, i);
        break;
      }
      case Kind::LightSwitch: {
        // The slide switch sets the light when it is moved; this switch works too, and the last one used wins
        // (as the swipe-down panel's Light button).
        const bool alsoSwitch = slideSwitchOwnsLight();
        ui::switchRow(r, y, l.height, l.label, alsoSwitch ? tr(STR_CF_SLIDE_SWITCH_OWNS) : nullptr, Frontlight.isOn(),
                      separator);
        hits_.add(ui::kSide, y, ui::contentW(), l.height, HitLightSwitch, i);
        break;
      }
      case Kind::Card: {
        // Wi-Fi (Connectivity).
        int btnY = 0;
        const std::string ssid = WIFI_STORE.getLastConnectedSsid();
        const bool on = WiFi.getMode() != WIFI_MODE_NULL && WiFi.status() == WL_CONNECTED;
        const char* status = on ? tr(STR_CF_CONNECTED) : tr(STR_STATE_OFF);
        ui::card(r, y, ssid.empty() ? tr(STR_CF_NO_NETWORK) : ssid.c_str(), status, tr(STR_CF_WIFI_CARD_NOTE),
                 tr(STR_CF_CHOOSE_NETWORK), btnY);
        if (btnY) hits_.add(ui::kSide, btnY, ui::contentW(), ui::buttonHeight(), HitRow, i);
        break;
      }
      case Kind::Auto:
      default: {
        if (isCheckbox(s) && (s.valuePtr || s.valueGetter)) {
          ui::switchRow(r, y, l.height, l.label, l.subtitle, currentValue(s) != 0, separator);
        } else if (s.type == SettingType::ACTION && !value) {
          ui::chevronRow(r, y, l.height, l.label, l.subtitle, separator);
        } else if (l.subtitle) {
          // A value row with a grey line under its label.
          ui::chevronRow(r, y, l.height, l.label, l.subtitle, separator);
        } else {
          ui::valueRow(r, y, l.height, l.label, value, separator);
        }
        hits_.add(ui::kSide, y, ui::contentW(), l.height, HitRow, i);
        break;
      }
    }
    y += l.height;
  }

  if (pages_ > 1) {
    ui::pageFooter(r, page_, pages_, page_ + 1 < pages_ ? tr(STR_CF_MORE_SETTINGS) : tr(STR_CF_FIRST_PAGE));
    hits_.add(ui::mx(ui::screenW() / 2, ui::screenW() / 2), ui::footerTop() + 2, ui::screenW() / 2, 52, HitFooter);
  }
}

SectionView::Action SectionView::input(const MappedInputManager& in, const std::vector<SettingInfo>& settings) {
  Action act;
  // page_ and the hits are the render task's too.
  RenderLock lock;
  // Screens: a vertical swipe, the side buttons, or the footer link.
  // Nothing else scrolls or moves a selection on these pages, so these are consumed even when there is no other
  // screen (a repaint for nothing costs an e-ink refresh).
  const int before = page_;
  bool pressed = false;
  const auto swipe = in.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) {
    page_ = swipe == MappedInputManager::SwipeDir::Up ? std::min(page_ + 1, pages_ - 1) : std::max(page_ - 1, 0);
    pressed = true;
  }
  ButtonNavigator::onNextPress([&] {
    if (page_ + 1 < pages_) ++page_;
    pressed = true;
  });
  ButtonNavigator::onPreviousPress([&] {
    if (page_ > 0) --page_;
    pressed = true;
  });
  if (pressed) {
    act.kind = page_ != before ? Action::Repaint : Action::Consumed;
    return act;
  }
  // No selection is shown on these pages: Confirm does nothing (it would act on a row the user cannot see).
  if (in.wasReleased(MappedInputManager::Button::Confirm)) {
    act.kind = Action::Consumed;
    return act;
  }
  int tx = 0;
  int ty = 0;
  if (!in.wasScreenTapped(tx, ty)) return act;
  const ui::Hit* h = hits_.find(tx, ty);
  if (!h) {
    act.kind = Action::Consumed;
    return act;
  }
  const ui::Hit hit = *h;
  switch (hit.id) {
    case HitFooter:
      page_ = page_ + 1 < pages_ ? page_ + 1 : 0;
      act.kind = Action::Repaint;
      return act;
    case HitRow:
      act.kind = Action::Activate;
      act.row = hit.value;
      return act;
    case HitSegment: {
      const int row = hit.value / 8;
      const int segment = hit.value % 8;
      if (row < 0 || row >= static_cast<int>(settings.size())) break;
      // Two options: a tap on the other one is the firmware's own toggle. More: the same, stepping to it.
      if (currentValue(settings[row]) == segment) {
        act.kind = Action::Consumed;
        return act;
      }
      act.kind = Action::Activate;
      act.row = row;
      return act;
    }
    case HitLightSwitch: {
      const bool on = !Frontlight.isOn();
      Frontlight.setOn(on);
      SETTINGS.frontlightOn = on ? 1 : 0;
      SETTINGS.saveToFile();
      act.kind = Action::Repaint;
      return act;
    }
    case HitBar: {
      const int row = hit.value;
      if (row < 0 || row >= static_cast<int>(settings.size())) break;
      const int level = std::max(0, std::min(100, (tx - barX_) * 100 / std::max(1, barW_)));
      if (settings[row].key && strcmp(settings[row].key, "frontlightBrightness") == 0) {
        const int v = std::max(1, level);
        Frontlight.setBrightness(static_cast<uint8_t>(v));
        SETTINGS.frontlightBrightness = static_cast<uint8_t>(v);
      } else {
        Frontlight.setWarmth(static_cast<uint8_t>(level));
        SETTINGS.frontlightWarmth = static_cast<uint8_t>(level);
      }
      SETTINGS.saveToFile();
      act.kind = Action::Repaint;
      return act;
    }
    default:
      break;
  }
  act.kind = Action::Consumed;
  return act;
}

// --- Settings root ---------------------------------------------------------------------------------------------

namespace {
constexpr int kRootTop = kHeaderBottom + 10;

const char* rootSubtitle(const int i, char* buf, const size_t cap) {
  switch (static_cast<SettingsSection>(i)) {
    case S::General:
      return tr(STR_CF_SUB_GENERAL);
    case S::Display:
      return tr(STR_CF_SUB_DISPLAY);
    case S::Reader:
      return tr(STR_CF_SUB_READER);
    case S::Controls:
      return tr(STR_CF_SUB_CONTROLS);
    case S::Library:
      return tr(STR_CF_SUB_LIBRARY);
    case S::Network:
      return tr(STR_CF_SUB_NETWORK);
    case S::Audio:
      audioSummary(buf, cap);
      return buf;
    default:
      return "";
  }
}
}  // namespace

void drawRoot(const GfxRenderer& r, ui::HitTable& hits, const int rowCount, RootView& view) {
  hits.clear();
  r.clearScreen();
  ui::statusBar(r);
  ui::pageHeader(r, ui::kBackTop, tr(STR_CF_HOME), tr(STR_SETTINGS_TITLE));
  char buf[96];
  // Rows as tall as their text; a page at a time when they do not all fit (the "1 of 2" footer turns it).
  const int n = std::min(rowCount, static_cast<int>(SETTINGS_SECTION_COUNT));
  PageRow rows[SETTINGS_SECTION_COUNT];
  for (int i = 0; i < n; ++i) {
    rows[i] = PageRow{ui::listRowHeight(r, I18N.get(SETTINGS_SECTION_TITLES[i]), rootSubtitle(i, buf, sizeof(buf)),
                                        true),
                      0, false};
  }
  int starts[kMaxScreens];
  view.pages = paginate(rows, n, kRootTop, kRootTop, bottomAlone(), bottomPaged(), starts, kMaxScreens);
  view.page = std::max(0, std::min(view.page, view.pages - 1));
  const int from = starts[view.page];
  const int to = view.page + 1 < view.pages ? starts[view.page + 1] : n;
  int y = kRootTop;
  for (int i = from; i < to; ++i) {
    const int h = rows[i].height;
    ui::listRow(r, y, h, I18N.get(SETTINGS_SECTION_TITLES[i]), rootSubtitle(i, buf, sizeof(buf)), true, i + 1 < to);
    hits.add(ui::kSide, y, ui::contentW(), h, 1, i);
    y += h;
  }
  if (view.pages > 1) {
    ui::pageFooter(r, view.page, view.pages,
                   view.page + 1 < view.pages ? tr(STR_CF_NEXT_PAGE) : tr(STR_CF_FIRST_PAGE));
    hits.add(ui::mx(ui::screenW() / 2, ui::screenW() / 2), ui::footerTop() + 2, ui::screenW() / 2, 52, 2, 0);
  }
}

int rootTap(const MappedInputManager& in, const ui::HitTable& hits) {
  int tx = 0;
  int ty = 0;
  if (!in.wasScreenTapped(tx, ty)) return -1;
  RenderLock lock;
  const ui::Hit* h = hits.find(tx, ty);
  if (!h) return -1;
  return h->id == 2 ? kRootFooter : h->value;
}

}  // namespace cf::settings

#endif  // CROSSFADE_AUDIO
