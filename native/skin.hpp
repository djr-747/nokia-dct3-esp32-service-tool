#pragma once
#include "desktop.hpp"
#include <algorithm>

namespace dct3::ui {
using std::string;
constexpr Color Silver = 0xc0c0c0, White = 0xffffff, Light = 0xdddddd, Shadow = 0x808080,
                Deep = 0x404040, Black = 0x000000, Navy = 0x000080;
constexpr Face Normal = Face::Normal, Bold = Face::Bold, Fixed = Face::Fixed;
struct Skin {
  Canvas& c;
  Desktop& d;
  bool foreground = true;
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
    if (!foreground) return;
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
  void selectable(int x, int y, const string& s, Face face, Color ink, int row, bool active,
                  size_t origin = 0) {
    word(x, y, s, face, ink);
    auto [a, b] = std::minmax(d.anchor, d.extent);
    if (!active || row < a.row || row > b.row || a == b) return;
    auto visible = [&](size_t byte) { return std::clamp(byte, origin, origin + s.size()) - origin; };
    size_t first = row == a.row ? visible(a.byte) : 0;
    size_t end = row == b.row ? visible(b.byte) : s.size();
    int left = c.measure(s.substr(0, first), face);
    int width = c.measure(s.substr(0, end), face) - left;
    if (row < b.row) width += c.measure(" ", face);
    fill({x + left, y - 8, width, 16}, Navy);
    word(x + left, y, s.substr(first, end - first), face, White);
  }
  // A visual line can be wrapped or clipped. Keep the original value for
  // selection so a copied path or checksum is always usable.
  void value(Rect r, const string& shown, const string& original, Face face = Normal,
             Color ink = Black, int group = 0) {
    if (original.empty()) return;
    int index = int(d.textValues.size());
    d.textValues.push_back(original);
    reg(r, TextValue, index, group);
    const bool picked = d.focus == TextValue &&
                        (d.selectedDocument || (group == d.selectedGroup && d.selectedText == original));
    if (picked) fill(r, Navy);
    word(r.x + 3, r.y + r.h / 2, clipped(shown, r.w - 6, c, face), face, picked ? White : ink);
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
  std::vector<string> wrap(const string& text, int width, Face font) {
    if (text.find('\n') == string::npos && c.measure(text, font) <= width) return {text};
    std::vector<string> lines;
    size_t begin = 0;
    while (begin < text.size()) {
      size_t end = begin, space = string::npos;
      while (end < text.size() && text[end] != '\n') {
        auto next = following(text, end);
        if (end != begin && c.measure(text.substr(begin, next - begin), font) > width) {
          if (space != string::npos) end = space;
          break;
        }
        if (text[end] == ' ' && end > begin) space = end;
        end = next;
      }
      lines.push_back(text.substr(begin, end - begin));
      begin = end;
      if (begin < text.size() && (text[begin] == '\n' || text[begin] == ' ')) ++begin;
    }
    return lines;
  }
  void document(Rect r, const std::vector<Row>& paragraphs, std::span<const DiffRange> ranges = {});
  void window(Rect r, const string& caption) {
    fill({r.x + 4, r.y + 4, r.w, r.h}, Deep);
    raised(r);
    fill({r.x + 3, r.y + 3, r.w - 6, 23}, foreground ? Navy : Shadow);
    word(r.x + 10, r.y + 15, clipped(caption, r.w - 45, c, Bold), Bold, White);
    push({r.x + r.w - 23, r.y + 6, 17, 17}, Cancel, "x", -1);
  }
  bool active(Control id) const {
    if (id == Nil || !d.supports(id)) return false;
    if (id == Stop) return d.busy && !d.stopping;
    if (id == ReleasePower)
      return d.busy && d.powerPrompt == PowerPrompt::ReleaseAfterReset && !d.releasePower;
    return !d.busy || id == PageUp || id == PageDown || id == ScrollTrack ||
           id == DetailPageUp || id == DetailPageDown || id == DetailScrollTrack ||
           id == LogArea || id == StatusArea || id == TextValue;
  }
  bool reg(Rect r, Control id, int v = 0, int group = 0, Face font = Normal) {
    if (active(id)) d.controls.push_back({r, id, v, group, font});
    return foreground && id != Nil && d.down == id && d.downValue == v && r.has(d.mouseX, d.mouseY);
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
    if (id == PageDown || id == PageUp || id == DetailPageDown || id == DetailPageUp ||
        id == PortList)
      arrow(r, id == PageUp || id == DetailPageUp);
    else
      centre(r, text, Normal, active(id) ? ink : Shadow);
    if (d.focus == id && id != Nil && v != -1) focus(r.inset(4));
  }
  void combo(Rect r, Control id, const string& text) {
    well(r);
    reg(r, id);
    bool focus = id != Nil && d.focus == id && active(id);
    if (focus) fill({r.x + 3, r.y + 3, r.w - 25, r.h - 6}, Navy);
    word(r.x + 6, r.y + r.h / 2, clipped(text, r.w - 31, c, Normal), Normal, focus ? White : Black);
    Rect end{r.x + r.w - 20, r.y + 2, 18, r.h - 4};
    raised(end, d.down == id);
    arrow(end, false);
  }
  void input(Rect r, Control id, const string& text, const string& hint = "", bool mono = false,
             bool tail = true) {
    well(r);
    auto font = mono ? Fixed : Normal;
    reg(r, id, 0, 0, font);
    bool focus = id != Nil && d.focus == id && active(id);
    int y = r.y + r.h / 2;
    if (focus && id == ImageFile) {
      fill(r.inset(3), Navy);
      word(r.x + 5, y, clipped(text.empty() ? "Paste file paths or double-click to open" : text,
                                r.w - 10, c, font, tail), font, White);
    } else if (focus) {
      Rect inner = r.inset(3);
      c.clip(inner);
      const auto pos = std::min(text.size(), d.extent.byte);
      const int room = std::max(1, inner.w - 4);
      auto& first = d.inputStart;
      first = std::min(first, pos);
      if (c.measure(text, font) <= room) first = 0;
      else if (c.measure(text.substr(first, pos - first), font) > room) {
        const auto prefix = text.substr(0, pos);
        first = textPosition(c, prefix, font, c.measure(prefix, font) - room);
        if (c.measure(text.substr(first, pos - first), font) > room)
          first = following(text, first);
      }
      auto visible = text.substr(first);
      if (c.measure(visible, font) > room)
        visible.resize(following(visible, textPosition(c, visible, font, room)));
      selectable(r.x + 5, y, visible, font, Black, 0, true, first);
      if (d.anchor == d.extent) {
        int advance = c.measure(text.substr(first, pos - first), font);
        fill({r.x + 5 + advance, r.y + 4, 1, r.h - 8}, Black);
      }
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
  void scroll(int x, int y, int h, int count, int rows, int start, Control up = PageUp,
              Control down = PageDown, Control track = ScrollTrack) {
    push({x, y, 17, 17}, up, "");
    push({x, y + h - 17, 17, 17}, down, "");
    int space = h - 34;
    fill({x, y + 17, 17, space}, Light);
    if (count <= rows || space < 16) return;
    int height = std::max(12, space * rows / count),
        pos = (space - height) * start / (count - rows);
    reg({x, y + 17, 17, pos}, track, -rows);
    reg({x, y + 17 + pos + height, 17, space - height - pos}, track, rows);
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
      case StoreProfiles:
        for (int i = 0; i < 3; ++i) {
          int left = 2 + 7 * i, top = i == 1 ? 1 : 4;
          edge(left, top, 7, 22 - top, i == 0 ? Navy : i == 1 ? 0x008080 : 0x9b3030);
          box(left + 1, top + 3, 5, 2, White);
          box(left + 1, 17, 5, 1, 0xffdb62);
        }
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
    reg(r, ActiveBoard);
    const int tx = r.x + 9;
    const bool selected = !d.activeBoard.empty();
    const string caption = selected ? d.activeBoardModel + "  " + d.activeBoard : "Handset";
    const string state = !selected ? "Select handset..." :
                         d.activeBoardBackup.empty() ? "No verified backup" : "Verified backup";
    word(tx, r.y + 16, clipped(caption, r.w - 32, c, Bold), Bold, Pine);
    word(tx, r.y + 35, clipped(state, r.w - 32, c, Normal), Normal, Pine);
    arrow({r.x + r.w - 22, r.y + 14, 18, 22}, false);
    if (d.focus == ActiveBoard) focus(r.inset(4));
  }
};
}  // namespace dct3::ui
