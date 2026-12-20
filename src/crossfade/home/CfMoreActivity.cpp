#include "CfMoreActivity.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>
#include <I18n.h>

#include "CrossPointSettings.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "CfAppsActivity.h"
#include "activities/settings/SettingsSection.h"
#include "network/NetSession.h"

namespace cf::home {

namespace {

// Under the header: "ADD TO YOUR LIBRARY" (20 px above it), three rows; "EXTEND" (18 px above), two rows. Each row is
// as tall as its text (CfUi.h).
constexpr int kLibraryLabelY = 121;

}  // namespace

void CfMoreActivity::onEnter() {
  Activity::onEnter();
  np_.read();
  requestUpdate();
}

void CfMoreActivity::open(const Row row) {
  switch (row) {
    case FileTransfer:
      // Leaving a page that used Wi-Fi restarts the device: it comes back here, not to Home (6o).
      net::wifiPageOrigin(net::Screen::More);
      activityManager.goToFileTransfer();
      break;
    case Catalogs:
      net::wifiPageOrigin(net::Screen::More);
      activityManager.goToBrowser();
      break;
    case Files:
      activityManager.goToFileBrowser();
      break;
    case Apps:
      startActivityForResult(std::make_unique<CfAppsActivity>(renderer, mappedInput), nullptr);
      break;
    case Plugins:
      // Off: Settings > Library has the switch.
      if (SETTINGS.pluginsEnabled) {
        net::wifiPageOrigin(net::Screen::More);
        activityManager.goToPlugins();
      } else {
        activityManager.goToSettings(SettingsSection::Library);
      }
      break;
  }
}

void CfMoreActivity::loop() {
  if (const uint8_t page = appsPage_.exchange(0)) {
    if (auto apps = makeUniqueNoThrow<CfAppsActivity>(renderer, mappedInput, page, appsUpdate_)) {
      startActivityForResult(std::move(apps), [this](const ActivityResult&) { requestUpdate(); });
    }
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  // The keys (8a): the ring moves among the rows and the bar's parts; Confirm is a tap on what it marks.
  const ui::FocusPass key = focus_.pass(mappedInput, hits_);
  if (key.kind == ui::FocusPass::Kind::Moved) {
    requestUpdate();
    return;
  }
  if (key.kind == ui::FocusPass::Kind::Tap) {
    onHit(key.hit);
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
      onHit(hit);
      return;
    }
  }
  if (np_.poll()) requestUpdate();
}

void CfMoreActivity::onHit(const ui::Hit& hit) {
  if (hit.id == HitRow) {
    open(static_cast<Row>(hit.value));
  } else if (hit.id == HitPlayPause) {
    np_.tapButton();
    requestUpdate();
  } else if (hit.id == HitClosePlayer) {
    np_.tapClose();
    cleanNext_ = true;  // the bar leaves a ghost where it was
    requestUpdate();
  } else if (hit.id == HitNowPlaying) {
    NowPlayingBar::tapText();
  }
}

void CfMoreActivity::render(RenderLock&&) {
  if (appsPage_.load()) return;  // the Apps list and its page come first: the panel keeps what it shows
  renderer.clearScreen();
  hits_.clear();
  ringBoxes_.clear();
  ui::statusBar(renderer);
  ui::pageHeader(renderer, ui::kBackTop, tr(STR_CF_HOME), tr(STR_CF_MORE));

  struct RowDef {
    Row row;
    const char* title;
    const char* subtitle;
  };
  const RowDef library[] = {
      {FileTransfer, tr(STR_FILE_TRANSFER), tr(STR_CF_FILE_TRANSFER_NOTE)},
      {Catalogs, tr(STR_CF_ONLINE_CATALOGS), tr(STR_CF_ONLINE_CATALOGS_NOTE)},
      {Files, tr(STR_BROWSE_FILES), tr(STR_CF_BROWSE_FILES_NOTE)},
  };
  int libraryH[3];
  for (int i = 0; i < 3; ++i) libraryH[i] = ui::listRowHeight(renderer, library[i].title, library[i].subtitle, true);
  // Plugins while they are on: where they come from, smaller, under the subtitle.
  const char* pluginsNote = SETTINGS.pluginsEnabled ? tr(STR_CF_PLUGINS_NOTE) : tr(STR_CF_PLUGINS_OFF_NOTE);
  const char* pluginsOrigin = SETTINGS.pluginsEnabled ? tr(STR_CF_PLUGINS_ORIGIN_NOTE) : nullptr;
  const int pluginsH = ui::listRowHeight(renderer, tr(STR_PLUGINS), pluginsNote, true, pluginsOrigin);
  const int appsH = ui::listRowHeight(renderer, tr(STR_CF_APPS), tr(STR_CF_APPS_NOTE), true);
  // A section's label too long for one line takes two where the page has the height for it (the rows follow it
  // down), above the player's bar when it is up.
  const int bottom = kLibraryLabelY + ui::sectionLabelHeight(renderer, 20, 2, tr(STR_CF_ADD_TO_LIBRARY), 2) +
                     libraryH[0] + libraryH[1] + libraryH[2] +
                     ui::sectionLabelHeight(renderer, 18, 2, tr(STR_CF_EXTEND), 2) + pluginsH + appsH;
  const int labelLines = bottom <= (np_.shown() ? ui::nowPlayingTop() : ui::screenH()) ? 2 : 1;

  int y = ui::sectionLabel(renderer, kLibraryLabelY, 20, 2, tr(STR_CF_ADD_TO_LIBRARY), labelLines);
  for (int i = 0; i < 3; ++i) {
    const int h = libraryH[i];
    ui::listRow(renderer, y, h, library[i].title, library[i].subtitle, true, i < 2);
    hits_.add(ui::kSide, y, ui::contentW(), h, HitRow, library[i].row);
    y += h;
  }

  y = ui::sectionLabel(renderer, y, 18, 2, tr(STR_CF_EXTEND), labelLines);
  ui::listRow(renderer, y, pluginsH, tr(STR_PLUGINS), pluginsNote, true, true, ui::RowLook::Normal, pluginsOrigin);
  hits_.add(ui::kSide, y, ui::contentW(), pluginsH, HitRow, Plugins);
  y += pluginsH;
  // Apps: the Weather, Calendar, Horoscope and Transit pages, and the registered apps and games (CfAppsActivity).
  ui::listRow(renderer, y, appsH, tr(STR_CF_APPS), tr(STR_CF_APPS_NOTE), true, false);
  hits_.add(ui::kSide, y, ui::contentW(), appsH, HitRow, Apps);

  np_.draw(renderer, hits_, HitNowPlaying, HitPlayPause, HitClosePlayer, ui::focusShown() ? &ringBoxes_ : nullptr);
  focus_.ring(renderer, hits_, &ringBoxes_);
  renderer.displayBuffer(cleanNext_.exchange(false) ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
}

// --- Not installed ---------------------------------------------------------------------------------------------

void CfNotInstalledActivity::onEnter() {
  Activity::onEnter();
  requestUpdate();
}

void CfNotInstalledActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
      mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    finish();
  }
}

void CfNotInstalledActivity::render(RenderLock&&) {
  renderer.clearScreen();
  ui::statusBar(renderer);
  const int y = ui::pageHeader(renderer, ui::kBackTop, tr(STR_CF_HOME), appName_);
  const Face lf = face::rowLabel();
  ui::textFrom(renderer, lf, ui::kSide, baseline(lf, y + 24), tr(STR_CF_NOT_INSTALLED));
  const Face nf = face::note();
  paragraph(renderer, nf, ui::kSide, baseline(nf, y + 24 + lineBox(lf) + 6), ui::contentW(), lineBox(nf) + 3,
            tr(STR_CF_NOT_INSTALLED_NOTE), 4, kGrey);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
