// Verify the actual ESP32 application images. No serial access.
#include "core.hpp"
#include <algorithm>
#include <iostream>
#include <family_images.h>
#include <station_images.h>
#include <emulator_images.h>

using namespace dct3;
namespace {
bool contains(View file, View pattern) {
  return std::search(file.begin(), file.end(), pattern.begin(), pattern.end()) != file.end();
}

void check(const fs::path& file, bool writable) {
  const auto bytes = readFile(file);
  const auto label = pathText(file);
  require(!bytes.empty() && bytes.front() == 0xe9, "Expected an ESP32 application in " + label);
  std::string_view binary(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  auto banner = writable ? "DCT3 station" : "DCT3 reader (read only)";
  require(binary.find(banner) != std::string_view::npos, "Wrong ESP32 role banner in " + label);
  require(binary.find("CAPS DCT3/2 DR33") != std::string_view::npos,
          "Missing USB capability token in " + label);
  // The merged 4 MiB distribution image starts at address zero. Verify
  // each component at its flash offset, including the exact app tested below.
  const auto merged = readFile(file.parent_path() / "dct3_service.ino.merged.bin");
  require(merged.size() == 4 * MiB && merged[0x1000] == 0xe9 && merged[0xe000] == 1,
          "Unexpected classic ESP32 flash layout in " + label);
  for (const auto& [name, offset] :
       {std::pair{"dct3_service.ino.bootloader.bin", 0x1000u},
        std::pair{"dct3_service.ino.partitions.bin", 0x8000u},
        std::pair{"dct3_service.ino.bin", 0x10000u}}) {
    const auto part = readFile(file.parent_path() / name);
    require(!part.empty() && part.size() <= merged.size() - offset &&
                std::equal(part.begin(), part.end(), merged.begin() + offset),
            "Merged image differs from " + std::string(name));
  }
  for (auto image :
       {View(secondary), View(secondary61), View(reader1), View(reader2), View(reader4),
        View(lcdClassic2), View(apiBt2), View(apiBt261), View(api1), View(api2), View(apiEe)})
    require(contains(bytes, image), "Missing a secondary or RAM reader in " + label);
  require(!contains(bytes, guestSecondary) && !contains(bytes, guestSecondary61),
          "Virtual cable bootstrap in " + label);
  require(contains(bytes, apiRefresh) == writable,
          "Unexpected internal RAM EEPROM refresh placement in " + label);
  require(contains(bytes, writerDictionary) == writable &&
              contains(bytes, standaloneWriterDictionary) == writable,
          "Unexpected writer dictionary placement");
  unsigned writers = 0;
  for (const auto& c : chips) {
    if (auto code = writerFor(c.id)) {
      require(be(View(code, 8), 4) == 0x43334f50, "Unexpected standalone NOR payload selection in " + label);
      ++writers;
    }
    const auto guest = guestWriterFor(c.id);
    require(bool(guest) == c.emulatorWritable(), "D3FP writer selection");
    const auto physical = writerFor(c.id);
    if (guest && (!physical || !std::equal(guest, guest + 4096, physical)))
      require(!contains(bytes, View(guest, 4096)), "D3FP-only writer in " + label);
  }
  require(writers == 43 &&
              be(View(lcdWriterFor(modelOf("8210"), 0x008988c2), 8), 4) == 0x43334f50 &&
              !contains(bytes, guestLcdClassic00898890),
          "Unexpected LCD payload selection in " + label);
  for (auto& m : models) {
    const auto eeReader = eeReadFor(m), eeWriter = eeWriteFor(m);
    if (!m.config) {
      require(!eeReader.data && !eeWriter.data,
              "Offline profile selected a serial EEPROM payload for " + std::string(m.name));
      continue;
    }
    auto r = lcdReaderFor(m);
    const bool screen = m.panel != Panel::None;
    require(bool(r.data) == screen && (!screen || contains(bytes, View(r.data, r.size))),
            "Wrong LCD reader selection for " + std::string(m.name));
    require(bool(eeReader.data) == bool(m.board.i2c.kib) &&
                bool(eeWriter.data) == bool(m.board.i2c.kib),
            "Wrong external EEPROM selection for " + std::string(m.name));
    if (m.board.i2c.kib) {
      require(contains(bytes, View(eeReader.data, eeReader.size)),
              "Missing external EEPROM reader in " + label);
      require(contains(bytes, View(eeWriter.data, eeWriter.size)) == writable,
              "Unexpected external EEPROM writer in " + label);
    }
    auto reader = residentReaderFor(m);
    require(reader.data && contains(bytes, View(reader.data, reader.size)),
            "Missing resident reader " + std::string(m.name));
    for (auto& c : chips) {
      auto code = lcdWriterFor(m, c.id);
      auto service = residentWriterFor(m, c.id);
      const bool eligible = m.size() == c.size() && !m.vpp();
      require(bool(service.index) == (eligible && c.stationWritable()), "Resident writer selection");
      if (service.index) {
        if (!m.dualBankRisk)
          require(contains(bytes, View(service.index, service.indexSize)) == writable,
                  "Resident NOR writer placement");
        uint8_t storage[PackedWriter::Limit];
        const auto codeImage = service.unpack(writerDictionary, storage);
        const auto fileName = "build/payload/rs" + panelName(m.panel) + hex(c.id, 8) + ".bin";
        const auto raw = readFile(fileName);
        require(codeImage.data && codeImage.size == raw.size() &&
                    std::equal(raw.begin(), raw.end(), codeImage.data) &&
                    crc(View(codeImage.data, codeImage.size)) == service.checksum,
                "Incorrectly reconstructed writer " + fileName);
        auto invalid = service;
        --invalid.indexSize;
        require(!invalid.unpack(writerDictionary, storage).data, "Truncated index accepted");
        uint8_t badIndex[] = {0xff, 0xff};
        invalid = {badIndex, 2, PackedWriter::Block, 0};
        require(!invalid.unpack(writerDictionary, storage).data, "Invalid dictionary index accepted");
      }
      auto guest = guestLcdWriterFor(m, c.id);
      require(bool(code) == (screen && eligible && c.standaloneWritable()) &&
                  bool(guest) == (screen && eligible && c.emulatorWritable()),
              "Incompatible LCD writer selection");
      if (code && !m.dualBankRisk)
        require(be(View(code, 8), 4) == 0x43334f50, "NOR display writer placement");
      if (guest && (!code || !std::equal(guest, guest + 4096, code)))
        require(!contains(bytes, View(guest, 4096)), "D3FP-only display writer in bridge");
    }
  }
  // Include a check for any stray non-padded writer header as well.
  const uint8_t c3[] = {0, 0, 0, 32, 'C', '3', 'O', 'P'};
  require(contains(bytes, c3) == writable, "Unexpected RAM writer signature in " + label);
  std::cout << label << "  " << (writable ? "station with LCD" : "read-only DR34")
            << "  SHA-256 " << hash(bytes) << "\n";
}
}  // namespace
int main() {
  try {
    check("build/family/dct3_service.ino.bin", false);
    check("build/station/dct3_service.ino.bin", true);
  } catch (const std::exception& error) {
    std::cerr << error.what() << "\n";
    return 1;
  }
}
