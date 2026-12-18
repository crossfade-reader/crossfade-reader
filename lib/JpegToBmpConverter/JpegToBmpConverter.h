#pragma once

#include <HalStorage.h>

#include <cstddef>

class Print;
class ZipFile;

class JpegToBmpConverter {
  static bool jpegFileToBmpStreamInternal(HalFile& jpegFile, Print& bmpOut, int targetWidth, int targetHeight,
                                          bool oneBit, bool crop = true, bool originalThresholds = false,
                                          bool scaledDecode = false, size_t internalReserve = 0);

 public:
  static bool jpegFileToBmpStream(HalFile& jpegFile, Print& bmpOut, bool crop = true, bool originalThresholds = false);
  // Convert to 1-bit BMP (black and white only, no grays) for fast home screen rendering
  static bool jpegFileTo1BitBmpStreamWithSize(HalFile& jpegFile, Print& bmpOut, int targetMaxWidth,
                                              int targetMaxHeight);
  // The same for small thumbnails (CrossFade's audio covers): a baseline JPEG is decoded at 1/2, 1/4 or 1/8 of its
  // size (JPEGDEC's own scaling) when that still covers the target, so a 3000 x 3000 podcast picture, over the
  // 2048 x 3072 limit, is decoded at 750 x 750 instead of refused (and faster).
  // 7a-15, internalReserve (both below): 0 keeps the usual memory rule (12 KB of internal RAM beside PSRAM, else
  // 53 KB). Otherwise the caller has every allocation of this decode come from PSRAM (a psram::Scope held around the
  // call: the decoder, its row buffers, the ditherer), and only that much internal RAM must be free.
  static bool jpegFileTo1BitBmpStreamScaled(HalFile& jpegFile, Print& bmpOut, int targetMaxWidth, int targetMaxHeight,
                                            size_t internalReserve = 0);
  // 7a-5: the whole picture inside the target (a wide station logo is not cut at its sides): the output is at most
  // targetMaxWidth x targetMaxHeight and keeps the picture's shape.
  static bool jpegFileTo1BitBmpStreamFit(HalFile& jpegFile, Print& bmpOut, int targetMaxWidth, int targetMaxHeight,
                                         size_t internalReserve = 0);
};
