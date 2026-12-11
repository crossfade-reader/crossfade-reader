/*
 * CrossInk: USB Audio Class 2.0 descriptor parsing for the vendored
 * usb_host_uac driver (which, upstream, speaks UAC 1.0 only). Plain C over
 * byte arrays, no ESP-IDF or FreeRTOS, so a native unit test can feed it a
 * real configuration descriptor (test/uac2_descriptors).
 *
 * References: USB Device Class Definition for Audio Devices 2.0 (audio20),
 * sections 4.7 (AC descriptors), 4.9 (AS descriptors), 5.2 (requests) and
 * the Frmts20 Type I format descriptor.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UAC2_BCD_ADC                0x0200

// Class-specific AC interface descriptor subtypes that differ from UAC 1.0
// (1-6 are the same: header, input/output terminal, mixer, selector, feature).
#define UAC2_AC_EFFECT_UNIT         0x07
#define UAC2_AC_PROCESSING_UNIT     0x08
#define UAC2_AC_EXTENSION_UNIT      0x09
#define UAC2_AC_CLOCK_SOURCE        0x0A
#define UAC2_AC_CLOCK_SELECTOR      0x0B
#define UAC2_AC_CLOCK_MULTIPLIER    0x0C

// Requests (bRequest; direction is in bmRequestType) and control selectors.
#define UAC2_REQ_CUR                0x01
#define UAC2_REQ_RANGE              0x02
#define UAC2_CS_SAM_FREQ_CONTROL    0x01
#define UAC2_FU_MUTE_CONTROL        0x01
#define UAC2_FU_VOLUME_CONTROL      0x02

#define UAC2_MAX_STREAM_ALTS        8

/** One alternate setting (with an endpoint) of an Audio Streaming interface. */
typedef struct {
    uint8_t iface_num;          /*!< bInterfaceNumber */
    uint8_t alt;                /*!< bAlternateSetting */
    uint8_t terminal_link;      /*!< AS_GENERAL bTerminalLink */
    bool pcm;                   /*!< bmFormats has PCM (bit 0) and the format type is I */
    uint8_t channels;           /*!< AS_GENERAL bNrChannels */
    uint8_t subslot;            /*!< FORMAT_TYPE I bSubslotSize (bytes per sample) */
    uint8_t bits;               /*!< FORMAT_TYPE I bBitResolution */
    uint8_t ep_addr;            /*!< data endpoint address */
    uint16_t ep_mps;            /*!< data endpoint wMaxPacketSize (bits 10..0) */
    uint8_t ep_attr;            /*!< data endpoint bmAttributes */
    uint8_t ep_interval;        /*!< data endpoint bInterval */
    size_t ep_desc_offset;      /*!< offset of the endpoint descriptor in the config descriptor */
} uac2_stream_alt_t;

/** What a streaming terminal is wired to inside the Audio Control interface. */
typedef struct {
    uint8_t clock_id;           /*!< clock source entity that clocks the terminal (0: none) */
    bool clock_freq_readable;   /*!< clock bmControls: sampling frequency can be read */
    bool clock_freq_writable;   /*!< ... and set (host programmable) */
    uint8_t feature_unit;       /*!< feature unit on the path (0: none) */
    uint8_t vol_ch_map;         /*!< channels (bit 0 = master) with a volume control */
    uint8_t mute_ch_map;        /*!< channels (bit 0 = master) with a mute control */
} uac2_path_t;

/** bcdADC of an AC header descriptor (bytes 3-4, the same in UAC 1.0 and 2.0). */
uint16_t uac_desc_ac_bcd(const uint8_t *ac_header);

/**
 * wTotalLength of an AC header descriptor: bytes 5-6 in UAC 1.0, bytes 6-7 in
 * UAC 2.0 (which inserted bCategory before it). 0 if the header is too short.
 */
uint16_t uac_desc_ac_total_length(const uint8_t *ac_header);

/**
 * Finds the first Audio Control interface in a configuration descriptor.
 * On success *ac_off is the offset of its class-specific header, *ac_len that
 * header's wTotalLength (clipped to the config), *ac_iface the interface
 * number and *bcd its bcdADC.
 */
bool uac_desc_find_ac(const uint8_t *cfg, size_t cfg_len, size_t *ac_off, size_t *ac_len, uint8_t *ac_iface,
                      uint16_t *bcd);

/**
 * Lists the alternate settings of streaming interface `iface_num` that have
 * a data endpoint (alt 0 has none), in descriptor order. Returns how many were
 * written to `out` (at most `max`).
 */
int uac2_parse_stream_alts(const uint8_t *cfg, size_t cfg_len, uint8_t iface_num, uac2_stream_alt_t *out, int max);

/**
 * Resolves, inside the AC descriptors (`ac` = header, `ac_len` = its
 * wTotalLength), the clock and feature unit of streaming terminal
 * `terminal_id`. playback: the terminal is a USB-streaming input terminal and
 * the feature unit is searched downstream; otherwise (recording) it is an
 * output terminal and the search goes upstream. Returns false if the terminal
 * is not found.
 */
bool uac2_resolve_path(const uint8_t *ac, size_t ac_len, uint8_t terminal_id, bool playback, uac2_path_t *out);

/**
 * Parses a RANGE response (wNumSubRanges, then MIN/MAX/RES triples of
 * `field_size` bytes: 2 = signed 16-bit, 4 = unsigned 32-bit). Writes up to
 * `max_sub` triples to `triples` (min, max, res each). Returns the number of
 * complete subranges written, or -1 if the buffer is malformed.
 */
int uac2_parse_range(const uint8_t *buf, size_t len, size_t field_size, int64_t *triples, int max_sub);

#ifdef __cplusplus
}
#endif
