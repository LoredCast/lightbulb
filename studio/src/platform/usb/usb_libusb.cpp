// libusb implementation of UsbPipe for the S5 II service interface.
//
// Linux:   needs the udev rule in packaging/linux (04da:2370 uaccess), no root.
// macOS:   works as is (vendor-class interface, no kernel driver claims it).
// Windows: the interface needs the WinUSB driver (Zadig), exactly as pyusb did.
// Android: open the device with UsbManager and pass its fd to open_s5_usb_fd().
#include <libusb.h>

#include <cstdio>
#include <mutex>

#include "core/log.h"
#include "platform/usb/usb.h"
#ifdef __ANDROID__
#include "platform/platform_android.h"
#endif

namespace lb::platform {

namespace {

std::string usb_err(int rc) { return std::string(libusb_error_name(rc)); }

class Context {
 public:
  static Result<libusb_context*> get() {
    static std::once_flag once;
    static libusb_context* ctx = nullptr;
    static int rc = 0;
    std::call_once(once, [] {
#ifdef __ANDROID__
      // Android apps can't enumerate /dev/bus/usb; devices come in as fds.
      libusb_set_option(nullptr, LIBUSB_OPTION_NO_DEVICE_DISCOVERY);
#endif
      rc = libusb_init(&ctx);
    });
    if (rc != 0) return err("libusb_init failed: " + usb_err(rc));
    return ctx;
  }
};

class LibusbPipe final : public UsbPipe {
 public:
  LibusbPipe(libusb_device_handle* h, int intf, uint8_t ep_out, uint8_t ep_in, size_t mps, std::string how)
      : h_(h), intf_(intf), out_(ep_out), in_(ep_in), mps_(mps), how_(std::move(how)) {}
  ~LibusbPipe() override {
    libusb_release_interface(h_, intf_);
    libusb_close(h_);
#ifdef __ANDROID__
    android_usb_close();
#endif
  }

  Status control(uint16_t windex, int timeout_ms) override {
    int rc = libusb_control_transfer(h_, 0x40, 0, 0, windex, nullptr, 0, unsigned(timeout_ms));
    if (rc < 0) return fail("control", rc);
    return {};
  }

  Status bulk_out(const std::vector<uint8_t>& data, int timeout_ms) override {
    int done = 0;
    int rc = libusb_bulk_transfer(h_, out_, const_cast<uint8_t*>(data.data()), int(data.size()), &done,
                                  unsigned(timeout_ms));
    if (rc == LIBUSB_ERROR_PIPE) (void)libusb_clear_halt(h_, out_);
    if (rc < 0) return fail("bulk out", rc);
    if (size_t(done) != data.size()) return err("short bulk write (" + std::to_string(done) + " bytes)");
    return {};
  }

  Result<std::vector<uint8_t>> bulk_in(size_t max_len, int timeout_ms) override {
    std::vector<uint8_t> buf(max_len);
    int got = 0;
    int rc = libusb_bulk_transfer(h_, in_, buf.data(), int(buf.size()), &got, unsigned(timeout_ms));
    if (rc == LIBUSB_ERROR_PIPE) (void)libusb_clear_halt(h_, in_);
    if (rc < 0) {
      auto s = fail("bulk in", rc);
      return err(s.error());
    }
    buf.resize(size_t(got));
    return buf;
  }

  size_t max_packet() const override { return mps_; }
  bool gone() const override { return gone_; }
  std::string describe() const override { return how_; }

 private:
  Status fail(const char* what, int rc) {
    if (rc == LIBUSB_ERROR_NO_DEVICE) gone_ = true;
    if (rc == LIBUSB_ERROR_TIMEOUT) return err(std::string("timeout (") + what + ")");
    if (rc == LIBUSB_ERROR_NO_DEVICE) return err("The camera was disconnected");
    return err(std::string(what) + ": " + usb_err(rc));
  }

  libusb_device_handle* h_;
  int intf_;
  uint8_t out_, in_;
  size_t mps_;
  std::string how_;
  bool gone_ = false;
};

Result<std::unique_ptr<UsbPipe>> setup(libusb_device_handle* h, std::string how) {
  libusb_device* dev = libusb_get_device(h);
  libusb_set_auto_detach_kernel_driver(h, 1);  // no-op where unsupported

  // Keep the active configuration (setting it again can reset the S5 II).
  int cfg = 0;
  if (libusb_get_configuration(h, &cfg) != 0 || cfg == 0) {
    libusb_config_descriptor* first = nullptr;
    if (libusb_get_config_descriptor(dev, 0, &first) == 0) {
      int rc = libusb_set_configuration(h, first->bConfigurationValue);
      libusb_free_config_descriptor(first);
      if (rc != 0) {
        libusb_close(h);
        return err("Could not configure the camera: " + usb_err(rc));
      }
    }
  }
  libusb_config_descriptor* cd = nullptr;
  int rc = libusb_get_active_config_descriptor(dev, &cd);
  if (rc != 0) {
    libusb_close(h);
    return err("Could not read the USB configuration: " + usb_err(rc));
  }
  // Interface 0, alt 0 (S5IIReadOnly uses cfg[(0, 0)]).
  uint8_t ep_out = 0, ep_in = 0;
  size_t mps = 0;
  int intf_no = -1;
  if (cd->bNumInterfaces > 0 && cd->interface[0].num_altsetting > 0) {
    const libusb_interface_descriptor& id = cd->interface[0].altsetting[0];
    intf_no = id.bInterfaceNumber;
    for (int i = 0; i < id.bNumEndpoints; ++i) {
      const auto& ep = id.endpoint[i];
      bool in = ep.bEndpointAddress & LIBUSB_ENDPOINT_IN;
      bool bulk = (ep.bmAttributes & 0x3) == LIBUSB_TRANSFER_TYPE_BULK;
      if (!bulk) continue;
      if (in && !ep_in) {
        ep_in = ep.bEndpointAddress;
        mps = ep.wMaxPacketSize & 0x7FF;
      } else if (!in && !ep_out) {
        ep_out = ep.bEndpointAddress;
      }
    }
  }
  libusb_free_config_descriptor(cd);
  if (intf_no < 0 || !ep_in || !ep_out || !mps) {
    libusb_close(h);
    return err("The camera's service interface has no bulk endpoints. Is it in USB service mode?");
  }
  rc = libusb_claim_interface(h, intf_no);
  if (rc != 0) {
    libusb_close(h);
    std::string hint;
#if defined(_WIN32)
    hint = " On Windows, install the WinUSB driver for 04DA:2370 with Zadig.";
#elif defined(__linux__)
    hint = " Is another program (rig.py, the old Studio) using the camera?";
#endif
    return err("Could not claim the camera's USB interface: " + usb_err(rc) + "." + hint);
  }
  char buf[96];
  std::snprintf(buf, sizeof buf, "libusb, OUT 0x%02x, IN 0x%02x, %zu-byte packets%s", ep_out, ep_in, mps,
                how.empty() ? "" : how.c_str());
  return std::unique_ptr<UsbPipe>(new LibusbPipe(h, intf_no, ep_out, ep_in, mps, buf));
}

}  // namespace

bool native_usb_available() { return true; }

Result<std::unique_ptr<UsbPipe>> open_s5_usb() {
#ifdef __ANDROID__
  int fd = android_usb_open();
  if (fd == -1) return err("Camera not found. Connect it with a USB-C cable and start it in service mode.");
  if (fd == -2) return err("Allow access to the camera when Android asks, then wait a moment.");
  if (fd < 0) return err("Android could not open the camera. Unplug it and plug it in again.");
  return open_s5_usb_fd(fd);
#else
  auto ctx = Context::get();
  if (!ctx) return err(ctx.error());
  libusb_device** list = nullptr;
  ssize_t n = libusb_get_device_list(*ctx, &list);
  if (n < 0) return err("Could not list USB devices: " + usb_err(int(n)));
  libusb_device* found = nullptr;
  bool normal_usb = false;
  for (ssize_t i = 0; i < n; ++i) {
    libusb_device_descriptor d{};
    if (libusb_get_device_descriptor(list[i], &d) != 0 || d.idVendor != s5::VID) continue;
    if (d.idProduct == 0x2372) normal_usb = true;
    if (d.idProduct == s5::PID) {
      found = list[i];
      break;
    }
  }
  libusb_device_handle* h = nullptr;
  int rc = found ? libusb_open(found, &h) : LIBUSB_ERROR_NOT_FOUND;
  libusb_free_device_list(list, 1);
  if (!found && normal_usb)
    return err("The camera is in normal USB mode (04DA:2372). Switch it off, hold Playback and AF-ON, "
               "then switch it on. Service mode shows a translucent message. Use 04DA:2370 for WinUSB on Windows.");
  if (!found)
    return err("Camera not found (04DA:2370). Connect it by USB and start it in service mode.");
  if (rc != 0) {
    std::string hint;
#if defined(__linux__)
    if (rc == LIBUSB_ERROR_ACCESS)
      hint = " Install packaging/linux/70-lumix-s5ii.rules into /etc/udev/rules.d and replug the camera.";
#elif defined(_WIN32)
    if (rc == LIBUSB_ERROR_NOT_SUPPORTED || rc == LIBUSB_ERROR_ACCESS)
      hint = " Install the WinUSB driver for 04DA:2370 with Zadig.";
#endif
    return err("Could not open the camera: " + usb_err(rc) + "." + hint);
  }
  return setup(h, "");
#endif
}

Result<std::unique_ptr<UsbPipe>> open_s5_usb_fd(intptr_t fd) {
  auto ctx = Context::get();
  if (!ctx) return err(ctx.error());
  libusb_device_handle* h = nullptr;
  int rc = libusb_wrap_sys_device(*ctx, fd, &h);
  if (rc != 0) return err("Could not use the USB device handed in by the system: " + usb_err(rc));
  return setup(h, ", system fd");
}

}  // namespace lb::platform
