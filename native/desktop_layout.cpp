// Flash geometry belongs to the receiver. Program boundaries belong to the image.
#include "skin.hpp"

namespace dct3::ui {
namespace {
std::string capacity(const Model& profile) {
  auto label = std::to_string(profile.mib) + " MiB";
  if (profile.mib == modelOf(profile.name).mib) label += " (stock)";
  return label;
}
}  // namespace

ProgramBounds FlashLayoutForm::bounds() const {
  auto address = [&](const std::string& text) {
    if (text.empty()) return 0u;
    auto n = number(text, 16);
    require(n >= Base && n < fitted->end(),
            "Enter a CPU address within " + range(Base, fitted->end()));
    return n;
  };
  ProgramBounds result{address(mcu), address(ppm), address(last)};
  if (result.end) ++result.end;
  result.validate(*fitted);
  return result;
}

void Desktop::layoutAction(Control id) {
  if (id == FlashLayout) {
    const auto& bounds = options.target.bounds;
    layoutForm = {&model(), bounds.mcu ? hex(bounds.mcu) : "",
                  bounds.ppm ? hex(bounds.ppm) : "", bounds.end ? hex(bounds.end - 1) : "",
                  options.target.custom};
    modal = Modal::FlashLayout;
    setFocus(FlashMcu);
    return;
  }
  if (modal != Modal::FlashLayout) return;
  const auto& stock = modelOf(model().name);
  auto& f = layoutForm;
  if (id == FlashCapacity) {
    std::vector<Item> sizes;
    int selected = 0;
    for (unsigned mib : {1u, 2u, 4u}) {
      auto variant = flashWindow(stock, mib, FlashMap::Direct);
      if (!variant) continue;
      if (mib == f.fitted->mib) selected = int(sizes.size());
      sizes.push_back({capacity(*variant), FlashCapacity, int(mib)});
    }
    popup(FlashCapacity, std::move(sizes), selected, 167);
  } else if (id == FlashA21 && f.fitted->mib == 4) {
    f.fitted = &configuredWindow(stock, 4, f.fitted->invertedA21() ? FlashMap::Direct
                                                                : FlashMap::Linear);
  } else if (id == FlashDefaults) {
    f = {&stock, {}, {}, {}, false};
    setFocus(FlashMcu);
  } else if (id == FlashFlat) {
    f.flat = !f.flat;
  } else if (id == FlashApply) {
    auto bounds = f.bounds();
    require(!f.flat || options.packageCode.empty(),
            "Open a flat image before selecting Custom.");
    if (f.fitted != &model()) {
      options.request.model = f.fitted;
      options.geometry = nullptr;
      options.allowIdentityChange = false;
      options.request.overwrite = false;
      source.clear();
      if (!activeBoard.empty()) {
        activeBoardBackup = latestVerifiedBackup(activeBoard, f.fitted);
        if (!activeBoardBackup.empty()) source = boardSnapshotReference(activeBoard, activeBoardBackup);
      }
      say(source.empty() ? "Flash window changed. Run Backup to capture the fitted NOR."
                         : "Using the latest backup for this flash window.", Blue);
    }
    options.target.bounds = bounds;
    options.target.custom = f.flat;
    rangePreset(0);
    advise();
    const auto& m = model();
    say("Flash layout  " + profileKey(m) + "    " + range(Base, m.end()) +
            "    Program " + range(bounds.first(), bounds.limit(m)) +
            (bounds.ppm ? "    PPM " + hex(bounds.ppm) : "    Automatic PPM"), Blue);
    dismiss();
    reviewSelectedIdentity();
  }
}

void Desktop::paintLayout(Canvas& c) {
  Skin p{c, *this};
  const auto& f = layoutForm;
  const auto& m = *f.fitted;
  Rect r{(w - 596) / 2, (h - 442) / 2, 596, 442};
  p.window(r, "Flash layout");
  const int x = r.x + 16, inner = r.w - 32, right = x + inner;
  auto note = [&](int y, const string& line, Color ink = Deep, Face font = Normal) {
    p.value({x + 11, y - 9, inner - 22, 18}, line, line, font, ink);
  };
  int y = r.y + 48;
  p.group({x, y, inner, 98}, string("Receiving handset   ") + m.name + "  " + m.product);
  p.word(x + 14, y + 30, "Fitted flash");
  p.combo({x + 147, y + 18, 167, 25}, FlashCapacity, capacity(m));
  p.choice(x + 343, y + 30, m.mib == 4 ? FlashA21 : Nil, "Inverted A21", m.invertedA21());
  note(y + 58, "CPU range   " + range(Base, m.end()) +
               (m.settings ? "      Stock settings size   " +
                                 std::to_string((m.end() - m.settings) / 1024) + " KiB"
                           : "      External EEPROM"), Navy, Fixed);
  note(y + 78, "Keep the physical phone selected when using firmware from another model.");
  y += 119;
  p.group({x, y, inner, 207}, "Program boundaries   (hex CPU addresses)");
  auto row = [&](int offset, Control id, const string& label, const string& value,
                 const string& hint, const string& help) {
    p.word(x + 14, y + offset, label);
    p.input({x + 147, y + offset - 12, 115, 24}, id, value, hint, true);
    p.word(x + 276, y + offset, help, Normal, Deep);
  };
  row(30, FlashMcu, "MCU start", f.mcu, hex(Base), "First byte of the program");
  row(62, FlashPpm, "PPM start", f.ppm, "Automatic", "Blank uses the installed PPM marker");
  row(94, FlashLast, "Program end", f.last, hex(m.preserve() - 1), "Last byte of PPM, inclusive");
  p.choice(x + 14, y + 127, FlashFlat, "Custom   (flat binary)", f.flat);
  p.word(x + 276, y + 127, "Two files use MCU then PPM", Normal, Deep);
  p.well({x + 10, y + 147, inner - 20, 49}, Silver);
  try {
    auto b = f.bounds();
    const auto end = b.limit(m);
    note(y + 161, b.ppm ? "MCU   " + range(b.first(), b.ppm) + "     PPM   " + range(b.ppm, end)
                        : "Program   " + range(b.first(), end) + "     PPM   Automatic", Navy, Fixed);
    if (end > m.preserve())
      note(y + 181, "Warning   The selected program reaches the handset settings area.", Red);
    else if (f.fitted != &model())
      note(y + 181, "Changing the flash window replaces Base with a matching backup, if available.");
    else
      note(y + 181, "These limits apply to MCU + PPM, MCU only and PPM only.");
  } catch (const Error& e) {
    note(y + 171, e.what(), Red);
  }
  const int by = r.y + r.h - 43;
  p.push({x, by, 127, 27}, FlashDefaults, "Restore defaults");
  p.push({right - 193, by, 92, 27}, FlashApply, "Apply");
  p.push({right - 92, by, 92, 27}, Cancel, "Cancel");
}

uint32_t Desktop::displayedPpm() const {
  const auto& bounds = options.target.bounds;
  if (bounds.ppm) return bounds.ppm;
  const auto& m = model();
  const auto split = marker ? marker : m.ppm[0];
  return split > bounds.first() && split < bounds.limit(m) ? split : 0;
}

void Desktop::paintMap(Canvas& c) {
  Skin p{c, *this};
  const auto& m = model();
  const auto& b = options.target.bounds;
  const auto ppm = displayedPpm(), end = b.limit(m);
  const int mapw = w - 189, mx = 12;
  p.well({mx - 2, 346, mapw + 4, 26});
  auto region = [&](int id, uint32_t lo, uint32_t hi, Color color, const string& name) {
    if (hi <= lo) return;
    int a = mx + int(uint64_t(lo - Base) * mapw / m.size());
    int z = mx + int(uint64_t(hi - Base) * mapw / m.size());
    if (a >= z) return;
    Rect r{a, 348, z - a, 22};
    bool pressed = p.reg(r, Region, id);
    p.fill(r, color);
    if (r.w < 3) return;
    p.frame(r, pressed ? Deep : White, pressed ? White : Shadow);
    string full = name + "   " + hex(lo);
    string shortName = name == "EEPROM" && r.w < 68 ? "EE" : name;
    if (c.measure(shortName, Bold) + 4 <= r.w)
      p.centre(r, c.measure(full, Bold) + 12 <= r.w ? full : shortName, Bold);
  };
  region(4, Base, b.first(), Light, "Keep");
  region(1, b.first(), ppm ? ppm : end, 0x99b6d9, ppm ? "MCU" : "Program");
  if (ppm) region(2, ppm, end, 0x95c7bb, "PPM");
  region(3, end, m.end(), 0xe2be83, end == m.settings ? "EEPROM" : "Keep");
  p.push({w - 169, 346, 52, 26}, Region, "All", 0);
  p.push({w - 110, 346, 90, 26}, FlashLayout, "Layout...");
  string detail = std::to_string(m.mib) + " MiB   " + range(Base, m.end());
  if (m.mib == 4) detail += m.invertedA21() ? "   A21 inv" : "   A21 direct";
  if (ppm)
    detail += "   PPM " + hex(ppm) + (b.ppm ? " (set)" : marker ? " (image)" : " (example)");
  detail += b.end ? "   End " + hex(end - 1)
            : m.settings ? "   EEPROM " + hex(m.settings) : "   External settings";
  p.value({9, 375, w - 217, 18}, detail, detail, Fixed, end > m.preserve() ? Red : Deep);
  p.value({w - 209, 375, 200, 18}, summary, summary, Bold, Navy);
}
}  // namespace dct3::ui
