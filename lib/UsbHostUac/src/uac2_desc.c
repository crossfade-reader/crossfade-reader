/*
 * CrossInk: USB Audio Class 2.0 descriptor parsing. See uac2_desc.h.
 * Plain C, no ESP-IDF headers: also compiled by the native unit tests.
 */
#include "uac2_desc.h"

#define DESC_TYPE_INTERFACE     0x04
#define DESC_TYPE_ENDPOINT      0x05
#define DESC_TYPE_CS_INTERFACE  0x24
#define AUDIO_CLASS             0x01
#define AUDIO_SUBCLASS_CONTROL  0x01
#define AUDIO_SUBCLASS_STREAM   0x02
#define AS_GENERAL              0x01
#define AS_FORMAT_TYPE          0x02
#define FORMAT_TYPE_I           0x01

#define AC_HEADER               0x01
#define AC_INPUT_TERMINAL       0x02
#define AC_OUTPUT_TERMINAL      0x03
#define AC_MIXER_UNIT           0x04
#define AC_SELECTOR_UNIT        0x05
#define AC_FEATURE_UNIT         0x06

// Longest unit chain followed (guards against loops in bad descriptors).
#define MAX_HOPS                16

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

uint16_t uac_desc_ac_bcd(const uint8_t *ac_header)
{
    if (!ac_header || ac_header[0] < 5) {
        return 0;
    }
    return le16(ac_header + 3);
}

uint16_t uac_desc_ac_total_length(const uint8_t *ac_header)
{
    if (!ac_header) {
        return 0;
    }
    if (uac_desc_ac_bcd(ac_header) >= UAC2_BCD_ADC) {
        return ac_header[0] >= 8 ? le16(ac_header + 6) : 0;
    }
    return ac_header[0] >= 7 ? le16(ac_header + 5) : 0;
}

bool uac_desc_find_ac(const uint8_t *cfg, size_t cfg_len, size_t *ac_off, size_t *ac_len, uint8_t *ac_iface,
                      uint16_t *bcd)
{
    bool in_ac = false;
    uint8_t iface = 0;
    for (size_t off = 0; off + 2 <= cfg_len;) {
        const uint8_t *d = cfg + off;
        const uint8_t len = d[0];
        if (len < 2 || off + len > cfg_len) {
            break;
        }
        if (d[1] == DESC_TYPE_INTERFACE && len >= 9) {
            in_ac = d[5] == AUDIO_CLASS && d[6] == AUDIO_SUBCLASS_CONTROL;
            iface = d[2];
        } else if (in_ac && d[1] == DESC_TYPE_CS_INTERFACE && len >= 3 && d[2] == AC_HEADER) {
            size_t total = uac_desc_ac_total_length(d);
            if (total < len) {
                return false;
            }
            if (total > cfg_len - off) {
                total = cfg_len - off;
            }
            if (ac_off) {
                *ac_off = off;
            }
            if (ac_len) {
                *ac_len = total;
            }
            if (ac_iface) {
                *ac_iface = iface;
            }
            if (bcd) {
                *bcd = uac_desc_ac_bcd(d);
            }
            return true;
        }
        off += len;
    }
    return false;
}

int uac2_parse_stream_alts(const uint8_t *cfg, size_t cfg_len, uint8_t iface_num, uac2_stream_alt_t *out, int max)
{
    int count = 0;
    bool in_iface = false;
    bool have_ep = false;
    uac2_stream_alt_t cur = {0};
    for (size_t off = 0; off + 2 <= cfg_len;) {
        const uint8_t *d = cfg + off;
        const uint8_t len = d[0];
        if (len < 2 || off + len > cfg_len) {
            break;
        }
        const uint8_t type = d[1];
        if (type == DESC_TYPE_INTERFACE && len >= 9) {
            if (in_iface && have_ep && count < max) {
                out[count++] = cur;
            }
            in_iface = d[2] == iface_num && d[5] == AUDIO_CLASS && d[6] == AUDIO_SUBCLASS_STREAM;
            have_ep = false;
            uac2_stream_alt_t fresh = {0};
            cur = fresh;
            cur.iface_num = d[2];
            cur.alt = d[3];
        } else if (in_iface && type == DESC_TYPE_CS_INTERFACE && len >= 3) {
            if (d[2] == AS_GENERAL && len >= 16) {
                // bTerminalLink, bmControls, bFormatType, bmFormats(4), bNrChannels, ...
                cur.terminal_link = d[3];
                cur.pcm = d[5] == FORMAT_TYPE_I && (le32(d + 6) & 0x1);
                cur.channels = d[10];
            } else if (d[2] == AS_FORMAT_TYPE && len >= 6) {
                // bFormatType, bSubslotSize, bBitResolution
                if (d[3] != FORMAT_TYPE_I) {
                    cur.pcm = false;
                }
                cur.subslot = d[4];
                cur.bits = d[5];
            }
        } else if (in_iface && type == DESC_TYPE_ENDPOINT && len >= 7 && !have_ep) {
            // The first endpoint is the data endpoint; a feedback endpoint,
            // if any, follows it.
            have_ep = true;
            cur.ep_addr = d[2];
            cur.ep_attr = d[3];
            cur.ep_mps = le16(d + 4) & 0x7FF;
            cur.ep_interval = d[6];
            cur.ep_desc_offset = off;
        }
        off += len;
    }
    if (in_iface && have_ep && count < max) {
        out[count++] = cur;
    }
    return count;
}

// The AC descriptor (subtype `subtype` if nonzero) whose entity ID (byte 3) is `id`.
static const uint8_t *find_entity(const uint8_t *ac, size_t ac_len, uint8_t id, uint8_t subtype)
{
    if (id == 0) {
        return NULL;
    }
    for (size_t off = 0; off + 2 <= ac_len;) {
        const uint8_t *d = ac + off;
        const uint8_t len = d[0];
        if (len < 2 || off + len > ac_len) {
            break;
        }
        if (d[1] == DESC_TYPE_CS_INTERFACE && len >= 4 && d[2] != AC_HEADER && d[3] == id &&
                (subtype == 0 || d[2] == subtype)) {
            return d;
        }
        off += len;
    }
    return NULL;
}

// Source pins of a unit: *n sources starting at the returned pointer (NULL if none).
static const uint8_t *unit_sources(const uint8_t *d, int *n)
{
    const uint8_t len = d[0];
    *n = 0;
    switch (d[2]) {
    case AC_OUTPUT_TERMINAL:
        if (len >= 8) {
            *n = 1;
            return d + 7;
        }
        break;
    case AC_FEATURE_UNIT:
        if (len >= 5) {
            *n = 1;
            return d + 4;
        }
        break;
    case AC_MIXER_UNIT:
    case AC_SELECTOR_UNIT:
        if (len >= 5 && 5 + d[4] <= len) {
            *n = d[4];
            return d + 5;
        }
        break;
    case UAC2_AC_EFFECT_UNIT:
        if (len >= 7) {
            *n = 1;
            return d + 6;
        }
        break;
    case UAC2_AC_PROCESSING_UNIT:
    case UAC2_AC_EXTENSION_UNIT:
        if (len >= 7 && 7 + d[6] <= len) {
            *n = d[6];
            return d + 7;
        }
        break;
    default:
        break;
    }
    return NULL;
}

// The first unit or output terminal that takes `id` as an input.
static const uint8_t *find_downstream(const uint8_t *ac, size_t ac_len, uint8_t id)
{
    for (size_t off = 0; off + 2 <= ac_len;) {
        const uint8_t *d = ac + off;
        const uint8_t len = d[0];
        if (len < 2 || off + len > ac_len) {
            break;
        }
        if (d[1] == DESC_TYPE_CS_INTERFACE && len >= 4) {
            int n = 0;
            const uint8_t *src = unit_sources(d, &n);
            for (int i = 0; src && i < n; i++) {
                if (src[i] == id) {
                    return d;
                }
            }
        }
        off += len;
    }
    return NULL;
}

static void read_feature_unit(const uint8_t *fu, uac2_path_t *out)
{
    // bUnitID, bSourceID, then bmaControls: 4 bytes per channel (0 = master),
    // then iFeature. Two bits per control: mute bits 1..0, volume bits 3..2.
    const uint8_t len = fu[0];
    out->feature_unit = fu[3];
    out->vol_ch_map = 0;
    out->mute_ch_map = 0;
    if (len < 6) {
        return;
    }
    const int channels = (len - 6) / 4;
    for (int ch = 0; ch < channels && ch < 8; ch++) {
        const uint32_t c = le32(fu + 5 + 4 * ch);
        if (c & 0x3) {
            out->mute_ch_map |= (uint8_t)(1u << ch);
        }
        if (c & 0xC) {
            out->vol_ch_map |= (uint8_t)(1u << ch);
        }
    }
}

static void resolve_clock(const uint8_t *ac, size_t ac_len, uint8_t clock_id, uac2_path_t *out)
{
    bool via_multiplier = false;
    for (int hop = 0; hop < MAX_HOPS && clock_id; hop++) {
        const uint8_t *d = find_entity(ac, ac_len, clock_id, 0);
        if (!d) {
            return;
        }
        if (d[2] == UAC2_AC_CLOCK_SOURCE && d[0] >= 8) {
            // bClockID, bmAttributes, bmControls (freq bits 1..0), bAssocTerminal, iClockSource
            out->clock_id = d[3];
            out->clock_freq_readable = (d[5] & 0x3) != 0;
            // A multiplier between the source and the terminal changes the
            // rate, so the source's frequency is not the stream's: never set it.
            out->clock_freq_writable = !via_multiplier && (d[5] & 0x3) == 0x3;
            return;
        }
        if (d[2] == UAC2_AC_CLOCK_SELECTOR && d[0] >= 6 && d[4] >= 1) {
            // Follows input pin 1 (the selector's power-on default is not
            // known without a request).
            clock_id = d[5];
        } else if (d[2] == UAC2_AC_CLOCK_MULTIPLIER && d[0] >= 5) {
            via_multiplier = true;
            clock_id = d[4];
        } else {
            return;
        }
    }
}

bool uac2_resolve_path(const uint8_t *ac, size_t ac_len, uint8_t terminal_id, bool playback, uac2_path_t *out)
{
    uac2_path_t path = {0};
    if (out) {
        *out = path;
    }
    if (!ac || !out) {
        return false;
    }
    const uint8_t *term = find_entity(ac, ac_len, terminal_id, playback ? AC_INPUT_TERMINAL : AC_OUTPUT_TERMINAL);
    if (!term) {
        return false;
    }
    // Input terminal: bCSourceID at 7 (len 17); output terminal: at 8 (len 12).
    const uint8_t clock_pos = playback ? 7 : 8;
    if (term[0] > clock_pos) {
        resolve_clock(ac, ac_len, term[clock_pos], &path);
    }

    if (playback) {
        // Downstream from the USB-streaming input terminal to the speaker.
        uint8_t id = terminal_id;
        for (int hop = 0; hop < MAX_HOPS; hop++) {
            const uint8_t *d = find_downstream(ac, ac_len, id);
            if (!d || d[2] == AC_OUTPUT_TERMINAL) {
                break;
            }
            if (d[2] == AC_FEATURE_UNIT) {
                read_feature_unit(d, &path);
                break;
            }
            id = d[3];
        }
    } else {
        // Upstream from the USB-streaming output terminal to the microphone.
        const uint8_t *d = term;
        for (int hop = 0; hop < MAX_HOPS; hop++) {
            int n = 0;
            const uint8_t *src = unit_sources(d, &n);
            if (!src || n < 1) {
                break;
            }
            d = find_entity(ac, ac_len, src[0], 0);
            if (!d || d[2] == AC_INPUT_TERMINAL) {
                break;
            }
            if (d[2] == AC_FEATURE_UNIT) {
                read_feature_unit(d, &path);
                break;
            }
        }
    }
    *out = path;
    return true;
}

int uac2_parse_range(const uint8_t *buf, size_t len, size_t field_size, int64_t *triples, int max_sub)
{
    if (!buf || len < 2 || (field_size != 2 && field_size != 4)) {
        return -1;
    }
    const int declared = le16(buf);
    int n = 0;
    for (int i = 0; i < declared && n < max_sub; i++) {
        const size_t at = 2 + (size_t)i * 3 * field_size;
        if (at + 3 * field_size > len) {
            break;
        }
        for (int k = 0; k < 3; k++) {
            const uint8_t *p = buf + at + (size_t)k * field_size;
            triples[n * 3 + k] = field_size == 2 ? (int64_t)(int16_t)le16(p) : (int64_t)le32(p);
        }
        n++;
    }
    return n;
}
