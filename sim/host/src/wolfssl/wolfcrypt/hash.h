#pragma once
#include "aes.h"
inline int wc_Sha256Hash(const byte* in, word32 len, byte* out) {
  for (word32 i = 0; i < 32; i++) out[i] = i < len ? in[i] : 0;
  return 0;
}
