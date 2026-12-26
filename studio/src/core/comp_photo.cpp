#include "core/comp_photo.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <numeric>

namespace lb {

namespace {

// Bayer green-channel coarse-to-fine even-step translation alignment (preserves RGGB/BGGR phase!)
std::pair<int, int> estimate_bayer_shift(const uint16_t* ref, const uint16_t* cur,
                                         uint32_t w, uint32_t h, int green_x) {
  if (w < 64 || h < 64) return {0, 0};
  // Sample central 50% crop on a 4x4 grid of green pixels for fast robust SAD
  const int x0 = static_cast<int>((w / 4) & ~1U);
  const int x1 = static_cast<int>(((w * 3) / 4) & ~1U);
  const int y0 = static_cast<int>((h / 4) & ~1U);
  const int y1 = static_cast<int>(((h * 3) / 4) & ~1U);

  auto eval_sad = [&](int dx, int dy, int step) -> uint64_t {
    uint64_t sad = 0;
    uint64_t cnt = 0;
    // Normalize mean brightness so exposure brackets align accurately too!
    double sum_r = 0.0, sum_c = 0.0;
    for (int y = y0; y < y1; y += step * 2) {
      int cy = y + dy;
      if (cy < 0 || cy >= static_cast<int>(h)) continue;
      const uint16_t* rr = ref + static_cast<size_t>(y) * w;
      const uint16_t* cr = cur + static_cast<size_t>(cy) * w;
      for (int x = x0 + green_x; x < x1; x += step * 2) {
        int cx = x + dx;
        if (cx < 0 || cx >= static_cast<int>(w)) continue;
        sum_r += rr[x];
        sum_c += cr[cx];
        cnt++;
      }
    }
    if (cnt == 0) return std::numeric_limits<uint64_t>::max();
    double gain = (sum_c > 1e-3) ? (sum_r / sum_c) : 1.0;
    gain = std::clamp(gain, 0.0625, 16.0);
    for (int y = y0; y < y1; y += step) {
      int cy = y + dy;
      if (cy < 0 || cy >= static_cast<int>(h)) continue;
      const uint16_t* rr = ref + static_cast<size_t>(y) * w;
      const uint16_t* cr = cur + static_cast<size_t>(cy) * w;
      for (int x = x0 + green_x; x < x1; x += step) {
        int cx = x + dx;
        if (cx < 0 || cx >= static_cast<int>(w)) continue;
        double d = static_cast<double>(rr[x]) - static_cast<double>(cr[cx]) * gain;
        sad += static_cast<uint64_t>(std::fabs(d));
      }
    }
    return sad;
  };

  int best_dx = 0, best_dy = 0;
  uint64_t best_sad = eval_sad(0, 0, 8);
  // Coarse search: +/-16 px in steps of 4
  for (int dy = -16; dy <= 16; dy += 4) {
    for (int dx = -16; dx <= 16; dx += 4) {
      if (dx == 0 && dy == 0) continue;
      uint64_t s = eval_sad(dx, dy, 8);
      if (s < best_sad) { best_sad = s; best_dx = dx; best_dy = dy; }
    }
  }
  // Fine search: +/-2 px around coarse optimum (even steps keep CFA phase exact)
  int cdx = best_dx, cdy = best_dy;
  best_sad = eval_sad(cdx, cdy, 4);
  for (int dy = cdy - 2; dy <= cdy + 2; dy += 2) {
    for (int dx = cdx - 2; dx <= cdx + 2; dx += 2) {
      if (dx == cdx && dy == cdy) continue;
      uint64_t s = eval_sad(dx, dy, 4);
      if (s < best_sad) { best_sad = s; best_dx = dx; best_dy = dy; }
    }
  }
  return {best_dx, best_dy};
}

inline uint16_t sample_shifted(const uint16_t* img, uint32_t w, uint32_t h,
                               int x, int y, int dx, int dy) {
  int sx = std::clamp(x + dx, 0, static_cast<int>(w) - 1);
  int sy = std::clamp(y + dy, 0, static_cast<int>(h) - 1);
  // Preserve Bayer parity when clamped to border
  if ((sx & 1) != (x & 1)) sx = (sx > 0) ? (sx - 1) : (sx + 1);
  if ((sy & 1) != (y & 1)) sy = (sy > 0) ? (sy - 1) : (sy + 1);
  return img[static_cast<size_t>(sy) * w + static_cast<size_t>(sx)];
}

void box_blur_2d(const std::vector<float>& src, std::vector<float>& tmp,
                 std::vector<float>& dst, int w, int h, int radius) {
  if (radius <= 0) { dst = src; return; }
  tmp.assign(static_cast<size_t>(w) * h, 0.0f);
  dst.assign(static_cast<size_t>(w) * h, 0.0f);
  const float inv = 1.0f / static_cast<float>(2 * radius + 1);

  for (int y = 0; y < h; ++y) {
    const float* row = src.data() + static_cast<size_t>(y) * w;
    float* out = tmp.data() + static_cast<size_t>(y) * w;
    float acc = 0.0f;
    for (int k = -radius; k <= radius; ++k)
      acc += row[std::clamp(k, 0, w - 1)];
    for (int x = 0; x < w; ++x) {
      out[x] = acc * inv;
      acc += row[std::clamp(x + radius + 1, 0, w - 1)] - row[std::clamp(x - radius, 0, w - 1)];
    }
  }
  for (int x = 0; x < w; ++x) {
    float acc = 0.0f;
    for (int k = -radius; k <= radius; ++k)
      acc += tmp[static_cast<size_t>(std::clamp(k, 0, h - 1)) * w + x];
    for (int y = 0; y < h; ++y) {
      dst[static_cast<size_t>(y) * w + x] = acc * inv;
      acc += tmp[static_cast<size_t>(std::clamp(y + radius + 1, 0, h - 1)) * w + x]
           - tmp[static_cast<size_t>(std::clamp(y - radius, 0, h - 1)) * w + x];
    }
  }
}

void put_le16(std::vector<uint8_t>& b, uint16_t v) {
  b.push_back(static_cast<uint8_t>(v & 0xFF));
  b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}
void put_le32(std::vector<uint8_t>& b, uint32_t v) {
  b.push_back(static_cast<uint8_t>(v & 0xFF));
  b.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
  b.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
  b.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

}  // namespace

Result<std::vector<uint16_t>> focus_stack_bayer(const std::vector<const uint16_t*>& frames,
                                                uint32_t width, uint32_t height,
                                                uint16_t black_level, uint8_t cfa_phase,
                                                const FocusStackOptions& opt,
                                                std::vector<std::pair<int, int>>* shifts_out) {
  (void)black_level;
  if (frames.size() < 2) return Error("Focus stacking requires at least 2 frames.");
  if (width < 4 || height < 4 || (width & 1U) || (height & 1U))
    return Error("Invalid Bayer dimensions for focus stacking.");

  if (std::find(frames.begin(), frames.end(), nullptr) != frames.end()) return Error("Missing Bayer frame.");
  const int green_x = (cfa_phase == 1 || cfa_phase == 2) ? 0 : 1;
  const size_t n = frames.size();
  const int bw = static_cast<int>(width / 2);
  const int bh = static_cast<int>(height / 2);
  const size_t cells = static_cast<size_t>(bw) * bh;

  std::vector<std::pair<int, int>> shifts(n, {0, 0});
  if (opt.align) {
    for (size_t i = 1; i < n; ++i)
      shifts[i] = estimate_bayer_shift(frames[0], frames[i], width, height, green_x);
  }
  if (shifts_out) *shifts_out = shifts;

  // Compute smoothed multi-scale Modified Laplacian focus energy on each 2x2 Bayer superpixel
  std::vector<std::vector<float>> energies(n, std::vector<float>(cells, 0.0f));
  std::vector<float> raw_e(cells), tmp_e(cells), fine_e(cells), coarse_e(cells);
  const int rad = std::clamp(opt.smooth_radius, 1, 16);

  for (size_t i = 0; i < n; ++i) {
    const uint16_t* f = frames[i];
    const auto [dx, dy] = shifts[i];
    // Extract superpixel green average into raw_e, then compute 2-scale Modified Laplacian
    std::vector<float> luma(cells, 0.0f);
    for (int by = 0; by < bh; ++by) {
      int y = by * 2;
      for (int bx = 0; bx < bw; ++bx) {
        int x = bx * 2;
        float g1 = static_cast<float>(sample_shifted(f, width, height, x + green_x, y, dx, dy));
        float g2 = static_cast<float>(sample_shifted(f, width, height, x + 1 - green_x, y + 1, dx, dy));
        luma[static_cast<size_t>(by) * bw + bx] = 0.5f * (g1 + g2);
      }
    }
    for (int by = 0; by < bh; ++by) {
      int ym = std::max(0, by - 1), yp = std::min(bh - 1, by + 1);
      int ym2 = std::max(0, by - 2), yp2 = std::min(bh - 1, by + 2);
      for (int bx = 0; bx < bw; ++bx) {
        int xm = std::max(0, bx - 1), xp = std::min(bw - 1, bx + 1);
        int xm2 = std::max(0, bx - 2), xp2 = std::min(bw - 1, bx + 2);
        float c = luma[static_cast<size_t>(by) * bw + bx];
        // Scale 1 (1-superpixel Modified Laplacian) + Scale 2 (2-superpixel Modified Laplacian)
        float ml1 = std::fabs(2.0f * c - luma[static_cast<size_t>(by) * bw + xm] - luma[static_cast<size_t>(by) * bw + xp])
                  + std::fabs(2.0f * c - luma[static_cast<size_t>(ym) * bw + bx] - luma[static_cast<size_t>(yp) * bw + bx]);
        float ml2 = std::fabs(2.0f * c - luma[static_cast<size_t>(by) * bw + xm2] - luma[static_cast<size_t>(by) * bw + xp2])
                  + std::fabs(2.0f * c - luma[static_cast<size_t>(ym2) * bw + bx] - luma[static_cast<size_t>(yp2) * bw + bx]);
        raw_e[static_cast<size_t>(by) * bw + bx] = ml1 + 0.5f * ml2;
      }
    }
    box_blur_2d(raw_e, tmp_e, fine_e, bw, bh, rad);
    box_blur_2d(fine_e, tmp_e, coarse_e, bw, bh, rad);
    energies[i] = coarse_e;
  }

  // Blend pixels with sharp soft-max weights per 2x2 superpixel (preserves Bayer color ratios!)
  std::vector<uint16_t> out(static_cast<size_t>(width) * height, 0);
  const float pwr = std::clamp(opt.sharpness_power, 1.0f, 12.0f);
  std::vector<float> wt(n);

  for (int by = 0; by < bh; ++by) {
    int y = by * 2;
    for (int bx = 0; bx < bw; ++bx) {
      int x = bx * 2;
      const size_t ci = static_cast<size_t>(by) * bw + bx;
      float emax = 0.0f;
      for (size_t i = 0; i < n; ++i) emax = std::max(emax, energies[i][ci]);

      float wsum = 0.0f;
      if (emax <= 1e-4f) {
        for (size_t i = 0; i < n; ++i) wt[i] = 1.0f / static_cast<float>(n);
        wsum = 1.0f;
      } else {
        for (size_t i = 0; i < n; ++i) {
          float r = energies[i][ci] / emax;
          wt[i] = (r > 0.25f) ? std::pow(r, pwr) : 0.0f;
          wsum += wt[i];
        }
        if (wsum <= 1e-6f) { wt[0] = 1.0f; wsum = 1.0f; }
      }
      const float inv_w = 1.0f / wsum;
      for (int py = 0; py < 2; ++py) {
        for (int px = 0; px < 2; ++px) {
          float acc = 0.0f;
          for (size_t i = 0; i < n; ++i) {
            if (wt[i] == 0.0f) continue;
            acc += wt[i] * static_cast<float>(
                sample_shifted(frames[i], width, height, x + px, y + py, shifts[i].first, shifts[i].second));
          }
          int v = static_cast<int>(std::lround(acc * inv_w));
          out[static_cast<size_t>(y + py) * width + static_cast<size_t>(x + px)] =
              static_cast<uint16_t>(std::clamp(v, 0, 65535));
        }
      }
    }
  }
  return out;
}

Result<std::vector<uint16_t>> hdr_merge_bayer(const std::vector<const uint16_t*>& frames,
                                              uint32_t width, uint32_t height,
                                              uint16_t black_level, uint8_t cfa_phase,
                                              const HdrMergeOptions& opt,
                                              std::vector<std::pair<int, int>>* shifts_out,
                                              std::vector<float>* ev_offsets_out) {
  if (frames.size() < 2) return Error("HDR merging requires at least 2 bracketed frames.");
  if (width < 4 || height < 4 || (width & 1U) || (height & 1U))
    return Error("Invalid Bayer dimensions for HDR merging.");

  if (std::find(frames.begin(), frames.end(), nullptr) != frames.end()) return Error("Missing Bayer frame.");
  const int green_x = (cfa_phase == 1 || cfa_phase == 2) ? 0 : 1;
  const size_t n = frames.size();
  const float blk = static_cast<float>(black_level);
  const float sat = 63500.0f;
  const float range = std::max(1000.0f, sat - blk);

  std::vector<std::pair<int, int>> shifts(n, {0, 0});
  if (opt.align) {
    for (size_t i = 1; i < n; ++i)
      shifts[i] = estimate_bayer_shift(frames[0], frames[i], width, height, green_x);
  }
  if (shifts_out) *shifts_out = shifts;

  // Estimate per-frame exposure multiplier relative to frame 0 using robust median ratio
  // over mutually well-exposed pixels ([blk+1000 .. 52000]).
  std::vector<float> rel_gain(n, 1.0f);  // frame_i / frame_0 in linear light
  std::vector<float> ratios;
  ratios.reserve(16384);
  const int step = std::max(2, static_cast<int>(std::min(width, height) / 64) & ~1);

  for (size_t i = 1; i < n; ++i) {
    ratios.clear();
    const auto [dx, dy] = shifts[i];
    for (int y = 0; y < static_cast<int>(height); y += step) {
      for (int x = green_x; x < static_cast<int>(width); x += step) {
        float r0 = static_cast<float>(frames[0][static_cast<size_t>(y) * width + x]) - blk;
        float ri = static_cast<float>(sample_shifted(frames[i], width, height, x, y, dx, dy)) - blk;
        if (r0 > 1200.0f && r0 < 48000.0f && ri > 1200.0f && ri < 48000.0f) {
          ratios.push_back(ri / r0);
        }
      }
    }
    if (ratios.size() >= 16) {
      size_t mid = ratios.size() / 2;
      std::nth_element(ratios.begin(), ratios.begin() + mid, ratios.end());
      rel_gain[i] = std::clamp(ratios[mid], 0.015625f, 64.0f);
    } else {
      // Fallback to frame mean ratio
      double s0 = 0.0, si = 0.0;
      for (int y = 0; y < static_cast<int>(height); y += step * 2) {
        for (int x = green_x; x < static_cast<int>(width); x += step * 2) {
          s0 += std::max(0.0f, static_cast<float>(frames[0][static_cast<size_t>(y) * width + x]) - blk);
          si += std::max(0.0f, static_cast<float>(sample_shifted(frames[i], width, height, x, y, dx, dy)) - blk);
        }
      }
      rel_gain[i] = (s0 > 1.0) ? std::clamp(static_cast<float>(si / s0), 0.015625f, 64.0f) : 1.0f;
    }
  }

  // Pick median exposure as the 0 EV anchor so output matches middle exposure naturally
  std::vector<float> sorted_g = rel_gain;
  std::sort(sorted_g.begin(), sorted_g.end());
  const float anchor = sorted_g[n / 2];
  std::vector<float> norm_scale(n, 1.0f);
  std::vector<float> ev_off(n, 0.0f);
  for (size_t i = 0; i < n; ++i) {
    norm_scale[i] = anchor / rel_gain[i];
    ev_off[i] = std::log2(rel_gain[i] / anchor);
  }
  if (ev_offsets_out) *ev_offsets_out = ev_off;

  const float bias = std::pow(2.0f, std::clamp(opt.exposure_bias_ev, -4.0f, 4.0f));
  const float roll = std::clamp(opt.highlight_rolloff, 0.0f, 1.0f);
  // Knee point above which recovered HDR highlights smoothly compress into 16-bit sensor headroom
  const float knee = range * (1.0f - 0.35f * roll);
  const float head = std::max(100.0f, range - knee);

  std::vector<uint16_t> out(static_cast<size_t>(width) * height, 0);
  for (uint32_t y = 0; y < height; ++y) {
    for (uint32_t x = 0; x < width; ++x) {
      float acc = 0.0f;
      float wsum = 0.0f;
      float darkest_lin = 0.0f;
      float min_gain = 1e9f;

      for (size_t i = 0; i < n; ++i) {
        float raw = static_cast<float>(
            sample_shifted(frames[i], width, height, static_cast<int>(x), static_cast<int>(y),
                           shifts[i].first, shifts[i].second));
        float lin = std::max(0.0f, raw - blk);
        float z = std::clamp(lin / range, 0.0f, 1.0f);

        if (rel_gain[i] < min_gain) {
          min_gain = rel_gain[i];
          darkest_lin = lin * norm_scale[i];
        }

        // Smooth Debevec/hat weight: rejects clipped highlights (z > 0.96) and boosts SNR of brighter clean frames
        float wt = 0.0f;
        if (z < 0.96f) {
          float hi_fade = (z > 0.80f) ? (0.96f - z) / 0.16f : 1.0f;
          float lo_fade = (z < 0.04f) ? (0.05f + 0.95f * (z / 0.04f)) : 1.0f;
          // Higher-exposure (brighter) unclipped frames have lower read noise -> weight by rel_gain
          wt = hi_fade * lo_fade * std::sqrt(std::max(0.05f, rel_gain[i] / anchor));
        }
        if (wt > 0.0f) {
          acc += wt * (lin * norm_scale[i]);
          wsum += wt;
        }
      }

      float hdr_lin = (wsum > 1e-6f) ? (acc / wsum) : darkest_lin;
      hdr_lin *= bias;

      if (roll > 0.01f && hdr_lin > knee) {
        float over = hdr_lin - knee;
        hdr_lin = knee + head * (over / (over + head));
      }
      int v = static_cast<int>(std::lround(hdr_lin + blk));
      out[static_cast<size_t>(y) * width + x] = static_cast<uint16_t>(std::clamp(v, 0, 65535));
    }
  }
  return out;
}

Status write_tiff_rgb16(const std::filesystem::path& path,
                        const uint16_t* rgb16, uint32_t width, uint32_t height) {
  if (!rgb16 || width == 0 || height == 0) return Error("Invalid RGB16 image for TIFF export.");
  if (uint64_t(width)*height > (UINT32_MAX - 160U)/6U) return Error("Image exceeds classic TIFF limits.");
  const uint32_t img_bytes = width * height * 3U * 2U;

  // Baseline little-endian TIFF. Unsigned integers are the default.
  std::vector<uint8_t> hdr;
  hdr.reserve(256);
  hdr.push_back('I'); hdr.push_back('I');
  put_le16(hdr, 42);
  put_le32(hdr, 8);  // IFD0 offset

  const uint16_t num_tags = 10;
  put_le16(hdr, num_tags);
  const uint32_t extra_off = 8U + 2U + num_tags * 12U + 4U;  // BitsPerSample (6 B)
  const uint32_t strip_off = (extra_off + 8U + 15U) & ~15U;

  auto tag = [&](uint16_t id, uint16_t type, uint32_t count, uint32_t val) {
    put_le16(hdr, id);
    put_le16(hdr, type);
    put_le32(hdr, count);
    put_le32(hdr, val);
  };
  tag(256, 4, 1, width);          // ImageWidth
  tag(257, 4, 1, height);         // ImageLength
  tag(258, 3, 3, extra_off);      // BitsPerSample = 16,16,16
  tag(259, 3, 1, 1);              // Compression = None
  tag(262, 3, 1, 2);              // PhotometricInterpretation = RGB
  tag(273, 4, 1, strip_off);      // StripOffsets
  tag(277, 3, 1, 3);              // SamplesPerPixel = 3
  tag(278, 4, 1, height);         // RowsPerStrip
  tag(279, 4, 1, img_bytes);      // StripByteCounts
  tag(284, 3, 1, 1);              // PlanarConfiguration = Chunky
  put_le32(hdr, 0);               // Next IFD = 0

  put_le16(hdr, 16); put_le16(hdr, 16); put_le16(hdr, 16);
  while (hdr.size() < strip_off) hdr.push_back(0);

  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  if (!f) return Error("Cannot open TIFF for writing: " + path.string());
  f.write(reinterpret_cast<const char*>(hdr.data()), static_cast<std::streamsize>(hdr.size()));
  f.write(reinterpret_cast<const char*>(rgb16), static_cast<std::streamsize>(img_bytes));
  if (!f) return Error("Failed writing TIFF payload: " + path.string());
  return {};
}

Result<CompPhotoReport> run_comp_photo_clip(const RawClipDetail& clip,
                                            bool hdr_mode,
                                            size_t first_frame, size_t last_frame,
                                            const std::filesystem::path& out_dir,
                                            const FocusStackOptions& fs_opt,
                                            const HdrMergeOptions& hdr_opt,
                                            bool also_write_tiff,
                                            std::function<void(float, const std::string&)> progress) {
  if (clip.frames.size() < 2) return Error("Clip must contain at least 2 frames.");
  first_frame = std::min(first_frame, clip.frames.size() - 1);
  last_frame  = std::min(last_frame, clip.frames.size() - 1);
  if (last_frame <= first_frame) return Error("Select at least 2 frames (Start < End).");

  const size_t count = last_frame - first_frame + 1;
  if (count > 24) return Error("Maximum 24 frames per computational stack.");

  std::vector<std::vector<uint16_t>> decoded(count);
  std::vector<const uint16_t*> ptrs(count, nullptr);
  for (size_t i = 0; i < count; ++i) {
    if (progress)
      progress(0.5f * static_cast<float>(i) / static_cast<float>(count),
               "Decoding RAW frame " + std::to_string(first_frame + i + 1) + " / " + std::to_string(last_frame + 1));
    auto fr = decode_s5rv_frame_at(clip, first_frame + i, nullptr);
    if (!fr) return Error(fr.error());
    decoded[i] = std::move(*fr);
    ptrs[i] = decoded[i].data();
  }

  CompPhotoReport rep;
  rep.width = clip.info.width;
  rep.height = clip.info.height;
  rep.frames_merged = count;

  if (progress) progress(0.6f, hdr_mode ? "Aligning & merging HDR stack..." : "Aligning & focus-stacking frames...");
  Result<std::vector<uint16_t>> merged = hdr_mode
      ? hdr_merge_bayer(ptrs, clip.info.width, clip.info.height,
                        clip.info.black_level, clip.info.cfa_phase,
                        hdr_opt, &rep.shifts, &rep.ev_offsets)
      : focus_stack_bayer(ptrs, clip.info.width, clip.info.height,
                          clip.info.black_level, clip.info.cfa_phase,
                          fs_opt, &rep.shifts);
  if (!merged) return Error(merged.error());
  decoded.clear();  // release source frames before the full-resolution TIFF allocation

  std::error_code ec;
  std::filesystem::create_directories(out_dir, ec);
  std::string stem = clip.info.path.stem().string() + (hdr_mode ? "_HDR" : "_FOCUS");
  rep.output_dng = out_dir / (stem + ".dng");

  if (progress) progress(0.85f, "Writing 16-bit CinemaDNG...");
  DngFrameParams dp;
  dp.body_id     = lb_raw_id(clip.info.file_flags);
  dp.width       = clip.info.width;
  dp.height      = clip.info.height;
  dp.black_level = clip.info.black_level;
  dp.cfa_phase   = clip.info.cfa_phase;
  dp.fps_num     = clip.info.fps_num ? static_cast<int32_t>(clip.info.fps_num) : 24000;
  dp.fps_den     = clip.info.fps_den ? static_cast<int32_t>(clip.info.fps_den) : 1001;
  dp.dng_bits    = 16;
  dp.dng_lj92    = false;
  dp.iso         = clip.iso;
  auto dng_bytes = build_cinemadng_frame(dp, merged->data());
  if (!dng_bytes) return Error(dng_bytes.error());
  {
    std::ofstream f(rep.output_dng, std::ios::binary | std::ios::trunc);
    if (!f) return Error("Cannot write DNG: " + rep.output_dng.string());
    f.write(reinterpret_cast<const char*>(dng_bytes->data()),
            static_cast<std::streamsize>(dng_bytes->size()));
    if (!f) return Error("Failed writing DNG bytes.");
  }

  if (also_write_tiff) {
    if (progress) progress(0.92f, "Demosaicing & writing 16-bit RGB TIFF...");
    auto rgb16 = render_s5rv_rgb16(merged->data(), clip.info);
    if (rgb16.empty()) return Error("Invalid Bayer geometry for TIFF.");
    rep.output_tiff = out_dir / (stem + ".tif");
    auto ts = write_tiff_rgb16(rep.output_tiff, rgb16.data(), clip.info.width, clip.info.height);
    if (!ts) return Error(ts.error());
  }

  if (progress) progress(1.0f, "Done");
  return rep;
}

}  // namespace lb
