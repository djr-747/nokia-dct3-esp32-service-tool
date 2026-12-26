#include "link.hpp"
#include <algorithm>
#include <fstream>
#include <sstream>
#include <string_view>
namespace dct3 {
namespace {
bool equalSector(View a, View b, const Sector& s) {
  auto pos = s.start - Base;
  return std::equal(a.begin() + pos, a.begin() + pos + s.size, b.begin() + pos);
}
std::vector<Sector> remaining(const Pair& pair, View target, View actual, uint32_t refresh) {
  // Replay the approved order. Only a prefix of complete requests may
  // already be on the phone. Any other change, even outside the plan, stops.
  const auto map = pair.model->flashMap(pair.emulated);
  auto result = plan(*pair.chip, pair.data, target, pair.model->settings, refresh, map,
                     writeOrder(pair.emulated));
  auto expected = pair.data;
  bool pending = false;
  std::vector<Sector> todo;
  for (const auto& sec : result.sectors) {
    size_t n = 0;
    if (!pending) {
      while (!equalSector(expected, actual, sec) && n < sec.batches.size()) {
        executeOffline(expected, *pair.chip, sec.batches[n], map);
        ++n;
      }
    }
    if (n < sec.batches.size()) {
      pending = true;
      todo.push_back(sec);
      auto& batches = todo.back().batches;
      batches.erase(batches.begin(), batches.begin() + n);
    }
  }
  try {
    identical(expected, actual);
  } catch (const Error& e) {
    throw Error("Live flash differs from the backup and every known resume point. " +
                std::string(e.what()));
  }
  return todo;
}
}  // namespace
void Session::sendJob(unsigned index, const Batch& b, const Digest& next, uint32_t progress,
                      unsigned shown) {
  prepareStart();
  const bool compressed = request.compressWrite && xferReady;
  if (link.emulated()) {
    emuJob(index, b, progress, compressed);
    return;
  }
  require(!compressed || resident, "Compressed writes require the one-start resident service");
  auto packet = b.encode();
  link.command((resident ? (compressed ? "v3 jobz " : "v3 job ") : "v2 job ") +
               std::to_string(index) + " " +
               std::to_string(packet.size()) + (progress ? " " + hex(progress, 8) : ""));
  auto ready = message();
  append(packet, next);
  require(ready == "SEND " + std::to_string(index) + " " + std::to_string(packet.size()),
          "Unexpected writer greeting");
  link.write(packet);
  if (resident) {
    auto reply = message(29000);
    unsigned elapsed = 0;
    int pos = -1;
    require(std::sscanf(reply.c_str(), "C3 elapsed=%u result=%n", &elapsed, &pos) == 1 && elapsed &&
                elapsed < 26000000 && pos > 0 && reply.size() >= size_t(pos) + 48,
            "Incomplete resident writer reply");
    b.validate(decode(reply.substr(size_t(pos), 48)));
    const size_t trailer = size_t(pos) + 48;
    if (compressed) {
      unsigned wire = 0, raw = 0;
      int used = -1;
      require(std::sscanf(reply.c_str() + trailer, " wire=%u raw=%u%n", &wire, &raw, &used) == 2 &&
                  used > 0 && trailer + size_t(used) == reply.size() && wire > 0 &&
                  raw + 32 == packet.size(),
              "Incomplete compressed writer statistics: " + reply);
      xferWriteRaw += raw;
      xferWriteWire += wire;
    } else {
      require(trailer == reply.size(), "Unexpected resident writer reply trailer");
    }
    kept(1);
    obs.say("Batch " +
            std::to_string(shown == ~0u ? index : shown) + "  " + hex(b.jobs.back().address) +
            "  CRC OK  " +
            std::to_string(elapsed / 1000) + " ms");
    return;
  }
  auto first = message(10000);
  auto reply = message(29000);
  unsigned a = 0, r = 0, s = 0, f = 0;
  int len = -1, pos = -1;
  require(std::sscanf(first.c_str(), "ACCEPTED ack=%u ready=%u%n", &a, &r, &len) == 2 &&
              len == int(first.size()) &&
              std::sscanf(reply.c_str(), "C3 sent=%u finished=%u result=%n", &s, &f, &pos) == 2 &&
              pos > 0 && reply.size() == size_t(pos) + 48 && a > 0 && a < r && r < s && s < f &&
              f < 26000000,
          "Incomplete RAM-writer transaction");
  require(message() == "DONE gpio21=0 rest=0", "Charger or data lines still active");
  b.validate(decode(reply.substr(size_t(pos))));
  obs.say("Batch " + std::to_string(shown == ~0u ? index : shown) + "  " +
          hex(b.jobs.back().address) + "  CRC OK");
}
std::string Session::saveReadback(View desired, std::span<const Sector> written) {
  // A fast raw write may have deferred SETUP until verification. Capture
  // its sequence number and the resulting page grouping in the audit.
  prepareTransfer(NorTransfer::Read);
  beginAudit(true);
  const auto final = capture(Base, request.model->end(), true, "Read back full flash", LCD_VERIFY);
  finish();
  const auto digest = hash(final);
  evidence("END " + digest);
  // Keep a complete capture for diagnosis even when a byte differs.
  saveNew(request.result, final);
  auto audit = request.result;
  audit += ".audit";
  saveText(audit, transcript);
  transcript.clear();
  identical(final, readFile(request.result));
  if (written.empty()) {
    identical(desired, final);
  } else {
    // There is no baseline for the untouched bytes of a scoped fast write.
    // Compare every byte in each erased sector, including blank pages.
    checkSize(*request.model, final);
    for (const auto& sector : written) {
      const auto pos = sector.start - Base;
      identical(desired.subspan(pos, sector.size), View(final).subspan(pos, sector.size),
                sector.start);
    }
  }
  return digest;
}

std::string Session::restore(const Pair& pair, View desired, Scope scope,
                             const std::string& approval, bool preflight, uint32_t refresh,
                             const std::function<void(View, View)>& beforeWrite,
                             ProgramBounds bounds) {
  require(request.model && pair.model && profileKey(*request.model) == profileKey(*pair.model),
          "Choose the model and fitted NOR configuration used for the backups");
  auto& m = *request.model;
  checkSize(m, desired);
  require(!refresh || (!preflight && scope == Scope::Program && !request.overwrite),
          "Cannot combine the bench exercise with other operations");
  require(pair.emulated == link.emulated(), "Emulated and physical backups cannot be interchanged");
  bool settings = changesSettings(m, pair.data, desired);
  require(
      !settings || request.overwrite,
      "WARNING: overwriting EEPROM can destroy the handset identity. Explicit approval required.");
  std::string digest = hash(desired);
  require(preflight || approval == digest,
          "Confirm the exact final SHA-256 from Plan before writing");
  require(preflight || (!request.result.empty() && !fs::exists(request.result)),
          "Choose a new readback file");
  require(!m.vpp() && (link.emulated() || !m.dualBankRisk) && m.config,
          "This profile cannot be programmed by this hardware");
  require(station, "A station firmware build is required. No write attempted.");
  if (preflight) obs.say("Writer preflight. Verify only. No erase or programming.");
  auto& chip = prepareTransfer(NorTransfer::ReadWrite);
  require(chip.id == pair.chip->id, "The connected chip differs from the backup");
  require(!pair.asic || id.asic == pair.asic, "ASIC revision differs from the backup");
  bool original = false;
  // Physical recovery installs the upper copy before retiring the lower.
  // The emulator is parked and has a separate copy of the entire array.
  if (!pair.emulated && settings && m.board.layout == Layout::Journal && scope == Scope::Full) {
    try {
      protectSettings(m, pair.data, desired, scope);
      original = true;
    } catch (const Error&) { /* The operator separately confirmed an EEPROM replacement. */
    }
  }
  // Re-read the whole live flash. An old pair alone does not prove which
  // handset is attached or that its settings have not changed since backup.
  auto before = capture(Base, m.end(), false, "Check live source", LCD_CHECK);
  Bytes target(desired.begin(), desired.end());
  Pair effective = pair;
  if (programScope(scope) && bounds.specified()) {
    // Relocated builds may reserve additional bytes at either end of NOR.
    // Keep those live bytes even when they changed since the two-read Base.
    bounds.validate(m);
    auto preserve = [&](size_t first, size_t last) {
      require(std::equal(target.begin() + first, target.begin() + last, pair.data.begin() + first),
              "The reviewed image changes bytes outside the selected program area");
      std::copy(before.begin() + first, before.begin() + last, target.begin() + first);
      std::copy(before.begin() + first, before.begin() + last, effective.data.begin() + first);
    };
    preserve(0, bounds.first() - Base);
    preserve(bounds.limit(m) - Base, before.size());
    digest = hash(target);
  }
  if (scope == Scope::Full || scope == Scope::Eeprom) {
    // A target identical to the stored Base can still replace newer handset settings.
    settings = changesSettings(m, before, target);
    require(!settings || request.overwrite,
            "Live EEPROM differs from the reviewed target. Back up the phone and review again "
            "before replacing its settings.");
  }
  if (scope == Scope::Full) {
    // A full write replaces the complete target image. Plan against the live
    // read so settings or other sectors that drifted since the backup are
    // included in the rewrite instead of rejecting the operation.
    effective.data.assign(before.begin(), before.end());
  } else if (scope == Scope::Eeprom && m.settings && m.settings > Base) {
    // EEPROM writes preserve the running MCU/PPM program even when it was
    // cross-flashed after the stored Base backup. Compare against the live
    // program and replace only the settings partition from the approved target.
    auto settingsOffset = size_t(m.settings - Base);
    if (!std::equal(before.begin(), before.begin() + settingsOffset, target.begin())) {
      obs.say("Live program differs from Base; preserving the current program for EEPROM write.");
      effective.data.assign(before.begin(), before.end());
      std::copy(before.begin(), before.begin() + settingsOffset, target.begin());
      digest = hash(target);
    }
  }
  // Program/MCU/PPM writes preserve the handset settings. Live settings may
  // legitimately drift between Backup and Write (clock, counters, user
  // settings), so keep the live partition in the expected target instead of
  // rejecting the write or overwriting it with the older backup copy.
  if (scope != Scope::Full && scope != Scope::Eeprom && !settings &&
      m.settings && m.settings > Base) {
    auto settingsOffset = size_t(m.settings - Base);
    if (!std::equal(target.begin() + settingsOffset, target.end(),
                    before.begin() + settingsOffset)) {
      obs.say("Live EEPROM changed since backup; preserving the current handset settings.");
      std::copy(before.begin() + settingsOffset, before.end(),
                target.begin() + settingsOffset);
      std::copy(before.begin() + settingsOffset, before.end(),
                effective.data.begin() + settingsOffset);
      digest = hash(target);
    }
  }
  auto todo = remaining(effective, target, before, refresh);
  const auto liveDigest = hash(before);
  if (!preflight && !todo.empty()) {
    obs.say(quantity(todo.size(), "remaining sector") + " after live comparison");
    if (beforeWrite) beforeWrite(before, target);
  }
  if (todo.empty() && !preflight) {
    identical(target, before);
    finish();
    saveNew(request.result, before);
    obs.say("Already identical, no erase needed.");
    return digest;
  }
  // Probe only full-size sectors. A bottom-boot chip has small initial blocks.
  const auto firstMain = chip.bottom ? Base + Main : Base;
  std::vector<Batch> batches{probeBatch(before, Base, 1), probeBatch(before, firstMain, 6)};
  if (!preflight) {
    for (const auto& sec : todo)
      for (const auto& batch : sec.batches) {
        batches.push_back(batch);
        executeOffline(before, chip, batch, m.flashMap(link.emulated()));
      }
    identical(target, before);
  }
  auto digests = chain(batches);
  std::ofstream log;
  if (!preflight) {
    auto file = request.result;
    file += ".write.log";
    saveText(file, "DCT3-WRITE/2 " + prefix() + " " + hex(chip.id, 8) + "\n" +
                       "mode safe\n" +
                       (refresh ? "exercise " + hex(refresh) + "\n" : "") + now() + " source " +
                       liveDigest + "\ntarget " + digest + "\nchain " +
                       encode(digests.front()) + "\n");
    log.open(file, std::ios::app);
    require(bool(log), "Cannot open write journal");
  }
  auto record = [&](const std::string& row) {
    if (log.is_open()) {
      log << now() << " " << row << std::endl;
      require(bool(log), "Cannot update write journal");
    }
  };
  obs.checkpoint();
  if (!link.emulated()) {
    link.command((resident ? "v3 bind " : "v2 bind ") + prefix() + " " + hex(id.chip, 8) +
                 (settings ? " eeprom " : " program ") + std::to_string(batches.size()) + " " +
                 encode(digests[0]));
    require(message() == "BOUND", "Writer rejected plan");
  }
  auto send = [&](unsigned i) {
    record("request " + std::to_string(i) + " " + hash(batches[i].encode()));
    unsigned units = unsigned(batches[i].jobs.size());
    auto phase = units == 1 && batches[i].jobs[0].op == Op::Erase ? LCD_ERASE : LCD_WRITE;
    auto progress = i < 2 ? lcdTag(LCD_CHECK, i, i + 1, 2, units)
                          : lcdTag(phase, i - 2, i - 1, unsigned(batches.size() - 2), units);
    sendJob(i, batches[i], digests[i + 1], progress);
    record("ok " + std::to_string(i));
  };
  obs.say("Verify-only RAM preflight");
  send(0);
  send(1);
  if (preflight) {
    finish();
    obs.say("Both VERIFY probes passed. No erase or program issued.");
    return digest;
  }
  unsigned index = 2;
  for (const auto& sec : todo) {
    obs.checkpoint();
    if (original && sec.start == 0x3d0000) {
      auto replacement =
          segment(0x3e0000, Main / Page, false, lcdTag(LCD_VERIFY, 0, 1, 1, Main / Page));
      identical(View(target).subspan(0x1e0000, Main), replacement, 0x3e0000);
    }
    obs.say("Program " + range(sec.start, sec.start + sec.size));
    // Stop is deferred until the whole erase block has been reconstructed.
    for (size_t i = 0; i < sec.batches.size(); ++i) {
      obs.update("Program " + hex(sec.start), index - 2, uint32_t(batches.size() - 2));
      send(index++);
      obs.update("Program " + hex(sec.start), index - 2, uint32_t(batches.size() - 2));
    }
    if (request.verifyFull) {
      auto readback = segment(
          sec.start, sec.size / Page, false,
          lcdTag(LCD_VERIFY, index - 2, index - 2, unsigned(batches.size() - 2), sec.size / Page));
      identical(View(target).subspan(sec.start - Base, sec.size), readback, sec.start);
      record("verified " + hex(sec.start) + " " + hash(readback));
      obs.say("Verified " + hex(sec.start) + (resident ? " by readback" : " on a fresh start"));
    } else {
      record("verified " + hex(sec.start) + " loader-crc");
      obs.say("Written " + range(sec.start, sec.start + sec.size) +
              "  loader CRC OK (no wire readback)");
    }
  }
  if (request.verifyFull) {
    saveReadback(target);
    record("complete " + digest);
    obs.say(std::string(link.emulated() ? "Full emulator" : "Full physical") + " readback matches " +
            digest);
  } else {
    finish();
    record("complete " + digest);
    obs.say("Write complete  " + digest + "  loader CRC verified; full readback skipped");
  }
  return digest;
}
WriteVerification Session::fastWrite(View desired, Scope scope, uint32_t start, uint32_t end,
                                     const std::string& approval, const fs::path& backupPath,
                                     const std::optional<Digest>& backupDigest) {
  require(request.model, "Select a phone with --model");
  auto& m = *request.model;
  checkSize(m, desired);
  const std::string digest = hash(desired);
  require(approval == digest, "Confirm the exact final SHA-256 from Plan before writing");
  require(!request.result.empty(), "Choose a new output/journal path");
  require(!fs::exists(request.result), "Output already exists at " + pathText(request.result));
  require(!request.recovery || request.verifyFull,
          "Recovery write requires full readback verification");
  payloadStep = 0;
  // A fast write only needs the read path if verification was selected.
  auto& chip = prepareTransfer(NorTransfer::Write);
  require(chip.size() == m.size() && chip.end() == m.end(),
          "Unknown or mismatched chip capacity for this fast write");
  const bool settings = scopeTouchesSettings(m, scope, start, end);
  require(!settings || request.overwrite,
          "WARNING: overwriting EEPROM can destroy the handset identity. Explicit approval required.");
  auto plan =
      fastPlan(m, chip, desired, scope, start, end, backupDigest.has_value(), link.emulated());
  require(!plan.sectors.empty(), "Fast write selected no flash sectors");
  std::vector<Batch> batches;
  std::vector<size_t> sectorResume;
  for (const auto& sec : plan.sectors) {
    const size_t first = batches.size();
    for (const auto& batch : sec.batches) batches.push_back(batch);
    sectorResume.resize(batches.size(), first);
  }
  auto digests = chain(batches);
  auto journal = request.result;
  journal += ".write.log";
  require(!fs::exists(journal), "Write journal already exists at " + pathText(journal));
  saveText(journal,
           "DCT3-WRITE/2 " + prefix() + " " + hex(chip.id, 8) + "\n"
           "mode " + (request.recovery ? "recovery" : "fast") + "\n"
           "backup " + (backupPath.empty() ? std::string("none") : pathText(backupPath)) + "\n"
           "source " + (backupDigest ? encode(View(backupDigest->data(), backupDigest->size()))
                                     : std::string("none")) +
               "\n"
           "target " + digest + "\n"
           "chain " + encode(digests.front()) + "\n");
  std::ofstream log(journal, std::ios::app);
  require(bool(log), "Cannot open write journal " + pathText(journal));
  auto record = [&](const std::string& row) {
    log << now() << " " << row << std::endl;
    require(bool(log), "Cannot update write journal");
  };
  obs.say("Fast write  " + std::string(scope == Scope::Full ? "full flash" : "selected scope") +
          "  erase + program  loader CRC per block  no pre-read" +
          (request.verifyFull ? "  + full readback" : ""));
  constexpr unsigned MaxRetries = 8;
  // Flash retries are bounded per forward-progress point rather than per
  // operation. Resume replays complete batches before the failed one; do not
  // let those replays reset a sector that is repeatedly failing at the same
  // batch. Advancing past the previous high-water mark proves a new attempt.
  unsigned retries = 0;
  size_t pos = 0, boundAt = 0, highWater = 0;
  auto partDigests = digests;
  auto bindFrom = [&](size_t resume) {
    boundAt = resume;
    if (link.emulated()) return;
    std::vector<Batch> remaining(batches.begin() + resume, batches.end());
    partDigests = chain(remaining);
    link.command((resident ? "v3 bind " : "v2 bind ") + prefix() + " " + hex(id.chip, 8) +
                 (settings ? " eeprom " : " program ") + std::to_string(remaining.size()) + " " +
                 encode(partDigests[0]));
    require(message() == "BOUND", "Writer rejected plan");
  };
  try {
    obs.checkpoint();
    bindFrom(0);
    while (pos < batches.size()) {
      // An erase and its following batches form one stop boundary. Never
      // turn a requested stop into a failed transfer or replay the sector.
      if (sectorResume[pos] == pos) obs.checkpoint();
      try {
        record("request " + std::to_string(pos) + " " + hash(batches[pos].encode()));
        unsigned units = unsigned(batches[pos].jobs.size());
        auto phase =
            (units == 1 && (batches[pos].jobs[0].op == Op::Erase ||
                            batches[pos].jobs[0].op == Op::EraseBlind))
                ? LCD_ERASE
                : LCD_WRITE;
        auto progress = lcdTag(phase, unsigned(pos), unsigned(pos + 1),
                               unsigned(batches.size()), units);
        obs.update("Fast write", unsigned(pos), unsigned(batches.size()));
        sendJob(unsigned(pos - boundAt), batches[pos], partDigests[pos - boundAt + 1], progress,
                unsigned(pos));
        obs.update("Fast write", unsigned(pos + 1), unsigned(batches.size()));
        record("ok " + std::to_string(pos));
        ++pos;
        if (pos > highWater) {
          highWater = pos;
          retries = 0;
        }
      } catch (const FlashRefusal&) {
        throw;
      } catch (const std::exception& e) {
        if (obs.stopping() || link.emulated() || !supportsResident || retries >= MaxRetries)
          throw;
        ++retries;
        const size_t resume = sectorResume[pos];
        record("retry " + std::to_string(retries) + " at " + std::to_string(pos) + " from " +
               std::to_string(resume) + " " + e.what());
        log.flush();
        obs.say("Write failure at batch " + std::to_string(pos) + " (" + e.what() +
                "). Retrying from sector batch " +
                std::to_string(resume) + " (retry " + std::to_string(retries) + "/" +
                std::to_string(MaxRetries) + ")");
        if (auto change = slowPayloadOnRetry(e.what()); !change.empty()) {
          record(change);
          obs.say(change);
        }
        restartResident(NorTransfer::Write);
        bindFrom(resume);
        pos = resume;
      }
    }
    if (request.verifyFull) {
      if (!backupDigest && !plan.coversFlash(m)) {
        const auto actual = saveReadback(desired, plan.sectors);
        for (const auto& sector : plan.sectors)
          record("verified-sector " + hex(sector.start) + " " + hex(sector.size));
        record("readback " + actual);
        record("complete " + digest);
        obs.say("Fast write complete  all written sectors match. Full readback SHA-256 " + actual);
        return WriteVerification::WrittenSectors;
      }
      saveReadback(desired);
      record("verified " + digest);
      record("complete " + digest);
      obs.say("Fast write complete  full readback matches " + digest);
      return WriteVerification::Full;
    } else {
      finish();
      record("complete " + digest);
      obs.say("Fast write complete  " + digest + "  loader CRC verified " +
              quantity(batches.size(), "batch", "es") + "; no wire readback");
      return WriteVerification::LoaderCrc;
    }
  } catch (const std::exception& e) {
    try {
      record("failed " + std::string(e.what()));
      record(backupPath.empty() ? "recovery no-backup-image" : "recovery " + pathText(backupPath));
      log.flush();
    } catch (...) {
    }
    std::string message = e.what();
    if (backupPath.empty())
      message +=
          " (fast write failed without a backup image; re-flash a complete image or repeat with "
          "--base to keep a restoration image; journal " + pathText(journal) + ")";
    else
      message += " (fast write failed; previous image recorded at " + pathText(backupPath) +
                 "; journal " + pathText(journal) + ")";
    throw Error(message);
  }
}
}  // namespace dct3
