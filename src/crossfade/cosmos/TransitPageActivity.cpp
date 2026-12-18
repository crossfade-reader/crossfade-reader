// The Transit page (Apps-Transit.dc.html): the title with the Update button and, under it, when the arrivals were
// fetched; each stop under its line's mark and name, its two directions side by side with the next five trains of
// each ("8 min" and the clock time); "Stops" at the foot, which opens the set-up. Nothing is fetched by opening
// it. Where the fetched trains have all gone the stop says "Tap to refresh" (a tap on it fetches, as Update does);
// where the answer held none for it, "None soon".

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>
#include <HalClock.h>
#include <I18n.h>
#include <Logging.h>
#include <esp_heap_caps.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <new>

#include "CosmosData.h"
#include "network/LeaveAfterUpdate.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "TransitPages.h"
#include "activities/Activity.h"
#include "crossfade/home/CfTilePlans.h"
#include "crossfade/home/CfWeatherParts.h"
#include "crossfade/ui/CfGlyphs.h"
#include "crossfade/ui/CfUi.h"

namespace cf::cosmos {

namespace {

namespace wx = ::cf::home::wx;

class TransitPageActivity final : public Activity {
 public:
  TransitPageActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const char* backLabel,
                      const bool updateOnOpen)
      : Activity("Transit", renderer, mappedInput),
        backLabel_(backLabel),
        updating_(updateOnOpen),
        updateOnOpen_(updateOnOpen) {}

  void onEnter() override {
    Activity::onEnter();
    load();
    requestUpdate();
  }

  void loop() override {
    if (updateOnOpen_) {
      updateOnOpen_ = false;
      update(false);
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      finish();
      return;
    }
    int tx = 0;
    int ty = 0;
    if (!mappedInput.wasScreenTapped(tx, ty)) return;
    int id = 0;
    {
      RenderLock lock(*this);
      if (const ui::Hit* h = hits_.find(tx, ty)) id = h->id;
    }
    if (id == HitUpdate) {
      update();
    } else if (id == HitStops) {
      haptic_feedback::touchAction();
      if (auto page = makeTransitSetupPage(renderer, mappedInput, tr(STR_COSMOS_SEC_STOPS))) {
        startActivityForResult(std::move(page), [this](const ActivityResult&) { requestUpdate(); });
      }
    }
  }

  void render(RenderLock&&) override {
    const GfxRenderer& r = renderer;
    renderer.clearScreen();
    hits_.clear();
    ui::statusBar(r);
    const int right = r.getScreenWidth() - ui::kSide;
    const int w = right - ui::kSide;
    const bool any = stopConfigured(0) || stopConfigured(1);
    int y = ui::pageHeader(r, ui::kBackTop, backLabel_, tr(STR_COSMOS_SEC_STOPS));
    // The Update button, beside the title.
    if (any) {
      const Face bf = face::bodyStrong();
      const char* label = updating_ ? tr(STR_CF_TILE_UPDATING) : tr(STR_CF_UPDATE);
      const int bw = textWidth(r, bf, label) + 32;
      const int by = ui::kBackTop + ui::kBackH + (lineBox(face::pageTitle()) - 44) / 2;
      const int bx = ui::mx(right - bw, bw);
      ui::button(r, bx, by, bw, 44, label, updating_);
      if (!updating_) hits_.add(bx, by, bw, 44, HitUpdate);
    }
    auto* a = static_cast<Arrivals*>(heap_caps_malloc(sizeof(Arrivals), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!a) a = static_cast<Arrivals*>(malloc(sizeof(Arrivals)));
    if (!any || !a) {
      // Not set up: the way to the set-up.
      const Face nf = face::cardTitle();
      const Face sf = face::rowTitle();
      ui::textFrom(r, nf, ui::kSide, baseline(nf, y + 26), tr(STR_CF_TILE_NOT_YET));
      const int sy = y + 26 + lineBox(nf) + 14;
      ui::textFrom(r, sf, ui::kSide, baseline(sf, sy), tr(STR_CF_TILE_SET_UP));
      hits_.add(ui::kSide, sy - 10, w, lineBox(sf) + 20, HitStops);
      free(a);
      renderer.displayBuffer(HalDisplay::FAST_REFRESH);
      return;
    }
    int32_t offset = 0;
    const bool haveOffset = wx::deviceOffset(offset);
    // Under the title: when the arrivals were fetched, and that the last fetch did not bring them.
    {
      new (a) Arrivals();
      uint32_t asOf = 0;
      bool fetched = false;
      bool failed = false;
      for (int i = 0; i < 2; ++i) {
        if (!stop(i, *a)) continue;
        fetched = fetched || a->fetched;
        failed = failed || stopFailed(i);
        if (a->fetched && (asOf == 0 || a->asOf < asOf)) asOf = a->asOf;
      }
      char when[32] = {};
      if (fetched && asOf && haveOffset) {
        char t[16];
        wx::timeOfDay(asOf, offset, t, sizeof(t));
        snprintf(when, sizeof(when), tr(STR_CF_UPDATED_FORMAT), t);
      }
      const Face sf = face::rowValue();
      const Face bf = face::rowLabel();
      int x = ui::kSide;
      const int base = baseline(sf, y + 2);
      if (failed) {
        x += ui::textFrom(r, bf, x, base, tr(STR_COSMOS_RESULT_FAILED));
        if (when[0]) x += ui::textFrom(r, sf, x, base, " \xC2\xB7 ");
      }
      ui::textFrom(r, sf, x, base,
                   when[0]   ? when
                   : failed  ? ""
                   : fetched ? ""
                             : tr(STR_TRANSIT_NOT_LOADED),
                   kInk, right - x);
      y += 2 + lineBox(sf);
    }
    const uint32_t now = halClock.isAvailable() ? static_cast<uint32_t>(time(nullptr)) : 0;
    const int footH = std::max(54, lineBox(face::rowTitle()) + 20);
    const int footY = r.getScreenHeight() - 22 - footH;
    for (int i = 0; i < 2; ++i) {
      new (a) Arrivals();
      if (!stop(i, *a)) continue;
      y = drawStop(*a, y + 18, footY, now ? now : a->serverTime, offset, haveOffset, stopFailed(i));
    }
    free(a);
    // Stops: to the set-up.
    hairline(r, ui::kSide, footY, w);
    ui::listRow(r, footY, footH, tr(STR_TRANSIT_STOPS), nullptr, true, true);
    hits_.add(ui::kSide, footY, w, footH, HitStops);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }

 private:
  enum Hit : int16_t { HitUpdate = 1, HitStops };

  // One stop: its mark and name over a rule, then a column per direction. failed: the last fetch did not bring it.
  // Returns the y under it.
  int drawStop(const Arrivals& a, int y, const int limit, const uint32_t now, const int32_t offset, const bool clock,
               const bool failed) {
    const GfxRenderer& r = renderer;
    const int right = r.getScreenWidth() - ui::kSide;
    const int w = right - ui::kSide;
    const Face nf = face::cardTitle();
    constexpr int kMarkH = 30;
    const int headH = std::max(kMarkH, lineBox(nf));
    const glyph::LineMark mark = a.markStyle == 4 ? glyph::lineMark(4, a.mark[0] ? a.mark : a.line, a.count ? a.routes[0] : "")
                                                  : glyph::lineMark(a.markStyle, a.line, a.count ? a.routes[0] : "");
    const int mw = glyph::lineMarkWidth(r, mark, kMarkH, false);
    glyph::lineMark(r, mark, ui::mx(ui::kSide, mw), y + (headH - kMarkH) / 2, kMarkH, false);
    const int nx = ui::kSide + (mw > 0 ? mw + 12 : 0);
    ui::textFrom(r, nf, nx, baseline(nf, y + (headH - lineBox(nf)) / 2), a.stopName, kInk, right - nx);
    y += headH + 8;
    r.fillRect(ui::kSide, y, w, 2, true);
    y += 2;
    // The columns: the stop's direction, and the other one where the answer holds it.
    const int columns = a.hasOther ? 2 : 1;
    constexpr int kGap = 28;
    const int cw = (w - (columns - 1) * kGap) / columns;
    const Face lf = face::rowLabel();
    const Face mf = face::rowTitle();
    const Face cf = face::rowValue();
    const int rowH = std::max(34, lineBox(mf) + 8);
    int bottom = y;
    int live = 0;
    for (int c = 0; c < columns; ++c) {
      const int x = ui::kSide + c * (cw + kGap);
      const char* towards = c == 0 ? a.towards : a.otherTowards;
      char label[48];
      home::tiles::directionText(a.markStyle == 3 || home::tiles::boundWord(towards), towards, tr(STR_CF_TILE_TO_FORMAT), label,
                                 sizeof(label));
      int cy = y + 8;
      ui::textFrom(r, lf, x, baseline(lf, cy), label, kInk, cw);
      cy += lineBox(lf) + 4;
      hairline(r, ui::mx(x, cw), cy, cw);
      cy += 5;
      const uint32_t* times = c == 0 ? a.times : a.otherTimes;
      const int count = a.fetched ? (c == 0 ? a.count : a.otherCount) : 0;
      for (int i = 0; i < count && cy + rowH <= limit - 8; ++i) {
        if (now != 0 && times[i] + 30 < now) continue;  // gone
        ++live;
        char mins[24];
        const uint32_t ahead = now != 0 && times[i] > now ? times[i] - now : 0;
        if (ahead < 60) {
          snprintf(mins, sizeof(mins), "%s", tr(STR_CF_TILE_NOW));
        } else {
          snprintf(mins, sizeof(mins), tr(STR_CF_TILE_MIN_FORMAT), static_cast<int>(ahead / 60));
        }
        const int base = baseline(mf, cy + (rowH - lineBox(mf)) / 2);
        char t[16] = "";
        if (clock) {
          const int64_t local = static_cast<int64_t>(times[i]) + offset;
          wx::clockText(static_cast<int>(((local % 86400) + 86400) % 86400 / 60), false, t, sizeof(t));
        }
        // Two hours or more ahead: the clock time alone says it better than "311 min".
        if (clock && ahead >= 2 * 3600) {
          ui::textFrom(r, mf, x, base, t);
        } else {
          ui::textFrom(r, mf, x, base, mins);
          if (clock) ui::textTo(r, cf, x + cw, base, t);
        }
        cy += rowH;
      }
      bottom = std::max(bottom, cy);
    }
    // Fetched, and no train to show. The answer held none for the stop: "None soon", as the tile says it (6p; the
    // Update button fetches again). The trains it held have all gone by: what a tap does.
    if (a.fetched && live == 0 && bottom + 44 <= limit) {
      const Face tf = face::cardTitle();
      const int listed = a.count + (a.hasOther ? a.otherCount : 0);
      if (home::tiles::noneSoon(listed, failed)) {
        ui::textFrom(r, tf, ui::kSide, baseline(tf, bottom + 10), tr(STR_CF_TILE_NO_ARRIVALS), kInk, w);
      } else {
        ui::textFrom(r, tf, ui::kSide, baseline(tf, bottom + 10), tr(STR_CF_TILE_TAP_REFRESH));
        hits_.add(ui::kSide, bottom, w, lineBox(tf) + 20, HitUpdate);
      }
      bottom += 10 + lineBox(tf) + 4;
    }
    return bottom;
  }

  void update(const bool tapped = true) {
    if (tapped) haptic_feedback::touchAction();
    // Blocks until the fetch is done or gives up; the button says "Updating" meanwhile. The Wi-Fi session ends
    // with its quiet restart, which comes back to this page (kReturnToTransit is net::Screen::Transit's value).
    {
      RenderLock lock(*this);
      updating_ = true;
    }
    requestUpdateAndWait();
    // 7b2: the stops' feeds only (the page's own part); Back or Home while it runs ends it and leaves the page.
    const RefreshResult result = refresh(kFetchArrivals, nullptr, kReturnToTransit);
    LOG_INF("TRANSIT", "Update: %s", resultText(result));
    if (leaveAfterUpdate(*this)) return;
    {
      RenderLock lock(*this);
      updating_ = false;
    }
    requestUpdate();
  }

  ui::HitTable hits_;
  const char* backLabel_;
  bool updating_ = false;
  bool updateOnOpen_ = false;  // after a session's restart that came before its jobs: Update runs by itself
};

}  // namespace

std::unique_ptr<Activity> makeTransitPage(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                          const char* backLabel, const bool updateOnOpen) {
  return std::unique_ptr<Activity>(new (std::nothrow) TransitPageActivity(
      renderer, mappedInput, backLabel ? backLabel : tr(STR_PAPP_APPS), updateOnOpen));
}

}  // namespace cf::cosmos

#endif  // CROSSFADE_AUDIO
