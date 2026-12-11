# CrossFade

CrossFade is free, open-source software for pocket e-ink readers. It adds music, audiobooks and podcasts to the
reader, playing over Bluetooth LE Audio earbuds or wired USB-C audio while you read, with weather, your calendar,
transit times and a horoscope a glance away.

CrossFade is built on [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader), the open reader
software, and keeps its reading engine and its community plug-ins. CrossFade is a separate project: audio is outside
CrossPoint's reading-only scope, so it lives here as a fork. It is not affiliated with the makers of the readers or
audio devices named below.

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

Experimental means CrossFade is built for the reader but has not yet been tried on one. Reports from people who own
these readers are very welcome: please open an issue.

## Install

The easiest way is the web installer at [crossfade.cc](https://crossfade.cc/install), which works over USB from
Chrome or Edge on a computer. **Save a backup of your reader first**; the installer offers one. Installing replaces
the software the reader came with, and the backup is how you go back.

To install by hand, download the file for your reader from
[Releases](https://github.com/crossfade-reader/crossfade-reader/releases) and write it with
[esptool](https://github.com/espressif/esptool):

- **BOOX Picco:** the file is the app only. Write it at `0xE0000`. Do not write it at `0x0`.
- **Every other reader:** the file is a full image. Write it at `0x0`. This clears the settings kept on the reader
  (books and files on the card are untouched).

The release notes list each file's size and SHA-256 checksum.

## What it does

- **Music, audiobooks and podcasts** from the card, with a now-playing bar that follows you through the reader.
  Podcasts download over Wi-Fi.
- **Bluetooth LE Audio** earbuds and speakers, and **wired USB-C audio**. Classic Bluetooth audio is not supported:
  these readers' chip has no classic Bluetooth radio.
- **Reading** as in CrossPoint: EPUB, XTC and text, fonts, highlights, dictionary, KOReader sync, Calibre and the
  community plug-ins.
- **Home and sleep screens** with weather, calendar, transit and horoscope tiles.

See the [guide](https://crossfade.cc/guide) for how to use it.

## Build

CrossFade builds with [PlatformIO](https://platformio.org/).

```sh
git clone --recursive https://github.com/crossfade-reader/crossfade-reader
cd crossfade-reader
pio run -e picco
```

The other readers' environments are `x4pro`, `metalio_eink4`, `eego_a4`, `papermono`, `sticky` and
`lilygo_t5s3-gh_release`; add `-gh_release` to a name for the release build. `USER_GUIDE.md` and the `docs` folder
come from CrossPoint and describe the reading side.

## Licence and credit

CrossFade is released under the MIT licence, as CrossPoint is; see `LICENSE`, `NOTICE` and the `licenses` folder for
the third-party code and fonts it includes. Thank you to the CrossPoint Reader community, whose work made this possible.
