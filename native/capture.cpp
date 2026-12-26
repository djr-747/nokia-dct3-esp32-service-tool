// Shared capture registration for the CLI and desktop. Handset ownership
// comes from the same physical session that produced these files.
#include "app.hpp"
#include "store.hpp"

namespace dct3 {
CommandResult recordCapture(const Options& job, std::string_view serial, const Observer& obs) {
  CommandResult result;
  const bool external = job.command == "eeprom";
  const auto& action = external ? job.eepromAction : job.command;
  const bool pair = action == "backup";
  if (!pair && action != "read") return result;
  if (!external && !pair && (job.request.start > Base ||
                             (job.request.end && job.request.end != job.request.model->end())))
    return result;
  // The saved files remain available even if the library is offline.
  if (!external && (pair || (job.cobba.empty() && job.source.empty())))
    result.capturedBase = pathText(job.output);
  if (emulatorPort(job.request.port) || job.storeRoot.empty()) return result;
  try {
    BoardImportOptions capture;
    capture.model = job.request.model;
    capture.source = "hardware-read";
    capture.eeprom = external;
    capture.sramFailed = job.request.internalRam;
    if (!capture.sramFailed && !serial.empty()) {
      auto owner = normalizeCobba(serial);
      if (owner != "00000000" && owner != "FFFFFFFF") capture.cobba = owner;
    }
    if (!job.cobba.empty() && !capture.cobba.empty())
      require(normalizeCobba(job.cobba) == capture.cobba,
              "Connected COBBA differs from the selected handset.");
    if (!pair && capture.cobba.empty()) return result;
    Store store(job.storeRoot);
    store.init();
    const auto imported = importBoardAsset(store, job.output, capture);
    result.stored = true;
    if (imported.detected.contains("identity_conflict"))
      obs.say("WARNING   Backup contains a different identity. Kept the existing handset record.");
    if (pair && imported.bound) {
      result.captureOwner = imported.owner;
      if (!external) result.capturedBase = boardSnapshotReference(imported.owner, imported.snapshot);
    }
    obs.say(std::string("Stored ") + (external ? "EEPROM " : "NOR ") +
            (pair ? "backup " : "read ") + imported.snapshot +
            (imported.bound ? " under handset " : " in Recovery records, ") + imported.owner);
  } catch (const std::exception& e) {
    obs.say("WARNING   Capture saved on disk but could not be added to the library. " +
            std::string(e.what()));
  }
  return result;
}
}  // namespace dct3
