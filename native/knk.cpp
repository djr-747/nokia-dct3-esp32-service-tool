#include "knk.hpp"

namespace dct3 {
namespace {
uint32_t le32(View data, size_t pos) {
  return uint32_t(data[pos]) | (uint32_t(data[pos + 1]) << 8) |
         (uint32_t(data[pos + 2]) << 16) | (uint32_t(data[pos + 3]) << 24);
}
void putLe32(Bytes& out, uint32_t value) {
  for (unsigned i = 0; i < 4; ++i) out.push_back(uint8_t(value >> (i * 8)));
}
uint8_t headerChecksum(View header) {
  uint8_t sum = 0;
  for (size_t i = 0; i < 12; ++i) sum = uint8_t(sum + header[i]);
  return uint8_t(0xFF - sum);
}
}  // namespace

bool hasKnkHeader(View data) {
  return data.size() >= KnkHeaderSize && le32(data, 0) == KnkHeaderId;
}

std::string knkKindName(KnkKind kind) {
  return kind == KnkKind::Full ? "full" : "partial";
}

KnkFile parseKnk(View data) {
  require(data.size() >= KnkHeaderSize, "KNK file is shorter than its 16-byte header");
  require(le32(data, 0) == KnkHeaderId, "Not a KNK container (missing KNOK header)");
  const auto stored = le32(data, 12);
  require(uint8_t(stored) == headerChecksum(data.first(12)), "KNK header checksum mismatch");
  const auto rawKind = le32(data, 8);
  require(rawKind == uint32_t(KnkKind::Partial) || rawKind == uint32_t(KnkKind::Full),
          "Unknown KNK file type " + std::to_string(rawKind));
  KnkFile out;
  out.start = le32(data, 4);
  out.kind = KnkKind(rawKind);
  out.data.assign(data.begin() + ptrdiff_t(KnkHeaderSize), data.end());
  return out;
}

Bytes makeKnk(uint32_t start, KnkKind kind, View data) {
  require(kind == KnkKind::Partial || kind == KnkKind::Full, "Unknown KNK file type");
  Bytes header;
  header.reserve(KnkHeaderSize);
  putLe32(header, KnkHeaderId);
  putLe32(header, start);
  putLe32(header, uint32_t(kind));
  header.push_back(headerChecksum(header));
  header.push_back(0);
  header.push_back(0);
  header.push_back(0);
  append(header, data);
  return header;
}

void knkCommand(const Options& options, const Observer& obs) {
  const auto& action = options.knkAction;
  require(options.files.size() == 1, "Supply one file for knk " + action);
  const auto input = readFile(options.files.front());
  if (action == "info" || action == "import") {
    const auto knk = parseKnk(input);
    obs.say("KNK " + knkKindName(knk.kind) + "  start " + hex(knk.start) + "  payload " +
            std::to_string(knk.data.size()) + " bytes  SHA-256 " + hash(knk.data));
    if (action == "info") return;
    require(!options.output.empty(), "Specify a new -o path for knk import");
    saveNew(options.output, knk.data);
    identical(knk.data, readFile(options.output));
    obs.say("Saved " + pathText(options.output) + "\nSHA-256 " + hash(knk.data));
    return;
  }
  require(action == "export", "Choose knk info, import or export");
  require(!options.output.empty(), "Specify a new -o path for knk export");
  require(!input.empty(), "KNK export needs a nonempty flat image");
  const uint32_t start = options.target.start ? options.target.start : Base;
  require(start >= Base && start < Base + 4 * MiB,
          "KNK start address must be in 200000..5FFFFF");
  const auto kind = options.knkFull ? KnkKind::Full : KnkKind::Partial;
  if (kind == KnkKind::Full)
    require(start == Base, "A KNK full image must start at 200000");
  require(input.size() <= size_t(Base + 4 * MiB - start), "Image exceeds the DCT3 4 MiB range");
  const auto output = makeKnk(start, kind, input);
  saveNew(options.output, output);
  identical(output, readFile(options.output));
  obs.say("KNK export  " + knkKindName(kind) + "  start " + hex(start) + "  payload " +
          std::to_string(input.size()) + " bytes");
  obs.say("Saved " + pathText(options.output) + "\nSHA-256 " + hash(output));
}
}  // namespace dct3
