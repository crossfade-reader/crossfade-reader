#pragma once

// 6n: ask before starting Wi-Fi. The earbud link is shut down, and waited for, before anything of Wi-Fi is touched,
// then the internal memory is checked. Until 6m this was done from inside Wi-Fi's own set-up (the esp_wifi_init
// wrap in leaudio/manager.cpp), which comes after the network layer's start: with a few KB free (earbuds in use or
// being looked for) that earlier part crashed (6l) or hung (6m) before the link was ever let go.
//
// 6o: what plays is paused first and its place remembered, and it plays on when the screen that asked is left
// (NetSession.h, "Wi-Fi pages"). Too little memory: a screen that said which Wi-Fi page it is (net::wifiPage())
// restarts straight into itself, and this does not return.
//
// False: too little memory even with the link down, and no restart was made; Wi-Fi must not be started
// (leaudio::wifiRefusedForMemory() is then true and the Wi-Fi page offers a restart). Wi-Fi already on: true,
// nothing is done. Main task.

#include "audio/AudioConfig.h"

namespace net {

#if CROSSFADE_AUDIO
bool wifiMayStart();  // NetSession.cpp
#else
inline bool wifiMayStart() { return true; }
#endif

}  // namespace net
