/*
 * CrossInk: the usb_host_uac component's Kconfig options. This copy is built
 * by PlatformIO against the prebuilt Arduino-ESP32 SDK, which has no Kconfig
 * entry for it, so the values are fixed here (the component defaults, except
 * UAC_FREQ_NUM_MAX, raised so the Audio Check app sees every listed rate).
 */
#pragma once

// CONFIG_UAC_PRINTF_CONFIGURATION_DESCRIPTOR stays undefined: no console dump.
#ifndef CONFIG_UAC_DEV_ADDR_LIST_MAX
#define CONFIG_UAC_DEV_ADDR_LIST_MAX 6
#endif
#ifndef CONFIG_UAC_FREQ_NUM_MAX
#define CONFIG_UAC_FREQ_NUM_MAX 8
#endif
#ifndef CONFIG_UAC_NUM_ISOC_URBS
#define CONFIG_UAC_NUM_ISOC_URBS 3
#endif
#ifndef CONFIG_UAC_NUM_PACKETS_PER_URB
#define CONFIG_UAC_NUM_PACKETS_PER_URB 3
#endif
#ifndef CONFIG_UAC_RINGBUF_SAFE_DELETE_WAITING_MS
#define CONFIG_UAC_RINGBUF_SAFE_DELETE_WAITING_MS 50
#endif

// What the component's CMake (cu_pkg_define_version) defines from its version.
#define USB_HOST_UAC_VER_MAJOR 1
#define USB_HOST_UAC_VER_MINOR 5
#define USB_HOST_UAC_VER_PATCH 0
