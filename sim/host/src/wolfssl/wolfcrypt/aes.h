#pragma once
// Host stub of the wolfSSL AES-GCM calls BookKey.cpp makes. Always fails: the simulator has no protected books.
#include <cstdint>
typedef unsigned char byte;
typedef unsigned int word32;
struct Aes { int unused; };
#define INVALID_DEVID (-2)
inline int wc_AesInit(Aes*, void*, int) { return -1; }
inline void wc_AesFree(Aes*) {}
inline int wc_AesGcmSetKey(Aes*, const byte*, word32) { return -1; }
inline int wc_AesGcmEncrypt(Aes*, byte*, const byte*, word32, const byte*, word32, byte*, word32, const byte*, word32) { return -1; }
inline int wc_AesGcmDecrypt(Aes*, byte*, const byte*, word32, const byte*, word32, const byte*, word32, const byte*, word32) { return -1; }
