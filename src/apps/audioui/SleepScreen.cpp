#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "AudioUi.h"
#include "SleepScreen.h"
#include "WheelUi.h"
#include "apps/AppCanvas.h"
#include "audio/BlankArt.h"
#include "audio/CoverArt.h"
#include "crossfade/settings/CfAudioStatus.h"
#include "crossfade/ui/CfDates.h"

namespace apps::audioui {

namespace {

constexpr int kMargin = 36;
constexpr int kTopY = 36;     // the top line (28 px high)
constexpr int kCoverY = 80;   // 36 + 28 + 16
constexpr int kFootPad = 32;  // under the foot line's text

bool isBook(const audio::NowPlaying& np) { return np.source == audio::Source::Book; }
bool isPodcast(const audio::NowPlaying& np) { return np.source == audio::Source::Podcast; }
bool isRadio(const audio::NowPlaying& np) { return np.source == audio::Source::Radio; }

// A dotted rule (the mock-ups' grey line, 1-bit).
void dotted(AppCanvas& d, const int x, const int y, const int w, const bool ink) {
  for (int i = 0; i < w; i += 2) d.drawPixel(x + i, y, ink);
}

// The cover's thumbnail at kSleepCover, white under it (also on the dark screen). False: none to draw.
bool drawCover(AppCanvas& d, const audio::CoverRef& ref, const int x, const int y) {
  char path[128];
  if (!ref.valid() || !audio::cover::thumbnail(ref, kSleepCover, path, sizeof(path), false)) return false;
  d.fillRect(x, y, kSleepCover, kSleepCover, false);
  if (d.drawBmpFile(path, x, y, kSleepCover, kSleepCover)) return true;
  return false;
}

}  // namespace

audio::rules::SleepFace sleepFace(const audio::NowPlaying& np, const bool dark, const bool earbuds) {
  audio::rules::SleepFace f;
  f.source = static_cast<uint8_t>(np.source);
  f.playing = np.state == audio::PlayState::Playing;
  f.index = np.index;
  uint32_t h = audio::rules::hashText(np.title);
  h = audio::rules::hashText(np.artist, h * 16777619u);
  h = audio::rules::hashText(np.album, h * 16777619u);
  h = audio::rules::hashText(np.chapter, h * 16777619u);
  h = audio::rules::hashText(np.cover.path, h * 16777619u);
  f.item = h;
  f.shuffle = np.source == audio::Source::Music && np.shuffle;
  f.repeat = np.source == audio::Source::Music ? static_cast<uint8_t>(np.repeat) : 0;
  f.dark = dark;
  f.volume = np.volume;
  f.output = earbuds ? 1 : 0;
  return f;
}

bool drawSleepScreen(GfxRenderer& r, const audio::NowPlaying& np, const bool dark, const bool earbuds,
                     const bool coverPending) {
  AppCanvas d(r);
  d.setArea(0, 0, r.getScreenWidth(), r.getScreenHeight());
  const int sw = d.width();
  const int sh = d.height();
  const bool ink = !dark;  // text and lines; the paper is the other colour
  d.fillRect(0, 0, sw, sh, dark);
  const int textW = sw - 2 * kMargin;

  // Top line: "Now playing", or the solid "Paused" tag; at the right the kind (books, podcasts) or the music's
  // shuffle and repeat signs, each only when on.
  // Right to left (cf::rtl()) the top line and the foot are mirrored: "Now playing" at the right, the kind or the
  // signs at the left; the cover stays in the middle and the title and its lines sit by their own direction.
  const bool paused = np.state != audio::PlayState::Playing;
  const bool flip = cf::rtl();
  const Face lf = label();
  const int lh = lineHeight(d, lf);
  if (paused) {
    const char* word = tr(STR_AUDIO_PAUSED_TAG);
    const int ww = labelWidth(d, word);
    const int w = 10 + 14 + 8 + ww + 12;
    const int bx = mirrorX(d, kMargin, w);
    d.fillRect(bx, kTopY, w, 28, ink);
    // The pause sign first: right to left at the tag's right end.
    icon(d, Icon::Pause, flip ? bx + w - 10 - 14 : bx + 10, kTopY + 7, 14, !ink);
    labelText(d, flip ? bx + 12 : bx + 10 + 14 + 8, kTopY + (28 - lh) / 2, word, !ink);
  } else {
    const char* now = tr(STR_AUDIO_NOW_PLAYING_LABEL);
    labelText(d, flip ? sw - kMargin - labelWidth(d, now) : kMargin, kTopY + (28 - lh) / 2, now, ink);
  }
  if (isBook(np) || isPodcast(np) || isRadio(np)) {
    // Radio: the word its own screens use (they are not translated yet).
    const char* kind = isBook(np) ? tr(STR_AUDIO_KIND_AUDIOBOOK) : isPodcast(np) ? tr(STR_AUDIO_KIND_PODCAST) : "Radio";
    labelText(d, flip ? kMargin : sw - kMargin - labelWidth(d, kind), kTopY + (28 - lh) / 2, kind, ink);
  } else if (np.source == audio::Source::Music) {
    // The signs from the end edge inwards, each drawn where its left-to-right box mirrors to (the signs themselves
    // are not mirrored).
    constexpr int kSign = 26;
    int x = sw - kMargin;
    const int sy = kTopY + 1;
    if (np.repeat != audio::Repeat::Off) {
      if (np.repeat == audio::Repeat::One) {
        const Face one{sansBodyBold().id, EpdFontFamily::BOLD};
        const int ow = textWidth(d, one, "1");
        text(d, one, mirrorX(d, x - ow, ow), kTopY + (28 - lineHeight(d, one)) / 2, "1", 0, ink);
        x -= ow + 3;
      }
      x -= kSign;
      icon(d, Icon::Repeat, mirrorX(d, x, kSign), sy, kSign, ink);
      x -= 14;
    }
    if (np.shuffle) icon(d, Icon::Shuffle, mirrorX(d, x - kSign, kSign), sy, kSign, ink);
  }

  // The cover across the width; an empty frame while it is being made; without one, the placeholder the lists
  // and players draw (cover() in AudioUi.cpp): a grey tile with the sign for what plays, in the paper's colour.
  const int coverX = (sw - kSleepCover) / 2;
  bool art = drawCover(d, np.cover, coverX, kCoverY);
  if (!art) {
    if (coverPending) {
      d.fillRect(coverX, kCoverY, kSleepCover, kSleepCover, dark);
    } else {
      const audio::blankart::Kind kind = isBook(np)      ? audio::blankart::Kind::Audiobook
                                         : isPodcast(np) ? audio::blankart::Kind::Podcast
                                         : isRadio(np)   ? audio::blankart::Kind::Radio
                                                         : audio::blankart::Kind::Music;
      d.fillRect(coverX, kCoverY, kSleepCover, kSleepCover, false);
      dither(d, coverX, kCoverY, kSleepCover, kSleepCover, 2);
      audio::blankart::drawSign(kind, coverX, kCoverY, kSleepCover,
                                [&](const int px, const int py) { d.drawPixel(px, py, dark); });
    }
    thickRect(d, coverX, kCoverY, kSleepCover, kSleepCover, 3, ink);
  }

  // The foot line, its place fixed: output and volume at the left, how to wake at the right.
  const Face ff = sansSmall();
  const int footTextY = sh - kFootPad - lineHeight(d, ff);
  const int footLineY = footTextY - 16;
  dotted(d, kMargin, footLineY, textW, ink);
  // 6p: the earbuds by the device's own words (a pair "Earbuds", a single device its name, else LE Audio).
  char output[48];
  char foot[112];
  snprintf(foot, sizeof(foot), tr(STR_AUDIO_SLEEP_FOOT_FORMAT),
           earbuds ? cf::settings::leOutputName(output, sizeof(output)) : tr(STR_AUDIO_OUTPUT_WIRED), np.volume);
  const Face fb{ff.id, EpdFontFamily::BOLD};
  // The output and volume always; how to wake only where it fits beside them (5b on the Picco: they ran together).
  const int footW = textWidth(d, fb, foot);
  const int wakeW = textWidth(d, ff, tr(STR_AUDIO_PRESS_POWER_TO_WAKE));
  textFrom(d, fb, kMargin, footTextY, foot, textW, ink);
  if (footW + 18 + wakeW <= textW) textTo(d, ff, sw - kMargin, footTextY, tr(STR_AUDIO_PRESS_POWER_TO_WAKE), ink);

  // The title, large and left-aligned (two lines when long), then the detail lines while they fit above the foot.
  // A title set right to left keeps to the right edge (its lines too), in a face with its letters.
  // Radio: what the station says is on ("Artist - Title", cut at the first " - " as its player screen does) is the
  // title, its artist the line under it, then the station; a song with no artist: the song, the station, its genre and
  // country; nothing said (or only the station's own name): the station, then its genre and country.
  char song[sizeof(np.artist)];
  const char* songTitle = "";
  const char* songArtist = "";
  if (isRadio(np)) {
    snprintf(song, sizeof(song), "%s", np.artist);
    songTitle = song;
    if (char* dash = strstr(song, " - ")) {
      *dash = '\0';
      songArtist = song;
      songTitle = dash + 3;
    }
    if (!songArtist[0] && strcmp(songTitle, np.title) == 0) songTitle = "";
  }
  int y = kCoverY + kSleepCover + 22;
  const char* title = songTitle[0] ? songTitle : np.title[0] ? np.title : tr(STR_MUSIC_NOW_PLAYING);
  const Face tf = headlineFor(title);
  d.setFace(tf.id, tf.style);
  const bool rtlTitle = cf::rtlText(title);
  const auto lines = d.wrapText(title, textW, 2);
  for (const auto& l : lines) {
    if (rtlTitle) {
      textRight(d, tf, kMargin + textW, y, l.c_str(), ink);
    } else {
      text(d, tf, kMargin, y, l.c_str(), textW, ink);
    }
    y += lineStep(d, tf) + 6;
  }
  y += 8;
  const int bottom = footLineY - 8;
  char line[200];
  const Face first = sansBodyBold();
  const Face second = sansBody();
  if (isBook(np)) {
    // 6p: "Ch." in the UI language.
    const int n = snprintf(line, sizeof(line), tr(STR_AUDIO_CHAPTER_SHORT_FORMAT), np.index + 1);
    if (np.chapter[0] && n > 0 && static_cast<size_t>(n) < sizeof(line)) {
      snprintf(line + n, sizeof(line) - n, " \xC2\xB7 %s", np.chapter);
    }
  } else if (isPodcast(np)) {
    snprintf(line, sizeof(line), "%s", np.artist);
  } else if (isRadio(np)) {
    snprintf(line, sizeof(line), "%s", songTitle[0] && !songArtist[0] ? np.title : songArtist);
  } else {
    snprintf(line, sizeof(line), "%s", np.artist);
  }
  if (line[0] && y + lineHeight(d, first) <= bottom) {
    textOwn(d, first, kMargin, textW, y, line, ink);
    y += lineStep(d, first) + 8;
  }
  // Author; album (music); date (podcasts: 6p, in the UI language's form, cf::dates).
  char date[32] = {};
  if (isPodcast(np)) cf::dates::utcDate(np.published, date, sizeof(date), true);
  const char* detail = isBook(np)                                     ? np.artist
                       : date[0]                                      ? date
                       : isRadio(np) && songTitle[0] && songArtist[0] ? np.title
                                                                      : np.album;
  if (detail[0] && y + lineHeight(d, second) <= bottom) textOwn(d, second, kMargin, textW, y, detail, ink);
  return art;
}

}  // namespace apps::audioui

#endif  // CROSSFADE_AUDIO
