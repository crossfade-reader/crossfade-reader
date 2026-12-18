#include "HttpDownloader.h"

#include <Arduino.h>
#include <Logging.h>
#include <ResumableFetch.h>

#include <algorithm>
#include <atomic>
#include <functional>
#include <string>

#include "WifiPowerSaveGuard.h"

extern "C" void wolfSSL_Arduino_Serial_Print(const char* const msg) { LOG_DBG("WOLFSSL", "%s", msg); }

namespace {
// Per-socket-op timeout. Some OPDS download endpoints are slow to send headers
// (>15s) and chunked catalogs stall mid-body, so 15s killed them. 60s gives
// slow servers room.
constexpr int HTTP_TIMEOUT_MS = 60000;

// Redirect hops followed for one request. Podcast episode addresses pass through chains of tracking hosts: a
// device log showed six hops, which the old limit of five ended with "status 302".
constexpr int MAX_REDIRECTS = 10;
// freeink::fetchResumable (ResumableFetch.h) follows this many hops itself and has no setting for it. The hops
// up to MAX_REDIRECTS are walked here first when a transfer ends on a redirect (runGetSecure).
constexpr int FETCH_RESUMABLE_REDIRECTS = 5;

// HttpDownloader::PrivateAddresses: while above 0, log lines name an address by its origin only. A user name and
// password written into an address ("https://user:pass@host/") are never logged.
std::atomic<int> g_privateAddresses{0};

// 7b2 (StopPoll): the caller's stop, asked at most every 50 ms, and once it said so, kept.
bool (*g_stopPoll)(void*) = nullptr;
void* g_stopContext = nullptr;
unsigned long g_stopAskedMs = 0;
bool g_stopSaid = false;
bool stopAsked() {
  if (g_stopSaid) return true;
  if (!g_stopPoll) return false;
  const unsigned long now = millis();
  if (g_stopAskedMs != 0 && now - g_stopAskedMs < 50) return false;
  g_stopAskedMs = now ? now : 1;
  g_stopSaid = g_stopPoll(g_stopContext);
  return g_stopSaid;
}
std::string forLog(const std::string& url) {
  if (g_privateAddresses.load() > 0) {
    const std::string origin = freeink::fetchOrigin(url);
    return (origin.empty() ? std::string("(address)") : origin) + "/(private)";
  }
  const size_t schemeEnd = url.find("://");
  if (schemeEnd == std::string::npos) return url;
  const size_t hostStart = schemeEnd + 3;
  const size_t hostEnd = std::min(url.find_first_of("/?#", hostStart), url.size());
  const size_t at = url.rfind('@', hostEnd - 1);
  if (at == std::string::npos || at < hostStart) return url;
  return url.substr(0, hostStart) + url.substr(at + 1);
}

bool isRedirectStatus(const int status) {
  return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

// postForm response cap: token responses are small JSON; a misbehaving server
// must not balloon the heap.
constexpr size_t MAX_RESPONSE_BYTES = 4096;

// The User-Agent while an AgentOverride is alive (nullptr: the default below).
std::atomic<const char*> g_agentOverride{nullptr};

void applyCommonClientSetup(freeink::SecureHttpClient& http) {
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.setInsecure();
  // setUserAgent replaces SecureHttpClient's built-in UA; addHeader would
  // append a second User-Agent header, which strict servers reject (aiohttp
  // answers 400 "Duplicate 'User-Agent' header found").
  const char* agent = g_agentOverride.load();
  http.setUserAgent(agent ? agent : "CrossPoint-ESP32-" CROSSPOINT_VERSION);
}

// Written after every request, and read by the UI right after a failure.
int g_lastStatus = 0;
// Whether the last answer came from another origin than the request started at.
bool g_lastRedirected = false;

// All HTTP(S) fetches go through wolfSSL (the firmware's only TLS stack: it
// speaks TLS 1.3 and reads large bodies reliably). Plain-http URLs still use a
// WiFiClient here, so this is safe for non-TLS targets too. A body cut short
// mid-transfer resumes with a Range request (see ResumableFetch.h).
HttpDownloader::DownloadError runGetSecure(const std::string& url, const std::string& username,
                                           const std::string& password,
                                           const std::vector<HttpDownloader::Header>& headers,
                                           const freeink::FetchSink& sink, const bool* cancelFlag = nullptr,
                                           size_t* bytesOut = nullptr, const bool downgradeRedirectsToHttp = false,
                                           const size_t startOffset = 0) {
  WifiPowerSaveGuard psGuard;
  freeink::FetchOptions options;
  options.redirectToHttp = downgradeRedirectsToHttp;
  options.startOffset = startOffset;
  bool answeredBySameOrigin = true;
  const std::string startOrigin = freeink::fetchOrigin(url);
  const auto shouldAbort = [cancelFlag] { return (cancelFlag && *cancelFlag) || stopAsked(); };
  // Credentials and caller headers stay with the starting origin; a
  // redirect elsewhere (or to plain http) gets neither.
  const auto setUpClient = [&](freeink::SecureHttpClient& http, const bool sameOrigin) {
    applyCommonClientSetup(http);
    if (sameOrigin) {
      if (!username.empty() && !password.empty()) http.setBasicAuth(username, password);
      for (const auto& h : headers) http.addHeader(h.first, h.second);
    }
  };
  // from: where this call starts. After the walk below it is a later hop of the chain: "same origin" then means
  // the same origin as the address the caller asked for, not as that hop.
  const auto fetchFrom = [&](const std::string& from) {
    const bool fromStartOrigin = freeink::fetchOrigin(from) == startOrigin;
    return freeink::fetchResumable(
        from, options,
        [&](freeink::SecureHttpClient& http, const bool sameOrigin) {
          answeredBySameOrigin = sameOrigin && fromStartOrigin;
          setUpClient(http, answeredBySameOrigin);
          LOG_DBG("HTTP", "wolfSSL GET: %s (heap %u, max block %u)", forLog(from).c_str(), (unsigned)ESP.getFreeHeap(),
                  (unsigned)ESP.getMaxAllocHeap());
        },
        sink, shouldAbort);
  };
  freeink::FetchResult result = fetchFrom(url);
  // Still a redirect: the chain is longer than fetchResumable follows, and it does not say where it stopped. Its
  // first hops are walked again here (each answer's body dropped), and the transfer is started once more from
  // there, which gives it its own five hops on top: MAX_REDIRECTS in all. Nothing has reached the sink yet.
  if (isRedirectStatus(result.status) && !result.aborted && !result.stopped && result.bytes == startOffset) {
    std::string current = url;
    int walked = 0;
    while (walked < MAX_REDIRECTS - FETCH_RESUMABLE_REDIRECTS && !shouldAbort()) {
      freeink::SecureHttpClient http;
      if (!http.begin(current)) break;
      setUpClient(http, freeink::fetchOrigin(current) == startOrigin);
      // A redirect's body is drained; any other answer is left to the transfer below, which asks again.
      const int status = http.GET(
          [&http](const uint8_t*, size_t) { return isRedirectStatus(http.getStatus()); }, shouldAbort);
      if (!isRedirectStatus(status)) break;
      const std::string location = http.getHeader("location");
      std::string next;
      if (location.empty() || !freeink::SecureHttpClient::resolveUrl(current, location, next)) break;
      if (options.redirectToHttp && next.rfind("https://", 0) == 0) next.replace(0, 8, "http://");
      current = next;
      ++walked;
    }
    LOG_INF("HTTP", "Long redirect chain: %d hops walked, going on from there", walked);
    if (walked > 0 && !shouldAbort()) result = fetchFrom(current);
  }
  if (bytesOut) *bytesOut = result.bytes;
  // FetchResult::status is -1 when no response arrived (bad URL, DNS, connect, TLS).
  g_lastStatus = result.status < 0 ? 0 : result.status;
  g_lastRedirected = !answeredBySameOrigin;

  if (result.aborted) return HttpDownloader::ABORTED;
  if (result.stopped) return HttpDownloader::FILE_ERROR;
  if (result.status == 401 || result.status == 403) {
    LOG_ERR("HTTP", "wolfSSL request unauthorized: status %d: %s", result.status, forLog(url).c_str());
    return HttpDownloader::UNAUTHORIZED;
  }
  if (result.status < 200 || result.status >= 300) {
    LOG_ERR("HTTP", "wolfSSL request failed: status %d: %s", result.status, forLog(url).c_str());
    return HttpDownloader::HTTP_ERROR;
  }
  if (!result.complete) {
    LOG_ERR("HTTP", "wolfSSL incomplete: got %zu of %zu bytes", result.bytes, result.total);
    return HttpDownloader::HTTP_ERROR;
  }
  return HttpDownloader::OK;
}

}  // namespace

HttpDownloader::StopPoll::StopPoll(bool (*stop)(void*), void* context) {
  g_stopPoll = stop;
  g_stopContext = context;
  g_stopAskedMs = 0;
  g_stopSaid = false;
}
HttpDownloader::StopPoll::~StopPoll() {
  g_stopPoll = nullptr;
  g_stopContext = nullptr;
  g_stopSaid = false;
}

HttpDownloader::PrivateAddresses::PrivateAddresses() { ++g_privateAddresses; }
HttpDownloader::PrivateAddresses::~PrivateAddresses() { --g_privateAddresses; }

HttpDownloader::AgentOverride::AgentOverride(const char* agent) : previous_(g_agentOverride.exchange(agent)) {}
HttpDownloader::AgentOverride::~AgentOverride() { g_agentOverride.store(previous_); }

std::string HttpDownloader::addressForLog(const std::string& url) { return forLog(url); }

int HttpDownloader::lastStatus() { return g_lastStatus; }

bool HttpDownloader::lastAnswerRedirected() { return g_lastRedirected; }

bool HttpDownloader::fetchUrl(const std::string& url, const DataCallback& onData, const std::string& username,
                              const std::string& password, const std::vector<Header>& headers) {
  LOG_DBG("HTTP", "Fetching: %s", forLog(url).c_str());
  freeink::FetchSink sink;
  sink.write = onData;
  return runGetSecure(url, username, password, headers, sink) == OK;
}

bool HttpDownloader::fetchUrl(const std::string& url, const DataCallback& onData, const FetchOptions& options) {
  // OPDS fetches need what fetchResumable withholds: the final HTTP status
  // and a 401 body (auth documents are served as 401 bodies). Direct GET with
  // a manual redirect loop; catalog feeds are small enough that Range resume
  // isn't worth carrying here (books go through downloadToFile, which has it).
  WifiPowerSaveGuard psGuard;
  std::string current = url;
  const std::string startOrigin = freeink::fetchOrigin(url);
  int status = 0;
  bool sinkStopped = false;
  if (options.wwwAuthenticateOut) options.wwwAuthenticateOut->clear();
  for (int hop = 0; hop <= MAX_REDIRECTS; ++hop) {
    freeink::SecureHttpClient http;
    if (!http.begin(current)) {
      LOG_ERR("HTTP", "bad URL: %s", forLog(current).c_str());
      status = 0;
      break;
    }
    applyCommonClientSetup(http);
    // Credentials belong to the starting origin only: a redirect to another
    // origin (a CDN) must not receive them.
    if (freeink::fetchOrigin(current) == startOrigin) {
      if (!options.bearer.empty()) {
        http.addHeader("Authorization", "Bearer " + options.bearer);
      } else if (!options.username.empty() && !options.password.empty()) {
        http.setBasicAuth(options.username, options.password);
      }
      for (const auto& h : options.headers) http.addHeader(h.first, h.second);
    }
    if (!options.accept.empty()) http.addHeader("Accept", options.accept);
    if (!options.acceptLanguage.empty()) http.addHeader("Accept-Language", options.acceptLanguage);

    LOG_DBG("HTTP", "wolfSSL GET: %s", forLog(current).c_str());
    status = http.GET([&](const uint8_t* data, size_t len) {
      const int st = http.getStatus();
      const bool wanted = (st >= 200 && st < 300) || (options.captureErrorBody && st == 401);
      if (!wanted) return true;  // redirect or error body: drain
      if (!onData(data, len)) {
        sinkStopped = true;
        return false;
      }
      return true;
    });
    if (options.wwwAuthenticateOut) *options.wwwAuthenticateOut = http.getCombinedHeader("www-authenticate");
    if (isRedirectStatus(status)) {
      const std::string location = http.getHeader("location");
      if (location.empty() || !freeink::SecureHttpClient::resolveUrl(current, location, current)) break;
      continue;
    }
    break;
  }
  g_lastStatus = status > 0 ? status : 0;
  g_lastRedirected = freeink::fetchOrigin(current) != startOrigin;
  if (options.statusOut) *options.statusOut = g_lastStatus;
  return status >= 200 && status < 300 && !sinkStopped;
}

bool HttpDownloader::postForm(const std::string& url, const std::string& formBody, std::string& outResponse,
                              int* statusOut) {
  WifiPowerSaveGuard psGuard;
  outResponse.clear();
  freeink::SecureHttpClient http;
  if (!http.begin(url)) {
    LOG_ERR("HTTP", "bad URL: %s", forLog(url).c_str());
    if (statusOut) *statusOut = 0;
    return false;
  }
  applyCommonClientSetup(http);
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");
  LOG_DBG("HTTP", "wolfSSL POST: %s", forLog(url).c_str());
  const int status = http.sendRequest("POST", reinterpret_cast<const uint8_t*>(formBody.data()), formBody.size(),
                                      [&outResponse](const uint8_t* data, size_t len) {
                                        const size_t room =
                                            MAX_RESPONSE_BYTES - std::min(outResponse.size(), MAX_RESPONSE_BYTES);
                                        outResponse.append(reinterpret_cast<const char*>(data), std::min(len, room));
                                        return true;
                                      });
  if (statusOut) *statusOut = status > 0 ? status : 0;
  return status >= 200 && status < 300;
}

HttpDownloader::DownloadError HttpDownloader::postToFile(const std::string& url, const std::string& body,
                                                         const std::string& contentType, const std::string& destPath,
                                                         ProgressCallback progress, const bool* cancelFlag) {
  LOG_DBG("HTTP", "POST download: %s -> %s", forLog(url).c_str(), destPath.c_str());
  WifiPowerSaveGuard psGuard;

  const std::string partPath = destPath + ".part";
  Storage.remove(partPath.c_str());
  HalFile file;
  if (!Storage.openFileForWrite("HTTP", partPath.c_str(), file)) {
    LOG_ERR("HTTP", "Failed to open file for writing");
    return FILE_ERROR;
  }

  freeink::SecureHttpClient http;
  if (!http.begin(url)) {
    LOG_ERR("HTTP", "bad URL: %s", forLog(url).c_str());
    return HTTP_ERROR;
  }
  applyCommonClientSetup(http);
  http.addHeader("Content-Type", contentType);

  size_t downloaded = 0;
  bool writeFailed = false;
  const int status = http.sendRequest(
      "POST", reinterpret_cast<const uint8_t*>(body.data()), body.size(),
      [&](const uint8_t* data, size_t len) {
        const int st = http.getStatus();
        if (st < 200 || st >= 300) return true;  // drain the error body
        if (file.write(data, len) != len) {
          writeFailed = true;
          return false;
        }
        downloaded += len;
        if (progress && http.hasContentLength()) progress(downloaded, http.getContentLength());
        return true;
      },
      [cancelFlag] { return (cancelFlag && *cancelFlag) || stopAsked(); });
  // Close before any remove() on the same path; DESTRUCTOR_CLOSES_FILE would
  // otherwise close only after the remove.
  if (file.isOpen()) file.close();

  DownloadError result = OK;
  if (http.aborted()) {
    result = ABORTED;
  } else if (writeFailed) {
    result = FILE_ERROR;
  } else if (status < 200 || status >= 300) {
    LOG_ERR("HTTP", "POST failed: status %d: %s", status, forLog(url).c_str());
    result = HTTP_ERROR;
  } else if (downloaded == 0) {
    LOG_ERR("HTTP", "no data received");
    result = HTTP_ERROR;
  } else if (http.hasContentLength() && downloaded != http.getContentLength()) {
    LOG_ERR("HTTP", "POST response incomplete: %zu of %zu bytes", downloaded, (size_t)http.getContentLength());
    result = HTTP_ERROR;
  }
  if (result != OK) {
    Storage.remove(partPath.c_str());
    return result;
  }
  if (!Storage.replaceFile(partPath.c_str(), destPath.c_str())) {
    LOG_ERR("HTTP", "Failed to move download into place: %s", destPath.c_str());
    Storage.remove(partPath.c_str());
    return FILE_ERROR;
  }
  LOG_DBG("HTTP", "Downloaded %zu bytes", downloaded);
  return OK;
}

HttpDownloader::DownloadError HttpDownloader::downloadToFile(const std::string& url, const std::string& destPath,
                                                             ProgressCallback progress, const bool* cancelFlag,
                                                             const std::string& username, const std::string& password,
                                                             const std::vector<Header>& headers,
                                                             bool downgradeRedirectsToHttp) {
  LOG_DBG("HTTP", "Downloading: %s -> %s", forLog(url).c_str(), destPath.c_str());

  // Stage in <dest>.part: a failed or cancelled download never replaces an
  // existing copy, and a partial file never sits under the real name.
  const std::string partPath = destPath + ".part";
  Storage.remove(partPath.c_str());
  HalFile file;
  if (!Storage.openFileForWrite("HTTP", partPath.c_str(), file)) {
    LOG_ERR("HTTP", "Failed to open file for writing");
    return FILE_ERROR;
  }

  freeink::FetchSink sink;
  sink.write = [&file](const uint8_t* data, size_t len) { return file.write(data, len) == len; };
  // Reopening for write truncates: the server restarted the body from byte 0.
  sink.rewind = [&file, &partPath] {
    file.close();
    return Storage.openFileForWrite("HTTP", partPath.c_str(), file);
  };
  sink.progress = progress;

  size_t downloaded = 0;
  const DownloadError result =
      runGetSecure(url, username, password, headers, sink, cancelFlag, &downloaded, downgradeRedirectsToHttp);
  // Close before any remove() on the same path; DESTRUCTOR_CLOSES_FILE would
  // otherwise close only after the remove. A failed rewind leaves no open handle.
  if (file.isOpen()) file.close();

  if (result != OK) {
    Storage.remove(partPath.c_str());
    return result;
  }
  if (downloaded == 0) {
    LOG_ERR("HTTP", "no data received");
    Storage.remove(partPath.c_str());
    return HTTP_ERROR;
  }
  if (!Storage.replaceFile(partPath.c_str(), destPath.c_str())) {
    LOG_ERR("HTTP", "Failed to move download into place: %s", destPath.c_str());
    Storage.remove(partPath.c_str());
    return FILE_ERROR;
  }
  LOG_DBG("HTTP", "Downloaded %zu bytes", downloaded);
  return OK;
}

#if CROSSFADE_AUDIO
HttpDownloader::DownloadError HttpDownloader::downloadToFileResumable(const std::string& url,
                                                                      const std::string& destPath,
                                                                      ProgressCallback progress,
                                                                      const bool* cancelFlag) {
  const std::string partPath = destPath + ".part";
  // The whole file's size as the server gave it when the part was begun: a later try whose server reports another
  // size is another file (podcast hosts that insert ads per request), and appending to the old part would splice
  // the two. Such a part is dropped and the file fetched again from byte 0.
  const std::string totalPath = partPath + ".len";
  size_t have = 0;
  {
    HalFile old = Storage.open(partPath.c_str(), O_RDONLY);
    if (old) have = old.fileSize();
  }
  uint32_t heldTotal = 0;
  if (have > 0) {
    HalFile t = Storage.open(totalPath.c_str(), O_RDONLY);
    if (!t || t.read(&heldTotal, sizeof(heldTotal)) != static_cast<int>(sizeof(heldTotal)) || heldTotal <= have) {
      heldTotal = 0;
      have = 0;  // no size to check against (or it was complete): start again
    }
  }
  LOG_DBG("HTTP", "Downloading (resumable, %zu bytes held): %s -> %s", have, forLog(url).c_str(), destPath.c_str());
  HalFile file = Storage.open(partPath.c_str(), have > 0 ? (O_WRONLY | O_APPEND) : (O_WRONLY | O_CREAT | O_TRUNC));
  if (!file) {
    LOG_ERR("HTTP", "Failed to open file for writing");
    return FILE_ERROR;
  }
  bool otherFile = false;
  bool totalSaved = have > 0;
  freeink::FetchSink sink;
  sink.write = [&file, &otherFile](const uint8_t* data, size_t len) {
    return !otherFile && file.write(data, len) == len;
  };
  // The server ignored the Range: start the file again.
  sink.rewind = [&file, &partPath] {
    file.close();
    return Storage.openFileForWrite("HTTP", partPath.c_str(), file);
  };
  sink.progress = [&](const size_t bytes, const size_t total) {
    if (total > 0) {
      if (heldTotal != 0 && total != heldTotal) otherFile = true;  // stops at the next chunk
      if (!totalSaved) {
        totalSaved = true;
        const uint32_t t32 = static_cast<uint32_t>(total);
        HalFile t = Storage.open(totalPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC);
        if (t) t.write(&t32, sizeof(t32));
      }
    }
    if (progress) progress(bytes, total);
  };
  size_t downloaded = 0;
  const DownloadError result = runGetSecure(url, "", "", {}, sink, cancelFlag, &downloaded, false, have);
  if (file.isOpen()) file.close();
  if (otherFile) {
    LOG_ERR("HTTP", "The server's file changed since the part was begun (%u bytes then): starting again next time",
            static_cast<unsigned>(heldTotal));
    Storage.remove(partPath.c_str());
    Storage.remove(totalPath.c_str());
    return HTTP_ERROR;
  }
  if (result != OK) {
    // 4xx: the address is gone or refused, or the held part does not fit it (416): start again next time.
    if (g_lastStatus >= 400 && g_lastStatus < 500) {
      Storage.remove(partPath.c_str());
      Storage.remove(totalPath.c_str());
    }
    return result;
  }
  Storage.remove(totalPath.c_str());
  if (downloaded == 0) {
    Storage.remove(partPath.c_str());
    return HTTP_ERROR;
  }
  if (!Storage.replaceFile(partPath.c_str(), destPath.c_str())) {
    LOG_ERR("HTTP", "Failed to move download into place: %s", destPath.c_str());
    return FILE_ERROR;
  }
  LOG_DBG("HTTP", "Downloaded %zu bytes", downloaded);
  return OK;
}
#endif
