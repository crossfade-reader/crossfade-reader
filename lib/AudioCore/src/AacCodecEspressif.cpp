// AAC codec: Espressif's esp_audio_codec (github.com/espressif/esp-adf-libs, directory esp_audio_codec).
// AAC-LC, HE-AAC (SBR) and HE-AAC v2 (parametric stereo). It is a prebuilt library for Espressif chips only, under
// the "Espressif Modified MIT" licence (licenses/Espressif-Modified-MIT.txt); it is not in this repository:
// aac_switch.py fetches the pinned release at build time and links lib/esp32s3/libesp_audio_codec.a. This file is
// the only one that includes its headers, and it is not built for the host (the library is Xtensa code).
//
// Only the plain AAC decoder is used (esp_aac_dec_open / _decode / _reset / _close, decoder/impl/esp_aac_dec.h):
// no decoder registry, no "simple decoder", none of the library's container parsers. AacDecoder.cpp keeps reading
// the MP4 file and passes raw access units (no_adts_header).
//
// Memory: the library keeps no static state (its AAC objects have no .data or .bss). Everything it allocates goes
// through media_lib_module_malloc / media_lib_module_calloc / media_lib_free, which the library defines as weak
// symbols on top of malloc; the definitions below replace them and use the AudioCore allocator, so the decoder
// state lives where the rest of AudioCore's memory does (PSRAM on the device).
#include "Decoder.h"

#if CROSSFADE_AAC_ESPRESSIF

#include <cstring>

#include "AacCodec.h"
#include "esp_aac_dec.h"

// 1 (default): AAC-Plus on, so HE-AAC and HE-AAC v2 play at full bandwidth and in stereo. 0: the library decodes
// only the AAC-LC core of such files (half the bandwidth, v2 in mono) and takes less memory and time.
#ifndef CROSSFADE_AAC_PLUS
#define CROSSFADE_AAC_PLUS 1
#endif

extern "C" {
// The library's memory functions (weak in its audio_codec_mem.c). Being in this object, which is linked before
// the library's AAC objects are, they are the ones the library gets. media_lib_module_realloc is left to the
// library: the AAC decoder does not call it, and its fallback (realloc) is right for hook memory on the device.
void* media_lib_module_malloc(const char*, size_t size) { return audio::allocate(size); }
void* media_lib_module_calloc(const char*, size_t num, size_t size) {
  if (size != 0 && num > static_cast<size_t>(-1) / size) return nullptr;
  void* p = audio::allocate(num * size);
  if (p) std::memset(p, 0, num * size);
  return p;
}
void media_lib_free(void* p) { audio::release(p); }
}

namespace audio {
namespace {

class EspressifAac : public AacCodec {
 public:
  ~EspressifAac() override {
    if (h_) esp_aac_dec_close(h_);
  }

  bool open(uint32_t coreRate, int channels, bool plain) override {
    esp_aac_dec_cfg_t cfg = ESP_AAC_DEC_CONFIG_DEFAULT();
    cfg.sample_rate = static_cast<int32_t>(coreRate);  // one of the 12 standard rates, or the open fails
    cfg.channel = static_cast<uint8_t>(channels);
    cfg.bits_per_sample = 16;
    cfg.no_adts_header = true;
    cfg.aac_plus_enable = CROSSFADE_AAC_PLUS != 0 && !plain;
    coreRate_ = coreRate;
    return esp_aac_dec_open(&cfg, sizeof(cfg), &h_) == ESP_AUDIO_ERR_OK && h_;
  }

  bool decode(uint8_t* in, uint32_t size, int16_t* pcm, int& frames, int& channels, uint32_t& rate) override {
    esp_audio_dec_in_raw_t raw = {};
    raw.buffer = in;
    raw.len = size;
    // With room for 2048 stereo frames (8192 bytes) the library writes an SBR frame in one call; with less it
    // would hand it over in two halves.
    esp_audio_dec_out_frame_t out = {};
    out.buffer = reinterpret_cast<uint8_t*>(pcm);
    out.len = kAacPcmSamples * sizeof(int16_t);
    esp_audio_dec_info_t info = {};
    if (esp_aac_dec_decode(h_, &raw, &out, &info) != ESP_AUDIO_ERR_OK) return false;
    if (info.channel < 1 || info.channel > 2 || out.decoded_size > out.len) return false;
    channels = info.channel;
    frames = static_cast<int>(out.decoded_size / (sizeof(int16_t) * info.channel));
    // One access unit is 1024 samples at the core rate, so the output rate follows from how many frames came out
    // of it: 1024 at the core rate, 2048 with SBR. Anything else: what the library reports. Plain decode (or an
    // AAC-LC stream) always gives 1024 at the core rate, in the channels of the AAC-LC core (mono for HE-AAC v2),
    // which is what info.channel then says.
    if (frames == 1024)
      rate = coreRate_;
    else if (frames == 2048)
      rate = coreRate_ * 2;
    else
      rate = info.sample_rate;
    return true;
  }

  void flush() override { esp_aac_dec_reset(h_); }

 private:
  void* h_ = nullptr;
  uint32_t coreRate_ = 0;
};

}  // namespace

AacCodec* newAacCodec() { return new (std::nothrow) EspressifAac(); }

}  // namespace audio

#endif  // CROSSFADE_AAC_ESPRESSIF
