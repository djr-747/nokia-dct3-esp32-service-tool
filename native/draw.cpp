// Shared classic desktop chrome. OS adapters supply the window, bitmap and
// text metrics. Control bounds are shared by the renderer and hit testing.
#include "desktop.hpp"
#include <algorithm>
#include <sstream>

namespace dct3::ui {
using std::string;
void Canvas::capture(const fs::path& name, int width, int height) {
  const unsigned row = (width * 3 + 3) & ~3u;
  Bytes bmp(54 + height * row, 0);
  auto put = [&](int p, unsigned v) {
    for (int i = 0; i < 4; ++i) bmp[p + i] = v >> (i * 8);
  };
  bmp[0] = 'B';
  bmp[1] = 'M';
  put(2, unsigned(bmp.size()));
  put(10, 54);
  put(14, 40);
  put(18, width);
  put(22, height);
  bmp[26] = 1;
  bmp[28] = 24;
  put(34, height * row);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      auto rgb = pixel(x, y);
      auto i = 54 + (height - 1 - y) * row + 3 * x;
      bmp[i] = rgb;
      bmp[i + 1] = rgb >> 8;
      bmp[i + 2] = rgb >> 16;
    }
  saveNew(name, bmp);
}
string clipped(const string& s, int width, Canvas& c, Face face, bool tail) {
  if (c.measure(s, face) <= width) return s;
  int room = width - c.measure("...", face);
  if (room <= 0) return "";
  size_t a = tail ? s.size() : 0;
  auto part = [&](size_t pos) { return tail ? s.substr(pos) : s.substr(0, pos); };
  while (tail ? a > 0 : a < s.size()) {
    auto b = tail ? previous(s, a) : following(s, a);
    if (c.measure(part(b), face) > room) break;
    a = b;
  }
  return tail ? "..." + part(a) : part(a) + "...";
}
namespace {
constexpr Color Silver = 0xc0c0c0, White = 0xffffff, Light = 0xdddddd, Shadow = 0x808080,
                Deep = 0x404040, Black = 0x000000, Navy = 0x000080, Red = 0x9c1111;
constexpr Face Normal = Face::Normal, Bold = Face::Bold, Fixed = Face::Fixed;
struct Skin {
  Canvas& c;
  Desktop& d;
  void fill(Rect r, Color col) {
    if (r.w > 0 && r.h > 0) c.fill(r, col);
  }
  void frame(Rect r, Color top, Color bottom) {
    fill({r.x, r.y, r.w, 1}, top);
    fill({r.x, r.y, 1, r.h}, top);
    fill({r.x + 1, r.y + r.h - 1, r.w - 1, 1}, bottom);
    fill({r.x + r.w - 1, r.y, 1, r.h}, bottom);
  }
  void well(Rect r, Color inside = White) {
    frame(r, Shadow, White);
    frame(r.inset(1), Black, Light);
    fill(r.inset(2), inside);
  }
  void raised(Rect r, bool down = false) {
    frame(r, down ? Black : White, down ? White : Black);
    frame(r.inset(1), down ? Shadow : Light, down ? Light : Shadow);
    fill(r.inset(2), Silver);
  }
  void focus(Rect r) {
    for (int i = 0; i < r.w; i += 2) {
      fill({r.x + i, r.y, 1, 1}, Black);
      fill({r.x + i, r.y + r.h - 1, 1, 1}, Black);
    }
    for (int i = 0; i < r.h; i += 2) {
      fill({r.x, r.y + i, 1, 1}, Black);
      fill({r.x + r.w - 1, r.y + i, 1, 1}, Black);
    }
  }
  void word(int x, int y, const string& s, Face face = Normal, Color col = Black) {
    c.text(x, y, s, face, col);
  }
  void selectable(int x, int y, const string& s, Face face, Color ink, int row, bool active) {
    word(x, y, s, face, ink);
    auto [a, b] = std::minmax(d.anchor, d.extent);
    if (!active || row < a.row || row > b.row || a == b) return;
    size_t first = row == a.row ? std::min(a.byte, s.size()) : 0;
    size_t end = row == b.row ? std::min(b.byte, s.size()) : s.size();
    int left = c.measure(s.substr(0, first), face);
    int width = c.measure(s.substr(0, end), face) - left;
    if (row < b.row) width += c.measure(" ", face);
    fill({x + left, y - 8, width, 16}, Navy);
    word(x + left, y, s.substr(first, end - first), face, White);
  }
  void centre(Rect r, const string& s, Face f = Normal, Color col = Black) {
    auto text = clipped(s, r.w - 4, c, f);
    word(r.x + (r.w - c.measure(text, f)) / 2, r.y + r.h / 2, text, f, col);
  }
  void group(Rect r, const string& s) {
    frame({r.x + 1, r.y + 1, r.w - 1, r.h - 1}, White, White);
    frame({r.x, r.y, r.w - 1, r.h - 1}, Shadow, Shadow);
    fill({r.x + 9, r.y - 7, c.measure(s, Bold) + 9, 16}, Silver);
    word(r.x + 13, r.y, s, Bold, Navy);
  }
  bool active(Control id) const {
    if (id == Nil) return false;
    if (id == Stop) return d.busy && !d.stopping;
    return !d.busy || id == PageUp || id == PageDown || id == ScrollTrack || id == LogArea ||
           id == StatusArea;
  }
  bool reg(Rect r, Control id, int v = 0) {
    if (active(id)) d.controls.push_back({r, id, v});
    return id != Nil && d.down == id && d.downValue == v && r.has(d.mouseX, d.mouseY);
  }
  void arrow(Rect r, bool up) {
    for (int i = 0; i < 4; ++i)
      fill({r.x + r.w / 2 - 3 + i, r.y + r.h / 2 + (up ? 1 - i : i - 2), 7 - 2 * i, 1}, Black);
  }
  void push(Rect r, Control id, const string& text, int v = 0, Color ink = Black) {
    bool pressed = reg(r, id, v);
    raised(r, pressed);
    if (pressed) {
      ++r.x;
      ++r.y;
    }
    if (!active(id)) {
      auto q = r;
      ++q.x;
      ++q.y;
      centre(q, text, Normal, White);
    }
    if (id == PageDown || id == PageUp || id == PortList)
      arrow(r, id == PageUp);
    else
      centre(r, text, Normal, active(id) ? ink : Shadow);
    if (d.focus == id && id != Nil) focus(r.inset(4));
  }
  void combo(Rect r, Control id, const string& text) {
    well(r);
    reg(r, id);
    bool focus = d.focus == id;
    if (focus) fill({r.x + 3, r.y + 3, r.w - 25, r.h - 6}, Navy);
    word(r.x + 6, r.y + r.h / 2, clipped(text, r.w - 31, c, Normal), Normal, focus ? White : Black);
    Rect end{r.x + r.w - 20, r.y + 2, 18, r.h - 4};
    raised(end, d.down == id);
    arrow(end, false);
  }
  void input(Rect r, Control id, const string& text, const string& hint = "", bool mono = false,
             bool tail = true) {
    well(r);
    reg(r, id);
    bool focus = d.focus == id;
    auto font = mono ? Fixed : Normal;
    int y = r.y + r.h / 2;
    if (focus) {
      Rect inner = r.inset(3);
      c.clip(inner);
      auto pos = std::min(text.size(), size_t(std::max(0, d.caret)));
      int advance = c.measure(text.substr(0, pos), font);
      int left = r.x + 5 - std::max(0, advance + 8 - r.w);
      if (d.selectedAll) fill({left - 1, r.y + 4, c.measure(text, font) + 2, r.h - 8}, Navy);
      word(left, y, text, font, d.selectedAll ? White : Black);
      if (!d.selectedAll) fill({left + advance, r.y + 4, 1, r.h - 8}, Black);
      c.unclip();
    } else if (text.empty())
      word(r.x + 5, y, clipped(hint, r.w - 10, c, Normal), Normal, Shadow);
    else
      word(r.x + 5, y, clipped(text, r.w - 10, c, font, tail), font);
  }
  void choice(int x, int cy, Control id, const string& s, bool yes, bool radio = false) {
    Rect r{x, cy - 7, 14, 14};
    reg({x, cy - 10, 19 + c.measure(s, Normal), 20}, id);
    if (radio) {
      for (int i = 0; i < 14; i++) {
        int dx = i == 0 || i == 13 ? 4 : i == 1 || i == 12 ? 2 : (i < 4 || i > 9) ? 1 : 0;
        fill({x + dx, cy - 7 + i, 14 - 2 * dx, 1}, i < 7 ? Shadow : White);
        if (i >= 2 && i < 12) fill({x + dx + 2, cy - 7 + i, 10 - 2 * dx, 1}, White);
        if (i == 1 || i == 12)
          fill({x + 4, cy - 7 + i, 6, 1}, i == 1 ? Black : Light);
        else if (i >= 2 && i < 12)
          fill({x + dx + 1, cy - 7 + i, 1, 1}, Black);
      }
      if (yes) {
        fill({x + 5, cy - 3, 4, 6}, Black);
        fill({x + 4, cy - 2, 6, 4}, Black);
      }
    } else {
      well(r);
      if (yes)
        for (int i = 0; i < 8; ++i) fill({x + 3 + i, cy + (i <= 2 ? i - 1 : 3 - i), 1, 3}, Black);
    }
    word(x + 19, cy, s, Normal, active(id) ? Black : Shadow);
    if (d.focus == id && id != Nil) focus({x + 17, cy - 9, c.measure(s, Normal) + 5, 18});
  }
  void scroll(int x, int y, int h, int count, int rows, int start) {
    push({x, y, 17, 17}, PageUp, "");
    push({x, y + h - 17, 17, 17}, PageDown, "");
    int space = h - 34;
    fill({x, y + 17, 17, space}, Light);
    if (count <= rows || space < 16) return;
    int height = std::max(12, space * rows / count),
        pos = (space - height) * start / (count - rows);
    reg({x, y + 17, 17, pos}, ScrollTrack, -rows);
    reg({x, y + 17 + pos + height, 17, space - height - pos}, ScrollTrack, rows);
    raised({x, y + 17 + pos, 17, height});
  }
  // Icons are drawn on a 24-pixel grid for sharp edges without external assets.
  void icon(Control id, int x, int y, bool disabled) {
    auto box = [&](int a, int b, int w, int h, Color color) {
      fill({x + a, y + b, w, h}, disabled ? (color == Black   ? Shadow
                                             : color == White ? White
                                                              : Light)
                                          : color);
    };
    auto edge = [&](int a, int b, int w, int h, Color color) {
      box(a, b, w, h, Black);
      box(a + 1, b + 1, w - 2, h - 2, color);
    };
    auto paper = [&](int a, int b) {
      edge(a, b, 14, 18, White);
      for (int j = 0; j < 4; ++j) box(a + 3, b + 4 + 3 * j, 8, 1, Navy);
    };
    auto disk = [&](int a, int b, Color col) {
      edge(a, b, 17, 17, col);
      edge(a + 3, b + 1, 10, 6, Light);
      box(a + 9, b + 2, 2, 4, Black);
      edge(a + 3, b + 9, 11, 8, White);
      box(a + 5, b + 11, 7, 1, Red);
      box(a + 5, b + 14, 6, 1, Shadow);
    };
    auto tick = [&](int a, int b) {
      for (int i = 0; i < 14; ++i) {
        int p = i < 5 ? i : 10 - i;
        box(a + i, b + p, 2, 4, Black);
        box(a + i, b + p, 1, 3, 0x00ba28);
      }
    };
    switch (id) {
      case Open:
        edge(1, 3, 10, 5, 0xffbc35);
        edge(1, 6, 20, 14, 0xffbc35);
        box(3, 5, 6, 3, 0xffbc35);
        box(4, 8, 15, 4, White);
        for (int i = 0; i < 11; ++i) {
          int a = 5 - i / 3;
          box(a, 10 + i, 19, 1, Black);
          if (i && i < 10) box(a + 1, 10 + i, 17, 1, i == 1 ? White : 0xffdf57);
        }
        break;
      case Add:
        paper(3, 2);
        box(14, 11, 5, 12, Black);
        box(10, 15, 13, 5, Black);
        box(15, 12, 3, 10, 0x00ac24);
        box(11, 16, 11, 3, 0x00ac24);
        break;
      case Inspect:
        paper(3, 1);
        edge(8, 9, 11, 10, 0x65d2e7);
        box(10, 11, 5, 2, White);
        box(10, 13, 2, 3, White);
        for (int i = 0; i < 6; ++i) box(16 + i, 16 + i, 3, 3, Black);
        break;
      case Identify:
        edge(7, 1, 3, 6, Shadow);
        edge(5, 5, 13, 18, 0x304ea7);
        edge(7, 7, 9, 7, 0xc1df99);
        for (int i = 0; i < 3; ++i)
          for (int j = 0; j < 3; ++j) box(7 + 3 * i, 15 + 2 * j, 2, 1, White);
        box(19, 5, 3, 3, Navy);
        box(19, 10, 3, 8, Navy);
        break;
      case Read:
      case Write: {
        bool read = id == Read;
        Color col = read ? 0x008c2b : 0xdd2900;
        int p = read ? 16 : 1;
        for (int i = 0; i < 6; ++i) {
          box(2 + 3 * i, p - 1, 2, 10, Black);
          box(2 + 3 * i, p - 1, 1, 10, Light);
        }
        edge(1, p, 20, 8, Deep);
        box(3, p + 2, 2, 2, White);
        box(10, read ? 0 : 9, 5, 13, Black);
        box(11, read ? 1 : 10, 3, 12, col);
        for (int i = 0; i < 7; ++i) {
          int q = read ? 7 + i : 15 - i;
          box(6 + i, q, 13 - 2 * i, 1, Black);
          if (i < 6) box(7 + i, q, 11 - 2 * i, 1, col);
        }
        break;
      }
      case Backup:
        disk(1, 1, Navy);
        disk(7, 7, 0x2555ce);
        break;
      case PlanIt:
        paper(5, 5);
        edge(2, 1, 17, 21, 0xce9554);
        paper(4, 3);
        edge(7, 0, 8, 5, Light);
        for (int j = 0; j < 3; ++j) box(6, 7 + j * 4, 2, 2, 0x00912b);
        break;
      case Verify:
        paper(2, 3);
        tick(8, 13);
        break;
      case Stop:
        for (int i = 0; i < 22; ++i) {
          int k = std::max({0, 6 - i, i - 15});
          box(1 + k, 1 + i, 22 - 2 * k, 1, Black);
          if (i > 0 && i < 21) box(2 + k, 1 + i, 20 - 2 * k, 1, 0xd51a00);
        }
        box(6, 10, 12, 4, White);
        break;
      default:
        break;
    }
  }
  void tool(Rect r, Control id, const string& name) {
    bool pressed = reg(r, id);
    raised(r, pressed);
    if (pressed) {
      ++r.x;
      ++r.y;
    }
    icon(id, r.x + r.w / 2 - 12, r.y + 5, !active(id));
    centre({r.x + 2, r.y + 31, r.w - 4, 18}, name, Normal, active(id) ? Black : Shadow);
    if (d.focus == id) focus(r.inset(4));
  }
  void panel(Rect r) {
    constexpr Color Pine = 0x233524, Green = 0xbac9a2;
    well(r, Green);
    reg(r, Profile);
    int tx = r.x + 12;
    word(tx, r.y + 16, string("NOKIA ") + d.model().name, Face::Large, Pine);
    string tail = d.model().product;
    tail += "   " + std::to_string(d.model().mib) + " MiB";
    word(tx, r.y + 36, tail, Fixed, Pine);
    for (int i = 0; i < 4; ++i)
      fill({r.x + r.w - 35 + i * 5, r.y + 24 - (4 + i * 3), 3, 4 + i * 3}, Pine);
    string side = d.emulated() ? "EMU" : "ESP";
    word(r.x + r.w - 36, r.y + 36, side, Bold, Pine);
  }
};
}  // namespace

void Desktop::paint(Canvas& c) {
  controls.clear();
  Skin p{c, *this};
  p.fill({0, 0, w, h}, Silver);
  const auto& m = model();
  bool emu = emulated();
  const string menus[] = {"File", "Phone", "Flash", "Tools", "Help"};
  for (int i = 0; i < 5; ++i) {
    Rect box{5 + i * 61, 1, 60, 21};
    p.reg(box, Menu, i);
    bool open = modal == Modal::Popup && owner == Menu && pop.x == 6 + i * 61;
    if (open) p.fill(box, Navy);
    p.centre(box, menus[i], Normal, open ? White : Black);
  }
  string heading = emu ? "D3FP/1     Emulator" : "ESP32     921600 8N1";
  p.word(w - c.measure(heading, Normal) - 12, 12, heading, Normal, Deep);
  p.frame({0, 23, w, 2}, Shadow, White);
  const Control tools[] = {Open, Add, Inspect, Identify, Read, Backup, PlanIt, Write, Verify, Stop};
  const string captions[] = {"Open",   "Add",  "Inspect", "ID",     "Read",
                             "Backup", "Plan", "Write",   "Verify", "Stop"};
  int x = 8;
  for (int i = 0; i < 10; ++i) {
    if (i == 3 || i == 6 || i == 9) {
      p.frame({x + 3, 30, 2, 48}, Shadow, White);
      x += 10;
    }
    p.tool({x, 29, 60, 51}, tools[i], captions[i]);
    x += 62;
  }
  p.panel({x + 3, 29, w - x - 12, 51});

  p.group({8, 93, w - 16, 77}, "Connection");
  p.word(20, 119, "Phone");
  p.combo({73, 106, 173, 25}, Phone, string(m.name) + "    " + m.product);
  p.word(263, 119, "Port");
  p.input({299, 106, w - 626, 25}, Port, port, "COM or /dev/ttyUSB", false, false);
  p.push({w - 327, 106, 20, 25}, PortList, "");
  p.push({w - 298, 106, 75, 25}, Refresh, emu ? "Detect" : "Refresh");
  p.push({w - 216, 106, 73, 25}, emu ? Profile : State, emu ? "Details" : "Check");
  p.push({w - 136, 106, 116, 25}, emu ? Resume : Profile, emu ? "Run emulator" : "Phone details");
  p.word(20, 149, "Start");
  p.choice(75, 149, Relay, "Charger relay", !emu && options.request.power == Power::Charger, true);
  p.choice(216, 149, Button, "Power button", !emu && options.request.power == Power::Button, true);
  p.choice(359, 149, Emulator, "Emulator", emu, true);
  bool display = m.panel != Panel::None;
  p.choice(w - 357, 149, display ? Lcd : Nil, "LCD + lights", lcd());
  if (emu)
    p.choice(w - 210, 149, Stay, "Stay in flash mode", options.stay);
  else
    p.word(w - 210, 149,
           options.request.power == Power::Charger ? "GPIO21     Relay board"
                                                   : "Battery     Relay off",
           Normal, Deep);

  p.group({8, 183, w - 16, 151}, "Flash files");
  const int left = 101;
  string names;
  for (auto& path : options.files) {
    if (!names.empty()) names += "  +  ";
    names += pathText(options.files.size() == 1 ? path : path.filename());
  }
  if (!options.packageCode.empty()) names += "   [PPM " + options.packageCode + "]";
  p.word(20, 209, "Flash file");
  p.input({left, 197, w - left - 174, 24}, ImageFile, names,
          "Open a full backup, MCU, PPM or custom .fls");
  p.push({w - 166, 197, 71, 24}, Open, "Open...");
  p.push({w - 89, 197, 69, 24}, Add, "Add...");
  p.word(20, 240, "Base");
  p.input({left, 228, w - left - 174, 24}, Source, source,
          emu ? "Write reads the emulator. Choose a base for offline tools."
              : "Full dump for planning or a backup folder for writing");
  p.push({w - 166, 228, 71, 24}, PickSource, "Browse...");
  p.push({w - 89, 228, 69, 24}, ClearBase, "Clear");
  p.word(20, 271, "Output");
  p.input({left, 259, w - left - 174, 24}, Output, output, "Automatic     dct3-output/");
  p.push({w - 166, 259, 71, 24}, PickOutput, "Browse...");
  p.push({w - 89, 259, 69, 24}, ClearOutput, "Reset");
  p.word(20, 309, "Write mode");
  p.combo({left, 296, 159, 25}, Mode, ScopeLabels[int(options.target.scope)]);
  p.word(278, 309, "Start");
  p.input({317, 296, 83, 25}, First, first, "", true);
  p.word(413, 309, "End");
  p.input({448, 296, 83, 25}, Last, last, "", true);
  p.choice(536, 309, Custom, "Custom", options.target.custom);
  p.choice(604, 309, FastWrite, "Fast", options.fast);
  p.choice(656, 309, VerifyFull, "Verify", options.verify);
  p.push({w - 152, 296, 132, 25}, Simulate, "Simulate    F6");

  // Model addresses are selectable presets. Prefer a marker in the actual
  // image over the release's suggested boundary.
  uint32_t ppm = marker ? marker : m.ppm[0];
  int mapw = w - 98, mx = 12;
  p.well({mx - 2, 346, mapw + 4, 26});
  auto region = [&](int id, uint32_t lo, uint32_t hi, Color color, string name) {
    int a = mx + int(uint64_t(lo - Base) * mapw / m.size()),
        b = mx + int(uint64_t(hi - Base) * mapw / m.size());
    Rect r{a, 348, b - a, 22};
    bool pressed = p.reg(r, Region, id);
    p.fill(r, color);
    p.frame(r, pressed ? Deep : White, pressed ? White : Shadow);
    string full = name + "   " + hex(lo);
    p.centre(r, c.measure(full, Bold) + 12 <= r.w ? full : (id == 3 && r.w < 68 ? "EE" : name),
             Bold);
  };
  region(1, Base, ppm, 0x99b6d9, "MCU");
  region(2, ppm, m.preserve(), 0x95c7bb, "PPM");
  if (m.settings) region(3, m.settings, m.end(), 0xe2be83, "EEPROM");
  p.push({w - 77, 346, 67, 26}, Region, "All", 0);
  string detail = range(Base, m.end()) + "     PPM " + hex(ppm) +
                  (marker ? " (image)" : " (example)") +
                  (m.settings ? "     EEPROM " + hex(m.settings) : "     External settings");
  p.word(12, 384, clipped(detail, w - 223, c, Fixed), Fixed, Deep);
  p.word(w - 206, 384, clipped(summary, 194, c, Bold), Bold, Navy);

  int bottom = h - 63;
  p.group({8, 408, w - 16, bottom - 408}, "Messages");
  const string hint = "Drag to select    Ctrl+C to copy";
  p.fill({108, 400, c.measure(hint, Face::Small) + 8, 16}, Silver);
  p.word(112, 408, hint, Face::Small, Deep);
  p.push({w - 163, 397, 84, 22}, SaveLog, "Save log...");
  p.push({w - 74, 397, 56, 22}, ClearLog, "Clear");
  Rect area{17, 423, w - 34, bottom - 432};
  p.well(area);
  p.reg({area.x + 6, area.y + 4, area.w - 27, area.h - 8}, LogArea);
  logRows = std::max(1, (area.h - 7) / LogHeight);
  int shown = std::min(int(log.size()), logRows);
  logFromEnd = std::clamp(logFromEnd, 0, int(log.size()) - shown);
  int begin = int(log.size()) - logFromEnd - shown;
  c.clip({area.x + 3, area.y + 3, area.w - 24, area.h - 6});
  for (int i = 0; i < shown; ++i) {
    auto& row = log[begin + i];
    p.selectable(area.x + 6, area.y + 12 + i * LogHeight, row.line, Fixed, row.color,
                 begin + i, focus == LogArea);
  }
  c.unclip();
  p.scroll(area.x + area.w - 19, area.y + 2, area.h - 4, int(log.size()), logRows, begin);
  Rect bar{9, h - 55, w - 77, 21};
  p.well(bar, Silver);
  int bars = (bar.w - 6) / 11;
  for (int i = 0; i < int(percent) * bars / 100; ++i)
    p.fill({bar.x + 3 + i * 11, bar.y + 3, 9, bar.h - 6}, Navy);
  p.centre({w - 67, h - 55, 59, 21}, std::to_string(percent) + "%", Bold);
  auto status = [&](int x, int width, int part, Color col = Black) {
    p.frame({x, h - 26, width, 22}, Shadow, White);
    p.reg({x + 6, h - 25, width - 12, 20}, StatusArea, part);
    auto text = statusText(part);
    p.selectable(x + 6, h - 15, clipped(text, width - 12, c, Normal), Normal, col, 0,
                 focus == StatusArea && statusPart == part && statusSnapshot == text);
  };
  status(5, w - 332, 0, lastResult == "Error" ? Red : Black);
  status(w - 324, 208, 1);
  status(w - 113, 108, 2, lastResult == "Error" ? Red : Navy);

  if (modal == Modal::Closed) return;
  // No click through to the programmer from a file picker or confirmation.
  controls.clear();
  auto window = [&](Rect r, const string& caption) {
    p.fill({r.x + 4, r.y + 4, r.w, r.h}, Deep);
    p.raised(r);
    p.fill({r.x + 3, r.y + 3, r.w - 6, 23}, Navy);
    p.word(r.x + 10, r.y + 15, clipped(caption, r.w - 45, c, Bold), Bold, White);
    p.push({r.x + r.w - 23, r.y + 6, 17, 17}, Cancel, "x");
  };
  if (modal == Modal::Popup) {
    int count = int(items.size());
    bool list = owner != Menu, scroll = count > visibleRows;
    p.fill({pop.x + 3, pop.y + 3, pop.w, pop.h}, Deep);
    if (list)
      p.well(pop);
    else
      p.raised(pop);
    for (int j = 0; j < visibleRows && j + top < count; ++j) {
      auto& item = items[j + top];
      bool picked = j + top == highlight;
      Rect r{pop.x + 3, pop.y + 3 + 22 * j, pop.w - 6 - (scroll ? 18 : 0), 22};
      p.reg(r, Choice, j + top);
      if (picked) p.fill(r, Navy);
      p.word(r.x + 6, r.y + 11, clipped(item.title, r.w - 10, c, Normal), Normal,
             picked ? White : Black);
    }
    if (scroll) p.scroll(pop.x + pop.w - 20, pop.y + 3, pop.h - 6, count, visibleRows, top);
    return;
  }
  if (modal == Modal::Browser) {
    int width = std::min(w - 48, 726), height = std::min(h - 46, 502);
    Rect dialog{(w - width) / 2, (h - height) / 2, width, height};
    int x = dialog.x + 13, y = dialog.y + 36, inner = width - 26;
    window(dialog, title);
    p.word(x, y + 12, "Folder");
    p.well({x + 58, y, inner - 131, 24});
    p.word(x + 64, y + 12, clipped(pathText(folder), inner - 146, c, Normal, true));
    p.push({x + inner - 65, y, 65, 24}, UpOne, "Up");
    Rect list{x, y + 33, inner, height - 181};
    p.well(list);
    visibleRows = (list.h - 6) / 20;
    int count = int(entries.size());
    top = std::clamp(top, 0, std::max(0, count - visibleRows));
    for (int j = 0; j < visibleRows && top + j < count; ++j) {
      int idx = top + j;
      auto& f = entries[idx];
      Rect r{list.x + 3, list.y + 3 + 20 * j, list.w - 23, 20};
      p.reg(r, FileItem, idx);
      bool picked = idx == highlight;
      if (picked) p.fill(r, Navy);
      int a = r.x + 6, b = r.y + 4;
      if (f.dir) {
        p.fill({a, b, 7, 3}, 0xb07700);
        p.fill({a, b + 2, 15, 10}, 0xffd669);
        p.frame({a, b + 2, 15, 10}, 0xb07700, Deep);
      } else {
        p.fill({a + 2, b - 1, 10, 14}, White);
        p.frame({a + 2, b - 1, 10, 14}, Shadow, Deep);
        p.fill({a + 4, b + 3, 5, 1}, Navy);
      }
      p.word(a + 23, r.y + 10, clipped(f.name, r.w - 35, c, Normal), Normal,
             picked ? White : Black);
    }
    p.scroll(list.x + list.w - 19, list.y + 2, list.h - 4, count, visibleRows, top);
    y = list.y + list.h + 10;
    p.word(x, y + 12, "Name");
    p.input({x + 58, y, inner - 58, 25}, PathInput, browserText, "File or full path");
    p.word(x, y + 49, clipped(error, inner, c, Normal), Normal, Red);
    p.push({x, y + 65, 132, 26}, NewFolder, "New folder");
    if (eepromInput(owner) || owner == EepInputBrowse || owner == PickOutput ||
        owner == PickSource || owner == Package || owner == ProvBaseBrowse)
      p.push({x + 140, y + 65, 132, 26}, Folder, "Use folder");
    p.push({x + inner - 195, y + 65, 92, 26}, SelectPath,
           owner == SaveLog      ? "Save"
           : owner == PickOutput ? "Choose"
                                 : "Open");
    p.push({x + inner - 94, y + 65, 94, 26}, Cancel, "Cancel");
    return;
  }
  if (modal == Modal::Provision) {
    int width = std::min(w - 48, 720), height = std::min(h - 44, 500);
    Rect dialog{(w - width) / 2, (h - height) / 2, width, height};
    window(dialog, "Provision / identity image");
    int x = dialog.x + 18, right = dialog.x + width - 18;
    int inputX = x + 118, inputW = right - inputX;
    int y = dialog.y + 44;
    auto row = [&](const string& label, Control id, const string& value,
                   const string& hint, bool mono = false, Control browse = Nil) {
      p.word(x, y + 12, label);
      int w = inputW - (browse != Nil ? 80 : 0);
      p.input({inputX, y, w, 24}, id, value, hint, mono);
      if (browse != Nil) p.push({right - 72, y, 72, 24}, browse, "Browse...");
      y += 34;
    };
    row("Base image", ProvBase, provisionForm.base,
        "Existing image or backup; optional", false, ProvBaseBrowse);
    row("MCU", ProvMcu, provisionForm.mcu, "MCU binary", false, ProvMcuBrowse);
    row("PPM", ProvPpm, provisionForm.ppm, "PPM binary", false, ProvPpmBrowse);
    row("Virgin EEPROM", ProvEeprom, provisionForm.eeprom, "Virgin EEPROM", false,
        ProvEepromBrowse);
    row("IMEI", ProvImei, provisionForm.imei, "15 digits", true);
    p.word(x, y + 12, "COBBA");
    p.input({inputX, y, inputW - 104, 24}, ProvCobba, provisionForm.cobba,
            "8 hex digits; blank reads live", true);
    p.push({right - 96, y, 96, 24}, ProvReadCobba, "Read COBBA");
    y += 34;
    p.word(x, y + 12, "Security code");
    p.input({inputX, y, 120, 24}, ProvSeccode, provisionForm.seccode, "12345", true);
    y += 34;
    row("Device serial", ProvSerial, provisionForm.serial, "9 chars A-Z/0-9; blank preserves", true);
    p.word(x, y + 12, "Output");
    p.input({inputX, y, inputW, 24}, ProvOutput, provisionForm.output,
            "Automatic dct3-output/");
    y += 34;
    p.push({x, y, 150, 24}, ProvReadIdentity, "Read identity");
    p.choice(x + 165, y + 12, ProvFbus, "Use FBUS", provisionForm.fbus);
    y += 34;
    p.word(x, y + 10,
           clipped("Use Base OR MCU/PPM/EEPROM. Read identity fills IMEI, COBBA, security code and serial.",
                   right - x, c, Normal),
           Normal, Deep);
    p.word(x, y + 28,
           clipped(options.request.power == Power::Button
                       ? "Read identity uses MBUS/FBUS on the powered phone. Read COBBA uses battery at ARMED."
                       : "Read identity uses MBUS/FBUS on the powered phone. Read COBBA uses the charger relay.",
                   right - x, c, Normal),
           Normal, Deep);
    p.word(x, y + 46,
           clipped("Builds the image, then opens the normal write review and readback verification.",
                   right - x, c, Normal),
           Normal, Deep);
    int by = dialog.y + height - 38;
    p.push({x, by, 230, 27}, ProvBuild, "Build image & review write", 0, Red);
    p.push({right - 94, by, 94, 27}, Cancel, "Cancel");
    return;
  }
  if (modal == Modal::EepromProvision) {
    int width = std::min(w - 48, 620), height = std::min(h - 44, 450);
    Rect dialog{(w - width) / 2, (h - height) / 2, width, height};
    window(dialog, "Provision external EEPROM offline");
    int x = dialog.x + 18, right = dialog.x + width - 18;
    int inputX = x + 118, inputW = right - inputX;
    int y = dialog.y + 44;
    auto row = [&](const string& label, Control id, const string& value,
                   const string& hint, bool mono = true, Control browse = Nil) {
      p.word(x, y + 12, label);
      int w = inputW - (browse != Nil ? 80 : 0);
      p.input({inputX, y, w, 24}, id, value, hint, mono);
      if (browse != Nil) p.push({right - 72, y, 72, 24}, browse, "Browse...");
      y += 34;
    };
    row("EEPROM image", EepInput, eepromForm.input,
        "Binary image or paired backup folder", false, EepInputBrowse);
    row("IMEI", EepImei, eepromForm.imei, "15 digits");
    p.word(x, y + 12, "COBBA");
    p.input({inputX, y, inputW - 104, 24}, EepCobba, eepromForm.cobba, "8 hex digits", true);
    p.push({right - 96, y, 96, 24}, EepReadCobba, "Read COBBA");
    y += 34;
    row("Security code", EepSeccode, eepromForm.seccode, "12345");
    row("Flash CRC", EepFlashCrc, eepromForm.flashCrc, "Optional 8 hex digits");
    row("Output", EepOutput, eepromForm.output, "Automatic dct3-output/", false);
    p.push({x, y, 150, 24}, EepReadIdentity, "Read identity");
    p.choice(x + 165, y + 12, EepFbus, "Use FBUS", eepromForm.fbus);
    y += 34;
    p.word(x, y + 10,
           clipped("Read identity uses MBUS/FBUS on the powered phone. Read COBBA uses the charger relay.",
                   right - x, c, Normal),
           Normal, Deep);
    p.word(x, y + 26,
           clipped("Read identity fills IMEI, COBBA, security code and Flash CRC. The input EEPROM is preserved.",
                   right - x, c, Normal),
           Normal, Deep);
    int by = dialog.y + height - 38;
    p.push({x, by, 210, 27}, EepBuild, "Build EEPROM file", 0, Red);
    p.push({right - 94, by, 94, 27}, Cancel, "Cancel");
    return;
  }
  if (modal == Modal::Service) {
    int width = std::min(w - 48, 620), height = std::min(h - 44, 380);
    Rect dialog{(w - width) / 2, (h - height) / 2, width, height};
    window(dialog, "Service / identity (MBUS / FBUS)");
    int x = dialog.x + 18, right = dialog.x + width - 18;
    int inputX = x + 118, inputW = right - inputX;
    int y = dialog.y + 44;
    auto row = [&](const string& label, Control id, const string& value,
                   const string& hint, bool mono = true) {
      p.word(x, y + 12, label);
      p.input({inputX, y, inputW, 24}, id, value, hint, mono);
      y += 34;
    };
    row("IMEI", SvcImei, serviceForm.imei, "15 digits");
    p.word(x, y + 12, "COBBA");
    p.input({inputX, y, inputW - 104, 24}, SvcCobba, serviceForm.cobba,
            "Optional 8 hex digits (auto from B4 MSID)", true);
    p.push({right - 96, y, 96, 24}, SvcReadCobba, "Read COBBA");
    y += 34;
    row("MSID", SvcMsid, serviceForm.msid, "Optional 13-byte hex override");
    row("Flash CRC", SvcFlashCrc, serviceForm.flashCrc, "Optional 4-byte hex override");
    p.choice(x, y + 8, SvcSimlock, "SIMlock (BA)", serviceForm.simlock);
    p.choice(x + 165, y + 8, SvcVerifyOnly, "Verify only", serviceForm.verifyOnly);
    p.choice(x + 320, y + 8, SvcFbus, "Use FBUS", serviceForm.fbus);
    y += 32;
    p.choice(x, y + 8, SvcReset, "Reset settings (65/08)", serviceForm.resetSettings);
    y += 32;
    p.word(x, y + 8,
           clipped("Uses the selected port and power. Write sends B6/B8/BA, verifies 66/CC and writes CD/01.",
                   right - x, c, Normal),
           Normal, Deep);
    p.word(x, y + 26,
           clipped(options.request.power == Power::Button
                       ? "Read COBBA uses the battery. Press power at ARMED."
                       : "Read COBBA uses the charger relay. Remove the battery first.",
                   right - x, c, Normal),
           Normal, Deep);
    string svcHint =
        "COBBA and flash seed auto-derive from the handset's full B4 MSID; "
        "the fields above are optional overrides. Reset is optional.";
    p.word(x, y + 44,
           clipped(svcHint, right - x, c, Normal),
           Normal, Deep);
    int by = dialog.y + height - 38;
    p.push({x, by, 138, 27}, SvcRead, "Read identity");
    p.push({x + 146, by, 156, 27}, SvcWrite, "Write / verify identity", 0, Red);
    p.push({right - 94, by, 94, 27}, Cancel, "Cancel");
    return;
  }
  std::vector<string> lines;
  std::istringstream stream(body);
  string line;
  int width = std::min(707, w - 48);
  while (std::getline(stream, line)) lines.push_back(line);
  int height = std::min(h - 44, 101 + 20 * int(lines.size()));
  Rect dialog{(w - width) / 2, (h - height) / 2, width, height};
  window(dialog, title);
  int y = dialog.y + 48;
  for (auto& text : lines) {
    bool warning = text.starts_with("WARNING");
    auto font = warning ? Bold : text.size() == 64 ? Fixed : Normal;
    p.word(dialog.x + 19, y, clipped(text, width - 38, c, font), font, warning ? Red : Black);
    y += 20;
  }
  y = dialog.y + height - 41;
  if (modal == Modal::Question) {
    if (checksumQuestion) {
      p.push({dialog.x + 15, y, 205, 27}, ChecksumFix, "Fix checksums & review", 0, Red);
      p.push({dialog.x + 228, y, 150, 27}, ChecksumContinue, "Write anyway", 0, Red);
    } else
      p.push({dialog.x + 15, y, approved.request.overwrite ? 205 : 149, 27}, Confirm,
             approved.command == "eeprom" ? "Restore external EEPROM"
             : approved.request.overwrite ? "Overwrite EEPROM" : "Write flash", 0, Red);
  }
  p.push({dialog.x + width - 113, y, 97, 27}, Cancel, modal == Modal::Question ? "Cancel" : "OK");
}
}  // namespace dct3::ui
