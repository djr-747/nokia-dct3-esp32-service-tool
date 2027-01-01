#include "desktop.hpp"
#include "service.hpp"
#include "power.hpp"
#include <chrono>
#include <algorithm>

namespace dct3::ui {
void Desktop::emit(Notice notice) {
  std::lock_guard guard(mutex);
  pending.push_back(std::move(notice));
}
void Desktop::startTask(std::string label, Task work) {
  require(!busy, "Wait for the current operation to finish.");
  stopping = false;
  releasePower = false;
  progress = std::move(label);
  percent = 0;
  lastResult = "Working";
  dirty = true;
  task = std::async(std::launch::async, [this, work = std::move(work)] {
    Completion result;
    try {
      const Observer obs{
          [this](const std::string& line) { emit({line}); },
          [this](const std::string& label, uint32_t n, uint32_t total) { emit({label, n, total}); },
          [this] { return stopping.load(); },
          [this](PowerPrompt state) { emit({{}, 0, 0, state}); },
          [this] { return releasePower.load(); }};
      work(result, obs);
    } catch (const BatteryRetry& e) {
      result.retryBus = e.bus;
      result.error = e.what();
    } catch (const std::exception& e) {
      result.error = e.what();
    }
    return result;
  });
  busy = true;
}

void Desktop::launch(Options o, bool ask) {
  if (o.storeRoot.empty() && (o.command == "backup" ||
      (o.command == "eeprom" && o.eepromAction == "backup")))
    o.storeRoot = defaultStoreRoot();
  std::string label = ask ? "Review write" : o.command;
  if (o.command == "eeprom") label += " " + o.eepromAction;
  if (o.command == "service" && o.service == ServiceOperation::Wake)
    label = "Wake from charging (FBUS)";
  say("> " + label, Blue);
  if (!o.output.empty()) say("Output  " + pathText(o.output));
  startTask(label, [o = std::move(o), ask](Completion& result, const Observer& obs) {
    try {
      if (ask) {
        if (o.fast) {
          auto r = fastReview(o, obs, nullptr);
          if (!r.checksumIssues.empty() && !o.allowChecksumMismatch) {
            result.checksumPrompt = true;
            result.checksumIssues = std::move(r.checksumIssues);
            result.pending = o;
            return;
          }
          auto& p = r.changes;
          auto& m = *r.model;
          std::string checksumNote;
          for (const auto& issue : r.checksumIssues)
            checksumNote += "WARNING: Image checksum mismatch: " + issue + "\n";
          result.overwrite = r.touchesSettings;
          result.digest = r.digest;
          std::string recoveryNote;
          if (o.recovery) {
            std::string identitySource = "user-asserted";
            if (!o.storeRoot.empty() && !o.cobba.empty()) {
              try {
                Store store(o.storeRoot);
                if (store.initialized() && store.boardExists(o.cobba)) {
                  auto ids = store.identities(o.cobba);
                  if (!ids.empty() && !ids.back().source.empty())
                    identitySource = ids.back().source;
                }
              } catch (const Error&) {
              }
            }
            recoveryNote = "RECOVERY WRITE   no verified baseline   identity source: " +
                           identitySource + "\n";
          }
          result.review =
              std::string("Nokia ") + m.name + "    " + m.product + "    " + r.chip->name + "\n" +
              o.request.port + "    " +
              (r.emulated ? "Emulator" : powerName(o.request.power, o.request.model)) +
              "    FAST WRITE    " + ScopeLabels[int(o.target.scope)] + "\n" +
              quantity(p.changes, "changed byte") + "    " + quantity(p.eraseCount, "erase") +
              "    " + quantity(p.programCount, "page") + "\n" + recoveryNote +
              (r.backupPath.empty()
                   ? "No backup image recorded; failure requires a full re-flash.\n"
                   : "Backup image  " + pathText(r.backupPath) + "\n") +
              (r.warning.empty() ? "" : r.warning + "\n") + checksumNote +
              std::string(
                  result.overwrite
                      ? "WARNING   Overwriting EEPROM can destroy the IMEI, identity and calibration."
                  : m.settings ? "EEPROM is not touched by this scope."
                               : "Settings are external to this flash.") +
              (r.partial() ? "\n\nPlan SHA-256\n" : "\n\nFinal SHA-256\n") +
              result.digest + "\n\n" +
              (!o.verify ? "The loader checks each block by CRC. No wire readback."
               : r.partial() ? "Read back the whole chip and verify all written sectors."
                             : "The loader checks each block by CRC, followed by full readback.") +
              "\n" +
              (r.emulated
                   ? (o.stay ? "The emulator will remain parked after the write."
                             : "The emulator will boot the written image.")
                   : std::string(flashStartHint(o.request.power, o.request.model)) +
                         "\nKeep power connected until the write finishes.");
        } else {
          auto reviewData = review(o, obs, true);
          if (!reviewData.checksumIssues.empty() && !o.allowChecksumMismatch) {
            result.checksumPrompt = true;
            result.checksumIssues = std::move(reviewData.checksumIssues);
            result.pending = o;
            return;
          }
          auto& p = reviewData.changes;
          auto& m = *reviewData.source.model;
          std::string checksumNote;
          for (const auto& issue : reviewData.checksumIssues)
            checksumNote += "WARNING: Image checksum mismatch: " + issue + "\n";
          bool emu = reviewData.source.emulated;
          result.overwrite = changesSettings(m, reviewData.source.data, reviewData.desired);
          if (emu) result.sourceDigest = hash(reviewData.source.data);
          result.digest = reviewData.digest;
          result.review =
              std::string("Nokia ") + m.name + "    " + m.product + "    " +
              reviewData.source.chip->name + "\n" + o.request.port + "    " +
              (emu ? "Emulator" : powerName(o.request.power, o.request.model)) + "    " +
              ScopeLabels[int(o.target.scope)] + "\n" + quantity(p.changes, "changed byte") +
              "    " + quantity(p.eraseCount, "erase") + "    " +
              quantity(p.programCount, "page") + "\n" +
              (reviewData.warning.empty() ? "" : reviewData.warning + "\n") + checksumNote +
              std::string(
                  result.overwrite
                      ? "WARNING   Overwriting EEPROM can destroy the IMEI, identity and calibration."
                  : m.settings ? "EEPROM will be preserved."
                               : "Settings are external to this flash.") +
              "\n\nFinal SHA-256\n" + result.digest + "\n\n" +
              (emu ? (o.stay ? "The emulator will remain parked after verification."
                             : "The emulator will boot the verified image.")
                   : std::string(flashStartHint(o.request.power, o.request.model)) +
                         "\nKeep power connected until verification finishes.");
        }
        if (o.allowIdentityChange && result.overwrite)
          result.review += "\nWARNING   You chose to keep the mismatched image identity.";
      } else if (o.command == "service") {
        const auto service = serviceCommand(o, obs);
        result.settingsReset = service.resetSummary();
        result.resetUnconfirmed = !service.resetIssue.empty();
        result.resetRejected = service.resetRejected;
        result.wokePhone = o.service == ServiceOperation::Wake;
      } else if (o.command == "status" && emulatorPort(o.request.port)) {
        auto req = o.request;
        req.model = nullptr;
        auto cable = connectEmulator(req.port);
        Session session(*cable, req, obs);
        result.detected = session.request.model;
      } else {
        if (o.command == "inspect" && o.files.size() == 1 && o.packageCode.empty() &&
            !o.target.custom) {
          const auto& path = o.files.front();
          auto data = readFile(path);
          if (data.front() == 11) result.packages = embeddedPacks(data, path);
        }
        if (!result.packages.empty()) return;
        // The session retries interrupted segments. A GUI task never
        // replays a whole operation or changes the selected transfer mode.
        auto outcome = run(o, obs);
        result.write = outcome.write;
        result.settings = outcome.settings;
        result.refreshTreeAfter = outcome.stored;
        result.captureOwner = std::move(outcome.captureOwner);
        result.capturedBase = std::move(outcome.capturedBase);
        if (o.command == "inspect" && !obs.stopping()) {
          try {
            reviewSelection(o);
          } catch (const IdentityMismatch&) {
            throw;
          } catch (const Error& e) {
            // A partial set of components can be inspected before it can be assembled.
            obs.say("Identity check deferred until review. " + std::string(e.what()));
          }
        }
      }
    } catch (IdentityMismatch& e) {
      if (!ask && o.command != "inspect" && o.command != "plan" && o.command != "simulate" &&
          !(o.command == "eeprom" && o.eepromAction == "restore"))
        throw;
      result.identityPrompt = std::move(e.review);
      result.pending = o;
    }
  });
}
void Desktop::tick() {
  if (!busy) {
    if (pendingSubmenu >= 0 && std::chrono::steady_clock::now() >= submenuAt) {
      const int row = pendingSubmenu;
      pendingSubmenu = -1;
      if (owner == Menu && modal == Modal::Popup && highlight == row && down == Nil)
        perform(Choice, row);
    }
    return;
  }
  const bool finished = task.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
  std::deque<Notice> changes;
  {
    std::lock_guard guard(mutex);
    changes.swap(pending);
    if (pendingBridge) {
      bridge.status = std::move(*pendingBridge);
      pendingBridge.reset();
      if (!stopping) {
        progress = "Serial passthrough active";
        lastResult = "Running";
      }
      dirty = true;
    }
  }
  for (auto& n : changes) {
    if (n.prompt) {
      powerPrompt = *n.prompt;
      if (powerPrompt == PowerPrompt::None) progress = "Working";
      if (powerPrompt == PowerPrompt::SavingSettings) progress = "Waiting for UI settings reset";
      if (powerPrompt == PowerPrompt::ReleaseAfterReset) {
        setFocus(Nil);
        progress = "Waiting for power release";
      } else if (focus == ReleasePower) setFocus(Nil);
    } else if (n.total) {
      percent = unsigned(100ull * n.done / n.total);
      progress = n.message + "    " + std::to_string(n.done) + " / " + std::to_string(n.total);
    } else {
      bool prompt = n.message.starts_with("ARMED") || n.message.starts_with("WAIT");
      if (prompt) progress = n.message;
      say(n.message, prompt || n.message.starts_with("WARNING") ? Red
                     : n.message.starts_with("Verified")        ? Good
                                                                : 0x000040);
    }
    dirty = true;
  }
  if (finished) endTask(task.get());
}
void Desktop::endTask(Completion result) {
  busy = false;
  powerPrompt = PowerPrompt::None;
  dirty = true;
  if (result.passthrough) {
    bridge.error = result.error;
    progress = result.error.empty() ? "Serial passthrough stopped" : result.error;
    lastResult = result.error.empty() ? "Stopped" : "Error";
    say(progress, result.error.empty() ? Good : Red);
    bridge.status.endpoint.clear();
    stopping = false;
    setFocus(BridgeStart);
    if (exitPending) close = true;
    return;
  }
  if (!result.retryBus.empty() && !exitPending && !stopping) {
    offerBatteryRead(result);
    return;
  }
  if (result.handsetIdentify && !exitPending && !stopping && result.error.empty()) {
    handsetForm.cobba = result.handsetCobba;
    handsetForm.imei = validIdentityImei(result.imei) ? result.imei : "";
    handsetForm.originalImei = validIdentityImei(result.originalImei) ? result.originalImei : "";
    handsetForm.seccode = validIdentitySeccode(result.seccode) ? result.seccode : "";
    handsetForm.serial = validIdentitySerial(result.serial) ? result.serial : "";
    handsetForm.sramFailed = result.handsetSramFailed;
    handsetForm.identified = !result.handsetSramFailed && !handsetForm.cobba.empty();
    std::string note;
    if (!handsetForm.cobba.empty()) note = "COBBA " + handsetForm.cobba;
    if (!handsetForm.imei.empty())
      note += (note.empty() ? "" : "  ") + std::string("IMEI ") + handsetForm.imei;
    if (!handsetForm.seccode.empty()) note += "  code " + handsetForm.seccode;
    if (!handsetForm.serial.empty()) note += "  serial " + handsetForm.serial;
    if (result.invalidServiceImei)
      note += "   Invalid IMEI. Check the EEPROM layout and handset label.";
    if (!result.handsetIdentifyText.empty()) note += "   " + result.handsetIdentifyText;
    if (note.empty()) note = "Identify complete";
    handsetForm.identifyNote = note;
    const bool partial = result.handsetSramFailed || result.invalidServiceImei;
    say(handsetForm.identifyNote, partial ? Red : Good);
    progress = result.handsetSramFailed ? "Identify partial - COBBA unavailable"
               : result.invalidServiceImei ? "Identify partial - invalid IMEI" : "Identify complete";
    lastResult = partial ? "Partial" : "Done";
    dirty = true;
    return;
  }
  if (result.refreshTreeAfter && modal == Modal::Profiles) refreshTree();
  if (!result.error.empty()) {
    say(result.error, Red);
    if (!stopping && !exitPending && modal != Modal::Closed)
      alert("Operation failed", result.error);
    progress = stopping ? "Stopped" : result.error;
    lastResult = stopping ? "Stopped" : "Error";
  } else if (!result.settingsReset.empty()) {
    if (result.resetUnconfirmed) {
      lastResult = result.resetRejected ? "Rejected" : "Unconfirmed";
      const std::string state = result.resetRejected ? "Settings reset rejected" :
                                                       "Settings reset unconfirmed";
      progress = "Identity verified. " + state + ".";
      say(result.settingsReset, Red);
      // Don't hide a failed save or relay warning behind a pending close.
      exitPending = false;
      alert(state, "Identity verified before the reset.\n\n" + result.settingsReset +
                   "\n\nCheck the handset before a backup or another write.");
    } else {
      lastResult = "Reported";
      progress = "Reset reported. Persistence not verified.";
    }
  } else if (result.wokePhone) {
    progress = stopping ? "Battery and charger disconnected" : "Phone restart observed";
    lastResult = stopping ? "Stopped" : "Done";
    percent = 100;
  } else if (result.invalidServiceImei) {
    // Never combine a retained IMEI with a new handset's service fields.
    percent = 100;
    progress = "Invalid IMEI. Identity unchanged. Check the EEPROM layout.";
    lastResult = "Partial";
    if (modal == Modal::Profiles) libraryStatus = progress;
    say(progress, Red);
  } else if (!result.readOwner.empty() && result.readOwner != activeBoard) {
    percent = 100;
    progress = "Read identity for " + result.readOwner;
    lastResult = "Done";
  } else if (!result.cobba.empty() || !result.imei.empty() || !result.msid.empty() ||
             !result.flashCrc.empty() || !result.seccode.empty() || !result.serial.empty() ||
             result.forProvision || result.forEepromProvision) {
    if (!result.cobba.empty()) {
      provisionForm.cobba = result.cobba;
      serviceForm.cobba = result.cobba;
      eepromForm.cobba = result.cobba;
      say("COBBA " + result.cobba, Good);
    }
    if (validIdentityImei(result.imei)) serviceForm.imei = result.imei;
    if (!result.msid.empty()) serviceForm.msid = result.msid;
    if (!result.flashCrc.empty()) serviceForm.flashCrc = result.flashCrc;
    if (result.forProvision) {
      applyProvisionIdentity(provisionForm, result);
      say("Provision identity fields updated from handset", Good);
    }
    if (result.forEepromProvision) {
      applyEepromProvisionIdentity(eepromForm, result);
      say("EEPROM provision identity fields updated from handset", Good);
    }
    percent = 100;
    progress = "Ready";
    lastResult = "Done";
  } else if (!result.provisioned.empty() && !stopping) {
    boardInput = !activeBoard.empty();
    options.files = {result.provisioned};
    options.packageCode.clear();
    if (provisionForm.base.starts_with("recipe://"))
      options.recipe = provisionForm.base.substr(9);
    else
      options.recipe.clear();
    options.target.scope = Scope::Full;
    options.target.custom = false;
    options.request.overwrite = true;
    advise();
    if (!port.empty() && (!source.empty() || options.fast)) {
      if (!fs::is_directory(fromText(output))) output.clear();
      say(options.fast ? "Reviewing fast write of provisioned image" : "Reviewing write against Base  " + source,
          Blue);
      perform(Write);
    } else {
      say("Choose a Base backup or enable Fast write, then Write to flash the provisioned image.",
          Blue);
      percent = 100;
      progress = "Ready";
      lastResult = "Done";
    }
  } else if (!result.eepromImage.empty() && !stopping) {
    say("EEPROM identity image ready  " + pathText(result.eepromImage), Good);
    percent = 100;
    progress = "Ready";
    lastResult = "Done";
  } else if (!result.packages.empty() && !stopping && !exitPending) {
    packages = std::move(result.packages);
    std::vector<Item> rows;
    for (size_t i = 0; i < packages.size(); ++i)
      rows.push_back({packages[i].summary(), Package, int(i)});
    progress = "Select a FIASCO language pack";
    lastResult = "Choose";
    say(quantity(packages.size(), "checked package") + ". Select a language pack.", Blue);
    popup(Package, std::move(rows), 0, std::min(760, w - 42));
  } else if (result.identityPrompt && !stopping && !exitPending) {
    askIdentity(std::move(result.pending), std::move(*result.identityPrompt));
  } else if (result.checksumPrompt && !stopping) {
    approved = std::move(result.pending);
    question = Question::Checksum;
    std::string lines = "Image checksum mismatch detected.\n\n";
    for (const auto& issue : result.checksumIssues) lines += "WARNING   " + issue + "\n";
    lines += "\nFix the checksums in the target image, or continue without fixing.\n"
             "Continuing with a damaged image may leave the handset unbootable.";
    title = "Image checksum mismatch";
    body = std::move(lines);
    modal = Modal::Question;
    progress = "Waiting for checksum choice";
    lastResult = "Review";
  } else if (!result.digest.empty() && !stopping) {
    question = Question::Write;
    approved.approval = result.digest;
    approved.reviewedSource = result.sourceDigest;
    approved.request.overwrite = result.overwrite;
    title = emulated() ? "Program the emulator?" : "Program the connected phone?";
    body = result.review;
    modal = Modal::Question;
    progress = "Waiting for confirmation";
    lastResult = "Review";
  } else {
    if (result.detected && std::string_view(result.detected->name) != model().name)
      changePhone(*result.detected);
    if (activeBoard.empty() && !result.captureOwner.empty()) {
      try {
        activateBoard(result.captureOwner, TargetSelection::Startup, &model());
        say("Backup linked to handset " + activeBoard, Good);
      } catch (const Error& e) {
        say("Backup stored. Select the handset in the library. " + std::string(e.what()), Red);
      }
    }
    if (!result.capturedBase.empty()) {
      source = std::move(result.capturedBase);
      options.geometry = nullptr;
      if (result.write == WriteVerification::Full)
        say("Base updated to the verified readback for handset " + activeBoard, Good);
    }
    if (result.refreshTreeAfter) refreshActiveBoardState();
    percent = 100;
    progress = "Ready";
    lastResult = "Done";
    if (result.settings == SettingsReadback::Matched)
      progress = "Backup verified. Live Store A and field 0701 match.";
    if (result.settings == SettingsReadback::Incomplete) {
      progress = "Backup saved. Check Store A before restoring.";
      lastResult = "Check";
    }
    if (result.write == WriteVerification::Full && !emulated() && !port.empty() &&
        !activeBoard.empty() && !stopping.load() && !exitPending) {
      question = Question::PostCheck;
      postCheckOwner = activeBoard;
      const std::string bus = serviceForm.fbus ? "FBUS" : "MBUS";
      title = "Verify the handset over " + bus + "?";
      body = std::string("Write completed and full readback matched the target for board ") +
             activeBoard + ".\n\nRun the " + bus + " check now to compare COBBA, IMEI and the "
             "recorded original IMEI? A different flash CRC is reported separately.\n\nNokia " +
             std::string(model().name) + "   " + port + "   " +
             powerName(options.request.power) + "\n\n" + serviceStartHint(options.request.power);
      modal = Modal::Question;
      progress = "Waiting for post-check choice";
      lastResult = "Review";
    }
  }
  if (modal == Modal::Question) setFocus(Cancel);
  if (!result.postCheckOwner.empty()) {
    refreshActiveBoardState();
    if (modal == Modal::Profiles) refreshTree();
  }
  if (!result.librarySummary.empty()) libraryStatus = result.librarySummary;
  if (!result.postCheckSummary.empty() && !exitPending)
    alert("Post-boot check", result.postCheckSummary);
  if (exitPending) close = true;
}
}  // namespace dct3::ui
