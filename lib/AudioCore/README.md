# AudioCore

Decoders, container and tag parsers, DSP and a music index for an audiobook and music player. Pure C++20 in
namespace `audio`: no Arduino, ESP-IDF or FreeRTOS includes, no exceptions, no RTTI, no iostream, no threads (only
32-bit `std::atomic`), no `long double`. The one exception is `AacCodecEspressif.cpp`, which is compiled only for
the device (see "AAC decoder"). It builds with `clang++` on the host and with the Xtensa gcc for the
ESP32-S3 (`-fno-exceptions -fno-rtti`, checked with the toolchain from the PlatformIO packages: no warnings with
`-Wall -Wextra`).

Include `<AudioCore.h>` (umbrella). `StdioFile.h` (stdio-backed `AudioFile` and `ByteSink`) is for tests and the
simulator only and is not part of the umbrella header.

## Public API

| Header | Contents |
| --- | --- |
| `Alloc.h` | `setAllocator`, `allocate`, `release` (default malloc/free; the device points it at PSRAM), `allocTotals`, `HookArray`, `HeapObj` |
| `AudioFile.h` | `AudioFile` byte source interface |
| `TrackInfo.h` | `Format`, `formatFromPath`, `CoverType`, `Chapter`, `TrackInfo`, `readTrackInfo` |
| `Decoder.h` | `Decoder`, `makeDecoder`, `destroyDecoder`, `formatSupported`, `decoderName`, the AAC build switches |
| `Dsp.h` | `TimeStretch`, `Resampler`, `RingBuffer`, `Pipeline`, `chooseOutputRate` |
| `Text.h` | `naturalLess`, `naturalCompare`, `sortKey`, `Utf8Out` |
| `M3u.h` | `parseM3u` |
| `MusicIndex.h` | `ByteSink`, `IndexWriter`, `IndexReader` and the record structs |

Every large buffer (decoder state, Sonic buffers, dr_flac state, index tables) goes through
`allocate()`/`release()`; nothing big lives in globals or statics, so decoders can be created and destroyed freely.
`Decoder` objects themselves are allocated through the hook too (`makeDecoder` returns `nullptr` on failure).

Notes on behaviour:

* `RingBuffer` is default-constructible; `init(mem, capacity)` later. The full capacity is usable (free-running
  indexes modulo `2 * capacity`), lock-free with 32-bit atomics, one producer and one consumer.
* `Pipeline::pull()` returns 0 only when the source ended and everything is drained. `setSpeed` may be called at
  any time; once Sonic has been engaged it stays in the chain until the next `seekMs()` (at speed 1.0 it copies).
  `fadeIn`/`fadeOut` are linear Q15 ramps; `setSilent()` jumps; `silent()` is true at gain 0.
* Format support: MP3 (Layer III only; free-format files are skipped), AAC-LC and HE-AAC (SBR; v2 is documented by
  Espressif to decode in stereo, not yet heard on a device) in MP4/M4A/M4B, FLAC (any bit depth is shifted to 16
  bit; more than two channels are folded to stereo). Raw ADTS `.aac` files are not supported; `formatFromPath`
  returns `Unknown` for `.aac`.
* MP3 seeking: Xing TOC, else VBRI TOC, else bitrate estimate, then resync on a chain of two valid frame headers.
  The decoder backs up two frames and discards their output so the bit reservoir has settled; `positionMs()` is the
  frame-quantised target (within one frame). The LAME encoder delay and padding are parsed (`Mp3Scan`) but not
  applied: durations include them (25-50 ms on a typical encode).
* MP4: tables (`stts`, `stsc`, `stsz`, `stco`/`co64`) are never loaded; a cursor reads them through 252-byte windows,
  so a 20 hour book costs the same RAM as a 3 minute track. Seeking by time walks `stts` and `stsc` linearly (a
  handful of entries in real audiobooks). Chapters come from Nero `chpl`, else from the QuickTime text track named by
  `tref/chap`. The first `mp4a` track is decoded; video, cover and text tracks are ignored.
* The music index file format is documented at the top of `MusicIndex.h`. A path passed to `IndexWriter::addTrack`
  must contain a `/` (it is stored as a shared directory string plus the file name).

## Resource use

Measured on the host (counting allocator, decode run on a 16 KB thread stack) and from `-fstack-usage` of the
Xtensa build (`-Os`):

| Component | Heap (hook memory) | Stack |
| --- | --- | --- |
| MP3 decoder (minimp3) | 34 KB (6 KB input buffer, 4.6 KB PCM, 16 KB scratch moved off the stack, 6.7 KB decoder) | `mp3dec_decode_frame` frame is 352 bytes (it was ~16 KB upstream); whole decode chain well under 1.5 KB |
| AAC decoder (Espressif esp_audio_codec) | about 51 KB of library heap for AAC-LC at 48 kHz stereo, more with AAC-Plus (the engine logs it when a decoder opens), plus 8 KB input, 8 KB PCM, MP4 cursor ~3 KB | largest frame in the library 208 bytes; chain under 1.5 KB |
| FLAC decoder (dr_flac) | 23 KB mono 22.05 kHz, 41 KB stereo 44.1 kHz (grows with the stream's block size: ~65 KB at 4608 samples stereo) | `drflac_open` needs ~5 KB (4.6 KB frame in `drflac_open_with_metadata_private`); decoding ~0.8 KB |
| Sonic (`TimeStretch`) | 37 KB (44.1 kHz stereo, speed 2.0), 45 KB (48 kHz stereo, speed 0.5) | frames up to 128 bytes |
| `Pipeline` itself | 12 KB at 44.1 to 48 kHz stereo (decode, stretch and output blocks), more at large upsampling ratios | `Resampler::process` 144 bytes |
| `readTrackInfo` | a few KB transient (MP4 tables, ID3 tag body for tag-level unsynchronisation, capped at 96 KB) | about 2 KB deepest chain (ID3 `parseFrames` frame 864 bytes plus `handleApic`); run it on a task with at least 8 KB |
| `IndexWriter` | about 190 bytes per track: 0.93 MB for 5,000 tracks, 3.6 MB at the 20,000 cap (paged arrays, no growth copies) | `finish()` frame about 1.2 KB |
| `IndexReader` | none | about 0.8 KB (`findTrackByPath`) |

Decode task: 8 KB of stack covers every decoder in steady state. The one-time `open()` of a FLAC file needs about
5 KB; use 8 KB or more for the task that opens decoders.

Flash (Xtensa `-Os`, code plus read-only tables): dr_flac 55 KB, minimp3 17 KB, Sonic 5 KB, our code 39 KB, and
about 120 KB for the AAC decoder library (84 KB code, 36 KB tables).

`CROSSFADE_AAC=0` (default 1, see `Decoder.h`) leaves AAC decoding out: `aac_switch.py` then fetches nothing,
`AacDecoder.cpp` and `AacCodecEspressif.cpp` compile to nothing, `formatSupported(Format::Mp4Aac)` is false and
`makeDecoder()` returns `nullptr` for it. MP4 tags can still be read (`Mp4.cpp` is not decoder code).

## AAC decoder

`AacDecoder.cpp` reads the MP4 container (`Mp4.cpp`), walks the sample tables, seeks, and hands one raw AAC access
unit at a time to an `AacCodec` (`AacCodec.h`). With `CROSSFADE_AAC=1` (the default) the codec is
`AacCodecEspressif.cpp` on top of Espressif's prebuilt `libesp_audio_codec.a`: not in the repository (fetched at
build time), Espressif Modified MIT licence (Espressif chips only, binary; the AAC decoder inside is AOSP code,
Apache-2.0), ESP32-S3 device builds only, AAC-LC, HE-AAC v1 and v2 (as documented by Espressif). The `AacCodec`
interface is kept so that the host tests can put a stand-in behind the container code (see "Tests").

The Espressif codec:

* Component: `esp_audio_codec` 2.6.2 from https://github.com/espressif/esp-adf-libs (directory `esp_audio_codec`,
  commit `f9110cbb471b4017b0faf9bd48fcac84c61ecb6d`), taken as the release archive of the ESP Component Registry.
  `aac_switch.py` downloads it once into `.pio/crossfade_deps`, checks the archive's SHA-256, unpacks the headers,
  the licence and `lib/esp32s3/libesp_audio_codec.a` only, checks that library's SHA-256 on every build, and adds
  the include and library paths. Nothing from the archive is executed. The first build needs the network.
* API: the plain AAC decoder only, `esp_aac_dec_open`, `esp_aac_dec_decode`, `esp_aac_dec_reset` (after a seek) and
  `esp_aac_dec_close` from `decoder/impl/esp_aac_dec.h`, with `no_adts_header` set and the core sample rate and
  channel count from the file's AudioSpecificConfig. The decoder registry (`esp_audio_dec_*`), the "simple decoder"
  and Espressif's own M4A parser are not used: the container parsing stays ours, so tags, chapters, `co64` and
  moov-after-mdat files are handled by our own code. Core sample rates outside the 12 standard ones
  (96000 to 8000 Hz) are refused by the library; such a file does not open.
* AAC-Plus (SBR and parametric stereo) is on. `-DCROSSFADE_AAC_PLUS=0` switches it off: HE-AAC files then play
  their AAC-LC core only (half the bandwidth; v2 in mono), with less memory and time.
* Memory: the library's AAC objects have no `.data` or `.bss`. All of its heap use goes through
  `media_lib_module_malloc`, `media_lib_module_calloc` and `media_lib_free`, weak functions in the library that
  `AacCodecEspressif.cpp` replaces with ones on `allocate()`/`release()`, so the decoder state is in hook memory
  (PSRAM on the device). Espressif gives 51 KB of heap for AAC-LC at 48 kHz stereo and more for
  AAC-Plus; the engine logs what a decoder asked for when it opens (`decoder open (...)`). Four assembly routines
  of the SBR filter bank are placed in IRAM by the library (1.8 KB of internal RAM, always, whether or not a
  file is playing).
* Stack: the largest frame among the AAC decoder's functions is 208 bytes (read from the library's disassembly);
  no large locals. The 8 KB guidance below holds.
* Flash: about 120 KB of code and tables for the AAC decoder (84 KB code, 36 KB tables).
* Not verified off the device: the library is Xtensa code and does not run on the host. The host tests cover the
  container and seek code through a stand-in codec (see "Tests").

## Vendored components

Each component's licence text sits next to its code. Local changes are marked `CrossInk:` in the source. The
Espressif AAC library is not vendored (see "AAC decoder"); its licence text is in
`licenses/Espressif-Modified-MIT.txt`.

### minimp3

* Upstream: https://github.com/lieff/minimp3
* Version: commit `142823796ab8efa55e1bf11406028f3be77ecceb` (2026-11-18), file `minimp3.h` only
* Licence: CC0 1.0 Universal (`src/vendor/minimp3/LICENSE`)
* Build: `MINIMP3_ONLY_MP3`, `MINIMP3_NO_SIMD`, 16-bit output (`Mp3Decoder.cpp`, `library.json`)
* Local changes: `mp3dec_t` gets a `scratch_mem` pointer and `mp3dec_scratch_size()` is added; `mp3dec_decode_frame`
  uses that heap block instead of a local `mp3dec_scratch_t` (~16 KB on the stack upstream). The decoder object
  allocates it and stores it after `mp3dec_init()`; the internal `memset` of the decoder state keeps the pointer.

### dr_flac

* Upstream: https://github.com/mackron/dr_libs, file `dr_flac.h`, commit `7f032b984ae5dd3ab8a58721375aca9200f91965`
  (2026-11-19), header version string "v0.13.5 - TBD"
* Licence: public domain (Unlicense) or MIT-0, at your choice (`src/vendor/dr_flac/LICENSE`; also at the end of
  `dr_flac.h`)
* Build: `DR_FLAC_NO_STDIO`, `DR_FLAC_NO_OGG`, `DR_FLAC_NO_SIMD`, `DR_FLAC_NO_WCHAR` (`FlacDecoder.cpp`); CRC checks
  stay on because binary-search seeking needs them. Memory goes through `drflac_allocation_callbacks` on the audio
  allocator.
* Local changes: none (configured by macros and callbacks only).

### Sonic

* Upstream: https://github.com/waywardgeek/sonic, files `sonic.c` and `sonic.h`, commit
  `b93885dcb70aae50c6f76b0fe4e0868f029a077e` (2026-03-14)
* Licence: Apache License 2.0 (`src/vendor/sonic/LICENSE`)
* Local changes: the `calloc`/`realloc`/`free` wrappers in `sonic.c` call `audioCoreAlloc`/`audioCoreFree`
  (`Alloc.cpp`) so Sonic's buffers live in the hook memory. The int16 API is used.

## Tests

`test/audio_core/` holds googletest-style tests (`TEST`, `EXPECT_*`, `ASSERT_*`). `run_host_tests.sh` builds the
library and the tests with `clang++ -std=gnu++2a -O1 -Wall -Wextra -fsanitize=address,undefined` against a
googletest stand-in header (`GTEST_SHIM_DIR`) and runs them; `CMakeLists.txt` builds the same sources against real
googletest. Vendored sources are compiled with ASan only and warnings off. The script also builds `src/audio` for the host and
runs its tests from `test/audio_engine`. The host build defines `CROSSFADE_AAC_HOST_TEST=1`: `AacCodecEspressif.cpp`
compiles to nothing and `test/audio_core/AacCodecDouble.cpp` supplies an `AacCodec` that ignores the AAC bytes and gives
a fixed pattern (1024 frames per unit, 2048 at twice the rate when a test asks for SBR). The container, sample cursor,
seek, position and engine timing tests run for real; nothing about decoded AAC audio is tested on the host.

Fixtures (`test/audio_core/fixtures`, all under 25 KB) are regenerated by `fixtures/make_fixtures.sh` (macOS:
`afconvert`, `sips`, and a Python venv with the `lameenc` wheel). Every audio fixture carries a 300 to 3300 Hz chirp,
so MP3 and FLAC seeking tests can tell from the decoded audio where they landed (the AAC fixtures are only read
through the stand-in codec).
