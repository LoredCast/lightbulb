#pragma once
// Linear, zero-seeded RCM stripes only. Each stripe resets the four CFA
// predictors. Bits within a byte arrive low bit first, codes MSB first.
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

#include "core/result.h"
#include "s5rv_rcm_profiles.h"

namespace lb::rcm {
struct Code {
  uint16_t word;
  uint8_t length;
};
using Table = std::array<Code, 17>;
// RW2 tag 0x40 on FW 3.7. Clip is 0x3fff: the last two entries overlap
// category 14 and cannot occur in a valid stock 14-bit stream.
inline constexpr Table still = {{{62, 6},
                                 {126, 7},
                                 {61, 6},
                                 {28, 5},
                                 {12, 4},
                                 {4, 3},
                                 {2, 3},
                                 {0, 2},
                                 {3, 3},
                                 {5, 3},
                                 {13, 4},
                                 {29, 5},
                                 {60, 6},
                                 {254, 8},
                                 {255, 8},
                                 {4094, 12},
                                 {4095, 12}}};
// Fixed experimental codebook. No per-frame training, curve or bit removal.
inline constexpr Table video = {{{0, 2},
                                 {1, 2},
                                 {2, 2},
                                 {6, 3},
                                 {28, 5},
                                 {29, 5},
                                 {30, 5},
                                 {62, 6},
                                 {126, 7},
                                 {254, 8},
                                 {510, 9},
                                 {1022, 10},
                                 {2046, 11},
                                 {4094, 12},
                                 {8190, 13},
                                 {16382, 14},
                                 {16383, 14}}};

// This alternative caps prefix + difference at 16 bits for every possible
// 12-bit input. The final four entries are reserved and never emitted.
inline constexpr Table bounded = {{{0, 2},
                                   {1, 2},
                                   {2, 2},
                                   {12, 4},
                                   {58, 6},
                                   {59, 6},
                                   {60, 6},
                                   {124, 7},
                                   {125, 7},
                                   {126, 7},
                                   {61, 6},
                                   {28, 5},
                                   {13, 4},
                                   {1016, 10},
                                   {1017, 10},
                                   {1018, 10},
                                   {1019, 10}}};

// High-ISO / high-detail 12-bit bounded codebook (exact Kraft sum 1.0,
// prefix + difference <= 16 bits for all 12-bit inputs). Favors categories
// 3..8 (|d| = 4..255), saving ~22-28% over Bounded12 at ISO 1600+.
inline constexpr Table bounded_hi = {{{28, 5},
                                      {10, 4},
                                      {11, 4},
                                      {0, 3},
                                      {1, 3},
                                      {2, 3},
                                      {3, 3},
                                      {4, 3},
                                      {12, 4},
                                      {29, 5},
                                      {62, 6},
                                      {30, 5},
                                      {13, 4},
                                      {252, 8},
                                      {253, 8},
                                      {254, 8},
                                      {255, 8}}};

// GM-9 companded codebook (exact Kraft sum 1.0, len + cat <= 16 for cat 0..9).
inline constexpr Table gm9 = {{{0, 2},
                               {1, 2},
                               {2, 2},
                               {6, 3},
                               {14, 4},
                               {60, 6},
                               {61, 6},
                               {124, 7},
                               {125, 7},
                               {126, 7},
                               {1016, 10},
                               {1017, 10},
                               {1018, 10},
                               {1019, 10},
                               {1020, 10},
                               {1021, 10},
                               {511, 9}}};

// Separate entropy coding from the four quantization curves. Keep the
// original GM9 table for existing profile 4..7 files and v2 profiles 16..22.
inline constexpr Table sparse = {{S5RV_RCM_SPARSE_CODES}};
inline constexpr Table gm_tight = {{S5RV_RCM_GMTIGHT_CODES}};
using GmCurve = s5rv_gm_curve_t;
inline constexpr auto& kGm5_1 = s5rv_gm_curves[1];
inline constexpr auto& kGm8_1 = s5rv_gm_curves[2];

enum class Profile { Still14, Video12, Bounded12, Bounded12High, Gm5_1, Gm8_1, Sparse12, GmTight };
constexpr bool is_gm_profile(Profile p) {
  return p == Profile::Gm5_1 || p == Profile::Gm8_1;
}
constexpr const GmCurve& gm_curve(Profile p) {
  return p == Profile::Gm8_1 ? kGm8_1 : kGm5_1;
}
constexpr uint16_t gm_forward(uint16_t v, const GmCurve& gm, bool rounded = true) {
  uint32_t x0 = 0, y0 = 0, s = gm.slope[0];
  for (unsigned i = 0; i < 5; ++i) {
    if (v < gm.x[i]) break;
    x0 = gm.x[i];
    y0 = gm.y[i];
    s = gm.slope[i + 1];
  }
  const uint32_t dx = uint32_t(v) - x0;
  uint32_t y = (s == 0) ? (y0 + dx) : (s >= 15) ? y0 : (y0 + ((dx + (rounded ? (1U << (s - 1)) : 0U)) >> s));
  if (y > gm.clip) y = gm.clip;
  return uint16_t(y);
}
constexpr std::array<uint16_t, 512> gm_inverse_lut(const GmCurve& gm) {
  std::array<uint16_t, 512> lut{};
  for (uint32_t code = 0; code < 512; ++code) {
    uint32_t x0 = 0, y0 = 0, s = gm.slope[0];
    for (unsigned i = 0; i < 5; ++i) {
      if (code < gm.y[i]) break;
      x0 = gm.x[i];
      y0 = gm.y[i];
      s = gm.slope[i + 1];
    }
    uint32_t x = (s >= 15) ? x0 : (x0 + ((code - y0) << s));
    if (x > 4095U) x = 4095U;
    lut[code] = uint16_t(x);
  }
  return lut;
}
// The verified GM mode rounds the 16-bit input *before* prediction. A
// code at a knot spans half a step on each side, often of different sizes.
// Derive its actual interval, including clipped end bins. The midpoint
// minimizes uniform-input MSE without adding fixed-pattern noise to RAW.
constexpr std::array<uint16_t, 512> gm_inverse_mid16_lut(const GmCurve& gm) {
  std::array<uint16_t, 512> lut{};
  uint32_t first = 0;
  for (unsigned k = 0; k < 6; ++k) {
    const unsigned start = k ? gm.x[k-1] * 16U : 0U;
    const unsigned base = k ? gm.y[k-1] : 0U;
    const unsigned step = 16U << gm.slope[k];
    const unsigned end = k == 5 ? 65536U : gm.x[k] * 16U;
    for (unsigned code = base; code <= gm.clip; ++code) {
      unsigned limit = start + (code - base) * step + step / 2;
      if (limit >= end && k < 5) break;  // next segment finishes the knot
      if (limit >= end || code == gm.clip) limit = end;
      lut[code] = code ? uint16_t((first + limit) / 2) : 0;
      first = limit;
      if (limit == end) break;
    }
  }
  return lut;
}
inline constexpr std::array<uint16_t, 512> kGm5_1Inv = gm_inverse_lut(kGm5_1);
inline constexpr std::array<uint16_t, 512> kGm8_1Inv = gm_inverse_lut(kGm8_1);

inline constexpr std::array kGmInverse = {gm_inverse_lut(s5rv_gm_curves[0]), kGm5_1Inv,
                                          kGm8_1Inv, gm_inverse_lut(s5rv_gm_curves[3])};
inline constexpr std::array kGmInverseV2 = {gm_inverse_lut(s5rv_gm_curves_v2[0]),
                                            gm_inverse_lut(s5rv_gm_curves_v2[1]),
                                            gm_inverse_lut(s5rv_gm_curves_v2[2]),
                                            gm_inverse_lut(s5rv_gm_curves_v2[3])};
inline constexpr std::array kGmInverseHi = {gm_inverse_lut(s5rv_gm_curves_hi[0]),
                                            gm_inverse_lut(s5rv_gm_curves_hi[1]),
                                            gm_inverse_lut(s5rv_gm_curves_hi[2]),
                                            gm_inverse_lut(s5rv_gm_curves_hi[3])};
inline constexpr std::array kGmMid16V1 = {gm_inverse_mid16_lut(s5rv_gm_curves[0]),
                                          gm_inverse_mid16_lut(s5rv_gm_curves[1]),
                                          gm_inverse_mid16_lut(s5rv_gm_curves[2]),
                                          gm_inverse_mid16_lut(s5rv_gm_curves[3])};
inline constexpr std::array kGmMid16V2 = {gm_inverse_mid16_lut(s5rv_gm_curves_v2[0]),
                                          gm_inverse_mid16_lut(s5rv_gm_curves_v2[1]),
                                          gm_inverse_mid16_lut(s5rv_gm_curves_v2[2]),
                                          gm_inverse_mid16_lut(s5rv_gm_curves_v2[3])};
inline constexpr std::array kGmMid16Hi = {gm_inverse_mid16_lut(s5rv_gm_curves_hi[0]),
                                          gm_inverse_mid16_lut(s5rv_gm_curves_hi[1]),
                                          gm_inverse_mid16_lut(s5rv_gm_curves_hi[2]),
                                          gm_inverse_mid16_lut(s5rv_gm_curves_hi[3])};
/* curve_set: 0 = v1 (profiles 4..15), 1 = v2 Base-ISO (16..23), 2 = v2 High-ISO (24..31) */
inline Status apply_gm_inverse(std::span<uint16_t> dst, unsigned stride, unsigned w, unsigned h,
                               unsigned quality, unsigned curve_set = 0U) {
  if (quality >= kGmInverse.size() || curve_set > 2U) return err("Unknown RCM curve");
  if (!w || !h || stride < w || uint64_t(h - 1) * stride + w > dst.size()) return err("Invalid RCM mosaic");
  const auto& curve = (curve_set == 2U) ? s5rv_gm_curves_hi[quality]
                    : (curve_set == 1U) ? s5rv_gm_curves_v2[quality]
                                        : s5rv_gm_curves[quality];
  const auto& mid   = (curve_set == 2U) ? kGmMid16Hi[quality]
                    : (curve_set == 1U) ? kGmMid16V2[quality]
                                        : kGmMid16V1[quality];
  const unsigned peak = gm_forward(4095, curve);
  for (unsigned y = 0; y < h; ++y) {
    uint16_t* row = dst.data() + size_t(y) * stride;
    for (unsigned x = 0; x < w; ++x) {
      const uint16_t code = row[x];
      if (code > peak) return err("RCM code outside companding curve");
      row[x] = mid[code];
    }
  }
  return {};
}

constexpr const Table& codebook(Profile p) {
  return p == Profile::GmTight                         ? gm_tight
         : p == Profile::Sparse12                      ? sparse
         : p == Profile::Still14                       ? still
         : p == Profile::Bounded12                     ? bounded
         : p == Profile::Bounded12High                 ? bounded_hi
         : (p == Profile::Gm5_1 || p == Profile::Gm8_1) ? gm9
                                                       : video;
}
constexpr bool valid_profile(Profile p) {
  return p == Profile::GmTight || p == Profile::Sparse12 || p == Profile::Still14 || p == Profile::Video12 ||
         p == Profile::Bounded12 || p == Profile::Bounded12High || p == Profile::Gm5_1 || p == Profile::Gm8_1;
}
constexpr bool valid_table(const Table& t, unsigned last, unsigned limit) {
  for (unsigned i = 0; i <= last; ++i) {
    auto [word, len] = t[i];
    if (!len || len > 16 || word >= (1U << len) || i + len > limit) return false;
    for (unsigned j = 0; j <= last; ++j)
      if (i != j && t[j].length >= len && (t[j].word >> (t[j].length - len)) == word) return false;
  }
  return true;
}
static_assert(valid_table(still, 14, 22));
static_assert(valid_table(video, 16, 30) && valid_table(video, 12, 23));
static_assert(valid_table(bounded, 16, 26) && valid_table(bounded, 12, 16));
static_assert(valid_table(bounded_hi, 16, 26) && valid_table(bounded_hi, 12, 16));
static_assert(valid_table(sparse, 16, 26) && valid_table(sparse, 12, 16));
static_assert(valid_table(gm9, 16, 26) && valid_table(gm9, 9, 16));
static_assert(valid_table(gm_tight, 16, 28) && valid_table(gm_tight, 8, 16));

struct DecodeDiag {
  unsigned x = 0;
  unsigned y = 0;
  int value = 0;
  uint64_t bit_pos = 0;
};

// Bit-serial reference for decode(): reads a prefix one bit at a time and
// searches the table after each bit. Tests compare the two.
inline Status decode_reference(std::span<const uint8_t> bytes, uint64_t bits, Profile profile,
                               std::span<uint16_t> dst, unsigned stride, unsigned w, unsigned h,
                               int predictor_clip = -1, DecodeDiag* diag = nullptr) {
  if (!valid_profile(profile) ||
      w < 2 || h < 2 || w > 8192 || h > 16384 || ((w | h) & 1) || stride < w ||
      uint64_t(h - 1) * stride + w > dst.size() || bits > uint64_t(bytes.size()) * 8)
    return err("Invalid RCM stripe dimensions or bit count");
  bytes = bytes.first(size_t((bits + 7) / 8));
  const auto& codes = codebook(profile);
  const unsigned depth = profile == Profile::Still14 ? 14 : profile == Profile::GmTight ? 8 : is_gm_profile(profile) ? 9 : 12;
  const unsigned max_cat = predictor_clip >= 0 ? 16U : depth;
  const int limit = predictor_clip >= 0 ? 65536 : (1 << depth);
  // Reverse each input byte once, then read the stream from the high end.
  static constexpr auto reverse = [] {
    std::array<uint8_t, 256> result{};
    for (unsigned i = 0; i < 256; ++i)
      for (unsigned j = 0; j < 8; ++j) result[i] |= ((i >> j) & 1) << (7 - j);
    return result;
  }();
  uint64_t acc = 0;
  unsigned left = 0;
  size_t next = 0;
  auto take = [&](unsigned count) {
    while (left < count && next < bytes.size()) {
      acc = (acc << 8) | reverse[bytes[next++]];
      left += 8;
    }
    if (left < count) return -1;
    left -= count;
    return int((acc >> left) & ((1U << count) - 1));
  };
  for (unsigned y = 0; y < h; y += 2) {
    for (unsigned x = 0; x < w; ++x) {
      for (unsigned dy = 0; dy < 2; ++dy) {
        const size_t p = size_t(y + dy) * stride + x;
        int predictor = x >= 2 ? dst[p - 2] : y ? dst[p - size_t(2) * stride] : 0;
        if (predictor_clip >= 0 && predictor > predictor_clip) predictor = predictor_clip;
        unsigned cat = 0, prefix = 0;
        for (unsigned n = 1;; ++n) {
          if (n > codes[max_cat].length && n > 12) return err("Unknown RCM prefix");
          const int b = take(1);
          if (b < 0) return err("Incomplete RCM prefix");
          prefix = prefix * 2 + b;
          for (cat = 0; cat <= max_cat; ++cat)
            if (codes[cat].length == n && codes[cat].word == prefix) break;
          if (cat <= max_cat) break;
        }
        int value = take(cat);
        if (value < 0) return err("Incomplete RCM difference");
        if (cat && value < (1 << (cat - 1))) value -= (1 << cat) - 1;
        value += predictor;
        if (value < 0 || value >= limit) {
          if (diag) *diag = {x, y + dy, value, uint64_t(next) * 8U - left};
          return err("RCM predictor overflow");
        }
        dst[p] = uint16_t(value);
      }
    }
  }
  if (uint64_t(next) * 8 - left != bits) return err("RCM stripe bit count mismatch");
  return {};
}

// Decode into a possibly wider mosaic. Height includes any encoded guard
// lines. Exact bit counts prevent one short stripe consuming the next.
// When predictor_clip >= 0, clamp the running predictor to predictor_clip
// (matching hardware RCM + 0xA4) and allow reconstructed values up to 16 bits.
// out_shift shifts decoded samples left on store (clamped to 16 bits when
// predictor_clip >= 0). Same results and errors as decode_reference.
// Uses cached LSB-first lookup tables so input bytes are loaded directly via
// little-endian 64-bit loads without per-byte bit reversal.
namespace detail {
inline constexpr std::array<uint8_t, 256> kRev8 = [] {
  std::array<uint8_t, 256> r{};
  for (unsigned i = 0; i < 256; ++i)
    for (unsigned j = 0; j < 8; ++j) r[i] |= uint8_t(((i >> j) & 1U) << (7U - j));
  return r;
}();

inline uint32_t rev_bits(uint32_t v, unsigned n) {
  uint32_t r = 0;
  for (unsigned i = 0; i < n; ++i) r = (r << 1) | ((v >> i) & 1U);
  return r;
}

inline constexpr uint32_t kLutValid = 1U << 27;
inline constexpr uint32_t kLutFast = 1U << 26;

struct Lut {
  unsigned t = 12;
  uint32_t mask = (1U << 12) - 1U;
  std::array<uint32_t, 1U << 14> e{};
};

inline Lut make_lut(const Table& codes, unsigned max_cat, unsigned t) {
  Lut lut;
  lut.t = t;
  lut.mask = (1U << t) - 1U;
  // Fill longest prefix first and lowest category last so the reference's
  // shortest-prefix / lowest-category tie-break wins.
  for (unsigned len = t; len >= 1; --len) {
    for (unsigned c = max_cat + 1; c-- > 0;) {
      if (codes[c].length != len) continue;
      const unsigned p_lsb = rev_bits(codes[c].word, len);
      const unsigned n_hi = 1U << (t - len);
      for (unsigned hi = 0; hi < n_hi; ++hi) {
        uint32_t entry = kLutValid;
        if (len + c <= t) {
          const unsigned diff_lsb = hi & ((1U << c) - 1U);
          const int v = int(rev_bits(diff_lsb, c));
          const int d = (c && v < (1 << (c - 1))) ? v - ((1 << c) - 1) : v;
          entry |= kLutFast | ((len + c) << 16) | uint16_t(int16_t(d));
        } else {
          entry |= (len << 16) | (c << 21);
        }
        lut.e[p_lsb | (hi << len)] = entry;
      }
    }
  }
  return lut;
}

inline const Lut& get_lut(Profile profile, bool clipped) {
  if (profile == Profile::GmTight) {
    static const Lut normal = make_lut(gm_tight, 8U, 13U);
    static const Lut wide = make_lut(gm_tight, 16U, 13U);
    return clipped ? wide : normal;
  }
  if (profile == Profile::Sparse12) {
    static const Lut normal = make_lut(sparse, 12U, 13U);
    static const Lut wide = make_lut(sparse, 16U, 13U);
    return clipped ? wide : normal;
  }
  if (!clipped) {
    if (profile == Profile::Bounded12) {
      static const Lut lut = make_lut(bounded, 12U, 13U);  // 32 KiB: cat 0..6 single lookup
      return lut;
    }
    if (profile == Profile::Bounded12High) {
      static const Lut lut = make_lut(bounded_hi, 12U, 13U);  // 32 KiB: cat 0..8 single lookup
      return lut;
    }
    if (is_gm_profile(profile)) {
      static const Lut lut = make_lut(gm9, 9U, 13U);  // 32 KiB: cat 0..6 single lookup
      return lut;
    }
    if (profile == Profile::Still14) {
      static const Lut lut = make_lut(still, 14U, 12U);
      return lut;
    }
    static const Lut lut = make_lut(video, 12U, 12U);
    return lut;
  }
  if (profile == Profile::Bounded12) {
    static const Lut lut = make_lut(bounded, 16U, 12U);
    return lut;
  }
  if (profile == Profile::Bounded12High) {
    static const Lut lut = make_lut(bounded_hi, 16U, 12U);
    return lut;
  }
  if (is_gm_profile(profile)) {
    static const Lut lut = make_lut(gm9, 16U, 13U);
    return lut;
  }
  if (profile == Profile::Still14) {
    static const Lut lut = make_lut(still, 16U, 12U);
    return lut;
  }
  static const Lut lut = make_lut(video, 16U, 14U);
  return lut;
}

inline void refill_lsb(uint64_t& acc, unsigned& left, const uint8_t* in, size_t size, size_t& next) {
  if (next + 8 <= size) {
    uint64_t w;
    std::memcpy(&w, in + next, 8);
    acc |= w << left;
    const unsigned take_bytes = (63U - left) >> 3;
    next += take_bytes;
    left += take_bytes * 8U;
  } else {
    while (left <= 56U && next < size) {
      acc |= uint64_t(in[next++]) << left;
      left += 8U;
    }
  }
}

// Strict error-exact helper for the tail or clipped case (distinguishes
// Incomplete prefix vs Incomplete difference identically to decode_reference).
inline bool take_sym_exact(const Lut& lut, const Table& codes, unsigned max_cat,
                           uint64_t& acc, unsigned& left, const uint8_t* in, size_t size,
                           size_t& next, int& diff, const char*& err_msg) {
  if (left < 32U) refill_lsb(acc, left, in, size, next);
  const uint32_t e = lut.e[uint32_t(acc) & lut.mask];
  if (!(e & kLutValid)) {
    err_msg = left < lut.t ? "Incomplete RCM prefix" : "Unknown RCM prefix";
    return false;
  }
  if (e & kLutFast) {
    const unsigned tot = (e >> 16) & 31U;
    if (tot <= left) {
      acc >>= tot;
      left -= tot;
      diff = int16_t(e & 0xFFFFU);
      return true;
    }
    // Determine exact prefix length for precise error message when truncated.
    unsigned prefix = 0;
    for (unsigned n = 1; n <= left; ++n) {
      prefix = prefix * 2U + unsigned((acc >> (n - 1U)) & 1U);
      for (unsigned c = 0; c <= max_cat; ++c) {
        if (codes[c].length == n && codes[c].word == prefix) {
          err_msg = "Incomplete RCM difference";
          return false;
        }
      }
    }
    err_msg = "Incomplete RCM prefix";
    return false;
  }
  const unsigned len = (e >> 16) & 31U;
  const unsigned cat = (e >> 21) & 31U;
  if (len > left) {
    err_msg = "Incomplete RCM prefix";
    return false;
  }
  acc >>= len;
  left -= len;
  if (cat > left) {
    err_msg = "Incomplete RCM difference";
    return false;
  }
  const uint32_t raw_v = uint32_t(acc & ((1ULL << cat) - 1ULL));
  acc >>= cat;
  left -= cat;
  int v = 0;
  if (cat) {
    v = int(((uint32_t(kRev8[raw_v & 0xFFU]) << 8) | kRev8[(raw_v >> 8) & 0xFFU]) >> (16U - cat));
    if (v < (1 << (cat - 1))) v -= (1 << cat) - 1;
  }
  diff = v;
  return true;
}
}  // namespace detail

inline Status decode(std::span<const uint8_t> bytes, uint64_t bits, Profile profile, std::span<uint16_t> dst,
                     unsigned stride, unsigned w, unsigned h, int predictor_clip = -1, unsigned out_shift = 0,
                     DecodeDiag* diag = nullptr) {
  if (!valid_profile(profile) ||
      w < 2 || h < 2 || w > 8192 || h > 16384 || ((w | h) & 1) || stride < w ||
      uint64_t(h - 1) * stride + w > dst.size() || bits > uint64_t(bytes.size()) * 8 ||
      out_shift > 8)
    return err("Invalid RCM stripe dimensions or bit count");
  bytes = bytes.first(size_t((bits + 7) / 8));
  const auto& codes = codebook(profile);
  const unsigned depth = profile == Profile::Still14 ? 14U : profile == Profile::GmTight ? 8U : is_gm_profile(profile) ? 9U : 12U;
  const bool clipped = predictor_clip >= 0;
  const unsigned max_cat = clipped ? 16U : depth;
  const int limit = clipped ? 65536 : (1 << depth);
  const detail::Lut& lut = detail::get_lut(profile, clipped);
  const uint32_t mask = lut.mask;

  const uint8_t* in = bytes.data();
  const size_t size = bytes.size();
  size_t next = 0;
  uint64_t acc = 0;  // low `left` bits are unread, bit 0 is oldest
  unsigned left = 0;
  int seed00 = 0, seed01 = 0, seed10 = 0, seed11 = 0;
  const char* err_msg = nullptr;

  auto fail_ovf = [&](unsigned fx, unsigned fy, int fval) -> Status {
    if (diag) *diag = {fx, fy, fval, uint64_t(next) * 8U - left};
    return err("RCM predictor overflow");
  };

  if (!clipped) {
    // Fast unclipped path: predictors stay in registers, direct shifted stores,
    // zero reads from dst. When next + 16 <= size and left >= 32, each pixel is
    // guaranteed to have all bits resident without truncation checks.
    for (unsigned y = 0; y < h; y += 2) {
      uint16_t* row0 = dst.data() + size_t(y) * stride;
      uint16_t* row1 = row0 + stride;
      int d;
      if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
      int p00 = seed00 + d;
      if (unsigned(p00) >= unsigned(limit)) return fail_ovf(0, y, p00);
      row0[0] = uint16_t(p00 << out_shift);

      if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
      int p01 = seed01 + d;
      if (unsigned(p01) >= unsigned(limit)) return fail_ovf(0, y + 1, p01);
      row1[0] = uint16_t(p01 << out_shift);

      if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
      int p10 = seed10 + d;
      if (unsigned(p10) >= unsigned(limit)) return fail_ovf(1, y, p10);
      row0[1] = uint16_t(p10 << out_shift);

      if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
      int p11 = seed11 + d;
      if (unsigned(p11) >= unsigned(limit)) return fail_ovf(1, y + 1, p11);
      row1[1] = uint16_t(p11 << out_shift);

      seed00 = p00;
      seed01 = p01;
      seed10 = p10;
      seed11 = p11;

      unsigned x = 2;
      for (; x + 1 < w && next + 24 <= size; x += 2) {
        if (left < 32U) {
          uint64_t word;
          std::memcpy(&word, in + next, 8);
          acc |= word << left;
          const unsigned take_b = (63U - left) >> 3;
          next += take_b;
          left += take_b * 8U;
        }
        // 4 samples from 2 columns: max 4 * (13+12) bits -> refill inside step if needed.
        uint32_t e;
        // (x, 0)
        e = lut.e[uint32_t(acc) & mask];
        if (e & detail::kLutFast) {
          const unsigned tot = (e >> 16) & 31U;
          acc >>= tot; left -= tot; p00 += int16_t(e & 0xFFFFU);
        } else {
          if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
          p00 += d;
        }
        if (left < 28U) {
          uint64_t word; std::memcpy(&word, in + next, 8); acc |= word << left;
          const unsigned take_b = (63U - left) >> 3; next += take_b; left += take_b * 8U;
        }
        // (x, 1)
        e = lut.e[uint32_t(acc) & mask];
        if (e & detail::kLutFast) {
          const unsigned tot = (e >> 16) & 31U;
          acc >>= tot; left -= tot; p01 += int16_t(e & 0xFFFFU);
        } else {
          if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
          p01 += d;
        }
        if (left < 28U) {
          uint64_t word; std::memcpy(&word, in + next, 8); acc |= word << left;
          const unsigned take_b = (63U - left) >> 3; next += take_b; left += take_b * 8U;
        }
        // (x+1, 0)
        e = lut.e[uint32_t(acc) & mask];
        if (e & detail::kLutFast) {
          const unsigned tot = (e >> 16) & 31U;
          acc >>= tot; left -= tot; p10 += int16_t(e & 0xFFFFU);
        } else {
          if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
          p10 += d;
        }
        if (left < 28U) {
          uint64_t word; std::memcpy(&word, in + next, 8); acc |= word << left;
          const unsigned take_b = (63U - left) >> 3; next += take_b; left += take_b * 8U;
        }
        // (x+1, 1)
        e = lut.e[uint32_t(acc) & mask];
        if (e & detail::kLutFast) {
          const unsigned tot = (e >> 16) & 31U;
          acc >>= tot; left -= tot; p11 += int16_t(e & 0xFFFFU);
        } else {
          if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
          p11 += d;
        }
        if ((unsigned(p00) | unsigned(p01) | unsigned(p10) | unsigned(p11)) >= unsigned(limit)) {
          if (unsigned(p00) >= unsigned(limit)) return fail_ovf(x, y, p00);
          if (unsigned(p01) >= unsigned(limit)) return fail_ovf(x, y + 1, p01);
          if (unsigned(p10) >= unsigned(limit)) return fail_ovf(x + 1, y, p10);
          return fail_ovf(x + 1, y + 1, p11);
        }
        row0[x]     = uint16_t(p00 << out_shift);
        row1[x]     = uint16_t(p01 << out_shift);
        row0[x + 1] = uint16_t(p10 << out_shift);
        row1[x + 1] = uint16_t(p11 << out_shift);
      }
      for (; x < w; x += 2) {
        if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
        p00 += d;
        if (unsigned(p00) >= unsigned(limit)) return fail_ovf(x, y, p00);
        row0[x] = uint16_t(p00 << out_shift);

        if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
        p01 += d;
        if (unsigned(p01) >= unsigned(limit)) return fail_ovf(x, y + 1, p01);
        row1[x] = uint16_t(p01 << out_shift);

        if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
        p10 += d;
        if (unsigned(p10) >= unsigned(limit)) return fail_ovf(x + 1, y, p10);
        row0[x + 1] = uint16_t(p10 << out_shift);

        if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
        p11 += d;
        if (unsigned(p11) >= unsigned(limit)) return fail_ovf(x + 1, y + 1, p11);
        row1[x + 1] = uint16_t(p11 << out_shift);
      }
    }
  } else {
    auto store = [&](uint16_t* p, int v) {
      if (out_shift) {
        uint32_t sv = uint32_t(v) << out_shift;
        *p = uint16_t(sv > 65535U ? 65535U : sv);
      } else {
        *p = uint16_t(v);
      }
    };
    for (unsigned y = 0; y < h; y += 2) {
      uint16_t* row0 = dst.data() + size_t(y) * stride;
      uint16_t* row1 = row0 + stride;
      int p00 = seed00 > predictor_clip ? predictor_clip : seed00;
      int p01 = seed01 > predictor_clip ? predictor_clip : seed01;
      int p10 = seed10 > predictor_clip ? predictor_clip : seed10;
      int p11 = seed11 > predictor_clip ? predictor_clip : seed11;
      int d;
      if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
      p00 += d; if (unsigned(p00) >= unsigned(limit)) return fail_ovf(0, y, p00); store(&row0[0], p00);
      if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
      p01 += d; if (unsigned(p01) >= unsigned(limit)) return fail_ovf(0, y + 1, p01); store(&row1[0], p01);
      if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
      p10 += d; if (unsigned(p10) >= unsigned(limit)) return fail_ovf(1, y, p10); store(&row0[1], p10);
      if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
      p11 += d; if (unsigned(p11) >= unsigned(limit)) return fail_ovf(1, y + 1, p11); store(&row1[1], p11);
      seed00 = p00; seed01 = p01; seed10 = p10; seed11 = p11;
      for (unsigned x = 2; x < w; x += 2) {
        if (p00 > predictor_clip) p00 = predictor_clip;
        if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
        p00 += d; if (unsigned(p00) >= unsigned(limit)) return fail_ovf(x, y, p00); store(&row0[x], p00);
        if (p01 > predictor_clip) p01 = predictor_clip;
        if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
        p01 += d; if (unsigned(p01) >= unsigned(limit)) return fail_ovf(x, y + 1, p01); store(&row1[x], p01);
        if (p10 > predictor_clip) p10 = predictor_clip;
        if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
        p10 += d; if (unsigned(p10) >= unsigned(limit)) return fail_ovf(x + 1, y, p10); store(&row0[x + 1], p10);
        if (p11 > predictor_clip) p11 = predictor_clip;
        if (!detail::take_sym_exact(lut, codes, max_cat, acc, left, in, size, next, d, err_msg)) return err(err_msg);
        p11 += d; if (unsigned(p11) >= unsigned(limit)) return fail_ovf(x + 1, y + 1, p11); store(&row1[x + 1], p11);
      }
    }
  }
  if (uint64_t(next) * 8 - left != bits) return err("RCM stripe bit count mismatch");
  return {};
}
}  // namespace lb::rcm
