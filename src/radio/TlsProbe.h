#pragma once

#include <cstddef>
#include <cstdint>

// 7a-18: what one secure connection of the radio's network code went through, for its log line (RadioDevice.cpp
// Http::get()). With Find's requests to Apple's hosts failing "in 9010 ms" while a card song played, and nothing to
// say which step had stalled, every attempt now says: the name's look-up, the TCP connect and the handshake each with
// its time, how far the handshake got (what the server had sent: hello, certificate, ... finished), wolfSSL's own
// error and its words when it failed, and the lowest internal RAM while it ran.
//
// The handshake's steps come from wolfSSL itself: the radio's builds link with -Wl,--wrap=wolfSSL_connect and
// --wrap=wolfSSL_CTX_new (CF_TLS_PROBE_WRAPS, the picco env); the wraps note the step of the attempt begun on the
// same task and pass every call straight on. Without them the log has the times and the memory only. CF_RADIO builds.
namespace radio::tlsprobe {

struct Attempt {
  uint32_t t0 = 0;           // millis() at begin()
  uint32_t dnsMs = 0;        // the name looked up (from t0)
  uint32_t tcpMs = 0;        // the TCP connect done (from t0); 0: it never was
  uint32_t helloMs = 0;      // the handshake's first step (from t0)
  uint32_t endMs = 0;        // end() (from t0)
  int tcpConnects = 0;       // 2: the TLS 1.2 retry ran (freeink::SecureClient)
  int steps = 0;             // wolfSSL_connect() calls: one per round trip the handshake waited on
  int error = 0;             // wolfSSL's error at the step that failed (0: none failed)
  uint8_t serverState = 0;   // what the server had sent (wolfSSL's serverState)
  uint8_t connectState = 0;  // where the client was (wolfSSL's connectState)
  char version[12] = "";     // "TLSv1.3", once up
  uint32_t freeBefore = 0;
  uint32_t largestBefore = 0;
  uint32_t lowest = 0;       // the lowest internal RAM free while it ran
  bool lowestWhole = false;  // lowest is the heap's own low mark over the attempt (not samples)
};

// Arms the wraps for the calling task and starts the heap's low mark. One attempt at a time (under the radio's lease).
void begin(Attempt& a);
// A moment of the attempt (the caller's waits): its free internal RAM taken into the lowest.
void sample(Attempt& a);
void end(Attempt& a);

// How far the handshake got, in a few words ("no answer to the client's hello", "server hello", "certificate", ...).
const char* reached(const Attempt& a);
// wolfSSL's words for its error code ("" when it has none).
void errorText(int error, char* out, size_t cap);

}  // namespace radio::tlsprobe
