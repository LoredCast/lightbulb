// Host-only rate model and bitstream cross-check. Live captures can be exported to PGM.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

#include "core/raw_dng.h"
#include "core/raw_master.h"
#include "core/rcm_v8.h"
#include "s5rv_planes.h"

namespace {
using namespace lb;
using namespace lb::rcm;
using Bytes = std::vector<uint8_t>;
void require(bool ok, const char* why) {
  if (!ok) throw std::runtime_error(why);
}
uint32_t get(std::span<const uint8_t> b, size_t p, size_t n = 4) {
  require(p <= b.size() && n <= b.size() - p, "short field");
  uint32_t v = 0;
  for (unsigned k = 0; k < n; ++k) v |= uint32_t(b[p + k]) << (8 * k);
  return v;
}
struct Stream {
  Bytes data;
  uint64_t bits = 0;
  void put(unsigned value, unsigned length) {
    for (unsigned k = length; k; k--) {
      if (!(bits & 7)) data.push_back(0);
      data.back() |= ((value >> (k - 1)) & 1) << (bits & 7);
      ++bits;
    }
  }
};
// Count both tables on every frame. For validation emit one complete stripe.
using Counts = std::array<uint64_t, 15>;
Counts analyze(const uint16_t* src, unsigned stride, unsigned w, unsigned height, unsigned shift,
               Stream* stream = nullptr, Profile profile = Profile::Video12, unsigned offset = 0,
               unsigned pad_rows = 4) {
  const auto& codes = codebook(profile);
  auto sample = [&](unsigned y, unsigned x) {
    return std::min(65535U, offset + (y < height ? src[y * stride + x] : 0U)) >> shift;
  };
  Counts hist{};
  for (unsigned y = 0; y < height + pad_rows; y += 2) {
    int prev[4] = {};
    if (y)
      for (unsigned k = 0; k < 4; ++k) prev[k] = sample(y - 2 + k % 2, k / 2);
    for (unsigned x = 0; x < w; x += 2) {
      for (unsigned k = 0; k < 4; ++k) {
        int v = sample(y + k % 2, x + k / 2);
        int d = v - prev[k];
        prev[k] = v;
        unsigned n = std::bit_width(unsigned(std::abs(d)));
        if (n > (profile == Profile::Still14 ? 14U : 12U)) throw std::runtime_error("out of range sample");
        ++hist[n];
        if (stream) {
          stream->put(codes[n].word, codes[n].length);
          stream->put(unsigned(d < 0 ? d + (1 << n) - 1 : d), n);
        }
      }
    }
  }
  return hist;
}
uint64_t size_bits(const Counts& counts, const Table& t) {
  uint64_t sum = 0;
  for (unsigned n = 0; n < counts.size(); ++n) sum += counts[n] * (n + t[n].length);
  return sum;
}
uint64_t aligned(uint64_t bits) { return ((bits + 255) / 256) * 32; }
// Correlate a *new* two-stripe completion with the supplied RW2. A route
// value by itself can persist from live view or a previous shot.
struct StripeInfo {
  uint32_t width, bits, height;
};
// Reader banks from the trace (PRCH channel spacing 0x100, SRO and B2B units 0x8000).
std::string reader_name(unsigned base) {
  struct Bank { const char* name; unsigned first, units; } banks[] = {
      {"SEN PRCH", 0x1600F500, 1}, {"STAT PRCH", 0x16027300, 1},
      {"SRO PRCH", 0x16104800, 3}, {"B2B PRCH", 0x16203600, 3}};
  for (const auto& b : banks)
    for (unsigned u = 0; u < b.units; ++u) {
      unsigned at = b.first + u * 0x8000;
      if (base >= at && base < at + 0x800)
        return b.units > 1 ? std::string(b.name).replace(3, 0, std::to_string(u)) : b.name;
    }
  char t[16];
  snprintf(t, sizeof t, "%08x", base);
  return t;
}
unsigned reader_channel(unsigned base) {
  for (unsigned first : {0x1600F500u, 0x16027300u, 0x16104800u, 0x16203600u})
    for (unsigned u = 0; u < 3; ++u)
      if (base >= first + u * 0x8000 && base < first + u * 0x8000 + 0x800) return (base - first - u * 0x8000) / 0x100;
  return 0;
}
void match_trace(const char* path, const StripeInfo (&stripes)[2]) {
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  const auto size = file.tellg();
  require(file && size > 0 && size <= 49152, "invalid trace size");
  file.seekg(0);
  std::string line;
  std::getline(file, line);
  const bool v5 = line == "SCHEMA=rcmtrace-v5";
  require(v5 || size <= 16384, "oversized legacy trace");
  const bool inputs = v5 || line == "SCHEMA=rcmtrace-v3" || line == "SCHEMA=rcmtrace-v4";
  const bool extended = line == "SCHEMA=rcmtrace-v2" || inputs;
  struct Reader {
    unsigned stripe, base, trigger, control, pitch, height, span;
    int delta;
  };
  struct Tile {
    unsigned ms, polls, width, height, x, depth, channels, overflow;
  } tiles[2]{};
  struct Node {
    unsigned id, kind, unit, mode, feed, prev, flag;
  };
  std::vector<Node> graph[2];
  unsigned plan[2]{321, 321};
  bool seen[2]{};
  unsigned rows[2]{};
  const unsigned limit = v5 ? 107 : 16;
  std::vector<Reader> readers;
  require(extended || line == "SCHEMA=rcmtrace-v1", "unknown trace");
  while (std::getline(file, line) && !line.starts_with("ms slot hidden ")) {
    if (line.starts_with("INPUT=") || line.starts_with("PLAN=") || line.starts_with("CHANNEL=") ||
        (v5 && line.starts_with("NODE="))) {
      require(inputs && line.size() < 192 && std::all_of(line.begin(), line.end(), [](unsigned char c) {
                return c >= 32 && c < 127;
              }), "invalid input telemetry");
      if (line.starts_with("INPUT=")) {
        Tile t{};
        unsigned side;
        char extra;
        require(std::sscanf(line.c_str(),
                            "INPUT=%1u ms=%9u polls=%1u tile=%5ux%5u x=%5u depth=%2u channels=%3u overflow=%1u%c",
                            &side, &t.ms, &t.polls, &t.width, &t.height, &t.x, &t.depth, &t.channels,
                            &t.overflow, &extra) == 9 && side < 2 && !seen[side] &&
                    t.polls <= 3 && t.channels <= limit && t.overflow <= 1 &&
                    (!v5 || t.channels == (t.polls ? limit : 0)),
                "invalid tile summary");
        seen[side] = true;
        tiles[side] = t;
      } else if (v5 && line.starts_with("PLAN=")) {
        unsigned side, id;
        require(std::sscanf(line.c_str(), "PLAN=%1u id=%3u ", &side, &id) == 2 && side < 2 && id <= 320,
                "invalid plan ID");
        plan[side] = id;
      } else if (v5 && line.starts_with("NODE=")) {
        unsigned side;
        Node node{};
        std::istringstream row(line.substr(5));
        row >> side >> node.id >> node.kind >> node.unit >> node.mode >> node.feed >> node.prev >> node.flag;
        require(row && side < 2 && node.id < 320 && node.id / 20 == plan[side] / 20 &&
                    graph[side].size() < 20 && node.flag < 256 && node.prev <= 65535,
                "invalid plan node");
        graph[side].push_back(node);
      } else if (line.starts_with("CHANNEL=")) {
        Reader r{};
        std::istringstream row(line.substr(8));
        row >> r.stripe >> std::hex >> r.base >> std::dec >> r.trigger >> std::hex >> r.control >> r.pitch
            >> std::dec >> r.height >> r.span >> r.delta;
        unsigned history = 0, valid = 1;
        if (v5) row >> std::hex >> history >> std::dec >> valid;
        require(row && r.stripe < 2 && r.trigger <= 3 && history <= 63 && valid <= 1 &&
                    rows[r.stripe] < tiles[r.stripe].channels,
                "invalid reader row");
        ++rows[r.stripe];
        // STOP (2) can retain the dimensions and bank of an earlier job.
        if (!valid || !(r.trigger & 1u)) continue;
        if (r.height && r.span) readers.push_back(r);
      }
      printf(" %s\n", line.c_str());
    }
  }
  require(bool(file), "missing trace header");
  if (inputs)
    for (unsigned i = 0; i < 2; ++i)
      require(seen[i] && rows[i] == tiles[i].channels, "incomplete channel list");
  bool baseline[8]{}, stale[8]{};
  // Keep the first observed active sample for each stripe, including when
  // an unrelated field changes during that stripe. A completed size alone
  // carries no timing evidence.
  struct Timing {
    unsigned first = 0, second = 0;
  } timing[8]{};
  while (std::getline(file, line)) {
    if (line.empty()) continue;
    std::istringstream row(line);
    unsigned ms, slot, hidden, shutter, sel, ctl, ignored, compression, w0, w1, count, bits0, bits1, delta;
    unsigned enable, source, depth, stripe, done, x0, x1;
    row >> ms >> slot >> hidden >> shutter >> sel >> std::hex >> ctl;
    for (int j = 0; j < 6; ++j) row >> ignored;  // SEN, SRO and B2B words
    row >> std::dec >> enable >> source >> depth >> compression >> stripe >> done >> x0 >> w0 >>
        x1 >> w1 >> count >> bits0 >> bits1 >> delta;
    unsigned irq = 0, owner = 0, pointers = 0;
    if (extended) row >> irq >> owner >> pointers;
    require(row && slot < (extended ? 8u : 2u) && hidden < 2 && sel == ((ctl >> 28) & 1) &&
                irq < 2 && owner <= 9 && pointers <= 7,
            "malformed trace row");
    auto& t = timing[slot];
    if (!hidden || count == 0) {
      if (!hidden || !irq || !enable || source != 7 || compression != 3 || stripe != 0 || done ||
          w0 != stripes[0].width || w1 != stripes[1].width)
        t = {};
      else if (!t.first || t.second)
        t = {ms, 0};
    } else if (t.first && !t.second && count == 1 && stripe == 1 && irq && compression == 3 &&
               bits0 == stripes[0].bits && ms > t.first) {
      t.second = ms;
    }
    bool same = count == 2 && bits0 == stripes[0].bits && bits1 == stripes[1].bits;
    if (!hidden) {
      baseline[slot] = true;
      stale[slot] = same;
    } else if (baseline[slot] && !stale[slot] && same &&
               (extended ? (pointers & 4u) != 0 : compression == 3) &&
               w0 == stripes[0].width && w1 == stripes[1].width && delta == aligned(bits0)) {
      printf(" New matching result at %u ms, slot %u, sel=%u, delta=%u bytes.\n", ms, slot, sel, delta);
      if (extended) {
        printf(" Completion owner=%u (slot+1), IRQ enabled=%u, format present=%u.\n",
               owner, irq, (pointers >> 1) & 1);
        if (t.first && t.second && ms > t.second)
          printf(" Observed stripe intervals %u + %u = %u ms. Input trims %u / %u pixels.\n",
                 t.second - t.first, ms - t.second, ms - t.first, x0, x1);
      }
      if (inputs) {
        const auto& left = tiles[0];
        const auto& right = tiles[1];
        // Input snapshots belong to the first observed encode in slot 6.
        if (slot != 6 || !t.first || !t.second || !left.polls || !right.polls ||
            left.ms < t.first || left.ms >= t.second || right.ms < t.second || right.ms >= ms) {
          printf(" No paired input observations for this encode. Input route unresolved.\n");
          return;
        }
        if (!left.x && !x0 && left.height == stripes[0].height && right.height == stripes[1].height &&
            left.width >= w0 && right.x <= w0 && x1 == w0 - right.x && right.width == w1 + x1)
          printf(" Input overlap %u pixels. Kept %u + %u, trimmed %u at left tile end and %u at right tile start.\n",
                 left.width - right.x, w0, w1, left.width - w0, x1);
        else
          printf(" Input tiles could not be reconciled with the output seam.\n");
        if (left.overflow || right.overflow)
          printf(" Channel list truncated. Input route unresolved.\n");
        // Mirror the local condition at 11d416e10. It does not prove that
        // this branch was reached or that a transfer took place.
        for (unsigned i = 0; i < 2; ++i) {
          for (const auto& n : graph[i]) {
            if (n.id != plan[i] || n.kind != 4) continue;
            const auto& nodes = graph[i];
            auto prev = std::find_if(nodes.begin(), nodes.end(), [&](const Node& p) { return p.id == n.prev; });
            const char* gate = !n.feed ? "closed (feed zero)" : prev == nodes.end() ? "unknown" :
                               prev->flag == 1 ? "closed (predecessor flag)" : "open";
            printf(" Stripe %u B2B unit %u, predecessor %u, PRCH 0/1 start condition %s.\n",
                   i, n.unit, n.prev, gate);
          }
        }
        bool candidate = false;
        for (const auto& a : readers) {
          if (a.stripe || a.height < stripes[0].height || a.height > stripes[0].height + 64) continue;
          for (const auto& b : readers) {
            if (b.stripe != 1 || b.base != a.base || b.height != a.height || b.pitch != a.pitch) continue;
            if (a.span == b.span && !b.delta) continue;
            printf(" Active reader candidate %08x, pitch %u, spans %u / %u, bank 0 change %d bytes.\n",
                   a.base, a.pitch, a.span, b.span, b.delta);
            candidate = true;
          }
        }
        // Stills (PS529381): two channels of one unit read alternate rows of a
        // 16-bit buffer, each half the tile height, and step to the second
        // tile by its origin. The encoder consumes row pairs in the same order.
        for (const auto& a : readers) {
          if (a.stripe || a.height * 2 != stripes[0].height || a.span != left.width * 2) continue;
          for (const auto& b : readers) {
            if (b.stripe || b.base != a.base + 0x100 || b.height != a.height || b.pitch != a.pitch ||
                b.span != a.span)
              continue;
            bool next = false;
            for (const auto& c : readers)
              for (const auto& d : readers)
                next |= c.stripe == 1 && d.stripe == 1 && c.base == a.base && d.base == b.base &&
                        c.height == a.height && d.height == a.height && c.span == right.width * 2 &&
                        d.span == c.span && c.delta == int(right.x * 2) && d.delta == c.delta;
            if (!next) continue;
            printf(" Row-interleaved reader pair %s channels %u/%u: %u + %u rows of 16-bit samples, "
                   "row stride %u bytes, spans %u / %u bytes, second tile starts %d bytes (%u px) later.\n",
                   reader_name(a.base).c_str(), reader_channel(a.base), reader_channel(b.base), a.height,
                   b.height, a.pitch / 2, a.span, right.width * 2, int(right.x * 2), right.x);
            printf(" Input route: memory replay through these readers into RCM.\n");
            candidate = true;
          }
        }
        if (!candidate && !left.overflow && !right.overflow)
          printf(" No active reader matched the two-stripe geometry. Input route unresolved.\n");
      }
      return;
    }
  }
  throw std::runtime_error("no new matching stripe pair, geometry and spacing in trace");
}
void rw2(RawFileReader& f, const char* trace) {
  StripeInfo stripes[2]{};
  // Only the two-stripe linear data on this camera. Validate all tags used.
  Bytes h(65536);
  require(f.read_at(0, h.data(), h.size()) && get(h, 0) == 0x554949, "not an RW2");
  size_t dir = get(h, 4), n = get(h, dir, 2);
  auto tag = [&](unsigned id, unsigned type, unsigned count) {
    for (size_t i = 0; i < n; ++i) {
      size_t e = dir + 2 + i * 12;
      if (get(h, e, 2) != id) continue;
      require(get(h, e + 2, 2) == type && get(h, e + 4) == count, "unexpected tag format");
      return size_t(get(h, e + 8));
    }
    throw std::runtime_error("missing RW2 tag");
  };
  auto array = [&](int id, int bytes, int count) {
    auto p = tag(id, 7, bytes);
    require(get(h, p, 2) == unsigned(count), "invalid array count");
    return p + 2;
  };
  require(tag(0x2d, 3, 1) == 8 && tag(0x42, 3, 1) == 2 && tag(0x3b, 3, 1) == 65535,
          "need linear two-stripe v8");
  for (unsigned t = 0x3c; t <= 0x3f; ++t) require(!tag(t, 3, 1), "nonzero seed");
  auto slopes = array(0x39, 26, 6), knots = array(0x3a, 26, 6);
  for (int j = 0; j < 6; ++j)
    require(get(h, slopes + j * 4) == 65536 && !get(h, knots + j * 4), "nonlinear curve");
  auto codes = array(0x40, 70, 17), shifts = array(0x41, 36, 17);
  for (unsigned j = 0; j < 17; ++j)
    require(get(h, codes + 4 * j, 2) == still[j].length && get(h, codes + 4 * j + 2, 2) == still[j].word &&
                !get(h, shifts + 2 * j, 2),
            "unexpected codebook");
  uint64_t pixels = 0, stock12 = 0, video12 = 0, bounded12 = 0;
  size_t first_offset = 0;
  for (int side = 0; side < 2; ++side) {
    unsigned w = get(h, array(0x47, 26, 2) + 2 * side, 2), height = get(h, array(0x48, 26, 2) + 2 * side, 2);
    size_t bits = get(h, array(0x46, 50, 2) + 4 * side), offset = get(h, array(0x44, 50, 2) + 4 * side);
    require(w && w <= 4096 && height && height <= 4096 && bits <= uint64_t(w) * (height + 4) * 22,
            "bad geometry");
    if (!side) first_offset = offset;
    else {
      require(offset >= first_offset && offset - first_offset >= (stripes[0].bits + 7u) / 8u,
              "overlapping or reversed RW2 stripes");
      printf(" file delta=%zu bytes (%s)", offset - first_offset,
             offset - first_offset == aligned(stripes[0].bits) ? "32-byte model" : "other padding");
    }
    stripes[side] = {w, uint32_t(bits), height};
    Bytes payload((bits + 7) / 8);
    require(f.read_at(offset, payload.data(), payload.size()), "short stripe");
    std::vector<uint16_t> px(size_t(w) * (height + 4));
    auto ok = decode(payload, bits, Profile::Still14, px, w, w, height + 4);
    if (!ok) throw std::runtime_error(ok.error());
    require(std::all_of(px.begin() + w * height, px.end(), [](auto x) { return x == 0; }), "nonzero guard");
    Stream regenerated;
    auto hist = analyze(px.data(), w, w, height, 0, &regenerated, Profile::Still14);
    if (bits & 7) payload.back() &= (1u << (bits & 7)) - 1;
    require(size_bits(hist, still) == bits && regenerated.bits == bits && regenerated.data == payload,
            "RW2 mismatch");
    printf(" stripe%d=%zu bits exact, CFA CRC32=%08x", side, bits,
           raw_crc32(reinterpret_cast<const uint8_t*>(px.data()), w * height * 2));
    auto quantized = analyze(px.data(), w, w, height, 2);
    stock12 += size_bits(quantized, still);
    video12 += size_bits(quantized, video);
    bounded12 += size_bits(quantized, bounded);
    pixels += w * height;
  }
  printf(" 14->12 simulation (bpp) stock %.3f, video %.3f, bounded %.3f\n",
         double(stock12) / pixels, double(video12) / pixels, double(bounded12) / pixels);
  if (trace) match_trace(trace, stripes);
}
void clip(const char* path, RawFileReader& f) {
  auto det = inspect_s5rv_clip_detailed(path);
  if (!det) throw std::runtime_error(det.error());
  const auto& c = det->info;
  unsigned w = c.width, h = c.height;
  require(
      !det->frames.empty() && !c.truncated && w >= 32 && w <= 8192 && h >= 2 && h <= 8192 && !((w | h) & 1),
      "invalid clip");
  uint64_t bytes = 0, normal = 0, tuned = 0, peak = 0, limited = 0, limited_peak = 0;
  for (const auto& frame : det->frames) {
    require(s5rv_frame_codec(c, frame.flags) == 6 && frame.payload_bytes <= uint64_t(w + 256) * h * 2 + 8192,
            "expected HW12P");
    Bytes payload(frame.payload_bytes);
    require(f.read_at(frame.payload_offset, payload.data(), payload.size()), "cannot read frame");
    if (frame.flags & 1)
      require(raw_crc32(payload.data(), payload.size()) == frame.payload_crc32, "payload CRC mismatch");
    auto px = decode_s5rv_payload(6, payload.data(), payload.size(), w, h, c.file_flags);
    if (!px) throw std::runtime_error(px.error());
    // Model a centered split rounded down to the firmware's 16-pixel alignment.
    unsigned split = w / 2 & ~15u;
    uint64_t total = 0, cap_total = 0;
    for (unsigned start : {0u, split}) {
      unsigned width = start ? w - split : split;
      auto counts = analyze(px->data() + start, w, width, h, 4);
      normal += aligned(size_bits(counts, still));
      auto bits = size_bits(counts, video);
      total += aligned(bits);
      cap_total += aligned(size_bits(counts, bounded));
      if (!bytes)
        for (Profile p : {Profile::Video12, Profile::Bounded12}) {
          Stream first;
          analyze(px->data() + start, w, width, h, 4, &first, p);
          std::vector<uint16_t> back(size_t(width) * (h + 4));
          auto ok = decode(first.data, first.bits, p, back, width, width, h + 4);
          require(ok.ok() && size_bits(counts, codebook(p)) == first.bits, "experimental decoder failed");
          for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < width; ++x)
              require(back[y * width + x] == ((*px)[y * w + start + x] >> 4), "experimental sample mismatch");
        }
    }
    bytes += payload.size();
    tuned += total;
    peak = std::max(peak, total);
    limited += cap_total;
    limited_peak = std::max(limited_peak, cap_total);
  }
  const auto n = det->frames.size();
  printf(
      " %ux%u %zu frames. At 24p payload MB/s actual layout %.1f, still "
      "%.1f, video %.1f (peak %.1f), video "
      "%.3f bpp, bounded %.1f (peak %.1f). First frame exact.\n",
      w, h, n, bytes * 24e-6 / n, normal * 24e-6 / n, tuned * 24e-6 / n, peak * 24e-6, tuned * 8. / n / w / h,
      limited * 24e-6 / n, limited_peak * 24e-6);
}
}  // namespace
// A 6K Dual Tap capture (SENDUAL.BIN + SENDUAL.TXT): two HW12P planes as the
// sensor delivered them. Encode each plane as one stripe straight from its own
// buffer and check the decode against the stitched frame Studio builds.
void planes(const char* txt, const char* bin) {
  std::ifstream t(txt);
  require(bool(t), "cannot read description");
  unsigned pw = 0, ph = 0, stride = 0, seam = 0, crop = 0, match = 0;
  bool hw12p = false;
  for (std::string line; std::getline(t, line);) {
    std::sscanf(line.c_str(), "PAIR_GEOM=%ux%u", &pw, &ph);
    std::sscanf(line.c_str(), "ROW_STRIDE=%u", &stride);
    std::sscanf(line.c_str(), "OFFSET=%u", &seam);
    std::sscanf(line.c_str(), "CROP=%u", &crop);
    std::sscanf(line.c_str(), "MATCH=%u", &match);
    hw12p |= line == "FORMAT=HW12P";
  }
  const unsigned w = 5952, h = ph;
  require(hw12p && pw == 3072 && stride == pw * 3 / 2 && s5rv_plane_valid(w, h, seam, crop),
          "unsupported dual-plane description");
  std::ifstream b(bin, std::ios::binary | std::ios::ate);
  require(b && uint64_t(b.tellg()) == uint64_t(2) * h * stride, "plane file size mismatch");
  b.seekg(0);
  Bytes raw(size_t(2) * h * stride);
  require(bool(b.read(reinterpret_cast<char*>(raw.data()), raw.size())), "cannot read planes");
  std::vector<uint16_t> plane[2];
  for (unsigned side = 0; side < 2; ++side) {
    plane[side].resize(size_t(pw) * h);
    for (unsigned y = 0; y < h; ++y) {
      const uint8_t* q = raw.data() + (size_t(side) * h + y) * stride;
      uint16_t* d = plane[side].data() + size_t(y) * pw;
      for (unsigned x = 0; x < pw; x += 2, q += 3) {
        d[x] = uint16_t((q[0] << 4) | (q[1] << 12));
        d[x + 1] = uint16_t((q[1] & 0xF0) | (q[2] << 8));
      }
    }
  }
  // The frame Studio decodes: left plane from crop to the seam, then the right plane.
  const unsigned left = seam - crop;
  std::vector<uint16_t> stitched(size_t(w) * h);
  for (unsigned y = 0; y < h; ++y)
    for (unsigned x = 0; x < w; ++x)
      stitched[size_t(y) * w + x] =
          x < left ? plane[0][size_t(y) * pw + crop + x] : plane[1][size_t(y) * pw + x - left];
  // Columns past the seam in the left plane repeat the right plane's first columns.
  unsigned same = 0;
  for (; seam + same < pw; ++same) {
    bool eq = true;
    for (unsigned y = 0; y < h && eq; ++y)
      eq = plane[0][size_t(y) * pw + seam + same] == plane[1][size_t(y) * pw + same];
    if (!eq) break;
  }
  printf(" %ux%u from two %ux%u planes, seam %u, crop %u, MATCH=%u. Left plane repeats the right plane's "
         "first %u columns exactly.\n", w, h, pw, h, seam, crop, match, same);
  // The firmware places the stripe boundary on 16 pixels for samples above 8 bits.
  const unsigned split = (left + 15) & ~15u, shift_right = split - left;
  require(shift_right <= same, "16-pixel stripe boundary needs more identical overlap");
  printf(" Stripes: left plane columns %u..%u (%u px), right plane columns %u..%u (%u px). No stitching.\n",
         crop, crop + split - 1, split, shift_right, shift_right + w - split - 1, w - split);
  for (Profile p : {Profile::Video12, Profile::Bounded12}) {
    Stream s0, s1;
    analyze(plane[0].data() + crop, pw, split, h, 4, &s0, p);
    analyze(plane[1].data() + shift_right, pw, w - split, h, 4, &s1, p);
    std::vector<uint16_t> back(size_t(w) * (h + 4));
    auto r0 = decode(s0.data, s0.bits, p, back, w, split, h + 4);
    auto r1 = decode(s1.data, s1.bits, p, std::span(back).subspan(split), w, w - split, h + 4);
    require(r0.ok() && r1.ok(), "decode failed");
    for (unsigned y = 0; y < h; ++y)
      for (unsigned x = 0; x < w; ++x)
        require(back[size_t(y) * w + x] == stitched[size_t(y) * w + x] >> 4, "sample mismatch against stitched frame");
    const uint64_t bytes = aligned(s0.bits) + aligned(s1.bits);
    printf(" %s: %llu + %llu bits, %.3f bpp, %.1f MB/s at 24p (HW12P %.1f). Every sample matches the stitched frame.\n",
           p == Profile::Bounded12 ? "Bounded12" : "Video12", (unsigned long long)s0.bits,
           (unsigned long long)s1.bits, bytes * 8.0 / (double(w) * h), bytes * 24e-6, double(w) * h * 1.5 * 24e-6);
  }
}
// DATA/RCMTEST.TXT + .BIN from the camera's RCM Encode Test: re-encode the
// same 16-bit source in software and compare the hardware stream bit for bit.
static void enctest(const char* txt, const char* bin) {
  std::ifstream t(txt);
  require(bool(t), "cannot open test description");
  unsigned tw = 0, th = 0, src_off = 0, src_bytes = 0;
  struct Run { std::string name; unsigned sft = 0, offset = 0, done = 0, bits = 0, dst = 0, outside = 0; };
  std::vector<Run> runs;
  for (std::string line; std::getline(t, line);) {
    std::istringstream in(line);
    std::string key;
    in >> key;
    auto field = [&](const char* name) {
      auto at = line.find(std::string(" ") + name + "=");
      require(at != std::string::npos, "missing test field");
      return unsigned(std::stoul(line.substr(at + strlen(name) + 2)));
    };
    if (key.rfind("TILE=", 0) == 0) require(sscanf(key.c_str(), "TILE=%ux%u", &tw, &th) == 2, "bad tile");
    if (key.rfind("REFUSED", 0) == 0) printf(" camera refused: %s\n", line.c_str());
    if (key.rfind("BIN", 0) == 0) src_off = field("src_offset"), src_bytes = field("src_bytes");
    if (key.rfind("RUN=", 0) == 0) {
      Run r;
      in >> r.name;
      r.sft = field("in_sft"), r.offset = field("offset"), r.done = field("done");
      r.bits = field("bits"), r.dst = field("dst_offset"), r.outside = field("outside_words");
      printf(" %s\n", line.c_str());
      runs.push_back(r);
    }
  }
  require(tw == 512 && th == 64 && src_bytes == tw * th * 2, "bad test header");
  require(!runs.empty(), "no encode attempted");
  std::ifstream b(bin, std::ios::binary);
  Bytes raw((std::istreambuf_iterator<char>(b)), {});
  require(size_t(src_off) + src_bytes <= raw.size(), "test file too short");
  std::vector<uint16_t> src(size_t(tw) * th);
  memcpy(src.data(), raw.data() + src_off, src_bytes);
  bool verified = true;
  for (const Run& r : runs) {
    const Profile p = r.name == "still14" ? Profile::Still14 : Profile::Bounded12;
    printf(" %s: ", r.name.c_str());
    if (!r.done || !r.bits) { printf("no valid output to check\n"); verified = false; continue; }
    require((r.name == "still14" && r.sft == 2 && r.offset == 2048) ||
            (r.name == "bounded12" && r.sft == 4 && r.offset == 0), "invalid encoder profile");
    require(r.bits <= 0x20000u * 8 && size_t(r.dst) + (r.bits + 7) / 8 <= raw.size(),
            "output past the end of the file");
    Stream sw;
    analyze(src.data(), tw, tw, th, r.sft, &sw, p, r.offset);
    auto expected = [&](size_t i) { return std::min(65535U, src[i] + r.offset) >> r.sft; };
    Bytes hw(raw.begin() + r.dst, raw.begin() + r.dst + (r.bits + 7) / 8);
    if (r.bits & 7) hw.back() &= uint8_t((1u << (r.bits & 7)) - 1);
    size_t first = 0;
    while (first < hw.size() && first < sw.data.size() && hw[first] == sw.data[first]) ++first;
    const bool exact = sw.bits == r.bits && sw.data == hw;
    std::vector<uint16_t> back(size_t(tw) * (th + 4));
    auto d = decode(hw, r.bits, p, back, tw, tw, th + 4);
    unsigned same = 0, diffs = 0;
    long first_diff = -1;
    if (d.ok())
      for (size_t i = 0; i < src.size(); ++i) {
        if (back[i] == expected(i)) ++same;
        else if (diffs++ == 0) first_diff = long(i);
      }
    verified &= exact && d.ok() && same == src.size() && !r.outside;
    printf("hardware %u bits, software %llu bits, %s (first differing byte %zu); decode %s, %u/%zu samples = saturated(source+offset)>>%u",
           r.bits, (unsigned long long)sw.bits, exact ? "BIT-EXACT" : "DIFFERENT", first,
           d.ok() ? "ok" : d.error().c_str(), same, src.size(), r.sft);
    if (first_diff >= 0)
      printf(", first mismatch at x=%ld y=%ld: decoded %u, saturated(source+offset)>>%u %u", first_diff % tw, first_diff / tw,
             back[size_t(first_diff)], r.sft, expected(size_t(first_diff)));
    printf(", %.3f bpp, outside words %u\n", r.bits / double(tw * th), r.outside);
  }
  require(verified, "encoder verification failed");
}
// Replay the measured live frame in software. Unlike the memory test, live
// frames have no four-row flush. Check every reconstructed code including
// the last partially filled byte, then estimate the centred scope crop.
static void compare_presets(const std::vector<uint16_t>& px, unsigned w, unsigned h, unsigned measured) {
  constexpr const char* names[] = {"Lossless", "Fine", "Balanced", "Compact", "Economy"};
  const unsigned scope = std::min(h, (w * 100U / 239U) & ~3U);
  if (!scope) return;
  std::vector<uint16_t> codes(px.size()), back(px.size());
  printf("Software estimate, 24p payload only. Full %ux%u, scope %ux%u\n", w, h, w, scope);
  for (unsigned q = 0; q <= 4; ++q) {
    auto p = q == 0 ? Profile::Bounded12 : q == 4 ? Profile::GmTight : Profile::Gm5_1;
    uint64_t error = 0;
    for (size_t i = 0; i < px.size(); ++i) {
      codes[i] = q ? gm_forward(px[i], s5rv_gm_curves_v2[q-1]) : px[i];
      if (q) error += std::abs(16 * int(px[i]) - int(kGmMid16V2[q-1][codes[i]]));
    }
    Stream stream;
    auto counts = analyze(codes.data(), w, w, h, 0, &stream, p, 0, 0);
    require(stream.bits == size_bits(counts, codebook(p)), "preset bit count mismatch");
    if (!q) require(stream.bits == measured, "lossless size differs from live capture");
    require(decode(stream.data, stream.bits, p, back, w, w, h).ok() && back == codes,
            "preset round trip failed");
    auto crop = codes.data() + size_t(((h - scope) / 2) & ~1U) * w;
    auto cropped = analyze(crop, w, w, scope, 0, nullptr, p, 0, 0);
    printf("  %-9s %.3f bpp, %.1f MB/s full, %.1f MB/s scope, mean absolute error %.2f codes\n",
           names[q], double(stream.bits) / px.size(), stream.bits * 3e-6,
           size_bits(cropped, codebook(p)) * 3e-6, double(error) / (16.0 * px.size()));
  }
}
// Decode the camera's live-view encodes (RCMLIVEn.BIN, windows from the
// LIVE_WIN / LIVE_RCM lines of RCMTESTn.TXT) and write one 16-bit PGM each.
static void live(const char* txt, const char* bin, const char* out_prefix, int frame) {
  std::ifstream t(txt);
  require(bool(t), "cannot open test description");
  struct Win { unsigned w = 0, h = 0, off = 0, done = 0, bits = 0, x = 0, y = 0; bool have = false, b12 = false; };
  std::vector<Win> wins;
  for (std::string line; std::getline(t, line);) {
    auto field = [&](const char* name) {
      auto at = line.find(std::string(" ") + name + "=");
      require(at != std::string::npos, "missing live field");
      return unsigned(std::stoul(line.substr(at + strlen(name) + 2)));
    };
    const bool full = frame >= 0;
    if (full ? line.rfind("LIVE_FULL f=" + std::to_string(frame) + " ", 0) == 0
             : line.rfind("LIVE_WIN=", 0) == 0) {
      Win w;
      auto at = line.find(" window=");
      require(at != std::string::npos && sscanf(line.c_str() + at, " window=%ux%u", &w.w, &w.h) == 2, "bad window");
      require(w.w && w.h && !(w.w & 1) && !(w.h & 1) && w.w <= 8192 && w.h <= 8192, "invalid dimensions");
      w.b12 = line.find("table=bounded12") != std::string::npos;
      unsigned in_sft = field("in_sft"), offset = full ? 0 : field("offset");
      require(w.b12 ? in_sft <= 4 && offset == 0
                    : in_sft <= 4 && line.find("table=still14") != std::string::npos,
              "unexpected live profile");
      if (full) {
        auto origin = line.find(" origin=");
        require(origin != std::string::npos && sscanf(line.c_str() + origin, " origin=%u,%u", &w.x, &w.y) == 2,
                "bad full frame origin");
        w.done = field("done");
        w.bits = field("bits");
        w.have = true;
        require(w.done && line.find(" axi=00000000,00000000") != std::string::npos, "incomplete full frame");
      } else {
        w.off = field("file_offset"), w.x = field("hstart"), w.y = field("vstart");
      }
      wins.push_back(w);
    }
    if (line.rfind("LIVE_RCM ", 0) == 0 && !wins.empty() && !wins.back().have) {
      wins.back().done = field("done"), wins.back().bits = field("bits"), wins.back().have = true;
    }
  }
  require(!wins.empty(), frame < 0 ? "no LIVE_WIN lines" : "missing full frame");
  require(frame < 0 || wins.size() == 1, "ambiguous full frame");
  std::ifstream b(bin, std::ios::binary);
  require(bool(b), "cannot open live payload");
  Bytes raw((std::istreambuf_iterator<char>(b)), {});
  bool any = false;
  for (size_t i = 0; i < wins.size(); ++i) {
    const Win& w = wins[i];
    printf(" window %zu at %u,%u %ux%u %s: ", i, w.x, w.y, w.w, w.h, w.b12 ? "bounded12" : "still14");
    if (!w.have || !w.bits) { printf("no output\n"); continue; }
    if (!w.done) { printf("incomplete capture\n"); continue; }
    const size_t bytes = (size_t(w.bits) + 7) / 8;
    if (i + 1 < wins.size() && size_t(w.off) + bytes > wins[i+1].off) {
      printf("overlaps next window (%zu bytes at %u, next starts at %u), skipped\n", bytes, w.off, wins[i+1].off);
      continue;
    }
    require(size_t(w.off) + bytes <= raw.size(), "output past the end of the file");
    Bytes hw(raw.begin() + w.off, raw.begin() + w.off + bytes);
    if (w.bits & 7) hw.back() &= uint8_t((1u << (w.bits & 7)) - 1);
    std::vector<uint16_t> px(size_t(w.w) * w.h);
    // The encoder clamps its predictor to HUFF_CLIP (0x0FFF bounded12, 0x3FFF still14).
    auto d = decode(hw, w.bits, w.b12 ? Profile::Bounded12 : Profile::Still14, px, w.w, w.w, w.h,
                    w.b12 ? 0x0FFF : 0x3FFF);
    if (!d.ok()) { printf("decode failed: %s\n", d.error().c_str()); continue; }
    double sum[4] = {}, cnt[4] = {};
    uint16_t lo = 0xffff, hi = 0;
    for (unsigned y = 0; y < w.h; ++y)
      for (unsigned x = 0; x < w.w; ++x) {
        uint16_t v = px[size_t(y) * w.w + x];
        lo = std::min(lo, v), hi = std::max(hi, v);
        sum[(y & 1) * 2 + (x & 1)] += v, cnt[(y & 1) * 2 + (x & 1)] += 1;
      }
    printf("%u bits, %.3f bpp, min %u max %u, 2x2 means %.1f %.1f %.1f %.1f",
           w.bits, w.bits / double(w.w * w.h), lo, hi, sum[0] / cnt[0], sum[1] / cnt[1], sum[2] / cnt[2], sum[3] / cnt[3]);
    std::string name = std::string(out_prefix) + (frame < 0 ? "_w" + std::to_string(i) : "_f" + std::to_string(frame)) + ".pgm";
    std::ofstream o(name, std::ios::binary);
    o << "P5\n" << w.w << " " << w.h << "\n65535\n";
    for (uint16_t v : px) { char be[2] = {char(v >> 8), char(v & 0xff)}; o.write(be, 2); }
    o.close();
    require(bool(o), "cannot write PGM");
    printf(", wrote %s\n", name.c_str());
    if (frame == 0 && w.b12 && hi <= 4095) compare_presets(px, w.w, w.h, w.bits);
    any = true;
  }
  require(any, "no live window decoded");
}

int main(int argc, char** argv) {
  const std::string_view mode = argc > 1 ? argv[1] : "";
  if (argc == 5 && (mode == "--live" || mode == "--full" || mode == "--full14")) try {
      printf("%s\n", std::filesystem::path(argv[3]).filename().string().c_str());
      live(argv[2], argv[3], argv[4], mode == "--live" ? -1 : mode == "--full" ? 0 : 3);
      return 0;
    } catch (const std::exception& e) {
      fprintf(stderr, " %s\n", e.what());
      return 1;
    }
  if (argc == 4 && std::string_view(argv[1]) == "--enctest") try {
      printf("%s\n", std::filesystem::path(argv[3]).filename().string().c_str());
      enctest(argv[2], argv[3]);
      return 0;
    } catch (const std::exception& e) {
      fprintf(stderr, " %s\n", e.what());
      return 1;
    }
  if (argc == 4 && std::string_view(argv[1]) == "--planes") try {
      printf("%s", std::filesystem::path(argv[3]).filename().string().c_str());
      planes(argv[2], argv[3]);
      return 0;
    } catch (const std::exception& e) {
      fprintf(stderr, " %s\n", e.what());
      return 1;
    }
  bool trace = argc > 1 && std::string_view(argv[1]) == "--trace";
  if (argc < 2 || (trace && argc != 4)) {
    fprintf(stderr, "usage: rcm_lab FILE.RW2|HW12P.BIN ...\n       rcm_lab --trace RCMTRACE.TXT FILE.RW2\n"
                    "       rcm_lab --planes SENDUAL.TXT SENDUAL.BIN\n"
                    "       rcm_lab --enctest RCMTEST.TXT RCMTEST.BIN\n"
                    "       rcm_lab --live RCMLIVE.TXT RCMLIVE.BIN OUT_PREFIX\n"
                    "       rcm_lab --full RCMLIVE.TXT RCMFULL.BIN OUT_PREFIX\n"
                    "       rcm_lab --full14 RCMLIVE.TXT RCM14.BIN OUT_PREFIX\n");
    return 2;
  }
  int failed = 0;
  for (int i = trace ? 3 : 1; i < argc; ++i) try {
      auto f = RawFileReader::open(argv[i]);
      if (!f) throw std::runtime_error(f.error());
      uint8_t magic[4];
      require((*f)->read_at(0, magic, 4), "missing header");
      printf("%s", std::filesystem::path(argv[i]).filename().string().c_str());
      fflush(stdout);
      if (get(magic, 0) == 0x554949)
        rw2(**f, trace ? argv[2] : nullptr);
      else {
        require(!trace, "trace comparison requires an RW2");
        clip(argv[i], **f);
      }
      fflush(stdout);
    } catch (const std::exception& e) {
      fprintf(stderr, " %s: %s\n", argv[i], e.what());
      failed = 1;
    }
  return failed;
}
