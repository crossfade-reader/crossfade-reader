// CrossInk: see usb_host_rebuild.h.
#include "UsbHostRebuild.h"
#include "usb_host_rebuild.h"

#if CROSSINK_USB_HOST_REBUILD
const int crossink_usb_host_ctrl_max = CONFIG_USB_HOST_CONTROL_TRANSFER_MAX_SIZE;
#else
const int crossink_usb_host_ctrl_max = 0;
#endif
