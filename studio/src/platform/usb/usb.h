// Native USB access to the camera (libusb on Linux, macOS, Windows and Android).
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "core/result.h"
#include "core/s5_protocol.h"

namespace lb::platform {

// True when this build has libusb compiled in.
bool native_usb_available();

// Finds 04DA:2370 and claims interface 0 (keeps the active configuration, like pyusb).
Result<std::unique_ptr<UsbPipe>> open_s5_usb();

// Android: wraps a file descriptor from UsbManager.openDevice(...).getFileDescriptor().
Result<std::unique_ptr<UsbPipe>> open_s5_usb_fd(intptr_t fd);

}  // namespace lb::platform
