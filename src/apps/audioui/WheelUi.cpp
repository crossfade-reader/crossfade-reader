#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <BidiUtils.h>
#include <HalClock.h>
#include <I18n.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "CrossPointSettings.h"
#include "WheelUi.h"
#include "audio/ListenRules.h"
#include "crossfade/settings/CfAudioStatus.h"
#include "fontIds.h"
#if CROSSFADE_AUDIO_LE
#include "audio/LeAudioLink.h"
#include "audio/LeStatusLine.h"
#endif

namespace apps::audioui {

namespace {
constexpr float kPi = 3.14159265f;
constexpr float kStepRadians = kPi / 6.0f;  // 30 degrees per step, as in Music
}  // namespace

WheelZone wheelZone(const int x, const int y) {
  const int dx = x - wheelCx();
  const int dy = y - wheelCy();
  const float dist = sqrtf(static_cast<float>(dx * dx + dy * dy));
  if (dist <= kWheelInner) return WheelZone::Centre;
  if (dist > wheelR()) return WheelZone::None;
  const float a = atan2f(static_cast<float>(dy), static_cast<float>(dx));  // 0 = right, +pi/2 = down
  const float q = kPi / 4.0f;
  if (a > -3 * q && a < -q) return WheelZone::Menu;
  if (a >= -q && a <= q) return WheelZone::Right;
  if (a > q && a < 3 * q) return WheelZone::Bottom;
  return WheelZone::Left;
}

bool onRing(const int x, const int y) {
  const int dx = x - wheelCx();
  const int dy = y - wheelCy();
  const float dist = sqrtf(static_cast<float>(dx * dx + dy * dy));
  return dist > kWheelInner && dist <= wheelR() + 30 && y > kWheelTop;
}

void drawTitleBar(AppCanvas& d, const int width, const char* title, const audio::PlayState state) {
  if (state == audio::PlayState::Playing) icon(d, Icon::Play, 14, 12, 26);
  if (state == audio::PlayState::Paused) icon(d, Icon::Pause, 14, 12, 26);
  textCenter(d, sansLarge(), width / 2, 10, title, 300);
  battery(d, 420, 15, 44, 22, batteryPercent());
  d.fillRect(0, kTitleBarH, width, 3, true);
}

void drawMenuWord(AppCanvas& d) {
  const Face f{sansLarge().id, EpdFontFamily::BOLD};
  const char* menu = tr(STR_MUSIC_MENU);
  const int y = wheelCy() - wheelR() + 28;
  // A word set right to left is drawn whole (its letters were split into bytes and came out as "?").
  if (cf::rtlText(menu)) {
    textCenter(d, f, wheelCx(), y, menu);
    return;
  }
  // Letter-spaced, a character at a time (not a byte: "MENÜ", "МЕНЮ").
  int letters = 0;
  for (const char* p = menu; *p; p++) {
    if ((static_cast<uint8_t>(*p) & 0xC0) != 0x80) letters++;
  }
  const int w = textWidth(d, f, menu);
  int x = wheelCx() - (w + 2 * (letters - 1)) / 2;
  for (const char* p = menu; *p;) {
    char ch[5] = {};
    int n = 0;
    do {
      ch[n++] = *p++;
    } while (*p && n < 4 && (static_cast<uint8_t>(*p) & 0xC0) == 0x80);
    text(d, f, x, y, ch);
    x += textWidth(d, f, ch) + 2;
  }
}

void menuWordBox(AppCanvas& d, int& x, int& y, int& w, int& h) {
  const Face f{sansLarge().id, EpdFontFamily::BOLD};
  const char* menu = tr(STR_MUSIC_MENU);
  w = textWidth(d, f, menu);
  if (!cf::rtlText(menu)) {
    int letters = 0;
    for (const char* p = menu; *p; p++) {
      if ((static_cast<uint8_t>(*p) & 0xC0) != 0x80) letters++;
    }
    // drawMenuWord(): each character's advance and 2 px after all but the last.
    w = 0;
    for (const char* p = menu; *p;) {
      char ch[5] = {};
      int n = 0;
      do {
        ch[n++] = *p++;
      } while (*p && n < 4 && (static_cast<uint8_t>(*p) & 0xC0) == 0x80);
      w += textWidth(d, f, ch) + (*p ? 2 : 0);
    }
    x = wheelCx() - (textWidth(d, f, menu) + 2 * (letters - 1)) / 2;
  } else {
    x = wheelCx() - w / 2;
  }
  y = wheelCy() - wheelR() + 28;
  h = lineHeight(d, f);
}

void drawWheel(AppCanvas& d, const int width, const Icon left, const Icon right, const char* leftLabel,
               const char* rightLabel) {
  d.fillRect(0, kWheelTop, width, 3, true);
  d.fillCircle(wheelCx(), wheelCy(), wheelR(), false);
  ring(d, wheelCx(), wheelCy(), wheelR(), 4);
  ring(d, wheelCx(), wheelCy(), kWheelInner, 4);
  const Face f{sansLarge().id, EpdFontFamily::BOLD};
  drawMenuWord(d);
  // Left and right: the Music app's icons at the same places, or a label centred on the same spot.
  const int lh = lineHeight(d, f);
  if (leftLabel) {
    textCenter(d, f, wheelCx() - wheelR() + 48, wheelCy() - lh / 2, leftLabel);
  } else {
    icon(d, left, wheelCx() - wheelR() + 30, wheelCy() - 18, 36);
  }
  if (rightLabel) {
    textCenter(d, f, wheelCx() + wheelR() - 48, wheelCy() - lh / 2, rightLabel);
  } else {
    icon(d, right, wheelCx() + wheelR() - 66, wheelCy() - 18, 36);
  }
  icon(d, Icon::PlayPause, wheelCx() - 18, wheelCy() + wheelR() - 62, 36);
}

int listTopFor(const int cursor, int top, const int rows, const int count) {
  if (cursor < top) top = cursor;
  if (cursor >= top + rows) top = cursor - rows + 1;
  return std::max(0, std::min(top, std::max(0, count - rows)));
}

void drawListRow(AppCanvas& d, const int width, const int y, const int rowH, const char* label, const bool sel,
                 const bool chevron) {
  const Face normal = sansLarge();
  const Face regular{normal.id, EpdFontFamily::REGULAR};
  const Face& f = sel ? normal : regular;
  const int textY = (rowH - lineHeight(d, regular)) / 2;
  const int maxW = width - (chevron ? 60 : 32);
  if (sel) d.fillRect(0, y, width, rowH, true);
  if (cf::rtl()) {
    // Right to left (CfUi.h): the text at the right, the chevron at the left pointing left.
    char shown[200];
    fit(d, f, label, maxW, shown, sizeof(shown));
    textRight(d, f, width - 16, y + textY, shown, !sel);
    if (chevron) icon(d, Icon::ChevronLeft, 16, y + rowH / 2 - 10, 20, !sel);
    return;
  }
  text(d, f, 16, y + textY, label, maxW, !sel);
  if (chevron) icon(d, Icon::ChevronRight, width - 36, y + rowH / 2 - 10, 20, !sel);
}

void drawWheelList(AppCanvas& d, const int width, const int count, const int cursor, const int top, RowLabel label,
                   void* ctx, const bool chevrons) {
  const int rows = wheelListRows();
  char buf[200];
  for (int r = 0; r < rows; r++) {
    const int i = top + r;
    if (i >= count) break;
    buf[0] = '\0';
    label(ctx, i, buf, sizeof(buf));
    drawListRow(d, width, kListTop + r * kListRowH, kListRowH, buf, i == cursor, chevrons);
  }
}

namespace {

constexpr int kButtonH = 44;
constexpr int kButtonGap = 10;
// The moon (Icon::Moon) at 24 px: its ink is 18 x 18 px, 3 px in from its box's left and top.
constexpr int kMoonSize = 24;
constexpr int kMoonInkX = 3;
constexpr int kMoonInkY = 3;
constexpr int kMoonInk = 18;

// 6p: the Speed button shows its value only ("1.0×"; the sign says it is a speed), so it keeps its width whatever the
// language and whether a sleep timer runs.
int speedButtonWidth(AppCanvas& d, const uint16_t speedX100) {
  char value[16];
  audio::rules::speedLabel(speedX100, value, sizeof(value));
  return 12 + textWidth(d, sansLarge(), value) + 12;
}

// The sleep button: the moon alone in a square, or the moon and the minutes left.
int sleepButtonWidth(AppCanvas& d, const char* left) {
  return left && left[0] ? 12 + kMoonInk + 8 + textWidth(d, sansLarge(), left) + 12 : kButtonH;
}

void buttonFrame(AppCanvas& d, const int x, const int y, const int w, const bool solid) {
  if (solid) {
    d.fillRect(x, y, w, kButtonH, true);
  } else {
    d.fillRect(x, y, w, kButtonH, false);
    thickRect(d, x, y, w, kButtonH, 2, true);
  }
}

}  // namespace

PlayerButtons playerButtons(AppCanvas& d, const int width, const uint16_t speedX100, const audio::NowPlaying& np) {
  PlayerButtons b;
  // The minutes left: a minutes timer's, or (to the end of the chapter) the chapter's rest at the speed it plays at.
  uint32_t leftMs = 0;
  bool running = false;
  if (np.sleep == audio::SleepTimer::EndOfChapter) {
    running = true;
    const float speed = np.speed > 0.1f ? np.speed : 1.0f;
    if (np.durationMs > np.positionMs) leftMs = static_cast<uint32_t>((np.durationMs - np.positionMs) / speed);
  } else if (np.sleep != audio::SleepTimer::Off) {
    running = true;
    leftMs = np.sleepLeftMs;
  }
  if (running) {
    snprintf(b.left, sizeof(b.left), tr(STR_AUDIO_MINUTES_FORMAT), static_cast<unsigned>((leftMs + 59999) / 60000));
  }
  const int room = width - 20 - kPlayerColumnX;
  b.speedX = kPlayerColumnX;
  b.sleepW = sleepButtonWidth(d, b.left);
  b.speedW = speedButtonWidth(d, speedX100);
  if (b.speedW + kButtonGap + b.sleepW > room) {  // a time this long never comes up; the moon alone then
    b.left[0] = '\0';
    b.sleepW = kButtonH;
  }
  b.sleepX = b.speedX + b.speedW + kButtonGap;
  return b;
}

void drawPlayerButtons(AppCanvas& d, const int width, const uint16_t speedX100, const audio::NowPlaying& np) {
  const PlayerButtons b = playerButtons(d, width, speedX100, np);
  const int y = kPlayerButtonsY;
  // Right to left (the UI's direction) the moon is at its button's right end and the minutes at its left.
  const bool rtlRow = cf::rtl();
  const Face vf = sansLarge();
  const int valueY = y + (kButtonH - lineHeight(d, vf)) / 2;
  // Speed.
  const bool speedSolid = speedX100 != 100;
  char value[16];
  audio::rules::speedLabel(speedX100, value, sizeof(value));
  buttonFrame(d, b.speedX, y, b.speedW, speedSolid);
  text(d, vf, b.speedX + 12, valueY, value, 0, !speedSolid);
  // The sleep timer.
  const bool running = b.left[0] != '\0';
  buttonFrame(d, b.sleepX, y, b.sleepW, running);
  const int moonY = y + (kButtonH - kMoonInk) / 2 - kMoonInkY;
  if (!running) {
    icon(d, Icon::Moon, b.sleepX + (b.sleepW - kMoonInk) / 2 - kMoonInkX, moonY, kMoonSize, true);
    return;
  }
  const int inkX = rtlRow ? b.sleepX + b.sleepW - 12 - kMoonInk : b.sleepX + 12;
  icon(d, Icon::Moon, inkX - kMoonInkX, moonY, kMoonSize, false);
  text(d, vf, rtlRow ? b.sleepX + 12 : b.sleepX + 12 + kMoonInk + 8, valueY, b.left, 0, false);
}

PlayerButton playerButtonAt(AppCanvas& d, const int width, const uint16_t speedX100, const audio::NowPlaying& np,
                            const int x, const int y) {
  if (y < kPlayerButtonsY - 4 || y >= kPlayerButtonsY + kButtonH + 4) return PlayerButton::None;
  const PlayerButtons b = playerButtons(d, width, speedX100, np);
  if (x >= b.speedX - 8 && x < b.speedX + b.speedW + kButtonGap / 2) return PlayerButton::Speed;
  if (x >= b.sleepX - kButtonGap / 2 && x < b.sleepX + b.sleepW + 8) return PlayerButton::Sleep;
  return PlayerButton::None;
}

void drawProgressAndVolume(AppCanvas& d, const int width, const uint32_t positionMs, const uint32_t durationMs,
                           const int volume) {
  char buf[32];
  const uint32_t pos = durationMs ? std::min(positionMs, durationMs) : positionMs;
  const int permille = durationMs ? static_cast<int>(static_cast<uint64_t>(pos) * 1000 / durationMs) : 0;
  pill(d, 20, 272, width - 40, 20, permille);
  clock(pos, buf, sizeof(buf));
  text(d, sansLarge(), 20, 298, buf);
  remaining(durationMs > pos ? durationMs - pos : 0, buf, sizeof(buf));
  textRight(d, sansLarge(), width - 20, 298, buf);
  constexpr int kVolY = 366;  // the bar's centre line
  icon(d, Icon::Speaker, 18, kVolY - 13, 26);
  snprintf(buf, sizeof(buf), "%d%%", volume);
  const Face vf = sansBodyBold();
  const int vw = textWidth(d, vf, "100%");
  textRight(d, vf, width - 20, kVolY - lineStep(d, vf) / 2 - 2, buf);
  volumeBar(d, 54, kVolY - 7, width - 20 - vw - 12 - 54, 14, volume);
}

namespace {

// The note's line over the title column (UI 10: letters from 4 to 23 px under a line's y): its letters start 5 px
// under the top line's (y 58, letters down to 86), and the title's start 6 px under the note's.
constexpr int kNoteY = 88;
constexpr int kNoteDepth = 23;
constexpr int kNoteGap = 6;

// The note's words, or nullptr while the output is ready.
const char* outputNote(const audio::NowPlaying& np, char* buf, const size_t cap) {
  if (np.outputReady) return nullptr;
  const bool earbuds = audio::Player::get().outputRoute() == audio::OutputRoute::LeAudio;
  // 6p: the earbuds' note names the device as Settings > Audio does (a pair, a single device, LE Audio).
  const char* note = earbuds ? cf::settings::leNotConnectedNote(buf, cap) : tr(STR_AUDIO_NO_EARPHONES_SHORT);
#if CROSSFADE_AUDIO_LE
  if (audio::LeLink* link = earbuds ? audio::defaultLeLink() : nullptr) {
    audio::LeLinkStatus st;
    link->status(st);
    const audio::LeLine line = audio::leStatusLine(st);
    if (line == audio::LeLine::Looking) note = tr(STR_AUDIO_LE_LOOKING);
    if (line == audio::LeLine::Connecting) note = tr(STR_AUDIO_LE_CONNECTING);
    if (line == audio::LeLine::Reconnecting) note = tr(STR_AUDIO_LE_RECONNECTING);
    if (line == audio::LeLine::WifiOff) note = tr(STR_STATE_OFF);
  }
#endif
  return note;
}

int columnWidth(const int width) { return width - 20 - kPlayerColumnX; }

// The note as shown, always on one line: a form too long for the column (a long device name, "Earbuds not connected"
// in some languages) gives way to the short "Not connected".
const char* noteShown(AppCanvas& d, const int width, const audio::NowPlaying& np, char* buf, const size_t cap) {
  const char* note = outputNote(np, buf, cap);
  if (!note || !note[0]) return nullptr;
  if (textWidth(d, sansTiny(), note) > columnWidth(width)) note = tr(STR_CF_NOT_CONNECTED);
  return note;
}

}  // namespace

int outputNoteTitleY(AppCanvas& d, const int width, const audio::NowPlaying& np) {
  char buf[96];
  if (!noteShown(d, width, np, buf, sizeof(buf))) return 0;
  // The note's last row of ink, then the gap; the title's letters start 5 px under its y.
  return kNoteY + kNoteDepth + 1 + kNoteGap - 5;
}

void drawOutputNote(AppCanvas& d, const int width, const audio::NowPlaying& np) {
  char buf[96];
  const char* note = noteShown(d, width, np, buf, sizeof(buf));
  if (!note) return;
  // 6p: ending at the right margin, as the date line above it does, so it does not read as part of the title (which
  // starts at the column's left edge). Right to left the same: the column stays beside the cover.
  const Face f = sansTiny();
  char shown[120];
  fit(d, f, note, columnWidth(width), shown, sizeof(shown));
  textRight(d, f, width - 20, kNoteY, shown);
}

void RingDrag::begin(const int x, const int y) {
  active_ = onRing(x, y);
  moved_ = false;
  acc_ = 0.0f;
  turnDir_ = 0;
  lastAngle_ = atan2f(static_cast<float>(y - wheelCy()), static_cast<float>(x - wheelCx()));
}

int RingDrag::move(const int x, const int y) {
  if (!active_) return 0;
  const float a = atan2f(static_cast<float>(y - wheelCy()), static_cast<float>(x - wheelCx()));
  float delta = a - lastAngle_;
  if (delta > kPi) delta -= 2 * kPi;
  if (delta < -kPi) delta += 2 * kPi;
  // A frame takes about 0.6 s, so a fast turn can pass half a circle between two reads, which the wrap above counts
  // backwards: a jump of over 120 degrees against the way the ring was turning is the same way round (Music c.9.9).
  if (turnDir_ != 0 && std::fabs(delta) > 2.0943951f && (delta > 0.0f) != (turnDir_ > 0)) {
    delta += static_cast<float>(turnDir_) * 2 * kPi;
  }
  if (std::fabs(delta) > 0.05f) turnDir_ = delta > 0.0f ? 1 : -1;
  lastAngle_ = a;
  acc_ += delta;
  int steps = 0;
  while (acc_ >= kStepRadians) {
    acc_ -= kStepRadians;
    steps++;
  }
  while (acc_ <= -kStepRadians) {
    acc_ += kStepRadians;
    steps--;
  }
  if (steps != 0 || std::fabs(acc_) > 0.05f) moved_ = true;
  return steps;
}

Face headline() { return {NOTOSANS_16_FONT_ID, EpdFontFamily::BOLD}; }

Face headlineFor(const char* s) {
  if (s && BidiUtils::containsRtl(s)) return {cf::face::pageTitle().id, EpdFontFamily::REGULAR};
  return headline();
}

int drawPageHeader(AppCanvas& d, const int width, const char* title, const char* backWord, const int titleMaxW) {
  // Status line: the clock (when set) and the battery.
  const Face sf{UI_10_FONT_ID, EpdFontFamily::BOLD};
  char clockText[12];
  if (halClock.isAvailable() && halClock.formatTime(clockText, sizeof(clockText), SETTINGS.clockFormat == 1)) {
    text(d, sf, 32, 6, clockText);
  }
  const int pct = batteryPercent();
  char pctText[8];
  snprintf(pctText, sizeof(pctText), "%d%%", pct);
  battery(d, width - 32 - 30, 9, 30, 14, pct);
  textRight(d, sf, width - 32 - 30 - 6, 6, pctText);
  // "‹ Home"; right to left "Home ›" at the top right.
  const Face lf = sansSmall();
  const int ly = 36 + (44 - lineHeight(d, lf)) / 2;
  if (cf::rtl()) {
    thickLine(d, width - kPageMargin - 8, 50, width - kPageMargin - 2, 58, 2);
    thickLine(d, width - kPageMargin - 2, 58, width - kPageMargin - 8, 66, 2);
  } else {
    thickLine(d, kPageMargin + 8, 50, kPageMargin + 2, 58, 2);
    thickLine(d, kPageMargin + 2, 58, kPageMargin + 8, 66, 2);
  }
  textFrom(d, lf, kPageMargin + 16, ly, backWord ? backWord : tr(STR_AUDIO_HOME_LINK), 200);
  // The title, its foot on kPageHeaderBottom (a Hebrew or Arabic one in a face with its letters).
  const Face hf = headlineFor(title);
  textFrom(d, hf, kPageMargin, kPageHeaderBottom - lineHeight(d, hf), title,
           titleMaxW > 0 ? titleMaxW : width - 2 * kPageMargin);
  return kPageHeaderBottom;
}

void sectionLabel(AppCanvas& d, const int width, const int y, const char* left, const char* right) {
  if (cf::rtl()) {
    // Right to left: the label at the right, the other at the left.
    labelText(d, width - kPageMargin - labelWidth(d, left), y, left);
    if (right) labelText(d, kPageMargin, y, right);
    return;
  }
  labelText(d, kPageMargin, y, left);
  // Right-aligned, measured as it is drawn (6p: capitals and letters of any script, not byte by byte).
  if (right) labelText(d, width - kPageMargin - labelWidth(d, right), y, right);
}

}  // namespace apps::audioui

#endif  // CROSSFADE_AUDIO
