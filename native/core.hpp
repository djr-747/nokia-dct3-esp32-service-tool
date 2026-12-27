#pragma once
#include "flash_window.h"
#include <array>
#include <atomic>
#include <filesystem>
#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace dct3 {
namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;
using View = std::span<const uint8_t>;
using Digest = std::array<uint8_t, 32>;
struct Error : std::runtime_error {
  using std::runtime_error::runtime_error;
};
void require(bool ok, const std::string& message);
std::string hex(uint32_t x, unsigned width = 6);
std::string quantity(size_t count, std::string_view unit, std::string_view suffix = "s");
std::string encode(View data);
Bytes decode(std::string_view text);
std::string lower(std::string text);
uint32_t number(std::string_view text, int radix = 10);
uint32_t be(View data, size_t pos = 0, unsigned width = 4);
void add32(Bytes& b, uint32_t n);
void append(Bytes& b, View d);
uint32_t crc(View data);
Digest sha(View data);
inline std::string hash(View data) { return encode(sha(data)); }
Bytes readFile(const fs::path& path, size_t size = 0);
void saveNew(const fs::path& path, View data);
void saveText(const fs::path& path, const std::string& data);
std::string pathText(const fs::path& path);
fs::path fromText(const std::string& text);
const Model& modelOf(std::string_view key);
std::string profileKey(const Model& model);
const Model& flashProfile(std::string_view key);
const Model& configuredWindow(const Model& board, unsigned mib, FlashMap map);
const Chip& chipOf(std::string_view key);
const Chip& exampleChip(const Model& m);
std::string profileStatus(const Model& m);
std::string panelName(Panel type);
bool displayTested(const Model& m);
bool norTested(const Model& m, const Chip& c);
std::string norBenchModels(const Chip& c);
void checkSize(const Model& m, View image);
void checkBanks(View image);
std::string range(uint32_t a, uint32_t end);

struct Span {
  uint32_t start;
  Bytes data;
  uint32_t end() const { return start + uint32_t(data.size()); }
};
struct Tag {
  uint32_t address = 0;
  bool ppm = false;
  std::string product, version, pack;
};
struct Inspection {
  bool packed = false;
  unsigned records = 0;
  std::vector<Span> spans;
  std::vector<Tag> tags;
  std::vector<const Model*> matches;
  std::string summary() const;
};
std::vector<Tag> markers(View data, uint32_t address = Base);
std::vector<Span> unpack(View bytes);
Inspection inspect(View data, bool forceRaw = false);
// A DCT3 release can contain many mutually exclusive language packs.
// Pair by checked content. File names and extensions are not authoritative.
struct FiascoPackage {
  std::string product, version, pack;
  uint32_t ppm = 0;
  std::vector<fs::path> files;
  bool embedded = false;
  std::string summary() const;
};
struct FiascoFolder {
  std::vector<FiascoPackage> packages;
  std::vector<std::string> warnings;
  unsigned components = 0;
  FiascoPackage select(std::string_view pack) const;
};
FiascoFolder readFiascoFolder(const fs::path& dir, const Model* model = nullptr,
                              const std::function<void()>& checkpoint = {});
struct FiascoComponent {
  std::string kind;  // "mcu", "ppm" or "eeprom"
  std::string product, version, pack, source, settingsType;
  std::string role() const;
  uint32_t address = 0;
  Bytes data;        // raw checked 0B records for this component
  std::string label() const;
};
std::vector<FiascoComponent> inspectFiascoFile(const Model* model, std::string_view name, View data);
struct FiascoInventory {
  std::vector<FiascoComponent> components;
  std::vector<std::string> warnings;
};
// Identify actual MCU/PPM/EEPROM components by version and PPM pack id from
// stored recipe blobs without touching the filesystem.
FiascoInventory scanFiascoComponents(
    const Model* model, const std::vector<std::pair<std::string, Bytes>>& files);
// A combined release repeats an addressed PPM run for each language.
// Extraction validates the entire input, including unselected packs.
std::vector<FiascoPackage> embeddedPacks(View data, const fs::path& path);
Bytes selectEmbedded(View data, std::string_view code);
uint32_t ppmStart(const Model& m, View data);
void checkProduct(const Model& m, View data, bool allowUnknown = false);
std::string firmwareWarning(const Model& hardware, View image);
// Only for in-flash record offsets and stock calibration. The physical
// board remains authoritative for the memory map and all station commands.
const Model& settingsProfile(const Model& hardware, View image);
enum class SettingsReadback { Unmapped, Incomplete, Matched, Different };
std::string settingsLayoutWarning(const Model& hardware, View previous, View desired);
uint32_t overlaySettings(const Model& hardware, Bytes& image, View settings);
Bytes assemble(const Model& m, const std::vector<Bytes>& packs);
std::vector<Span> addressed(const Model& m, const std::vector<Bytes>& packs);
enum class Scope { Program, Mcu, Ppm, Eeprom, Range, Full, Erase };
constexpr bool programScope(Scope scope) {
  return scope == Scope::Program || scope == Scope::Mcu || scope == Scope::Ppm;
}
// Firmware placement is independent of the receiving board and NOR geometry.
// Zero selects the usual MCU origin, detected PPM marker or protected tail.
struct ProgramBounds {
  uint32_t mcu = 0, ppm = 0, end = 0;  // end exclusive
  bool specified() const { return mcu || ppm || end; }
  uint32_t first() const { return mcu ? mcu : Base; }
  uint32_t limit(const Model& m) const { return end ? end : m.preserve(); }
  void validate(const Model& m) const;
};
struct ProgramRange {
  uint32_t start, end;
  uint32_t size() const { return end - start; }
};
struct Target {
  Scope scope = Scope::Program;
  uint32_t start = 0, end = 0;  // end exclusive
  bool custom = false;
  ProgramBounds bounds{};
};
ProgramRange programRange(const Model& m, const Target& target, View installed);
Bytes compose(const Model& m, View current, const std::vector<Bytes>& inputs, const Target& target);
void split(const Model& m, View image, const fs::path& directory, uint32_t ppm = 0,
           ProgramBounds bounds = {});
void identical(View a, View b, uint32_t origin = Base);
void protectSettings(const Model& m, View current, View target, Scope scope);
bool changesSettings(const Model& m, View current, View target);

enum class Op : uint32_t { Erase = 1, Program = 2, Verify = 3, EraseBlind = 4 };
struct Job {
  Op op;
  uint32_t address, length, before, after;
  Bytes payload;
  Bytes encode() const;
};
// A checked negative reply is distinct from losing the reply on the wire.
struct FlashRefusal : Error {
  using Error::Error;
};
struct Batch {
  std::vector<Job> jobs;
  Bytes encode() const;
  void validate(View response) const;
};
struct Sector {
  uint32_t start, size;
  bool erase;
  std::vector<Batch> batches;
};
// The target chooses write order independently of chip address wiring.
enum class WriteOrder { Handset, Ascending };
constexpr WriteOrder writeOrder(bool emulated) {
  return emulated ? WriteOrder::Ascending : WriteOrder::Handset;
}
struct Plan {
  std::vector<Sector> sectors;
  uint32_t eraseCount = 0, programCount = 0, changes = 0;
  std::string summary() const;
  bool coversFlash(const Model& model) const;
};
// The optional bench exercise rebuilds one non-blank main sector from
// identical bytes. Ordinary identical writes always remain a no-op.
Plan plan(const Chip& c, View current, View target, uint32_t settings = 0, uint32_t refresh = 0,
          FlashMap map = FlashMap::Direct, WriteOrder order = WriteOrder::Handset);
// Fast path: no live pre-read. Erases each sector in the selected scope
// blindly, then programs target pages over the known erased baseline.
// fullSectorData means target bytes outside a partial sector are authoritative.
Plan fastPlan(const Model& m, const Chip& chip, View target, Scope scope, uint32_t start = 0,
              uint32_t end = 0, bool fullSectorData = false, bool emulated = false);
bool scopeTouchesSettings(const Model& m, Scope scope, uint32_t start = 0, uint32_t end = 0);
void executeOffline(Bytes& array, const Chip& chip, const Batch& batch,
                    FlashMap map = FlashMap::Direct);
Batch probeBatch(View image, uint32_t start, unsigned pages);
std::vector<Digest> chain(const std::vector<Batch>& batches);
}  // namespace dct3
