#include "CfUi.h"

#include <GfxRenderer.h>

#include "audio/AudioConfig.h"

extern GfxRenderer renderer;

namespace cf::ui {
int screenW() { return renderer.getScreenWidth(); }
int screenH() { return renderer.getScreenHeight(); }
}  // namespace cf::ui

#if CROSSFADE_AUDIO

#include <HalClock.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "CrossPointSettings.h"
#include "components/HeaderBackTapTarget.h"
#include "images/CrossFadeCardMark.h"

namespace cf::ui {

namespace {

// Baseline of face f centred in a box of height h at y (CSS: a flex row with align-items: center).
int centredBase(const Face& f, const int y, const int h) { return baseline(f, y + (h - lineBox(f)) / 2); }

// The CrossFade mark on the About card (images/CrossFadeCardMark.h, scripts/gen_crossfade_boot_art.py --card-mark):
// the boot screen's S-curve, drawn at the card's sizes, its fading pieces in the 2 pixel dither (75, 75, 50, 50
// and 25 %, the finest grain the panel has). The boot mark's 3 pixel steps (89 % to 44 %) break a 4 to 5 px stroke
// into specks at this size, and the curve's light end no longer reads as a fade. Steps: paper, ink, then the five
// lighter pieces.
constexpr uint8_t kCardMarkLevel[7] = {kPaper, kInk, 12, 12, 8, 8, 4};

// The largest mark no taller than h (the smallest when none is).
const CfCardMarkSize& cardMarkFor(const int h) {
  const CfCardMarkSize* best = &CfCardMarks[0];
  for (const CfCardMarkSize& m : CfCardMarks) {
    if (m.height <= h) best = &m;
  }
  return *best;
}

// Pixel by pixel through drawPixel (the screen's orientation applies), the dither counted from the mark's own corner
// so it looks the same wherever the card lands. Night mode turns the whole frame over, the fade with it.
void cardMark(const GfxRenderer& r, const CfCardMarkSize& m, const int x0, const int y0) {
  int pos = 0;
  for (size_t i = 0; i < m.bytes; ++i) {
    const uint8_t step = m.runs[i] >> 5;
    int len = (m.runs[i] & 31) + 1;
    if (len == 32 && i + 1 < m.bytes) len = 32 + m.runs[++i];
    if (step != 0) {
      for (int k = 0; k < len; ++k) {
        const int dx = (pos + k) % m.width;
        const int dy = (pos + k) / m.width;
        if (ditherInk(dx, dy, kCardMarkLevel[step])) r.drawPixel(x0 + dx, y0 + dy, true);
      }
    }
    pos += len;
  }
}

// --- The About card's title fades like the wordmark (a mock-up, two variants to compare) ------------------------
// The boot wordmark (CfBootArt.cpp kWordLevel): "Cross" in ink, then F, a, d and e at #333, #555, #747474 and
// #949494. On the card they are dithered in the mark's 2 pixel pattern (75, 50 or 25 %; the 3 pixel pattern breaks
// a 4 px stroke into specks). CF_ABOUT_FADE picks the steps: 1 = A, 2 = B. The simulator's CF_ABOUT_FADE=A|B|ink
// overrides it; "ink" draws the four letters one by one in black, which must give the one-call word pixel for pixel.
//   A, the brand ramp: the nearest step for each grey (75, 75, 50 %), the e one step lighter (25 %) than its
//      nearest, so that it stays lighter than the d.
//   B, gentler: the e at 50 %, the same as the d, for when 25 % breaks the e up.
#ifndef CF_ABOUT_FADE
#define CF_ABOUT_FADE 2
#endif
constexpr char kBrandWord[] = "CrossFade";
constexpr int kBrandSolid = 5;  // "Cross"
constexpr uint8_t kTitleFadeA[4] = {12, 12, 8, 4};
constexpr uint8_t kTitleFadeB[4] = {12, 12, 8, 8};

const uint8_t* titleFade() {
#ifdef SIMULATOR
  static constexpr uint8_t kInkOnly[4] = {kInk, kInk, kInk, kInk};
  if (const char* v = getenv("CF_ABOUT_FADE")) {
    if (*v == 'A') return kTitleFadeA;
    if (*v == 'B') return kTitleFadeB;
    if (*v == 'i') return kInkOnly;
  }
#endif
  return CF_ABOUT_FADE == 2 ? kTitleFadeB : kTitleFadeA;
}

// "Cross" in one call, then each letter of "Fade" at its step, where one call for the whole word puts it: the
// renderer snaps each advance together with the kerning to the next letter, so a letter's pen position is the
// width of the word up to and including it, less its own advance. The dither counts from (ax, ay). Any other
// title, or one that has to be shortened, is drawn black as before.
void brandTitle(const GfxRenderer& r, const Face& f, const int x, const int base, const char* title, const int maxW,
                const int ax, const int ay) {
  if (!title || std::strcmp(title, kBrandWord) != 0 || textWidth(r, f, title) > maxW) {
    text(r, f, x, base, title, kInk, maxW);
    return;
  }
  char upTo[sizeof(kBrandWord)] = {};
  std::memcpy(upTo, kBrandWord, kBrandSolid);
  text(r, f, x, base, upTo, kInk);
  const uint8_t* levels = titleFade();
  for (int i = kBrandSolid; kBrandWord[i]; ++i) {
    upTo[i] = kBrandWord[i];
    const char letter[2] = {kBrandWord[i], 0};
    textAnchored(r, f, x + textWidth(r, f, upTo) - textWidth(r, f, letter), base, letter, levels[i - kBrandSolid],
                 ax, ay);
  }
}

}  // namespace

int textStart(const GfxRenderer& r, const Face& f, const int x, const int w, const int base, const char* s,
              const uint8_t level, const int maxW) {
  if (!rtl()) return text(r, f, x, base, s, level, maxW);
  return textRight(r, f, x + w, base, s, level, maxW);
}

namespace {
// The MirrorSpan in force (render task only); a width under 0 is the screen.
int spanX = 0;
int spanW = -1;
}  // namespace

MirrorSpan::MirrorSpan(const int x, const int w) : prevX_(spanX), prevW_(spanW) {
  spanX = x;
  spanW = w;
}

MirrorSpan::~MirrorSpan() {
  spanX = prevX_;
  spanW = prevW_;
}

int MirrorSpan::x() { return spanW < 0 ? 0 : spanX; }
int MirrorSpan::w() { return spanW < 0 ? screenW() : spanW; }

int textFrom(const GfxRenderer& r, const Face& f, const int x, const int base, const char* s, const uint8_t level,
             const int maxW) {
  // Right to left it ends where x mirrors to: 2 * spanX + spanW - x.
  return textStart(r, f, x, 2 * MirrorSpan::x() + MirrorSpan::w() - 2 * x, base, s, level, maxW);
}

int textTo(const GfxRenderer& r, const Face& f, const int xRight, const int base, const char* s, const uint8_t level,
           const int maxW) {
  if (!rtl()) return textRight(r, f, xRight, base, s, level, maxW);
  return text(r, f, 2 * MirrorSpan::x() + MirrorSpan::w() - xRight, base, s, level, maxW);
}

void chevronNext(const GfxRenderer& r, const int x, const int y, const uint8_t level) {
  if (rtl()) {
    chevronLeft(r, mx(x, 10), y, level);
  } else {
    chevronRight(r, x, y, level);
  }
}

void chevronBack(const GfxRenderer& r, const int x, const int y, const uint8_t level) {
  if (rtl()) {
    chevronRight(r, mx(x, 10), y, level);
  } else {
    chevronLeft(r, x, y, level);
  }
}

void backTarget(const int x, const int y, const int w, const int h) { HeaderBackTapTarget::set(mx(x, w), y, w, h); }

void statusBar(const GfxRenderer& r, const int y0) {
  const Face f = face::status();
  const int base = y0 + 24;  // 14 px line box centred in the 22 px under the 8 px top padding
  char clock[12];
  if (SETTINGS.clockShowInHeader && halClock.isAvailable() &&
      halClock.formatTime(clock, sizeof(clock), SETTINGS.clockFormat == 1)) {
    text(r, f, kStatusSide, base, clock);
  }
  const uint16_t raw = powerManager.getBatteryPercentage();
  const int percent = raw > 100 ? 100 : raw;
  // 28 x 14 icon, 2 px border, 1 px air, the charge as a bar inside.
  const int ix = screenW() - kStatusSide - 28;
  const int iy = y0 + 12;
  frame(r, ix, iy, 28, 14, 2);
  const int inner = 22;
  r.fillRect(ix + 3, iy + 3, inner * percent / 100, 8, true);
  if (gpio.isUsbConnected()) {
    // Charging: a white notch through the bar.
    r.fillRect(ix + 13, iy + 3, 2, 8, percent < 50 ? true : false);
  }
  if (SETTINGS.hideBatteryPercentage != CrossPointSettings::HIDE_ALWAYS) {
    char pct[8];
    snprintf(pct, sizeof(pct), "%d%%", percent);
    textRight(r, f, ix - 6, base, pct);
  }
}

int pageHeader(const GfxRenderer& r, const int top, const char* backLabel, const char* title, const int titleMaxW) {
  if (backLabel && *backLabel) {
    chevronBack(r, kSide, top + 14, kGrey);
    const Face lf = face::bodyMedium();
    const int w = textFrom(r, lf, kSide + 16, top + 27, backLabel, kGrey);
    backTarget(kSide, top, 16 + w, kBackH);
  } else {
    HeaderBackTapTarget::clear();
  }
  const Face tf = face::pageTitle();
  textFrom(r, tf, kSide, baseline(tf, top + kBackH), title, kInk, titleMaxW > 0 ? titleMaxW : contentW());
  return top + kBackH + lineBox(tf);
}

void backLink(const GfxRenderer& r, const int x, const int top, const int h, const char* label) {
  const Face f = face::bodyStrong();
  chevronBack(r, x, top + (h - 16) / 2);
  const int w = textFrom(r, f, x + 16, centredBase(f, top, h), label);
  backTarget(x, top, 16 + w, h);
}

namespace {
// 6k: at the labels' 1 px letter spacing a word space reads hardly wider than the gap between two capitals
// ("BLUETOOTH LE AUDIO" read as "BLUETOOTHLE AUDIO"). Each space gets a thin space (U+2009, a sixth of the face's em,
// so it grows with the text size) after it. Both are neutral to the right-to-left ordering, and the text is still
// measured and shortened as one. Unchanged when the result would not fit out.
void widenWordSpaces(const char* s, char* out, const size_t cap) {
  static constexpr char kThin[] = "\xE2\x80\x89";
  size_t len = 0;
  size_t spaces = 0;
  for (; s[len]; ++len) spaces += s[len] == ' ';
  const bool widen = len + spaces * (sizeof(kThin) - 1) < cap;
  size_t n = 0;
  for (size_t i = 0; i < len && n + 1 < cap; ++i) {
    out[n++] = s[i];
    if (widen && s[i] == ' ') {
      memcpy(out + n, kThin, sizeof(kThin) - 1);
      n += sizeof(kThin) - 1;
    }
  }
  out[n] = '\0';
}
}  // namespace

namespace {
// sectionLabel() and sectionLabelHeight(): draw false only measures.
int sectionLabelRun(const GfxRenderer& r, const int y, const int padTop, const int padBottom, const char* s,
                    const int maxLines, const bool draw) {
  const Face f = face::label();
  char up[64];
  upper(s, up, sizeof(up));
  char spaced[96];
  widenWordSpaces(up, spaced, sizeof(spaced));
  if (maxLines > 1 && textWidth(r, f, spaced) > contentW()) {
    // Wrapped at the word spaces: each thin space goes before its space here, so that no line starts with one (the
    // same advance; a line ends with it instead, where it shows nothing).
    char before[96];
    size_t n = 0;
    for (const char* p = spaced; *p && n + 1 < sizeof(before); ++p) {
      if (p[0] == ' ' && strncmp(p + 1, "\xE2\x80\x89", 3) == 0 && n + 4 < sizeof(before)) {
        memcpy(before + n, "\xE2\x80\x89 ", 4);
        n += 4;
        p += 3;
        continue;
      }
      before[n++] = *p;
    }
    before[n] = '\0';
    const int lines = std::max(
        1, draw ? wrapText(r, f, mx(kSide, contentW()), baseline(f, y + padTop), contentW(), lineBox(f), before,
                           maxLines, kGrey, true)
                : wrapLines(r, f, before, contentW(), maxLines));
    return y + padTop + lines * lineBox(f) + padBottom;
  }
  if (draw) textFrom(r, f, kSide, baseline(f, y + padTop), spaced, kGrey, contentW());
  return y + padTop + lineBox(f) + padBottom;
}
}  // namespace

int sectionLabel(const GfxRenderer& r, const int y, const int padTop, const int padBottom, const char* s,
                 const int maxLines) {
  return sectionLabelRun(r, y, padTop, padBottom, s, maxLines, true);
}

int sectionLabelHeight(const GfxRenderer& r, const int padTop, const int padBottom, const char* s,
                       const int maxLines) {
  return sectionLabelRun(r, 0, padTop, padBottom, s, maxLines, false);
}

namespace {
uint8_t rowInk(const RowLook look) { return look == RowLook::Quiet ? kGrey : kInk; }

// The end of every row: an Off row's drawing veiled (all but its bottom line), then the rule.
void rowEnd(const GfxRenderer& r, const int y, const int h, const bool separator, const RowLook look) {
  if (look == RowLook::Off) veil(r, kSide, y, contentRight() - kSide, h - 1);
  if (separator) hairline(r, kSide, y + h - 1, contentRight() - kSide);
}
}  // namespace

int rowHeight() { return std::max(50, lineBox(face::rowLabel()) + 2 * kRowPadV); }

int buttonHeight() { return std::max(48, lineBox(face::bodyStrong()) + 18); }

int textBlockHeight(const GfxRenderer& r, const Face& lf, const char* label, const char* subtitle, const int maxW,
                    const char* note, const int maxLines) {
  const int labelLines = maxLines > 0 ? maxLines : kLabelLines;
  const int subLines = maxLines > 0 ? maxLines : kSubtitleLines;
  int h = std::max(1, wrapLines(r, lf, label, maxW, labelLines)) * lineBox(lf);
  if (subtitle && *subtitle) {
    const Face sf = face::note();
    h += kSubtitleGap + std::max(1, wrapLines(r, sf, subtitle, maxW, subLines)) * lineBox(sf);
  }
  if (note && *note) {
    const Face nf = face::small();
    h += kSubtitleGap + std::max(1, wrapLines(r, nf, note, maxW, subLines)) * lineBox(nf);
  }
  return h;
}

int textBlock(const GfxRenderer& r, const int x, const int y, const int h, const Face& lf, const char* label,
              const char* subtitle, const int maxW, const uint8_t ink, const char* note, const int maxLines) {
  const int labelLines = maxLines > 0 ? maxLines : kLabelLines;
  const int subLines = maxLines > 0 ? maxLines : kSubtitleLines;
  const int block = textBlockHeight(r, lf, label, subtitle, maxW, note, maxLines);
  const int bx = mx(x, maxW);
  int top = y + (h - block) / 2;
  top += std::max(1, wrapText(r, lf, bx, baseline(lf, top), maxW, lineBox(lf), label, labelLines, ink, true)) *
         lineBox(lf);
  if (subtitle && *subtitle) {
    const Face sf = face::note();
    top += kSubtitleGap;
    top +=
        std::max(1, wrapText(r, sf, bx, baseline(sf, top), maxW, lineBox(sf), subtitle, subLines, kGrey, true)) *
        lineBox(sf);
  }
  if (note && *note) {
    const Face nf = face::small();
    top += kSubtitleGap;
    wrapText(r, nf, bx, baseline(nf, top), maxW, lineBox(nf), note, subLines, kGrey, true);
  }
  return block;
}

namespace {
constexpr int kValueMax = 220;
int valueWidth(const GfxRenderer& r, const char* value) {
  return value && *value ? std::min(textWidth(r, face::rowValue(), value), kValueMax) : 0;
}
int valueLabelW(const GfxRenderer& r, const char* value) {
  const int vw = valueWidth(r, value);
  return contentW() - (vw ? vw + 12 : 0);
}
// A label (and subtitle) wrapped and centred in the row, from the start edge; maxW for all its lines.
void labelBlock(const GfxRenderer& r, const int y, const int h, const char* label, const char* subtitle,
                const int maxW, const RowLook look, const Face& lf, const char* note = nullptr) {
  // A row given a fixed height its wrapped text does not fit (a sheet's rows of one height) keeps one line each.
  const char* l = label ? label : "";
  const int lines = textBlockHeight(r, lf, l, subtitle, maxW, note) > h - 8 ? 1 : 0;
  textBlock(r, kSide, y, h, lf, l, subtitle, maxW, rowInk(look), note, lines);
}
constexpr int kSwitchEnd = 44 + 12;
constexpr int kChevronEnd = 10 + 12;
}  // namespace

int valueRowHeight(const GfxRenderer& r, const char* label, const char* value) {
  return std::max(rowHeight(), textBlockHeight(r, face::rowLabel(), label, nullptr, valueLabelW(r, value)) +
                                   2 * kRowPadV);
}

int switchRowHeight(const GfxRenderer& r, const char* label, const char* subtitle) {
  return std::max(rowHeight(),
                  textBlockHeight(r, face::rowLabel(), label, subtitle, contentW() - kSwitchEnd) + 2 * kRowPadV);
}

int chevronRowHeight(const GfxRenderer& r, const char* label, const char* subtitle) {
  return std::max(rowHeight(),
                  textBlockHeight(r, face::rowLabel(), label, subtitle, contentW() - kChevronEnd) + 2 * kRowPadV);
}

int listRowHeight(const GfxRenderer& r, const char* title, const char* subtitle, const bool chevron,
                  const char* note) {
  return std::max(rowHeight(), textBlockHeight(r, face::rowTitle(), title, subtitle,
                                               contentW() - (chevron ? kChevronEnd : 0), note) +
                                   2 * kRowPadV);
}

void valueRow(const GfxRenderer& r, const int y, const int h, const char* label, const char* value,
              const bool separator, const RowLook look) {
  const Face vf = face::rowValue();
  labelBlock(r, y, h, label, nullptr, valueLabelW(r, value), look, face::rowLabel());
  if (valueWidth(r, value)) textTo(r, vf, contentRight(), centredBase(vf, y, h), value, kGrey, kValueMax);
  rowEnd(r, y, h, separator, look);
}

void switchRow(const GfxRenderer& r, const int y, const int h, const char* label, const char* subtitle,
               const bool on, const bool separator, const RowLook look) {
  labelBlock(r, y, h, label, subtitle, contentW() - kSwitchEnd, look, face::rowLabel());
  switchBox(r, mx(contentRight() - 44, 44), y + (h - 24) / 2, on);
  rowEnd(r, y, h, separator, look);
}

void chevronRow(const GfxRenderer& r, const int y, const int h, const char* label, const char* subtitle,
                const bool separator, const RowLook look) {
  labelBlock(r, y, h, label, subtitle, contentW() - kChevronEnd, look, face::rowLabel());
  chevronNext(r, contentRight() - 10, y + (h - 16) / 2, rowInk(look));
  rowEnd(r, y, h, separator, look);
}

void listRow(const GfxRenderer& r, const int y, const int h, const char* title, const char* subtitle,
             const bool chevron, const bool separator, const RowLook look, const char* note) {
  labelBlock(r, y, h, title, subtitle, contentW() - (chevron ? kChevronEnd : 0), look, face::rowTitle(), note);
  if (chevron) chevronNext(r, contentRight() - 10, y + (h - 16) / 2, rowInk(look));
  rowEnd(r, y, h, separator, look);
}

void levelRow(const GfxRenderer& r, const int y, const int h, const char* label, const int percent,
              const bool separator, int& barX, int& barW) {
  const Face lf = face::rowLabel();
  const Face pf = face::bodyStrong();
  // The label's column and the percentage's grow with the text size, so the bars of a page line up.
  const int labelW = std::max(124, contentW() * 7 / 20);
  const int pctW = std::max(52, textWidth(r, pf, "100%"));
  textFrom(r, lf, kSide, centredBase(lf, y, h), label, kInk, labelW);
  barW = contentRight() - pctW - 12 - (kSide + labelW + 12);
  barX = mx(kSide + labelW + 12, barW);
  bar(r, barX, y + (h - 14) / 2, barW, 14, percent);
  char pct[8];
  snprintf(pct, sizeof(pct), "%d%%", percent);
  textTo(r, pf, contentRight(), centredBase(pf, y, h), pct);
  if (separator) hairline(r, kSide, y + h - 1, contentRight() - kSide);
}

void switchBox(const GfxRenderer& r, const int x, const int y, const bool on) {
  const int knob = x + switchKnobX(on, rtl());
  if (on) {
    r.fillRect(x, y, 44, 24, true);
    r.fillRect(knob, y + 4, 16, 16, false);
  } else {
    r.fillRect(x, y, 44, 24, false);
    frame(r, x, y, 44, 24, 2);
    r.fillRect(knob, y + 4, 16, 16, true);
  }
}

void segmented(const GfxRenderer& r, const int x, const int y, const int w, const int h, const char* const* labels,
               const int n, const int selected, const Face& f, int* segX, const bool dividers, const bool mirror) {
  if (n <= 0) return;
  frame(r, x, y, w, h, 2);
  const bool rtlOrder = mirror && rtl();
  // Labels too long for their segments at the text size come up to three sizes smaller (not under 19 px), then are
  // shortened as before.
  Face lf = f;
  for (int step = 1; step <= 3; ++step) {
    bool fits = true;
    for (int i = 0; i < n && fits; ++i) {
      fits = textWidth(r, lf, labels[i]) <= segmentEdge(x, w, n, 1) - segmentEdge(x, w, n, 0) - 8;
    }
    if (fits) break;
    const Face next = face::smaller(f, step);
    if (next.cssPx < 19 || next.id == lf.id) break;
    lf = next;
  }
  // Slot by slot from the left; right to left the options run from the right end.
  for (int slot = 0; slot < n; ++slot) {
    const int i = segmentSlot(slot, n, rtlOrder);
    const int sx = segmentEdge(x, w, n, slot);
    const int ex = segmentEdge(x, w, n, slot + 1);
    if (segX) segX[slot] = sx;
    const int base = centredBase(lf, y + 2, h - 4);
    if (i == selected) {
      r.fillRect(sx, y + 2, ex - sx, h - 4, true);
      // Shortened like the others when it is too long for its segment (a long Hebrew "24-hour" ran out of it).
      textWhiteIn(r, lf, sx, ex - sx, base, labels[i], ex - sx - 4);
    } else {
      textCenter(r, lf, (sx + ex) / 2, base, labels[i], kInk, ex - sx - 4);
      const int nextOption = segmentSlot(slot + 1, n, rtlOrder);
      if (dividers && slot + 1 < n && nextOption != selected) r.fillRect(ex - 1, y + 2, 1, h - 4, true);
    }
  }
  if (segX) segX[n] = x + w - 2;
}

void bar(const GfxRenderer& r, const int x, const int y, const int w, const int h, const int percent) {
  frame(r, x, y, w, h, 2);
  const int p = std::max(0, std::min(100, percent));
  r.fillRect(x + 2, y + 2, (w - 4) * p / 100, h - 4, true);
}

int buttonHeight(const GfxRenderer& r, const int w, const char* label) {
  const Face f = face::bodyStrong();
  if (!label || !*label || textWidth(r, f, label) <= w - 8) return buttonHeight();
  return std::max(buttonHeight(), 2 * lineBox(f) + 18);
}

void button(const GfxRenderer& r, const int x, const int y, const int w, const int h, const char* label,
            const bool inverted) {
  const Face f = face::bodyStrong();
  // A label too wide for one line in a button tall enough for two (buttonHeight(r, w, label)): two lines, centred.
  if (label && *label && h >= 2 * lineBox(f) + 18 && textWidth(r, f, label) > w - 8) {
    if (inverted) {
      r.fillRect(x, y, w, h, true);
    } else {
      frame(r, x, y, w, h, 2);
    }
    const std::vector<std::string> lines = r.wrappedText(f.id, label, w - 8, 2, f.style);
    const int step = lineBox(f);
    int top = y + (h - static_cast<int>(lines.size()) * step) / 2;
    for (const std::string& line : lines) {
      if (inverted) {
        textWhiteIn(r, f, x, w, baseline(f, top), line.c_str(), w - 8);
      } else {
        textCenter(r, f, x + w / 2, baseline(f, top), line.c_str(), kInk, w - 8);
      }
      top += step;
    }
    return;
  }
  if (inverted) {
    r.fillRect(x, y, w, h, true);
    textWhiteIn(r, f, x, w, centredBase(f, y, h), label, w - 8);
    return;
  }
  frame(r, x, y, w, h, 2);
  textCenter(r, f, x + w / 2, centredBase(f, y, h), label, kInk, w - 8);
}

int card(const GfxRenderer& r, const int y, const char* title, const char* status, const char* note,
         const char* buttonLabel, int& btnY, const bool measureOnly, const bool statusBelow, const bool brandMark,
         const bool dim, const int reservedNoteH, int* noteTopOut) {
  const uint8_t ink = dim ? kGrey : kInk;
  const Face tf = face::cardTitle();
  Face sf = face::bodyStrong();  // as the top bar's face in 6l, but it follows the text size
  const Face nf = face::note();
  const int x = kSide;
  const int w = contentW();
  const int cx = cardButtonX();
  const int cw = cardButtonW();
  const bool hasStatus = status && *status;
  // Under the title, the status takes the whole width: a face that fits it whole (a development version is long).
  const bool ownLine = statusBelow && hasStatus;
  if (ownLine) {
    for (int step = 1; step <= 3 && textWidth(r, sf, status) > cw; ++step) sf = face::smaller(face::bodyStrong(), step);
  }
  // The mark at the left margin (the About card), the title a third of the mark's width after it.
  int titleX = cx;
  const CfCardMarkSize* mark = nullptr;
  if (brandMark) {
    mark = &cardMarkFor(lineBox(tf) - 2);
    titleX = cx + mark->width + (mark->width + 1) / 3;
  }
  const int titleW = cx + cw - titleX;
  // 6q: the title and its status share the first line where both fit whole; else each has lines of its own and
  // wraps (two lines for the title, three for the status) rather than ending in "...". (The About card keeps its
  // status below the title, a size down where it is long.)
  const int statusW = hasStatus && !ownLine ? textWidth(r, sf, status) : 0;
  const int titleTextW = title && *title ? textWidth(r, tf, title) : 0;
  const bool stacked = !ownLine && !brandMark && titleTextW + (statusW ? statusW + 12 : 0) > titleW;
  const int titleLines = stacked ? std::max(1, wrapLines(r, tf, title, titleW, 2)) : 1;
  // A status of two parts joined by " · " ("Connected · Right not found") that needs more than its line breaks at the
  // join first, so that each part keeps its words together.
  char joined[192];
  const char* statusShown = status;
  if (stacked && hasStatus && textWidth(r, sf, status) > cw) {
    const char* dot = strstr(status, " \xC2\xB7 ");
    if (dot && strlen(status) < sizeof(joined)) {
      snprintf(joined, sizeof(joined), "%s", status);
      joined[dot - status + 3] = '\n';  // the space after the dot
      statusShown = joined;
    }
  }
  const int statusLines = stacked && hasStatus ? std::max(1, wrapLines(r, sf, statusShown, cw, 3)) : 0;
  int yy = y + 2 + 16;
  const int titleBase = baseline(tf, yy);
  yy += titleLines * lineBox(tf);
  int statusBase = 0;
  if (ownLine || statusLines) {
    // Straight under the title (the line boxes carry the air), and the note 4 px under it.
    statusBase = baseline(sf, yy);
    yy += (ownLine ? 1 : statusLines) * lineBox(sf) - 2;
  }
  const int noteTop = yy + 6;
  if (noteTopOut) *noteTopOut = noteTop;
  int noteLines = 0;
  const int kNoteStep = lineBox(nf) + 3;  // the note face at line-height 1.35
  if (note && *note) {
    // At least one line: a caller that draws its own line there passes " ", which wraps to no lines at all (5b to
    // 5f on the Picco: the earbud card's "Left / Right" line then had no room and ran under the button).
    noteLines = std::max(1, static_cast<int>(r.wrappedText(nf.id, note, cw, 3, nf.style).size()));
    yy += 6 + noteLines * kNoteStep;
  } else if (reservedNoteH > 0) {
    // The caller's own lines under the title (the earbud card's sides, or why its device cannot be used).
    yy += 6 + reservedNoteH;
  }
  btnY = 0;
  if (buttonLabel && *buttonLabel) {
    btnY = yy + 14;
    yy = btnY + buttonHeight();
  }
  const int h = yy + 16 + 2 - y;
  if (measureOnly) return h;
  r.fillRect(x, y, w, h, false);
  frame(r, x, y, w, h, 2, ink);
  // The mark centred on the title's line box (for Inter that is also the middle of the capitals), 2 px shorter.
  int markY = 0;
  if (brandMark) {
    const int lineTop = y + 2 + 16;
    markY = lineTop + (lineBox(tf) - mark->height) / 2;
    cardMark(r, *mark, cx, markY);
  }
  // With the mark, "CrossFade" fades like the wordmark, its dither counted from the mark's corner (one grid for both).
  const auto drawTitle = [&](const int maxW) {
    if (brandMark) {
      brandTitle(r, tf, titleX, titleBase, title, maxW, cx, markY);
    } else {
      textFrom(r, tf, titleX, titleBase, title, ink, maxW);
      if (dim) veil(r, mx(titleX, maxW), titleBase - tf.cssPx, maxW, lineBox(tf) + 2);  // off: the name reads grey
    }
  };
  if (ownLine) {
    drawTitle(titleW);
    // Under the mark the version stays with it (the logo's block); any other card's status keeps to the start.
    if (brandMark) {
      text(r, sf, cx, statusBase, status, ink, cw);
    } else {
      textFrom(r, sf, cx, statusBase, status, ink, cw);
    }
  } else if (stacked) {
    wrapText(r, tf, titleX, titleBase, titleW, lineBox(tf), title, 2, ink, true);
    if (dim) veil(r, mx(titleX, titleW), titleBase - tf.cssPx, titleW, titleLines * lineBox(tf) + 2);
    if (statusLines) wrapText(r, sf, cx, statusBase, cw, lineBox(sf), statusShown, 3, ink, true);
  } else {
    drawTitle(titleW - (statusW ? statusW + 12 : 0));
    if (statusW) textTo(r, sf, cx + cw, titleBase, status, ink);
  }
  if (noteLines) {
    paragraph(r, nf, cx, baseline(nf, noteTop) + 1, cw, kNoteStep, note, 3, kGrey);
  }
  if (btnY) button(r, cx, btnY, cw, buttonHeight(), buttonLabel);
  return h;
}

void pageFooter(const GfxRenderer& r, const int pageIndex, const int pageCount, const char* nextLabel) {
  const int top = footerTop();
  r.fillRect(0, top, screenW(), 2, true);
  const Face f = face::bodyStrong();
  const int base = centredBase(f, top + 2, 52);
  char pages[24];
  snprintf(pages, sizeof(pages), tr(STR_CF_PAGE_OF), pageIndex + 1, pageCount);
  textFrom(r, f, kSide, base, pages, kGrey);
  if (nextLabel && *nextLabel) {
    chevronNext(r, contentRight() - 10, top + 2 + 18);
    textTo(r, f, contentRight() - 18, base, nextLabel, kInk, 300);
  }
}

void nowPlayingBar(const GfxRenderer& r, const char* title, const char* artist, const bool playing) {
  const int top = nowPlayingTop();
  const int buttonX = nowPlayingButtonX();
  const int buttonY = nowPlayingButtonY();
  r.fillRect(0, top, screenW(), kNowPlayingH, false);
  r.fillRect(0, top, screenW(), 2, true);
  const Face tf = face::bodyStrong();
  const Face af = face::body();
  const int base = centredBase(tf, top + 2, 64);
  // The X: two 2 px strokes, 16 px across, centred in its 48 px box.
  const int cx = kNowPlayingCloseX + 24;
  const int cy = buttonY + 24;
  stroke(r, cx - 8, cy - 8, cx + 8, cy + 8, 2);
  stroke(r, cx - 8, cy + 8, cx + 8, cy - 8, 2);
  const int maxW = buttonX - 8 - kNowPlayingTextX;
  const int tw = text(r, tf, kNowPlayingTextX, base, title && *title ? title : "", kInk, maxW);
  if (artist && *artist && tw < maxW - 40) {
    char line[80];
    snprintf(line, sizeof(line), " \xC2\xB7 %s", artist);
    text(r, af, kNowPlayingTextX + tw, base, line, kGrey, maxW - tw);
  }
  if (playing) {
    pauseIcon(r, buttonX + 13, buttonY + 13);
  } else {
    playIcon(r, buttonX + 13, buttonY + 13);
  }
}

}  // namespace cf::ui

#endif  // CROSSFADE_AUDIO
