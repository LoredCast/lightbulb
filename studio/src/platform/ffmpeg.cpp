// Desktop ProRes writer. No shell, intermediate RGB files or dependency on libav's ABI.
#include <SDL3/SDL.h>

#include "core/raw_movies.h"
#ifndef _WIN32
#include <poll.h>
#endif
#include <cmath>
#include <fstream>

namespace lb {
namespace fs = std::filesystem;
namespace {
std::string utf8(const fs::path& p) {
  auto s = p.u8string();
  return {s.begin(), s.end()};
}

class Encoder final : public MovieWriter {
 public:
  explicit Encoder(fs::path dst)
      : dst_(std::move(dst)),
        tmp_(dst_.parent_path() / "encoding.part.mov"),
        log_(dst_.parent_path() / "ffmpeg.log") {}
  ~Encoder() override {
    if (proc_) {
      if (!SDL_WaitProcess(proc_, false, nullptr)) {
        SDL_KillProcess(proc_, true);
        SDL_WaitProcess(proc_, true, nullptr);
      }
      SDL_DestroyProcess(proc_);
    }
    std::error_code ec;
    fs::remove(tmp_, ec);
    fs::remove(log_, ec);
  }

  Status start(const MovieSpec& s) {
    std::error_code ec;
    const auto dir = fs::absolute(dst_.parent_path(), ec);
    if (ec) return err("Cannot resolve movie folder");
    const bool proxy = s.profile <= 1;
    const std::string rate = std::to_string(s.fps_num) + "/" + std::to_string(s.fps_den);
    std::string exe = "ffmpeg";
#ifdef _WIN32
    exe += ".exe";
#endif
    if (const char* base = SDL_GetBasePath()) {
      auto local = fs::path(base) / exe;
      if (fs::is_regular_file(local, ec)) exe = utf8(local);
    }
#ifdef __APPLE__
    if (exe == "ffmpeg")
      for (auto p : {"/opt/homebrew/bin/ffmpeg", "/usr/local/bin/ffmpeg"})
        if (fs::is_regular_file(p, ec)) {
          exe = p;
          break;
        }
#endif
    std::vector<std::string> args{
        exe,          "-nostdin",    "-hide_banner",
        "-loglevel",  "error",       "-n",
        "-f",         "rawvideo",    "-pixel_format",
        "rgb48le",    "-video_size", std::to_string(s.width) + "x" + std::to_string(s.height),
        "-framerate", rate,          "-i",
        "pipe:0"};
    if (!s.audio.empty()) {
      const auto wav = fs::absolute(s.audio, ec);
      if (ec) return err("Cannot resolve audio file");
      args.insert(args.end(),
                  {"-ss", std::to_string(s.audio_offset), "-i", utf8(wav), "-map", "0:v:0", "-map", "1:a:0",
                   "-c:a", "pcm_s16le", "-af",
                   "aresample=48000,asetrate=" + std::to_string(std::lround(48000 * s.audio_speed)) +
                       ",aresample=48000,apad,atrim=end_sample=" + std::to_string(s.audio_samples)});
    }
    std::string filter;
    if (!s.cube.empty()) {
#ifdef SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING
      if (!fs::copy_file(s.cube, dir / "look.cube", ec))
        return err("Cannot copy proxy LUT " + s.cube.string());
      filter = "lut3d=file=look.cube:interp=tetrahedral,";
#else
      return err("Custom LUTs require SDL 3.4 or newer");
#endif
    }
    filter +=
        "scale=" + std::to_string(s.output_width) + ":" + std::to_string(s.output_height) +
        ":flags=lanczos+accurate_rnd+full_chroma_int:in_range=full:out_range=" + (proxy ? "tv" : "full") +
        ":out_color_matrix=bt709,setsar=1";
    args.insert(args.end(), {"-vf",
                             filter,
                             "-c:v",
                             "prores_ks",
                             "-profile:v",
                             std::to_string(s.profile),
                             "-pix_fmt",
                             s.profile >= 4 ? "yuv444p10le" : "yuv422p10le",
                             "-threads",
                             "4",
                             "-colorspace",
                             "bt709",
                             "-color_range",
                             proxy ? "tv" : "pc",
                             "-timecode",
                             s.timecode,
                             "-write_tmcd",
                             "1",
                             "-movflags",
                             "+use_metadata_tags",
                             "-metadata",
                             "com.apple.quicktime.make=Panasonic",
                             "-metadata",
                             "com.apple.quicktime.model=" + s.product,
                             "-metadata",
                             "reel_name=" + s.reel,
                             "-metadata",
                             "timecode=" + s.timecode,
                             "-metadata:s:v:0",
                             "reel_name=" + s.reel,
                             "-metadata",
                             "comment=" + std::string(proxy ? "Baked display LUT"
                                                            : "Panasonic V-Log / V-Gamut, full range")});
    if (proxy)
      args.insert(args.end(),
                  {"-color_primaries", "bt709", "-color_trc", s.cube.empty() ? "iec61966-2-1" : "bt709"});
    args.push_back(utf8(dir / tmp_.filename()));
    std::vector<const char*> argv;
    for (const auto& arg : args) argv.push_back(arg.c_str());
    argv.push_back(nullptr);
    auto* log = SDL_IOFromFile(utf8(log_).c_str(), "wb");
    if (!log) return err("Cannot open FFmpeg log");
    const auto props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
#ifdef SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING
    SDL_SetStringProperty(props, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, utf8(dir).c_str());
#endif
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_REDIRECT);
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_POINTER, log);
    proc_ = SDL_CreateProcessWithProperties(props);
    std::string reason = SDL_GetError();
    SDL_DestroyProperties(props);
    SDL_CloseIO(log);
    if (!proc_) return err("Could not start FFmpeg. Install ffmpeg on PATH or beside Studio. " + reason);
    in_ = SDL_GetProcessInput(proc_);
    if (!in_) return err("Cannot open FFmpeg input");
    return {};
  }

  Status frame(const std::vector<uint16_t>& rgb, const std::function<bool()>& cancel) override {
    const auto* p = reinterpret_cast<const uint8_t*>(rgb.data());
    size_t left = rgb.size() * 2;
    uint64_t checked = 0;
    while (left) {
      auto now = SDL_GetTicks();
      if (now >= checked) {
        if (cancel()) return err("Export cancelled");
        checked = now + 100;
      }
      auto n = SDL_WriteIO(in_, p, left);
      if (n) {
        p += n;
        left -= n;
        continue;
      }
      if (SDL_GetIOStatus(in_) != SDL_IO_STATUS_NOT_READY || SDL_WaitProcess(proc_, false, nullptr))
        return failure();
#ifndef _WIN32
      int fd =
          int(SDL_GetNumberProperty(SDL_GetIOProperties(in_), SDL_PROP_IOSTREAM_FILE_DESCRIPTOR_NUMBER, -1));
      if (fd >= 0) {
        pollfd f{fd, POLLOUT, 0};
        ::poll(&f, 1, 100);
        continue;
      }
#endif
      SDL_Delay(1);
    }
    return {};
  }
  Status finish(const std::function<bool()>& cancel) override {
    if (!SDL_CloseIO(in_)) return failure();
    in_ = nullptr;
    int rc = -1;
    while (!SDL_WaitProcess(proc_, false, &rc)) {
      if (cancel()) return err("Export cancelled");
      SDL_Delay(20);
    }
    if (rc) return failure();
    std::error_code ec;
    fs::rename(tmp_, dst_, ec);
    if (ec) return err("Cannot finish " + dst_.string() + ": " + ec.message());
    return {};
  }

 private:
  Status failure() {
    std::ifstream f(log_);
    std::string msg;
    for (std::string line; msg.size() < 700 && std::getline(f, line);) msg += line + " ";
    return err("FFmpeg failed. " + (msg.empty() ? "Check prores_ks availability and free space." : msg));
  }
  fs::path dst_, tmp_, log_;
  SDL_Process* proc_ = nullptr;
  SDL_IOStream* in_ = nullptr;
};
}  // namespace
Result<std::unique_ptr<MovieWriter>> start_ffmpeg(const MovieSpec& spec) {
  auto encoder = std::make_unique<Encoder>(spec.path);
  LB_TRY(encoder->start(spec));
  return std::unique_ptr<MovieWriter>(std::move(encoder));
}
}  // namespace lb
