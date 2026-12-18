# CrossFade

CrossFade is free, open-source software for pocket e-ink readers. It adds music, audiobooks, podcasts and internet
radio to the reader, playing over Bluetooth LE Audio earbuds or wired USB-C audio while you read, with weather, your
calendar, transit times and a horoscope a glance away.

CrossFade is built on [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader), the open reader
software, and keeps its reading engine and its community plug-ins. CrossFade is a separate project: audio is outside
CrossPoint's reading-only scope, so it lives here as a fork. It is not affiliated with the makers of the readers or
audio devices named below.

## New in 1.0.1

- **Internet radio** inside Music, with Find to search for stations or browse popular ones, genres and countries,
  and smoother reconnects when a stream drops.
- **Updates from the reader**: Settings > System > Check for updates downloads the next release to the card, checks
  it and installs it.
- **Find** in Podcasts (shows by category and search), Audiobooks (LibriVox) and the Library (Project Gutenberg).
- **A 10-day forecast** on the weather page.
- **Settings > System > Device info**: the version, the reader and its storage.
- **Folders on the card**: a new card gets its books, music, audiobooks and podcasts folders at first start.
- **Downloads in the background**, and a faster mode that disconnects Bluetooth while it runs.
- **Updates beside audio**: the weather, calendar and horoscope pages can update while a station plays, and
  Podcasts fetches only what is new.

## Readers

| Reader | Status |
| --- | --- |
| BOOX Picco | Tested |
| Xteink X4 Pro | Experimental |
| Metalio EINK4 | Experimental |
| EEGOREAD A4 and A4 LITE | Experimental |
| M5Stack PaperMono and PaperMono-Lite | Experimental |
| Seeed reTerminal Sticky | Experimental |
| LilyGo T5 E-Paper S3 Pro | Experimental |

CrossFade is native on the Picco, where it is made and tested. On the other six it is experimental: it is built for
the reader but has not yet been tried on one, and the radio features have not been run on that hardware. Reports
from people who own these readers are very welcome: please open an issue.

The Xteink X4 Classic is no longer built from 1.0.1 on. Thank you to everyone who tried CrossFade on it.

## Install

The easiest way is the web installer at [crossfade.cc](https://crossfade.cc/install), which works over USB from
Chrome or Edge on a computer. **Save a backup of your reader first**; the installer offers one. Installing replaces
the software the reader came with, and the backup is how you go back.

To install by hand, download the file for your reader from
[Releases](https://github.com/crossfade-reader/crossfade-reader/releases) and write it with
[esptool](https://github.com/espressif/esptool):

- **BOOX Picco:** the file is the app only. Write it at `0xE0000`. Do not write it at `0x0`.
- **Every other reader:** the file ending in `-full.bin` is a full image. Write it at `0x0`. This clears the settings
  kept on the reader (books and files on the card are untouched).

The release notes list each file's size and SHA-256 checksum, and `SHA256SUMS.txt` lists them all.

## Updates

From 1.0.1 on, the reader updates itself: Settings > System > Check for updates looks for a newer release here,
downloads it to the card, checks it against the release's `SHA256SUMS.txt` and installs it. Your settings stay.

- **BOOX Picco:** install 1.0.1 once as before (the app only, at `0xE0000`). Later releases come from the reader.
- **The other six readers:** install 1.0.1 once with the full image from the web installer (or at `0x0` by hand).
  This one install sets the reader up for updates and clears its settings; after it, updates come from the reader.

## What it does

- **Music, audiobooks and podcasts** from the card, with a now-playing bar that follows you through the reader.
  Podcasts and LibriVox audiobooks download over Wi-Fi.
- **Internet radio** from the [Radio Browser](https://www.radio-browser.info) directory.
- **Bluetooth LE Audio** earbuds and speakers, and **wired USB-C audio**. Classic Bluetooth audio is not supported:
  these readers' chip has no classic Bluetooth radio.
- **Reading** as in CrossPoint: EPUB, XTC and text, fonts, highlights, dictionary, KOReader sync, Calibre and the
  community plug-ins.
- **Home and sleep screens** with weather, calendar, transit and horoscope tiles.

See the [guide](https://crossfade.cc/guide) for how to use it.

Find lists books and recordings that are in the public domain in the United States. Their status follows US rules
and may differ in your country.

## Report a problem

Please open an issue at [github.com/crossfade-reader/crossfade-reader/issues](https://github.com/crossfade-reader/crossfade-reader/issues),
with your reader, the version under Settings > System > Device info, and for audio problems your earbuds or speaker.

## Build

CrossFade builds with [PlatformIO](https://platformio.org/).

```sh
git clone --recursive https://github.com/crossfade-reader/crossfade-reader
cd crossfade-reader
pio run -e picco
```

The other readers' environments are `x4pro`, `metalio_eink4`, `eego_a4`, `papermono`, `sticky` and
`lilygo_t5s3`; add `-gh_release` to a name for the release build. The FreeInk SDK is pinned from CrossFade's public
copy, [crossfade-reader/freeink-sdk](https://github.com/crossfade-reader/freeink-sdk). `USER_GUIDE.md` and the `docs` folder
come from CrossPoint and describe the reading side.

## Licence and credit

CrossFade is released under the MIT licence, as CrossPoint is; see `LICENSE`, `NOTICE` and the `licenses` folder for
the third-party code and fonts it includes. Thank you to the CrossPoint Reader community, whose work made this possible.
