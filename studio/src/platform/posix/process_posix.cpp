// Child processes for Linux, macOS and Android (posix_spawn + pipes + poll).
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

#include "core/shutdown.h"
#include "platform/platform.h"

extern char** environ;

namespace lb::platform {

namespace {

using Clock = std::chrono::steady_clock;

struct Pipe {
  int r = -1, w = -1;
  bool open() {
    int fds[2];
    if (::pipe(fds) != 0) return false;
    r = fds[0];
    w = fds[1];
    ::fcntl(r, F_SETFD, FD_CLOEXEC);
    ::fcntl(w, F_SETFD, FD_CLOEXEC);
    return true;
  }
  void close_r() { if (r >= 0) ::close(r); r = -1; }
  void close_w() { if (w >= 0) ::close(w); w = -1; }
  ~Pipe() { close_r(); close_w(); }
};

Result<pid_t> spawn(const std::vector<std::string>& argv, const fs::path& cwd, Pipe* in, Pipe& out, Pipe& errp) {
  if (argv.empty()) return err("empty command");
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  if (in) posix_spawn_file_actions_adddup2(&fa, in->r, 0);
  else posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_adddup2(&fa, out.w, 1);
  posix_spawn_file_actions_adddup2(&fa, errp.w, 2);

  std::vector<char*> args;
  for (auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
  args.push_back(nullptr);

  // posix_spawn has no portable chdir action; switch cwd around the call.
  // Only the single worker thread spawns, so this is safe in this app.
  std::error_code ec;
  fs::path old = fs::current_path(ec);
  if (!cwd.empty()) fs::current_path(cwd, ec);
  pid_t pid = -1;
  int rc = posix_spawnp(&pid, args[0], &fa, nullptr, args.data(), environ);
  if (!cwd.empty()) fs::current_path(old, ec);
  posix_spawn_file_actions_destroy(&fa);
  if (rc != 0) return err("cannot run " + argv[0] + ": " + std::strerror(rc));
  return pid;
}

void set_nonblock(int fd) { ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK); }

bool read_some(int fd, std::string& into, bool may_retry = false) {
  char buf[4096];
  ssize_t n = ::read(fd, buf, sizeof buf);
  if (n > 0) { into.append(buf, size_t(n)); return true; }
  return n < 0 && (errno == EAGAIN || errno == EINTR) && may_retry;
}

class PosixLineProcess final : public LineProcess {
 public:
  PosixLineProcess(pid_t pid, int in_w, int out_r, int err_r) : pid_(pid), in_(in_w), out_(out_r), err_(err_r) {
    set_nonblock(out_);
    set_nonblock(err_);
    ::signal(SIGPIPE, SIG_IGN);
  }
  ~PosixLineProcess() override {
    ::close(in_);
    // Give the helper a moment to exit cleanly, then make sure it is gone.
    for (int i = 0; i < 20 && alive(); ++i) ::usleep(25000);
    if (alive()) { ::kill(pid_, SIGKILL); ::waitpid(pid_, nullptr, 0); }
    ::close(out_);
    ::close(err_);
  }

  Status write_line(const std::string& line) override {
    std::string s = line + "\n";
    size_t off = 0;
    while (off < s.size()) {
      ssize_t n = ::write(in_, s.data() + off, s.size() - off);
      if (n < 0) {
        if (errno == EINTR) continue;
        return err(std::string("helper stdin: ") + std::strerror(errno));
      }
      off += size_t(n);
    }
    return {};
  }

  Result<std::string> read_line(std::chrono::milliseconds timeout) override {
    auto deadline = Clock::now() + timeout;
    for (;;) {
      if (auto nl = buf_.find('\n'); nl != std::string::npos) {
        std::string line = buf_.substr(0, nl);
        buf_.erase(0, nl + 1);
        return line;
      }
      auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
      if (left <= 0) return err("timed out waiting for the camera");
      if (stopping()) return err("Lightbulb Studio is closing");
      pollfd p[2] = {{out_, POLLIN, 0}, {err_, POLLIN, 0}};
      int rc = ::poll(p, 2, int(std::min<long long>(left, 200)));
      if (rc < 0 && errno != EINTR) return err(std::string("poll: ") + std::strerror(errno));
      if (p[1].revents & POLLIN) read_some(err_, err_buf_);
      if (p[0].revents & (POLLIN | POLLHUP)) {
        if (!read_some(out_, buf_) && (p[0].revents & POLLHUP)) return err("helper exited");
      }
    }
  }

  bool alive() override {
    if (exited_) return false;
    int status = 0;
    pid_t r = ::waitpid(pid_, &status, WNOHANG);
    if (r == pid_) exited_ = true;
    return !exited_;
  }

  std::string drain_stderr() override {
    while (read_some(err_, err_buf_)) {}
    std::string s;
    s.swap(err_buf_);
    if (s.size() > 4000) s = "..." + s.substr(s.size() - 4000);
    return s;
  }

 private:
  pid_t pid_;
  int in_, out_, err_;
  std::string buf_, err_buf_;
  bool exited_ = false;
};

}  // namespace

Result<ProcessResult> run_process(const std::vector<std::string>& argv, const fs::path& cwd,
                                  std::chrono::milliseconds timeout) {
  Pipe out, errp;
  if (!out.open() || !errp.open()) return err("pipe failed");
  auto pid = spawn(argv, cwd, nullptr, out, errp);
  if (!pid) return err(pid.error());
  out.close_w();
  errp.close_w();
  set_nonblock(out.r);
  set_nonblock(errp.r);

  ProcessResult res;
  auto deadline = Clock::now() + timeout;
  bool out_open = true, err_open = true;
  while (out_open || err_open) {
    auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
    if (left <= 0 || stopping()) { res.timed_out = true; ::kill(*pid, SIGKILL); break; }
    pollfd p[2] = {{out_open ? out.r : -1, POLLIN, 0}, {err_open ? errp.r : -1, POLLIN, 0}};
    int rc = ::poll(p, 2, int(std::min<long long>(left, 200)));
    if (rc < 0 && errno != EINTR) break;
    if (p[0].revents & (POLLIN | POLLHUP)) out_open = read_some(out.r, res.out, true);
    if (p[1].revents & (POLLIN | POLLHUP)) err_open = read_some(errp.r, res.err, true);
  }
  // It may have closed its output and still be running, so keep the time limit.
  int status = 0;
  while (::waitpid(*pid, &status, WNOHANG) == 0) {
    if (!res.timed_out && (Clock::now() > deadline || stopping())) { res.timed_out = true; ::kill(*pid, SIGKILL); }
    ::usleep(10000);
  }
  if (!res.timed_out) res.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
  return res;
}

Result<std::unique_ptr<LineProcess>> spawn_line_process(const std::vector<std::string>& argv, const fs::path& cwd) {
  Pipe in, out, errp;
  if (!in.open() || !out.open() || !errp.open()) return err("pipe failed");
  auto pid = spawn(argv, cwd, &in, out, errp);
  if (!pid) return err(pid.error());
  in.close_r();
  out.close_w();
  errp.close_w();
  auto p = std::make_unique<PosixLineProcess>(*pid, in.w, out.r, errp.r);
  in.w = out.r = errp.r = -1;  // ownership moved
  return std::unique_ptr<LineProcess>(std::move(p));
}

}  // namespace lb::platform
