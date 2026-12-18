// The stand-in AAC codec for the host tests; see AacCodecDouble.h.
#include "AacCodecDouble.h"

#include <new>

#include "AacCodec.h"

namespace audiotest {
namespace {
bool g_sbr = false;
uint32_t g_units = 0;
}  // namespace

void aacDoubleSetSbr(bool on) { g_sbr = on; }
uint32_t aacDoubleUnitsSinceFlush() { return g_units; }
int16_t aacDoubleSampleValue(uint32_t unit) { return static_cast<int16_t>(1 + (unit % 1000)); }

namespace {

class DoubleCodec : public audio::AacCodec {
 public:
  bool open(uint32_t coreRate, int channels, bool plain) override {
    if (coreRate == 0 || channels < 1 || channels > 2) return false;
    rate_ = coreRate;
    ch_ = channels;
    plain_ = plain;
    g_units = 0;
    return true;
  }

  bool decode(uint8_t*, uint32_t size, int16_t* pcm, int& frames, int& channels, uint32_t& rate) override {
    if (size == 0) return false;
    const bool sbr = g_sbr && !plain_;
    frames = sbr ? 2048 : 1024;
    channels = ch_;
    rate = sbr ? rate_ * 2 : rate_;
    const int16_t v = aacDoubleSampleValue(g_units++);
    for (int i = 0; i < frames * ch_; i++) pcm[i] = v;
    return true;
  }

  void flush() override { g_units = 0; }

 private:
  uint32_t rate_ = 0;
  int ch_ = 2;
  bool plain_ = false;
};

}  // namespace
}  // namespace audiotest

namespace audio {
AacCodec* newAacCodec() { return new (std::nothrow) audiotest::DoubleCodec(); }
}  // namespace audio
