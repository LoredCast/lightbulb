#include "core/rt_dump.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>

#include "core/camera.h"
#include "core/camera_consts.h"
#include "core/card_io.h"
#include "core/raw_dng.h"
#include "core/sha256.h"
#include "core/shutdown.h"
#include "nlohmann/json.hpp"

namespace lb {
#define LB_READ(var, expr)                   \
  auto var##_r = (expr);                     \
  if (!var##_r) return err(var##_r.error()); \
  auto var = *var##_r
namespace fs = std::filesystem;
namespace {
using namespace fw;
constexpr uint32_t kBlock = 65536, kExport = 14, kVersion = 0x3144424c;
constexpr uint64_t kMaxSize = 4ULL << 30;       // imported archives
constexpr uint32_t kMaxLiveSize = 2U << 30;     // live capture through Lightbulb OS
// Fixed Lightbulb scratch window. No source addresses from the camera or
// a manifest are ever used to select a USB read.
constexpr uint64_t kWindow = 0x1C6800000ULL;
uint32_t fnv(std::span<const uint8_t> data) {
  uint32_t hash = 2166136261U;
  for (auto v : data) hash = (hash ^ v) * 16777619U;
  return hash;
}
std::string hash_text(uint32_t n) {
  std::ostringstream s;
  s << "0x" << std::hex << std::setw(8) << std::setfill('0') << n;
  return s.str();
}
bool running(const DumpProgress& cb, const std::string& msg, uint64_t pos, uint64_t size) {
  return !stopping() && (!cb || cb(msg, size ? float(pos) / float(size) : 0));
}
struct Block {
  std::string range, file;
  uint64_t start = 0, len = 0, offset = 0;
  uint32_t hash = 0;
  bool valid() const {
    return !range.empty() && range.size() <= 40 &&
           range.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") ==
               std::string::npos &&
           len && len <= (4U << 20) && start + len >= start && offset + len >= offset;
  }
};

// Fixed slices only. Never follow a pointer from an archive. Recovery is
// informational and never selects a profile for a connected camera.
struct SnapshotField {
  uint64_t address;
  std::vector<uint8_t> bytes;
  bool complete = false, verified = false;
  SnapshotField(uint64_t a, size_t n) : address(a), bytes(n) {}
  void observe(const Block& b, std::span<const uint8_t> data, bool matched) {
    if (address < b.start || address + bytes.size() > b.start + b.len) return;
    std::copy_n(data.begin() + (address - b.start), bytes.size(), bytes.begin());
    complete = true;
    verified = matched;
  }
  uint64_t value(size_t offset, size_t count) const {
    uint64_t v = 0;
    for (size_t i = 0; i < count; ++i) v |= uint64_t(bytes.at(offset + i)) << (8 * i);
    return v;
  }
};

struct BodySnapshot {
  const lb_body_t& body;
  SnapshotField active, crop, table, slots, rates, dispatch, palette;
  explicit BodySnapshot(const lb_body_t& p)
      : body(p), active(p.active, 8), crop(p.crop, 8), table(p.table, LB_SENSOR_ROWS * LB_SENSOR_STRIDE),
        slots(p.slots, 96 * 4), rates(p.rates, 96 * 2), dispatch(p.dispatch, 25 * 16), palette(p.palette, 1024) {}

  nlohmann::json report(bool identity_verified) const {
    nlohmann::json j = {{"product", body.product}, {"firmware", body.version},
                        {"identity_verified", identity_verified}};
    if (active.complete && crop.complete) {
      int row = lb_sensor_index(&body, active.value(0, 8));
      j["live"] = {{"row", row}, {"label", lb_sensor_label(row)}, {"crop_width", crop.value(0, 4)},
                   {"crop_height", crop.value(4, 4)}, {"verified", active.verified && crop.verified}};
    }
    if (palette.verified) j["palette_fnv"] = hash_text(fnv(palette.bytes));
    if (!table.verified) return j;
    for (unsigned i = 0; i < LB_SENSOR_ROWS; ++i) {
      size_t off = i * LB_SENSOR_STRIDE;
      j["sensor_rows"].push_back({{"index", i}, {"width", table.value(off + 62, 2)},
                                  {"height", table.value(off + 64, 2)}, {"bin_x", table.value(off + 36, 2)},
                                  {"bin_y", table.value(off + 38, 2)}});
    }
    if (!slots.verified || !rates.verified || !dispatch.verified) return j;
    for (unsigned i = 0; i < 96; ++i) {
      auto id = slots.value(i * 4, 4);
      auto hz100 = rates.value(i * 2, 2);
      if (id >= 25 || !hz100 || hz100 == 65535 || dispatch.value(id * 16, 8) != id) continue;
      int row = lb_sensor_index(&body, dispatch.value(id * 16 + 8, 8));
      if (row >= 0)
        j["drive_slots"].push_back({{"slot", i}, {"dispatch", id}, {"row", row}, {"hz_x100", hz100}});
    }
    return j;
  }
};

// A private output folder avoids replacing an earlier backup. Normal
// filesystems get a flat image. Document providers get bounded segments
// and the same manifest the card importer accepts.
class Output {
  fs::path dir;
  std::ofstream out;
  CardBackend* provider = nullptr;
  Sha256 sha;
  nlohmann::json ranges = nlohmann::json::array();
  std::ostringstream manifest;
  std::vector<uint8_t> segment;
  unsigned part = 0, mismatches = 0;
  uint64_t bytes = 0;
  bool committed = false;
  SnapshotField model{LB_MODEL_VA, 2}, firmware{LB_FIRMWARE_VA, 2};
  std::vector<BodySnapshot> profiles;
  std::string filename() const {
    std::ostringstream s;
    s << "RTDMP" << std::setw(2) << std::setfill('0') << part << ".BIN";
    return s.str();
  }
  Status flush_part() {
    if (segment.empty()) return {};
    auto file = (dir / filename()).generic_string();
    LB_TRY(provider->write(file, segment));
    auto check = provider->read(file, segment.size() + 1);
    if (!check || *check != segment) return err("Could not verify the saved dump segment.");
    ++part;
    segment.clear();
    return {};
  }

 public:
  Status open(const fs::path& root, uint64_t total, bool inspect_profiles = false) {
    if (inspect_profiles)
      for (const auto& body : lb_bodies) profiles.emplace_back(body);
    if (root.empty()) return err("Choose a destination folder.");
    provider = card_backend(root);
    std::error_code ec;
    if (!provider && !fs::is_directory(root, ec)) return err("Destination folder is unavailable.");
    if (!provider && fs::space(root, ec).available < total + 1048576 && !ec)
      return err("Not enough free space for this snapshot.");
    auto id = std::chrono::system_clock::now().time_since_epoch().count();
    auto folder = root / ("Lightbulb-RTOS-" + std::to_string(id));
    if (provider) {
      if (provider->stat(folder.generic_string()).exists) return err("Choose another output folder.");
    } else if (!fs::create_directory(folder, ec))
      return err("Could not create a new dump folder.");
    dir = folder;
    if (!provider) {
#ifndef _WIN32
      // Private by default on filesystems supporting POSIX permissions.
      fs::permissions(dir, fs::perms::owner_all, fs::perm_options::replace, ec);
#endif
      out.open(dir / "rtdump.partial", std::ios::binary);
      if (!out) return err("Cannot write the dump in that folder.");
    }
    return {};
  }
  ~Output() {
    if (committed || dir.empty() || provider) return;
    if (out.is_open()) out.close();
    std::error_code ec;
    fs::remove(dir / "rtdump.partial", ec);
    fs::remove(dir / "rtdump_ranges.json", ec);
    fs::remove(dir, ec);
  }
  Status add(const Block& b, std::span<const uint8_t> data, bool recover = false) {
    if (!b.valid() || data.size() != b.len) return err("Incomplete snapshot block.");
    const auto actual = fnv(data);
    if (actual != b.hash) ++mismatches;
    if (!profiles.empty()) {
      model.observe(b, data, actual == b.hash);
      firmware.observe(b, data, actual == b.hash);
      for (auto& p : profiles)
        for (auto* field : {&p.active, &p.crop, &p.table, &p.slots, &p.rates, &p.dispatch, &p.palette})
          field->observe(b, data, actual == b.hash);
    }
    if (actual != b.hash && !recover)
      return err("Checksum failed in " + b.range + " at block " + std::to_string(ranges.size() + 1) + ".");
    if (provider) {
      if (segment.size() + b.len > (4U << 20)) LB_TRY(flush_part());
      manifest << "file=" << filename() << " start=0x" << std::hex << b.start << " len=0x" << b.len
               << " range=" << b.range << " fnv=" << hash_text(b.hash) << " offset=0x" << segment.size()
               << " chunk=" << std::dec << ranges.size() << "\n";
      segment.insert(segment.end(), data.begin(), data.end());
    } else {
      out.write(reinterpret_cast<const char*>(data.data()), data.size());
      if (!out) return err("Writing the snapshot failed. Check free space.");
    }
    sha.update(data.data(), data.size());
    ranges.push_back({{"index", ranges.size()},
                      {"chunk", ranges.size()},
                      {"file", provider ? filename() : "rtdump.bin"},
                      {"offset", provider ? segment.size() - data.size() : bytes},
                      {"range", b.range},
                      {"start", b.start},
                      {"len", b.len},
                      {"fnv1a", hash_text(actual)},
                      {"fnv_expected", hash_text(b.hash)},
                      {"fnv_ok", actual == b.hash}});
    bytes += b.len;
    return {};
  }
  Result<DumpReport> finish(uint64_t total, const std::string& expected_sha = {}) {
    if (!total || total != bytes) return err("The snapshot is incomplete.");
    auto hash = Sha256::to_hex(sha.finish());
    if (!expected_sha.empty() && hash != expected_sha)
      return err("The archived image does not match the SHA-256 in its range map.");
    nlohmann::json camera;
    std::string summary;
    for (const auto& p : profiles) {
      if (!model.complete || !firmware.complete || model.value(0, 2) != p.body.model ||
          firmware.value(0, 2) != p.body.firmware) continue;
      camera = p.report(model.verified && firmware.verified);
      summary = std::string(p.body.name) + " FW " + p.body.version;
      if (!model.verified || !firmware.verified) summary += " (unverified identity)";
      if (camera.contains("sensor_rows"))
        summary += " · " + std::to_string(camera["sensor_rows"].size()) + " sensor rows";
      if (camera.contains("drive_slots"))
        summary += " · " + std::to_string(camera["drive_slots"].size()) + " drive slots";
      break;
    }
    if (provider) {
      LB_TRY(flush_part());
      if (!camera.is_null()) {
        auto body = camera.dump(2);
        LB_TRY(provider->write((dir / "camera.json").generic_string(), {reinterpret_cast<const uint8_t*>(body.data()), body.size()}));
      }
      manifest << "summary files=" << part << " chunks=" << ranges.size() << " bytes=" << bytes << " errors=0\n";
      auto text = manifest.str();
      if (mismatches) {
        auto warnings = nlohmann::json{{"fnv_mismatches", mismatches}, {"ranges", ranges}}.dump();
        LB_TRY(provider->write((dir / "UNVERIFIED.json").generic_string(),
                               {reinterpret_cast<const uint8_t*>(warnings.data()), warnings.size()}));
      }
      LB_TRY(provider->write((dir / "RTDMP.TXT").generic_string(),
                             {reinterpret_cast<const uint8_t*>(text.data()), text.size()}));
    } else {
      out.close();
      if (!out) return err("Could not finish saving the snapshot.");
      auto check = sha256_file(dir / "rtdump.partial");
      if (!check || *check != hash) return err("The saved image failed verification.");
      nlohmann::json j = {{"image", "rtdump.bin"}, {"chunks", ranges.size()},      {"bytes", bytes},
                          {"sha256", hash},        {"fnv_mismatches", mismatches}, {"ranges", std::move(ranges)}};
      if (!camera.is_null()) j["camera"] = camera;
      std::ofstream map(dir / "rtdump_ranges.json");
      map << j.dump(2) << '\n';
      map.close();
      if (!map) return err("Could not save the range map.");
      std::error_code ec;
      fs::rename(dir / "rtdump.partial", dir / "rtdump.bin", ec);
      if (ec) return err("Could not finalize the verified dump.");
    }
    committed = true;
    return DumpReport{dir, bytes, hash, mismatches, summary};
  }
};

bool literal(std::istream& s, const char* expected) {
  s >> std::ws;
  while (*expected)
    if (s.get() != *expected++) return false;
  return true;
}
bool parse_block(std::istream& s, Block& b, unsigned index) {
  if (!literal(s, "file=") || !(s >> b.file) || !literal(s, "start=0x") || !(s >> std::hex >> b.start) ||
      !literal(s, "len=0x") || !(s >> b.len) || !literal(s, "range=") || !(s >> b.range) || !literal(s, "fnv=0x") ||
      !(s >> b.hash))
    return false;
  if (b.file.starts_with("A:\\DATA\\") || b.file.starts_with("a:\\DATA\\"))
    b.file.erase(0, 8);
  else if (b.file.starts_with("A:\\") || b.file.starts_with("a:\\"))
    b.file.erase(0, 3);
  else if (b.file.starts_with("\\DATA\\"))
    b.file.erase(0, 6);
  else if (b.file.starts_with("\\"))
    b.file.erase(0, 1);
  if (!b.file.starts_with("RTDMP") || !b.file.ends_with(".BIN") || b.file.size() < 10 || b.file.size() > 15 ||
      b.file.find_first_not_of("0123456789", 5) != b.file.size() - 4)
    return false;
  unsigned id = 0;
  if (s >> std::ws && !s.eof()) {
    if (!literal(s, "offset=0x") || !(s >> b.offset) || !literal(s, "chunk=") || !(s >> std::dec >> id) ||
        id != index || !(s >> std::ws).eof())
      return false;
  }
  return b.valid();
}
}  // namespace

Result<DumpReport> import_rt_dump(const fs::path& source, const fs::path& dest, const DumpProgress& cb, bool recover, bool inspect_profiles) {
  if (source.empty()) return err("Choose a card or an archive folder.");
  fs::path dir = source;
  auto exists = [](const fs::path& path) {
    if (auto* provider = card_backend(path)) return provider->stat(path.generic_string()).exists;
    std::error_code ec;
    return fs::exists(path, ec);
  };
  if (!exists(dir / "RTDMP.TXT") && !exists(dir / "rtdump_ranges.json")) dir /= "DATA";
  bool json_map = exists(dir / "rtdump_ranges.json");
  auto path = dir / (json_map ? "rtdump_ranges.json" : "RTDMP.TXT");
  std::error_code ec;
  if (!card_backend(dir) && fs::is_symlink(path, ec)) return err("The dump manifest is a symbolic link.");
  auto manifest = RawFileReader::open(path);
  if (!manifest || !(*manifest)->size() || (*manifest)->size() > 8U << 20)
    return err("Choose a folder containing RTDMP.TXT or rtdump_ranges.json, or its card root.");
  std::string text((*manifest)->size(), '\0');
  if (!(*manifest)->read_at(0, text.data(), text.size())) return err("Cannot read the dump manifest.");
  std::string expected_sha;
  std::istringstream lines(text);
  std::string line;
  uint64_t total = 0;
  std::vector<Block> blocks;
  std::map<std::string, uint64_t> file_ends, range_ends;
  bool complete = false;
  if (json_map) {
    // Desktop archives always contain a single flat file. Never follow
    // arbitrary filenames or paths supplied by a range map.
    auto j = nlohmann::json::parse(text, nullptr, false);
    if (!j.is_object() || j["image"] != "rtdump.bin" || !j["ranges"].is_array() || j["ranges"].size() > 65536 ||
        !j["sha256"].is_string())
      return err("Invalid Studio archive map.");
    expected_sha = j["sha256"].get<std::string>();
    if (expected_sha.size() != 64 || expected_sha.find_first_not_of("0123456789abcdef") != std::string::npos)
      return err("Invalid archive SHA-256.");
    for (auto& row : j["ranges"]) {
      if (!row.is_object() || row["index"] != blocks.size() || row["chunk"] != blocks.size() ||
          row["file"] != "rtdump.bin" || row["offset"] != total || !row["range"].is_string() ||
          !row["start"].is_number_unsigned() || !row["len"].is_number_unsigned() || !row["fnv_expected"].is_string())
        return err("Invalid archive block.");
      Block b;
      b.file = "rtdump.bin";
      b.range = row["range"].get<std::string>();
      b.start = row["start"].get<uint64_t>();
      b.len = row["len"].get<uint64_t>();
      b.offset = total;
      std::istringstream h(row["fnv_expected"].get<std::string>());
      if (!literal(h, "0x") || !(h >> std::hex >> b.hash) || !(h >> std::ws).eof() || !b.valid() ||
          total + b.len > kMaxSize || (range_ends.contains(b.range) && range_ends[b.range] != b.start))
        return err("Invalid archive range.");
      range_ends[b.range] = b.start + b.len;
      blocks.push_back(b);
      total += b.len;
    }
    complete = total && j["bytes"] == total && j["chunks"] == blocks.size();
  } else
    while (std::getline(lines, line)) {
      if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
      if (complete || line.size() > 512) return err("Unexpected data in the dump manifest.");
      std::istringstream s(line);
      if (line.starts_with("summary ")) {
        uint64_t bytes = 0;
        unsigned files = 0, chunks = 0, errors = 0;
        complete = literal(s, "summary files=") && (s >> files) && files == file_ends.size() && literal(s, "chunks=") &&
                   (s >> chunks) && chunks == blocks.size() && literal(s, "bytes=") && (s >> bytes) && bytes == total &&
                   total && literal(s, "errors=") && (s >> errors) && errors == 0 && (s >> std::ws).eof();
        if (!complete) return err("The dump summary is incomplete or reports errors.");
      } else {
        Block b;
        if (!parse_block(s, b, blocks.size()) || blocks.size() >= 65536 || total + b.len > kMaxSize)
          return err("Invalid dump entry " + std::to_string(blocks.size() + 1) + ".");
        auto previous = range_ends.find(b.range);
        if (previous != range_ends.end() && previous->second != b.start)
          return err("Discontinuous dump range " + b.range + ".");
        range_ends[b.range] = b.start + b.len;
        if (b.offset < file_ends[b.file]) return err("Overlapping segment entries in " + b.file);
        file_ends[b.file] = b.offset + b.len;
        total += b.len;
        blocks.push_back(b);
      }
    }
  if (!complete) return err("This dump did not finish. Its summary is missing.");
  // Older archives keep the original card manifest alongside the
  // assembled image. Only accept that layout if every segment is absent.
  bool flat = json_map ||
              (exists(dir / "rtdump.bin") && std::none_of(file_ends.begin(), file_ends.end(), [&](const auto& entry) {
                 return exists(dir / entry.first);
               }));
  if (flat) {
    uint64_t offset = 0;
    for (auto& b : blocks) {
      b.file = "rtdump.bin";
      b.offset = offset;
      offset += b.len;
    }
  }
  Output output;
  LB_TRY(output.open(dest, total, inspect_profiles));
  std::unique_ptr<RawFileReader> segment;
  std::string name;
  std::vector<uint8_t> data;
  uint64_t done = 0;
  for (const auto& b : blocks) {
    if (!running(cb, "Verifying " + b.range, done, total)) return err("Import cancelled.");
    if (b.file != name) {
      name = b.file;
      std::error_code ec;
      if (!card_backend(dir) && fs::is_symlink(dir / name, ec)) return err("A dump segment is a symbolic link.");
      auto file = RawFileReader::open(dir / name);
      if (!file) return err("Missing dump segment " + name);
      segment = std::move(*file);
      if (flat && segment->size() != total) return err("The archived image has the wrong length.");
    }
    data.resize(b.len);
    if (b.offset + b.len > segment->size() || !segment->read_at(b.offset, data.data(), data.size()))
      return err("Short read from " + name);
    LB_TRY(output.add(b, data, recover));
    done += b.len;
  }
  return output.finish(total, expected_sha);
}

Result<DumpReport> capture_rt_dump(Camera& cam, const fs::path& dest, const DumpProgress& cb) {
  LB_TRY(cam.require_os_layout());
  Link& link = cam.link();
  if (link.is_mock()) return err("Connect a camera to capture a snapshot.");
  // The target advertises its own plan. Do not select ranges using a
  // model name, a desktop address list or a user-supplied profile.
  LB_READ(magic, link.read32(cam.pages().status));
  if (magic != STATUS_RUNNING) return err("Start Lightbulb OS and leave the camera on Home.");
  LB_READ(version, link.read32(cam.pages().status + 152));
  if (version != kVersion) return err("This Lightbulb build does not provide diagnostic snapshots.");
  LB_READ(total, link.read32(cam.pages().status + 156));
  if (!total || total > kMaxLiveSize) return err("Unsupported snapshot size.");
  LB_READ(module, link.read32(cam.pages().status + 12));
  LB_READ(active, link.read32(cam.pages().status + 120));
  LB_READ(seq, link.read32(cam.pages().cmd + 4));
  LB_READ(ack, link.read32(cam.pages().cmd + 8));
  if (active || seq != ack || module != UINT32_MAX) return err("Return to Home and wait for current work to finish.");
  const auto epoch = link.epoch();
  if (!running(cb, "Checking Lightbulb OS", 0, total)) return err("Cancelled.");
  if (dest.empty()) {
    LB_READ(reply, cam.rig_command(kExport, 0, 0, [&](uint32_t done) {
      return running(cb, "Writing to the camera card", done, total);
    }));
    if (reply.rc) return err(reply.body.empty() ? "Camera card export failed." : reply.body);
    if (reply.body.find("stopped=1") != std::string::npos)
      return err("Export cancelled. Move the partial RTDMP files and DUMP.STATE off the card before retrying.");
    LB_READ(done, link.read32(cam.pages().status + 128));
    LB_READ(errors, link.read32(cam.pages().status + 144));
    if (link.epoch() != epoch || done != total || errors || reply.body.find("stopped=0") == std::string::npos)
      return err("The camera stopped before finishing the dump. Keep the card files for inspection.");
    return DumpReport{"DATA", total, {}, 0, {}};
  }
  Output output;
  LB_TRY(output.open(dest, total));
  uint64_t done = 0;
  size_t request = 1024;
  for (uint32_t index = 0; done < total; ++index) {
    if (index >= 65536 || link.epoch() != epoch || link.gone()) return err("The camera connection changed.");
    if (!running(cb, "Transferring snapshot", done, total)) return err("Transfer cancelled.");
    LB_READ(reply, cam.rig_command(kExport, 1, index));
    if (reply.rc) return err(reply.body.empty() ? "Camera could not prepare a snapshot block." : reply.body);
    std::istringstream meta(reply.body);
    Block b;
    if (!literal(meta, "LBD1 ") ||
        !(meta >> b.range >> std::hex >> b.start >> std::dec >> b.len >> std::hex >> b.hash) || !b.valid() ||
        b.len > kBlock || done + b.len > total || b.len % 4 || !(meta >> std::ws).eof())
      return err("Invalid snapshot block header.");
    std::vector<uint8_t> data;
    data.reserve(b.len);
    for (unsigned attempt = 0; attempt < 2; ++attempt) {
      data.clear();
      while (data.size() < b.len) {
        if (!running(cb, "Transferring snapshot", done + data.size(), total)) return err("Transfer cancelled.");
        size_t want = std::min<size_t>(request, b.len - data.size());
        auto part = link.read_bytes(kWindow + data.size(), want);
        if (link.gone() || link.epoch() != epoch) return err("Camera disconnected. Transfer stopped.");
        if (!part || part->size() != want) {
          if (request <= 64) return err(part ? "Short USB read." : part.error());
          request /= 2;
          continue;
        }
        data.insert(data.end(), part->begin(), part->end());
      }
      if (fnv(data) == b.hash) break;
      request = std::max<size_t>(64, request / 2);
    }
    LB_TRY(output.add(b, data));
    done += b.len;
  }
  return output.finish(total);
}
}  // namespace lb
