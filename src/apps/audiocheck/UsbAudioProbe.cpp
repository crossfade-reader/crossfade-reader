#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <I18n.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "AudioCheckText.h"
#include "UsbAudioProbe.h"

// Host mode exists only where the USB audio output does (an ESP32-S3 with USB
// OTG). In the host tests the probe is a stub that says so.
#define AUDIO_CHECK_USB_HOST CROSSFADE_AUDIO_USB

#if AUDIO_CHECK_USB_HOST
#include <UsbHostRebuild.h>  // lib/EspIdfUsbHost: the USB host library with a 2048-byte control limit
#include <esp_idf_version.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <usb/uac_host.h>
#include <usb/usb_host.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>

#include "audio/AudioOutput.h"
#endif

namespace apps::audiocheck {

namespace {

// printf into a std::string (the report is built from tr() format strings).
void appendf(std::string& out, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void appendf(std::string& out, const char* fmt, ...) {
  char buf[200];
  va_list args;
  va_start(args, fmt);
  const int n = vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  if (n <= 0) return;
  out.append(buf, static_cast<size_t>(n) < sizeof(buf) ? static_cast<size_t>(n) : sizeof(buf) - 1);
  out.push_back('\n');
}

}  // namespace

UsbAudioProbe& UsbAudioProbe::instance() {
  static UsbAudioProbe probe;
  return probe;
}

#if !AUDIO_CHECK_USB_HOST

// --- Stub: no USB OTG host in this build (simulator, other boards). ---

namespace {
bool g_started = false;
}

bool UsbAudioProbe::start() {
  g_started = true;
  return false;
}
bool UsbAudioProbe::started() const { return g_started; }
void UsbAudioProbe::snapshot(ProbeSnapshot& out, const uint32_t knownVersion) const {
  out.phase = g_started ? ProbePhase::Failed : ProbePhase::Idle;
  out.version = g_started ? 1 : 0;
  out.report.clear();
  out.raw.clear();
  if (g_started && knownVersion != out.version) appendf(out.report, "%s", text::R_NO_HOST);
}
void UsbAudioProbe::reportSaved(uint32_t) {}
void UsbAudioProbe::play(ProbeSound) {}
void UsbAudioProbe::louder() {}
void UsbAudioProbe::quieter() {}

#else  // AUDIO_CHECK_USB_HOST

// --- The real thing ---------------------------------------------------------

namespace {

constexpr int kMaxDevices = 6;
constexpr int kMaxLogLines = 8;
constexpr int kLogLineLen = 120;
constexpr int kEnumStageLen = 32;
constexpr int kChunkFrames = 240;  // 5 ms at 48 kHz
constexpr int kMaxSubframe = 4;
constexpr int kMaxChannels = 2;
constexpr int kVolumeStart = 20;  // percent of the earbuds' own volume range
constexpr int kVolumeStep = 10;
constexpr int kToneDbWithVolume = -20;  // samples when the earbuds have volume control
constexpr int kToneDbNoVolume = -30;    // samples when they don't: about -30 dBFS
constexpr int kToneDbStep = 6;
constexpr int kToneDbMin = -60;
constexpr int kToneDbMax = -6;

enum class Command : uint8_t { None, Tone, Sweep, Louder, Quieter };

struct DeviceSlot {
  bool used = false;
  bool gone = false;
  uint8_t addr = 0;
  usb_device_handle_t handle = nullptr;
  std::string text;
  std::string raw;  // device + configuration descriptor bytes, hex
};

struct State {
  SemaphoreHandle_t mutex = nullptr;
  std::atomic<bool> started{false};
  ProbePhase phase = ProbePhase::Idle;
  uint32_t version = 0;
  std::string header;  // host start result
  DeviceSlot devices[kMaxDevices];
  std::string uacText;
  std::string playText;
  std::string problem;  // plain-words reason the last open or start failed
  char logLines[kMaxLogLines][kLogLineLen] = {};
  int logCount = 0;
  // USB setup (enumeration) failures, seen in the host stack's error lines:
  // there is no event for them. Guarded by g_logMux.
  int enumFailures = 0;
  bool enumTooLong = false;  // a descriptor was longer than a control transfer allows
  char enumStage[kEnumStageLen] = {};
  bool sawAudio = false;
  bool sawUac1 = false;  // an Audio Control interface speaks USB Audio 1.0
  bool sawUac2 = false;  // ... 2.0 (or 3.0)
  bool deviceVolume = false;
  int volumePercent = kVolumeStart;
  int toneDb = kToneDbNoVolume;  // until the earbuds' volume control is known to work

  // Cross-task signals.
  std::atomic<Command> command{Command::None};
  std::atomic<int> pendingNewAddr[kMaxDevices];
  std::atomic<usb_device_handle_t> pendingGone[kMaxDevices];
  std::atomic<int> uacTxAddr{-1};
  std::atomic<int> uacTxIface{-1};
  std::atomic<int> uacRxIface{-1};
  std::atomic<bool> uacGone{false};
  std::atomic<uint32_t> transferErrors{0};
  // Report-file handshake: the control task asks (saveWanted) and waits until
  // the app has written the file (saveDone) before a step that could crash.
  uint32_t saveWanted = 0;  // guarded by mutex
  std::atomic<uint32_t> saveDone{0};
  usb_host_client_handle_t client = nullptr;
  uac_host_device_handle_t uac = nullptr;
  bool descVolume = false;   // some feature unit lists a volume control
  bool descMute = false;     // ... or a mute control
  bool volumeKnown = false;  // whether set_volume has been tried
  bool toneTouched = false;  // Louder/Quieter changed the tone level
};

State g;
portMUX_TYPE g_logMux = portMUX_INITIALIZER_UNLOCKED;
vprintf_like_t g_prevVprintf = nullptr;

class Locked {
 public:
  Locked() { xSemaphoreTake(g.mutex, portMAX_DELAY); }
  ~Locked() {
    g.version++;
    xSemaphoreGive(g.mutex);
  }
};

// Keeps ESP-IDF error lines (the USB host library and the UAC driver report
// failures only through ESP_LOGE) for the report: serial is gone in host mode.
int captureLog(const char* fmt, va_list args) {
  char line[kLogLineLen];
  va_list copy;
  va_copy(copy, args);
  vsnprintf(line, sizeof(line), fmt, copy);
  va_end(copy);
  // Skip the colour escape if any, then keep error and warning lines.
  const char* p = line;
  if (p[0] == '\033') {
    const char* m = strchr(p, 'm');
    if (m) p = m + 1;
  }
  if ((p[0] == 'E' || p[0] == 'W') && p[1] == ' ' && p[2] == '(') {
    // "E (71485) ENUM: [0:0] CHECK_SHORT_CONFIG_DESC FAILED"
    char stage[kEnumStageLen] = {};
    const char* enumTag = strstr(p, "ENUM: [");
    const char* failed = enumTag ? strstr(enumTag, " FAILED") : nullptr;
    const char* close = enumTag ? strchr(enumTag, ']') : nullptr;
    if (failed && close && close + 2 < failed) {
      const size_t n = std::min<size_t>(static_cast<size_t>(failed - (close + 2)), kEnumStageLen - 1);
      memcpy(stage, close + 2, n);
    }
    const bool tooLong =
        enumTag == nullptr && strstr(p, "ENUM:") && strstr(p, "larger than control transfer max length");
    portENTER_CRITICAL(&g_logMux);
    if (stage[0]) {
      g.enumFailures++;
      memcpy(g.enumStage, stage, sizeof(stage));
    }
    if (tooLong) g.enumTooLong = true;
    const int slot = g.logCount % kMaxLogLines;
    strncpy(g.logLines[slot], p, kLogLineLen - 1);
    g.logLines[slot][kLogLineLen - 1] = '\0';
    char* nl = strpbrk(g.logLines[slot], "\r\n\033");
    if (nl) *nl = '\0';
    g.logCount++;
    portEXIT_CRITICAL(&g_logMux);
  }
  return g_prevVprintf ? g_prevVprintf(fmt, args) : vprintf(fmt, args);
}

const char* errName(const esp_err_t err) { return esp_err_to_name(err); }

// The same failure in plain words, for the screen.
const char* plainReason(const esp_err_t err) {
  switch (err) {
    case ESP_ERR_NOT_SUPPORTED:
      return text::WHY_NOT_SUPPORTED;
    case ESP_ERR_NOT_FOUND:
      return text::WHY_NOT_FOUND;
    case ESP_ERR_TIMEOUT:
      return text::WHY_TIMEOUT;
    case ESP_ERR_INVALID_RESPONSE:
    case ESP_FAIL:
      return text::WHY_BAD_RESPONSE;
    case ESP_ERR_NO_MEM:
      return text::WHY_NO_MEM;
    case ESP_ERR_INVALID_SIZE:
      return text::WHY_BAD_SIZE;
    case ESP_ERR_INVALID_STATE:
    case ESP_ERR_INVALID_ARG:
      return text::WHY_NOT_READY;
    default:
      return text::WHY_OTHER;
  }
}

std::string formatted(const char* fmt, const char* arg) {
  char buf[200];
  snprintf(buf, sizeof(buf), fmt, arg);
  return buf;
}

const char* speedName(const usb_speed_t speed) {
  switch (speed) {
    case USB_SPEED_LOW:
      return text::R_SPEED_LOW;
    case USB_SPEED_FULL:
      return text::R_SPEED_FULL;
    case USB_SPEED_HIGH:
      return text::R_SPEED_HIGH;
    default:
      return "?";
  }
}

const char* className(const uint8_t cls, const uint8_t sub) {
  switch (cls) {
    case 0x01:
      if (sub == 0x01) return "(Audio Control)";
      if (sub == 0x02) return "(Audio Streaming)";
      if (sub == 0x03) return "(MIDI)";
      return "(Audio)";
    case 0x02:
      return "(CDC)";
    case 0x03:
      return "(HID: buttons)";
    case 0x08:
      return "(Mass storage)";
    case 0x09:
      return "(Hub)";
    case 0xFE:
      return "(Firmware update)";
    case 0xFF:
      return "(Vendor)";
    default:
      return "";
  }
}

// A USB string descriptor (UTF-16LE) as ASCII; anything else becomes '?'.
std::string usbString(const usb_str_desc_t* desc) {
  std::string out;
  if (!desc || desc->bLength < 2) return out;
  const int chars = (desc->bLength - 2) / 2;
  for (int i = 0; i < chars && i < 64; i++) {
    const uint16_t c = desc->wData[i];
    out.push_back(c >= 0x20 && c < 0x7F ? static_cast<char>(c) : '?');
  }
  return out;
}

uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t le24(const uint8_t* p) { return p[0] | (p[1] << 8) | (static_cast<uint32_t>(p[2]) << 16); }

// Walks the whole configuration descriptor: every interface, the Audio Class
// version, feature units (volume/mute) and each streaming alt setting.
void describeConfig(const usb_config_desc_t* config, std::string& out, bool& anyVolume, bool& anyMute, bool& uac1,
                    bool& uac2) {
  const uint8_t* const base = reinterpret_cast<const uint8_t*>(config);
  const int total = config->wTotalLength;
  int ifaceNum = -1;
  int altNum = -1;
  uint8_t ifaceClass = 0;
  uint8_t ifaceSub = 0;
  uint8_t ifaceProto = 0;
  int uacVersion = 0;  // bcdADC of the Audio Control header
  // The streaming alt being collected (printed when its endpoint arrives).
  struct Alt {
    bool active = false;
    int channels = 0;
    int subframe = 0;
    int bits = 0;
    std::string rates;
    int format = -1;
  } alt;
  const auto flushAlt = [&](const int epAddr) {
    if (!alt.active) return;
    const bool out_ = epAddr >= 0 && !(epAddr & 0x80);
    const char* dir = epAddr < 0 ? "?" : (out_ ? text::R_DIR_OUT : text::R_DIR_IN);
    appendf(out, text::R_ALT_FORMAT, ifaceNum, altNum, dir, alt.channels, alt.bits, alt.subframe);
    if (!alt.rates.empty()) appendf(out, text::R_RATES_FORMAT, alt.rates.c_str());
    if (alt.format > 1) appendf(out, text::R_FORMAT_TAG, alt.format);
    alt = Alt{};
  };

  for (int off = 0; off + 2 <= total;) {
    const uint8_t* d = base + off;
    const int len = d[0];
    if (len < 2 || off + len > total) break;
    const uint8_t type = d[1];
    if (type == USB_B_DESCRIPTOR_TYPE_INTERFACE && len >= 9) {
      flushAlt(-1);
      ifaceNum = d[2];
      altNum = d[3];
      ifaceClass = d[5];
      ifaceSub = d[6];
      ifaceProto = d[7];
      appendf(out, text::R_IFACE_FORMAT, ifaceNum, altNum, ifaceClass, ifaceSub, ifaceProto, d[4],
              className(ifaceClass, ifaceSub));
      if (ifaceClass == 0x01 && ifaceSub == 0x01) {
        // Protocol 0x20 = UAC 2.0 (IP_VERSION_02_00), 0x30 = UAC 3.0, 0 = 1.0.
        const char* version = ifaceProto == 0x20 ? "2.0" : (ifaceProto == 0x30 ? "3.0" : "1.0");
        appendf(out, text::R_UAC_PROTO_FORMAT, version);
        if (ifaceProto == 0x00) {
          uac1 = true;
        } else {
          uac2 = true;
        }
      }
      if (ifaceClass == 0x01 && ifaceSub == 0x02 && altNum > 0) alt.active = true;
    } else if (type == 0x24 && ifaceClass == 0x01 && len >= 3) {  // CS_INTERFACE, audio
      const uint8_t subtype = d[2];
      const bool uac2 = ifaceProto == 0x20;
      if (ifaceSub == 0x01) {  // Audio Control
        if (subtype == 0x01 && len >= 5) {
          uacVersion = le16(d + 3);
          appendf(out, text::R_UAC_VERSION_FORMAT, uacVersion >> 8, uacVersion & 0xFF);
        } else if ((subtype == 0x02 || subtype == 0x03) && len >= 6) {
          appendf(out, text::R_TERMINAL_FORMAT, subtype == 0x02 ? text::R_TERMINAL_IN : text::R_TERMINAL_OUT, d[3],
                  le16(d + 4));
        } else if (subtype == 0x06 && len >= 6) {
          bool volume = false;
          bool mute = false;
          if (uac2) {
            // bmaControls: 4 bytes per channel from byte 5 (iFeature last);
            // 2 bits per control.
            for (int i = 5; i + 4 <= len - 1; i += 4) {
              const uint32_t c = d[i] | (d[i + 1] << 8);
              mute = mute || (c & 0x03);
              volume = volume || (c & 0x0C);
            }
          } else if (len >= 7 && d[5] > 0) {
            const int size = d[5];
            for (int i = 6; i + size <= len - 1; i += size) {
              mute = mute || (d[i] & 0x01);
              volume = volume || (d[i] & 0x02);
            }
          }
          anyVolume = anyVolume || volume;
          anyMute = anyMute || mute;
          appendf(out, text::R_FEATURE_FORMAT, d[3], volume ? tr(STR_YES) : tr(STR_NO),
                  mute ? tr(STR_YES) : tr(STR_NO));
        }
      } else if (ifaceSub == 0x02 && alt.active) {  // Audio Streaming
        if (subtype == 0x01) {                      // AS_GENERAL
          if (uac2 && len >= 11) {
            alt.channels = d[10];
          } else if (!uac2 && len >= 7) {
            alt.format = le16(d + 5);
          }
        } else if (subtype == 0x02 && len >= 6) {  // FORMAT_TYPE
          if (uac2) {
            alt.subframe = d[4];
            alt.bits = d[5];
            alt.rates = text::R_RATES_UAC2;
          } else if (len >= 8) {
            alt.channels = d[4];
            alt.subframe = d[5];
            alt.bits = d[6];
            const int count = d[7];
            char buf[24];
            if (count == 0 && len >= 14) {
              snprintf(buf, sizeof(buf), "%lu-%lu", static_cast<unsigned long>(le24(d + 8)),
                       static_cast<unsigned long>(le24(d + 11)));
              alt.rates = buf;
            } else {
              for (int i = 0; i < count && 8 + 3 * i + 3 <= len; i++) {
                snprintf(buf, sizeof(buf), "%s%lu", i ? ", " : "", static_cast<unsigned long>(le24(d + 8 + 3 * i)));
                alt.rates += buf;
              }
            }
          }
        }
      }
    } else if (type == USB_B_DESCRIPTOR_TYPE_ENDPOINT && len >= 7) {
      if (alt.active) {
        const int epAddr = d[2];
        const int mps = le16(d + 4);
        flushAlt(epAddr);
        appendf(out, text::R_ENDPOINT_FORMAT, epAddr, d[3] & 0x03, mps & 0x7FF, d[6]);
      }
    }
    off += len;
  }
  flushAlt(-1);
}

// Raw bytes as hex, 16 to a line with their offset, for the SD card file.
void appendHex(std::string& out, const uint8_t* bytes, const int len) {
  char buf[8];
  for (int i = 0; i < len; i++) {
    if (i % 16 == 0) {
      snprintf(buf, sizeof(buf), "  %04x:", i);
      out += buf;
    }
    snprintf(buf, sizeof(buf), " %02x", bytes[i]);
    out += buf;
    if (i % 16 == 15 || i == len - 1) out.push_back('\n');
  }
}

// The descriptors exactly as the device sent them, saved before anything
// parses them, so they can be studied offline if parsing or the driver fails.
void dumpDescriptors(const uint8_t addr, const usb_device_desc_t* dev, const usb_config_desc_t* config,
                     std::string& raw) {
  if (dev) {
    appendf(raw, text::R_RAW_DEVICE_FORMAT, addr, dev->bLength);
    appendHex(raw, reinterpret_cast<const uint8_t*>(dev), dev->bLength);
  }
  if (config) {
    appendf(raw, text::R_RAW_CONFIG_FORMAT, addr, config->wTotalLength);
    appendHex(raw, reinterpret_cast<const uint8_t*>(config), config->wTotalLength);
  }
}

void describeDevice(const uint8_t addr, const usb_device_handle_t handle, std::string& out, std::string& raw,
                    bool& anyVolume, bool& anyMute, bool& uac1, bool& uac2) {
  usb_device_info_t info = {};
  const usb_device_desc_t* dev = nullptr;
  const usb_config_desc_t* config = nullptr;
  const esp_err_t infoErr = usb_host_device_info(handle, &info);
  const esp_err_t devErr = usb_host_get_device_descriptor(handle, &dev);
  const esp_err_t cfgErr = usb_host_get_active_config_descriptor(handle, &config);
  dumpDescriptors(addr, devErr == ESP_OK ? dev : nullptr, cfgErr == ESP_OK ? config : nullptr, raw);
  if (devErr != ESP_OK || !dev) {
    appendf(out, text::R_DEVICE_ERR_FORMAT, addr, errName(devErr));
    return;
  }
  appendf(out, text::R_DEVICE_FORMAT, addr, dev->idVendor, dev->idProduct,
          infoErr == ESP_OK ? speedName(info.speed) : "?");
  if (infoErr == ESP_OK && info.parent.dev_hdl) appendf(out, text::R_HUB_FORMAT, info.parent.port_num);
  if (infoErr == ESP_OK) {
    const std::string maker = usbString(info.str_desc_manufacturer);
    const std::string product = usbString(info.str_desc_product);
    appendf(out, text::R_MAKER_FORMAT, maker.empty() ? "-" : maker.c_str());
    appendf(out, text::R_PRODUCT_FORMAT, product.empty() ? "-" : product.c_str());
  }
  appendf(out, text::R_DEVICE_CLASS_FORMAT, dev->bDeviceClass, dev->bDeviceSubClass, dev->bDeviceProtocol,
          dev->bcdUSB >> 8, dev->bcdUSB & 0xFF, dev->bNumConfigurations);
  if (cfgErr != ESP_OK || !config) {
    appendf(out, text::R_CONFIG_ERR_FORMAT, errName(cfgErr));
    return;
  }
  appendf(out, text::R_CONFIG_FORMAT, config->bConfigurationValue, config->bNumInterfaces, config->bMaxPower * 2);
  describeConfig(config, out, anyVolume, anyMute, uac1, uac2);
}

void closeGoneDevices() {
  for (auto& pending : g.pendingGone) {
    const usb_device_handle_t handle = pending.exchange(nullptr);
    if (!handle) continue;
    usb_host_device_close(g.client, handle);
    Locked lock;
    for (auto& d : g.devices) {
      if (d.used && !d.gone && d.handle == handle) {
        d.handle = nullptr;
        d.gone = true;
        appendf(d.text, text::R_GONE_FORMAT, d.addr);
      }
    }
  }
}

void openNewDevices() {
  for (auto& pending : g.pendingNewAddr) {
    const int addr = pending.exchange(-1);
    if (addr < 0) continue;
    usb_device_handle_t handle = nullptr;
    const esp_err_t err = usb_host_device_open(g.client, static_cast<uint8_t>(addr), &handle);
    std::string text;
    std::string raw;
    bool anyVolume = false;
    bool anyMute = false;
    bool uac1 = false;
    bool uac2 = false;
    if (err != ESP_OK) {
      appendf(text, text::R_DEVICE_ERR_FORMAT, addr, errName(err));
    } else {
      describeDevice(static_cast<uint8_t>(addr), handle, text, raw, anyVolume, anyMute, uac1, uac2);
    }
    Locked lock;
    g.descVolume = g.descVolume || anyVolume;
    g.descMute = g.descMute || anyMute;
    g.sawUac1 = g.sawUac1 || uac1;
    g.sawUac2 = g.sawUac2 || uac2;
    if (text.find("(Audio") != std::string::npos) g.sawAudio = true;
    for (auto& d : g.devices) {
      if (!d.used || (d.gone && d.addr == addr)) {
        d.used = true;
        d.gone = false;
        d.addr = static_cast<uint8_t>(addr);
        d.handle = err == ESP_OK ? handle : nullptr;
        d.text = std::move(text);
        d.raw = std::move(raw);
        break;
      }
    }
  }
}

// Asks the app to write /audio-check.txt (descriptors included) and waits,
// up to 4 s, until it has: the next step can crash the Picco, and the report
// must already be on the card if it does.
void saveReportFirst() {
  uint32_t want;
  {
    Locked lock;
    want = ++g.saveWanted;
  }
  for (int i = 0; i < 40 && g.saveDone.load() < want; i++) vTaskDelay(pdMS_TO_TICKS(100));
}

std::string rateList(const uac_host_dev_alt_param_t& p) {
  char buf[24];
  std::string out;
  if (p.sample_freq_type == 0) {
    snprintf(buf, sizeof(buf), "%lu-%lu", static_cast<unsigned long>(p.sample_freq_lower),
             static_cast<unsigned long>(p.sample_freq_upper));
    return buf;
  }
  const int n = p.sample_freq_type < UAC_FREQ_NUM_MAX ? p.sample_freq_type : UAC_FREQ_NUM_MAX;
  for (int i = 0; i < n; i++) {
    snprintf(buf, sizeof(buf), "%s%lu", i ? ", " : "", static_cast<unsigned long>(p.sample_freq[i]));
    out += buf;
  }
  return out;
}

const char* ratesSource(const uac_host_crossink_rates_t from) {
  switch (from) {
    case UAC_CROSSINK_RATES_DESCRIPTOR:
      return text::R_RATES_FROM_DESC;
    case UAC_CROSSINK_RATES_CLOCK_RANGE:
      return text::R_RATES_FROM_RANGE;
    case UAC_CROSSINK_RATES_CLOCK_CUR:
      return text::R_RATES_FROM_CUR;
    case UAC_CROSSINK_RATES_ASSUMED:
      return text::R_RATES_FROM_ASSUMED;
    default:
      return "?";
  }
}

// What the driver found when it opened the output: version, alts, rates,
// clock and volume range.
void describeOpenedOutput(const uac_host_device_handle_t handle, std::string& text) {
  uac_host_dev_info_t info = {};
  uac_host_get_device_info(handle, &info);
  uac_host_crossink_info_t ci = {};
  uac_host_crossink_get_info(handle, &ci);
  appendf(text, text::R_UAC_TX_FORMAT, info.iface_num, ci.bcd_adc >> 8, (ci.bcd_adc >> 4) & 0xF, info.iface_alt_num);
  std::string rates;
  for (int alt = 1; alt <= info.iface_alt_num; alt++) {
    uac_host_dev_alt_param_t p = {};
    if (uac_host_get_device_alt_param(handle, static_cast<uint8_t>(alt), &p) != ESP_OK) continue;
    appendf(text, text::R_UAC_ALT_FORMAT, alt, p.channels, p.bit_resolution, p.subframe_size);
    if (rates.empty()) rates = rateList(p);
  }
  appendf(text, text::R_UAC_RATES_FORMAT, rates.empty() ? "-" : rates.c_str(), ratesSource(ci.rates_from));
  if (ci.clock_id) {
    appendf(text, text::R_CLOCK_FORMAT, ci.clock_id, ci.clock_writable ? text::R_CLOCK_SETTABLE : text::R_CLOCK_FIXED);
  }
  if (ci.vol_range_ok) {
    appendf(text, text::R_VOL_RANGE_FORMAT, ci.vol_min / 256.0, ci.vol_max / 256.0, ci.vol_res / 256.0,
            ci.feature_unit);
  } else if (ci.feature_unit && ci.vol_ch_map) {
    appendf(text, text::R_VOL_RANGE_ERR_FORMAT, plainReason(ci.vol_range_err), errName(ci.vol_range_err));
  } else {
    appendf(text, "%s", text::R_VOL_RANGE_NONE);
  }
}

// c.8: the shared audio output (src/audio/AudioOutput) opens the earbuds' sound
// output; Audio Check hears about it through these hooks, on the USB control task.
void beforeOutputOpen(const int iface) {
  {
    Locked lock;
    appendf(g.uacText, text::R_UAC_OPENING_FORMAT, iface);
  }
  saveReportFirst();
}

void outputOpened(void* handle, const int espErr, const int iface) {
  std::string text;
  const auto h = static_cast<uac_host_device_handle_t>(handle);
  if (espErr != ESP_OK || !h) {
    const esp_err_t shown = espErr != ESP_OK ? static_cast<esp_err_t>(espErr) : ESP_FAIL;
    appendf(text, text::R_UAC_OPEN_ERR_FORMAT, iface, plainReason(shown), errName(shown));
  } else {
    describeOpenedOutput(h, text);
  }
  Locked lock;
  g.uacText += text;
  if (espErr == ESP_OK && h) {
    g.uac = h;
    g.phase = ProbePhase::Ready;
    g.problem.clear();
  } else {
    g.problem =
        formatted(text::PROBLEM_OPEN_FORMAT, plainReason(espErr != ESP_OK ? static_cast<esp_err_t>(espErr) : ESP_FAIL));
  }
}

void outputClosed() { g.uacGone = true; }

void newDevice(const uint8_t addr) {
  for (auto& slot : g.pendingNewAddr) {
    int expected = -1;
    if (slot.compare_exchange_strong(expected, addr)) break;
  }
}

void deviceGone(void* handle) {
  for (auto& slot : g.pendingGone) {
    usb_device_handle_t expected = nullptr;
    if (slot.compare_exchange_strong(expected, static_cast<usb_device_handle_t>(handle))) break;
  }
}

// Picks the alt setting and rate to play at: 16-bit first, 48 kHz, then
// 44.1 kHz, then whatever the earbuds list; stereo or mono.
bool chooseFormat(uac_host_stream_config_t& cfg, int& subframe, int& chosenAlt) {
  uac_host_dev_info_t info = {};
  if (uac_host_get_device_info(g.uac, &info) != ESP_OK) return false;
  int bestScore = -1;
  for (int alt = 1; alt <= info.iface_alt_num; alt++) {
    uac_host_dev_alt_param_t p = {};
    if (uac_host_get_device_alt_param(g.uac, static_cast<uint8_t>(alt), &p) != ESP_OK) continue;
    if (p.channels < 1 || p.channels > kMaxChannels || p.subframe_size < 2 || p.subframe_size > kMaxSubframe) {
      continue;
    }
    uint32_t rate = 0;
    int rateScore = 0;
    const uint32_t wanted[] = {48000, 44100, 32000, 16000};
    if (p.sample_freq_type == 0) {
      for (int i = 0; i < 4 && !rate; i++) {
        if (p.sample_freq_lower <= wanted[i] && wanted[i] <= p.sample_freq_upper) {
          rate = wanted[i];
          rateScore = 4 - i;
        }
      }
      if (!rate) rate = p.sample_freq_upper;
    } else {
      const int n = p.sample_freq_type < UAC_FREQ_NUM_MAX ? p.sample_freq_type : UAC_FREQ_NUM_MAX;
      for (int i = 0; i < 4 && !rate; i++) {
        for (int j = 0; j < n; j++) {
          if (p.sample_freq[j] == wanted[i]) {
            rate = wanted[i];
            rateScore = 4 - i;
            break;
          }
        }
      }
      if (!rate && n > 0) rate = p.sample_freq[0];
    }
    if (!rate || rate > 96000) continue;
    const int score = (p.bit_resolution == 16 ? 100 : 0) + rateScore * 10 + (p.channels == 2 ? 1 : 0);
    if (score > bestScore) {
      bestScore = score;
      cfg.channels = p.channels;
      cfg.bit_resolution = p.bit_resolution;
      cfg.sample_freq = rate;
      subframe = p.subframe_size;
      chosenAlt = alt;
    }
  }
  return bestScore >= 0;
}

int volumeNow() {
  xSemaphoreTake(g.mutex, portMAX_DELAY);
  const int v = g.volumePercent;
  xSemaphoreGive(g.mutex);
  return v;
}

int toneDbNow() {
  xSemaphoreTake(g.mutex, portMAX_DELAY);
  const int v = g.toneDb;
  xSemaphoreGive(g.mutex);
  return v;
}

// Louder/Quieter. With a working earbud volume: its volume first (10 % steps),
// then the samples' level above 100 %; without one: the samples' level in
// 6 dB steps. `streaming`: a sound is playing, so the earbuds take the new
// volume now (otherwise it is sent when the next sound starts).
void applyLevelCommand(const Command cmd, const bool streaming) {
  const bool up = cmd == Command::Louder;
  bool sendVolume = false;
  {
    Locked lock;
    g.toneTouched = true;
    if (g.deviceVolume) {
      if (up && g.volumePercent < 100) {
        g.volumePercent = std::min(100, g.volumePercent + kVolumeStep);
        sendVolume = true;
      } else if (!up && g.toneDb > kToneDbWithVolume) {
        g.toneDb = std::max(kToneDbWithVolume, g.toneDb - kToneDbStep);
      } else if (!up) {
        g.volumePercent = std::max(0, g.volumePercent - kVolumeStep);
        sendVolume = true;
      } else {
        g.toneDb = std::min(kToneDbMax, g.toneDb + kToneDbStep);
      }
    } else {
      g.toneDb = std::max(kToneDbMin, std::min(kToneDbMax, g.toneDb + (up ? kToneDbStep : -kToneDbStep)));
    }
  }
  if (sendVolume && streaming && g.uac) uac_host_device_set_volume(g.uac, static_cast<uint8_t>(volumeNow()));
}

void playSoundBorrowed(ProbeSound sound);

void playSound(const ProbeSound sound) {
  // The player's stream stops while Audio Check plays its own sounds.
  void* handle = audio::Output::get().borrowOutput();
  if (handle) g.uac = static_cast<uac_host_device_handle_t>(handle);
  playSoundBorrowed(sound);
  audio::Output::get().giveBack();
}

void playSoundBorrowed(const ProbeSound sound) {
  const char* name = sound == ProbeSound::Tone ? text::PLAY_TONE : text::PLAY_SWEEP;
  uac_host_stream_config_t cfg = {};
  int subframe = 2;
  int alt = 0;
  if (!chooseFormat(cfg, subframe, alt)) {
    Locked lock;
    appendf(g.playText, text::R_NO_FORMAT, name);
    g.problem = text::PROBLEM_NO_FORMAT;
    return;
  }
  {
    Locked lock;
    g.phase = ProbePhase::Playing;
    appendf(g.playText, text::R_STARTING_FORMAT, name, alt, static_cast<unsigned>(cfg.sample_freq), cfg.channels,
            cfg.bit_resolution);
  }
  saveReportFirst();
  cfg.flags = FLAG_STREAM_SUSPEND_AFTER_START;  // set the level before any sound
  const esp_err_t startErr = uac_host_device_start(g.uac, &cfg);
  if (startErr != ESP_OK) {
    Locked lock;
    appendf(g.playText, text::R_START_ERR_FORMAT, name, static_cast<unsigned>(cfg.sample_freq), cfg.channels,
            cfg.bit_resolution, plainReason(startErr), errName(startErr));
    g.problem = formatted(text::PROBLEM_START_FORMAT, plainReason(startErr));
    g.phase = ProbePhase::Ready;
    return;
  }
  if (g.descMute) uac_host_device_set_mute(g.uac, false);  // some earbuds power up muted
  if (!g.volumeKnown) {
    // First stream: find out whether the earbuds take a volume, and start quiet
    // (20 % of their range, samples at -20 dBFS; without it -30 dBFS).
    const esp_err_t volErr =
        g.descVolume ? uac_host_device_set_volume(g.uac, static_cast<uint8_t>(volumeNow())) : ESP_ERR_NOT_SUPPORTED;
    Locked lock;
    g.volumeKnown = true;
    g.deviceVolume = volErr == ESP_OK;
    if (g.deviceVolume && !g.toneTouched) g.toneDb = kToneDbWithVolume;
    appendf(g.playText, text::R_VOLUME_FORMAT, volErr == ESP_OK ? text::R_VOLUME_YES : errName(volErr));
  } else if (g.deviceVolume) {
    uac_host_device_set_volume(g.uac, static_cast<uint8_t>(volumeNow()));
  }
  int16_t volumeDb = 0;
  const bool haveDb = g.deviceVolume && uac_host_device_get_volume_db(g.uac, &volumeDb) == ESP_OK;

  const esp_err_t resumeErr = uac_host_device_resume(g.uac);
  uac_host_crossink_info_t ci = {};
  uac_host_crossink_get_info(g.uac, &ci);
  if (ci.bcd_adc >= 0x0200 && ci.clock_id) {
    // USB Audio 2.0: what setting the earbuds' clock did.
    char reads[16];
    snprintf(reads, sizeof(reads), "%lu Hz", static_cast<unsigned long>(ci.rate_read));
    Locked lock;
    appendf(g.playText, text::R_CLOCK_SET_FORMAT, static_cast<unsigned>(ci.rate_set),
            ci.rate_set_err == ESP_OK ? "ok" : errName(ci.rate_set_err), ci.rate_read ? reads : text::R_CLOCK_NOT_READ);
  }
  if (resumeErr != ESP_OK) {
    uac_host_device_stop(g.uac);
    Locked lock;
    appendf(g.playText, text::R_START_ERR_FORMAT, name, static_cast<unsigned>(cfg.sample_freq), cfg.channels,
            cfg.bit_resolution, plainReason(resumeErr), errName(resumeErr));
    g.problem = formatted(text::PROBLEM_START_FORMAT, plainReason(resumeErr));
    g.phase = ProbePhase::Ready;
    return;
  }
  {
    Locked lock;
    g.problem.clear();
  }

  const uint32_t rate = cfg.sample_freq;
  const int channels = cfg.channels;
  const float seconds = sound == ProbeSound::Tone ? 2.0f : 3.0f;
  const uint32_t totalFrames = static_cast<uint32_t>(seconds * rate);
  const uint32_t fadeFrames = rate / 100;  // 10 ms in and out: no clicks
  static uint8_t chunk[kChunkFrames * kMaxChannels * kMaxSubframe];
  float phase = 0.0f;
  uint32_t written = 0;
  uint32_t starvedAtStart = 0;
  bool counting = false;
  esp_err_t writeErr = ESP_OK;
  const uint32_t errorsAtStart = audio::Output::get().transferErrors();
  const float twoPi = 6.28318530718f;
  // The sweep: 100 Hz up to 8 kHz (or just under half the rate), evenly in pitch.
  const float sweepTop = std::min(8000.0f, 0.45f * static_cast<float>(rate));
  const float sweepRatio = sweepTop / 100.0f;
  while (written < totalFrames) {
    const Command cmd = g.command.load();
    if (cmd == Command::Louder || cmd == Command::Quieter) {
      g.command = Command::None;
      applyLevelCommand(cmd, true);
    }
    const float amplitude = powf(10.0f, static_cast<float>(toneDbNow()) / 20.0f);
    const uint32_t frames = std::min<uint32_t>(kChunkFrames, totalFrames - written);
    uint8_t* p = chunk;
    for (uint32_t i = 0; i < frames; i++) {
      const uint32_t n = written + i;
      float freq = 440.0f;
      if (sound == ProbeSound::Sweep) {
        freq = 100.0f * powf(sweepRatio, static_cast<float>(n) / static_cast<float>(totalFrames));
      }
      phase += twoPi * freq / static_cast<float>(rate);
      if (phase >= twoPi) phase -= twoPi;
      float env = 1.0f;
      if (n < fadeFrames) env = static_cast<float>(n) / fadeFrames;
      if (totalFrames - n < fadeFrames) env = static_cast<float>(totalFrames - n) / fadeFrames;
      const float v = sinf(phase) * amplitude * env;
      const int32_t s32 = static_cast<int32_t>(v * 2147483000.0f);
      for (int c = 0; c < channels; c++) {
        // Little-endian, the top `subframe` bytes of the 32-bit sample.
        for (int b = 0; b < subframe; b++) *p++ = static_cast<uint8_t>(s32 >> (8 * (4 - subframe + b)));
      }
    }
    writeErr = uac_host_device_write(g.uac, chunk, static_cast<uint32_t>(p - chunk), pdMS_TO_TICKS(500));
    if (writeErr != ESP_OK || g.uacGone) break;
    written += frames;
    if (!counting && written >= rate / 20) {
      // After 50 ms queued: from here on an empty buffer is an underrun.
      counting = true;
      starvedAtStart = uac_host_crossink_tx_starved_count();
    }
  }
  const uint32_t underruns = counting ? uac_host_crossink_tx_starved_count() - starvedAtStart : 0;
  vTaskDelay(pdMS_TO_TICKS(250));  // let the last 100 ms drain
  const uint32_t errors = audio::Output::get().transferErrors() - errorsAtStart;
  if (!g.uacGone) uac_host_device_stop(g.uac);

  Locked lock;
  appendf(g.playText, text::R_PLAY_FORMAT, name, static_cast<unsigned>(rate), channels, cfg.bit_resolution,
          static_cast<unsigned>(static_cast<uint64_t>(written) * 1000 / rate), static_cast<unsigned>(underruns),
          static_cast<unsigned>(errors));
  if (writeErr != ESP_OK) appendf(g.playText, text::R_WRITE_ERR_FORMAT, errName(writeErr));
  if (haveDb) appendf(g.playText, text::R_LEVEL_DB_FORMAT, g.volumePercent, volumeDb / 256.0);
  g.phase = g.uacGone ? ProbePhase::Waiting : ProbePhase::Ready;
}

// Every pass of the shared output's USB control task.
void probeTurn() {
  closeGoneDevices();
  openNewDevices();
  if (g.uacGone.exchange(false) && g.uac) {
    Locked lock;
    g.uac = nullptr;
    g.phase = ProbePhase::Waiting;
    appendf(g.uacText, "%s", text::R_UAC_GONE);
  }
  const Command cmd = g.command.exchange(Command::None);
  if (cmd == Command::Louder || cmd == Command::Quieter) {
    applyLevelCommand(cmd, false);
  } else if ((cmd == Command::Tone || cmd == Command::Sweep) && g.uac) {
    playSound(cmd == Command::Tone ? ProbeSound::Tone : ProbeSound::Sweep);
  }
}

audio::UsbHooks makeHooks() {
  audio::UsbHooks h;
  h.onNewDevice = newDevice;
  h.onDeviceGone = deviceGone;
  h.onTurn = probeTurn;
  h.beforeOpen = beforeOutputOpen;
  h.onOpened = outputOpened;
  h.onClosed = outputClosed;
  return h;
}

const audio::UsbHooks kHooks = makeHooks();

}  // namespace

bool UsbAudioProbe::start() {
  if (g.started.exchange(true)) return g.phase != ProbePhase::Failed;
  g.mutex = xSemaphoreCreateMutex();
  for (auto& a : g.pendingNewAddr) a = -1;
  for (auto& h : g.pendingGone) h = nullptr;
  g_prevVprintf = esp_log_set_vprintf(captureLog);

  // c.8: the USB host belongs to the audio service (src/audio/AudioOutput);
  // Audio Check watches it through hooks and borrows the output to play.
  audio::Output& out = audio::Output::get();
  const bool wasStarted = out.usbHostStarted();
  out.setHooks(&kHooks);
  std::string header;
  // The USB host whatever the output route (c.9: on the earbuds route it is otherwise never started).
  if (!out.startUsb()) {
    appendf(header, text::R_HOST_FAIL_FORMAT, "see /audio-log.txt");
    Locked lock;
    g.header = header;
    g.phase = ProbePhase::Failed;
    return false;
  }
  g.client = static_cast<usb_host_client_handle_t>(out.usbClient());
  appendf(header, text::R_HOST_OK_FORMAT, esp_get_idf_version());
  appendf(header, text::R_CTRL_MAX_FORMAT,
          crossink_usb_host_ctrl_max > 0 ? crossink_usb_host_ctrl_max : CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE);
  if (wasStarted) {
    // Devices that arrived before Audio Check opened: describe them now.
    uint8_t addrs[kMaxDevices];
    int count = 0;
    if (usb_host_device_addr_list_fill(kMaxDevices, addrs, &count) == ESP_OK) {
      for (int i = 0; i < count; i++) newDevice(addrs[i]);
    }
    void* handle = out.outputHandle();
    if (handle) {
      std::string text;
      describeOpenedOutput(static_cast<uac_host_device_handle_t>(handle), text);
      Locked lock;
      g.uacText += text;
      g.uac = static_cast<uac_host_device_handle_t>(handle);
    }
  }
  {
    Locked lock;
    g.header = header;
    g.phase = g.uac ? ProbePhase::Ready : ProbePhase::Waiting;
  }
  return true;
}

bool UsbAudioProbe::started() const { return g.started.load(); }

void UsbAudioProbe::snapshot(ProbeSnapshot& out, const uint32_t knownVersion) const {
  out.report.clear();
  out.raw.clear();
  if (!g.mutex) {
    out.phase = ProbePhase::Idle;
    out.version = 0;
    return;
  }
  usb_host_lib_info_t libInfo = {};
  const bool haveInfo = usb_host_lib_info(&libInfo) == ESP_OK;
  // Copy the log lines first: they change outside the mutex.
  char logs[kMaxLogLines][kLogLineLen];
  char enumStage[kEnumStageLen];
  int logCount;
  int enumFailures;
  bool enumTooLong;
  portENTER_CRITICAL(&g_logMux);
  logCount = g.logCount;
  memcpy(logs, g.logLines, sizeof(logs));
  enumFailures = g.enumFailures;
  enumTooLong = g.enumTooLong;
  memcpy(enumStage, g.enumStage, sizeof(enumStage));
  portEXIT_CRITICAL(&g_logMux);

  xSemaphoreTake(g.mutex, portMAX_DELAY);
  out.phase = g.phase;
  // The log count and device count are folded in so new errors or devices
  // also count as a change.
  out.version = g.version + static_cast<uint32_t>(logCount) * 7919u + (haveInfo ? libInfo.num_devices : 0) * 104729u;
  out.devices = haveInfo ? libInfo.num_devices : 0;
  out.sawAudio = g.sawAudio;
  out.deviceVolume = g.deviceVolume;
  out.volumePercent = g.volumePercent;
  out.toneDb = g.toneDb;
  bool any = false;
  for (const auto& d : g.devices) any = any || d.used;
  out.described = any;
  out.enumFailed = enumFailures > 0;
  out.problem = g.problem;
  out.saveRequest = g.saveWanted;
  if (out.version != knownVersion) {
    std::string& r = out.report;
    r += g.header;
    appendf(r, text::R_DEVICES_FORMAT, out.devices);
    for (const auto& d : g.devices) {
      if (!d.used) continue;
      r += d.text;
      out.raw += d.raw;
    }
    if (enumFailures > 0) {
      // Plugged in, but USB setup failed: the device never reaches this app,
      // so this comes from the host stack's error lines.
      appendf(r, text::R_ENUM_FAILED_FORMAT, enumFailures, enumStage[0] ? enumStage : "?");
      appendf(r, "%s", enumTooLong ? text::R_ENUM_TOO_LONG : text::R_ENUM_OTHER);
      if (!any) appendf(out.raw, "%s", text::R_RAW_NONE);
    } else if (!any) {
      appendf(r, "%s", text::R_NO_DEVICE);
    }
    if (!g.uacText.empty()) {
      r += g.uacText;
    } else if (any && g.uacRxIface.load() >= 0) {
      appendf(r, "%s", text::R_UAC_RX_ONLY);
    } else if (any) {
      appendf(r, "%s", text::R_UAC_NONE);
    }
    r += g.playText;
    if (logCount > 0) {
      appendf(r, "%s", text::R_HOST_ERRORS);
      const int first = logCount > kMaxLogLines ? logCount - kMaxLogLines : 0;
      for (int i = first; i < logCount; i++) appendf(r, "  %s", logs[i % kMaxLogLines]);
    }
  }
  xSemaphoreGive(g.mutex);
}

void UsbAudioProbe::reportSaved(const uint32_t saveRequest) {
  uint32_t done = g.saveDone.load();
  while (done < saveRequest && !g.saveDone.compare_exchange_weak(done, saveRequest)) {
  }
}

void UsbAudioProbe::play(const ProbeSound sound) {
  if (!g.started) return;
  g.command = sound == ProbeSound::Tone ? Command::Tone : Command::Sweep;
}
void UsbAudioProbe::louder() {
  if (g.started) g.command = Command::Louder;
}
void UsbAudioProbe::quieter() {
  if (g.started) g.command = Command::Quieter;
}

#endif  // AUDIO_CHECK_USB_HOST

}  // namespace apps::audiocheck

#endif  // CROSSFADE_AUDIO
