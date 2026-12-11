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
      return;
    }
  }
  if (np_.poll()) requestUpdate();
}

void CfMoreActivity::render(RenderLock&&) {
  if (appsPage_.load()) return;  // the Apps list and its page come first: the panel keeps what it shows
  renderer.clearScreen();
  hits_.clear();
  ui::statusBar(renderer);
  ui::pageHeader(renderer, ui::kBackTop, tr(STR_CF_HOME), tr(STR_CF_MORE));

  int y = ui::sectionLabel(renderer, kLibraryLabelY, 20, 2, tr(STR_CF_ADD_TO_LIBRARY));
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
  for (int i = 0; i < 3; ++i) {
    const int h = ui::listRowHeight(renderer, library[i].title, library[i].subtitle, true);
    ui::listRow(renderer, y, h, library[i].title, library[i].subtitle, true, i < 2);
    hits_.add(ui::kSide, y, ui::contentW(), h, HitRow, library[i].row);
    y += h;
  }

  y = ui::sectionLabel(renderer, y, 18, 2, tr(STR_CF_EXTEND));
  // Plugins while they are on: where they come from, smaller, under the subtitle.
  const char* pluginsNote = SETTINGS.pluginsEnabled ? tr(STR_CF_PLUGINS_NOTE) : tr(STR_CF_PLUGINS_OFF_NOTE);
  const char* pluginsOrigin = SETTINGS.pluginsEnabled ? tr(STR_CF_PLUGINS_ORIGIN_NOTE) : nullptr;
  const int pluginsH = ui::listRowHeight(renderer, tr(STR_PLUGINS), pluginsNote, true, pluginsOrigin);
  ui::listRow(renderer, y, pluginsH, tr(STR_PLUGINS), pluginsNote, true, true, ui::RowLook::Normal, pluginsOrigin);
  hits_.add(ui::kSide, y, ui::contentW(), pluginsH, HitRow, Plugins);
  y += pluginsH;
  // Apps: the Weather, Calendar, Horoscope and Transit pages, and the registered apps and games (CfAppsActivity).
  const int appsH = ui::listRowHeight(renderer, tr(STR_CF_APPS), tr(STR_CF_APPS_NOTE), true);
  ui::listRow(renderer, y, appsH, tr(STR_CF_APPS), tr(STR_CF_APPS_NOTE), true, false);
  hits_.add(ui::kSide, y, ui::contentW(), appsH, HitRow, Apps);

  np_.draw(renderer, hits_, HitNowPlaying, HitPlayPause, HitClosePlayer);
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
