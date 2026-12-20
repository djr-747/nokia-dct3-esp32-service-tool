// Optional local corpus check. No package data is distributed with the host.
// Compare against the original records independently of the variant slicer.
#include "core.hpp"
#include <algorithm>
#include <cctype>
#include <iostream>
#include <map>
using namespace dct3;
int main(int argc, char** argv) {
  try {
    require(argc > 1, "Supply one or more combined DCT3 0B releases");
    size_t choices = 0;
    for (int i = 1; i < argc; ++i) {
      fs::path file = argv[i];
      auto raw = readFile(file);
      auto records = unpack(raw);
      auto menu = readFiascoFolder(file);
      require(menu.packages.size() > 1, "Expected multiple variants");
      const Model* model = nullptr;
      for (const auto& item : models)
        if (item.product == menu.packages[0].product) {
          model = &item;
          break;
        }
      require(model, "No profile for this release");
      std::string key;
      std::map<std::string, std::vector<const Span*>> byCode;
      for (const auto& record : records) {
        if (record.start == Base)
          key.clear();
        else if (record.data.size() >= 44 && be(record.data) == 0x50504d00) {
          key.clear();
          for (unsigned p = 40; p < 43 && std::isalnum(record.data[p]); ++p)
            key += char(record.data[p]);
          require(!key.empty() && !byCode.contains(key), "Non-unique PPM");
        }
        require(record.start >= Base && record.end() <= model->end(), "Address out of bounds");
        byCode[key].push_back(&record);
      }
      require(byCode.size() == menu.packages.size() + 1 && byCode.contains(""), "Release count");
      auto fill = [](Bytes& dest, const auto& spans) {
        for (auto* r : spans)
          std::copy(r->data.begin(), r->data.end(), dest.begin() + (r->start - Base));
      };
      Bytes common(model->size(), 0xff);
      fill(common, byCode.at(""));
      for (auto& p : menu.packages) {
        Bytes reference = common;
        fill(reference, byCode.at(p.pack));
        auto selected = selectEmbedded(raw, p.pack);
        identical(reference, assemble(*model, {selected}));
        Bytes current = reference;
        std::fill(current.begin() + (model->preserve() - Base), current.end(), 0x5a);
        auto target = compose(*model, current, {selected}, {});
        require(!changesSettings(*model, current, target), "Changed settings in Program mode");
        identical(current, target);
        ++choices;
      }
      std::cout << model->name << " " << menu.packages[0].version << "  " << menu.packages.size()
                << " languages  " << records.size() << " checked records" << std::endl;
    }
    std::cout << "PASS " << choices << " byte-exact MCU/PPM assemblies and EEPROM checks\n";
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
