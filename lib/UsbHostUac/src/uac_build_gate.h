/*
 * CrossInk: every env compiles this library (PlatformIO's dependency finder
 * does not evaluate the #if around the Audio Check app's include), but only
 * chips with the USB OTG controller have the ESP-IDF USB Host Library. Elsewhere
 * (the X3's ESP32-C3, the native simulator) the sources compile to nothing.
 */
#pragma once

#if defined(ESP_PLATFORM)
#include "soc/soc_caps.h"
#endif

// CrossFade: and only in builds with audio (CROSSFADE_AUDIO).
#if defined(ESP_PLATFORM) && defined(CROSSFADE_AUDIO) && CROSSFADE_AUDIO && defined(SOC_USB_OTG_SUPPORTED) && \
    SOC_USB_OTG_SUPPORTED
#define UAC_HOST_BUILD 1
#else
#define UAC_HOST_BUILD 0
#endif
