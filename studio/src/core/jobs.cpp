#include "core/jobs.h"

#include "core/log.h"

namespace lb {

bool JobContext::progress(const std::string& stage, float fraction) {
  {
    std::lock_guard lk(runner_->mu_);
    runner_->view_.stage = stage;
    runner_->view_.fraction = fraction;
  }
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
    }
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
    if (!item.quiet || !st.ok()) {
      if (st.ok()) log_ok(item.title + ": done");
      else log_error(item.title + ": " + st.error());
    }
    {
      std::lock_guard lk(mu_);
      view_ = View{};
      view_.queued = queue_.size();
      if (!item.quiet) outcome_ = JobOutcome{st.ok(), item.title, st.ok() ? "" : st.error(), ++seq_};
    }
    wake();
  }
}

}  // namespace lb
