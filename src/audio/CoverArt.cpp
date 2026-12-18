#include "AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalStorage.h>
#include <JpegToBmpConverter.h>
#include <PngToBmpConverter.h>
#include <PsramAlloc.h>
#include <strings.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>

#include "CoverArt.h"

#if CROSSFADE_AUDIO_USB
#include <esp_heap_caps.h>
#endif

#include <Controls.h>

#include "AudioEngine.h"
#include "AudioLog.h"
#include "AudioOutput.h"
#include "AudioPlayer.h"
#include "radio/RadioHandoff.h"

namespace audio::cover {

namespace {

constexpr const char* kDir = "/.crosspoint/audio-covers";
// A picture that could not be made is marked so it is not tried again. ".bad10": until CrossFade 5d the JPEG
// converter refused below 53 KB of internal RAM (every cover while the earbuds streamed). ".bad11" (6p): progressive
// JPEGs over 2048 x 3072 were refused although they decode at 1/8 (3000 x 3000 podcast covers).
constexpr const char* kFailMark = ".bad11";
constexpr uint32_t kMaxEmbedded = 4 * 1024 * 1024;
// c.9.9: the decoders' size limit (JpegToBmpConverter / PngToBmpConverter), for the log line.
constexpr int kMaxW = 2048;
constexpr int kMaxH = 3072;

uint32_t keyOf(const CoverRef& ref) {
  uint32_t h = 2166136261u;
  for (const char* s = ref.path; *s; s++) {
    h ^= static_cast<uint8_t>(*s);
    h *= 16777619u;
  }
  const uint64_t off = ref.offset;
  for (int i = 0; i < 8; i++) {
    h ^= static_cast<uint8_t>(off >> (8 * i));
    h *= 16777619u;
  }
  return h;
}

// c.9.10.2: one cover job's dealings with the audio ring.
struct Work {
  uint32_t waitedMs = 0;      // spent waiting for the ring before card writes
  bool putOff = false;        // the ring did not refill: the job stops, to be tried again
  const char* putOffAt = "";  // the step it stopped before
  size_t leanReserve = 0;     // 7a-15: a lean decode (leanMay()): the internal RAM it keeps free; 0: the usual one
};

bool g_putOff = false;  // the last thumbnail() call was put off
// 7a-5: a station's logo is made before its stream starts: the player says "playing" while it connects and the ring
// is empty, so the wait for a ring three quarters full could only run out (7a-4: "put off ... ring 0 ms now").
bool g_gateOff = false;

// A thumbnail on the card with every row its header promises (CoverGate's neighbour thumbnailWhole(), Controls.h).
bool onCardWhole(const char* path) {
  HalFile f = Storage.open(path, O_RDONLY);
  if (!f) return false;
  uint8_t head[30];
  const int got = f.read(head, sizeof(head));
  const uint64_t size = f.fileSize64();
  f.close();
  return got > 0 && thumbnailWhole(head, static_cast<size_t>(got), size);
}

uint32_t ringMsNow() {
  return static_cast<uint32_t>(static_cast<uint64_t>(Output::get().ring().available()) * 1000 / (48000u * 4u));
}

// Sound is read from the card now: what the ring gate protects. A station plays from memory (CoverGate::guards()).
bool cardSoundPlays() {
  const Player& player = Player::get();
  return CoverGate::guards(player.playing(), player.source() == Source::Radio);
}

// A radio station's logo (radio/RadioDevice.cpp keeps them there), or 7a-14 a show's small picture fetched for
// Podcasts' Find (apps/podcasts/FindNet.cpp): both are made beside Wi-Fi and the earbud link.
// 7a-16: and the Library's Find (crossfade/library/CfFindBooks.cpp): a book's cover fitted whole (a book is taller
// than wide: cut to a square it would lose its title), made beside Wi-Fi and the earbuds as Find's pictures are.
// 7a-17: and Audiobooks' Find (apps/audiobooks/AudiobooksFind.cpp): archive.org's square tile of a LibriVox book.
bool isLogo(const CoverRef& ref) {
  return strncmp(ref.path, "/.crosspoint/radio/logos/", 25) == 0 ||
         strncmp(ref.path, "/.crosspoint/podcast-find/", 26) == 0 ||
         strncmp(ref.path, "/.crosspoint/book-find/", 23) == 0 ||
         strncmp(ref.path, "/.crosspoint/audiobook-find/", 28) == 0;
}

// 7a-15: a lean decode. Beside Wi-Fi and the earbud link about 11 KB of internal RAM is free, under the JPEG
// converter's 12 KB (7a-14: every Find cover was refused, "Not enough heap for JPEG decoder"). The pictures made
// there - logos, Find's pictures and the Podcasts lists' show covers (and an episode's own, under /podcasts) - are
// then decoded with every allocation in PSRAM (psram::Scope), keeping kLeanInternal free; with the usual floor
// free they are made as before.
constexpr size_t kUsualInternal = 20 * 1024;
constexpr size_t kLeanInternal = 8 * 1024;
// 7a-17: and the covers of audiobooks, which a download brings in beside Wi-Fi and the earbuds (the list shows a book
// once its first chapter is on the card).
bool leanMay(const CoverRef& ref) {
  return isLogo(ref) || strncmp(ref.path, "/podcasts/", 10) == 0 || strncmp(ref.path, "/audiobooks/", 12) == 0;
}

// Before a step that writes to the card: waits (the decoder task refills the ring meanwhile) until the ring is
// three quarters full, at most CoverGate::kMaxWaitMs. False: put off. No wait while a station plays.
bool ringReady(Work& w, const char* step) {
  if (g_gateOff) return true;
  uint32_t waited = 0;
  for (;;) {
    Output& out = Output::get();
    const auto d = CoverGate::decide(cardSoundPlays(), out.ring().available(), out.ringCapacity(), waited);
    if (d == CoverGate::Decision::Go) break;
    if (d == CoverGate::Decision::PutOff) {
      w.waitedMs += waited;
      w.putOff = true;
      w.putOffAt = step;
      return false;
    }
    delay(20);
    waited += 20;
    Player::get().tick();  // the next song is queued from there: it must not wait for this
  }
  if (waited >= 200) log::line("cover: waited %u ms for the audio ring before %s", static_cast<unsigned>(waited), step);
  w.waitedMs += waited;
  return true;
}

// The thumbnail is built here, not on the card: until c.9.10.2 the converters wrote the BMP to its file as they
// went, the header a byte at a time and then every row, each a hold of the card's lock on the main task for the
// length of the decode (hundreds of small writes). In PSRAM on the Picco (19 KB at 384 px).
class MemPrint final : public Print {
 public:
  explicit MemPrint(const size_t cap) : cap_(cap) {
#if CROSSFADE_AUDIO_USB
    buf_ = static_cast<uint8_t*>(heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
#endif
    if (!buf_) buf_ = static_cast<uint8_t*>(malloc(cap));
  }
  ~MemPrint() { free(buf_); }
  MemPrint(const MemPrint&) = delete;
  MemPrint& operator=(const MemPrint&) = delete;
  size_t write(const uint8_t b) override { return write(&b, 1); }
  size_t write(const uint8_t* p, const size_t n) override {
    if (!buf_ || len_ + n > cap_) {
      failed_ = true;
      return 0;
    }
    memcpy(buf_ + len_, p, n);
    len_ += n;
    return n;
  }
  bool ok() const { return buf_ && !failed_ && len_ > 0; }
  const uint8_t* data() const { return buf_; }
  size_t size() const { return len_; }

 private:
  uint8_t* buf_ = nullptr;
  size_t cap_;
  size_t len_ = 0;
  bool failed_ = false;
};

// Copies embedded picture bytes to a file the image decoders can open (they read a whole file by its positions).
// c.9.10.2: every piece written waits for the audio ring first.
bool extract(const CoverRef& ref, const char* tmp, Work& w) {
  if (ref.length == 0 || ref.length > kMaxEmbedded) return false;
  if (!ringReady(w, "copying the tags' picture")) return false;
  HalFile in = Storage.open(ref.path, O_RDONLY);
  if (!in || !in.seek64(ref.offset)) return false;
  HalFile out = Storage.open(tmp, O_WRONLY | O_CREAT | O_TRUNC);
  if (!out) return false;
  // c.9.3: in PSRAM on the Picco (the SD card copies through its own DMA buffer). c.9.10.2: 8 KB pieces there,
  // not 2 KB: a quarter of the writes for the same picture.
#if CROSSFADE_AUDIO_USB
  constexpr uint32_t kBufBytes = 8192;
  static uint8_t* const buf = [] {
    void* p = heap_caps_malloc(kBufBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return static_cast<uint8_t*>(p ? p : malloc(kBufBytes));
  }();
  if (!buf) return false;
#else
  constexpr uint32_t kBufBytes = 2048;
  static uint8_t buf[kBufBytes];
#endif
  uint32_t left = ref.length;
  while (left > 0) {
    const int n = in.read(buf, std::min<uint32_t>(left, kBufBytes));
    if (n <= 0) return false;
    if (left != ref.length && !ringReady(w, "copying the tags' picture")) return false;
    if (out.write(buf, n) != static_cast<size_t>(n)) return false;
    left -= static_cast<uint32_t>(n);
  }
  return true;
}

// c.9.9, for the log line when a picture is refused: its format, size and (JPEG) coding, read from its header.
void describe(const char* path, const CoverType type, char* out, const size_t cap) {
  snprintf(out, cap, "%s, header unreadable", type == CoverType::Png ? "PNG" : "JPEG");
  HalFile f = Storage.open(path, O_RDONLY);
  if (!f) return;
  uint8_t buf[256];
  int n = 0;
  int i = 0;
  uint32_t seen = 0;
  const auto get = [&]() -> int {
    if (i >= n) {
      if (seen > 256 * 1024) return -1;
      n = f.read(buf, sizeof(buf));
      i = 0;
      if (n <= 0) return -1;
    }
    seen++;
    return buf[i++];
  };
  if (type == CoverType::Png) {
    uint8_t h[29];
    for (uint8_t& b : h) {
      const int c = get();
      if (c < 0) return;
      b = static_cast<uint8_t>(c);
    }
    if (h[0] != 0x89 || h[1] != 'P' || h[2] != 'N' || h[3] != 'G') {
      snprintf(out, cap, "not a PNG file inside");
      return;
    }
    const unsigned w = (h[16] << 24) | (h[17] << 16) | (h[18] << 8) | h[19];
    const unsigned hh = (h[20] << 24) | (h[21] << 16) | (h[22] << 8) | h[23];
    snprintf(out, cap, "PNG %ux%u%s", w, hh, h[28] ? ", interlaced" : "");
    return;
  }
  if (get() != 0xFF || get() != 0xD8) {
    snprintf(out, cap, "not a JPEG file inside");
    return;
  }
  for (;;) {
    int c = get();
    if (c < 0) return;
    if (c != 0xFF) continue;
    int m = get();
    while (m == 0xFF) m = get();
    if (m < 0) return;
    if (m == 0x01 || (m >= 0xD0 && m <= 0xD8)) continue;  // no length
    if (m == 0xD9 || m == 0xDA) return;                   // end, or the scan with no frame header before it
    const int hi = get();
    const int lo = get();
    if (hi < 0 || lo < 0) return;
    const int len = (hi << 8) | lo;
    if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
      get();  // precision
      const int h1 = get(), h2 = get(), w1 = get(), w2 = get();
      if (w2 < 0) return;
      snprintf(out, cap, "JPEG %dx%d %s", (w1 << 8) | w2, (h1 << 8) | h2,
               m == 0xC2                ? "progressive"
               : m == 0xC0 || m == 0xC1 ? "baseline"
                                        : "lossless/arithmetic coding");
      return;
    }
    for (int k = 2; k < len; k++) {
      if (get() < 0) return;
    }
  }
}

// One picture made into the thumbnail at `outPath`: true, or false with what was refused in `why` (or w.putOff).
// ms[3]: the time spent copying the tags' picture, decoding, and writing the thumbnail.
bool make(const CoverRef& ref, const int size, const char* outPath, char* why, const size_t whyCap, Work& w,
          uint32_t ms[3]) {
  char tmpImage[64];
  snprintf(tmpImage, sizeof(tmpImage), "%s/source.tmp", kDir);
  const bool embedded = ref.length > 0;
  const char* source = ref.path;
  why[0] = '\0';
  if (embedded) {
    const unsigned long t = millis();
    const bool copied = extract(ref, tmpImage, w);
    ms[0] += millis() - t;
    if (!copied) {
      // Put off: the half-written copy stays (the next attempt writes over it) rather than another card write now.
      if (w.putOff) return false;
      Storage.remove(tmpImage);
      snprintf(why, whyCap, "tags' picture (%lu bytes) unreadable%s", static_cast<unsigned long>(ref.length),
               ref.length > kMaxEmbedded ? ", over 4 MB" : "");
      return false;
    }
    source = tmpImage;
  }
  // A 1-bit BMP: 62 bytes of header, rows padded to 4 bytes; with room to spare.
  MemPrint bmp(2048 + static_cast<size_t>((size + 31) / 32 * 4) * size);
  bool ok = false;
  {
    const unsigned long t = millis();
    HalFile in = Storage.open(source, O_RDONLY);
    if (in) {
      // 7a-15: a lean decode takes all its memory from PSRAM (the scope), and the JPEG converter is told so.
      std::optional<psram::Scope> psramFirst;
      if (w.leanReserve) psramFirst.emplace();
      const size_t reserve = w.leanReserve;
      // A station's logo is fitted whole: a wide one cut to a square loses its name, and the cut
      // picture (311 x 150 for Capital FM's) did not fit the buffer below either.
      if (isLogo(ref)) {
        ok = ref.type == CoverType::Png ? PngToBmpConverter::pngFileTo1BitBmpStreamFit(in, bmp, size, size)
                                        : JpegToBmpConverter::jpegFileTo1BitBmpStreamFit(in, bmp, size, size, reserve);
      } else {
        ok = ref.type == CoverType::Png
                 ? PngToBmpConverter::pngFileTo1BitBmpStreamWithSize(in, bmp, size, size)
                 : JpegToBmpConverter::jpegFileTo1BitBmpStreamScaled(in, bmp, size, size, reserve);
      }
    }
    ok = ok && bmp.ok();
    ms[1] += millis() - t;
  }
  if (!ok) {
    char shape[80];
    describe(source, ref.type, shape, sizeof(shape));
    int pw = 0;
    int ph = 0;
    const bool sized = sscanf(shape, "%*s %dx%d", &pw, &ph) == 2;
    const char* file = strrchr(ref.path, '/');
    snprintf(why, whyCap, "%s (%s): %s",
             embedded ? "tags' picture"
             : file   ? file + 1
                      : ref.path,
             shape,
             sized && (pw > kMaxW || ph > kMaxH) && ref.type == CoverType::Png
                 ? "picture too large (over the decoder's 2048x3072)"
                 : strncmp(shape, "not a ", 6) == 0 ? "unsupported format"
                                                    : "decode failed, see [JPG]/[PNG]");
  }
  if (embedded) {
    Work cleanup;  // waits for the ring too, but the copy goes whatever comes of the wait
    ringReady(cleanup, "removing the picture's copy");
    w.waitedMs += cleanup.waitedMs;
    Storage.remove(tmpImage);
  }
  if (!ok) return false;
  // The thumbnail to the card: a new file, 4 KB pieces, each begun only with the ring ready; then its name.
  const unsigned long t = millis();
  char tmpOut[96];
  snprintf(tmpOut, sizeof(tmpOut), "%s.tmp", outPath);
  bool written = ringReady(w, "writing the thumbnail");
  if (written) {
    HalFile out = Storage.open(tmpOut, O_WRONLY | O_CREAT | O_TRUNC);
    written = static_cast<bool>(out);
    constexpr size_t kPiece = 4096;
    for (size_t at = 0; written && at < bmp.size(); at += kPiece) {
      const size_t n = std::min(kPiece, bmp.size() - at);
      written = (at == 0 || ringReady(w, "writing the thumbnail")) && out.write(bmp.data() + at, n) == n;
    }
  }
  // A thumbnail that was not whole is still there under the name (thumbnail()): it goes first.
  if (written) {
    written = ringReady(w, "naming the thumbnail") && (!Storage.exists(outPath) || Storage.remove(outPath)) &&
              Storage.rename(tmpOut, outPath);
  }
  ms[2] += millis() - t;
  if (!written) {
    if (!w.putOff) {
      Storage.remove(tmpOut);
      snprintf(why, whyCap, "the thumbnail could not be written to the card");
    }
    return false;
  }
  return true;
}

// Enough memory to decode a picture now? The image decoders take their working memory from PSRAM and some from
// internal RAM; a decode that runs out part-way fails like a bad picture would. why: what was short.
bool decoderMemoryOk(char* why = nullptr, const size_t whyCap = 0, const size_t minInternal = 0) {
  const size_t kMinInternal = minInternal ? minInternal : 20 * 1024;
  constexpr size_t kMinPsram = 64 * 1024;
  const size_t internalFree = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  const size_t psramFree = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
  if (internalFree >= kMinInternal && psramFree >= kMinPsram) return true;
  if (why && whyCap) {
    snprintf(why, whyCap, "internal RAM %u free (needs %u), PSRAM %u free (needs %u)",
             static_cast<unsigned>(internalFree), static_cast<unsigned>(kMinInternal), static_cast<unsigned>(psramFree),
             static_cast<unsigned>(kMinPsram));
  }
  return false;
}

}  // namespace

bool wasPutOff() { return g_putOff; }

namespace {
uint32_t g_stepEndMs = 0;
bool g_heldBack = false;
}  // namespace

bool pacedNow(const bool pageCover) {
  const Player& player = Player::get();
  const uint32_t strain = sinceStrainMs();
  if (!radio::handoff::coverMayGo(player.playing(), player.source() == Source::Radio, pageCover, strain,
                                  static_cast<uint32_t>(millis()) - g_stepEndMs)) {
    if (player.playing() && strain < radio::handoff::kCoverStrainQuietMs && !g_heldBack) {
      g_heldBack = true;
      log::line("covers held back: the sound strained %lu ms ago (a slow decode chunk or late earbud frames)",
                static_cast<unsigned long>(strain));
    }
    return false;
  }
  if (strain >= radio::handoff::kCoverStrainQuietMs) g_heldBack = false;
  return true;
}

void stepDone(const char* what, const uint32_t ms) {
  g_stepEndMs = static_cast<uint32_t>(millis());
  if (Player::get().playing()) {
    log::line("cover beside the sound: %s in %lu ms; the next %s", what, static_cast<unsigned long>(ms),
              Player::get().source() == Source::Radio ? "when the station's sound in hand allows a borrow"
                                                      : "in 4 s at the earliest");
  }
}

bool cardWorkAllowed(uint32_t* ringMs, uint32_t* needMs) {
  Output& out = Output::get();
  if (ringMs) *ringMs = ringMsNow();
  if (needMs) *needMs = CoverGate::gateBytes(out.ringCapacity()) / (48u * 4u);
  return CoverGate::open(cardSoundPlays(), out.ring().available(), out.ringCapacity());
}

bool thumbnail(const CoverRef& ref, const int size, char* outPath, const size_t cap, const bool create,
               const size_t minInternal) {
  g_putOff = false;
  if (!ref.valid()) return false;
  struct GateOff {
    explicit GateOff(const bool off) { g_gateOff = off; }
    ~GateOff() { g_gateOff = false; }
  } gateOff(minInternal != 0);
  snprintf(outPath, cap, "%s/%08lx_%d.bmp", kDir, static_cast<unsigned long>(keyOf(ref)), size);
  // 6q: one that is not whole (its header without its rows) counts as missing, and is made again over it.
  if (Storage.exists(outPath)) {
    if (onCardWhole(outPath)) return true;
    log::line("cover: %s on the card is not whole: made again", outPath);
  }
  // The mark's suffix (kFailMark) moves on when a build can make pictures an earlier one refused: the marks of
  // earlier builds are not honoured, so each such picture is tried once more.
  char failMark[80];
  snprintf(failMark, sizeof(failMark), "%s/%08lx%s", kDir, static_cast<unsigned long>(keyOf(ref)), kFailMark);
  if (!create || Storage.exists(failMark)) return false;
  // Too little memory now is not the picture's fault: no mark, so it is tried again when the screen next opens.
  char memWhy[112];
  // A logo is small and its decoders work from PSRAM: Home may make one while the station plays (about 13 KB free).
  // 7a-15: so may Find's pictures and the podcasts' show covers (leanMay()).
  const size_t need = minInternal ? minInternal : leanMay(ref) ? kLeanInternal : 0;
  if (!decoderMemoryOk(memWhy, sizeof(memWhy), need)) {
    log::line("cover: not made now for %s: %s", ref.path, memWhy);
    return false;
  }
  if (!Storage.exists(kDir)) Storage.mkdir(kDir);
  const unsigned long t0 = millis();
  Work w;
  const size_t internalAtStart = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  if (leanMay(ref) && internalAtStart < kUsualInternal) w.leanReserve = need;
  uint32_t ms[3] = {0, 0, 0};
  char why[240];
  bool ok = make(ref, size, outPath, why, sizeof(why), w, ms);
  // 7a-15: not for a logo: its "folder" holds the other stations' logos (7a-11: one refused for memory was shown with
  // another station's).
  if (!ok && !w.putOff && ref.length > 0 && !isLogo(ref)) {
    // The picture in the tags was refused: the folder's own picture, if it has one.
    CoverRef alt;
    const size_t used = strlen(why);
    if (folderImage(ref.path, alt)) {
      char altWhy[200];
      ok = make(alt, size, outPath, altWhy, sizeof(altWhy), w, ms);
      if (ok) {
        log::line("cover: %s refused (%s); folder's %s used", ref.path, why, strrchr(alt.path, '/') + 1);
      } else {
        snprintf(why + used, sizeof(why) - used, "; then %s", altWhy);
      }
    } else {
      snprintf(why + used, sizeof(why) - used, "; no .jpg/.png in its folder");
    }
  }
  if (!ok && w.putOff) {
    // The ring did not refill: no mark, tried again later. (Nothing was written since the ring was last ready.)
    g_putOff = true;
    log::line("cover: put off for %s: the audio ring stayed under %u ms for %u ms before %s (ring %u ms now)", ref.path,
              static_cast<unsigned>(CoverGate::gateBytes(Output::get().ringCapacity()) / (48u * 4u)),
              static_cast<unsigned>(CoverGate::kMaxWaitMs), w.putOffAt, static_cast<unsigned>(ringMsNow()));
    return false;
  }
  if (!ok) {
    // Remembered only when memory was not the reason (it may have run short during the decode).
    const bool memoryNow = decoderMemoryOk();
    if (memoryNow) {
      // The mark holds why, for whyNone(): the next screens say it without trying the picture again.
      HalFile mark = Storage.open(failMark, O_WRONLY | O_CREAT | O_TRUNC);
      if (mark) {
        mark.write(reinterpret_cast<const uint8_t*>(why), strlen(why));
        mark.close();
      }
    }
    log::line("cover: none for %s: %s%s", ref.path, why, memoryNow ? "" : " (memory short: retried later)");
    return false;
  }
  // The parts, to find where a slow one goes: copying the tags' picture to a file, decoding, writing the thumbnail.
  char lean[64] = "";
  if (w.leanReserve) {
    snprintf(lean, sizeof(lean), "; decoded from PSRAM, internal RAM %u free", static_cast<unsigned>(internalAtStart));
  }
  log::line(
      "cover %dpx made in %lu ms (picture copied %lu, decoded %lu, written %lu; %lu of it waiting for the ring%s)",
      size, millis() - t0, static_cast<unsigned long>(ms[0]), static_cast<unsigned long>(ms[1]),
      static_cast<unsigned long>(ms[2]), static_cast<unsigned long>(w.waitedMs), lean);
  return true;
}

void whyNone(const CoverRef& ref, char* out, const size_t cap) {
  if (cap == 0) return;
  if (!ref.valid()) {
    snprintf(out, cap, "no embedded picture and no folder image found");
    return;
  }
  char failMark[80];
  snprintf(failMark, sizeof(failMark), "%s/%08lx%s", kDir, static_cast<unsigned long>(keyOf(ref)), kFailMark);
  if (Storage.exists(failMark)) {
    char why[200] = "";
    HalFile mark = Storage.open(failMark, O_RDONLY);
    if (mark) {
      const int n = mark.read(reinterpret_cast<uint8_t*>(why), sizeof(why) - 1);
      why[n > 0 ? n : 0] = '\0';
      mark.close();
    }
    snprintf(out, cap, "%s", why[0] ? why : "refused earlier (decode failed; the reason was logged then)");
    return;
  }
  char memWhy[112];
  if (!decoderMemoryOk(memWhy, sizeof(memWhy), leanMay(ref) ? kLeanInternal : 0)) {
    snprintf(out, cap, "out of memory for the decoder: %s", memWhy);
    return;
  }
  snprintf(out, cap, g_putOff ? "put off while sound plays (the audio ring was low)" : "not made yet");
}

void logNone(const char* screen, const CoverRef& ref, const char* trackPath) {
  // Once per screen and item.
  uint32_t key = keyOf(ref) * 31u + static_cast<uint32_t>(screen[0]);
  for (const char* p = trackPath; p && *p; ++p) key = key * 16777619u ^ static_cast<uint8_t>(*p);
  static uint32_t logged[2] = {0, 0};
  uint32_t& last = logged[screen[0] == 's' ? 0 : 1];
  if (last == key) return;
  char why[240];
  whyNone(ref, why, sizeof(why));
  // "Not made yet" is a cover on its way, not a missing one: said when it fails or arrives.
  if (strcmp(why, "not made yet") == 0) return;
  last = key;
  // The track's kind of file, not its path.
  const char* slash = trackPath ? strrchr(trackPath, '/') : nullptr;
  const char* dot = trackPath ? strrchr(trackPath, '.') : nullptr;
  const char* ext = dot && (!slash || dot > slash) && strlen(dot) <= 6 ? dot : "(folder)";
  log::line("cover: none shown on the %s screen for a %s item: %s", screen, ext, why);
}

}  // namespace audio::cover

#endif  // CROSSFADE_AUDIO
