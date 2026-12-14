#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace lb::logc3 {

// ARRI Log C v3, scene exposure at EI 800. Sources and reference generator
// are in s5ii_os/tools/vlog_to_logc3.py. All matrices use D65.
using Matrix = std::array<double, 9>;
using RGB = std::array<double, 3>;
constexpr Matrix awg3_to_xyz = {
    .638008, .214704, .097744, .291954, .823841, -.115795, .002798, -.067034, 1.153294};
constexpr Matrix xyz_to_awg3 = {
    1.789066, -.482534, -.200076, -.639849, 1.396400, .194432, -.041532, .082335, .878868};
constexpr Matrix vgamut_to_xyz = {
    .679644, .152211, .118600, .260686, .774894, -.035580, -.009310, -.004612, 1.102980};

inline double encode(double x) {
  return x <= .010591 ? 5.367655 * x + .092809
                      : .247190 * std::log10(5.555556 * x + .052272) + .385537;
}

inline RGB transform(const Matrix& m, const RGB& v) {
  RGB result{};
  for (std::size_t r = 0; r < 3; ++r)
    for (std::size_t c = 0; c < 3; ++c) result[r] += m[3 * r + c] * v[c];
  return result;
}

inline RGB from_vlog(RGB v) {
  for (double& x : v)
    x = x < .181 ? (x - .125) / 5.6 : std::pow(10., (x - .598206) / .241514) - .00873;
  auto awg = transform(xyz_to_awg3, transform(vgamut_to_xyz, v));
  for (double& x : awg) x = std::clamp(encode(x), 0., 1.);
  return awg;
}

}  // namespace lb::logc3
