#pragma once
#include <BoardConfig.h>

#include <cstdint>
#include <string>

#include "activities/UiListActivity.h"

// Also used by CrossFade's Device info page (src/crossfade/settings/CfDeviceInfoActivity.cpp).
namespace about_info {
// "14.5 GB" / "35 MB": GiB with one decimal, MiB below 1 GiB.
std::string formatBytes(uint64_t bytes);
// Chip part numbers; the touch name is nullptr for a board without touch.
const char* displayControllerName(BoardConfig::DisplayController c);
const char* touchControllerName(BoardConfig::TouchController c);
}  // namespace about_info

// Read-only device information: detected hardware (device profile, display
// controller and panel, touch, frontlight, RTC, IMU), firmware version, MAC address, EEGO UID, and the SD card's
// size, used and free space. Rows are informational; activating one does nothing.
class AboutActivity final : public UiListActivity {
 public:
  explicit AboutActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  // The Picco adds a panel row and the EEGO A4 a UID row.
  static constexpr int ITEM_COUNT = 14 + FREEINK_DEVICE_PICCO + FREEINK_DEVICE_EEGO_A4;

  void onEnter() override;

 private:
  int listCount() const override { return ITEM_COUNT; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int) override {}
  const char* headerTitle() const override;

  std::string rowValues_[ITEM_COUNT];
  freeink::ui::ListItem rowItems_[ITEM_COUNT]{};
};
