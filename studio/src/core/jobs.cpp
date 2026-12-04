#include "core/jobs.h"

#include <cctype>

#include "core/log.h"

namespace lb {

namespace {
using SteadyClock = std::chrono::steady_clock;

// "Applying 6K (3/12)" and "Applying 6K (4/12)" are the same step: compare without digits,
// so the activity log gets one line per step, not one per counter tick.
std::string step_key(const std::string& s) {
  std::string k;
  for (char c : s)
    if (!std::isdigit(static_cast<unsigned char>(c))) k += c;
  return k;
}

std::chrono::milliseconds since(SteadyClock::time_point t) {
  if (t == SteadyClock::time_point{}) return std::chrono::milliseconds{0};
  return std::chrono::duration_cast<std::chrono::milliseconds>(SteadyClock::now() - t);
}
}  // namespace

std::chrono::milliseconds JobRunner::View::elapsed() const { return since(started); }
std::chrono::milliseconds JobRunner::View::stage_elapsed() const { return since(stage_since); }

std::string JobOutcome::details() const {
  std::string out = "Lightbulb Studio";
#ifdef LB_VERSION
  out += std::string(" ") + LB_VERSION;
#endif
  out += "\nTime: " + format_entry({finished, ok ? Level::Ok : Level::Error, ""});
  out += "\nTask: " + title + (ok ? " (done)" : " (failed)");
  out += "\nTook: " + format_duration(elapsed);
  if (!stage.empty()) out += "\nLast step: " + stage;
  if (!message.empty()) out += "\n" + std::string(ok ? "Result" : "Error") + ": " + message;
  out += "\n";
  return out;
}

bool JobContext::progress(const std::string& stage, float fraction) {
  bool quiet = false, new_step = false;
  {
    std::lock_guard lk(runner_->mu_);
    if (runner_->view_.stage != stage) runner_->view_.stage_since = SteadyClock::now();
    runner_->view_.stage = stage;
    runner_->view_.fraction = fraction;
    quiet = runner_->view_.quiet;
  }
  // Only the worker thread calls progress(), so logged_stage_ needs no lock.
  if (!stage.empty()) {
    std::string key = step_key(stage);
    new_step = key != runner_->logged_stage_;
    if (new_step) runner_->logged_stage_ = key;
  }
  if (new_step && !quiet) log_info("  " + stage);
  runner_->wake();
  return !cancel_->load();
}

void JobContext::post(std::function<void()> fn) {
  runner_->post(std::move(fn));
}

JobRunner::JobRunner() : thread_([this] { loop(); }) {}

JobRunner::~JobRunner() {
  {
    std::lock_guard lk(mu_);
    stop_ = true;
    queue_.clear();
    cancel_ = true;
  }
  cv_.notify_all();
  thread_.join();
}

void JobRunner::submit(std::string title, Fn fn, bool quiet, bool cancellable) {
  {
    std::lock_guard lk(mu_);
    // Never stack up duplicate quiet polls behind real work.
    if (quiet)
      for (auto& q : queue_)
        if (q.quiet && q.title == title) return;
    queue_.push_back({std::move(title), std::move(fn), quiet, cancellable});
    view_.queued = queue_.size();
  }
  cv_.notify_one();
}

void JobRunner::cancel() { cancel_ = true; }

void JobRunner::post(std::function<void()> fn) {
  {
    std::lock_guard lk(mu_);
    ui_queue_.push_back(std::move(fn));
  }
  wake();
}

void JobRunner::set_wake(std::function<void()> fn) {
  std::lock_guard lk(mu_);
  wake_fn_ = std::move(fn);
}

void JobRunner::wake() {
  if (wake_pending_.exchange(true)) return;
  std::function<void()> fn;
  {
    std::lock_guard lk(mu_);
    fn = wake_fn_;
  }
  if (fn) fn();
}

void JobRunner::pump() {
  wake_pending_ = false;  // before reading state, so a later change wakes us again
  std::deque<std::function<void()>> todo;
  {
    std::lock_guard lk(mu_);
    todo.swap(ui_queue_);
  }
  for (auto& f : todo) f();
}

JobRunner::View JobRunner::view() const {
  std::lock_guard lk(mu_);
  View v = view_;
  v.user_work = v.busy && !v.quiet;
  for (auto& q : queue_) v.user_work |= !q.quiet;
  return v;
}

std::optional<JobOutcome> JobRunner::last_outcome() const {
  std::lock_guard lk(mu_);
  return outcome_;
}

void JobRunner::loop() {
  for (;;) {
    Item item;
    {
      std::unique_lock lk(mu_);
      cv_.wait(lk, [&] { return stop_ || !queue_.empty(); });
      if (stop_) return;
      item = std::move(queue_.front());
      queue_.pop_front();
      cancel_ = false;
      view_ = View{true, item.quiet, item.cancellable, item.title, "", -1.f, queue_.size()};
      view_.started = view_.stage_since = SteadyClock::now();
    }
    logged_stage_.clear();
    if (!item.quiet) log_info(item.title + ": started");
    JobContext ctx;
    ctx.runner_ = this;
    ctx.cancel_ = &cancel_;
    Status st;
    try {
      st = item.fn(ctx);
    } catch (const std::exception& e) {
      st = err(std::string("Unexpected error: ") + e.what());
    } catch (...) {
      st = err("Unexpected error");
    }
    JobOutcome oc;
    {
      std::lock_guard lk(mu_);
      oc.ok = st.ok();
      oc.title = item.title;
      oc.message = st.ok() ? "" : st.error();
      oc.stage = view_.stage;
      oc.elapsed = view_.elapsed();
      oc.finished = std::chrono::system_clock::now();
    }
    bool cancelled = cancel_.load();
    if (!item.quiet || !st.ok()) {
      std::string took = " (" + format_duration(oc.elapsed) + ")";
      if (st.ok()) log_ok(item.title + ": done" + took);
      else
        log_error(item.title + (cancelled ? ": cancelled" : ": failed") + took +
                  (oc.stage.empty() ? "" : " during \"" + oc.stage + "\"") + ": " + st.error());
    }
    {
      std::lock_guard lk(mu_);
      view_ = View{};
      view_.queued = queue_.size();
      if (!item.quiet) {
        oc.seq = ++seq_;
        outcome_ = oc;
      }
    }
    wake();
  }
}

}  // namespace lb
