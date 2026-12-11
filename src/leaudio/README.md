# src/leaudio — the Bluetooth LE Audio link

Built only with `CROSSFADE_AUDIO_LE` (platformio.ini `[crossfade_audio]`, `le = 1`; `[env:picco]` with its release
envs and `[env:x4pro]` pass it on). Every file here compiles to nothing without it. The audio engine reaches the
link through `audio::LeLink` (`src/audio/LeAudioLink.h`); `LeAudioRadio.h` has the few calls from the rest of the
firmware (the main loop, Settings, sleep, Wi-Fi, the `LEA` serial console).

## What has run on hardware, and what has not

**Run on hardware:** one reader (BOOX Picco, ESP32-S3) with one earbud model (Creative Zen Air Plus, a coordinated
set of two). In the hardware runs so far (logs 4a to 5l) both earbuds were found, paired, reconnected and played
over encrypted CISes at 48 kHz / 10 ms LC3, 155 octets per frame.

**Built and host-tested, never run on any hardware (build 6):** everything in "Any LE Audio device" below — the
device list on the screen, several remembered devices, Forget for one device, devices without a Volume Control
Service, left / right from Sink Audio Locations, the encrypted SIRK, headphones, the refusals with their on-screen
words, the bond store's choice of which bond to give up, `LEA SCAN ALL` / `LEA CONNECT`. No device other than the
Zen Air Plus has ever been connected by this code. Nothing here should be read as "works with other earbuds": it
is what the code is written to do, checked against made-up devices on a host computer.

**Builds, never run:** the X4 Pro env.

## Fixed requirements

- **ESP32-S3 only.** The link adds the isochronous (CIS) link layer in application code on the S3's Bluetooth
  controller, through that controller's own function tables, ROM routines and exchange memory. The original ESP32
  and the ESP32-S31 are different chips and are not supported for LE Audio; nor is the ESP32-C3. Another chip
  means deriving the hooks again.
- **The pinned Bluetooth controller library** (pioarduino 55.03.311, `libbtdm_app.a` SHA-256 `513488f0…`,
  Arduino-ESP32 3.3.11). `scripts/check_le_audio_platform.py` checks it at build time; the radio refuses to start
  on any other, or if the controller version, two ROM routines, the exchange-memory map or the scratch area are
  not as expected.
- **PSRAM.** The scan tables, GATT tables, text buffers and the NimBLE host live there.
- **LC3 at 48 kHz in 10 ms frames**, 100 / 120 / 155 octets per frame, unframed, one frame per SDU, 2M PHY. The
  encoder and the CIS timing do nothing else. A device whose PAC records do not offer that is refused.
- **Just Works pairing** (no passkey: the reader cannot show or take one), LE Secure Connections, bonding.
- **Direct LE pairing.** The device must advertise as an LE Audio sink (ASCS / CAS / PACS in its adverts) and
  accept pairing over LE. Earbuds that have to be paired over Bluetooth Classic first, or that show LE Audio only
  to a phone already bonded that way, cannot work: the chip has no Classic radio. (`LEA SCAN ALL` and `LEA CONNECT`
  show what such a device advertises and has over GATT.)
- **Two devices at most** (two members of one coordinated set), one CIS each in one CIG. Sets larger than two play
  on two members.
- **4 bonds** in NimBLE's store, shared with the Bluetooth page turner.

## Any LE Audio device (build 6)

Until build 6 the link looked for the Zen Air Plus by its maker's address block and a stored key, and a second,
"generic" path could be reached only from the serial console. Now there is one path, and what it does comes from
what the device reports.

- **The list.** Settings › Audio shows the chosen device; "LE Audio devices" lists the remembered ones and those
  heard nearby (connectable advertisers with ASCS / CAS / PACS, two set members with one name as one entry), each
  by the name it advertises. A tap chooses one: paired if new, connected, remembered. `LEA DEVICES` and
  `LEA CHOOSE n` are the same list. With nothing chosen, Connect and a play connect nothing (`no device chosen`).
- **Several remembered devices** (4; NVS `lea_buds/known`, `lea_known.h`). Each keeps its addresses, its set's
  SIRK and its bonds. **Forget** takes the chosen device only: its bonds (found by its addresses), its entry. What
  an earlier build stored becomes the first entry by itself. When the bond store is full and a new device pairs,
  the bond given up is never the chosen device's or a page turner remote's: first one no remembered device owns,
  then the remembered device chosen longest ago (before build 6: the oldest, whoever's).
- **Codec setting from the PAC records** (`lea_select.h choose_config`): 48 kHz, 10 ms and the frame size must be
  offered. If not, nothing is written to the device and the card says "Not supported: needs 48 kHz" (or 10 ms
  frames, no LC3, frame size); the log has the full reason (`[ASCS-L] CFG: refused - …`, `[LEA] NOT SUPPORTED`).
  155 octets refused falls back to 100 for the session, as before.
- **QoS from the ASE's Codec Configured state**: retransmissions, maximum transport latency, presentation delay
  (40 ms if in range). Fixed: unframed, 10 ms SDU interval, 2M PHY. A device that requires framing is warned
  about in the log and will reject.
- **Volume.** With a Volume Control Service: set low first, then the player's volume, as always. Without one
  (the services were read and there is none): the volume is a gain on the sound before it is encoded, starting at
  the same low value (40/255, 32 dB down), and the player's volume moves that gain (`vcs.cpp vol_set`,
  `lea_caps.h soft_gain_q15`). A service that is there but does not answer is still a failure: nothing plays.
- **Left and right** from each device's Sink Audio Locations; the CSIS rank stands in only when they name no side.
- **Coordinated sets.** A plain-text SIRK is used as read; an encrypted one is decrypted with the link's key (CSIS
  1.0.1 4.6, `lea_csis.h`). The partner is found by its RSI; with no usable SIRK, by the same advertised name with
  LE Audio data; with neither it cannot be identified, the member plays alone, and the log says which
  (`lea_caps.h partner_text`). No key is ever logged (the SIRK was, before build 6).
- **Pairing.** A device that asks for a passkey, or wants more than Just Works, ends the attempt at once with
  "Not supported: needs a passkey" on the card; one not in pairing mode says "Not in pairing mode".
- **The first-contact log** ends with one line: `[PROBE] VERDICT: will play as …` / `refused: …`.

### Headphones (one device, two channels): mono, and what is missing

A device with a left and a right Sink Audio Location gets **one mono stream** (the mix of both channels),
configured without an Audio_Channel_Allocation so that it is not played into one ear only (if the device refuses
that, once more as Front Left). Whether both ears then sound is the device's doing and has not been tried.

Stereo on one connection is not built, because both ways to do it change the hand-scheduled radio code the
two-earbud path depends on, and nothing could be tried on hardware:

1. *Two Sink ASEs, two CISes on one ACL.* `cis.cpp` ties each CIS lane to its own connection slot (lane 0 = slot
   0's ACL, lane 1 = slot 1's): the LL_CIS_REQ / LL_CIS_IND exchange, the encryption keys taken from the ACL, the
   layout check against the ACL's anchor, and lane loss all index by slot. It needs a lane-to-link mapping, a
   second CIS procedure on the same link, and `ascs.cpp` configuring a second ASE (it uses the first).
2. *One ASE with two channels, one CIS.* An SDU of two frames: 2 × 100 octets + MIC fits one PDU, 2 × 155 does
   not. `cis_pure.h`'s sub-event timing and exchange-memory layout exist for 100 / 120 / 155 octets only, the frame
   rings hold 155, and the encoder hands over one frame per lane.

## The quirks table

`lea_quirks.h` holds what the link does for one product only, keyed by something the device reports before it is
connected (the company block of its public address, or the start of its name). One entry, the Zen Air Plus
(address block 00:02:3c; it has no Device Information service, so no PnP ID to key on), with exactly what the
code did for it before build 6:

| Entry field | Zen Air Plus | Every other device |
|---|---|---|
| search rank from its address block (with LE Audio data, or directed) | yes | by stored address, RSI, or name |
| SIRK before any member was read | none (6f: no SIRK is built in; it is read after pairing and stored) | none |
| vendor identity for `LEA GO VENDOR` (name `EF1100`, vendor UUID) | yes | none |
| first member connected (CIS 1) | rank 1, then the other alone | whichever answers |
| partner looked for although no rank was read | yes | only a set member's |
| connection through legacy advertising left unpaired | yes (its vendor identity) | paired |
| 48 kHz asked for although no PAC record offers it | yes (as before build 6) | refused |
| name on the screen before its advertised name was stored | "Zen Air Plus" | — |

`test/leaudio_radio/zen_sequence_test.cpp` pins every ATT read and write that pair is sent, in order, against
sequences recorded before the code was generalised and against the hardware log; with and without its entry the
bytes are the same. An entry is added only when a hardware log proves the need.

## Console diagnostics for a device that does not appear

- `LEA SCAN ALL [seconds]`: every advertiser heard, with a number, its name, address and address type,
  connectable or not, legacy or extended advertising, and the LE Audio services it advertises.
- `LEA CONNECT <n>`: connects that advertiser without pairing, lists its services and characteristics (no value is
  read), says whether ASCS and PACS are there, and lets it go. Nothing is remembered and no bond is made.

## Status of the link itself

Experimental. The link code played LC3 audio through both Creative Zen Air Plus earbuds over encrypted CISes on
the Picco **on another platform version** (pioarduino 55.03.37, Bluetooth controller library SHA-256 `41516c52…`).
This tree builds on pioarduino 55.03.311, whose controller library is `513488f0…`. The slots, offsets and symbols
the code uses were compared in that library and in a linked image and found unchanged, and the hardware runs since
(4a to 5l) were made with it. Build 6 has not run on a device.

## Where it comes from

A private firmware tree's `src/leaudio` (its build c.9.10.3), which took everything but `manager.cpp` and
`LeAudioRadio.h` from a radio research project's "Build B3 r5". Comments marked `Reader (c.9…)` are that tree's
changes to Build B; comments marked `CrossFade:` are this tree's. Left behind: that tree's Bluetooth keyboard host
(`kbd.cpp`, `kbd_pure.h`, `kbd.h` and the hooks for it in `cis.cpp`, `extscan.cpp`, `gatt_probe.cpp`,
`manager.cpp`), and most of its memory arrangements (malloc-to-PSRAM threshold, the flash-call and IPC wraps, the
manager's stack in PSRAM, the `MEM` console).

## Internal RAM (4b)

The first hardware run (4a) streamed with 24 to 28 KB of internal RAM free and went down to 480 bytes once. Since
4b:

- The CIS task's stack is in PSRAM (that tree's arrangement). It needs no flash-call guard: the task makes no
  flash, NVS or mapping call. The manager's stack stays in internal RAM: it reaches NVS, and this tree has no guard.
- The CIS sub-event records and LC3 frame rings (19.5 KB) are taken from internal RAM when the link starts the
  radio and given back when it is shut down (`cis_mem_alloc` / `cis_mem_free`). They must be internal: the
  controller's interrupts use them. A start that never uses the earbuds does not pay for them.
- The Music app's list of files on the card is in PSRAM (`src/audio/MusicLibrary.h`): it was 26 KB of internal RAM
  each time the app opened, and the cause of the 480 bytes.
- The LC3 encoder states go to internal RAM only if 24 KB stay free after them. The encoder task's stack is in
  PSRAM since 6f (until 6e: internal RAM under the same rule, so where it went depended on what had been allocated
  before the first earbud streamed; in the 6e run a play with nothing connected put it in internal RAM, 14.6 KB
  stayed free while streaming against 20.5 KB with Connect first, and the encode time was the same either way).
  Since 4c both are given back when the radio is off (`Output::lePlatformEncoderRelease`, about 19 KB) and made
  again when earbuds next stream.
- A stream is not started with less than 20 KB free or no 8 KB block (`streamRamOk`): the status line says "Not
  enough memory to play".
- `[MEM]` lines on serial at Radio ready, After pairing, Stream start, Stream running, Stream stopped and Radio
  off. "lowest" is the lowest since the link's previous `[MEM]` line (the heap's own count, restarted at each line).
  While the link is up, "Min Free" in the firmware's 10-second `[MEM]` line shows that same per-phase figure.

## Reconnecting (4c)

A bud whose link ends without anyone having asked for it (supervision timeout, put in the case) is looked for
again; `reconnect_pure.h` decides when, and `test/leaudio_radio/reconnect_test.cpp` runs it on a made-up clock.

- **Nothing streams** (both buds gone; until 4d also the left slot's alone, whose CIS carried the group): a search
  of up to 20 s and a full connection, first 2 s after the loss, then 5, 10, 20, 30, 30 … s after the end of the try
  before. It stops after `LEA AUTO` seconds (120 unless set) or 8 tries. If only one bud answers it takes the
  stream alone (the downmix) and the other is looked for as below.
- **One bud plays, the other is missing** (since 4d either one): with its address stored it is listened for in the background (30 ms of
  every 300 ms) and joins when heard; otherwise it is asked back 5, 10, 20, 30, 30 … s apart, 8 times at most.
  Either way for 10 minutes; a play starts the 10 minutes again.
- A drop that was asked for (Disconnect, the wired output, sleep, Wi-Fi, Forget, `LEA D`, `LEA OFF`) starts none of
  this, and ends it if it is running. A search that is under way ends at its next wait.
- The status says `reconnect` Looking or GaveUp (`audio::LeLinkStatus`); each stream the link brings up on its own
  time (a reconnect, or the earbuds a play had to wait for) moves `autoStreams`, and the player that was left
  waiting goes on (`AudioPlayer.cpp`).

## Either bud may drop (4d)

Until 4d the left slot's CIS carried the group: when that bud went, CIS 2 was terminated too and both buds were looked
for again (about 26 s of silence on hardware). Since 4d either lane can stop on its own (`cis.cpp` 5., `lane_lost` /
`lane_stop`). The CIG's clock is set once, when CIS 1 creates the group, and after that depends on no ACL: every
sub-event's time is the CIG anchor + event × 10 ms + that lane's own offset + k × Sub_Interval. A lane whose bud goes
has its waiting sub-events removed, its running one waited for and its two CS slots cleared; nothing of the other
lane changes (its times, payload numbers, keys, channel map), and the music goes on in that ear as the mono downmix.

The left slot's bud, back, joins the group the right slot's kept running the way the right one always has
(`go_left_join`, `begin_join`, `build_and_queue_ind_join`): connected, secured, its ACL to 2M and short packets,
configured, then its CIS placed before CIS 2 where neither ACL is in the way and its event ends before the CIG
synchronization point the right bud was given (`cis_join_d_range`), with CIS_Sync_Delay = CIG_Sync_Delay − its offset.
Where its new link landed decides whether there is room. The stock controller put every second ACL 1250 µs after the
first one (104 of 104 times in the logs); if it does the same with the right ACL as the only one left, there is no room
for CIS 1 at 155 octets (`test/leaudio_radio/buildB_test.cpp` has the numbers), and then the **fallback** runs: the
group starts again as before 4d (both stop, the right slot's bud is let go and joins again; a few seconds of
silence), at most once per 2 minutes. `[CIS] L: ACL phases: … ACL 2 - ACL 1 = …` and `[LEFT] layout:` show on serial
what happened. `LEA JOINAT LAST` puts a joining CIS at the far end of its room (for CIS 2 that leaves room for a
returning CIS 1 in that geometry; not the placement the hardware runs used, so not the default). `LEA LSTOP` ends
CIS 1 alone and `LEA LEFT` brings it back with its link kept.

With no CIS left up (the other bud not streaming yet, or gone too), everything stops as before. A drop that was asked
for stops both, as before.

4d.1: the manager counts a bud as playing only while its CIS **and** its ACL are up (`lanePlays`). The CIS task stops
a lane some hundreds of ms after the ACL went (it logs a summary first), and in 4d the reconnect's first poll, in the
same pass as the loss, still saw both buds playing and ended the search it had just begun: the missing bud was never
looked for (4d run 2). `reconnect_pure.h` also no longer believes "both play" within 1.5 s of a loss. While one bud
plays and nothing looks for the other, serial says why: `[LEA] NOT looking for the … slot's bud while the other plays`.

From that tree: the search and connection themselves (`connectBoth` with the 20 s scan), the right bud's rejoin
into the running group, the background listening, the `LEA AUTO` window, and the rule that a wanted drop is not
followed up. New here: the tries moving apart, the limit on their number, a limit on looking for one missing bud
(that tree listened until Disconnect), a loss during a try not starting the count again, and the player going on
by itself.

## What is different here

- **The NimBLE host.** That tree used the SDK's prebuilt NimBLE host through Arduino's `BLEDevice`. This firmware
  links NimBLE-Arduino (compiled from source, its host allocated from PSRAM) for CrossPoint's Bluetooth page turner,
  and two hosts cannot be linked. The link code uses NimBLE-Arduino: `NimBLEDevice::init` / `deinit`, and
  NimBLE-Arduino's own host headers (`app.h`).
- **The controller's configuration.** NimBLE-Arduino starts the controller itself and asks for 4 activities. The
  link code's free control-structure slots and scratch area were established with the SDK's default configuration
  (6 activities). `manager.cpp` wraps `esp_bt_controller_init` and passes that default when the earbud link starts
  the radio; a start by the page turner is passed through unchanged.
- **One stack, two users.** The earbud link and the page turner never run together. From the moment the link is
  asked to start until it has shut the stack down again, the page turner is kept off (`main.cpp` tells it the card
  is busy; `lib/BlePageTurner/src/SdkRadio.cpp` refuses to start). The link waits for the page turner to be down
  before it starts NimBLE, and stops NimBLE and the controller when it is shut down (`radioOff`: Disconnect in
  Settings, the wired output chosen, sleep, Wi-Fi, `LEA OFF`). The VHCI and HCI command wraps in `extscan.cpp` pass
  everything through while the stack is the page turner's.
- **Connect in Settings › Audio** finds, connects and pairs the chosen device and stops there (`pairBoth`, `LEA PAIR`).
  The full path with volume, codec, QoS and the CISes is `LEA GO`, or a play on the Bluetooth LE output.
- **An audio player opening** (Music, Audiobooks, Podcasts; 6f, `open_connect_pure.h`, `[OPEN]` on serial) does the
  same in the background 1.5 s later if a player is still open: Bluetooth LE output, a remembered device, Wi-Fi off,
  the link not in use. Search 20 s; nothing found, the radio goes off again. A play meanwhile joins it (no second
  connect; the search goes on as long as the play's own would have). Connected and no play: off 60 s after the player
  is left. Not run on a device.
- **Wi-Fi.** `esp_wifi_start` is wrapped: the link is shut down first and stays off while Wi-Fi is on. Since 4c
  `esp_wifi_stop` and `esp_wifi_deinit` are wrapped too, and the link may be started again once one of them has
  returned. That tree kept it off until a restart: it never stopped its controller and was not told when Wi-Fi
  stopped. Here every Connect starts the controller and NimBLE afresh, with the self-checks and the memory check
  above, so what Wi-Fi left behind is either enough memory or a refusal that says so. No CIS is ever run next to
  Wi-Fi. Not run on a device.

The code hooks the controller of one exact library build (function-table indices, ROM addresses, structure offsets,
exchange-memory slots). `scripts/check_le_audio_platform.py` checks that library's SHA-256 at build time; the radio
refuses to start if it differs, if the controller version or two ROM routines are not the expected ones, if the
exchange-memory map cannot be decoded, or if the scratch area is not empty.

## Tests

`test/leaudio_radio/run.sh` (plain C++ compiler, no PlatformIO):

- Build B's host tests against these copies of the pure parts (`cis_pure.h`, `lea_decode.cpp`, `lea_select.h`,
  `gatt_cache.h`) and the reconnect timing (`reconnect_pure.h`); 4d's placement of a joining CIS.
- `zen_sequence_test`: the firmware's own `ascs.cpp`, `vcs.cpp` and `setup.cpp`, compiled against stand-in headers
  (`test/leaudio_radio/shim`), run against a scripted GATT server that answers as the Zen Air Plus did on hardware.
  Every ATT read and write, in order, at 155 / 120 / 100 octets, fast and sequential: equal to the sequences
  recorded before build 6 (`zen_expected.h`) and to the hardware log's lines.
- `rank_test`: which advertiser a search connects to, with the Zen's adverts as received.
- `capabilities_test`: AES-CMAC (RFC 4493), the encrypted SIRK (CSIS 1.0.1 A.2), sides, software volume, the
  channel allocation, a set member's partner, pairing failures, PAC-driven refusals, the verdict line, the quirks
  table, several remembered devices, the list.
- `device_sequence_test`: the same firmware files against made-up devices (no Volume Control Service, headphones,
  no 48 kHz, 7.5 ms only, 100 octets at most, other QoS preferences).

`test/audio_core/run_host_tests.sh` covers the engine side (`test/audio_engine/LeAudioTest.cpp`) with a stand-in
link, and `test/crossfade_ui` the Settings › Audio card and list rules. `manager.cpp`, `gatt_probe.cpp`,
`extscan.cpp` and `cis.cpp` do not run on a host: what they do with a real device is only known for the Zen Air
Plus, from hardware.
