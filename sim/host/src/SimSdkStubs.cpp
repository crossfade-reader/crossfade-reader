// picco-sim: host stand-ins for SDK pieces that are ESP- or wolfSSL-only, and the few portable SDK sources the
// build needs that are not worth a PlatformIO library each. Everything here is compiled only by [env:picco-sim].
#include <BatteryMonitor.h>
#include <Client.h>
#include <SecureClient.h>
#include <WolfsslCrypto.h>

#include <cstdlib>
#include <cstring>

// ---- ContentProtection: the portable parts compile as-is; the wolfSSL backend is replaced by one that fails ----
#include "../../../freeink-sdk/libs/book/ContentProtection/src/LcpLicense.cpp"
#include "../../../freeink-sdk/libs/book/ContentProtection/src/ProtectedBook.cpp"
#include "../../../freeink-sdk/libs/book/ContentProtection/src/Zip.cpp"

namespace freeink {
namespace content {
WolfsslCrypto::WolfsslCrypto() { lastError = "crypto is not available in the simulator"; }
WolfsslCrypto::~WolfsslCrypto() {}
int32_t WolfsslCrypto::rsaPrivateRaw(const uint8_t*, size_t, const uint8_t*, size_t, uint8_t*, size_t) { return -1; }
bool WolfsslCrypto::aes128CbcDecrypt(const uint8_t[16], const uint8_t[16], const uint8_t*, size_t, uint8_t*) { return false; }
bool WolfsslCrypto::aes256CbcDecrypt(const uint8_t[32], const uint8_t[16], const uint8_t*, size_t, uint8_t*) { return false; }
bool WolfsslCrypto::x25519MakeKey(uint8_t[32], uint8_t[32]) { return false; }
bool WolfsslCrypto::x25519SharedSecret(const uint8_t[32], const uint8_t[32], uint8_t[32]) { return false; }
bool WolfsslCrypto::hkdfSha256(const uint8_t*, size_t, const uint8_t*, size_t, uint8_t*, size_t) { return false; }
bool WolfsslCrypto::aes256GcmDecrypt(const uint8_t[32], const uint8_t[12], const uint8_t*, size_t, const uint8_t[16], uint8_t*) { return false; }
void WolfsslCrypto::sha1(const uint8_t*, size_t, uint8_t out[20]) { memset(out, 0, 20); }
void WolfsslCrypto::sha256(const uint8_t*, size_t, uint8_t out[32]) { memset(out, 0, 32); }
bool WolfsslCrypto::rsaGenerate(RsaKeyPairDer*) { return false; }
bool WolfsslCrypto::rsaPublicEncrypt(const uint8_t*, size_t, const uint8_t*, size_t, uint8_t*, size_t, size_t*) { return false; }
bool WolfsslCrypto::rsaPrivateSignRaw(const uint8_t*, size_t, const uint8_t[20], uint8_t[128]) { return false; }
bool WolfsslCrypto::aes128CbcEncrypt(const uint8_t[16], const uint8_t[16], const uint8_t*, size_t, uint8_t*) { return false; }
bool WolfsslCrypto::pkcs12Extract(const uint8_t*, size_t, const std::string&, std::vector<uint8_t>*, std::vector<uint8_t>*) { return false; }
void WolfsslCrypto::randomBytes(uint8_t* out, size_t len) {
  for (size_t i = 0; i < len; i++) out[i] = static_cast<uint8_t>(rand());
}
}  // namespace content

// ---- SecureNet: TLS is not available, every connection fails ----
// Plain http to this Mac only, with SIM_LOCAL_HTTP=1 (a catalog served by a local web server, for screenshots of
// screens that list what a server returns); every other host still fails.
bool hostResolves(const char* host) {
  const char* on = getenv("SIM_LOCAL_HTTP");
  return on && *on == '1' && host && (strcmp(host, "127.0.0.1") == 0 || strcmp(host, "localhost") == 0);
}
SecureClient::~SecureClient() {}
void SecureClient::setCACert(const char* rootCA) { _rootCA = rootCA; }
void SecureClient::setInsecure() { _insecure = true; }
int SecureClient::connect(IPAddress, uint16_t) { return 0; }
int SecureClient::connect(const char*, uint16_t) { return 0; }
size_t SecureClient::write(uint8_t) { return 0; }
size_t SecureClient::write(const uint8_t*, size_t) { return 0; }
int SecureClient::available() { return 0; }
int SecureClient::read() { return -1; }
int SecureClient::read(uint8_t*, size_t) { return -1; }
int SecureClient::peek() { return -1; }
void SecureClient::flush() {}
void SecureClient::stop() {}
uint8_t SecureClient::connected() { return 0; }
bool SecureClient::tls13Available() { return false; }
bool SecureClient::abortRequested() { return false; }
}  // namespace freeink

// ---- BatteryMonitor: a charged-enough battery on a charger-less desk ----
BatteryMonitor::BatteryMonitor() {}
BatteryMonitor::BatteryMonitor(int8_t, float, int8_t) {}
uint16_t BatteryMonitor::readPercentage() const { return 78; }
bool BatteryMonitor::readPercentageChecked(uint16_t& out) const {
  out = 78;
  return true;
}
BatteryMonitor::Status BatteryMonitor::readStatus() const {
  Status s;
  s.supported = s.percentageKnown = s.millivoltsKnown = s.chargingKnown = s.externalPowerKnown = true;
  s.percentage = 78;
  s.millivolts = 3950;
  return s;
}
uint16_t BatteryMonitor::readMillivolts() const { return 3950; }
double BatteryMonitor::readVolts() const { return 3.95; }
bool BatteryMonitor::isCharging() const { return false; }
bool BatteryMonitor::isExternalPowerPresent(bool* known) const {
  if (known) *known = true;
  return false;
}
uint16_t BatteryMonitor::percentageFromMillivolts(uint16_t) { return 78; }
uint16_t BatteryMonitor::percentageFromMillivolts(uint16_t, uint16_t) { return 78; }
bool BatteryMonitor::loadDesignCapacity() { return false; }
bool BatteryMonitor::enterShipMode() { return false; }
bool BatteryMonitor::configureCharger() { return false; }

// ---- XteinkDetect (X3/X4 probe): the Picco is never promoted to another controller ----
#include <XteinkDetect.h>
namespace freeink {
bool applyXteinkDisplayController() { return false; }
}  // namespace freeink

// ---- Web file manager: the host build does not serve it ----
#include <network/CrossPointWebServer.h>

#include <cstdlib>
CrossPointWebServer::CrossPointWebServer() {}
CrossPointWebServer::~CrossPointWebServer() {}
// SIM_WEB_RUNNING=1: report the server as started, so File Transfer's running page can be looked at (nothing serves).
void CrossPointWebServer::begin(GfxRenderer&, bool) { running = getenv("SIM_WEB_RUNNING") != nullptr; }
void CrossPointWebServer::handleClient() {}
CrossPointWebServer::WsUploadStatus CrossPointWebServer::getWsUploadStatus() const { return WsUploadStatus{}; }

// ---- Bluetooth LE Audio radio (src/leaudio is excluded from this build): no earbuds, ever. The audio engine
// falls back to its LeNullLink (a silent link), and these calls say there is nothing to wait for. ----
#include <leaudio/LeAudioRadio.h>
namespace leaudio {
void beforeSleep() {}
void beforeWifi() {}
void afterWifi(const char*) {}
void consoleLine(const char*) {}
void routeChanged(bool) {}
bool needsRestart() { return false; }
bool radioClaimed() { return false; }
bool wifiRanSinceStart() { return false; }
void pageTurnerDown(bool) {}
bool busy() { return false; }
void connectAndPair() {}
void off() {}
void playerScreen(bool) {}
bool setTxPower(int) { return false; }
void linkModeChanged() {}
bool wifiRefusedForMemory() { return false; }
bool prepareForWifi() { return true; }
}  // namespace leaudio
