#pragma once
#include <HalStorage.h>

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

/**
 * HTTP client utility for fetching content and downloading files. Built on
 * esp_http_client: https is verified against the CA bundle, plain http is
 * used for local servers (transport is chosen from the URL scheme).
 */
class HttpDownloader {
 public:
  using ProgressCallback = std::function<void(size_t downloaded, size_t total)>;
  // Called with each body chunk as it arrives; return false to abort. Lets a
  // streaming parser consume the response without buffering the whole body.
  using DataCallback = std::function<bool(const uint8_t* data, size_t len)>;

  enum DownloadError {
    OK = 0,
    HTTP_ERROR,
    FILE_ERROR,
    ABORTED,
    UNAUTHORIZED,  // 401/403: callers holding a refreshable credential can retry
  };

  // Pre-flight floor for starting a TLS transfer. Below this the session or
  // its ~17KB record buffer fails mid-stream (wolfSSL MEMORY_E) -- or an
  // interior allocation abort()s the device. Callers should check before
  // downloadToFile() and fail into their error UI instead.
  static constexpr uint32_t MIN_TLS_FREE_HEAP = 40000;
  static constexpr uint32_t MIN_TLS_MAX_ALLOC = 20000;

  using Header = std::pair<std::string, std::string>;

  /**
   * While one of these is alive, every log line here names an address by its
   * scheme and host only. For addresses that are a secret in themselves or
   * may carry one (a calendar's private address, podcast feeds and episodes,
   * OPDS catalogs). Outside it a user name and password in an address are
   * still left out.
   */
  struct PrivateAddresses {
    PrivateAddresses();
    ~PrivateAddresses();
    PrivateAddresses(const PrivateAddresses&) = delete;
    PrivateAddresses& operator=(const PrivateAddresses&) = delete;
  };

  /**
   * While one of these is alive, every request here sends `agent` as its
   * User-Agent instead of the firmware's default (CrossPoint's, which OPDS
   * servers, plug-in hubs and the like may know the device by). For a
   * product's own services: CrossFade's weather, calendars, podcasts and
   * update checks identify as CrossFade. The string must outlive the object.
   */
  struct AgentOverride {
    explicit AgentOverride(const char* agent);
    ~AgentOverride();
    AgentOverride(const AgentOverride&) = delete;
    AgentOverride& operator=(const AgentOverride&) = delete;

   private:
    const char* previous_;
  };

  /**
   * 7b2: while one of these is alive, the transfers here also stop when
   * stop(context) says so, asked as they wait and read (at most every 50 ms;
   * it may read the screen's input). A stop is reported as a cancel. Main
   * task; one at a time.
   */
  struct StopPoll {
    StopPoll(bool (*stop)(void* context), void* context);
    ~StopPoll();
    StopPoll(const StopPoll&) = delete;
    StopPoll& operator=(const StopPoll&) = delete;
  };

  /** An address as this class's own log lines show it (see PrivateAddresses). */
  static std::string addressForLog(const std::string& url);

  /**
   * HTTP status of the last request, or 0 when it never got a response (DNS,
   * connect, TLS, timeout). fetchUrl() returns only success or failure; this
   * lets a caller tell a dead server from a catalog that wants a password.
   * Not thread-safe by design: one fetch runs at a time.
   */
  static int lastStatus();

  /**
   * True when the last answer came from a different origin (scheme, host or
   * port) than the URL asked for, after a redirect. Credentials are withheld
   * from such a hop, so a 401 there is not a wrong password.
   */
  static bool lastAnswerRedirected();

  /**
   * Stream the response body to onData as it arrives, without buffering it.
   */
  static bool fetchUrl(const std::string& url, const DataCallback& onData, const std::string& username = "",
                       const std::string& password = "", const std::vector<Header>& headers = {});

  /**
   * Authentication and response inspection options for fetchUrl/postForm.
   * `bearer`, when set, sends "Authorization: Bearer <token>" and overrides
   * Basic credentials. `statusOut` receives the final HTTP status (0 when the
   * request never reached a response). `captureErrorBody` also streams a 401
   * response body to the callback — OPDS authentication documents are served
   * as 401 bodies.
   */
  struct FetchOptions {
    std::string username;
    std::string password;
    std::string bearer;
    // Accept header for content negotiation (e.g. preferring OPDS 2.0 JSON
    // from servers that also speak Atom); empty sends none.
    std::string accept;
    // Accept-Language header, so servers that localize the catalog return it
    // in the reader's UI language; empty sends none.
    std::string acceptLanguage;
    // Extra headers (per-server custom headers), sent to the starting origin only.
    std::vector<Header> headers;
    int* statusOut = nullptr;
    std::string* wwwAuthenticateOut = nullptr;
    bool captureErrorBody = false;
  };

  static bool fetchUrl(const std::string& url, const DataCallback& onData, const FetchOptions& options);

  /**
   * POST an application/x-www-form-urlencoded body (e.g. an OAuth token
   * request) and collect the response body (any status) into outResponse,
   * capped at a few KB. Returns true when the response status is 2xx.
   */
  static bool postForm(const std::string& url, const std::string& formBody, std::string& outResponse,
                       int* statusOut = nullptr);

  /**
   * Download a file to the SD card with optional credentials. `headers` are
   * added to the request (e.g. a Bearer Authorization), alongside any Basic
   * auth derived from username/password.
   *
   * downgradeRedirectsToHttp rewrites followed redirect targets from https to
   * http so the bulk transfer skips a second TLS session (and its ~17KB record
   * buffer — the OOM site on low-heap C3 boards).
   */
  static DownloadError downloadToFile(const std::string& url, const std::string& destPath,
                                      ProgressCallback progress = nullptr, const bool* cancelFlag = nullptr,
                                      const std::string& username = "", const std::string& password = "",
                                      const std::vector<Header>& headers = {}, bool downgradeRedirectsToHttp = false);

  /**
   * POST a body (e.g. an LCP license to the fulfillment service) and stream
   * the response to the SD card, staged through "<dest>.part" like
   * downloadToFile. Single attempt, no redirects or Range resume: the
   * endpoint is ours and answers directly.
   */
#if CROSSFADE_AUDIO
  /**
   * Like downloadToFile, but an unfinished "<dest>.part" from an earlier try is
   * kept and continued with a Range request (a server that ignores the Range
   * starts it again from byte 0). A failure or a cancel keeps the .part for the
   * next try. For podcast episodes (tens of MB over Wi-Fi that may drop).
   */
  static DownloadError downloadToFileResumable(const std::string& url, const std::string& destPath,
                                               ProgressCallback progress = nullptr, const bool* cancelFlag = nullptr);
#endif

  static DownloadError postToFile(const std::string& url, const std::string& body, const std::string& contentType,
                                  const std::string& destPath, ProgressCallback progress = nullptr,
                                  const bool* cancelFlag = nullptr);
};
