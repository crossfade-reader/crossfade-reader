#include "CfDeviceInfoActivity.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalFrontlight.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <HalSystem.h>
#include <HalTiltSensor.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <esp_mac.h>

#include <algorithm>
#include <cstdio>
#include <string>

#include "CfPaginate.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "activities/settings/AboutActivity.h"
#include "components/UITheme.h"
#include "crossfade/about/CfAboutText.h"
#include "crossfade/about/CfVersion.h"
#include "util/ButtonNavigator.h"
#if CROSSFADE_AUDIO_LE
#include "audio/LeAudioLink.h"
#endif

namespace cf::settings {

namespace {

constexpr int kMaxScreens = 12;
// A screen break leaves at least two rows of a section on each side (no row alone under its label).
constexpr int kKeep = 2;
constexpr int kGap = 12;      // between a label and the value beside it
constexpr int kFooterH = 54;  // the "1 of N" footer on the bottom edge: a 2 px rule, then 52 px
// Section labels as on the Settings pages.
constexpr int kLabelPadTop = 16;
constexpr int kLabelPadBottom = 4;

// The page's measures, from the screen the renderer reports.
struct Frame {
  int left, right, width, footerTop, bottomAlone, bottomPaged;
  explicit Frame(const GfxRenderer& r)
      : left(ui::kSide),
        right(r.getScreenWidth() - ui::kSide),
        width(r.getScreenWidth() - 2 * ui::kSide),
        footerTop(r.getScreenHeight() - kFooterH),
        bottomAlone(r.getScreenHeight() - 8),
        bottomPaged(r.getScreenHeight() - kFooterH - 4) {}
};

int labelHeight() { return kLabelPadTop + lineBox(face::label()) + kLabelPadBottom; }

// A one-line row: the label at the chosen size and 20 px of air, at least 50 px (the Settings pages).
int lineRowHeight() { return std::max(50, lineBox(face::rowLabel()) + 20); }

// The brand card at the top of the page: 12 px under the title, then the card (no button).
constexpr int kBrandGap = 12;
int brandCard(const GfxRenderer& r, const int y, const char* version, const bool measureOnly) {
  int btnY = 0;
  return ui::card(r, y, tr(STR_CF_PRODUCT), version, tr(STR_CF_ABOUT_NOTE), nullptr, btnY, measureOnly,
                  /*statusBelow=*/true, /*brandMark=*/true);
}

// A row of two lines or more: label (and value) lines and 20 px of air, at least 62 px (the Settings pages' rows
// with a line under the label).
int stackedRowHeight(const int textHeight) { return std::max(62, textHeight + 20); }

int centred(const Face& f, const int y, const int h) { return baseline(f, y + (h - lineBox(f)) / 2); }

int wrappedLines(const GfxRenderer& r, const Face& f, const char* s, const int width, const int maxLines) {
  return std::max(1, static_cast<int>(r.wrappedText(f.id, s, width, maxLines, f.style).size()));
}

// Back closes the page; a vertical swipe, the side buttons or the footer turn it. page_, pages_ and the hits are
// the render task's too: read and written under the render lock.
struct Input {
  bool close = false;
  bool repaint = false;
  bool tapped = false;  // something on the page answered a tap
  int hit = 0;          // the id of a hit other than the footer
};

Input pagedInput(Activity& owner, const MappedInputManager& in, const ui::HitTable& hits, int& page,
                 const int& pages, const int footerId, ui::PageFocus& focus) {
  Input out;
  if (in.wasReleased(MappedInputManager::Button::Back)) {
    out.close = true;
    return out;
  }
  if (ui::focusShown()) {
    // The keys (8a): the ring on the links, and the screens turned at their ends and by Left/Right.
    const ui::FocusPass p = focus.pass(in, hits, true, &page, &pages);
    out.repaint = p.kind == ui::FocusPass::Kind::Moved;
    if (p.kind == ui::FocusPass::Kind::Tap) out.hit = p.hit.id;
    return out;
  }
  RenderLock lock(owner);
  const int before = page;
  bool pressed = false;
  const auto swipe = in.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) {
    page = swipe == MappedInputManager::SwipeDir::Up ? std::min(page + 1, pages - 1) : std::max(page - 1, 0);
    pressed = true;
  }
  ButtonNavigator::onNextPress([&] {
    if (page + 1 < pages) ++page;
    pressed = true;
  });
  ButtonNavigator::onPreviousPress([&] {
    if (page > 0) --page;
    pressed = true;
  });
  if (pressed) {
    out.repaint = page != before;
    return out;
  }
  int tx = 0;
  int ty = 0;
  if (!in.wasScreenTapped(tx, ty)) return out;
  const ui::Hit* h = hits.find(tx, ty);
  if (!h) return out;
  out.tapped = true;
  if (h->id == footerId) {
    page = page + 1 < pages ? page + 1 : 0;
    out.repaint = true;
  } else {
    out.hit = h->id;
  }
  return out;
}

// The keys pass over the footer (8a): they turn the screens themselves. ctx: the footer's id.
bool skipFooter(const ui::Hit& h, const void* ctx) { return h.id == *static_cast<const int16_t*>(ctx); }

// The "1 of N" footer with its next-page link, and its tap (the right half, as the Settings pages).
void drawFooter(const GfxRenderer& r, const Frame& f, ui::HitTable& hits, const int page, const int pages,
                const int footerId) {
  if (pages <= 1) return;
  ui::pageFooter(r, page, pages, page + 1 < pages ? tr(STR_PAPP_NEXT_PAGE) : tr(STR_PAPP_FIRST_PAGE));
  const int w = r.getScreenWidth();
  hits.add(ui::mx(w / 2, w / 2), f.footerTop + 2, w / 2, kFooterH - 2, footerId);
}

// The section of the block at `from`: its own heading, or the last one before it (drawn again atop a screen that
// continues a section).
template <typename T>
const char* sectionAt(const T* items, const int from) {
  const char* heading = nullptr;
  for (int i = 0; i <= from; ++i) {
    if (items[i].heading) heading = items[i].heading;
  }
  return heading;
}

// The statement's paragraphs: 14 px under the row above, 6 px between paragraphs, the card note's line step.
constexpr int kTextTop = 14;
constexpr int kTextNext = 6;
constexpr int kTextMaxLines = 6;
int textStep(const Face& f) { return lineBox(f) + 3; }
// A value under its label wraps to at most this many lines (the earbuds' names).
constexpr int kValueLines = 2;

}  // namespace

// --- Device info -----------------------------------------------------------------------------------------------

char* CfDeviceInfoActivity::add(const Kind kind, const char* heading, const char* label, const char* text) {
  static char spare[sizeof(values_[0])];
  if (count_ >= kMaxBlocks) {
    LOG_ERR("DEVINFO", "More rows than kMaxBlocks");
    return spare;
  }
  char* value = values_[count_];
  value[0] = '\0';
  blocks_[count_++] = Block{kind, heading, label, text ? text : value};
  return value;
}

void CfDeviceInfoActivity::onEnter() {
  Activity::onEnter();
  static constexpr int16_t kFooter = HitFooter;
  focus_ = ui::PageFocus(skipFooter, &kFooter);
  // The used-space scan walks the whole FAT (seconds on a large card): answer the press with "Loading" first, as
  // CrossPoint's About page does. onEnter runs without the render lock; take it for the popup.
  {
    RenderLock lock(*this);
    GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  }
  // The firmware does not boot without a card, so there always is one.
  constexpr size_t kCap = sizeof(values_[0]);
  char sdSize[kCap];
  char sdUsed[kCap];
  char sdFree[kCap];
  const uint64_t sdTotal = Storage.sdTotalBytes();
  snprintf(sdSize, kCap, "%s", about_info::formatBytes(sdTotal).c_str());
  uint64_t used = 0;
  if (Storage.sdUsedBytes(used)) {
    snprintf(sdUsed, kCap, "%s", about_info::formatBytes(used).c_str());
    snprintf(sdFree, kCap, "%s", about_info::formatBytes(used <= sdTotal ? sdTotal - used : 0).c_str());
  } else {
    snprintf(sdUsed, kCap, "Error.");
    snprintf(sdFree, kCap, "Error.");
  }

  RenderLock lock(*this);
  count_ = 0;
  page_ = 0;
  // Fixed after boot, read once here. BoardConfig::ACTIVE is what was detected at start-up (the profile, and the
  // display controller found on the bus).
  // The mark and the name, CrossFade's whole version under them, and the note (what the About card carried; drawn in
  // render()).
  add(Kind::Brand, nullptr, nullptr, about::crossfadeVersion());
  {
    char base[32];
    snprintf(add(Kind::Value, "Firmware", "Based on"), kCap, "CrossPoint Reader %s",
             about::upstreamNumber(about::crosspointVersion(), base, sizeof(base)));
  }

  snprintf(add(Kind::Value, "Device", "Device"), kCap, "%s", BoardConfig::ACTIVE.name);
  snprintf(add(Kind::Value, nullptr, "Chip"), kCap, "%s rev %u", ESP.getChipModel(),
           static_cast<unsigned>(ESP.getChipRevision()));
  snprintf(add(Kind::Value, nullptr, "Flash"), kCap, "%u MB",
           static_cast<unsigned>(ESP.getFlashChipSize() / (1024u * 1024u)));
  {
    const uint16_t pct = powerManager.getBatteryPercentage();
    snprintf(add(Kind::Value, nullptr, "Battery"), kCap, "%u%%", static_cast<unsigned>(pct > 100 ? 100 : pct));
  }
#if CROSSFADE_AUDIO_LE
  {
    // The remembered devices, in the link's order (read from what the link keeps; no radio is started).
    constexpr int kMax = 8;
    audio::LeDevice rows[kMax];
    const char* names[kMax];
    int saved = 0;
    if (audio::LeLink* link = audio::defaultLeLink()) {
      const int n = link->devices(rows, kMax);
      for (int i = 0; i < n; ++i) {
        if (rows[i].saved) names[saved++] = rows[i].name;
      }
    }
    char* value = add(Kind::Value, nullptr, "Earbuds");
    about::earbudsValue(names, saved, 40, value, kCap);
  }
#endif

  snprintf(add(Kind::Value, "Storage", "SD card"), kCap, "%s", sdSize);
  snprintf(add(Kind::Value, nullptr, "Used"), kCap, "%s", sdUsed);
  snprintf(add(Kind::Value, nullptr, "Free"), kCap, "%s", sdFree);

  {
    // The profile names a boot default; boards that probe their panel can run another driver, which knows which.
    const char* live = display.controllerName();
    snprintf(add(Kind::Value, "Hardware", "Display controller"), kCap, "%s",
             live ? live : about_info::displayControllerName(BoardConfig::ACTIVE.displayController));
  }
#if FREEINK_DEVICE_PICCO
  {
    const char* panel = display.panelName();
    snprintf(add(Kind::Value, nullptr, "Display panel"), kCap, "%s", panel ? panel : "Unknown");
  }
#endif
  snprintf(add(Kind::Value, nullptr, "Resolution"), kCap, "%ux%u",
           static_cast<unsigned>(BoardConfig::ACTIVE.displayWidth),
           static_cast<unsigned>(BoardConfig::ACTIVE.displayHeight));
  {
    const char* touch = about_info::touchControllerName(BoardConfig::ACTIVE.touch.controller);
    snprintf(add(Kind::Value, nullptr, "Touch"), kCap, "%s", touch ? touch : "No");
  }
  snprintf(add(Kind::Value, nullptr, "Front light"), kCap, "%s", Frontlight.present() ? "Yes" : "No");
  snprintf(add(Kind::Value, nullptr, "RTC"), kCap, "%s", halClock.isAvailable() ? "Yes" : "No");
  snprintf(add(Kind::Value, nullptr, "Tilt sensor"), kCap, "%s", halTiltSensor.isAvailable() ? "Yes" : "No");
  {
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(add(Kind::Value, nullptr, "MAC address"), kCap, "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2],
             mac[3], mac[4], mac[5]);
  }
#if FREEINK_DEVICE_EEGO_A4
  {
    uint32_t uid = 0;
    char* value = add(Kind::Value, nullptr, "UID");
    if (HalSystem::getEegoUid(uid)) {
      snprintf(value, kCap, "%lu", static_cast<unsigned long>(uid));
    } else {
      snprintf(value, kCap, "Error.");
    }
  }
#endif

  add(Kind::Link, "Legal", "Licences");
  add(Kind::Text, nullptr, nullptr, tr(STR_CF_ABOUT_STATEMENT));
#if CROSSFADE_AUDIO_LE
  add(Kind::Text, nullptr, nullptr, tr(STR_CF_ABOUT_LE_EXPERIMENTAL));
#endif
  lock.unlock();
  requestUpdate();
}

void CfDeviceInfoActivity::openLicences() {
  auto page = makeUniqueNoThrow<CfLicencesActivity>(renderer, mappedInput);
  if (!page) {
    LOG_ERR("DEVINFO", "OOM: CfLicencesActivity");
    return;
  }
  startActivityForResult(std::move(page), [this](const ActivityResult&) { requestUpdate(); });
}

void CfDeviceInfoActivity::loop() {
  const Input in = pagedInput(*this, mappedInput, hits_, page_, pages_, HitFooter, focus_);
  if (in.close) {
    finish();
    return;
  }
  if (in.tapped) haptic_feedback::touchAction();
  if (in.hit == HitLicences) {
    openLicences();
    return;
  }
  if (in.repaint) requestUpdate();
}

void CfDeviceInfoActivity::render(RenderLock&&) {
  renderer.clearScreen();
  hits_.clear();
  ui::statusBar(renderer);
  const int top = ui::pageHeader(renderer, ui::kBackTop, tr(STR_SETTINGS_GENERAL), tr(STR_CF_DEVICE_INFO));
  const Frame f(renderer);
  const Face lf = face::rowLabel();
  const Face vf = face::rowValue();
  const Face nf = face::note();

  // Each block's height at the chosen text size; a value too wide to sit beside its label goes under it.
  PageRow rows[kMaxBlocks];
  uint8_t valueLines[kMaxBlocks] = {};  // > 0: the value goes under its label, on this many lines
  int textTop[kMaxBlocks] = {};
  for (int i = 0; i < count_; ++i) {
    const Block& b = blocks_[i];
    int h = lineRowHeight();
    if (b.kind == Kind::Brand) {
      // No section label of its own.
      rows[i] = PageRow{kBrandGap + brandCard(renderer, 0, b.text, true), 0, false};
      continue;
    }
    if (b.kind == Kind::Value &&
        textWidth(renderer, lf, b.label) + kGap + textWidth(renderer, vf, b.text) > f.width) {
      valueLines[i] = static_cast<uint8_t>(wrappedLines(renderer, vf, b.text, f.width, kValueLines));
      h = stackedRowHeight(lineBox(lf) + 2 + valueLines[i] * lineBox(vf));
    } else if (b.kind == Kind::Text) {
      textTop[i] = i > 0 && blocks_[i - 1].kind == Kind::Text ? kTextNext : kTextTop;
      h = textTop[i] + wrappedLines(renderer, nf, b.text, f.width, kTextMaxLines) * textStep(nf);
    }
    rows[i] = PageRow{h, labelHeight(), b.heading != nullptr};
  }
  int starts[kMaxScreens];
  pages_ = paginate(rows, count_, top, top, f.bottomAlone, f.bottomPaged, starts, kMaxScreens, kKeep);
  page_ = std::max(0, std::min(page_, pages_ - 1));
  const int from = starts[page_];
  const int to = page_ + 1 < pages_ ? starts[page_ + 1] : count_;

  int y = top;
  for (int i = from; i < to; ++i) {
    const Block& b = blocks_[i];
    if (b.kind != Kind::Brand && (i == from || b.heading)) {
      y = ui::sectionLabel(renderer, y, kLabelPadTop, kLabelPadBottom, b.heading ? b.heading : sectionAt(blocks_, i));
    }
    const int h = rows[i].height;
    // The rule under a row is left out before a new section and at the foot of the screen (the Settings pages).
    const bool separator = i + 1 < to && !blocks_[i + 1].heading;
    switch (b.kind) {
      case Kind::Brand:
        brandCard(renderer, y + kBrandGap, b.text, false);
        break;
      case Kind::Value:
        if (valueLines[i]) {
          const int labelTop = y + (h - (lineBox(lf) + 2 + valueLines[i] * lineBox(vf))) / 2;
          ui::textFrom(renderer, lf, f.left, baseline(lf, labelTop), b.label, kInk, f.width);
          paragraph(renderer, vf, f.left, baseline(vf, labelTop + lineBox(lf) + 2), f.width, lineBox(vf), b.text,
                    kValueLines, kGrey);
        } else {
          const int valueW = textWidth(renderer, vf, b.text);
          ui::textFrom(renderer, lf, f.left, centred(lf, y, h), b.label, kInk, f.width - valueW - kGap);
          ui::textTo(renderer, vf, f.right, centred(vf, y, h), b.text, kGrey);
        }
        if (separator) hairline(renderer, f.left, y + h - 1, f.width);
        break;
      case Kind::Link:
        ui::chevronRow(renderer, y, h, b.label, nullptr, separator);
        hits_.add(f.left, y, f.width, h, HitLicences);
        break;
      case Kind::Text:
        paragraph(renderer, nf, f.left, baseline(nf, y + textTop[i]), f.width, textStep(nf), b.text, kTextMaxLines,
                  kGrey);
        break;
    }
    y += h;
  }
  drawFooter(renderer, f, hits_, page_, pages_, HitFooter);
  focus_.ring(renderer, hits_);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

// --- Licences --------------------------------------------------------------------------------------------------

namespace {

struct Component {
  const char* heading;  // the group it starts; nullptr = the group of the one before
  const char* name;
  const char* licence;
};

// Names and licence identifiers, plain English as Device info. Where each comes from: NOTICE (CrossFade's
// additions), licenses/README.md (the table of third-party material), licenses/fonts.txt, licenses/borrowed-code.txt,
// licenses/hyphenation.txt, and the LICENSE files in lib/ and freeink-sdk/; AnimatedGIF: the LICENSE in its
// PlatformIO package (Apache-2.0, BitBank Software); the icons: Lucide's LICENSE (ISC, with Feather's MIT for the
// icons Lucide took from Feather), in the freeink-sdk submodule libs/assets/Icons/lucide. "Licence to be confirmed"
// where the repository has no notice.
constexpr Component kComponents[] = {
    {"Firmware and platform", "This firmware, as a whole", "GPL-3.0"},
    {nullptr, "CrossPoint Reader", "MIT"},
    {nullptr, "FreeInk SDK", "MIT"},
    {nullptr, "ESP-IDF", "Apache-2.0"},
    {nullptr, "Arduino-ESP32", "LGPL-2.1-or-later"},
    {nullptr, "GCC runtime libraries", "GPL-3.0 with GCC Runtime Library Exception"},
    {"Libraries", "wolfSSL", "GPL-2.0-or-later"},
    {nullptr, "NimBLE-Arduino", "Apache-2.0"},
    {nullptr, "WebSockets", "LGPL-2.1-or-later"},
    {nullptr, "ArduinoJson", "MIT"},
    {nullptr, "SdFat", "MIT"},
    {nullptr, "QRCode", "MIT"},
    {nullptr, "PNGdec", "Apache-2.0"},
    {nullptr, "JPEGDEC", "Apache-2.0"},
    {nullptr, "AnimatedGIF", "Apache-2.0"},
    {nullptr, "Expat", "MIT"},
    {nullptr, "miniz", "MIT"},
    {nullptr, "uzlib", "Zlib"},
    {nullptr, "FreeType", "FTL"},
    {nullptr, "stb_truetype", "MIT or public domain"},
    {nullptr, "Lucide icons", "ISC"},
    {nullptr, "Feather icons", "MIT"},
    {nullptr, "MiniBidi", "MIT"},
    {nullptr, "EPDiy font data layouts", "LGPL-3.0"},
    {nullptr, "HTML entities table (diy-esp32-epub-reader)", "MIT"},
    {nullptr, "Unicode data", "Unicode-3.0"},
    {nullptr, "SUMI (apps and games)", "MIT"},
    {nullptr, "Astronomy Engine", "MIT"},
    {nullptr, "JSZip (web page)", "MIT or GPL-3.0"},
    {nullptr, "pako, lie, readable-stream, setImmediate (web page)", "MIT"},
    {nullptr, "EPUB Optimizer Pro, EPUB Baseline JPEG Converter (web page)", "MIT"},
    {"Audio", "minimp3", "CC0-1.0"},
    {nullptr, "dr_flac", "Unlicense or MIT-0"},
    {nullptr, "Sonic", "Apache-2.0"},
#if CROSSFADE_AAC
    {nullptr, "esp_audio_codec (AAC decoder)", "Espressif Modified MIT"},
#endif
    {nullptr, "ESP-IDF USB Host Library", "Apache-2.0"},
    {nullptr, "usb_host_uac", "Apache-2.0"},
#if CROSSFADE_AUDIO_LE
    {nullptr, "liblc3", "Apache-2.0"},
#endif
    {"Fonts", "Inter", "OFL-1.1"},
    {nullptr, "Noto Sans", "OFL-1.1"},
    {nullptr, "Ubuntu", "Ubuntu Font Licence 1.0"},
    {nullptr, "Noto Sans Symbols 2 (chess pieces)", "OFL-1.1"},
    {"Hyphenation", "French, German, Spanish, Italian, Polish", "MIT"},
    {nullptr, "Portuguese", "BSD-3-Clause"},
    {nullptr, "Russian, Swedish, Ukrainian", "LPPL"},
    {nullptr, "English, Finnish", "Own notice: free to copy and distribute"},
};
constexpr int kComponentCount = sizeof(kComponents) / sizeof(kComponents[0]);
constexpr int kNameLines = 3;
constexpr int kLicenceLines = 2;

}  // namespace

void CfLicencesActivity::onEnter() {
  Activity::onEnter();
  static constexpr int16_t kFooter = HitFooter;
  focus_ = ui::PageFocus(skipFooter, &kFooter);
  requestUpdate();
}

void CfLicencesActivity::loop() {
  const Input in = pagedInput(*this, mappedInput, hits_, page_, pages_, HitFooter, focus_);
  if (in.close) {
    finish();
    return;
  }
  if (in.tapped) haptic_feedback::touchAction();
  if (in.repaint) requestUpdate();
}

void CfLicencesActivity::render(RenderLock&&) {
  renderer.clearScreen();
  hits_.clear();
  ui::statusBar(renderer);
  const int top = ui::pageHeader(renderer, ui::kBackTop, tr(STR_CF_DEVICE_INFO), "Licences");
  const Frame f(renderer);
  const Face lf = face::rowLabel();
  const Face nf = face::note();

  // Name (bold, wrapping) over its licence (grey), each row as tall as its lines.
  PageRow rows[kComponentCount];
  int textH[kComponentCount];
  uint8_t nameLines[kComponentCount];
  for (int i = 0; i < kComponentCount; ++i) {
    const Component& c = kComponents[i];
    nameLines[i] = static_cast<uint8_t>(wrappedLines(renderer, lf, c.name, f.width, kNameLines));
    textH[i] = nameLines[i] * lineBox(lf) + 2 + wrappedLines(renderer, nf, c.licence, f.width, kLicenceLines) * lineBox(nf);
    rows[i] = PageRow{stackedRowHeight(textH[i]), labelHeight(), c.heading != nullptr};
  }
  int starts[kMaxScreens];
  pages_ = paginate(rows, kComponentCount, top, top, f.bottomAlone, f.bottomPaged, starts, kMaxScreens, kKeep);
  page_ = std::max(0, std::min(page_, pages_ - 1));
  const int from = starts[page_];
  const int to = page_ + 1 < pages_ ? starts[page_ + 1] : kComponentCount;

  int y = top;
  for (int i = from; i < to; ++i) {
    const Component& c = kComponents[i];
    if (i == from || c.heading) {
      y = ui::sectionLabel(renderer, y, kLabelPadTop, kLabelPadBottom, c.heading ? c.heading : sectionAt(kComponents, i));
    }
    const int h = rows[i].height;
    const int nameTop = y + (h - textH[i]) / 2;
    paragraph(renderer, lf, f.left, baseline(lf, nameTop), f.width, lineBox(lf), c.name, kNameLines, kInk);
    paragraph(renderer, nf, f.left, baseline(nf, nameTop + nameLines[i] * lineBox(lf) + 2), f.width, lineBox(nf),
              c.licence, kLicenceLines, kGrey);
    if (i + 1 < to && !kComponents[i + 1].heading) hairline(renderer, f.left, y + h - 1, f.width);
    y += h;
  }
  drawFooter(renderer, f, hits_, page_, pages_, HitFooter);
  focus_.ring(renderer, hits_);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

}  // namespace cf::settings

#endif  // CROSSFADE_AUDIO
