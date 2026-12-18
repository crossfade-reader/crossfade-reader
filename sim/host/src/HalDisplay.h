#pragma once
// Host (picco-sim) HalDisplay: same public surface as lib/hal/HalDisplay.h, backed by a memory
// framebuffer instead of the SDK's EInkDisplay. Grayscale is the SSD1677 overlay-mask path only.
#include <Arduino.h>
#include <BoardConfig.h>

#include "SimGrayscale.h"

class HalDisplay {
 public:
  using Controller = BoardConfig::DisplayController;
  Controller getController() const { return BoardConfig::ACTIVE.displayController; }

  using GrayscaleMode = freeink::GrayscaleMode;
  using GrayscaleCapabilities = freeink::GrayscaleCapabilities;
  using GrayscaleBase = freeink::GrayscaleBase;
  using GrayscaleEncoding = freeink::GrayscaleEncoding;

  GrayscaleCapabilities grayscaleCapabilities(GrayscaleMode mode = GrayscaleMode::Overlay) const;
  const char* controllerName() const { return "SSD1677 (picco-sim)"; }
  const char* panelName() const { return "picco-sim"; }
  void setReaderRefresh(bool) {}
  void setOverlayFullTone(bool) {}
  bool displayRetainedGrayscaleOverlay(uint16_t, uint16_t, uint16_t, uint16_t, bool) { return false; }
  // Small-area refresh (lib/hal/HalDisplay.h): the simulator presents just the rectangle, so a screenshot shows what
  // the glass would, including anything drawn outside it and never refreshed. Not while inverted, as on the device.
  bool canDisplayRegion() const { return !inverted_; }
  bool displayRegion(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint32_t* bytesSent);
  void prepareRegion() {}
  void releaseRegionPower() {}
  void redriveRegionOnNextRefresh(uint16_t, uint16_t, uint16_t, uint16_t) {}

  HalDisplay();
  ~HalDisplay();

  enum RefreshMode { FULL_REFRESH, HALF_REFRESH, FAST_REFRESH };

  void begin(bool seamless = false);

  static constexpr uint16_t DISPLAY_WIDTH = 800;  // Picco panel is 800x480 native; the UI rotates it to 480x800
  static constexpr uint16_t DISPLAY_HEIGHT = 480;
  static constexpr uint16_t DISPLAY_WIDTH_BYTES = DISPLAY_WIDTH / 8;
  static constexpr uint32_t BUFFER_SIZE = DISPLAY_WIDTH_BYTES * DISPLAY_HEIGHT;
  // SIM_SIZE=<w>x<h> (the portrait picture, as the PNG shows it, e.g. 552x768 or 540x960) gives the panel another size:
  // native <h> x <w>, as the other readers' panels are. The constants above are the default; the getters below are
  // what the renderer reads. <h> must be a multiple of 8, at most SIM_MAX_WIDTH; <w> at most SIM_MAX_HEIGHT.
  static constexpr uint16_t SIM_MAX_WIDTH = 1024;
  static constexpr uint16_t SIM_MAX_HEIGHT = 768;
  static constexpr uint32_t SIM_MAX_BUFFER_SIZE = SIM_MAX_WIDTH / 8 * SIM_MAX_HEIGHT;

  void clearScreen(uint8_t color = 0xFF) const;
  void drawImage(const uint8_t* imageData, uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                 bool fromProgmem = false) const;

  void displayBuffer(RefreshMode mode = RefreshMode::FAST_REFRESH, bool turnOffScreen = false);
  void displayBufferAsync(RefreshMode mode = RefreshMode::FAST_REFRESH);
  void waitRefreshComplete() {}
  bool supportsAsyncRefresh() const { return false; }

  void setInverted(bool inverted) { inverted_ = inverted; }
  bool isInverted() const { return inverted_; }

  void deepSleep();
  void controllerIdle() {}

  uint8_t* getFrameBuffer() const;
  uint8_t* lendFrameBufferStorage(uint32_t* sizeOut);
  void returnFrameBufferStorage();

  void preconditionGrayscale() {}
  void preconditionGrayscale(uint16_t, uint16_t, uint16_t, uint16_t) {}
  void displayGrayscaleBase(RefreshMode fallback = HALF_REFRESH, bool turnOffScreen = false);
  bool displayGrayscaleBase(GrayscaleMode mode, RefreshMode fallback = HALF_REFRESH, bool turnOffScreen = false);

  void copyGrayscaleLsbBuffers(const uint8_t* lsbBuffer);
  void copyGrayscaleMsbBuffers(const uint8_t* msbBuffer);
  void cleanupGrayscaleBuffers(const uint8_t* bwBuffer);
  void displayGrayBuffer(bool turnOffScreen = false);
  void writeGrayscalePlaneStrip(bool lsbPlane, const uint8_t* rows, uint16_t yStart, uint16_t numRows);

  uint16_t getDisplayWidth() const;
  uint16_t getDisplayHeight() const;
  uint16_t getDisplayWidthBytes() const { return getDisplayWidth() / 8; }
  uint32_t getBufferSize() const { return static_cast<uint32_t>(getDisplayWidthBytes()) * getDisplayHeight(); }

  // ---- simulator only ----
  void presentIfNeeded();  // main thread: push the last composed frame to the SDL window (no-op headless)
  bool shouldQuit() const;
  void requestQuit();
  // Writes the last presented frame as an 8-bit grey PNG, portrait as the user sees it (480x800 by default).
  bool savePng(const char* path) const;
  // Number of frames presented so far (a refresh = one frame); lets scripts wait for a repaint.
  unsigned long frameCount() const;

 private:
  bool inverted_ = false;
  bool lent_ = false;
};

extern HalDisplay display;
