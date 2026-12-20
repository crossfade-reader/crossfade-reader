#include "CfList.h"

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace cf::ui {

namespace {
int baseIn(const Face& f, const int y, const int h) { return baseline(f, y + (h - lineBox(f)) / 2); }
constexpr int kValueMaxW = 220;
constexpr int kGap = 12;
}  // namespace

int itemRowHeight(const bool subtitle) {
  const int label = lineBox(face::rowLabel());
  if (!subtitle) return rowHeight();
  return std::max(64, label + kSubtitleGap + lineBox(face::note()) + 2 * kRowPadV);
}

int itemHeadingHeight() { return 16 + 4 + lineBox(face::label()); }

void tick(const GfxRenderer& r, const int x, const int y) {
  // Its place is mirrored with the row; the mark itself keeps its shape (a mirrored tick reads as a chevron).
  const int px = mx(x, 16);
  stroke(r, px, y + 6, px + 5, y + 11, 2);
  stroke(r, px + 5, y + 11, px + 15, y + 1, 2);
}

namespace {
bool rowHasValue(const ItemRow& row) {
  return row.value && *row.value &&
         (row.end == RowEnd::Value || row.end == RowEnd::ValueChevron || row.end == RowEnd::Tick);
}

// The end's width, from the right edge in.
int endWidth(const ItemRow& row, const bool hasValue) {
  switch (row.end) {
    case RowEnd::Tick:
      return 16 + (hasValue ? kGap : 0);
    case RowEnd::Switch:
      return 44;
    case RowEnd::Chevron:
      return 10;
    case RowEnd::ValueChevron:
      return 10 + 10;
    default:
      return 0;
  }
}

// The width the label and subtitle wrap in: what the lead, the value and the end leave.
int labelWidth(const GfxRenderer& r, const ItemRow& row, int* valueW = nullptr) {
  const bool hasValue = rowHasValue(row);
  const int endW = endWidth(row, hasValue);
  const int vw = hasValue ? std::min(textWidth(r, face::rowValue(), row.value), kValueMaxW) : 0;
  if (valueW) *valueW = vw;
  return contentRight() - (kSide + row.lead) - endW - (vw ? vw + kGap : 0) - (endW ? kGap : 0);
}
}  // namespace

int itemRowHeight(const GfxRenderer& r, const ItemRow& row) {
  const char* sub = row.subtitle && *row.subtitle ? row.subtitle : nullptr;
  if (row.oneLine) return itemRowHeight(sub != nullptr);
  const int text = textBlockHeight(r, face::rowLabel(), row.label ? row.label : "", sub, labelWidth(r, row));
  return std::max(itemRowHeight(sub != nullptr), text + 2 * kRowPadV);
}

void itemRow(const GfxRenderer& r, const int y, const int h, const ItemRow& row, const bool separator) {
  const Face lf = face::rowLabel();
  const Face vf = face::rowValue();
  const uint8_t ink = row.look == RowLook::Quiet ? kGrey : kInk;
  int valueW = 0;
  const int labelMaxW = labelWidth(r, row, &valueW);
  const char* sub = row.subtitle && *row.subtitle ? row.subtitle : nullptr;
  const char* label = row.label ? row.label : "";
  const bool oneLine = row.oneLine || textBlockHeight(r, lf, label, sub, labelMaxW) > h - 8;
  textBlock(r, kSide + row.lead, y, h, lf, label, sub, labelMaxW, ink, nullptr, oneLine ? 1 : 0);
  const int right = contentRight();
  switch (row.end) {
    case RowEnd::Tick:
      tick(r, right - 16, y + (h - 12) / 2);
      if (valueW) textTo(r, vf, right - 16 - kGap, baseIn(vf, y, h), row.value, kGrey, kValueMaxW);
      break;
    case RowEnd::Switch:
      switchBox(r, mx(right - 44, 44), y + (h - 24) / 2, row.on);
      break;
    case RowEnd::Chevron:
      chevronNext(r, right - 10, y + (h - 16) / 2, ink);
      break;
    case RowEnd::ValueChevron:
      chevronNext(r, right - 10, y + (h - 16) / 2, ink);
      if (valueW) textTo(r, vf, right - 20, baseIn(vf, y, h), row.value, kGrey, kValueMaxW);
      break;
    case RowEnd::Value:
      if (valueW) textTo(r, vf, right, baseIn(vf, y, h), row.value, kGrey, kValueMaxW);
      break;
    default:
      break;
  }
  if (row.look == RowLook::Off) veil(r, kSide, y, contentW(), h - 1);
  if (separator) hairline(r, kSide, y + h - 1, contentW());
}

Box dialogCard(const GfxRenderer& r, const char* title, const char* item, const char* message, DialogButton* buttons,
               const int count) {
  const Face tf = face::cardTitle();
  const Face itf = face::body();
  const Face mf = face::note();
  constexpr int kPad = 18;
  const int kButtonH = buttonHeight();
  constexpr int kButtonGap = 12;
  const int x = kSide;
  const int w = contentW();
  const int innerX = x + 2 + kPad;
  const int innerW = w - 4 - 2 * kPad;
  // The item in quotes, as the design shows it.
  char quoted[160] = {};
  if (item && *item) snprintf(quoted, sizeof(quoted), "\xE2\x80\x9C%s\xE2\x80\x9D", item);
  const int titleStep = lineBox(tf);
  const int itemStep = lineBox(itf) + 2;
  const int msgStep = lineBox(mf) + 3;
  const int titleLines =
      title && *title ? std::max(1, static_cast<int>(r.wrappedText(tf.id, title, innerW, 2, tf.style).size())) : 0;
  const int itemLines =
      quoted[0] ? std::max(1, static_cast<int>(r.wrappedText(itf.id, quoted, innerW, 2, itf.style).size())) : 0;
  const int msgLines = message && *message
                           ? std::max(1, static_cast<int>(r.wrappedText(mf.id, message, innerW, 4, mf.style).size()))
                           : 0;
  const bool sideBySide = count <= 2;
  // A label too wide for its button takes two lines in a taller button (buttonHeight(r, w, label)); two side by
  // side stay as tall as each other.
  const int pairW = count == 1 ? innerW : (innerW - kButtonGap) / 2;
  int pairH = kButtonH;
  int buttonsH = 0;
  for (int i = 0; i < count; ++i) {
    if (sideBySide) {
      pairH = std::max(pairH, buttonHeight(r, pairW, buttons[i].label));
      buttonsH = pairH;
    } else {
      buttonsH += buttonHeight(r, innerW, buttons[i].label) + (i > 0 ? 10 : 0);
    }
  }
  int h = 2 + kPad + titleLines * titleStep + (itemLines ? 4 + itemLines * itemStep : 0) +
          (msgLines ? 6 + msgLines * msgStep : 0) + (count > 0 ? 18 + buttonsH : 0) + kPad + 2;
  const int y = std::max(kListTop, (screenH() - h) / 2 - 20);
  r.fillRect(x, y, w, h, false);
  frame(r, x, y, w, h, 2);
  int yy = y + 2 + kPad;
  if (titleLines) {
    paragraph(r, tf, innerX, baseline(tf, yy), innerW, titleStep, title, 2, kInk);
    yy += titleLines * titleStep;
  }
  if (itemLines) {
    yy += 4;
    paragraph(r, itf, innerX, baseline(itf, yy), innerW, itemStep, quoted, 2, kInk);
    yy += itemLines * itemStep;
  }
  if (msgLines) {
    yy += 6;
    paragraph(r, mf, innerX, baseline(mf, yy), innerW, msgStep, message, 4, kGrey);
    yy += msgLines * msgStep;
  }
  if (count > 0) {
    yy += 18;
    for (int i = 0; i < count; ++i) {
      DialogButton& b = buttons[i];
      if (sideBySide) {
        b.w = pairW;
        b.x = mx(innerX + i * (b.w + kButtonGap), b.w);
        b.y = yy;
        b.h = pairH;
      } else {
        b.w = innerW;
        b.x = innerX;
        b.y = yy;
        b.h = buttonHeight(r, innerW, b.label);
        yy += b.h + 10;
      }
      button(r, b.x, b.y, b.w, b.h, b.label ? b.label : "", b.filled);
    }
  }
  return Box{x, y, w, h};
}

namespace {
// 6p: the Wi-Fi sign in its 28 x 28 box: three concentric arcs with round ends, 3 px strokes 2 px apart, 100 degrees
// wide, over a round dot (as src/components/icons/listIcons.h's icon_wifi_24 and _32). GfxRenderer draws no curves:
// each pixel's centre is tested against the shapes.
void wifiSign(const GfxRenderer& r, const int x, const int y) {
  constexpr float kStroke = 3.0f;
  constexpr float kGap = 2.0f;
  constexpr float kDot = 3.0f;          // the dot's radius
  constexpr float kHalf = 0.87266463f;  // 50 degrees each side of upright
  const float sinH = sinf(kHalf);
  const float cosH = cosf(kHalf);
  const float tanH = tanf(kHalf);
  const float cx = x + 14.0f;
  const float cy = y + 21.5f;  // the dot's centre: the sign sits in the middle of the box
  for (int py = y; py < y + 28; ++py) {
    for (int px = x; px < x + 28; ++px) {
      const float dx = px + 0.5f - cx;
      const float dy = py + 0.5f - cy;
      const float d = sqrtf(dx * dx + dy * dy);
      bool ink = d <= kDot;
      for (int k = 0; k < 3 && !ink; ++k) {
        const float inner = kDot + kGap + k * (kStroke + kGap);
        const float outer = inner + kStroke;
        const float mid = (inner + outer) / 2;
        if (dy < 0 && d >= inner && d <= outer && fabsf(dx) <= -dy * tanH) ink = true;
        const float ex = fabsf(dx) - mid * sinH;  // the round end
        const float ey = dy + mid * cosH;
        if (ex * ex + ey * ey <= kStroke * kStroke / 4) ink = true;
      }
      if (ink) r.drawPixel(px, py, true);
    }
  }
}

void drawIcon(const GfxRenderer& r, const MessageIcon icon, const int x, const int y) {
  // 28 x 28 outline drawings, in ink.
  const int cx = x + 14;
  switch (icon) {
    case MessageIcon::Wifi:
    case MessageIcon::WifiOff:
      wifiSign(r, x, y);
      if (icon == MessageIcon::WifiOff) {
        // Off: struck through, with a band of paper either side so the stroke reads clear of the arcs.
        stroke(r, x + 2, y + 1, x + 26, y + 27, 4, false);
        stroke(r, x + 2, y + 1, x + 26, y + 27, 2);
      }
      break;
    case MessageIcon::Book:
      // An open book: two pages from the spine.
      frame(r, x, y + 4, 13, 20, 2);
      frame(r, x + 15, y + 4, 13, 20, 2);
      r.fillRect(x + 13, y + 6, 2, 18, true);
      break;
    case MessageIcon::Warning:
      stroke(r, cx, y + 1, x + 1, y + 26, 2);
      stroke(r, cx, y + 1, x + 27, y + 26, 2);
      stroke(r, x + 1, y + 26, x + 27, y + 26, 2);
      r.fillRect(cx - 1, y + 9, 3, 9, true);
      r.fillRect(cx - 1, y + 20, 3, 3, true);
      break;
    case MessageIcon::Card:
    case MessageIcon::Usb:
      frame(r, x + 4, y + 1, 20, 26, 2);
      r.fillRect(x + 8, y + 5, 3, 6, true);
      r.fillRect(x + 13, y + 5, 3, 6, true);
      r.fillRect(x + 18, y + 5, 2, 6, true);
      break;
    case MessageIcon::Check:
      stroke(r, x + 3, y + 15, x + 11, y + 23, 2);
      stroke(r, x + 11, y + 23, x + 26, y + 6, 2);
      break;
    default:
      break;
  }
}
}  // namespace

int messageBlock(const GfxRenderer& r, const int top, const MessageIcon icon, const char* line, const char* note) {
  int y = top;
  if (icon != MessageIcon::None) {
    drawIcon(r, icon, mx(kSide, 28), y);
    y += 28 + 16;
  }
  if (line && *line) {
    const Face f = face::rowLabel();
    y += paragraph(r, f, kSide, baseline(f, y), contentW(), lineBox(f) + 2, line, 3, kInk) * (lineBox(f) + 2);
  }
  if (note && *note) {
    const Face nf = face::note();
    y += 4;
    y += paragraph(r, nf, kSide, baseline(nf, y), contentW(), lineBox(nf) + 3, note, 5, kGrey) * (lineBox(nf) + 3);
  }
  return y;
}

int progressBlock(const GfxRenderer& r, const int top, const char* line, const int percent, const char* note) {
  int y = top;
  if (line && *line) {
    const Face f = face::rowLabel();
    textFrom(r, f, kSide, baseline(f, y), line, kInk, contentW());
    y += lineBox(f) + 12;
  }
  if (percent >= 0) {
    const Face pf = face::bodyStrong();
    char pct[8];
    snprintf(pct, sizeof(pct), "%d%%", std::max(0, std::min(100, percent)));
    const int pw = textWidth(r, pf, "100%");
    const int barW = contentW() - pw - 14;
    bar(r, mx(kSide, barW), y, barW, 16, percent);
    textTo(r, pf, contentRight(), baseline(pf, y + (16 - lineBox(pf)) / 2), pct);
    y += 16 + 10;
  }
  if (note && *note) {
    const Face nf = face::note();
    textFrom(r, nf, kSide, baseline(nf, y), note, kGrey, contentW());
    y += lineBox(nf) + 4;
  }
  return y;
}

Box messageButton(const GfxRenderer& r, const int top, const char* label, const bool filled) {
  const int kH = std::max(44, lineBox(face::bodyStrong()) + 14);
  button(r, kSide, top, contentW(), kH, label ? label : "", filled);
  return Box{kSide, top, contentW(), kH};
}

Box workingBox(const GfxRenderer& r, const char* text) {
  const Face f = face::bodyStrong();
  const int tw = std::min(textWidth(r, f, text ? text : ""), contentW() - 40);
  const int w = tw + 2 * 20;
  const int h = lineBox(f) + 2 * 14;
  const int x = (screenW() - w) / 2;
  const int y = (screenH() - h) / 2;
  r.fillRect(x, y, w, h, false);
  frame(r, x, y, w, h, 2);
  textCenter(r, f, x + w / 2, baseline(f, y + 14), text ? text : "", kInk, w - 16);
  return Box{x, y, w, h};
}

void sheetFrame(const GfxRenderer& r, const int top) {
  r.fillRect(0, top, screenW(), screenH() - top, false);
  r.fillRect(0, top, screenW(), 2, true);
  r.fillRect((screenW() - 70) / 2, top + 18, 70, 6, true);
}

}  // namespace cf::ui

#endif  // CROSSFADE_AUDIO
