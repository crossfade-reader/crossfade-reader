#pragma once

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <HalStorage.h>
#include <TransitStations.h>
#include <TransitSystems.h>

#include <cstdint>

#include "CosmosModel.h"
#include "TransitSetupPlan.h"
#include "activities/Activity.h"
#include "components/OptionPopup.h"
#include "crossfade/ui/CfUi.h"

namespace cf::cosmos {

// Home widgets > Transit: the two stops, and for each the way to choose it: a system (those near the weather
// place first, then by region), a station (searched in the system's station list on the SD card, /transit/
// <key>.stn, as it is typed on the keyboard under the field; the nearest ones before anything is typed), one of
// the station's lines (skipped when it has one) and one of the line's directions. The stop is saved as soon as the
// direction is chosen. A system whose list is not on the card says so. Everything the screens list is kept in one
// block in PSRAM; the station list is read a line at a time and never held.
class TransitSetupActivity final : public Activity {
 public:
  TransitSetupActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const char* backLabel);
  ~TransitSetupActivity() override;
  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum class Screen : uint8_t { Slots, Systems, Stations, Lines, Directions, Credits };
  enum class List : uint8_t { None, Missing, Unreadable, Ready };
  enum Hit : int16_t {
    HitSlot = 1,
    HitCredits,
    HitSystem,
    HitFooter,
    HitField,
    HitClear,
    HitStation,
    HitLine,
    HitDirection,
    HitKey,  // 8a, keys alone: a key of the search keyboard (value: its place in layoutKeys())
  };
  struct Work;

  void onTap(const ui::Hit& hit);
  void back();
  void turnPage(int by);
  void openSystems(int slot);
  void openSystem(const ::cosmos::transit::SystemInfo& info);
  void findStations();
  void openStation(int row);
  void openLine(int line);
  void choose(int direction);
  void closeList();
  ::cosmos::transit::ByteSource source();
  bool keyTap(int x, int y);
  void type(char c);

  int rowHeight() const;
  int tallRowHeight() const;
  int rowsPerPage(int top, int rowH) const;
  int pageCount() const;
  int keyboardTop() const;
  int drawHeader(const char* back, const char* title, const char* sub = nullptr, const char* mark = nullptr);
  void drawSlots();
  void drawSystems();
  void drawStations();
  void drawLines();
  void drawDirections();
  void drawCredits();
  void drawKeyboard();
  int drawMarks(const char* marks, int right, int y, int h, int maxW);
  void footer(int pages, const char* more);

  ui::HitTable hits_;
  // The keys (8a): their pass, the footer they pass over, and the screen the ring was last drawn on (render task).
  // The search keyboard's keys are targets too: the ring goes among them as among the rows (keyRing() on a key).
  bool keys();
  void ring();
  static bool skipTarget(const ui::Hit& hit, const void* ctx);
  ui::PageFocus focus_{skipTarget};
  OptionPopup popup_;
  const char* backLabel_;
  Work* w_ = nullptr;  // PSRAM
  HalFile file_;       // the station list being searched
  Screen screen_ = Screen::Slots;
  Screen ringScreen_ = Screen::Slots;
  int page_ = 0;
  int8_t pendingSlot_ = -1;  // a slot whose pop-up said "Change": opened on the next loop
  int listTop_ = 0;          // where the last drawn list starts (set by render, read by the pager)
};

}  // namespace cf::cosmos

#endif  // CROSSFADE_AUDIO
