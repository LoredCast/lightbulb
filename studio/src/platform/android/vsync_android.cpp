// Waits for the display's next refresh, so a frame is drawn from the newest finger
// position and frames never queue up behind the screen.
#include <android/choreographer.h>
#include <android/looper.h>

#include <condition_variable>
#include <mutex>
#include <chrono>
#include <thread>
#include <utility>

#include "platform/platform_android.h"

namespace lb::platform {
namespace {
std::mutex g_mu;
std::condition_variable g_cv;
uint64_t g_ticks = 0;
bool g_wanted = false;
ALooper* g_looper = nullptr;

void on_frame(long, void*) {
  {
    std::lock_guard lk(g_mu);
    ++g_ticks;
  }
  g_cv.notify_all();
}

void run() {
  ALooper* l = ALooper_prepare(0);
  AChoreographer* c = AChoreographer_getInstance();
  {
    std::lock_guard lk(g_mu);
    g_looper = l;
  }
  for (;;) {
    bool want;
    {
      std::lock_guard lk(g_mu);
      want = std::exchange(g_wanted, false);
    }
    if (want) AChoreographer_postFrameCallback(c, on_frame, nullptr);
    ALooper_pollOnce(-1, nullptr, nullptr, nullptr);
  }
}
}  // namespace

void android_wait_vsync() {
  static std::once_flag once;
  std::call_once(once, [] { std::thread(run).detach(); });
  std::unique_lock lk(g_mu);
  uint64_t seen = g_ticks;
  g_wanted = true;
  if (g_looper) ALooper_wake(g_looper);
  g_cv.wait_for(lk, std::chrono::milliseconds(40), [&] { return g_ticks != seen; });
}

}  // namespace lb::platform
