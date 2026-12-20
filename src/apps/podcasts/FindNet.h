#pragma once

#include <cstddef>
#include <cstdint>

#include "crossfade/ui/CfFocus.h"

// Podcasts' Find (7a-14): its requests. On the device they go out on the radio's Wi-Fi and network code
// (radio/RadioDevice.h, fetchUrl()): Wi-Fi joined beside the earbud link and kept for a few minutes after the last
// use, the network taken from the radio's reader task under a lease, so a station that plays keeps its buffered
// sound meanwhile and one secure connection is open at a time. The simulator answers from files on its card (a
// stand-in, no network). A build without the radio has no way out: available() is false and Podcasts shows no Find.
//
// Main task. A request waits (1 to 4 s beside the earbuds, longer while Wi-Fi joins); meanwhile the buttons and the
// screen are read here as the main loop would read them. Back, a tap on something the screen acts on, or a page turn
// ends the request at once; takeInput() hands that input to the screen afterwards. The side buttons stay the volume
// (8a: on a reader with keys alone they are the screen's Up and Down: InputHooks::keys).
namespace apps::podcasts::findnet {

// Busy (7a-19): a station that plays had too little sound in hand to lend the network (radio/RadioHandoff.h
// borrowPlan()): nothing was asked; the screen keeps its loading state and asks again a moment later.
enum class Status : uint8_t { Ok, NoWifi, Failed, Cut, Busy };

bool available();
// Wi-Fi is joined now (covers are fetched only then: they never start a join).
bool online();
// A radio station plays or is wanted: its stream has the network, and covers wait.
bool radioBusy();
// 7a-19: a request may borrow the network from the station now (none plays, or its sound in hand covers a borrow:
// radio/RadioDevice.h borrowOk()). Covers are asked for only then, a station playing or not.
bool mayBorrow();
// 7a-20: a Find screen shows (every pass): Wi-Fi stays on for it (radio/RadioDevice.h findShown()).
void shown();
// 7a-19: the last request (get(), saveJpeg()) failed for the connection (no answer, out of time, the network busy, too
// little memory for a secure one), not for what came: worth asking again once the network is back.
bool lastFailTransient();

// What the screen says about input that comes while a request waits.
struct InputHooks {
  void* ctx = nullptr;
  bool (*acts)(void* ctx, int x, int y) = nullptr;  // a tap there does something
  bool (*turns)(void* ctx, int dir) = nullptr;      // a page turn (dir +1 next, -1 back) does something
  // 8a, a reader without a touchscreen (cf::ui::focusShown()): Up, Down, Left, Right (on the press) or Confirm (on the
  // release), as the screen's keys take them. True: the screen takes it now; the request ends and the key is handed
  // over (InputKind::Key). The side buttons are not the volume there. Null: Left/Right are page turns (turns), the
  // rest wait for the screen.
  bool (*keys)(void* ctx, cf::ui::FocusKey::Kind key) = nullptr;
};
enum class InputKind : uint8_t { None, Back, Tap, Turn, Key };
struct Input {
  InputKind kind = InputKind::None;
  int x = 0;
  int y = 0;
  int dir = 0;
  cf::ui::FocusKey::Kind key = cf::ui::FocusKey::Kind::None;  // Key
};

// GET url: the answer's first cap bytes in body (valid until the next request). enough(ctx, body, n): true when the
// caller has what it wants (the rest is not read).
Status get(const char* url, size_t cap, uint32_t limitMs, bool (*enough)(void*, const char*, size_t), void* ctx,
           const InputHooks& hooks, const char*& body, size_t& length);
// A picture (a JPEG of at most 150 KB) saved at path (through path.tmp).
Status saveJpeg(const char* url, const char* path, const InputHooks& hooks);
// The input that ended the last request (kind None when none did). Once.
Input takeInput();

// 7a-16, the Library's Find (crossfade/library/CfFindBooks.cpp): the same reading of the input for a request made
// through radio::card (fetch(), download()) instead of get(). watch(hooks) before it; ended() as its cancel callback
// (true once Back, a tap that acts or a page turn came: the request ends); unwatch() after it. takeInput() then gives
// that input. Builds without the radio's network code: ended() is always false.
void watch(const InputHooks& hooks);
bool ended();
void unwatch();

}  // namespace apps::podcasts::findnet
