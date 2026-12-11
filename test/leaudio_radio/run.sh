#!/bin/sh
# Host tests of the earbud link's pure parts (src/leaudio), taken unchanged from radio-buildB commit 5f0bc71
# (hosttest/buildB_test.cpp, hosttest/lea_test.cpp; only the include paths differ). They run against the reader's
# copies of cis_pure.h and lea_decode.cpp, so a change to those that alters behaviour fails here:
#   lea_test    - LE Audio GATT decoders, Config Codec / QoS builders (E4)
#   buildB_test - CSA#2 against the Core spec sample data, LL_CIS_* layouts, access-address rules, CIG timing, Flush
#                 Timeout 6 scheduling against the spec receiver model, the two-CIS CIG plan, ASCS Enable / VCS payloads,
#                 CSIS sih against the spec sample data, AES-128, LE-CCM against Core Vol 6 Part C 1.2 packets 1-4 and the
#                 CIS IV derivation (the encrypted CIS); CrossFade 4d: a CIS joining next to the playing one (cis_join_d_range)
#   oct_test    - reader c.9.4: LC3 octets per frame 100 / 120 / 155 (timing, EM layout); 100 must equal c.9.3
#   test/leaudio_radio/run.sh       (plain g++ / clang++, no PlatformIO; BUILD_DIR keeps the binaries elsewhere)
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/leaudio_radio_host}"
mkdir -p "$BUILD"
CXX=${CXX:-c++}
$CXX -std=c++17 -DCROSSFADE_AUDIO=1 -DCROSSFADE_AUDIO_LE=1 -Wall -Wextra -Werror -O1 -o "$BUILD/lea_test" "$HERE/lea_test.cpp" "$HERE/../../src/leaudio/lea_decode.cpp"
"$BUILD/lea_test"
$CXX -std=c++17 -DCROSSFADE_AUDIO=1 -DCROSSFADE_AUDIO_LE=1 -Wall -Wextra -Werror -O1 -o "$BUILD/buildB_test" "$HERE/buildB_test.cpp"
"$BUILD/buildB_test"
# Reader (c.9.4): the GATT cache container
$CXX -std=c++17 -DCROSSFADE_AUDIO=1 -DCROSSFADE_AUDIO_LE=1 -Wall -Wextra -Werror -O1 -o "$BUILD/gatt_cache_test" "$HERE/gatt_cache_test.cpp"
"$BUILD/gatt_cache_test"
# Reader c.9.4: LEA OCT 100 / 120 / 155 - CIG timing and EM layout per frame size (oct_test.cpp, the reader's own)
$CXX -std=c++17 -DCROSSFADE_AUDIO=1 -DCROSSFADE_AUDIO_LE=1 -Wall -Wextra -Werror -O1 -o "$BUILD/oct_test" "$HERE/oct_test.cpp"
"$BUILD/oct_test"
# Reader c.9.6 (L6): the LE Audio device list and the PACS-driven configuration
$CXX -std=c++17 -DCROSSFADE_AUDIO=1 -DCROSSFADE_AUDIO_LE=1 -Wall -Wextra -Werror -O1 -o "$BUILD/select_test" "$HERE/select_test.cpp" "$HERE/../../src/leaudio/lea_decode.cpp"
"$BUILD/select_test"
# CrossFade 4c: when a lost earbud is looked for again, and when that stops (reconnect_pure.h); 4d: either slot missing, the rank a rejoining slot asks for, the fallback's rate limit
$CXX -std=c++17 -Wall -Wextra -Werror -O1 -o "$BUILD/reconnect_test" "$HERE/reconnect_test.cpp"
"$BUILD/reconnect_test"
# 6f: the earbuds connected when an audio player opens (open_connect_pure.h): when it starts, a play joining it instead
# of starting a second connect (the search window, no second search), and the radio going off again
$CXX -std=c++17 -Wall -Wextra -Werror -O1 -o "$BUILD/open_connect_test" "$HERE/open_connect_test.cpp"
"$BUILD/open_connect_test"
# Build 6: what a Creative Zen Air Plus is sent, pinned. The firmware's own ascs.cpp, vcs.cpp and setup.cpp against a scripted
# server with that earbud's recorded answers (zen_fixture.h, stand-in headers in shim/); every ATT read and write in
# order, compared with the sequence recorded before the code was generalised (zen_expected.h) and the hardware log.
$CXX -std=c++17 -DCROSSFADE_AUDIO=1 -DCROSSFADE_AUDIO_LE=1 -Wall -Wextra -O1 -I"$HERE/shim" -o "$BUILD/zen_sequence_test" "$HERE/zen_sequence_test.cpp" "$HERE/../../src/leaudio/ascs.cpp" "$HERE/../../src/leaudio/vcs.cpp" "$HERE/../../src/leaudio/setup.cpp" "$HERE/../../src/leaudio/lea_decode.cpp"
"$BUILD/zen_sequence_test"
# Build 6: which advertiser a search connects to (lea_rank.h), with the Zen Air Plus's adverts as received
$CXX -std=c++17 -DCROSSFADE_AUDIO=1 -DCROSSFADE_AUDIO_LE=1 -Wall -Wextra -Werror -O1 -o "$BUILD/rank_test" "$HERE/rank_test.cpp" "$HERE/../../src/leaudio/lea_decode.cpp"
"$BUILD/rank_test"
# Build 6: decisions from what a device reports (side from its Sink Audio Locations, software volume, the encrypted
# SIRK against CSIS 1.0.1 A.2, a set member's partner, pairing failures, several remembered devices, the list)
$CXX -std=c++17 -DCROSSFADE_AUDIO=1 -DCROSSFADE_AUDIO_LE=1 -Wall -Wextra -Werror -O1 -o "$BUILD/capabilities_test" "$HERE/capabilities_test.cpp" "$HERE/../../src/leaudio/lea_decode.cpp"
"$BUILD/capabilities_test"
# ... and the same at the GATT level for made-up devices (no Volume Control Service, headphones, no 48 kHz)
$CXX -std=c++17 -DCROSSFADE_AUDIO=1 -DCROSSFADE_AUDIO_LE=1 -Wall -Wextra -O1 -I"$HERE/shim" -o "$BUILD/device_sequence_test" "$HERE/device_sequence_test.cpp" "$HERE/../../src/leaudio/ascs.cpp" "$HERE/../../src/leaudio/vcs.cpp" "$HERE/../../src/leaudio/setup.cpp" "$HERE/../../src/leaudio/lea_decode.cpp"
"$BUILD/device_sequence_test"
# 6h: the link-quality line for /audio-link.txt (link_log_pure.h): what is added up, its wording, the file's rotation
$CXX -std=c++17 -Wall -Wextra -Werror -O1 -o "$BUILD/link_log_test" "$HERE/link_log_test.cpp"
"$BUILD/link_log_test"
