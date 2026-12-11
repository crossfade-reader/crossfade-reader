// Build 6: a coordinated set's encrypted SIRK (CSIS 1.0.1 section 4: AES-CMAC, s1, k1, sef / sdf). A set member may
// hand out its Set Identity Resolving Key encrypted with the link's key (SIRK type 0x00); the reader needs the plain
// key to find the member's partner by its RSI. Pure code, host-tested against RFC 4493 and CSIS 1.0.1 Appendix A.2
// (test/leaudio_radio/capabilities_test.cpp). Nothing here ever prints a key.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "cis_pure.h"  // aes128_encrypt

namespace lcsis {

// AES-CMAC (RFC 4493). Key, message and MAC as octet streams (most significant octet first).
inline void cmac_dbl(const uint8_t in[16], uint8_t out[16]) {
  const uint8_t carry = in[0] & 0x80;
  for (int i = 0; i < 15; i++) out[i] = (uint8_t)((in[i] << 1) | (in[i + 1] >> 7));
  out[15] = (uint8_t)((in[15] << 1) ^ (carry ? 0x87 : 0));
}

inline void aes_cmac(const uint8_t key[16], const uint8_t* msg, size_t len, uint8_t mac[16]) {
  uint8_t zero[16] = {0}, l[16], k1[16], k2[16];
  aes128_encrypt(key, zero, l);
  cmac_dbl(l, k1);
  cmac_dbl(k1, k2);
  const size_t blocks = len ? (len + 15) / 16 : 1;
  const bool whole = len && len % 16 == 0;
  uint8_t x[16] = {0}, y[16];
  for (size_t b = 0; b + 1 < blocks; b++) {
    for (int i = 0; i < 16; i++) y[i] = (uint8_t)(x[i] ^ msg[16 * b + i]);
    aes128_encrypt(key, y, x);
  }
  uint8_t last[16] = {0};
  const size_t rest = len - 16 * (blocks - 1);
  if (rest) memcpy(last, msg + 16 * (blocks - 1), rest);
  if (!whole) last[rest] = 0x80;
  for (int i = 0; i < 16; i++) y[i] = (uint8_t)(x[i] ^ last[i] ^ (whole ? k1[i] : k2[i]));
  aes128_encrypt(key, y, mac);
}

// s1(M) = AES-CMAC_ZERO(M)
inline void s1(const uint8_t* m, size_t len, uint8_t out[16]) {
  const uint8_t zero[16] = {0};
  aes_cmac(zero, m, len, out);
}

// k1(N, SALT, P) = AES-CMAC_T(P), T = AES-CMAC_SALT(N). N: 16 octets, most significant first.
inline void k1(const uint8_t n[16], const uint8_t salt[16], const uint8_t* p, size_t plen, uint8_t out[16]) {
  uint8_t t[16];
  aes_cmac(salt, n, 16, t);
  aes_cmac(t, p, plen, out);
}

// sef(K, SIRK) = k1(K, s1("SIRKenc"), "csis") ^ SIRK, and sdf is the same operation. All three most significant
// octet first.
inline void sef_mso(const uint8_t k[16], const uint8_t in[16], uint8_t out[16]) {
  uint8_t salt[16], mask[16];
  s1((const uint8_t*)"SIRKenc", 7, salt);
  k1(k, salt, (const uint8_t*)"csis", 4, mask);
  for (int i = 0; i < 16; i++) out[i] = (uint8_t)(in[i] ^ mask[i]);
}

// The same with everything least significant octet first: the SIRK as it is read over GATT, the LTK as the host's
// bond store keeps it (HCI order). A key shorter than 16 octets is used as stored (its upper octets zero).
inline void sirk_decrypt_le(const uint8_t ltk_le[16], const uint8_t enc_le[16], uint8_t sirk_le[16]) {
  uint8_t k[16], in[16], out[16];
  for (int i = 0; i < 16; i++) {
    k[i] = ltk_le[15 - i];
    in[i] = enc_le[15 - i];
  }
  sef_mso(k, in, out);
  for (int i = 0; i < 16; i++) sirk_le[i] = out[15 - i];
}

}  // namespace lcsis
