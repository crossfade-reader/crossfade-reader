#include "Decoder.h"

#include "Codecs.h"

namespace audio {

bool formatSupported(Format fmt) {
  switch (fmt) {
    case Format::Mp3:
    case Format::Flac:
      return true;
    case Format::Mp4Aac:
      return CROSSFADE_AAC != 0;
    case Format::Unknown:
      break;
  }
  return false;
}

const char* decoderName(Format fmt) {
  switch (fmt) {
    case Format::Mp3:
      return "MP3, minimp3";
    case Format::Flac:
      return "FLAC, dr_flac";
    case Format::Mp4Aac:
#if CROSSFADE_AAC_ESPRESSIF
      return "AAC, Espressif esp_audio_codec";
#elif CROSSFADE_AAC
      return "AAC, host test stand-in";
#else
      break;
#endif
    case Format::Unknown:
      break;
  }
  return "none";
}

Decoder* makeDecoder(Format fmt) {
  switch (fmt) {
    case Format::Mp3:
      return newMp3Decoder();
#if CROSSFADE_AAC
    case Format::Mp4Aac:
      return newAacDecoder();
#else
    case Format::Mp4Aac:
      return nullptr;  // built without the AAC decoder
#endif
    case Format::Flac:
      return newFlacDecoder();
    case Format::Unknown:
      break;
  }
  return nullptr;
}

void destroyDecoder(Decoder* d) { delete d; }

}  // namespace audio
