#include "CfHomeTilesActivity.h"

#if CROSSFADE_AUDIO

#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>

#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "crossfade/ui/CfGfx.h"

namespace cf::home {

namespace {

constexpr int kRowH = 58;
constexpr int kPickRowH = 42;
constexpr int kArrowW = 40;

const char* sizeName(const tiles::Size s) {
  return s == tiles::Size::Large ? tr(STR_CF_TILE_LARGE) : s == tiles::Size::Wide ? tr(STR_CF_TILE_WIDE)
                                                                                   : tr(STR_CF_TILE_SMALL);
}

// An up or down arrow in a 40 x 40 box; at the end of the list it is off (veiled, the off look of CfUi.h RowLook).
void arrow(const GfxRenderer& r, const int x, const int y, const bool up, const bool live) {
  frame(r, x, y, kArrowW, kArrowW, 2);
  const int cx = x + kArrowW / 2;
  const int tip = up ? y + 13 : y + 27;
  const int base = up ? y + 25 : y + 15;
  stroke(r, cx - 8, base, cx, tip, 2);
  stroke(r, cx + 8, base, cx, tip, 2);
  if (!live) veil(r, x, y, kArrowW, kArrowW);
}

bool onHome(const tiles::Layout& l, const tiles::Kind k) {
  for (int i = 0; i < l.count; ++i) {
    if (l.e[i].kind == k) return true;
  }
  return false;
}

}  // namespace

void CfHomeTilesActivity::onEnter() {
  Activity::onEnter();
  choosing_ = false;
  focus_.focus().focusOn(HitName, 0);  // the keys (8a): the first tile's name
  requestUpdate();
}

void CfHomeTilesActivity::cycleSize(const int index) {
  tiles::Layout& l = tiles::layout();
  if (index < 0 || index >= l.count) return;
  const uint8_t offered = tiles::sizesFor(l.e[index].kind);
  const tiles::Size order[3] = {tiles::Size::Small, tiles::Size::Wide, tiles::Size::Large};
  int at = 0;
  for (int i = 0; i < 3; ++i) {
    if (order[i] == l.e[index].size) at = i;
  }
  const int others = tiles::cellsUsed(l) - static_cast<int>(l.e[index].size);
  for (int step = 1; step <= 3; ++step) {
    const tiles::Size next = order[(at + step) % 3];
    if (!(offered & static_cast<uint8_t>(next))) continue;
    if (others + static_cast<int>(next) > tiles::kCells) continue;  // no room for the larger size
    l.e[index].size = next;
    break;
  }
  tiles::save();
}

void CfHomeTilesActivity::pick(const tiles::Kind kind) {
  tiles::Layout& l = tiles::layout();
  if (target_ < 0 || target_ > l.count || target_ >= tiles::kMaxEntries) return;
  if (target_ == l.count) {
    if (tiles::cellsUsed(l) >= tiles::kCells) return;
    l.e[l.count++] = tiles::Entry{kind, tiles::Size::Small};
  } else {
    l.e[target_].kind = kind;
    if (!(tiles::sizesFor(kind) & static_cast<uint8_t>(l.e[target_].size))) l.e[target_].size = tiles::Size::Small;
  }
  tiles::save();
}

void CfHomeTilesActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (choosing_) {
      RenderLock lock(*this);
      choosing_ = false;
      focusRow();
      requestUpdate();
      return;
    }
    finish();
    return;
  }
  // A tap on a target, or Confirm on the keys' ring (8a).
  ui::Hit hit{};
  const ui::FocusPass key = focus_.pass(mappedInput, hits_);
  if (key.kind == ui::FocusPass::Kind::Moved) {
    requestUpdate();
    return;
  }
  if (key.kind == ui::FocusPass::Kind::Tap) {
    hit = key.hit;
  } else {
    int tx = 0;
    int ty = 0;
    if (!mappedInput.wasScreenTapped(tx, ty)) return;
    {
      RenderLock lock(*this);
      const ui::Hit* h = hits_.find(tx, ty);
      if (!h) return;
      hit = *h;
    }
    haptic_feedback::touchAction();
  }
  RenderLock lock(*this);
  tiles::Layout& l = tiles::layout();
  const int i = hit.value;
  switch (hit.id) {
    case HitUp:
      if (i > 0 && i < l.count) {
        std::swap(l.e[i], l.e[i - 1]);
        tiles::save();
        // The keys' ring goes with the tile (onto its other arrow at the top).
        focus_.focus().focusOn(i - 1 > 0 ? HitUp : HitDown, i - 1);
      }
      break;
    case HitDown:
      if (i >= 0 && i + 1 < l.count) {
        std::swap(l.e[i], l.e[i + 1]);
        tiles::save();
        focus_.focus().focusOn(i + 2 < l.count ? HitDown : HitUp, i + 1);
      }
      break;
    case HitSize:
      cycleSize(i);
      break;
    case HitName:
    case HitAdd:
      target_ = hit.id == HitAdd ? l.count : i;
      choosing_ = true;
      focus_.focus().reset();
      break;
    case HitPick:
      pick(static_cast<tiles::Kind>(i));
      choosing_ = false;
      focusRow();
      break;
    case HitRemove:
      if (target_ >= 0 && target_ < l.count && !tiles::isFixed(l.e[target_].kind)) {
        for (int k = target_; k + 1 < l.count; ++k) l.e[k] = l.e[k + 1];
        l.count--;
        tiles::save();
      }
      choosing_ = false;
      focusRow();
      break;
    default:
      break;
  }
  requestUpdate();
}

// Back from the chooser: the keys' ring on the row it was opened from (the name, or "Add a tile").
void CfHomeTilesActivity::focusRow() {
  const tiles::Layout& l = tiles::layout();
  if (target_ >= 0 && target_ < l.count) {
    focus_.focus().focusOn(HitName, target_);
  } else {
    focus_.focus().focusOn(HitAdd, 0);
  }
}

void CfHomeTilesActivity::drawList() {
  const tiles::Layout& l = tiles::layout();
  int y = ui::pageHeader(renderer, ui::kBackTop, tr(STR_CAT_DISPLAY), tr(STR_CF_HOME_TILES));
  const Face nf = face::note();
  const int w = ui::contentW();
  // What choosing a name does: a tap on a touch reader, the keys' Select on one without a touchscreen (8a).
  const char* note = BoardConfig::hasTouch() ? tr(STR_CF_HOME_TILES_NOTE) : tr(STR_CF_HOME_TILES_NOTE_KEYS);
  y += paragraph(renderer, nf, ui::kSide, baseline(nf, y + 2), w, lineBox(nf) + 2, note, 3) * (lineBox(nf) + 2) + 8;
  const Face lf = face::rowLabel();
  const Face sf = face::tiny();
  const Face bf = face::bodyStrong();
  for (int i = 0; i < l.count; ++i) {
    const tiles::Entry& e = l.e[i];
    const int ay = y + (kRowH - kArrowW) / 2;
    arrow(renderer, ui::mx(ui::kSide, kArrowW), ay, true, i > 0);
    arrow(renderer, ui::mx(ui::kSide + kArrowW + 6, kArrowW), ay, false, i + 1 < l.count);
    if (i > 0) hits_.add(ui::mx(ui::kSide, kArrowW + 3), y, kArrowW + 3, kRowH, HitUp, i);
    if (i + 1 < l.count) hits_.add(ui::mx(ui::kSide + kArrowW + 3, kArrowW + 3), y, kArrowW + 3, kRowH, HitDown, i);
    // The keys' rings: round each arrow's box (5 px out, in the 6 px between them).
    constexpr int kArrowOut = 5;
    ringBoxes_.add(ui::mx(ui::kSide - kArrowOut, kArrowW + 2 * kArrowOut), ay - kArrowOut, kArrowW + 2 * kArrowOut,
                   kArrowW + 2 * kArrowOut, HitUp, i);
    ringBoxes_.add(ui::mx(ui::kSide + kArrowW + 6 - kArrowOut, kArrowW + 2 * kArrowOut), ay - kArrowOut,
                   kArrowW + 2 * kArrowOut, kArrowW + 2 * kArrowOut, HitDown, i);
    const int nx = ui::kSide + 2 * kArrowW + 18;
    // Right side: "Fixed" for More and Settings, or the size where the kind comes in more than one.
    int rightW = 0;
    const uint8_t offered = tiles::sizesFor(e.kind);
    if (tiles::isFixed(e.kind)) {
      rightW =
          ui::textTo(renderer, sf, ui::kSide + w, baseline(sf, y + (kRowH - lineBox(sf)) / 2), tr(STR_CF_TILE_FIXED));
    } else if (offered != static_cast<uint8_t>(tiles::Size::Small)) {
      const int bw = textWidth(renderer, bf, tr(STR_CF_TILE_LARGE)) + 24;
      const int bx = ui::mx(ui::kSide + w - bw, bw);
      ui::button(renderer, bx, y + (kRowH - 40) / 2, bw, 40, sizeName(e.size));
      hits_.add(bx, y, bw, kRowH, HitSize, i);
      ringBoxes_.add(bx - ui::kFocusOut, y + (kRowH - 40) / 2 - ui::kFocusOut, bw + 2 * ui::kFocusOut,
                     40 + 2 * ui::kFocusOut, HitSize, i);
      rightW = bw;
    }
    const int nameW = ui::kSide + w - rightW - 10 - nx;
    ui::textFrom(renderer, lf, nx, baseline(lf, y + 6), tiles::name(e.kind), kInk, nameW);
    ui::textFrom(renderer, sf, nx, baseline(sf, y + 6 + lineBox(lf) - 2),
                 tiles::isSection(e.kind) ? tr(STR_CF_TILE_SECTION) : tr(STR_CF_TILE_WIDGET), kInk, nameW);
    if (!tiles::isFixed(e.kind)) {
      hits_.add(ui::mx(nx, nameW), y, nameW, kRowH, HitName, i);
      ringBoxes_.add(ui::mx(nx - 8, nameW + 12), y, nameW + 12, kRowH, HitName, i);
    }
    hairline(renderer, ui::kSide, y + kRowH - 1, w);
    y += kRowH;
  }
  if (l.count < tiles::kMaxEntries && tiles::cellsUsed(l) < tiles::kCells) {
    ui::chevronRow(renderer, y, kRowH, tr(STR_CF_TILE_ADD), nullptr, false);
    hits_.add(ui::kSide, y, w, kRowH, HitAdd, 0);
  } else {
    ui::textFrom(renderer, sf, ui::kSide, baseline(sf, y + 12), tr(STR_CF_TILE_FULL));
  }
}

void CfHomeTilesActivity::drawChooser() {
  const tiles::Layout& l = tiles::layout();
  const bool adding = target_ >= l.count;
  int y = ui::pageHeader(renderer, ui::kBackTop, tr(STR_CF_HOME_TILES), tr(STR_CF_TILE_CHOOSE));
  const int w = ui::contentW();
  const Face lf = face::rowLabel();
  const Face sf = face::tiny();
  if (!adding) {
    ui::textFrom(renderer, lf, ui::kSide, baseline(lf, y + (kPickRowH - lineBox(lf)) / 2), tr(STR_CF_TILE_REMOVE));
    hits_.add(ui::kSide, y, w, kPickRowH, HitRemove, 0);
    hairline(renderer, ui::kSide, y + kPickRowH - 1, w);
    y += kPickRowH;
  }
  tiles::Kind kinds[24];
  const int n = tiles::allKinds(kinds, 24);
  // Every kind on offer stays on the one screen: with a nearly empty Home the rows are a little lower.
  int offered = 0;
  for (int i = 0; i < n; ++i) {
    const bool current = !adding && l.e[target_].kind == kinds[i];
    if (!tiles::isFixed(kinds[i]) && (!onHome(l, kinds[i]) || current)) ++offered;
  }
  const int rowH = offered > 0 ? std::min(kPickRowH, (renderer.getScreenHeight() - y) / offered) : kPickRowH;
  for (int i = 0; i < n && y + rowH <= renderer.getScreenHeight(); ++i) {
    const tiles::Kind k = kinds[i];
    const bool current = !adding && l.e[target_].kind == k;
    if (onHome(l, k) && !current) continue;  // already on Home: one of each
    if (tiles::isFixed(k)) continue;
    const int base = baseline(lf, y + (rowH - lineBox(lf)) / 2);
    ui::textFrom(renderer, lf, ui::kSide, base, tiles::name(k), kInk, w - 120);
    // The Podcasts widget has the section's name: the chooser tells the two apart.
    const char* mark = current                         ? tr(STR_CF_TILE_ON_HOME)
                       : tiles::needsWifi(k)           ? tr(STR_CF_TILE_WIFI)
                       : k == tiles::Kind::NewEpisodes ? tr(STR_CF_TILE_WIDGET)
                                                       : nullptr;
    if (mark) ui::textTo(renderer, sf, ui::kSide + w, baseline(sf, y + (rowH - lineBox(sf)) / 2), mark);
    hits_.add(ui::kSide, y, w, rowH, HitPick, static_cast<int>(k));
    hairline(renderer, ui::kSide, y + rowH - 1, w);
    y += rowH;
  }
}

void CfHomeTilesActivity::render(RenderLock&&) {
  renderer.clearScreen();
  hits_.clear();
  ringBoxes_.clear();
  ui::statusBar(renderer);
  if (choosing_) {
    drawChooser();
  } else {
    drawList();
  }
  focus_.ring(renderer, hits_, &ringBoxes_);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

}  // namespace cf::home

#endif  // CROSSFADE_AUDIO
