// Build without libusb: the app falls back to the Python USB helper.
#include "platform/usb/usb.h"

namespace lb::platform {

bool native_usb_available() { return false; }

Result<std::unique_ptr<UsbPipe>> open_s5_usb() {
  return err("This build has no native USB support (libusb was not found at build time).");
}

Result<std::unique_ptr<UsbPipe>> open_s5_usb_fd(intptr_t) { return open_s5_usb(); }

}  // namespace lb::platform
