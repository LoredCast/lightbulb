// SMPTE 12M Linear Timecode (LTC) audio decoder, reference encoder, and
// lossless MOV/MP4 timecode sync helper.
//
// Decodes Bi-Phase Mark (Manchester) LTC recorded onto either channel (L or R)
// of a 3.5 mm stereo mic track (e.g. Tentacle Sync, Deity TC-1, Ambient).
// Polarity-independent, supports 23.976, 24, 25, 29.97 DF/NDF, and 30 fps.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "core/result.h"

namespace lb::ltc {

struct LtcFrame {
  uint8_t  hours = 0;
  uint8_t  minutes = 0;
  uint8_t  seconds = 0;
  uint8_t  frames = 0;
  bool     drop_frame = false;
  uint32_t user_bits = 0;         // 8 BCD nibbles (4 bytes)
  double   start_sample = 0.0;    // sample index (relative to buffer start) of bit 0
  double   end_sample = 0.0;      // sample index of end of bit 79
};

struct LtcResult {
  bool        valid = false;
  int         channel = -1;       // 0 = Left, 1 = Right
  uint8_t     hours = 0;
  uint8_t     minutes = 0;
  uint8_t     seconds = 0;
  uint8_t     frames = 0;
  bool        drop_frame = false;
  int32_t     fps_num = 0;        // snapped rational FPS (e.g. 24000/1001, 24/1, 25/1, 30000/1001, 30/1)
  int32_t     fps_den = 1;
  int32_t     fps_base = 24;      // nominal integer timebase (24, 25, or 30)
  int64_t     frame_number = 0;   // SMPTE frame index from 00:00:00:00 (of first validated frame)
  double      frame_start_sample = 0.0; // sample position of that frame inside the scanned buffer
  int64_t     scan_first_sample = 0;    // absolute clip audio sample index of buffer[0]
  uint32_t    frames_decoded = 0; // consecutive valid LTC frames confirmed
  std::string formatted;          // e.g. "14:23:05:12" or "14:23:05;12" (DF)
};

// SMPTE 12M frame-number conversions (handles both Non-Drop-Frame and 29.97 Drop-Frame).
int64_t smpte_to_frame_number(uint8_t hh, uint8_t mm, uint8_t ss, uint8_t ff,
                              int32_t fps_base, bool drop_frame);
void    frame_number_to_smpte(int64_t frame_num, int32_t fps_base, bool drop_frame,
                              uint8_t& hh, uint8_t& mm, uint8_t& ss, uint8_t& ff);
std::string format_timecode(uint8_t hh, uint8_t mm, uint8_t ss, uint8_t ff, bool drop_frame);
std::string format_frame_number(int64_t frame_num, int32_t fps_base, bool drop_frame);

// Compute the exact SMPTE frame number aligned to `target_abs_sample`, given a decoded LtcResult.
int64_t frame_number_at_sample(const LtcResult& r, double target_abs_sample, uint32_t sample_rate);

// Decode LTC from a single mono channel (16-bit PCM with stride `channels`, channel `ch`).
LtcResult decode_pcm_channel(const int16_t* pcm, size_t stereo_frames,
                             uint32_t channels, uint32_t ch, uint32_t sample_rate,
                             int32_t hint_fps_num = 0, int32_t hint_fps_den = 1);

// Auto-detect LTC on Left or Right channel of interleaved 16-bit stereo PCM.
LtcResult decode_pcm_stereo(const int16_t* pcm_lr, size_t stereo_frames, uint32_t sample_rate,
                            int32_t hint_fps_num = 0, int32_t hint_fps_den = 1);

// Decode LTC from the first `max_seconds` of an uncompressed 16-bit PCM WAV file.
LtcResult decode_wav_file(const std::filesystem::path& wav_path, double max_seconds = 4.0,
                          int32_t hint_fps_num = 0, int32_t hint_fps_den = 1);

// Reference Bi-Phase Mark LTC generator (for unit tests and validation).
// Appends one 80-bit LTC frame to `out_mono` (16-bit PCM). `phase` is toggled in-place across frames.
void encode_frame_pcm(uint8_t hh, uint8_t mm, uint8_t ss, uint8_t ff,
                      bool drop_frame, int32_t fps_num, int32_t fps_den,
                      uint32_t sample_rate, int16_t amplitude,
                      int& phase, double& sample_cursor, std::vector<int16_t>& out_mono);

// Standalone regular-movie (.MOV / .MP4) audio-LTC sync via FFmpeg:
// Decodes LTC from the movie's audio track and writes a lossless-video copy (`-c:v copy`)
// with a proper QuickTime `tmcd` timecode track. Optionally replaces the LTC audio channel
// with the clean mono channel from the other side. Never modifies `src_path`.
struct MovieLtcSyncReport {
  std::filesystem::path out_path;
  LtcResult ltc;
  std::string start_timecode;
};

Result<MovieLtcSyncReport> sync_movie_file_ltc(const std::filesystem::path& src_path,
                                               const std::filesystem::path& dst_path = {},
                                               bool strip_ltc_channel = false);

}  // namespace lb::ltc
