#pragma once

// Whether this build routes the indexing path's memory to PSRAM first (5i): lib/Memory/PsramAlloc.h,
// src/PsramNew.cpp and lib/XmlParserUtils/XmlParserCreate.h all read CROSSFADE_PSRAM_INDEXING from here. It is on for
// a reader (ESP_PLATFORM) whose env gives BOARD_HAS_PSRAM, which every reader does, and off for the simulator and the
// host tests. Both facts come from the compiler's command line -- ESP_PLATFORM from the framework, BOARD_HAS_PSRAM
// from the env or its board -- so every file of a build gets the same answer, whatever it included first.
//
// Do not decide it from a macro a header can set: until 1.0.2 it read FREEINK_DEVICE_PICCO, which BoardConfig.h sets
// to 0 on the other readers, so there files that included BoardConfig.h first were routed while src/PsramNew.cpp was
// not (operator new never replaced, every psram::Scope inert, the heap checks reading PSRAM all the same). And do not
// set it anywhere else: a file that does stops below. test/test_psram_switch.py keeps headers, libraries and envs
// from setting the two facts; test/reader_memory/run_host_tests.sh builds the routed side on the host.
#if defined(CROSSFADE_PSRAM_INDEXING)
#error "CROSSFADE_PSRAM_INDEXING is decided in lib/Memory/PsramSwitch.h only"
#endif

#if defined(ESP_PLATFORM) && defined(BOARD_HAS_PSRAM)
#define CROSSFADE_PSRAM_INDEXING 1
#else
#define CROSSFADE_PSRAM_INDEXING 0
#endif
