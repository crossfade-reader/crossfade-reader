#include "TlsProbe.h"

#include "RadioTypes.h"

#if CF_RADIO

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <wolfssl/wolfcrypt/settings.h>
#include <wolfssl/ssl.h>
#if CF_TLS_PROBE_WRAPS
#include <wolfssl/internal.h>
#endif

#include <atomic>
#include <cstdio>

namespace radio::tlsprobe {
namespace {

// The attempt armed now, and the task it was begun on (the wraps run on that task: SecureClient::connect()).
std::atomic<Attempt*> g_armed{nullptr};
std::atomic<void*> g_task{nullptr};

Attempt* armedHere() {
  Attempt* a = g_armed.load();
  return a && g_task.load() == xTaskGetCurrentTaskHandle() ? a : nullptr;
}

uint32_t freeNow() { return static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)); }

void take(Attempt& a, const uint32_t v) {
  if (a.lowest == 0 || v < a.lowest) a.lowest = v;
}

}  // namespace

void begin(Attempt& a) {
  a = Attempt{};
  a.t0 = millis();
  a.freeBefore = freeNow();
  a.largestBefore = static_cast<uint32_t>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  a.lowest = a.freeBefore;
  // The heap's own low mark from here: a dip between two of the samples below is seen too. Another user of it (none
  // in this firmware) leaves it to the samples.
  a.lowestWhole = heap_caps_monitor_local_minimum_free_size_start() == ESP_OK;
  g_task.store(xTaskGetCurrentTaskHandle());
  g_armed.store(&a);
}

void sample(Attempt& a) { take(a, freeNow()); }

void end(Attempt& a) {
  g_armed.store(nullptr);
  g_task.store(nullptr);
  a.endMs = millis() - a.t0;
  if (a.lowestWhole) {
    take(a, static_cast<uint32_t>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)));
    heap_caps_monitor_local_minimum_free_size_stop();
  }
  take(a, freeNow());
}

const char* reached(const Attempt& a) {
#if CF_TLS_PROBE_WRAPS
  if (a.steps == 0) return a.tcpMs ? "the handshake not begun" : "no TCP connection";
  switch (a.serverState) {
    case NULL_STATE:
      return a.connectState >= CLIENT_HELLO_SENT ? "no answer to the client's hello" : "the client's hello not sent";
    case SERVER_HELLOVERIFYREQUEST_COMPLETE:
    case SERVER_HELLO_RETRY_REQUEST_COMPLETE:
      return "the server's hello retry";
    case SERVER_HELLO_COMPLETE:
      return "the server's hello";
    case SERVER_ENCRYPTED_EXTENSIONS_COMPLETE:
      return "the encrypted extensions";
    case SERVER_CERT_COMPLETE:
      return "the server's certificate";
    case SERVER_CERT_VERIFY_COMPLETE:
      return "the certificate's proof";
    case SERVER_KEYEXCHANGE_COMPLETE:
      return "the server's key exchange";
    case SERVER_HELLODONE_COMPLETE:
      return "the server's hello done";
    case SERVER_CHANGECIPHERSPEC_COMPLETE:
      return "the server's cipher change";
    case SERVER_FINISHED_COMPLETE:
      return "the server's finished";
    default:
      return "a later step";
  }
#else
  return a.tcpMs ? "the handshake" : "the TCP connect";
#endif
}

void errorText(const int error, char* out, const size_t cap) {
  if (cap == 0) return;
  out[0] = '\0';
  if (error == 0) return;
  wolfSSL_ERR_error_string_n(static_cast<unsigned long>(error), out, static_cast<unsigned long>(cap));
}

}  // namespace radio::tlsprobe

#if CF_TLS_PROBE_WRAPS
// ---- wolfSSL, at run time (-Wl,--wrap=wolfSSL_connect,--wrap=wolfSSL_CTX_new in the picco env) ----
// Calls from freeink::SecureClient (a library object of its own) go through these; wolfSSL's calls within itself do
// not. Each passes straight on, noting what it saw for the attempt armed on this task.
extern "C" WOLFSSL_CTX* __real_wolfSSL_CTX_new(WOLFSSL_METHOD* method);
extern "C" WOLFSSL_CTX* __wrap_wolfSSL_CTX_new(WOLFSSL_METHOD* method) {
  // SecureClient makes its context right after its TCP connect is up.
  if (radio::tlsprobe::Attempt* a = radio::tlsprobe::armedHere()) {
    a->tcpConnects++;
    if (a->tcpMs == 0) a->tcpMs = millis() - a->t0;
    radio::tlsprobe::sample(*a);
  }
  return __real_wolfSSL_CTX_new(method);
}

extern "C" int __real_wolfSSL_connect(WOLFSSL* ssl);
extern "C" int __wrap_wolfSSL_connect(WOLFSSL* ssl) {
  radio::tlsprobe::Attempt* a = radio::tlsprobe::armedHere();
  if (a && a->steps == 0) a->helloMs = millis() - a->t0;
  const int ret = __real_wolfSSL_connect(ssl);
  if (a && ssl) {
    a->steps++;
    a->serverState = ssl->options.serverState;
    a->connectState = ssl->options.connectState;
    if (ret == WOLFSSL_SUCCESS) {
      snprintf(a->version, sizeof(a->version), "%s", wolfSSL_get_version(ssl));
    } else {
      const int err = wolfSSL_get_error(ssl, ret);
      if (err != WOLFSSL_ERROR_WANT_READ && err != WOLFSSL_ERROR_WANT_WRITE) a->error = err;
    }
    radio::tlsprobe::sample(*a);
  }
  return ret;
}
#endif

#endif  // CF_RADIO
