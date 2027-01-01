// Review operations keep approval scoped to one command and one set of inputs.
#include "desktop.hpp"
#include "eeprom.hpp"
#include "power.hpp"

namespace dct3::ui {
void Desktop::startEeprom(Control op, const fs::path& input) {
  const auto& m = model();
  require(m.board.i2c.kib, "No external EEPROM on this profile");
  // Do not carry over NOR files, scope, fast mode or write permission.
  Options o;
  o.command = "eeprom";
  o.request.model = &m;
  o.request.power = options.request.power;
  o.request.bt2 = options.request.bt2;
  o.request.port = port;
  o.storeRoot = options.storeRoot;
  o.cobba = options.cobba;
  switch (op) {
    case EeRead: o.eepromAction = "read"; break;
    case EeBackup: o.eepromAction = "backup"; break;
    case EeCheck: o.eepromAction = "check"; break;
    case EeRepair: o.eepromAction = "repair"; break;
    case EeVerify: o.eepromAction = "verify"; break;
    case EeRestore: o.eepromAction = "restore"; break;
    default: throw Error("Unknown EEPROM operation");
  }
  if (op != EeCheck && op != EeRepair)
    require(!port.empty() && !emulated(), "Choose an ESP32 port for the external EEPROM");
  if (eepromInput(op)) {
    require(!input.empty(), "Choose an EEPROM file or backup directory");
    o.files.push_back(input.filename() == "pair.txt" ? input.parent_path() : input);
  }
  if (op != EeCheck && op != EeVerify) {
    o.output = workspace().fresh("EEPROM-" + o.eepromAction,
                                 op == EeRead || op == EeRepair ? ".bin" : "");
  }
  if (op == EeRestore) return reviewEepromRestore(std::move(o));
  launch(std::move(o), false);
}

void Desktop::reviewEepromRestore(Options o) {
  const auto& m = *o.request.model;
  question = Question::Write;
  const auto& path = o.files.front();
  const auto review = reviewEeprom(m, path);
  if (!o.approval.empty() && o.approval != review.digest)
    throw Error("The EEPROM image changed during review. Choose it again.");
  o.approval = review.digest;
  o.request.overwrite = true;
  title = "Restore the entire external EEPROM?";
  body = std::string("Nokia ") + m.name + "    " + m.product + "    " + o.request.port + "    " +
         powerName(o.request.power, o.request.model) + "    " + std::to_string(m.board.i2c.bytes()) + " bytes\n" +
         "Source    " + pathText(path) + "\n" +
         (review.handsetBound ? "The handset must match this backup.\n"
                              : "WARNING   Raw file. Check that it belongs to this handset.\n") +
         "WARNING   This replaces identity, settings and calibration.\n\n" +
         "Image SHA-256\n" + review.digest + "\n\n" +
         "Two matching reads will be saved before programming.\n" + pathText(o.output) +
         "\n" + flashStartHint(o.request.power, o.request.model) +
         "\nKeep power connected until the full readback finishes.";
  if (!o.source.empty()) body += "\nOriginal backup    " + pathText(o.source);
  if (o.allowIdentityChange) body += "\nWARNING   The donor identity will be written.";
  approved = std::move(o);
  modal = Modal::Question;
  progress = "Waiting for confirmation";
  lastResult = "Review";
  setFocus(Cancel);
}

void Desktop::reviewSelectedIdentity() {
  if (busy || modal != Modal::Closed || options.files.empty() || options.cobba.empty()) return;
  Options candidate = options;
  candidate.command = "inspect";
  candidate.request.port = port;
  candidate.source = fromText(source);
  candidate.identityDecision = stagedIdentityDecision;
  candidate.allowIdentityChange = !stagedIdentityDecision.empty();
  try {
    reviewSelection(candidate);
  } catch (IdentityMismatch& e) {
    askIdentity(std::move(candidate), std::move(e.review));
  } catch (const Error& e) {
    say("Identity check deferred until review. " + std::string(e.what()));
  }
}

void Desktop::askIdentity(Options job, IdentityReview review) {
  approved = std::move(job);
  identityReview = std::move(review);
  question = Question::Identity;
  title = "Identity mismatch";
  body = std::string("Nokia ") + approved.request.model->name + "    " + approved.cobba +
         "\nThis image would replace EEPROM.\n\n" + identityReview.detail + "\n\n";
  if (identityReview.repair == IdentityRepair::SavedEeprom)
    body += "Copy all settings and calibration from the verified handset Base into a new "
            "image and update FAID for this firmware.\n";
  else if (identityReview.repair == IdentityRepair::FaidOnly)
    body += "Update FAID in a copy for this firmware and keep the other handset settings.\n";
  else if (identityReview.canProvision())
    body += "Provision a copy with the identity saved for this handset in the library.\n";
  else if (programScope(approved.target.scope) && approved.command != "eeprom")
    body += "This range reaches the settings area. Use Full flash or EEPROM only to provision a copy.\n";
  else
    body += "Automatic provisioning needs a stored identity and a usable EEPROM and firmware.\n";
  body += "Using the image as-is may prevent the handset from starting.\n\n"
          "You can still cancel before writing.";
  modal = Modal::Question;
  progress = "Waiting for identity choice";
  lastResult = "Review";
  setFocus(Cancel);
}

void Desktop::resolveIdentity(bool reprovision) {
  Options next = approved;
  const bool external = next.command == "eeprom" && next.eepromAction == "restore";
  if (reprovision) {
    require(identityReview.canProvision(), "No identity copy is available for this input.");
    const auto cobba = normalizeCobba(next.cobba);
    const auto& m = *next.request.model;
    auto out = workspace(m, cobba).fresh(external ? "EEPROM-reprovisioned" : "reprovisioned",
                                         external ? ".bin" : ".fls");
    if (external) {
      require(reviewEeprom(m, next.files.front()).digest == next.approval,
              "The EEPROM image changed. Choose it again.");
      const auto identity = Store(next.storeRoot).boardIdentity(cobba);
      Options repair;
      repair.command = "eeprom";
      repair.eepromAction = "provision";
      repair.request.model = &m;
      repair.cobba = cobba;
      repair.imei = identity.imei;
      repair.originalImei = identity.originalImei;
      repair.seccode = identity.seccode;
      repair.output = out;
      repair.files = next.files;
      repair.flashCrc = identity.flashCrc;
      if (fs::is_directory(next.files.front())) next.source = next.files.front();
      run(repair, Observer{[this](const std::string& line) { say(line); }, {}, {}});
    } else {
      saveNew(out, provisionReviewedImage(next, identityReview));
      // A flattened copy already contains the selected FIASCO components.
      next.target.custom = true;
      boardInput = true;
      options.files = {out};
      options.packageCode.clear();
      options.target.custom = true;
      advise();
    }
    next.files = {out};
    next.packageCode.clear();
    next.approval.clear();
    next.reviewedSource.clear();
    say("Prepared a copy for " + cobba + "   " + pathText(out), Good);
  }
  next.allowIdentityChange = !reprovision;
  next.identityDecision = reprovision ? "" : identityReview.decision;
  identityReview = {};
  approved = {};
  question = Question::Write;
  // An external restore always returns to its own review with a new digest.
  if (external) return reviewEepromRestore(std::move(next));
  modal = Modal::Closed;
  setFocus(Mode);
  const bool write = next.command == "write" || next.command == "emu-flash";
  if (!write) stagedIdentityDecision = next.identityDecision;
  if (next.command == "inspect") {
    if (!reprovision) say("Keeping the image identity for this selection.", Red);
    progress = "Ready";
    lastResult = "Ready";
    return;
  }
  if (write) approved = next;
  launch(std::move(next), write);
}

void Desktop::confirmReview() {
  if (question == Question::BatteryRead) return finishBatteryPrompt(true);
  if (question == Question::DeleteIdentity) return confirmDeleteIdentity();
  if (question == Question::Identity || question == Question::Checksum) return;
  modal = Modal::Closed;
  setFocus(Nil);
  if (question == Question::PostCheck) {
    question = Question::Write;
    auto target = std::move(postCheckOwner);
    postCheckOwner.clear();
    startPostCheck(target);
    return;
  }
  question = Question::Write;
  auto next = std::move(approved);
  approved = {};
  launch(std::move(next), false);
}
}  // namespace dct3::ui
