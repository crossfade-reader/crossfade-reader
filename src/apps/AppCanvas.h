#pragma once

#include <GfxRenderer.h>

#include <cstdint>
#include <string>
#include <vector>

// Drawing adapter for the audio apps. Its method names follow SUMI's
// PluginRenderer (MIT, psychoplath9450; GxEPD2/Adafruit-GFX style: setCursor +
// print with a baseline y, bool colors), mapped onto GfxRenderer and the
// theme's UI fonts, which follow the UI font setting.
//
// Coordinates are relative to the app's content area (inside the theme's
// header and the button bar); (0,0) is its top-left corner. Nothing is
// clipped, so stay inside width() x height().
namespace apps {

// Color constants: true = ink.
static constexpr bool GxEPD_BLACK = true;
static constexpr bool GxEPD_WHITE = false;

// Which picture draw() is producing. Full: a fresh frame on a white screen.
// Update: a fast refresh over the last frame; redraw only what changed.
enum class AppPass : uint8_t { Full, Update };

// Theme UI font roles. Small is the theme's caption font; Body and Large are
// the UI fonts the theme uses for list rows and headers (Large is drawn bold).
enum class AppFont : uint8_t { Small, Body, Large };

class AppCanvas {
 public:
  explicit AppCanvas(GfxRenderer& gfx) : gfx_(gfx) {}

  // Host only: places the canvas on screen.
  void setArea(int x, int y, int width, int height);

  // The renderer behind the canvas, for the games' CrossFade-look pages (src/apps/GameKit.h), which draw with
  // the Inter faces of src/crossfade/ui at screen coordinates. Only valid on a canvas placed at (0, 0) (a
  // full-screen app).
  GfxRenderer& gfx() const { return gfx_; }

  int width() const { return width_; }
  int height() const { return height_; }

  // The renderer behind the canvas, for apps drawn in the CrossFade look with the cf:: helpers
  // (src/crossfade/ui). Those draw in screen coordinates: use it only in a fullScreen() app, whose canvas
  // starts at the screen's top-left corner.
  GfxRenderer& renderer() const { return gfx_; }

  // --- Touch targets (App::tapTarget()) ---
  // Registers a tappable rect in canvas coordinates for the frame being
  // drawn. The host clears the list before each full redraw; a target added
  // again with the same id replaces the old one (an Update pass may redraw
  // only what changed). Ignored once the list is full.
  void addTarget(int x, int y, int w, int h, int id);
  // Host only: the target under a canvas point (the last one added wins), or false.
  bool targetAt(int x, int y, int& id) const;
  void clearTargets() { targetCount_ = 0; }  // host only

  // Fills the content area only; the theme's header and hints stay.
  void fillScreen(bool color);

  // --- Passes ---
  void setPass(AppPass pass) { pass_ = pass; }  // host only
  AppPass pass() const { return pass_; }

  // --- Text ---
  void setFontRole(AppFont role) {
    font_ = role;
    forceBold_ = false;
    face_ = 0;
  }
  // Same role in bold (Large is always bold).
  void setFontRole(AppFont role, bool bold) {
    font_ = role;
    forceBold_ = bold;
    face_ = 0;
  }
  // A fixed registered face instead of a role, for an app with its own
  // typography: it does not follow the UI font size.
  // Every text call uses it until the next setFontRole/setFont/setTextSize.
  void setFace(int fontId, EpdFontFamily::Style style = EpdFontFamily::REGULAR) {
    face_ = fontId;
    faceStyle_ = style;
  }
  AppFont fontRole() const { return font_; }
  void setTextColor(bool color) { textBlack_ = color; }
  // y is the text baseline, as in GxEPD2.
  void setCursor(int x, int y) {
    cursorX_ = x;
    cursorY_ = y;
  }
  int getCursorX() const { return cursorX_; }
  int getCursorY() const { return cursorY_; }

  void print(const char* text);
  void print(char c);
  void print(int value);
  void print(unsigned int value);
  void print(long value);
  void print(unsigned long value);
  void println(const char* text = "");
  void printf(const char* fmt, ...) __attribute__((format(printf, 2, 3)));

  // Adafruit-GFX style: x1 = 0, y1 = -ascender, w = advance width, h = ascender.
  void getTextBounds(const char* text, int x, int y, int16_t* x1, int16_t* y1, uint16_t* w, uint16_t* h);
  int getTextWidth(const char* text) const;
  // Width of text[0, length) (not NUL-terminated; at most 255 bytes).
  int getTextWidth(const char* text, size_t length) const;
  int getLineHeight() const;
  int getAscender() const;
  // Word-wrap into lines no wider than maxWidth (cold path: allocates).
  std::vector<std::string> wrapText(const char* text, int maxWidth, int maxLines = 32) const;

  // --- Shapes (color: true = black) ---
  void drawPixel(int x, int y, bool color);
  void drawLine(int x1, int y1, int x2, int y2, bool color);
  void drawFastHLine(int x, int y, int w, bool color);
  void drawFastVLine(int x, int y, int h, bool color);
  void drawRect(int x, int y, int w, int h, bool color);
  void fillRect(int x, int y, int w, int h, bool color);
  // The theme's light-gray dither, for selection/highlight fills.
  void fillRectGray(int x, int y, int w, int h);
  void drawRoundRect(int x, int y, int w, int h, int r, bool color);
  void fillRoundRect(int x, int y, int w, int h, int r, bool color);
  void drawCircle(int cx, int cy, int r, bool color);
  void fillCircle(int cx, int cy, int r, bool color);
  void drawTriangle(int x0, int y0, int x1, int y1, int x2, int y2, bool color);
  void fillTriangle(int x0, int y0, int x1, int y1, int x2, int y2, bool color);
  // 1-bit, MSB first, rows padded to whole bytes (GxEPD2 format). The 6-arg
  // form draws set bits only; the 7-arg form paints both bg and fg.
  void drawBitmap(int x, int y, const uint8_t* bitmap, int w, int h, bool color);
  void drawBitmap(int x, int y, const uint8_t* bitmap, int w, int h, bool bgColor, bool fgColor);
  // A BMP file from the SD card (the reader's sleep-screen / cover format),
  // scaled to fit w x h. False when it is missing or unreadable. Streams the
  // file row by row; nothing is held after the call.
  bool drawBmpFile(const char* path, int x, int y, int w, int h);

 private:
  int fontId() const;
  bool bold() const { return font_ == AppFont::Large || forceBold_; }
  EpdFontFamily::Style style() const;

  GfxRenderer& gfx_;
  int originX_ = 0;
  int originY_ = 0;
  int width_ = 0;
  int height_ = 0;
  int cursorX_ = 0;
  int cursorY_ = 0;
  AppFont font_ = AppFont::Body;
  bool forceBold_ = false;
  int face_ = 0;  // setFace(); 0: the role's font
  EpdFontFamily::Style faceStyle_ = EpdFontFamily::REGULAR;
  bool textBlack_ = true;
  AppPass pass_ = AppPass::Full;
  struct Target {
    int16_t x, y, w, h;
    int16_t id;
  };
  static constexpr int kMaxTargets = 48;
  Target targets_[kMaxTargets]{};
  int targetCount_ = 0;
};

}  // namespace apps
