// SMPTE 12M Linear Timecode (LTC) audio decoder, reference encoder, and
// lossless MOV/MP4 timecode sync helper.
#include "core/ltc_decoder.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

#include "platform/platform.h"

namespace lb::ltc {

namespace fs = std::filesystem;

namespace {

constexpr uint16_t kLtcSyncWord = 0xBFFCU;  // bits 64..79: 0011 1111 1111 1101 LSB-first

inline int64_t frames_per_day(int32_t fps_base, bool drop_frame) {
  if (drop_frame && fps_base == 30) {
    // 24 hours * 6 blocks/hr * 17982 frames/10min = 2,589,408 frames/day
    return 24LL * 6LL * 17982LL;
  }
  return 24LL * 3600LL * std::max<int32_t>(1, fps_base);
}

std::pair<int32_t, int32_t> snap_ltc_fps(double measured_fps, bool drop_frame,
                                         uint8_t max_ff, int32_t hint_num, int32_t hint_den) {
  if (drop_frame) return {30000, 1001};
  // Candidate SMPTE rates
  struct Cand { int32_t num, den, base; double fps; };
  static constexpr Cand kCands[] = {
      {24000, 1001, 24, 24000.0 / 1001.0},
      {24, 1, 24, 24.0},
      {25, 1, 25, 25.0},
      {30000, 1001, 30, 30000.0 / 1001.0},
      {30, 1, 30, 30.0},
  };
  // If we have a valid camera/clip hint FPS that is very close to measured (within 2.5%),
  // prefer the exact rational rate (e.g. distinguish 23.976 vs 24.000 over short buffers).
  if (hint_num > 0 && hint_den > 0) {
    double hfps = static_cast<double>(hint_num) / hint_den;
    int32_t hbase = static_cast<int32_t>(std::lround(hfps));
    if (max_ff < hbase && std::fabs(measured_fps - hfps) <= hfps * 0.025) {
      // Normalize standard cinema/broadcast rates
      for (const auto& c : kCands) {
        if (std::fabs(hfps - c.fps) < 0.005) return {c.num, c.den};
      }
      return {hint_num, hint_den};
    }
  }
  double best_err = 1e9;
  int best = 0;
  for (int i = 0; i < 5; ++i) {
    if (max_ff >= kCands[i].base) continue;
    double e = std::fabs(measured_fps - kCands[i].fps);
    if (e < best_err) {
      best_err = e;
      best = i;
    }
  }
  return {kCands[best].num, kCands[best].den};
}

bool parse_80bit_word(const uint8_t bits[80], double start_sample, double end_sample, LtcFrame& out) {
  auto b4 = [&](int pos) -> uint8_t {
    return static_cast<uint8_t>((bits[pos] & 1U) | ((bits[pos + 1] & 1U) << 1) |
                                ((bits[pos + 2] & 1U) << 2) | ((bits[pos + 3] & 1U) << 3));
  };
  auto b3 = [&](int pos) -> uint8_t {
    return static_cast<uint8_t>((bits[pos] & 1U) | ((bits[pos + 1] & 1U) << 1) |
                                ((bits[pos + 2] & 1U) << 2));
  };
  auto b2 = [&](int pos) -> uint8_t {
    return static_cast<uint8_t>((bits[pos] & 1U) | ((bits[pos + 1] & 1U) << 1));
  };
  const uint8_t fu = b4(0);
  const uint8_t ft = b2(8);
  const uint8_t su = b4(16);
  const uint8_t st = b3(24);
  const uint8_t mu = b4(32);
  const uint8_t mt = b3(40);
  const uint8_t hu = b4(48);
  const uint8_t ht = b2(56);
  if (fu > 9 || su > 9 || mu > 9 || hu > 9) return false;
  const uint8_t ff = static_cast<uint8_t>(ft * 10 + fu);
  const uint8_t ss = static_cast<uint8_t>(st * 10 + su);
  const uint8_t mm = static_cast<uint8_t>(mt * 10 + mu);
  const uint8_t hh = static_cast<uint8_t>(ht * 10 + hu);
  if (ff > 29 || ss > 59 || mm > 59 || hh > 23) return false;
  uint32_t ub = 0;
  for (int i = 0; i < 8; ++i) {
    ub |= static_cast<uint32_t>(b4(4 + i * 8)) << (i * 4);
  }
  out.hours = hh;
  out.minutes = mm;
  out.seconds = ss;
  out.frames = ff;
  out.drop_frame = (bits[10] != 0);
  out.user_bits = ub;
  out.start_sample = start_sample;
  out.end_sample = end_sample;
  return true;
}

std::string find_ffmpeg_exe() {
  std::string exe = "ffmpeg";
#ifdef _WIN32
  exe += ".exe";
#endif
  std::error_code ec;
  auto local = platform::executable_dir() / exe;
  if (fs::is_regular_file(local, ec)) return local.string();
#ifdef __APPLE__
  for (auto p : {"/opt/homebrew/bin/ffmpeg", "/usr/local/bin/ffmpeg"}) {
    if (fs::is_regular_file(p, ec)) return p;
  }
#endif
  return exe;
}

uint16_t rd16(const uint8_t* p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
uint32_t rd32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

}  // namespace

int64_t smpte_to_frame_number(uint8_t hh, uint8_t mm, uint8_t ss, uint8_t ff,
                              int32_t fps_base, bool drop_frame) {
  const int32_t base = std::max<int32_t>(1, fps_base);
  const int64_t total_mins = static_cast<int64_t>(hh) * 60 + mm;
  int64_t f = (total_mins * 60 + ss) * base + ff;
  if (drop_frame && base == 30) {
    f -= 2LL * (total_mins - total_mins / 10);
  }
  return f;
}

void frame_number_to_smpte(int64_t frame_num, int32_t fps_base, bool drop_frame,
                           uint8_t& hh, uint8_t& mm, uint8_t& ss, uint8_t& ff) {
  const int32_t base = std::max<int32_t>(1, fps_base);
  const int64_t day = frames_per_day(base, drop_frame);
  int64_t f = ((frame_num % day) + day) % day;
  if (drop_frame && base == 30) {
    const int64_t d = f / 17982LL;
    const int64_t m = f % 17982LL;
    const int64_t extra = 18LL * d + (m >= 2 ? 2LL * ((m - 2) / 1798LL) : 0LL);
    f += extra;
  }
  ff = static_cast<uint8_t>(f % base);
  f /= base;
  ss = static_cast<uint8_t>(f % 60);
  f /= 60;
  mm = static_cast<uint8_t>(f % 60);
  hh = static_cast<uint8_t>((f / 60) % 24);
}

std::string format_timecode(uint8_t hh, uint8_t mm, uint8_t ss, uint8_t ff, bool drop_frame) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%02u:%02u:%02u%c%02u",
                unsigned(hh), unsigned(mm), unsigned(ss),
                drop_frame ? ';' : ':', unsigned(ff));
  return buf;
}

std::string format_frame_number(int64_t frame_num, int32_t fps_base, bool drop_frame) {
  uint8_t hh = 0, mm = 0, ss = 0, ff = 0;
  frame_number_to_smpte(frame_num, fps_base, drop_frame, hh, mm, ss, ff);
  return format_timecode(hh, mm, ss, ff, drop_frame);
}

int64_t frame_number_at_sample(const LtcResult& r, double target_abs_sample, uint32_t sample_rate) {
  if (!r.valid || sample_rate == 0 || r.fps_num <= 0 || r.fps_den <= 0) return 0;
  const double fps = static_cast<double>(r.fps_num) / r.fps_den;
  const double ltc_abs_sample = static_cast<double>(r.scan_first_sample) + r.frame_start_sample;
  const double dt_frames = (target_abs_sample - ltc_abs_sample) * fps / static_cast<double>(sample_rate);
  const int64_t day = frames_per_day(r.fps_base, r.drop_frame);
  int64_t fn = r.frame_number + std::llround(dt_frames);
  return ((fn % day) + day) % day;
}

LtcResult decode_pcm_channel(const int16_t* pcm, size_t stereo_frames,
                             uint32_t channels, uint32_t ch, uint32_t sample_rate,
                             int32_t hint_fps_num, int32_t hint_fps_den) {
  LtcResult res;
  if (!pcm || stereo_frames < 256 || channels == 0 || ch >= channels || sample_rate < 8000) return res;

  // Estimate signal RMS / peak to reject near-silent channels cleanly.
  int32_t peak = 0;
  double dc = 0.0;
  const size_t probe_n = std::min<size_t>(stereo_frames, sample_rate);
  for (size_t i = 0; i < probe_n; ++i) {
    int32_t v = pcm[i * channels + ch];
    dc += v;
    int32_t a = v < 0 ? -v : v;
    if (a > peak) peak = a;
  }
  dc /= static_cast<double>(probe_n);
  if (peak < 180) return res;  // below ~-45 dBFS: silence / mic self-noise

  // Nominal half-bit period starts at ~25 fps center (11.5 samples at 48 kHz) so
  // mid = 1.5 * t_half cleanly separates short/long across 23.976..30 fps from bit 0.
  double t_half = static_cast<double>(sample_rate) / 4174.0;
  const double t_half_min = static_cast<double>(sample_rate) / 6800.0;  // >35 fps safety
  const double t_half_max = static_cast<double>(sample_rate) / 2200.0;  // <17 fps safety
  const double dt_glitch  = static_cast<double>(sample_rate) / 14000.0; // ~3.4 samp @ 48 kHz
  const double dt_timeout = static_cast<double>(sample_rate) / 900.0;   // ~53 samp @ 48 kHz

  double hyst = std::max(80.0, peak * 0.08);
  int state = 0;
  double prev_val = 0.0;
  double last_edge = -1.0;
  bool half_pending = false;

  uint8_t ring_bits[80]{};
  double  ring_pos[80]{};
  int     ring_idx = 0;
  int     bits_seen = 0;
  uint16_t sync_reg = 0;

  std::vector<LtcFrame> decoded;

  auto push_bit = [&](uint8_t bit, double edge_pos) {
    ring_bits[ring_idx] = bit;
    ring_pos[ring_idx] = edge_pos;
    ring_idx = (ring_idx + 1) % 80;
    if (bits_seen < 80) ++bits_seen;
    sync_reg = static_cast<uint16_t>((sync_reg >> 1) | (uint16_t(bit) << 15));
    if (sync_reg == kLtcSyncWord && bits_seen >= 80) {
      uint8_t frame_bits[80];
      for (int k = 0; k < 80; ++k) {
        frame_bits[k] = ring_bits[(ring_idx + k) % 80];
      }
      const double end_pos = edge_pos;
      const double start_pos = ring_pos[ring_idx] - 2.0 * t_half;
      LtcFrame f;
      if (parse_80bit_word(frame_bits, std::max(0.0, start_pos), end_pos, f)) {
        decoded.push_back(f);
      }
    }
  };

  for (size_t i = 0; i < stereo_frames; ++i) {
    const double raw = static_cast<double>(pcm[i * channels + ch]);
    dc = dc * 0.996 + raw * 0.004;
    const double v = raw - dc;
    if (state == 0) {
      if (v > hyst) state = 1;
      else if (v < -hyst) state = -1;
      prev_val = v;
      continue;
    }
    bool crossed = (state > 0 && v < -hyst) || (state < 0 && v > hyst);
    if (crossed) {
      // Sub-sample zero-crossing interpolation between (i-1, prev_val) and (i, v)
      double frac = 0.5;
      double dv = v - prev_val;
      if (std::fabs(dv) > 1e-6) {
        frac = std::clamp(-prev_val / dv, 0.0, 1.0);
      }
      double edge = static_cast<double>(i > 0 ? i - 1 : 0) + frac;
      state = -state;
      if (last_edge >= 0.0) {
        const double dt = edge - last_edge;
        if (dt < dt_glitch) {
          // Noise spike; ignore transition
          prev_val = v;
          continue;
        }
        if (dt > dt_timeout) {
          half_pending = false;
          bits_seen = 0;
          sync_reg = 0;
        } else {
          const double mid = 1.5 * t_half;
          if (dt < mid) {
            // Short (half-bit) interval -> pair of shorts = '1' bit
            t_half = std::clamp(t_half * 0.875 + dt * 0.125, t_half_min, t_half_max);
            if (half_pending) {
              push_bit(1, edge);
              half_pending = false;
            } else {
              half_pending = true;
            }
          } else {
            // Long (full-bit) interval -> '0' bit
            t_half = std::clamp(t_half * 0.875 + (dt * 0.5) * 0.125, t_half_min, t_half_max);
            half_pending = false;
            push_bit(0, edge);
          }
        }
      }
      last_edge = edge;
    }
    prev_val = v;
  }

  if (decoded.size() < 2) return res;

  // Find the longest run of consecutive, monotonically advancing SMPTE frames (+1 per frame).
  // Require at least 2 consecutive valid frames to eliminate false positives on speech/music.
  uint8_t max_ff = 0;
  bool any_df = false;
  for (const auto& f : decoded) {
    if (f.frames > max_ff) max_ff = f.frames;
    if (f.drop_frame) any_df = true;
  }
  // Measure average frame duration from consecutive decoded frames
  double sum_df_samp = 0.0;
  int cnt_df_samp = 0;
  for (size_t i = 1; i < decoded.size(); ++i) {
    double d = decoded[i].end_sample - decoded[i - 1].end_sample;
    if (d > sample_rate * 0.025 && d < sample_rate * 0.055) {
      sum_df_samp += d;
      ++cnt_df_samp;
    }
  }
  const double measured_fps = (cnt_df_samp > 0)
                                  ? (static_cast<double>(sample_rate) / (sum_df_samp / cnt_df_samp))
                                  : (static_cast<double>(sample_rate) / (160.0 * t_half));
  auto [fnum, fden] = snap_ltc_fps(measured_fps, any_df, max_ff, hint_fps_num, hint_fps_den);
  const int32_t fbase = std::max<int32_t>(1, static_cast<int32_t>(std::lround(double(fnum) / std::max(1, fden))));
  const int64_t day = frames_per_day(fbase, any_df);

  size_t best_start = 0, best_len = 0;
  size_t cur_start = 0, cur_len = 1;
  for (size_t i = 1; i < decoded.size(); ++i) {
    const int64_t f0 = smpte_to_frame_number(decoded[i - 1].hours, decoded[i - 1].minutes,
                                             decoded[i - 1].seconds, decoded[i - 1].frames, fbase, any_df);
    const int64_t f1 = smpte_to_frame_number(decoded[i].hours, decoded[i].minutes,
                                             decoded[i].seconds, decoded[i].frames, fbase, any_df);
    const double dt_s = decoded[i].end_sample - decoded[i - 1].end_sample;
    const double exp_s = static_cast<double>(sample_rate) * fden / fnum;
    const bool step_ok = (((f1 - f0 + day) % day) == 1) && std::fabs(dt_s - exp_s) < exp_s * 0.15;
    if (step_ok) {
      ++cur_len;
      if (cur_len > best_len) {
        best_len = cur_len;
        best_start = cur_start;
      }
    } else {
      cur_start = i;
      cur_len = 1;
    }
  }
  if (best_len < 2) return res;

  const auto& first = decoded[best_start];
  // Compute exact start_sample of `first` by subtracting exact frame period from end_sample
  const double exact_frame_s = static_cast<double>(sample_rate) * fden / fnum;
  res.valid = true;
  res.channel = static_cast<int>(ch);
  res.hours = first.hours;
  res.minutes = first.minutes;
  res.seconds = first.seconds;
  res.frames = first.frames;
  res.drop_frame = any_df;
  res.fps_num = fnum;
  res.fps_den = fden;
  res.fps_base = fbase;
  res.frame_number = smpte_to_frame_number(first.hours, first.minutes, first.seconds, first.frames, fbase, any_df);
  res.frame_start_sample = first.end_sample - exact_frame_s;
  res.frames_decoded = static_cast<uint32_t>(best_len);
  res.formatted = format_timecode(first.hours, first.minutes, first.seconds, first.frames, any_df);
  return res;
}

LtcResult decode_pcm_stereo(const int16_t* pcm_lr, size_t stereo_frames, uint32_t sample_rate,
                            int32_t hint_fps_num, int32_t hint_fps_den) {
  auto left = decode_pcm_channel(pcm_lr, stereo_frames, 2, 0, sample_rate, hint_fps_num, hint_fps_den);
  auto right = decode_pcm_channel(pcm_lr, stereo_frames, 2, 1, sample_rate, hint_fps_num, hint_fps_den);
  if (left.valid && (!right.valid || left.frames_decoded >= right.frames_decoded)) return left;
  if (right.valid) return right;
  return {};
}

LtcResult decode_wav_file(const fs::path& wav_path, double max_seconds,
                          int32_t hint_fps_num, int32_t hint_fps_den) {
  LtcResult empty;
  std::ifstream fi(wav_path, std::ios::binary);
  if (!fi) return empty;
  uint8_t riff[12];
  if (!fi.read(reinterpret_cast<char*>(riff), 12)) return empty;
  if (std::memcmp(riff, "RIFF", 4) != 0 || std::memcmp(riff + 8, "WAVE", 4) != 0) return empty;

  uint16_t fmt_tag = 0, channels = 0, bps = 0;
  uint32_t rate = 0;
  uint32_t data_bytes = 0;
  std::streamoff data_off = 0;

  while (fi) {
    uint8_t chdr[8];
    if (!fi.read(reinterpret_cast<char*>(chdr), 8)) break;
    uint32_t csize = rd32(chdr + 4);
    if (std::memcmp(chdr, "fmt ", 4) == 0 && csize >= 16) {
      uint8_t fbuf[16];
      if (!fi.read(reinterpret_cast<char*>(fbuf), 16)) break;
      fmt_tag = rd16(fbuf + 0);
      channels = rd16(fbuf + 2);
      rate = rd32(fbuf + 4);
      bps = rd16(fbuf + 14);
      if (csize > 16) fi.seekg(static_cast<std::streamoff>(csize - 16 + (csize & 1U)), std::ios::cur);
    } else if (std::memcmp(chdr, "data", 4) == 0) {
      data_off = fi.tellg();
      data_bytes = csize;
      break;
    } else {
      fi.seekg(static_cast<std::streamoff>(csize + (csize & 1U)), std::ios::cur);
    }
  }
  if (fmt_tag != 1 || bps != 16 || (channels != 1 && channels != 2) || rate < 8000 || data_bytes < 512)
    return empty;

  const size_t max_frames = static_cast<size_t>(std::max(0.5, max_seconds) * rate);
  const size_t avail_frames = data_bytes / (channels * 2U);
  const size_t take_frames = std::min(max_frames, avail_frames);
  std::vector<uint8_t> raw(take_frames * channels * 2U);
  fi.seekg(data_off, std::ios::beg);
  if (!fi.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size())))
    return empty;
  std::vector<int16_t> pcm(take_frames * channels);
  for (size_t i = 0; i < pcm.size(); ++i) {
    pcm[i] = static_cast<int16_t>(rd16(raw.data() + i * 2U));
  }
  if (channels == 2) return decode_pcm_stereo(pcm.data(), take_frames, rate, hint_fps_num, hint_fps_den);
  return decode_pcm_channel(pcm.data(), take_frames, 1, 0, rate, hint_fps_num, hint_fps_den);
}

void encode_frame_pcm(uint8_t hh, uint8_t mm, uint8_t ss, uint8_t ff,
                      bool drop_frame, int32_t fps_num, int32_t fps_den,
                      uint32_t sample_rate, int16_t amplitude,
                      int& phase, double& sample_cursor, std::vector<int16_t>& out_mono) {
  uint8_t bits[80]{};
  auto put_bcd = [&](int pos, uint8_t val, int nbits) {
    for (int i = 0; i < nbits; ++i) bits[pos + i] = static_cast<uint8_t>((val >> i) & 1U);
  };
  put_bcd(0, ff % 10, 4);
  put_bcd(8, ff / 10, 2);
  bits[10] = drop_frame ? 1 : 0;
  put_bcd(16, ss % 10, 4);
  put_bcd(24, ss / 10, 3);
  put_bcd(32, mm % 10, 4);
  put_bcd(40, mm / 10, 3);
  put_bcd(48, hh % 10, 4);
  put_bcd(56, hh / 10, 2);
  for (int i = 0; i < 16; ++i) bits[64 + i] = static_cast<uint8_t>((kLtcSyncWord >> i) & 1U);
  // Bi-Phase Mark polarity correction bit (even number of 0s -> even transitions)
  int ones = 0;
  for (int i = 0; i < 80; ++i) ones += bits[i];
  const int pbit = (fps_num == 25 && fps_den == 1) ? 59 : 27;
  if (ones & 1) bits[pbit] = 1;

  if (phase == 0) phase = 1;
  const double bit_samples = static_cast<double>(sample_rate) * fps_den / (80.0 * std::max(1, fps_num));
  for (int b = 0; b < 80; ++b) {
    // Transition at start of every bit cell
    phase = -phase;
    const double mid = sample_cursor + bit_samples * 0.5;
    const double end = sample_cursor + bit_samples;
    const int64_t s_start = static_cast<int64_t>(std::floor(sample_cursor));
    const int64_t s_mid   = static_cast<int64_t>(std::floor(mid));
    const int64_t s_end   = static_cast<int64_t>(std::floor(end));
    for (int64_t s = s_start; s < s_mid; ++s) out_mono.push_back(static_cast<int16_t>(phase * amplitude));
    if (bits[b]) phase = -phase;  // mid-cell transition for '1'
    for (int64_t s = s_mid; s < s_end; ++s) out_mono.push_back(static_cast<int16_t>(phase * amplitude));
    sample_cursor = end;
  }
}

Result<MovieLtcSyncReport> sync_movie_file_ltc(const fs::path& src_path,
                                               const fs::path& dst_path,
                                               bool strip_ltc_channel) {
  std::error_code ec;
  if (!fs::is_regular_file(src_path, ec)) return err("Source movie does not exist: " + src_path.string());

  const std::string ffmpeg = find_ffmpeg_exe();
  const fs::path tmp_wav = fs::temp_directory_path(ec) /
                           ("lb_ltc_probe_" + std::to_string(std::hash<std::string>{}(src_path.string())) + ".wav");
  auto cleanup_tmp = [&] { fs::remove(tmp_wav, ec); };

  // Extract first 4 seconds of audio as 48 kHz 16-bit stereo PCM for LTC decoding.
  auto ex = platform::run_process(
      {ffmpeg, "-nostdin", "-hide_banner", "-loglevel", "error", "-y",
       "-i", src_path.string(), "-t", "4", "-vn", "-ac", "2", "-ar", "48000",
       "-c:a", "pcm_s16le", tmp_wav.string()},
      src_path.parent_path(), std::chrono::seconds(30));
  if (!ex || ex->timed_out || ex->exit_code != 0) {
    cleanup_tmp();
    return err("FFmpeg audio extract failed (is ffmpeg installed?): " +
               (!ex ? ex.error() : (ex->timed_out ? "timed out" : ex->err)));
  }

  LtcResult ltc = decode_wav_file(tmp_wav, 4.0);
  cleanup_tmp();
  if (!ltc.valid) {
    return err("No SMPTE LTC audio timecode detected on Left or Right channel of " +
               src_path.filename().string());
  }

  // Align LTC to sample 0 of the movie file.
  const int64_t start_fn = frame_number_at_sample(ltc, 0.0, 48000U);
  const std::string start_tc = format_frame_number(start_fn, ltc.fps_base, ltc.drop_frame);

  fs::path out_p = dst_path;
  if (out_p.empty()) {
    out_p = src_path.parent_path() /
            (src_path.stem().string() + "_TC" + src_path.extension().string());
  }

  std::vector<std::string> args = {
      ffmpeg, "-nostdin", "-hide_banner", "-loglevel", "error", "-y",
      "-i", src_path.string(),
      "-map", "0:v", "-map", "0:a",
      "-c:v", "copy",
      "-timecode", start_tc,
  };
  if (strip_ltc_channel) {
    const int clean_ch = (ltc.channel == 0) ? 1 : 0;
    const std::string pan = "pan=stereo|c0=c" + std::to_string(clean_ch) +
                            "|c1=c" + std::to_string(clean_ch);
    std::string ext = out_p.extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    args.push_back("-af");
    args.push_back(pan);
    if (ext == ".mp4" || ext == ".m4v") {
      args.push_back("-c:a"); args.push_back("aac");
      args.push_back("-b:a"); args.push_back("256k");
    } else {
      args.push_back("-c:a"); args.push_back("pcm_s16le");
    }
  } else {
    args.push_back("-c:a");
    args.push_back("copy");
  }
  args.push_back(out_p.string());

  auto remux = platform::run_process(args, src_path.parent_path(), std::chrono::minutes(10));
  if (!remux || remux->timed_out || remux->exit_code != 0) {
    return err("FFmpeg timecode remux failed: " +
               (!remux ? remux.error() : (remux->timed_out ? "timed out" : remux->err)));
  }

  MovieLtcSyncReport rep;
  rep.out_path = out_p;
  rep.ltc = ltc;
  rep.start_timecode = start_tc;
  return rep;
}

}  // namespace lb::ltc
