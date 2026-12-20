#include "CfAudioDevicesActivity.h"

#if CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE

#include <Arduino.h>
#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <cstring>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "audio/AudioOutput.h"
#include "audio/AudioSettings.h"

namespace cf::settings {

namespace {
const char* tagWord(const DeviceTag t) {
  switch (t) {
    case DeviceTag::Selected:
      return tr(STR_CF_LE_SELECTED);
    case DeviceTag::Saved:
      return tr(STR_CF_LE_SAVED);
    case DeviceTag::Earbuds:
      return tr(STR_CF_LE_EARBUDS);
    case DeviceTag::None:
      break;
  }
  return "";
}
}  // namespace

bool CfAudioDevicesActivity::Shown::operator==(const Shown& o) const {
  if (count != o.count || searching != o.searching || searched != o.searched) return false;
  for (int i = 0; i < count; ++i) {
    const audio::LeDevice &a = rows[i], &b = o.rows[i];
    if (strcmp(a.name, b.name) != 0 || a.pair != b.pair || a.chosen != b.chosen || a.saved != b.saved) return false;
  }
  return true;
}

CfAudioDevicesActivity::Shown CfAudioDevicesActivity::read() const {
  Shown s;
  if (audio::LeLink* link = audio::defaultLeLink()) {
    audio::LeLinkStatus st;
    link->status(st);
    s.searching = st.discovering;
    s.count = link->devices(s.rows, kMaxRows);
  }
  s.searched = searched_;
  return s;
}

void CfAudioDevicesActivity::onEnter() {
  Activity::onEnter();
  sawSearching_ = false;
  searched_ = false;
  askedAt_ = millis();
  wired_ = !audio::Output::earbudsFor(audio::settings().output);
  if (audio::LeLink* link = audio::defaultLeLink(); link && !wired_) link->discover();
  {
    const Shown now = read();
    RenderLock lock(*this);
    shown_ = now;
    shown_.searching = !wired_;  // asked just now: the link takes a moment to say so itself
  }
  requestUpdate();
}

void CfAudioDevicesActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  // A tap on a target, or Confirm on the keys' ring (8a).
  ui::Hit hit{};
  bool found = false;
  const ui::FocusPass key = focus_.pass(mappedInput, hits_);
  if (key.kind == ui::FocusPass::Kind::Moved) {
    requestUpdate();
    return;
  }
  if (key.kind == ui::FocusPass::Kind::Tap) {
    hit = key.hit;
    found = true;
  }
  int tx = 0;
  int ty = 0;
  if (found || mappedInput.wasScreenTapped(tx, ty)) {
    if (!found) {
      RenderLock lock(*this);
      if (const ui::Hit* h = hits_.find(tx, ty)) {
        hit = *h;
        found = true;
        haptic_feedback::touchAction();
      }
    }
    if (found) {
      audio::LeLink* link = audio::defaultLeLink();
      if (hit.id == HitDevice && link) {
        link->choose(hit.value);  // remembered, paired if new, connected: Settings > Audio shows how it goes
        finish();
        return;
      }
      if (hit.id == HitSearch && link) {
        sawSearching_ = false;
        searched_ = false;
        askedAt_ = millis();
        link->discover();
        {
          RenderLock lock(*this);
          shown_.searching = true;
          shown_.searched = false;
        }
        lastRepaint_ = millis();
        requestUpdate();
        return;
      }
    }
  }
  if (millis() - lastPoll_ < 300) return;
  lastPoll_ = millis();
  Shown now = read();
  if (wired_) {
    // 6c: nothing is searched for; only the rows can change.
    if (now == shown_) return;
    {
      RenderLock lock(*this);
      shown_ = now;
    }
    requestUpdate();
    return;
  }
  // The search is over once the link has said it was searching and no longer does; a link that never says so (it
  // could not start its radio) is not waited for longer than 12 s.
  if (now.searching) sawSearching_ = true;
  if (!searched_ && ((sawSearching_ && !now.searching) || millis() - askedAt_ > 12000)) searched_ = true;
  if (!searched_ && !sawSearching_) now.searching = true;
  now.searched = searched_;
  if (now == shown_) return;
  // The list fills at the end of a search: shown at once; other changes at most every 2 s (e-ink).
  if (now.searched == shown_.searched && millis() - lastRepaint_ < 2000) return;
  lastRepaint_ = millis();
  {
    RenderLock lock(*this);
    shown_ = now;
  }
  requestUpdate();
}

void CfAudioDevicesActivity::render(RenderLock&&) {
  renderer.clearScreen();
  hits_.clear();
  ui::statusBar(renderer);
  int y = ui::pageHeader(renderer, ui::kBackTop, tr(STR_AUDIO), tr(STR_CF_LE_DEVICES));
  const int w = ui::contentW();
  const int saved = savedRows(shown_.rows, shown_.count);

  // 6c: with the wired output chosen the rows are off (veiled) and lead nowhere.
  const bool dim = wired_;
  const ui::RowLook look = dim ? ui::RowLook::Off : ui::RowLook::Normal;
  // Rows as tall as their text; devices that would run off the foot (at the larger text sizes) are left out, room
  // kept for the row under them.
  const int foot = ui::screenH() - 8 - std::max(ui::rowHeight(), 60);
  const auto deviceRow = [&](const int i, const bool separator) {
    const char* tag = tagWord(deviceTag(shown_.rows[i]));
    const int h = ui::valueRowHeight(renderer, shown_.rows[i].name, tag);
    if (y + h > foot) return;
    ui::valueRow(renderer, y, h, shown_.rows[i].name, tag, separator, look);
    if (!dim) hits_.add(ui::kSide, y, w, h, HitDevice, static_cast<int16_t>(i));
    y += h;
  };
  if (saved > 0) {
    y = ui::sectionLabel(renderer, y, 22, 8, tr(STR_CF_SAVED_DEVICES));
    for (int i = 0; i < saved; ++i) deviceRow(i, i + 1 < saved);
  }

  const int nearby = shown_.count - saved;
  if (!dim || nearby > 0) y = ui::sectionLabel(renderer, y, 24, 8, tr(STR_CF_LE_NEARBY));
  for (int i = saved; i < shown_.count; ++i) deviceRow(i, true);
  if (dim) {
    if (saved > 0 && nearby == 0) y += 8;  // off the last remembered row (which has no rule under it)
    // On as many lines as it takes (Large text, and the longer translations, do not fit one).
    const Face lf = face::rowLabel();
    y += ui::kRowPadV;
    wrapText(renderer, lf, ui::mx(ui::kSide, w), baseline(lf, y), w, lineBox(lf) + 3, tr(STR_CF_LE_SWITCH_TO_CONNECT), 3,
             kInk, true);
  } else if (shown_.searching) {
    const int h = ui::rowHeight();
    ui::valueRow(renderer, y, h, tr(STR_CF_LOOKING), "", false, ui::RowLook::Quiet);
    y += h;
  } else {
    if (nearby == 0 && shown_.searched) {
      const int h = ui::rowHeight();
      ui::valueRow(renderer, y, h, tr(STR_CF_LE_NONE_FOUND), "", true, ui::RowLook::Quiet);
      y += h;
    }
    const int h = std::max(60, ui::chevronRowHeight(renderer, tr(STR_CF_LE_SEARCH_AGAIN), nullptr));
    ui::chevronRow(renderer, y, h, tr(STR_CF_LE_SEARCH_AGAIN), nullptr, false);
    hits_.add(ui::kSide, y, w, h, HitSearch);
  }
  focus_.ring(renderer, hits_);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

}  // namespace cf::settings

#endif  // CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE
