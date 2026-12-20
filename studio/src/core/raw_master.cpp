#include "core/raw_master.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <deque>
#include <fstream>
#include <future>
#include <thread>

#include "core/lj92.h"
#include "platform/platform.h"
#include "s5rv_planes.h"

namespace lb {
namespace fs = std::filesystem;
bool is_raw_master(const fs::path& path) {
  auto ext = path.extension().string();
  for (auto& ch : ext) ch = char(std::toupper(static_cast<unsigned char>(ch)));
  return ext == ".LBR";
}

unsigned master_sample_bits(uint8_t codec) {
  switch (codec) {
    case 0:
      return 16;
    case 1:
    case 6:
      return 12;
    case 17:
      return 10;
    case 5:
      return 8;
    case 15:
      return 7;
    case 16:
      return 6;
    default:
      return 0;
  }
}
namespace {
const unsigned workers = std::clamp(std::thread::hardware_concurrency(), 1u, 6u);
// LE: magic, block count, index CRC32, header CRC32. Blocks follow in order,
// then one index row per block: original bytes, stored bytes, stored CRC32,
// width | precision << 16 (zero for verbatim). Offsets are 64-bit prefix sums.
constexpr uint32_t magic = 0x3152424c, block_limit = 4U << 20, count_limit = 2U << 20;
void put(std::vector<uint8_t>& v, uint32_t n) {
  for (int i = 0; i < 4; ++i) v.push_back(uint8_t(n >> (8 * i)));
}
uint32_t get(const uint8_t* p) {
  return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
struct Block {
  uint64_t start, pos;
  uint32_t bytes, stored, crc, width, bits;
};

class MasterReader final : public RawFileReader {
 public:
  explicit MasterReader(std::unique_ptr<RawFileReader> src) : src_(std::move(src)) {}
  uint64_t size() const override { return size_; }
  bool init() {
    uint8_t h[16];
    if (!src_->read_at(0, h, sizeof h) || get(h) != magic || raw_crc32(h, 12) != get(h + 12)) return false;
    uint32_t count = get(h + 4);
    if (!count || count > count_limit || src_->size() < 16 + 16ULL * count) return false;
    std::vector<uint8_t> ix(count * 16);
    const auto end = src_->size() - ix.size();
    if (!src_->read_at(end, ix.data(), ix.size()) || raw_crc32(ix.data(), ix.size()) != get(h + 8))
      return false;
    uint64_t pos = 16;
    for (size_t j = 0; j < ix.size(); j += 16) {
      auto p = ix.data() + j;
      Block b{size_, pos, get(p), get(p + 4), get(p + 8), get(p + 12) & 65535U, get(p + 12) >> 16};
      if (!b.bytes || b.bytes > block_limit || !b.stored || b.stored > b.bytes || pos + b.stored > end)
        return false;
      if (b.bits) {
        if ((b.bits != 12 && b.bits != 16 && b.bits != 10 && b.bits != 8 && b.bits != 7 && b.bits != 6) ||
            !b.width || (b.width & 1) || (b.width * b.bits) % 8)
          return false;
        uint32_t row = b.width * b.bits / 8;
        if (b.bytes % row || b.bytes / row < 2 || b.bytes / row > 65535) return false;
      } else if (b.width || b.bytes != b.stored)
        return false;
      index_.push_back(b);
      pos += b.stored;
      size_ += b.bytes;
    }
    return pos == end;
  }
  bool read_at(uint64_t off, void* dst, size_t n) override {
    if (off > size_ || n > size_ - off) return false;
    auto* out = static_cast<uint8_t*>(dst);
    auto it = std::upper_bound(index_.begin(), index_.end(), off,
                               [](uint64_t x, const Block& b) { return x < b.start; });
    if (n) --it;
    // File access stays serial. Full blocks decode straight into disjoint
    // ranges of the caller's frame. Partial reads keep one decoded block.
    std::vector<std::future<bool>> jobs;
    auto join = [&]() {
      for (auto& job : jobs)
        if (!job.get()) return false;
      jobs.clear();
      return true;
    };
    while (n) {
      const size_t j = off - it->start, k = std::min(n, size_t(it->bytes) - j);
      if (cache_pos_ == it->pos) {
        std::memcpy(out, cache_.data() + j, k);
      } else {
        std::vector<uint8_t> enc(it->stored);
        if (!src_->read_at(it->pos, enc.data(), enc.size())) return false;
        if (k == it->bytes && it->bits && k >= (256u << 10) && workers > 1) {
          jobs.push_back(std::async(decode, *it, std::move(enc), out));
          if (jobs.size() == workers && !join()) return false;
        } else {
          cache_pos_ = 0;
          cache_.resize(it->bytes);
          if (!decode(*it, enc, cache_.data())) return false;
          cache_pos_ = it->pos;
          std::memcpy(out, cache_.data() + j, k);
        }
      }
      out += k;
      off += k;
      n -= k;
      ++it;
    }
    return join();
  }

 private:
  static bool decode(const Block& b, const std::vector<uint8_t>& enc, uint8_t* q) {
    if (raw_crc32(enc.data(), enc.size()) != b.crc) return false;
    if (!b.bits) {
      std::memcpy(q, enc.data(), b.bytes);
      return true;
    }
    uint8_t precision = 0;
    auto px =
        lj92_decode_bayer(enc.data(), enc.size(), b.width, b.bytes / (b.width * b.bits / 8), &precision);
    if (!px || precision != std::max(8u, b.bits)) return false;
    if (b.bits == 12) {
      for (size_t i = 0; i < px->size(); i += 2) {
        uint16_t a = (*px)[i], c = (*px)[i + 1];
        *q++ = uint8_t(a);
        *q++ = uint8_t((a >> 8) | (c << 4));
        *q++ = uint8_t(c >> 4);
      }
    } else {
      uint32_t acc = 0, used = 0;
      for (auto value : *px) {
        if (value >= (1u << b.bits)) return false;
        acc |= uint32_t(value) << used;
        used += b.bits;
        while (used >= 8) {
          *q++ = uint8_t(acc);
          acc >>= 8;
          used -= 8;
        }
      }
    }
    return true;
  }
  std::unique_ptr<RawFileReader> src_;
  std::vector<Block> index_;
  uint64_t size_ = 0, cache_pos_ = 0;
  std::vector<uint8_t> cache_;
};

struct Packed {
  std::vector<uint8_t> bytes;
  uint32_t original, crc, format;
};

Result<Packed> compress_block(std::vector<uint8_t> data, unsigned width, unsigned bits, unsigned rows) {
  const auto original = uint32_t(data.size());
  unsigned format = 0;
  if (bits && rows >= 2) {
    std::vector<uint16_t> px(size_t(rows) * width);
    const uint8_t* q = data.data();
    if (bits == 12) {
      for (size_t i = 0; i < px.size(); i += 2) {
        px[i] = q[0] | ((q[1] & 15) << 8);
        px[i + 1] = (q[1] >> 4) | (q[2] << 4);
        q += 3;
      }
    } else {
      uint32_t acc = 0, used = 0;
      for (auto& value : px) {
        while (used < bits) {
          acc |= uint32_t(*q++) << used;
          used += 8;
        }
        value = uint16_t(acc & ((1u << bits) - 1));
        acc >>= bits;
        used -= bits;
      }
    }
    auto enc = lj92_encode_bayer(px.data(), width, rows, uint8_t(std::max(bits, 8u)));
    if (!enc) return err(enc.error());
    if (enc->size() < data.size()) {
      data = std::move(*enc);
      format = width | (bits << 16);
    }
  }
  auto crc = raw_crc32(data.data(), data.size());
  return Packed{std::move(data), original, crc, format};
}

Status pack(RawFileReader& src, std::ofstream& out, const RawClipDetail& clip, const Progress& progress) {
  out.write("................", 16);
  std::vector<uint8_t> index;
  // Bound memory independently of clip length. Write in source order even
  // when the next block compresses faster than the preceding one.
  std::deque<std::future<Result<Packed>>> pending;
  auto drain = [&]() -> Status {
    auto item = pending.front().get();
    pending.pop_front();
    if (!item) return err(item.error());
    if (index.size() >= count_limit * 16ULL) return err("Clip has too many blocks");
    put(index, item->original);
    put(index, uint32_t(item->bytes.size()));
    put(index, item->crc);
    put(index, item->format);
    if (!out.write(reinterpret_cast<const char*>(item->bytes.data()), item->bytes.size()))
      return err("Master write failed. Check free space.");
    return {};
  };
  uint64_t pos = 0;
  auto emit = [&](uint64_t end, uint32_t width = 0, uint32_t bits = 0) -> Status {
    if (end < pos || end > src.size()) return err("Invalid frame extent");
    if (width > 65535 || (width & 1)) return err("Invalid master geometry");
    if ((width * bits) % 8) bits = 0;  // keep byte padding on uncommon log widths
    const unsigned row = bits ? width * bits / 8 : 1;
    if (!row || (end - pos) % row) return err("Invalid master geometry");
    while (pos < end) {
      if (progress && !progress("Compressing original RAW", float(0.7 * pos / src.size())))
        return err("Cancelled");
      const size_t rows =
          std::min<uint64_t>((end - pos) / row, bits ? std::min(65534U, block_limit / row) : block_limit);
      std::vector<uint8_t> data(rows * row);
      if (!src.read_at(pos, data.data(), data.size())) return err("Could not read RAW master source");
      pos += data.size();
      auto policy =
          !bits || workers == 1 ? std::launch::deferred : std::launch::async | std::launch::deferred;
      pending.push_back(std::async(policy, compress_block, std::move(data), width, bits, unsigned(rows)));
      if (pending.size() >= workers) LB_TRY(drain());
    }
    return {};
  };
  for (const auto& fe : clip.frames) {
    auto codec = s5rv_frame_codec(clip.info, fe.flags);
    uint32_t width = clip.info.width, skip = 0;
    if (codec == 6 && (clip.info.file_flags & S5RV_FLAG_SEN_PLANES)) {
      s5rv_plane_hdr_t h{};
      if (!src.read_at(fe.payload_offset, &h, sizeof h) || h.magic != S5RV_PLANE_MAGIC ||
          h.hash != s5rv_plane_hash(&h) || !s5rv_plane_valid(width, clip.info.height, h.seam, h.crop) ||
          h.skip < sizeof h || h.skip >= sizeof h + 4096 ||
          h.skip + 2ULL * clip.info.height * S5RV_PLANE_STEP != fe.payload_bytes)
        return err("Invalid SEN2 descriptor");
      skip = h.skip;
      width = 3072;
    }
    const unsigned bits = master_sample_bits(codec);
    if (!bits) return err("Compact master requires uncompressed RAW or packed log clips.");
    LB_TRY(emit(fe.payload_offset + skip));
    LB_TRY(emit(fe.payload_offset + fe.payload_bytes, width, bits));
  }
  LB_TRY(emit(src.size()));
  while (!pending.empty()) LB_TRY(drain());
  out.write(reinterpret_cast<const char*>(index.data()), index.size());
  std::vector<uint8_t> hdr;
  put(hdr, magic);
  put(hdr, uint32_t(index.size() / 16));
  put(hdr, raw_crc32(index.data(), index.size()));
  put(hdr, raw_crc32(hdr.data(), hdr.size()));
  out.seekp(0);
  out.write(reinterpret_cast<const char*>(hdr.data()), hdr.size());
  return out ? Status{} : Status(err("Could not finish master index"));
}
}  // namespace

Result<std::unique_ptr<RawFileReader>> open_raw_master(std::unique_ptr<RawFileReader> file) {
  auto r = std::make_unique<MasterReader>(std::move(file));
  if (!r->init()) return err("Invalid or incomplete Lightbulb RAW master");
  return std::unique_ptr<RawFileReader>(std::move(r));
}

Result<MasterReport> convert_raw_master(const fs::path& source, const fs::path& parent,
                                        const Progress& progress) {
  const bool restore = is_raw_master(source);
  auto clip = inspect_s5rv_clip_detailed(source);
  if (!clip) return err(clip.error());
  if (clip->frames.empty() || clip->info.truncated) return err("Cannot archive a truncated or empty clip");
  auto src = RawFileReader::open(source);
  if (!src) return err(src.error());
  std::error_code ec;
  const auto folder = unused_folder(
      parent, cinemadng_folder_name("{clip}", clip->info.stem) + (restore ? "_Restored" : "_Master"));
  if (!fs::create_directories(folder, ec)) return err("Could not create " + folder.string());
  auto dst = folder / source.filename();
  dst.replace_extension(restore ? ".BIN" : ".LBR");
  const auto tmp = folder / (restore ? "restoring.part" : "packing.part");
  struct Cleanup {
    fs::path dir;
    std::vector<fs::path> created;
    bool keep = false;
    ~Cleanup() {
      if (keep) return;
      std::error_code ec;
      for (const auto& file : created) fs::remove(file, ec);
      fs::remove(dir, ec);  // only if empty
    }
  } cleanup{folder, {tmp}};
  std::ofstream out(tmp, std::ios::binary);
  if (!out) return err("Could not open master output");
  auto& rd = **src;
  std::vector<uint8_t> a(size_t(workers) * block_limit), b(a.size());
  if (!restore) {
    LB_TRY(pack(rd, out, *clip, progress));
  } else
    for (uint64_t pos = 0; pos < rd.size();) {
      if (progress && !progress("Restoring original BIN", float(0.7 * pos / rd.size())))
        return err("Cancelled");
      auto n = std::min<uint64_t>(a.size(), rd.size() - pos);
      if (!rd.read_at(pos, a.data(), n) || !out.write(reinterpret_cast<char*>(a.data()), n))
        return err("Corrupt master or restore write failed");
      pos += n;
    }
  out.close();
  if (!out) return err("Could not finish master write");
  LB_TRY(platform::sync_file(tmp));
  platform::drop_file_cache(tmp);
  // Keep the new media out of folder scans until the full round trip passes.
  auto saved = RawFileReader::open(tmp);
  if (saved && !restore) saved = open_raw_master(std::move(*saved));
  if (!saved || (*saved)->size() != rd.size()) return err("Master verification failed");
  for (uint64_t pos = 0; pos < rd.size();) {
    if (progress && !progress("Verifying every byte", float(0.7 + 0.3 * pos / rd.size())))
      return err("Cancelled");
    auto n = std::min<uint64_t>(a.size(), rd.size() - pos);
    if (!rd.read_at(pos, a.data(), n) || !(*saved)->read_at(pos, b.data(), n) ||
        std::memcmp(a.data(), b.data(), n))
      return err("Master verification failed at byte " + std::to_string(pos));
    pos += n;
  }
  saved->reset();
  for (const char* ext : {".TXT", ".txt", ".WAV", ".wav", ".LOG", ".log"}) {
    auto side = source;
    side.replace_extension(ext);
    if (!fs::is_regular_file(side, ec)) continue;
    const auto copy = folder / side.filename();
    if (fs::copy_file(side, copy, fs::copy_options::skip_existing, ec))
      cleanup.created.push_back(copy);
    else if (ec)
      return err("Could not copy " + side.filename().string());
  }
  const auto bytes = fs::file_size(tmp, ec);
  if (ec) return err("Could not check master size");
  fs::rename(tmp, dst, ec);
  if (ec) return err("Cannot finalize master");
  cleanup.keep = true;
  LB_TRY(platform::sync_dir(folder));
  return MasterReport{dst, clip->info.file_bytes, bytes};
}
}  // namespace lb
