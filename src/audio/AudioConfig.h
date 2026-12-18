#pragma once

// CrossFade audio: the audio apps, the shared player and the audio outputs.
// The whole feature is behind one build flag, CROSSFADE_AUDIO (platformio.ini,
// [crossfade_audio]). It needs an ESP32-S3 with PSRAM; the apps are offered at
// run time only on boards with a touchscreen (audio::deviceSupported()).
//
// The host tests (test/audio_core/run_host_tests.sh) build src/audio with
// -DCROSSFADE_AUDIO=1 -DSIMULATOR: decoding runs for real, the earphones are a
// stand-in that consumes samples in real time.
#ifndef CROSSFADE_AUDIO
#define CROSSFADE_AUDIO 0
#endif

// The real USB host + USB Audio Class output (device builds only).
#if CROSSFADE_AUDIO && !defined(SIMULATOR)
#define CROSSFADE_AUDIO_USB 1
#else
#define CROSSFADE_AUDIO_USB 0
#endif

// Wired USB-C earphones as an output. 1 by default; a board whose port cannot power and talk to earphones (the
// X4 Pro has a pogo connector only) builds with -DCROSSFADE_AUDIO_WIRED=0: the earbuds are then the only output,
// the USB host is never started and the settings show no choice.
#ifndef CROSSFADE_AUDIO_WIRED
#define CROSSFADE_AUDIO_WIRED 1
#endif

// The second output route, Bluetooth LE Audio (platformio.ini [crossfade_audio]
// le = 1; scripts/crossfade_audio_le.py defines it for the envs that pass it on).
// With 1: AudioOutputLe.cpp, LeAudioStream, LeLc3 and the earbud link in
// src/leaudio. With 0 the route still exists in audio::Output
// (OutputRoute::LeAudio) and AudioOutputNoLe.cpp answers for it.
#ifndef CROSSFADE_AUDIO_LE
#define CROSSFADE_AUDIO_LE 0
#endif

// CF_DEV_TOOLS: the radio's feature set as it was built and tested in the development envs (1.0.1: the owner's
// decision, "we're releasing the radio feature", so the release envs of the audio readers build it too): the
// internet radio and its network code (radio/RadioTypes.h CF_RADIO: Find, background and fast downloads, page updates
// beside audio, Podcasts' update), and Wi-Fi beside the earbud link with its sharing tables (src/leaudio). 0 when
// unset (x4c, the readers without audio).
#ifndef CF_DEV_TOOLS
#define CF_DEV_TOOLS 0
#endif

// CF_TEST_TOOLS: what a user must not see or reach, outside src/leaudio: 1 with CF_DEV_TOOLS unless set (the
// development envs), 0 in the release envs. It gates:
//   - Audio Check (src/apps/audiocheck): its entry in the app registry and its row in Settings > Audio (both the
//     CrossFade page and the older list page);
//   - Test sound in Settings > Audio (both pages; 6q, owner: not in the production build);
//   - the USB serial test commands (main.cpp): CMD:GREY, CMD:FADE, CMD:WIPE, CMD:MEMMAP, CMD:EPDWIN, CMD:KBD,
//     CMD:UPDATE, CMD:TXPWR, CMD:WIFITEST, CMD:RADIO and the earbud link's console "LEA <command>";
//   - the memory census prints (util/MemCensus.h), the 6t Wi-Fi test (network/WifiEarbudTest.cpp,
//     net::joinForTest()).
// The code stays in the tree either way. Not gated: the audio log on the SD card, the earbud link's own log
// lines and CrossPoint's own CMD:SCREENSHOT.
#ifndef CF_TEST_TOOLS
#define CF_TEST_TOOLS CF_DEV_TOOLS
#endif

#if CROSSFADE_AUDIO && !CROSSFADE_AUDIO_WIRED && !CROSSFADE_AUDIO_LE
#error "CROSSFADE_AUDIO needs an output: wired (CROSSFADE_AUDIO_WIRED) or earbuds (CROSSFADE_AUDIO_LE)"
#endif
