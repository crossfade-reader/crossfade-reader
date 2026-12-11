#pragma once

#include <HalStorage.h>

class Print;
class ZipFile;

class JpegToBmpConverter {
  static bool jpegFileToBmpStreamInternal(HalFile& jpegFile, Print& bmpOut, int targetWidth, int targetHeight,
                                          bool oneBit, bool crop = true, bool originalThresholds = false,
                                          bool scaledDecode = false);

 public:
  static bool jpegFileToBmpStream(HalFile& jpegFile, Print& bmpOut, bool crop = true, bool originalThresholds = false);
  // Convert to 1-bit BMP (black and white only, no grays) for fast home screen rendering
  static bool jpegFileTo1BitBmpStreamWithSize(HalFile& jpegFile, Print& bmpOut, int targetMaxWidth,
                                              int targetMaxHeight);
  // The same for small thumbnails (CrossFade's audio covers): a baseline JPEG is decoded at 1/2, 1/4 or 1/8 of its
  // size (JPEGDEC's own scaling) when that still covers the target, so a 3000 x 3000 podcast picture, over the
  // 2048 x 3072 limit, is decoded at 750 x 750 instead of refused (and faster).
  static bool jpegFileTo1BitBmpStreamScaled(HalFile& jpegFile, Print& bmpOut, int targetMaxWidth, int targetMaxHeight);
};
