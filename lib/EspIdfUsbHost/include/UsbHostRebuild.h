/*
 * CrossInk: the Picco's rebuilt ESP-IDF USB Host Library (see
 * src/usb_host_rebuild.h). Including this header is what makes PlatformIO
 * build and link it.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// The control transfer limit the linked USB host library was built with:
// the longest descriptor it can read during enumeration. 0 when this build
// does not carry the rebuilt library (it then uses the prebuilt 256).
extern const int crossink_usb_host_ctrl_max;

#ifdef __cplusplus
}
#endif
