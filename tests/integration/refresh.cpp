// Private, separately built physical write exercise. Never invoked by a
// make target. Uses the regular bound station, two probes and full readback.
// Only the known NSM-3 bench sector layout is eligible. No image input,
// arbitrary address, EEPROM switch or default port.
#include "link.hpp"
#include <iostream>

int main(int argc, char** argv) {
  using namespace dct3;
  try {
    require(argc == 6 && std::string_view(argv[1]) == "--rebuild-340000",
            "Usage: test-refresh --rebuild-340000 PORT PAIR SOURCE_SHA256 NEW_READBACK");
    const auto pair = readPair(argv[3]);
    const auto digest = hash(pair.data);
    require(digest == argv[4], "Confirm the exact two-read source SHA-256");
    require(pair.emulated == emulatorPort(argv[2]) && std::string_view(pair.model->name) == "8210" &&
                pair.asic == 0xa1 && pair.chip->id == 0x008988c2 && pair.model->settings == 0x3d0000,
            "Wrong bench profile, ASIC, chip or target type");
    constexpr uint32_t block = 0x340000;
    auto exercise = plan(*pair.chip, pair.data, pair.data, pair.model->settings, block);
    require(exercise.sectors.size() == 1 && exercise.sectors.front().start == block &&
                exercise.eraseCount == 1 && exercise.programCount == 6 && exercise.changes == 0,
            "Unexpected bench sector contents");
    auto original = pair.data;
    const uint32_t addresses[] = {block, block, 0x341000, 0x342000, 0x34d000, 0x34e000, 0x34f000};
    unsigned i = 0;
    for (const auto& batch : exercise.sectors.front().batches) {
      for (const auto& job : batch.jobs) {
        require(i < 7 && job.address == addresses[i] && job.op == (i ? Op::Program : Op::Erase),
                "Wrong job order");
        ++i;
      }
      executeOffline(original, *pair.chip, batch);
    }
    require(i == 7, "Missing job");
    identical(pair.data, original);
    std::cerr << exercise.summary() << "\nTarget " << digest << std::endl;
    Request req;
    req.model = pair.model;
    req.port = argv[2];
    req.result = fromText(argv[5]);
    req.lcd = true;
    for (auto suffix : {"", ".audit", ".write.log"})
      require(!fs::exists(fs::path(req.result) += suffix), "Output already exists");
    Observer obs;
    obs.log = [](const auto& s) { std::cerr << now() << " " << s << std::endl; };
    obs.progress = [&](const auto& s, unsigned n, unsigned total) {
      obs.say(s + " " + std::to_string(n) + "/" + std::to_string(total));
    };
    auto link = openPort(req.port);
    Session session(*link, req, obs);
    auto id = session.identify();
    require(id.asic == 0xa1 && id.chip == pair.chip->id && !id.second &&
                id.config == 0x2065 && id.product == "NSM-3" && id.version == "5.31",
            "Unexpected NSM-3 identification");
    session.restore(pair, pair.data, Scope::Program, digest, false, block);
    identical(pair.data, readFile(req.result));
    obs.say(session.status());
  } catch (const std::exception& e) {
    std::cerr << "Stopped: " << e.what() << std::endl;
    return 1;
  }
}
