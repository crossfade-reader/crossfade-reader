#pragma once

// The picture shown where an item has no cover: a grey tile with a white sign for what the item is. The signs are
// drawn for this firmware as shapes on a unit square, so one definition serves every size and both canvases
// (the shell's GfxRenderer and the apps' AppCanvas). Pure: no hardware, no allocation.

#include <cmath>
#include <cstdint>

namespace audio::blankart {

enum class Kind : uint8_t { Music, Podcast, Audiobook, Book, Radio };

namespace detail {

inline bool box(const float u, const float v, const float x0, const float y0, const float x1, const float y1) {
  return u >= x0 && u <= x1 && v >= y0 && v <= y1;
}

// A box with round corners of radius r.
inline bool pill(const float u, const float v, const float x0, const float y0, const float x1, const float y1,
                 const float r) {
  if (!box(u, v, x0, y0, x1, y1)) return false;
  const float cx = u < x0 + r ? x0 + r : u > x1 - r ? x1 - r : u;
  const float cy = v < y0 + r ? y0 + r : v > y1 - r ? y1 - r : v;
  const float dx = u - cx;
  const float dy = v - cy;
  return dx * dx + dy * dy <= r * r;
}

// An ellipse turned by `turn` radians (a note head leans up to the right).
inline bool head(const float u, const float v, const float cx, const float cy, const float rx, const float ry,
                 const float turn) {
  const float c = cosf(turn);
  const float s = sinf(turn);
  const float dx = (u - cx) * c + (v - cy) * s;
  const float dy = -(u - cx) * s + (v - cy) * c;
  return dx * dx / (rx * rx) + dy * dy / (ry * ry) <= 1.0f;
}

inline bool band(const float u, const float v, const float cx, const float cy, const float r, const float t) {
  const float d = sqrtf((u - cx) * (u - cx) + (v - cy) * (v - cy));
  return d >= r - t / 2 && d <= r + t / 2;
}

// Two beamed notes, the beam rising to the right.
inline bool music(const float u, const float v) {
  const auto beamTop = [](const float x) { return 0.325f - (x - 0.38f) * 0.20f; };
  if (u >= 0.38f && u <= 0.74f && v >= beamTop(u) && v <= beamTop(u) + 0.125f) return true;
  if (u >= 0.38f && u <= 0.435f && v >= beamTop(u) && v <= 0.70f) return true;
  if (u >= 0.685f && u <= 0.74f && v >= beamTop(u) && v <= 0.63f) return true;
  return head(u, v, 0.335f, 0.70f, 0.108f, 0.082f, -0.38f) || head(u, v, 0.64f, 0.63f, 0.108f, 0.082f, -0.38f);
}

// A studio microphone: capsule, cradle, stand and foot.
inline bool podcast(const float u, const float v) {
  if (pill(u, v, 0.405f, 0.19f, 0.595f, 0.56f, 0.095f)) return true;
  if (v >= 0.42f && band(u, v, 0.5f, 0.42f, 0.185f, 0.05f)) return true;
  if (pill(u, v, 0.295f, 0.37f, 0.335f, 0.43f, 0.02f) || pill(u, v, 0.665f, 0.37f, 0.705f, 0.43f, 0.02f)) return true;
  if (box(u, v, 0.475f, 0.60f, 0.525f, 0.76f)) return true;
  return pill(u, v, 0.37f, 0.75f, 0.63f, 0.805f, 0.027f);
}

// 7a, a radio station: a mast on the microphone's stand and foot, a dot at its top and two rings round it, open
// below where the mast stands.
inline bool radio(const float u, const float v) {
  const float cx = 0.5f;
  const float cy = 0.40f;
  const float dx = u - cx;
  const float dy = v - cy;
  if (dx * dx + dy * dy <= 0.06f * 0.06f) return true;
  if (box(u, v, 0.475f, cy, 0.525f, 0.76f)) return true;
  if (pill(u, v, 0.37f, 0.75f, 0.63f, 0.805f, 0.027f)) return true;
  // The rings' gap: 38 degrees either side of straight down.
  if (dy > 0.0f && (dx < 0.0f ? -dx : dx) < dy * 0.781f) return false;
  return band(u, v, cx, cy, 0.155f, 0.05f) || band(u, v, cx, cy, 0.27f, 0.05f);
}

// Headphones: a band over two ear cups.
inline bool audiobook(const float u, const float v) {
  if (v <= 0.54f && band(u, v, 0.5f, 0.54f, 0.255f, 0.055f)) return true;
  return pill(u, v, 0.20f, 0.50f, 0.345f, 0.77f, 0.05f) || pill(u, v, 0.655f, 0.50f, 0.80f, 0.77f, 0.05f);
}

// An open book seen from the front: two pages falling towards the spine.
inline bool book(const float u, const float v) {
  const float a = u < 0.5f ? u : 1.0f - u;  // 0 at an outer edge, 0.5 at the spine
  if (a < 0.17f || a > 0.48f) return false;
  const float t = (a - 0.17f) / 0.31f;  // across one page
  const float top = 0.29f + 0.075f * t * t;
  const float bottom = 0.675f + 0.075f * t * t;
  if (v < top || v > bottom) return false;
  // Round the two outer corners of each page.
  const float r = 0.045f;
  if (a < 0.17f + r) {
    const float cy = v < top + r ? top + r : v > bottom - r ? bottom - r : v;
    const float dx = a - (0.17f + r);
    const float dy = v - cy;
    if (dx * dx + dy * dy > r * r) return false;
  }
  return true;
}

}  // namespace detail

// Whether the point (u, v), each 0..1 across the tile, is on the sign.
inline bool onSign(const Kind kind, const float u, const float v) {
  switch (kind) {
    case Kind::Podcast:
      return detail::podcast(u, v);
    case Kind::Audiobook:
      return detail::audiobook(u, v);
    case Kind::Book:
      return detail::book(u, v);
    case Kind::Radio:
      return detail::radio(u, v);
    case Kind::Music:
    default:
      return detail::music(u, v);
  }
}

// Calls paper(x, y) for every pixel of the sign in a size x size tile at (x, y). The caller fills the tile grey
// first. A pixel is on the sign when at least two of its four quarter points are (smoother edges at small sizes).
template <class Paper>
void drawSign(const Kind kind, const int x, const int y, const int size, Paper&& paper) {
  if (size <= 0) return;
  const float step = 1.0f / static_cast<float>(size);
  for (int yy = 0; yy < size; ++yy) {
    for (int xx = 0; xx < size; ++xx) {
      int hits = 0;
      for (int q = 0; q < 4; ++q) {
        const float u = (xx + (q & 1 ? 0.75f : 0.25f)) * step;
        const float v = (yy + (q & 2 ? 0.75f : 0.25f)) * step;
        if (onSign(kind, u, v)) ++hits;
      }
      if (hits >= 2) paper(x + xx, y + yy);
    }
  }
}

}  // namespace audio::blankart
