// One background worker so the UI never blocks on USB, disk or child processes.
// Jobs run strictly one at a time (the camera and the card are single resources).
// Results reach the UI only through post(), which runs on the UI thread in pump().
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "core/result.h"

namespace lb {

class JobContext {
 public:
  // Report progress. Returns false if the user asked to cancel.
  bool progress(const std::string& stage, float fraction);
  bool cancelled() const { return cancel_->load(); }
  // Run `fn` on the UI thread (next frame).
  void post(std::function<void()> fn);

 private:
  friend class JobRunner;
  class JobRunner* runner_ = nullptr;
  std::atomic<bool>* cancel_ = nullptr;
};

struct JobOutcome {
  bool ok = true;
  std::string title;    // "SD card updated"
  std::string message;  // details or error text
  std::string stage;    // the last step reported before it ended ("" if none)
  std::chrono::milliseconds elapsed{0};
  std::chrono::system_clock::time_point finished;
  uint64_t seq = 0;
  // Everything needed to report it: when, what, which step, how long, the full error.
  std::string details() const;
};

class JobRunner {
 public:
  using Fn = std::function<Status(JobContext&)>;
  JobRunner();
  ~JobRunner();

  // quiet jobs (status polling) show no progress and no outcome banner on success.
  void submit(std::string title, Fn fn, bool quiet = false, bool cancellable = false);
  void cancel();
  void post(std::function<void()> fn);  // thread-safe: run fn on the UI thread
  void pump();  // call once per frame on the UI thread
  // Called (from any thread) when there is something new to draw, so the UI can
  // sleep instead of polling. At most one call per pump(). Set before the first submit.
  void set_wake(std::function<void()> fn);

  struct View {
    bool busy = false;
    bool quiet = false;
    bool cancellable = false;
    std::string title, stage;
    float fraction = -1.f;  // <0 => indeterminate
    size_t queued = 0;
    bool user_work = false;  // a non-quiet job is running or waiting
    std::chrono::steady_clock::time_point started{}, stage_since{};  // stage_since: last new step
    std::chrono::milliseconds elapsed() const;
    std::chrono::milliseconds stage_elapsed() const;  // time since the step last changed
  };
  View view() const;
  std::optional<JobOutcome> last_outcome() const;
  bool busy() const { auto v = view(); return v.busy || v.queued > 0; }

 private:
  friend class JobContext;
  struct Item { std::string title; Fn fn; bool quiet; bool cancellable; };
  void loop();
  void wake();

  mutable std::mutex mu_;
  std::condition_variable cv_;
  std::deque<Item> queue_;
  std::deque<std::function<void()>> ui_queue_;
  View view_;
  std::optional<JobOutcome> outcome_;
  uint64_t seq_ = 0;
  std::function<void()> wake_fn_;
  std::atomic<bool> wake_pending_{false};
  std::atomic<bool> cancel_{false};
  std::string logged_stage_;  // worker thread only: last step written to the activity log
  bool stop_ = false;
  std::thread thread_;
};

}  // namespace lb
