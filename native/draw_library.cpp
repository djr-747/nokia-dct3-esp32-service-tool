#include "skin.hpp"

namespace dct3::ui {
namespace {
using Kind = LibraryKind;
using Style = FieldStyle;

void drawTree(Skin& p, Rect pane) {
  auto& d = p.d;
  p.well(pane);
  constexpr int rowH = 20;
  d.treeRows = std::max(1, (pane.h - 8) / rowH);
  const int count = int(d.treeVisible.size());
  d.treeTop = std::clamp(d.treeTop, 0, std::max(0, count - d.treeRows));
  for (int j = 0; j < d.treeRows && d.treeTop + j < count; ++j) {
    const int index = d.treeVisible[d.treeTop + j];
    const auto& node = d.treeNodes[index];
    Rect row{pane.x + 3, pane.y + 4 + rowH * j, pane.w - 24, rowH};
    p.reg(row, TreeRow, index);
    const bool selected = index == d.treeSel;
    const bool active = node.kind == Kind::Board && node.owner == d.activeBoard;
    const Color ink = selected ? White : Black;
    if (selected) p.fill(row, Navy);
    int base = row.x + 6;
    for (int level = 1; level <= node.depth; ++level) {
      int offset = base + (level - 1) * 15 + 4;
      for (int y = row.y + 1; y < row.y + rowH; y += 4)
        p.fill({offset, y, 1, 2}, Shadow);
      if (level == node.depth)
        for (int x = 0; x < 11; x += 4) p.fill({offset + x, row.y + 10, 2, 1}, Shadow);
    }
    const int indent = base + node.depth * 15;
    if (node.hasChildren()) {
      Rect box{indent, row.y + 5, 9, 9};
      p.reg(box.inset(-3), TreeToggle, index);
      p.fill(box, White);
      p.frame(box, Deep, Shadow);
      p.fill({box.x + 2, box.y + 4, 5, 1}, Black);
      if (!node.expanded) p.fill({box.x + 4, box.y + 2, 1, 5}, Black);
    }
    const int x = indent + 14, y = row.y + 10;
    if (node.kind == Kind::Board || node.kind == Kind::Recovery) {
      p.fill({x + 2, y - 8, 11, 17}, node.recovery ? 0xae6525 : 0x304ea7);
      p.frame({x + 2, y - 8, 11, 17}, Black, Deep);
      p.fill({x + 4, y - 6, 7, 5}, 0xc1df99);
      for (int k = 0; k < 3; ++k)
        for (int j = 0; j < 3; ++j) p.fill({x + 4 + k * 2, y + 1 + j * 2, 1, 1}, White);
    } else if (node.kind == Kind::Snapshot) {
      p.fill({x, y - 6, 14, 14}, node.verifiedBase ? 0x008060 : Navy);
      p.frame({x, y - 6, 14, 14}, Black, Deep);
      p.fill({x + 3, y - 5, 7, 4}, Light);
      p.fill({x + 2, y + 1, 10, 6}, White);
      p.fill({x + 3, y + 3, 8, 1}, Shadow);
    } else if (node.hasChildren() || node.kind == Kind::Root) {
      p.fill({x, y - 6, 7, 3}, 0xb07700);
      p.fill({x, y - 4, 15, 10}, 0xffd669);
      p.frame({x, y - 4, 15, 10}, 0xb07700, Deep);
      if (node.expanded) p.fill({x + 1, y - 2, 13, 1}, White);
    } else {
      p.fill({x + 2, y - 7, 11, 15}, White);
      p.frame({x + 2, y - 7, 11, 15}, Deep, Shadow);
      for (int k = 0; k < 3; ++k) p.fill({x + 4, y - 4 + k * 3, 7, 1}, Navy);
    }
    const auto font = active ? Bold : Normal;
    p.word(x + 20, y, clipped(node.label, row.x + row.w - (x + 23), p.c, font), font, ink);
  }
  p.scroll(pane.x + pane.w - 19, pane.y + 2, pane.h - 4, count, d.treeRows, d.treeTop);
}

void drawProperties(Skin& p, Rect box, const ProfileNode& node) {
  auto& d = p.d;
  p.well(box);
  const int x = box.x + 6, width = box.w - 31;
  const int labelWidth = std::clamp(width / 3, 120, 155);
  const int valueWidth = width - labelWidth;
  const int top = box.y + 57;
  constexpr int rowHeight = 22;
  d.treeDetailRect = box;
  d.treeDetailRows = std::max(1, (box.h - 62) / rowHeight);
  p.fill({box.x + 2, box.y + 2, box.w - 4, 48}, 0xe6ebf3);
  p.fill({box.x + 2, box.y + 50, box.w - 4, 1}, 0x95a9c6);
  p.value({x + 3, box.y + 5, width, 23}, node.title, node.title, Bold, Navy);
  p.value({x + 3, box.y + 26, width, 20}, node.subtitle, node.subtitle, Normal, Deep);

  // Every visual row points back to a complete property. Long checksums and
  // paths wrap without adding line breaks to the clipboard.
  struct Line {
    const ProfileField* field;
    string label, text;
    bool first;
  };
  std::vector<Line> lines;
  for (const auto& f : node.fields) {
    bool span = f.label.empty();
    const auto font = f.style == Style::Code ? Fixed : f.style == Style::Section ? Bold : Normal;
    const auto labels = p.wrap(f.label, labelWidth - 12, Normal);
    const auto values = p.wrap(f.value, (span ? width : valueWidth) - 12, font);
    for (size_t i = 0; i < std::max(labels.size(), values.size()); ++i)
      lines.push_back({&f, i < labels.size() ? labels[i] : "",
                       i < values.size() ? values[i] : "", i == 0});
  }
  d.treeDetailLines = int(lines.size());
  d.treeDetailTop = std::clamp(d.treeDetailTop, 0, std::max(0, d.treeDetailLines - d.treeDetailRows));
  for (int j = 0; j < d.treeDetailRows && j + d.treeDetailTop < int(lines.size()); ++j) {
    const auto& line = lines[j + d.treeDetailTop];
    const auto& f = *line.field;
    const int y = top + rowHeight * j;
    if (f.style == Style::Section) {
      p.fill({x, y, width, rowHeight}, 0xececec);
      p.word(x + 6, y + 11, line.text, Bold, Navy);
      continue;
    }
    if (line.first && j) p.fill({x, y, width, 1}, 0xe6e6e6);
    int offset = f.label.empty() ? 0 : labelWidth;
    if (offset) {
      p.word(x + 6, y + 11, line.label, Normal, Deep);
      p.fill({x + offset - 3, y, 1, rowHeight}, 0xe6e6e6);
    }
    Rect row{x + offset + 1, y + 1, width - offset - 3, rowHeight - 2};
    if (f.style == Style::Link) {
      p.reg(row, TreeLink, f.target);
      p.word(row.x + 3, y + 11, line.text, Normal, 0x0000aa);
      p.fill({row.x + 3, y + 18, p.c.measure(line.text, Normal), 1}, 0x0000aa);
    } else {
      Color ink = f.style == Style::Verified ? 0x006026 : f.style == Style::Caution ? 0x854300 : Black;
      p.value(row, line.text, f.value, f.style == Style::Code ? Fixed : Normal, ink,
              int(line.field - node.fields.data()) + 1);
    }
  }
  if (d.treeDetailLines > d.treeDetailRows)
    p.scroll(box.x + box.w - 19, top, box.h - 60, d.treeDetailLines, d.treeDetailRows,
             d.treeDetailTop, DetailPageUp, DetailPageDown, DetailScrollTrack);
}
}  // namespace

Rect Desktop::libraryRect() const {
  const int width = std::min(w - 28, 1120), height = std::min(h - 28, 800);
  return {(w - width) / 2, (h - height) / 2, width, height};
}
void Desktop::paintLibrary(Canvas& c) {
  Skin p{c, *this, foreground(Modal::Profiles)};
  const auto dialog = libraryRect();
  const int width = dialog.w, height = dialog.h;
  p.window(dialog, "Handset library");
  const int x = dialog.x + 12, y = dialog.y + 27, inner = width - 24;
  constexpr const char* names[] = {"File", "Handset", "Snapshot", "Recipe", "View"};
  for (int i = 0; i < int(std::size(names)); ++i) {
    const auto r = menuBox(i, true);
    const bool open = modal == Modal::Popup && owner == Menu && menuIndex == i;
    p.reg(r, Menu, i);
    if (open) p.fill(r, Navy);
    p.centre(r, names[i], Normal, open ? White : Black);
  }
  p.frame({dialog.x + 4, y + 24, width - 8, 2}, Shadow, White);
  const auto active = activeBoard.empty() ? "No active handset" :
                                          "Active    " + activeBoardModel + "    " + activeBoard;
  p.word(x + inner - c.measure(active, Bold) - 2, y + 13, active, Bold, Navy);

  const int paneTop = y + 34, paneHeight = height - 139;
  const int treeWidth = std::clamp(inner * 36 / 100, 274, 364);
  drawTree(p, {x, paneTop, treeWidth, paneHeight});
  if (treeSel >= 0 && treeSel < int(treeNodes.size()))
    drawProperties(p, {x + treeWidth + 9, paneTop, inner - treeWidth - 9, paneHeight},
                   treeNodes[treeSel]);

  int left = x;
  const int bottom = paneTop + paneHeight + 10;
  for (const auto& action : libraryActions()) {
    int button = std::max(76, c.measure(action.title, Normal) + 22);
    p.push({left, bottom, button, 27}, action.id, action.title, action.v);
    left += button + 6;
  }
  p.push({x + inner - 88, bottom, 88, 27}, busy ? Stop : Cancel, busy ? "Stop" : "Close");
  p.frame({x, bottom + 37, inner, 21}, Shadow, White);
  const auto hint = busy ? progress : !libraryStatus.empty() ? libraryStatus
                                                             : "Select a value and press Ctrl+C to copy";
  const int leftWidth = inner - 327;
  const auto shown = clipped(storePathText, leftWidth - 14, c, Normal, true);
  p.value({x + 3, bottom + 39, leftWidth - 6, 17}, shown, storePathText, Normal, Deep);
  p.frame({x + leftWidth, bottom + 39, 2, 17}, Shadow, White);
  p.value({x + leftWidth + 6, bottom + 39, 315, 17}, hint, hint, Normal, Deep);
}
}  // namespace dct3::ui
