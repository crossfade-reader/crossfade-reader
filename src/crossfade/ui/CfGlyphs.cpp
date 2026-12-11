#include "CfGlyphs.h"

#if CROSSFADE_AUDIO

#include <GfxRenderer.h>

#include <algorithm>
#include <cmath>

#include "CfGfx.h"
#include "audio/BlankArt.h"

namespace cf::glyph {

namespace {

constexpr float kDeg = 0.017453293f;

// --- Solid shapes: a point test on the unit square, two of four quarter points make a pixel (as BlankArt) --------

template <class On>
void fillShape(const GfxRenderer& r, const int x, const int y, const int size, On&& on) {
  if (size <= 0) return;
  const float step = 1.0f / static_cast<float>(size);
  for (int yy = 0; yy < size; ++yy) {
    for (int xx = 0; xx < size; ++xx) {
      int hits = 0;
      for (int q = 0; q < 4; ++q) {
        const float u = (xx + (q & 1 ? 0.75f : 0.25f)) * step;
        const float v = (yy + (q & 2 ? 0.75f : 0.25f)) * step;
        if (on(u, v)) ++hits;
      }
      if (hits >= 2) r.drawPixel(x + xx, y + yy, true);
    }
  }
}

using audio::blankart::detail::pill;

// Coordinates below are the mock-up's 48-unit view box.
bool onMore(const float u, const float v) {
  const float a = u * 48.0f;
  const float b = v * 48.0f;
  if (pill(a, b, 6, 6, 21, 21, 3) || pill(a, b, 27, 6, 42, 21, 3) || pill(a, b, 6, 27, 21, 42, 3)) return true;
  const float dx = a - 34.5f;
  const float dy = b - 34.5f;
  return dx * dx + dy * dy <= 7.5f * 7.5f;
}

float segmentDistance(const float px, const float py, const float ax, const float ay, const float bx, const float by) {
  const float vx = bx - ax;
  const float vy = by - ay;
  const float len2 = vx * vx + vy * vy;
  float t = len2 > 0 ? ((px - ax) * vx + (py - ay) * vy) / len2 : 0;
  t = t < 0 ? 0 : t > 1 ? 1 : t;
  const float dx = px - (ax + vx * t);
  const float dy = py - (ay + vy * t);
  return sqrtf(dx * dx + dy * dy);
}

bool onGear(const float u, const float v) {
  const float a = u * 48.0f - 24.0f;
  const float b = v * 48.0f - 24.0f;
  const float d = sqrtf(a * a + b * b);
  if (d <= 4.0f) return true;                     // hub
  if (d >= 12.25f && d <= 17.75f) return true;    // ring: r 15, 5.5 wide
  if (d < 12.25f) {
    // Three spokes from the hub to the ring, 3.5 wide, at 0, 120 and 240 degrees.
    for (int k = 0; k < 3; ++k) {
      const float ang = static_cast<float>(k) * 120.0f * kDeg;
      if (segmentDistance(a, b, 0, 0, 14.0f * cosf(ang), 14.0f * sinf(ang)) <= 1.75f) return true;
    }
    return false;
  }
  // Twelve teeth: a 6 x 8 rounded box at the top, turned in steps of 30 degrees.
  for (int k = 0; k < 12; ++k) {
    const float ang = -static_cast<float>(k) * 30.0f * kDeg;
    const float ra = a * cosf(ang) - b * sinf(ang);
    const float rb = a * sinf(ang) + b * cosf(ang);
    if (pill(ra, rb, -3.0f, -22.5f, 3.0f, -14.5f, 2.5f)) return true;
  }
  return false;
}

// --- Line drawings: strokes with round ends on a view box --------------------------------------------------------

struct Pen {
  const GfxRenderer& r;
  float ox, oy;  // the view box's origin on the screen
  float s;       // pixels per unit
  float w;       // stroke width in pixels
  float dx = 0, dy = 0;  // a shift in units (the SVG's translate)

  float X(const float v) const { return ox + (v + dx) * s; }
  float Y(const float v) const { return oy + (v + dy) * s; }

  template <class Dist>
  void band(const float x0, const float y0, const float x1, const float y1, Dist&& dist, const bool black = true) const {
    const float half = w / 2;
    const int left = static_cast<int>(floorf(std::min(x0, x1) - half)) - 1;
    const int right = static_cast<int>(ceilf(std::max(x0, x1) + half)) + 1;
    const int top = static_cast<int>(floorf(std::min(y0, y1) - half)) - 1;
    const int bottom = static_cast<int>(ceilf(std::max(y0, y1) + half)) + 1;
    for (int py = top; py <= bottom; ++py) {
      for (int px = left; px <= right; ++px) {
        if (dist(px + 0.5f, py + 0.5f) <= half) r.drawPixel(px, py, black);
      }
    }
  }

  void line(const float ax, const float ay, const float bx, const float by) const {
    const float x0 = X(ax), y0 = Y(ay), x1 = X(bx), y1 = Y(by);
    band(x0, y0, x1, y1, [&](const float px, const float py) { return segmentDistance(px, py, x0, y0, x1, y1); });
  }

  // An arc of the circle at (cx, cy): from a0 to a1 degrees, 0 = right, 90 = down (a1 > a0, a1 may pass 360).
  void arc(const float cx, const float cy, const float rad, const float a0, const float a1) const {
    const float x = X(cx), y = Y(cy), rr = rad * s;
    const float span = a1 - a0;
    const float e0x = x + rr * cosf(a0 * kDeg), e0y = y + rr * sinf(a0 * kDeg);
    const float e1x = x + rr * cosf(a1 * kDeg), e1y = y + rr * sinf(a1 * kDeg);
    band(x - rr, y - rr, x + rr, y + rr, [&](const float px, const float py) {
      const float ddx = px - x, ddy = py - y;
      if (span < 360.0f) {
        float a = atan2f(ddy, ddx) / kDeg - a0;
        a -= 360.0f * floorf(a / 360.0f);
        if (a > span) {
          // Past an end: its round cap.
          const float c0 = sqrtf((px - e0x) * (px - e0x) + (py - e0y) * (py - e0y));
          const float c1 = sqrtf((px - e1x) * (px - e1x) + (py - e1y) * (py - e1y));
          return std::min(c0, c1);
        }
      }
      return fabsf(sqrtf(ddx * ddx + ddy * ddy) - rr);
    });
  }

  void ring(const float cx, const float cy, const float rad) const { arc(cx, cy, rad, 0, 360); }

  void dot(const float cx, const float cy, const float rad) const {
    const float x = X(cx), y = Y(cy);
    const float rr = std::max(rad * s, 1.2f);
    const int ri = static_cast<int>(ceilf(rr)) + 1;
    for (int py = -ri; py <= ri; ++py) {
      for (int px = -ri; px <= ri; ++px) {
        const float fx = floorf(x) + px + 0.5f - x, fy = floorf(y) + py + 0.5f - y;
        if (fx * fx + fy * fy <= rr * rr) r.drawPixel(static_cast<int>(floorf(x)) + px, static_cast<int>(floorf(y)) + py, true);
      }
    }
  }

  // A region given by its signed distance in units (negative inside): white inside when asked, then its outline.
  template <class Sdf>
  void outline(const float x0, const float y0, const float x1, const float y1, Sdf&& sdf, const bool whiteInside) const {
    const float half = w / 2;
    const int left = static_cast<int>(floorf(X(x0) - half)) - 1;
    const int right = static_cast<int>(ceilf(X(x1) + half)) + 1;
    const int top = static_cast<int>(floorf(Y(y0) - half)) - 1;
    const int bottom = static_cast<int>(ceilf(Y(y1) + half)) + 1;
    for (int py = top; py <= bottom; ++py) {
      for (int px = left; px <= right; ++px) {
        const float d = sdf((px + 0.5f - ox) / s - dx, (py + 0.5f - oy) / s - dy) * s;
        if (fabsf(d) <= half) {
          r.drawPixel(px, py, true);
        } else if (whiteInside && d < 0) {
          r.drawPixel(px, py, false);
        }
      }
    }
  }
};

float discSdf(const float x, const float y, const float cx, const float cy, const float rad) {
  return sqrtf((x - cx) * (x - cx) + (y - cy) * (y - cy)) - rad;
}

// The mock-ups' cloud ("M7 18.5h10.2a3.8 3.8 0 0 0 .5-7.6A5.6 5.6 0 0 0 7.1 9.6 4.5 4.5 0 0 0 7 18.5z" on 24 units):
// three discs over a flat base.
float cloudSdf(const float x, const float y) {
  float d = discSdf(x, y, 7.05f, 14.05f, 4.45f);
  d = std::min(d, discSdf(x, y, 12.2f, 11.93f, 5.6f));
  d = std::min(d, discSdf(x, y, 17.45f, 14.7f, 3.8f));
  // The base: a box from the left disc's centre to the right one's, down to the flat bottom.
  const float bx = fabsf(x - 12.25f) - 5.2f;
  const float by = fabsf(y - 16.25f) - 2.25f;
  const float outside = sqrtf(std::max(bx, 0.0f) * std::max(bx, 0.0f) + std::max(by, 0.0f) * std::max(by, 0.0f));
  const float box = outside + std::min(std::max(bx, by), 0.0f);
  return std::min(d, box);
}

void cloud(Pen pen, const float dx, const float dy, const bool whiteInside) {
  pen.dx = dx;
  pen.dy = dy;
  pen.outline(2.6f, 6.3f, 21.3f, 18.5f, cloudSdf, whiteInside);
}

Pen penFor(const GfxRenderer& r, const int x, const int y, const int size, const float box, const float strokeUnits) {
  const float s = static_cast<float>(size) / box;
  return Pen{r, static_cast<float>(x), static_cast<float>(y), s, std::max(2.0f, strokeUnits * s)};
}

}  // namespace

void section(const GfxRenderer& r, const Section s, const int x, const int y, const int size) {
  using audio::blankart::Kind;
  switch (s) {
    case Section::More:
      fillShape(r, x, y, size, onMore);
      return;
    case Section::Settings:
      fillShape(r, x, y, size, onGear);
      return;
    default:
      break;
  }
  const Kind kind = s == Section::Books        ? Kind::Book
                    : s == Section::Audiobooks ? Kind::Audiobook
                    : s == Section::Podcasts   ? Kind::Podcast
                                               : Kind::Music;
  // BlankArt's signs sit in the middle of a cover tile; here the sign fills the box: the tile's middle two thirds.
  fillShape(r, x, y, size, [kind](const float u, const float v) {
    return audio::blankart::onSign(kind, 0.17f + 0.66f * u, 0.17f + 0.66f * v);
  });
}

Wx wxFor(const cosmos::Condition c, const bool night) {
  using cosmos::Condition;
  switch (c) {
    case Condition::Clear:
    case Condition::MostlyClear:
      return night ? Wx::ClearNight : Wx::Sun;
    case Condition::PartlyCloudy:
      return night ? Wx::Cloud : Wx::PartlyCloudy;
    case Condition::Fog:
      return Wx::Fog;
    case Condition::Drizzle:
    case Condition::Rain:
    case Condition::HeavyRain:
    case Condition::FreezingRain:
    case Condition::Showers:
      return Wx::Rain;
    case Condition::Snow:
    case Condition::SnowShowers:
      return Wx::Snow;
    case Condition::Thunder:
      return Wx::Storm;
    case Condition::Cloudy:
    case Condition::Unknown:
      break;
  }
  return Wx::Cloud;
}

void weather(const GfxRenderer& r, const Wx symbol, const int x, const int y, const int size) {
  const Pen p = penFor(r, x, y, size, 24.0f, 1.8f);
  switch (symbol) {
    case Wx::Sun:
      p.ring(12, 12, 4.2f);
      p.line(12, 2.5f, 12, 5.5f);
      p.line(12, 18.5f, 12, 21.5f);
      p.line(2.5f, 12, 5.5f, 12);
      p.line(18.5f, 12, 21.5f, 12);
      p.line(5.3f, 5.3f, 7.4f, 7.4f);
      p.line(16.6f, 16.6f, 18.7f, 18.7f);
      p.line(5.3f, 18.7f, 7.4f, 16.6f);
      p.line(16.6f, 7.4f, 18.7f, 5.3f);
      return;
    case Wx::PartlyCloudy:
      p.ring(8, 8, 3);
      p.line(8, 1.8f, 8, 3.6f);
      p.line(1.8f, 8, 3.6f, 8);
      p.line(3.6f, 3.6f, 4.9f, 4.9f);
      p.line(12.4f, 3.6f, 11.1f, 4.9f);
      cloud(p, 2, 2.5f, true);
      return;
    case Wx::Cloud:
      cloud(p, 0, 0, false);
      return;
    case Wx::Rain:
      cloud(p, 0, -3, false);
      p.line(8.5f, 18.5f, 7.3f, 21.7f);
      p.line(12.5f, 18.5f, 11.3f, 21.7f);
      p.line(16.5f, 18.5f, 15.3f, 21.7f);
      return;
    case Wx::Storm:
      cloud(p, 0, -3, false);
      p.line(13, 16, 10, 20);
      p.line(10, 20, 13.5f, 20);
      p.line(13.5f, 20, 11.5f, 23.5f);
      return;
    case Wx::Snow:
      cloud(p, 0, -3, false);
      p.dot(8, 19.2f, 0.95f);
      p.dot(12.2f, 19.2f, 0.95f);
      p.dot(16.4f, 19.2f, 0.95f);
      p.dot(10.1f, 22.4f, 0.95f);
      p.dot(14.3f, 22.4f, 0.95f);
      return;
    case Wx::Fog:
      cloud(p, 0, -3, false);
      p.line(5, 19, 19, 19);
      p.line(7.5f, 22.3f, 16.5f, 22.3f);
      return;
    case Wx::ClearNight:
      // "M19 14.5A8 8 0 0 1 9.5 5a8 8 0 1 0 9.5 9.5z": a disc with a second disc cut from its upper right.
      p.outline(3, 4.5f, 19.5f, 21, [](const float px, const float py) {
        return std::max(discSdf(px, py, 11.17f, 12.83f, 8), -discSdf(px, py, 17.33f, 6.67f, 8));
      }, false);
      return;
  }
}

void moonDisc(const GfxRenderer& r, const int x, const int y, const int size, const int litPercent,
              const bool waxing) {
  const float rad = static_cast<float>(size) / 2.0f - 3.0f;  // the mock-up: r 43 in a 92 box
  const float c = static_cast<float>(size) / 2.0f;
  const float k = static_cast<float>(std::max(0, std::min(100, litPercent))) / 100.0f;
  for (int py = 0; py < size; ++py) {
    for (int px = 0; px < size; ++px) {
      const float fx = px + 0.5f - c;
      const float fy = py + 0.5f - c;
      const float d = sqrtf(fx * fx + fy * fy);
      if (d > rad + 1.0f) continue;
      bool black = d >= rad - 1.0f;  // the 2 px outline
      if (!black) {
        // The terminator is half an ellipse: at this height the lit part begins at half * (1 - 2k) from the middle.
        const float half = sqrtf(std::max(0.0f, rad * rad - fy * fy));
        const float edge = half * (1.0f - 2.0f * k);
        const float side = waxing ? fx : -fx;
        black = side < edge;
      }
      r.drawPixel(x + px, y + py, black);
    }
  }
}

void zodiac(const GfxRenderer& r, const int sign, const int x, const int y, const int size) {
  const Pen p = penFor(r, x, y, size, 48.0f, 3.5f);
  switch (sign) {
    case 0:  // Aries: a stem and two horns curling out
      p.line(24, 18, 24, 42);
      p.arc(15.5f, 18, 8.5f, 150, 360);
      p.arc(32.5f, 18, 8.5f, 180, 390);
      return;
    case 1:  // Taurus: a ring under a bowl of horns
      p.ring(24, 30, 10);
      p.arc(24, 7, 13, 15, 165);
      return;
    case 2:  // Gemini: two pillars between two bowed bars
      p.line(17, 11, 17, 37);
      p.line(31, 11, 31, 37);
      p.arc(24, -4, 15, 50, 130);
      p.arc(24, 52, 15, 230, 310);
      return;
    case 3:  // Cancer: two small rings, each with a long arc
      p.ring(15, 19, 5);
      p.arc(24, 23, 14.5f, 215, 335);
      p.ring(33, 29, 5);
      p.arc(24, 25, 14.5f, 35, 155);
      return;
    case 4:  // Leo: a small ring, a high loop and a curled tail
      p.ring(14, 29, 5);
      p.arc(26, 18, 10, 150, 420);
      p.line(31, 26.7f, 33.2f, 36);
      p.arc(38, 36, 4.8f, 20, 180);
      return;
    case 5:  // Virgo: three arches, the last tucked in
      p.line(9, 12, 9, 38);
      p.arc(14.5f, 17, 5.5f, 180, 360);
      p.line(20, 17, 20, 38);
      p.arc(25.5f, 17, 5.5f, 180, 360);
      p.line(31, 17, 31, 38);
      p.arc(36, 21, 5, 270, 450);
      p.line(36, 26, 27, 42);
      return;
    case 6:  // Libra: a rising arc over a base line
      p.line(8, 40, 40, 40);
      p.line(8, 32, 17.2f, 32);
      p.line(30.8f, 32, 40, 32);
      p.arc(24, 24, 10.5f, 130, 410);
      return;
    case 7:  // Scorpio: three arches and a tail with an arrow
      p.line(8, 12, 8, 36);
      p.arc(13, 17, 5, 180, 360);
      p.line(18, 17, 18, 36);
      p.arc(23, 17, 5, 180, 360);
      p.line(28, 17, 28, 33);
      p.arc(33.5f, 33, 5.5f, 0, 180);
      p.line(39, 33, 39, 25);
      p.line(34.5f, 29.5f, 39, 25);
      p.line(43.5f, 29.5f, 39, 25);
      return;
    case 8:  // Sagittarius: the mock-up's arrow
      p.line(8, 40, 40, 8);
      p.line(24, 8, 40, 8);
      p.line(40, 8, 40, 24);
      p.line(12, 20, 28, 36);
      return;
    case 9:  // Capricorn: a V, a hook and a loop
      p.line(7, 12, 15, 34);
      p.line(15, 34, 22, 14);
      p.arc(27, 14, 5, 180, 360);
      p.line(32, 14, 32, 34);
      p.ring(26.5f, 35, 5.5f);
      return;
    case 10:  // Aquarius: two waves
      for (int row = 0; row < 2; ++row) {
        const float top = 12.0f + 14.0f * row;
        for (int i = 0; i < 6; ++i) {
          const float x0 = 6.0f + 6.0f * i;
          p.line(x0, i % 2 ? top : top + 7, x0 + 6, i % 2 ? top + 7 : top);
        }
      }
      return;
    case 11:  // Pisces: two bows back to back, tied by a bar
      p.arc(1, 24, 17, -52, 52);
      p.arc(47, 24, 17, 128, 232);
      p.line(10, 24, 38, 24);
      return;
    default:
      return;
  }
}

void arrowUp(const GfxRenderer& r, const int cx, const int cy) {
  stroke(r, cx - 6, cy + 3, cx, cy - 3, 2);
  stroke(r, cx + 6, cy + 3, cx, cy - 3, 2);
}

void arrowDown(const GfxRenderer& r, const int cx, const int cy) {
  stroke(r, cx - 6, cy - 3, cx, cy + 3, 2);
  stroke(r, cx + 6, cy - 3, cx, cy + 3, 2);
}

void cross(const GfxRenderer& r, const int cx, const int cy) {
  stroke(r, cx - 6, cy - 6, cx + 6, cy + 6, 2);
  stroke(r, cx + 6, cy - 6, cx - 6, cy + 6, 2);
}

void tick(const GfxRenderer& r, const int cx, const int cy) {
  stroke(r, cx - 5, cy, cx - 2, cy + 4, 2);
  stroke(r, cx - 2, cy + 4, cx + 5, cy - 4, 2);
}

namespace {

// The face a mark's text is set in: 13 px in a mark under 22 px, else 15 px.
Face lineFace(const int h) { return h >= 22 ? face::bodyStrong() : face::caption(); }
constexpr int kBarPad = 6;

}  // namespace

int lineMarkWidth(const GfxRenderer& r, const LineMark& mark, const int h, const bool full) {
  if (mark.shape == LineMark::Shape::None) return 0;
  if (mark.shape == LineMark::Shape::Disc && !mark.text[1]) return h;
  const char* s = mark.shape == LineMark::Shape::Bar && full && mark.full[0] ? mark.full : mark.text;
  return std::max(h, textWidth(r, lineFace(h), s) + 2 * kBarPad);
}

void lineMark(const GfxRenderer& r, const LineMark& mark, const int x, const int y, const int h, const bool full) {
  if (mark.shape == LineMark::Shape::None) return;
  const int w = lineMarkWidth(r, mark, h, full);
  const Face f = lineFace(h);
  const char* s = mark.shape == LineMark::Shape::Bar && full && mark.full[0] ? mark.full : mark.text;
  // The ground: a disc, or a bar with half-round ends (two discs and the box between them).
  const int rad = (h - 1) / 2;
  disc(r, x + rad, y + rad, rad, true);
  if (w > h) {
    disc(r, x + w - 1 - rad, y + rad, rad, true);
    r.fillRect(x + rad, y, w - 2 * rad, 2 * rad + 1, true);
  }
  // The text, centred: capitals are 0.727 em tall in Inter.
  const int cap = (f.cssPx * 727 + 500) / 1000;
  const int base = y + rad + (cap + 1) / 2;
  textWhite(r, f, x + (w - textWidth(r, f, s)) / 2, base, s);
}

}  // namespace cf::glyph

#endif  // CROSSFADE_AUDIO
