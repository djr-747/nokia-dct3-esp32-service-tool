#include "core.hpp"
#include "../firmware/handset/nor_status.h"
#include <algorithm>
#include <sstream>

namespace dct3 {
namespace {
Job makeJob(Op op, uint32_t a, View before, View after) {
  require(before.size() == after.size(), "Bad operation length");
  return Job{
      op,          a,          uint32_t(before.size()),
      crc(before), crc(after),
      op == Op::Erase || op == Op::EraseBlind ? Bytes{} : Bytes(after.begin(), after.end())};
}
bool same(View a, View b) { return std::equal(a.begin(), a.end(), b.begin(), b.end()); }
bool allFF(View a) {
  return std::all_of(a.begin(), a.end(), [](uint8_t b) { return b == 0xff; });
}
bool needsErase(View old, View desired) {
  for (size_t i = 0; i < old.size(); i++)
    if ((old[i] & desired[i]) != desired[i]) return true;
  return false;
}
// The erase map sets sector boundaries. Scheduling is independent of A21.
void scheduleSectors(Plan& plan, uint32_t settings, WriteOrder order) {
  // Both planners walk CPU byte addresses from Base to the end. Keep that
  // order on the parked emulator, including across a direct A21 wrap.
  if (order == WriteOrder::Ascending) return;
  // A physical handset must remain recoverable. Work down through
  // program and then settings. For an NSM-3 journal move this installs the
  // upper copy before retiring the lower one. Leave the vectors until last.
  auto group = [settings](uint32_t address) {
    if (address == Base) return 2;
    return settings && address >= settings ? 1 : 0;
  };
  std::sort(plan.sectors.begin(), plan.sectors.end(), [group](const Sector& a, const Sector& b) {
    const auto x = group(a.start), y = group(b.start);
    return x != y ? x < y : a.start > b.start;
  });
}
// The validated NSM-3 record is not a generic EEPROM format. Only compare
// existing records. There is no editor or identity generator in this tool.
struct Identity {
  uint32_t address;
  View record;
};
Identity nsmRecord(View image) {
  constexpr uint8_t marker[] = {0xf0, 0xf0, 0xff, 0xf8, 0, 1, 'E', 'E', 'P', 'R', 'O', 'M'};
  require(image.size() == 2 * MiB, "Expected a 2 MiB NSM-3 backup");
  auto s = image.subspan(0x1d0000);
  auto it = std::search(s.begin(), s.end(), std::begin(marker), std::end(marker));
  require(it != s.end() &&
              std::search(it + 1, s.end(), std::begin(marker), std::end(marker)) == s.end(),
          "No unique active NSM-3 settings frame");
  uint32_t pos = uint32_t(it - s.begin());
  require(pos % Main == 0, "Unrecognised settings frame address");
  auto r = s.subspan(pos + 0x26, 0x140);
  uint32_t sum = 0;
  for (auto b : r.first(0x11c)) sum += b;
  require(sum == be(r, 0x11c) && r[19] == 0xff, "Invalid settings record checksum or format");
  for (auto b : r.subspan(12, 7)) require((b >> 4) < 10 && (b & 15) < 10, "Invalid BCD record");
  for (auto b : r.subspan(0x128, 9))
    require((b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9'), "Invalid production record");
  return {0x3d0000 + pos, r};
}
}  // namespace
bool changesSettings(const Model& m, View current, View target) {
  checkSize(m, current);
  checkSize(m, target);
  return m.settings && !same(current.subspan(m.settings - Base), target.subspan(m.settings - Base));
}
void protectSettings(const Model& m, View current, View target, Scope scope) {
  checkSize(m, current);
  checkSize(m, target);
  if (!m.settings || same(current.subspan(m.settings - Base), target.subspan(m.settings - Base)))
    return;
  require(scope == Scope::Full && m.board.layout == Layout::Journal,
          "Settings differ. Use Program to preserve this handset's EEPROM.");
  auto a = nsmRecord(current), b = nsmRecord(target);
  require(a.address == 0x3d0000 && b.address == 0x3e0000 &&
              same(a.record.first(0x120), b.record.first(0x120)) &&
              same(a.record.subspan(0x128, 10), b.record.subspan(0x128, 10)) &&
              same(current.last(Main), target.last(Main)),
          "Original NSM-3 journal or device record does not match");
}
Bytes Job::encode() const {
  require(op == Op::Erase || op == Op::EraseBlind || op == Op::Program || op == Op::Verify,
          "Bad job type");
  if (op == Op::Erase || op == Op::EraseBlind)
    require(length >= Page && length <= 4 * MiB && length % Page == 0 && address >= Base &&
                address < Base + 4 * MiB && length <= Base + 4 * MiB - address && payload.empty() &&
                after == crc(Bytes(length, 255)),
            "Malformed erase");
  else
    require(
        length == Page && address % Page == 0 && payload.size() == Page && crc(payload) == after,
        "Malformed page");
  Bytes b = {'C', '3', 'J', '1'};
  for (auto n : {uint32_t(op), address, length, before, after, uint32_t(payload.size())})
    add32(b, n);
  Bytes covered = b;
  append(covered, payload);
  add32(b, crc(covered));
  append(b, payload);
  return b;
}
Bytes Batch::encode() const {
  require(!jobs.empty() && jobs.size() <= 6, "Batch needs 1..6 jobs");
  Bytes b = {'C', '3', 'B', '1'};
  add32(b, uint32_t(jobs.size()));
  add32(b, uint32_t(jobs.size()) * 4128);
  Bytes body;
  for (size_t i = 0; i < jobs.size(); ++i) {
    auto& j = jobs[i];
    require(!i || ((j.op != Op::Erase && j.op != Op::EraseBlind) &&
                   j.address >= jobs[i - 1].address),
            "Erase must come first and addresses must increase");
    auto slot = j.encode();
    slot.resize(4128);
    append(body, slot);
  }
  Bytes covered = b;
  append(covered, body);
  add32(b, crc(covered));
  append(b, body);
  return b;
}
void Batch::validate(View reply) const {
  require(reply.size() == 24 && be(reply) == 0x43335231 && crc(reply.first(20)) == be(reply, 20),
          "Invalid C3R1 or reply checksum");
  require(be(reply, 4) == be(encode(), 12), "Reply belongs to another request");
  const auto status = be(reply, 12);
  if (status != NOR_OK) {
    std::string cause;
    switch (status) {
      case NOR_BAD_JOB: cause = "loader rejected the packet"; break;
      case NOR_WRONG_DEVICE: cause = "chip ID or CFI geometry changed"; break;
      case NOR_BAD_MAP: cause = "address mux did not switch to NOR"; break;
      case NOR_STALE: cause = "contents differ from the expected starting data"; break;
      case NOR_REQUIRES_ERASE: cause = "word requires erase before programming"; break;
      case NOR_PROTECTED: cause = "block protected"; break;
      case NOR_TIMEOUT: cause = "loader timed out waiting for the supply or NOR"; break;
      case NOR_VERIFY_ERROR: cause = "loader readback mismatch"; break;
      case NOR_LOCK_FAILURE: cause = "could not restore the block lock"; break;
      default:
        if ((status & ~0xffu) != NOR_SR_ERROR)
          cause = "unknown loader result";
        else if (status & 0x08)
          cause = "low programming voltage, VPP latch/input/direction " + hex(be(reply, 16), 6);
        else if (status & 0x02)
          cause = "block protected";
        else if (status & 0x44)
          cause = "NOR operation suspended";
        else
          cause = "NOR erase or program error";
    }
    // A valid reply with a matching request checksum is a device result.
    // Only a lost or damaged reply is eligible for transport recovery.
    throw FlashRefusal("Handset status 0x" + hex(status, 3) + " at 0x" + hex(be(reply, 8)) +
                       " (" + cause + ")");
  }
  require(be(reply, 8) == jobs.back().address && be(reply, 16) == jobs.back().after,
          "Incomplete batch or readback CRC mismatch");
}
Plan plan(const Chip& chip, View current, View target, uint32_t settings, uint32_t refresh,
          FlashMap map, WriteOrder order) {
  require(chip.stationWritable(),
          "This chip has no approved erase geometry");
  require(current.size() == chip.size() && target.size() == chip.size(),
          "Image size differs from chip");
  Plan result;
  Bytes blank(chip.size(), 0xff);
  if (refresh) {
    require(refresh >= Base + Main && refresh % Main == 0 && refresh < chip.end() &&
                chip.sectorSize(refresh, map) == Main && settings && settings <= chip.end() &&
                refresh + Main <= settings,
            "Exercise requires a complete, non-boot program sector below known settings");
    identical(current, target);
    require(!same(current.subspan(refresh - Base, Main), View(blank).first(Main)),
            "Exercise sector is already blank");
  }
  for (uint32_t a = Base; a < chip.end(); a += chip.sectorSize(a, map)) {
    auto n = chip.sectorSize(a, map);
    View before = current.subspan(a - Base, n), after = target.subspan(a - Base, n);
    if (a != refresh && same(before, after)) continue;
    for (unsigned i = 0; i < n; ++i) result.changes += before[i] != after[i];
    Sector sec{a, n, a == refresh || needsErase(before, after), {}};
    auto push = [&](Job job) {
      if (sec.batches.empty() || sec.batches.back().jobs.size() == 6) sec.batches.emplace_back();
      sec.batches.back().jobs.push_back(std::move(job));
    };
    if (sec.erase) {
      View erased = View(blank).first(n);
      push(makeJob(Op::Erase, a, before, erased));
      before = erased;
      ++result.eraseCount;
    }
    for (uint32_t offset = 0; offset < n; offset += Page) {
      auto old = before.subspan(offset, Page), next = after.subspan(offset, Page);
      if (same(old, next)) continue;
      push(makeJob(Op::Program, a + offset, old, next));
      ++result.programCount;
    }
    result.sectors.push_back(std::move(sec));
  }
  scheduleSectors(result, settings, order);
  return result;
}
bool scopeTouchesSettings(const Model& m, Scope scope, uint32_t start, uint32_t end) {
  if (!m.settings) return false;
  if (scope == Scope::Full || scope == Scope::Eeprom) return true;
  if (programScope(scope) && !start && !end) return false;
  require(start >= Base && start < end && end <= m.end(), "Invalid flash range");
  return end > m.settings && start < m.end();
}
Plan fastPlan(const Model& m, const Chip& chip, View target, Scope scope, uint32_t start,
              uint32_t end, bool fullSectorData, bool emulated) {
  const auto map = m.flashMap(emulated);
  require(chip.stationWritable(),
          "This chip has no approved erase geometry");
  checkSize(m, target);
  require(chip.size() == m.size() && chip.end() == m.end(),
          "Image size differs from chip");
  uint32_t lo = Base, hi = chip.end();
  switch (scope) {
    case Scope::Full:
      break;
    case Scope::Program:
    case Scope::Mcu:
    case Scope::Ppm: {
      // An explicit range is already resolved against the installed image
      // during review. A custom program can have no marker at all.
      auto area = start || end ? ProgramRange{start, end} : programRange(m, {scope}, target);
      lo = area.start;
      hi = area.end;
      break;
    }
    case Scope::Eeprom:
      require(m.settings && m.end() > m.settings,
              "This model has no in-flash EEPROM partition");
      lo = m.settings;
      hi = m.end();
      break;
    case Scope::Range:
    case Scope::Erase:
      lo = start;
      hi = end;
      break;
  }
  require(lo >= Base && lo < hi && hi <= chip.end(), "Invalid fast write range");
  Plan result;
  const Bytes erasedPage(Page, 0xff);
  const uint32_t erasedPageCrc = crc(erasedPage);
  for (uint32_t a = Base; a < chip.end();) {
    const uint32_t n = chip.sectorSize(a, map), secEnd = a + n;
    if (secEnd <= lo || a >= hi) {
      a = secEnd;
      continue;
    }
    const bool fullSector = a >= lo && secEnd <= hi;
    require(fullSectorData || fullSector,
            "Fast partial sector needs a Base image or full-sector range");
    Bytes blank(n, 0xff);
    Sector sec{a, n, true, {}};
    auto push = [&](Job job) {
      if (sec.batches.empty() || sec.batches.back().jobs.size() == 6) sec.batches.emplace_back();
      sec.batches.back().jobs.push_back(std::move(job));
    };
    push(Job{Op::EraseBlind, a, n, crc(blank), crc(blank), {}});
    ++result.eraseCount;
    for (uint32_t off = 0; off < n; off += Page) {
      View page = target.subspan(a - Base + off, Page);
      if (allFF(page)) continue;
      push(Job{Op::Program, a + off, Page, erasedPageCrc, crc(page),
               Bytes(page.begin(), page.end())});
      ++result.programCount;
      for (auto b : page)
        if (b != 0xff) ++result.changes;
    }
    result.sectors.push_back(std::move(sec));
    a = secEnd;
  }
  scheduleSectors(result, m.settings, writeOrder(emulated));
  return result;
}
bool Plan::coversFlash(const Model& model) const {
  // Both planners visit each physical erase sector at most once.
  size_t covered = 0;
  for (const auto& sector : sectors) covered += sector.size;
  return covered == model.size();
}
std::string Plan::summary() const {
  std::ostringstream s;
  s << quantity(changes, "changed byte") << ", " << quantity(sectors.size(), "sector") << ", "
    << quantity(eraseCount, "erase") << ", " << quantity(programCount, "program page");
  for (const auto& sector : sectors)
    s << "\n"
      << range(sector.start, sector.start + sector.size) << "  "
      << (sector.erase ? "erase + rebuild" : "program only") << "  "
      << quantity(sector.batches.size(), "batch", "es");
  return s.str();
}
void executeOffline(Bytes& image, const Chip& chip, const Batch& batch, FlashMap map) {
  require(image.size() == chip.size(), "Offline image capacity mismatch");
  (void)batch.encode();
  for (const auto& j : batch.jobs) {
    require(j.address >= Base && j.address < chip.end() && j.length <= chip.end() - j.address &&
                chip.sectorStart(j.address, map) ==
                    chip.sectorStart(batch.jobs.front().address, map),
            "Invalid flash range");
    const uint32_t offs = j.address - Base;
    View part = View(image).subspan(offs, j.length);
    if (j.op == Op::Erase || j.op == Op::EraseBlind) {
      require(j.address == chip.sectorStart(j.address, map) &&
                  j.length == chip.sectorSize(j.address, map),
              "Wrong erase geometry");
      if (j.op == Op::Erase) require(crc(part) == j.before, "Unexpected source at 0x" + hex(j.address));
      std::fill_n(image.begin() + offs, j.length, 255);
    } else if (j.op == Op::Program) {
      require(crc(part) == j.before, "Unexpected source at 0x" + hex(j.address));
      require(!needsErase(part, j.payload), "Programming requires erase");
      for (unsigned i = 0; i < j.length; i++) image[offs + i] &= j.payload[i];
    }
    require(crc(part) == j.after &&
                (j.op == Op::Erase || j.op == Op::EraseBlind || same(part, j.payload)),
            "Offline verification failed");
  }
}
Batch probeBatch(View image, uint32_t start, unsigned pages) {
  require(start >= Base && start % Page == 0 && pages > 0 && pages <= 6 &&
              start - Base <= image.size() && pages * Page <= image.size() - (start - Base),
          "Bad VERIFY range");
  Batch b;
  for (uint32_t i = 0; i < pages; ++i) {
    auto a = start + i * Page;
    auto bytes = image.subspan(a - Base, Page);
    b.jobs.push_back(makeJob(Op::Verify, a, bytes, bytes));
  }
  return b;
}
// A one-use packet chain lets the bridge pin a reviewed plan in volatile
// memory. A dropped or reordered packet cannot become the next valid one.
std::vector<Digest> chain(const std::vector<Batch>& batches) {
  std::vector<Digest> result(batches.size() + 1);
  for (size_t i = batches.size(); i > 0; --i) {
    auto bytes = batches[i - 1].encode();
    append(bytes, result[i]);
    result[i - 1] = sha(bytes);
  }
  return result;
}
}  // namespace dct3
