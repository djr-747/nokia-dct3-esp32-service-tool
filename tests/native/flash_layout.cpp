// Offline regression cases. No donor pair table and no hardware access.
#include "app.hpp"
#include "store.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>

using namespace dct3;

namespace {
template <typename Test>
void rejects(Test test, const char* message) {
  try {
    test();
  } catch (const Error&) {
    return;
  }
  throw Error(message);
}
void place(Bytes& bytes, uint32_t address, std::string_view text) {
  std::copy(text.begin(), text.end(), bytes.begin() + (address - Base));
}
Bytes image(const Model& target, std::string_view donor, uint32_t ppm) {
  Bytes data(target.size(), 0xff);
  data[0] = 0x20;
  data[1] = target.config;
  auto tag = "V 5.31\n28-06-01\n" + std::string(donor) + "\n";
  place(data, Base + 0x100, tag);
  place(data, ppm, "PPM");
  data[ppm - Base + 3] = 0;
  place(data, ppm + 4, tag);
  data[ppm - Base + 40] = 'A';
  return data;
}
void fittedNor(const fs::path& dir) {
  const auto& board = modelOf("8210");
  const auto& fitted = configuredWindow(board, 4, FlashMap::Direct);
  const auto& inverted = configuredWindow(board, 4, FlashMap::Linear);
  require(board.mib == 2 && fitted.size() == 4 * MiB && fitted.settings == 0x5d0000 &&
              fitted.panel == board.panel && fitted.config == board.config &&
              fitted.board.supply == board.board.supply && fitted.busc == board.busc &&
              fitted.ramKib == board.ramKib && fitted.board.layout != Layout::Journal &&
              fitted.calibCksum == 0, "Replacing NOR changed the board or retained fixed offsets");
  require(&flashProfile(profileKey(fitted)) == &fitted &&
              &flashProfile(profileKey(inverted)) == &inverted &&
              profileKey(board) == "8210" && inverted.invertedA21() && !fitted.invertedA21(),
          "Flash profile did not survive serialisation");
  for (const auto* key : {"8210@4", "8210@2I", "8210@4X", "8210@9D", "8210@4DX", "@4D"})
    require(!findFlashProfile(key), "Station accepted malformed flash wiring");
  auto config = parse({"gui", "--flash-mib", "4", "--model", "8210", "--a21", "inverted"});
  require(config.request.model == &inverted, "Explicit A21 mapping was ignored");
  rejects([] { parse({"gui", "--model", "8210", "--a21", "inverted"}); },
          "A21 mapping accepted for a 2 MiB part");
  rejects([] { parse({"gui", "--model", "8210", "--flash-mib", "8"}); },
          "Unsupported physical capacity accepted");

  Bytes before(fitted.size(), 0xa7);
  auto donor = image(fitted, modelOf("8855").product, 0x490000);
  saveNew(dir / "modified.fls", before);
  saveNew(dir / "donor.fls", donor);
  auto opts = parse({"plan", "--model", "8210", "--flash-mib", "4", "--chip", "008988C4",
                     "--ppm-start", "490000", "--program-end", "57ffff",
                     "--base", pathText(dir / "modified.fls"), pathText(dir / "donor.fls")});
  auto reviewData = review(opts, {}, false);
  require(reviewData.source.model == &fitted && reviewData.source.chip == &chipOf("008988C4") &&
              reviewData.warning.find("8855") != std::string::npos &&
              reviewData.warning.find("57FFFF") != std::string::npos,
          "Cross flash changed the receiver or omitted the warning");
  std::copy_n(donor.begin(), 0x380000, before.begin());
  identical(reviewData.desired, before);
  auto actual = reviewData.source.data;
  for (const auto& sector : reviewData.changes.sectors)
    for (const auto& batch : sector.batches)
      executeOffline(actual, *reviewData.source.chip, batch, fitted.flashMap());
  identical(actual, before);
  opts.geometry = &chipOf("008988C2");
  rejects([&] { review(opts, {}, false); }, "2 MiB erase geometry accepted for fitted 4 MiB chip");
  rejects([&] { compose(board, Bytes(board.size()), {donor}, {}); },
          "4 MiB image accepted on an unmodified 2 MiB phone");

  Store store(dir / "library");
  store.init();
  store.ensureBoard("00821042", board.name, board.product, "test");
  SnapshotRecord snap;
  snap.setProfile(fitted);
  snap.kind = "nor-backup";
  snap.trust = "verified-pair";
  snap.chip = "008988C4";
  snap.digest = hash(before);
  auto id = store.addBoardSnapshot("00821042", snap,
      {{"A", "A.fls", before}, {"B", "B.fls", before}});
  auto saved = store.snapshot("00821042", id);
  require(saved.model == "8210" && &saved.profile() == &fitted && snapshotUsableAsBase(saved),
          "Library lost the fitted NOR window");
  opts.geometry = nullptr;
  opts.storeRoot = store.root;
  opts.source = fromText(boardSnapshotReference("00821042", id));
  require(review(opts, {}, true).source.model == &fitted, "Verified upgraded Base was unusable");
  opts.request.model = &inverted;
  rejects([&] { review(opts, {}, true); }, "Accepted a Base for different A21 wiring");
  opts.request.model = &board;
  rejects([&] { review(opts, {}, true); }, "Accepted a Base for a different chip capacity");
}

void relocatedProgram(const fs::path& dir) {
  const auto& board = modelOf("3330");
  const uint32_t first = 0x210003, ppm = 0x427e51, end = 0x539b17;
  auto current = Bytes(board.size(), 0x33);
  auto donor = image(board, modelOf("3310").product, ppm);
  // Relocated 3310 version strings are compatible with an actual 4 MiB image.
  auto stockProgram = compose(board, current, {donor}, {});
  require(ppmStart(board, stockProgram) == ppm &&
              firmwareWarning(board, stockProgram).find("3310") != std::string::npos,
          "A product code blocked a correctly sized relocated image");
  saveNew(dir / "3330.fls", current);
  const auto mcu = Bytes(0x101, 0x0b), language = Bytes(0x1a3, 0xc4);
  saveNew(dir / "mcu.bin", mcu);
  saveNew(dir / "ppm.bin", language);
  auto job = parse({"simulate", "--model", "3330", "--base", pathText(dir / "3330.fls"),
                    "--custom", "--mcu-start", hex(first), "--ppm-start", hex(ppm),
                    "--program-end", hex(end - 1), "-o", pathText(dir / "simulated.fls"),
                    pathText(dir / "mcu.bin"), pathText(dir / "ppm.bin")});
  run(job, {});
  auto expected = current;
  std::copy(mcu.begin(), mcu.end(), expected.begin() + (first - Base));
  std::copy(language.begin(), language.end(), expected.begin() + (ppm - Base));
  identical(readFile(job.output), expected);
  auto splitDir = dir / "split";
  split(board, expected, splitDir, 0, job.target.bounds);
  std::vector<std::string> join = {"join", "--model", "3330", "--mcu-start", hex(first),
                                   "--ppm-start", hex(ppm), "--program-end", hex(end - 1),
                                   "-o", pathText(dir / "joined.fls")};
  for (const auto& [name, address] : std::vector<std::pair<std::string, uint32_t>>{
           {"prefix", Base}, {"mcu", first}, {"ppm", ppm}, {"settings", end}})
    join.push_back(pathText(splitDir / (name + "-" + hex(address) + ".bin")));
  run(parse(join), {});
  identical(expected, readFile(dir / "joined.fls"));
  join[join.size() - 5] = pathText(dir / "reversed.fls");
  std::swap(join[join.size() - 3], join[join.size() - 2]);
  rejects([&] { run(parse(join), {}); }, "Reversed MCU and PPM accepted with explicit bounds");

  auto target = job.target;
  target.scope = Scope::Mcu;
  auto justMcu = compose(board, current, {mcu}, target);
  target.scope = Scope::Ppm;
  identical(compose(board, justMcu, {language}, target), expected);
  auto fromDump = compose(board, current, {donor}, target);
  require(fromDump[ppm - Base] == 'P' && fromDump[ppm - Base - 1] == 0x33 &&
              fromDump[end - Base - 1] == 0xff && fromDump[end - Base] == 0x33,
          "Full donor extraction did not respect the custom PPM boundary");
  rejects([&] { compose(board, current, {Bytes(end - ppm + 1)}, target); },
          "PPM overflow was silently clipped");
  for (ProgramBounds invalid : {ProgramBounds{Base - 1, ppm, end}, {first, first, end},
                                {first, end, end}, {first, ppm, board.end() + 1}}) {
    target.bounds = invalid;
    rejects([&] { compose(board, current, {language}, target); }, "Invalid custom bounds accepted");
  }
  job.fast = true;
  job.files.erase(job.files.begin());
  job.target.scope = Scope::Ppm;
  auto reviewData = fastReview(job, {});
  require(reviewData.start == ppm && reviewData.end == ppm + language.size() &&
              reviewData.changes.sectors.size() == 1 && !reviewData.touchesSettings &&
              reviewData.warning.find(hex(ppm + language.size() - 1)) != std::string::npos,
          "Fast custom PPM patch expanded to unrelated sectors");
  auto simulated = current;
  for (auto& sector : reviewData.changes.sectors)
    for (auto& batch : sector.batches)
      executeOffline(simulated, *reviewData.chip, batch, board.flashMap());
  identical(simulated, reviewData.desired);
  job.source.clear();
  rejects([&] { fastReview(job, {}); }, "Fast partial sector erased neighbours without Base");
  job.source = dir / "3330.fls";
  job.target.bounds = {Base, board.settings + 7, board.end()};
  require(fastReview(job, {}).touchesSettings, "Extended PPM escaped EEPROM approval");
}
}  // namespace

int main() {
  try {
    const auto dir = fs::temp_directory_path() / ("dct3-layout-" + std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    require(fs::create_directory(dir), "Could not create layout sandbox");
    fittedNor(dir);
    relocatedProgram(dir);
    fs::remove_all(dir);
    std::cout << "PASS fitted NOR, cross-model firmware, custom program bounds and fast sectors\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << "FAIL " << e.what() << '\n';
    return 1;
  }
}
