/*
 * CrossInk: the Picco's USB Host Library, rebuilt with a larger control
 * transfer limit.
 *
 * The prebuilt Arduino-ESP32 SDK compiles ESP-IDF's usb component with
 * CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE=256, so a device whose
 * configuration descriptor is longer (Apple's USB-C EarPods) fails enumeration
 * at CHECK_SHORT_CONFIG_DESC. pioarduino's custom_sdkconfig would rebuild the
 * whole SDK from a different base config (and without arduino_tinyusb), so
 * instead this library compiles the same usb component sources (src/idf,
 * copied unchanged from ESP-IDF v5.5.5, commit b774170ff46, the commit the
 * prebuilt SDK of platform 55.03.311 was built from) with only that value
 * raised. Its objects are linked directly (libArchive: false), so the linker
 * never pulls the prebuilt libusb.a members.
 *
 * CrossFade: built only with CROSSFADE_AUDIO on a chip with the USB OTG
 * controller; elsewhere these files compile to nothing.
 */
#pragma once

// The host stack's warnings are compiled in beside its errors (the prebuilt SDK
// caps logging at errors). They reach /audio-log.txt through AudioOutput. Its
// info and debug lines, compiled in while wired audio was brought up, are out.
#if defined(ESP_PLATFORM) && defined(CROSSFADE_AUDIO) && CROSSFADE_AUDIO
#define LOG_LOCAL_LEVEL 2  // ESP_LOG_WARN
#endif

#if defined(ESP_PLATFORM)
#include "esp_idf_version.h"
#include "sdkconfig.h"  // #pragma once: the sources' own include is then a no-op
#include "soc/soc_caps.h"
#endif

#if defined(ESP_PLATFORM) && defined(CROSSFADE_AUDIO) && CROSSFADE_AUDIO && defined(SOC_USB_OTG_SUPPORTED) && \
    SOC_USB_OTG_SUPPORTED
#define CROSSINK_USB_HOST_REBUILD 1

// The sources in src/idf must be the usb component of the SDK's own ESP-IDF
// version; a framework update needs them refreshed.
#if ESP_IDF_VERSION != ESP_IDF_VERSION_VAL(5, 5, 5)
#error "EspIdfUsbHost: src/idf is ESP-IDF 5.5.5's usb component; refresh it for this framework"
#endif
#if !CONFIG_USB_HOST_HUBS_SUPPORTED
#error "EspIdfUsbHost: the prebuilt SDK has hub support; ext_hub/ext_port expect it"
#endif

// Long enough for any full-speed audio device's configuration descriptor.
#undef CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE
#define CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE 2048

#else
#define CROSSINK_USB_HOST_REBUILD 0
#endif
