#pragma once

// The board name in a firmware image's board tag (FirmwareBoardTag.h). A header of its own so the card installer
// (card-installer/) names its reader exactly as the firmware does.
//
// The board name derives from the FREEINK_DEVICE_* build flags so every env
// (and any fork built from this source) is tagged automatically. The combined
// X3/X4 ESP32-C3 binary is one compatibility class, tagged "x4".
#if FREEINK_DEVICE_X4PRO
#define CROSSPOINT_BOARD_NAME "x4pro"
#elif FREEINK_DEVICE_X4CLASSIC
#define CROSSPOINT_BOARD_NAME "x4c"
#elif FREEINK_DEVICE_METALIO_EINK4
#define CROSSPOINT_BOARD_NAME "metalio_eink4"
#elif FREEINK_DEVICE_X4 || FREEINK_DEVICE_X3
#define CROSSPOINT_BOARD_NAME "x4"
#elif FREEINK_DEVICE_PAPERMONO
#define CROSSPOINT_BOARD_NAME "papermono"
#elif FREEINK_DEVICE_STICKY
#define CROSSPOINT_BOARD_NAME "sticky"
#elif FREEINK_DEVICE_M5PAPER
#define CROSSPOINT_BOARD_NAME "m5paper"
#elif FREEINK_DEVICE_EEGO_A4
#define CROSSPOINT_BOARD_NAME "eego_a4"
#elif FREEINK_DEVICE_PICCO
#define CROSSPOINT_BOARD_NAME "picco"
#elif FREEINK_DEVICE_MURPHY_M4
#define CROSSPOINT_BOARD_NAME "murphy_m4"
#elif FREEINK_DEVICE_LILYGO
#define CROSSPOINT_BOARD_NAME "lilygo"
#elif FREEINK_DEVICE_M5
#define CROSSPOINT_BOARD_NAME "m5"
#elif FREEINK_DEVICE_MURPHY
#define CROSSPOINT_BOARD_NAME "murphy"
#elif FREEINK_DEVICE_DELINK
#define CROSSPOINT_BOARD_NAME "delink"
#elif FREEINK_DEVICE_ONEPAGE
#define CROSSPOINT_BOARD_NAME "onepage"
#else
#error "FirmwareBoardName: no FREEINK_DEVICE_* flag set; cannot derive board name"
#endif
