#pragma once

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <cstdint>

#include "activities/Activity.h"
#include "crossfade/ui/CfFocus.h"
#include "crossfade/ui/CfUi.h"

namespace cf::settings {

// Settings > System > About > "Device info", in the CrossFade look: CrossFade's mark and name with its whole version
// and "Community built, on CrossPoint." at the top (what the About card carried), the CrossPoint release it is based
// on, the device, the SD card and the hardware under section labels, a Licences
// row, and the project's statement as text. Label at the left, value at the right; a value too wide for that goes
// on the line under its label. Paged with the "1 of N" footer. The labels are plain English on every unit, as on
// CrossPoint's About page (support reads these screens in any language). CrossPoint's own About page
// (AboutActivity) is what boards without the CrossFade screens open.
class CfDeviceInfoActivity final : public Activity {
 public:
  CfDeviceInfoActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("DeviceInfo", renderer, mappedInput) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

  // Room for every board's blocks (the Picco with LE Audio has 21: its rows, Licences and two paragraphs).
  static constexpr int kMaxBlocks = 24;

 private:
  enum Hit : int16_t { HitLicences = 1, HitFooter };
  enum class Kind : uint8_t { Brand, Value, Link, Text };
  struct Block {
    Kind kind;
    const char* heading;  // the section it starts; nullptr = the section of the block before
    const char* label;    // Value and Link rows
    const char* text;     // Text: the paragraph; Value: points into values_
  };
  char* add(Kind kind, const char* heading, const char* label, const char* text = nullptr);
  void openLicences();

  Block blocks_[kMaxBlocks] = {};
  char values_[kMaxBlocks][64] = {};
  int count_ = 0;
  ui::HitTable hits_;
  ui::PageFocus focus_;  // the keys (8a); the .cpp gives it the footer to pass over
  int page_ = 0;
  int pages_ = 1;
};

// Device info > Licences: the open-source components in this firmware, name over licence, grouped (firmware and
// platform, libraries, audio, fonts, hyphenation) and paged like Device info.
class CfLicencesActivity final : public Activity {
 public:
  CfLicencesActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Licences", renderer, mappedInput) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum Hit : int16_t { HitFooter = 1 };
  ui::HitTable hits_;
  ui::PageFocus focus_;  // the keys (8a); the .cpp gives it the footer to pass over
  int page_ = 0;
  int pages_ = 1;
};

}  // namespace cf::settings

#endif  // CROSSFADE_AUDIO
