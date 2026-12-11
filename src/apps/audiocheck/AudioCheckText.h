#pragma once

// The Audio Check screen's and report's texts. English only and kept out of the
// translation tables: this is a hardware diagnostic, and its report
// (/audio-check.txt) is read by whoever is debugging a USB audio device.
namespace apps::audiocheck::text {

inline constexpr char EXIT_NOTE[] = "Report on the card: /audio-check.txt";
inline constexpr char INTRO[] =
    "Can USB-C earbuds play sound from the reader?\n\n1. Plug the earbuds into the splitter.\n2. Plug the charger into "
    "the splitter.\n3. Plug the splitter into the reader.\n4. Tap Start.\n\nWhile it runs, a USB cable to a computer "
    "stops working until the reader restarts.\n\nHold the earbuds away from your ears for the first sound.";
inline constexpr char LEVEL_DEVICE_FORMAT[] = "Level: earbud volume %d%%, sound %d dBFS";
inline constexpr char LEVEL_SAMPLES_FORMAT[] = "Level: sound %d dBFS";
inline constexpr char LOUDER[] = "Louder";
inline constexpr char PAGE_FORMAT[] = "Page %d of %d";
inline constexpr char PLAY_SWEEP[] = "Play sweep";
inline constexpr char PLAY_TONE[] = "Play tone";
inline constexpr char PROBLEM_NO_FORMAT[] = "The earbuds offer no sound format this check can send.";
inline constexpr char PROBLEM_OPEN_FORMAT[] = "Earbuds found, but they could not be opened: %s.";
inline constexpr char PROBLEM_START_FORMAT[] = "The sound did not start: %s.";
inline constexpr char QUIETER[] = "Quieter";
inline constexpr char RESTART[] = "Restart";
inline constexpr char RESTARTING[] = "Restarting the reader so the USB cable works again...";
inline constexpr char R_ALT_FORMAT[] = "  Stream %d alt %d (%s): %d ch, %d bit in %d-byte slots";
inline constexpr char R_CLOCK_FIXED[] = "fixed";
inline constexpr char R_CLOCK_FORMAT[] = "  Clock %d: rate %s";
inline constexpr char R_CLOCK_NOT_READ[] = "nothing";
inline constexpr char R_CLOCK_SETTABLE[] = "can be set";
inline constexpr char R_CLOCK_SET_FORMAT[] = "  Clock set to %u Hz: %s; the clock now reads %s";
inline constexpr char R_CONFIG_ERR_FORMAT[] = "  No configuration descriptor (%s)";
inline constexpr char R_CONFIG_FORMAT[] = "  Configuration %d: %d interface(s), asks for %d mA";
inline constexpr char R_CTRL_MAX_FORMAT[] = "  It can read device descriptions up to %d bytes long.";
inline constexpr char R_DEVICES_FORMAT[] = "Devices connected now: %d";
inline constexpr char R_DEVICE_CLASS_FORMAT[] = "  Device class %02x/%02x/%02x, USB %x.%02x, %d configuration(s)";
inline constexpr char R_DEVICE_ERR_FORMAT[] = "Device %d: could not read it (%s)";
inline constexpr char R_DEVICE_FORMAT[] = "Device %d: VID:PID %04x:%04x, %s speed";
inline constexpr char R_DIR_IN[] = "recording";
inline constexpr char R_DIR_OUT[] = "playback";
inline constexpr char R_ENDPOINT_FORMAT[] = "    Endpoint 0x%02x, type %d, max packet %d, interval %d";
inline constexpr char R_ENUM_FAILED_FORMAT[] =
    "A device was plugged in, but USB setup failed (%d time(s)), last at step %s.";
inline constexpr char R_ENUM_OTHER[] =
    "  Why: the device did not answer a setup step as expected. Try plugging it in again.";
inline constexpr char R_ENUM_TOO_LONG[] =
    "  Why: the device describes itself in more bytes than this build can read in one go.";
inline constexpr char R_FEATURE_FORMAT[] = "  Feature unit %d: volume %s, mute %s";
inline constexpr char R_FORMAT_TAG[] = "    Format %d (not plain PCM)";
inline constexpr char R_GONE_FORMAT[] = "Device %d was unplugged.";
inline constexpr char R_HOST_ERRORS[] = "Errors from the USB host stack:";
inline constexpr char R_HOST_FAIL_FORMAT[] = "USB host failed to start: %s";
inline constexpr char R_HOST_OK_FORMAT[] = "USB host started (ESP-IDF %s), full speed.";
inline constexpr char R_HUB_FORMAT[] = "  Behind a hub, port %d";
inline constexpr char R_IFACE_FORMAT[] = "  Interface %d alt %d: class %02x/%02x/%02x, %d endpoint(s) %s";
inline constexpr char R_LEVEL_DB_FORMAT[] = "  Earbud volume %d%% = %.1f dB";
inline constexpr char R_MAKER_FORMAT[] = "  Maker: %s";
inline constexpr char R_NO_DEVICE[] = "No device seen yet.";
inline constexpr char R_NO_FORMAT[] = "%s: no format this check can play (16/24/32-bit PCM, 1-2 channels).";
inline constexpr char R_NO_HOST[] = "USB host mode is not available here (it runs on the reader only).";
inline constexpr char R_PLAY_FORMAT[] =
    "%s: stream started, %u Hz, %d ch, %d bit; %u ms sent, %u underruns, %u transfer errors.";
inline constexpr char R_PRODUCT_FORMAT[] = "  Product: %s";
inline constexpr char R_RATES_FORMAT[] = "    Sample rates: %s";
inline constexpr char R_RATES_FROM_ASSUMED[] = "guessed: the clock did not answer";
inline constexpr char R_RATES_FROM_CUR[] = "the clock's current rate; it did not list its rates";
inline constexpr char R_RATES_FROM_DESC[] = "listed in the descriptors";
inline constexpr char R_RATES_FROM_RANGE[] = "read from the clock";
inline constexpr char R_RATES_UAC2[] = "set by the clock (USB Audio 2.0; read when the driver opens it, below)";
inline constexpr char R_RAW_CONFIG_FORMAT[] = "Device %d, configuration descriptor (%d bytes):";
inline constexpr char R_RAW_DEVICE_FORMAT[] = "Device %d, device descriptor (%d bytes):";
inline constexpr char R_RAW_HEADER[] = "Raw descriptors (hex), exactly as the device sent them:";
inline constexpr char R_RAW_NONE[] = "None: USB setup failed before the descriptors could be read.";
inline constexpr char R_SPEED_FULL[] = "full";
inline constexpr char R_SPEED_HIGH[] = "high";
inline constexpr char R_SPEED_LOW[] = "low";
inline constexpr char R_STARTING_FORMAT[] = "%s: starting alt %d, %u Hz, %d ch, %d bit... (report saved first)";
inline constexpr char R_START_ERR_FORMAT[] = "%s: stream did not start (%u Hz, %d ch, %d bit): %s (%s)";
inline constexpr char R_TERMINAL_FORMAT[] = "  %s terminal %d: type 0x%04x";
inline constexpr char R_TERMINAL_IN[] = "Input";
inline constexpr char R_TERMINAL_OUT[] = "Output";
inline constexpr char R_UAC_ALT_FORMAT[] = "  Driver alt %d: %d ch, %d bit, %d-byte slots";
inline constexpr char R_UAC_GONE[] = "Audio driver: the earbuds were unplugged.";
inline constexpr char R_UAC_NONE[] = "Audio driver: no sound output it can use. (It plays USB Audio 1.0 and 2.0.)";
inline constexpr char R_UAC_OPENING_FORMAT[] =
    "Opening the earbuds' sound output (interface %d)... (report saved first)";
inline constexpr char R_UAC_OPEN_ERR_FORMAT[] = "Audio driver could not open interface %d: %s (%s)";
inline constexpr char R_UAC_PROTO_FORMAT[] = "  USB Audio Class %s";
inline constexpr char R_UAC_RATES_FORMAT[] = "  Sample rates: %s (%s)";
inline constexpr char R_UAC_RX_ONLY[] = "Audio driver: a microphone only, no sound output.";
inline constexpr char R_UAC_TX_FORMAT[] =
    "Audio driver: sound output on interface %d, USB Audio %x.%x, %d alt setting(s).";
inline constexpr char R_UAC_VERSION_FORMAT[] = "  Audio Control header: version %x.%02x";
inline constexpr char R_VOLUME_FORMAT[] = "Earbud volume control: %s";
inline constexpr char R_VOLUME_YES[] = "works";
inline constexpr char R_VOL_RANGE_ERR_FORMAT[] =
    "  Earbud volume range: not read, %s (%s). Sound starts at -30 dBFS instead.";
inline constexpr char R_VOL_RANGE_FORMAT[] = "  Earbud volume range: %.1f to %.1f dB, step %.2f dB (feature unit %d)";
inline constexpr char R_VOL_RANGE_NONE[] = "  Earbud volume control: none listed. Sound starts at -30 dBFS.";
inline constexpr char R_WRITE_ERR_FORMAT[] = "  Sending stopped early: %s";
inline constexpr char START[] = "Start";
inline constexpr char STATUS_AUDIO_NOT_PLAYABLE[] = "Sound device found, but this check can't play to it (see below).";
inline constexpr char STATUS_ENUM_FAILED[] = "A device is plugged in, but the reader could not set it up (see below).";
inline constexpr char STATUS_FAILED[] = "USB host mode did not start.";
inline constexpr char STATUS_NO_AUDIO[] = "A device is connected, but it has no sound.";
inline constexpr char STATUS_PLAYING[] = "Playing...";
inline constexpr char STATUS_READY[] = "Earbuds ready. Tap Play tone.";
inline constexpr char STATUS_STARTING[] = "Starting USB host...";
inline constexpr char STATUS_WAITING[] = "Waiting for a USB device...";
inline constexpr char WHY_BAD_RESPONSE[] = "they refused or garbled a request";
inline constexpr char WHY_BAD_SIZE[] = "their description or packet size did not fit";
inline constexpr char WHY_NOT_FOUND[] = "they offer no sound format this check can send";
inline constexpr char WHY_NOT_READY[] = "the audio driver was not ready; unplug and plug them in again";
inline constexpr char WHY_NOT_SUPPORTED[] = "they use a kind of USB audio this build cannot play";
inline constexpr char WHY_NO_MEM[] = "the reader ran out of memory";
inline constexpr char WHY_OTHER[] = "an unexpected error";
inline constexpr char WHY_TIMEOUT[] = "they did not answer in time";

}  // namespace apps::audiocheck::text
