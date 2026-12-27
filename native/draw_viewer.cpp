#include "skin.hpp"

namespace dct3::ui {
namespace {
string formatRange(const DiffRange& range) {
  return "0x" + hex(range.start, 6) + "..0x" + hex(range.start + range.length - 1, 6) + "   " +
         std::to_string(range.length) + " bytes   " + range.label;
}

// In narrow windows keep the ASCII column by grouping hex bytes into pairs.
string groupedHex(const string& line) {
  const size_t end = line.find(" |");
  if (end == string::npos) return line;
  string result = line.substr(2, 8);
  size_t position = 10;
  for (int pair = 0; pair < 8; ++pair) {
    if (pair) result += ' ';
    result += line.substr(position, 2) + line.substr(position + 3, 2);
    position += pair == 3 ? 7 : 6;
  }
  return result + line.substr(end);
}
}  // namespace

string Desktop::documentText() const {
  string all = messageText;
  const auto* diff = modal == Modal::MemoryDiff ? &memoryDiff :
                     modal == Modal::MemoryEdit && memoryEditPreviewed ? &memoryEditResult.diff :
                     nullptr;
  if (diff)
    for (const auto& range : diff->ranges) all += "\n" + formatRange(range);
  return all;
}

void Skin::document(Rect r, const std::vector<Row>& paragraphs, std::span<const DiffRange> ranges) {
  struct Line {
    const Row* row;
    string visual;
  };
  std::vector<Line> lines;
  string text;
  for (const auto& row : paragraphs) {
    if (!text.empty()) text += '\n';
    text += row.line;
    for (auto& visual : wrap(row.line, r.w - 44, row.face))
      lines.push_back({&row, std::move(visual)});
  }
  if (d.messageText != text) {
    d.messageText = std::move(text);
    d.messageTop = 0;
  }
  well(r);
  constexpr int height = 18;
  d.messageLines = int(lines.size() + ranges.size());
  d.messageRows = std::max(1, (r.h - 10) / height);
  d.messageTop = std::clamp(d.messageTop, 0, std::max(0, d.messageLines - d.messageRows));
  const bool scrollable = d.messageLines > d.messageRows;
  for (int j = 0; j < d.messageRows && j + d.messageTop < d.messageLines; ++j) {
    const size_t index = size_t(j + d.messageTop);
    Rect row{r.x + 6, r.y + 5 + j * height, r.w - (scrollable ? 32 : 12), height};
    if (index < lines.size()) {
      const auto& line = lines[index];
      value(row, line.visual, line.row->line, line.row->face, line.row->color,
            int(line.row - paragraphs.data()) + 1);
    } else {
      // A comparison may contain thousands of ranges. Format only visible rows.
      const auto formatted = formatRange(ranges[index - lines.size()]);
      value(row, formatted, formatted, Fixed);
    }
  }
  if (scrollable)
    scroll(r.x + r.w - 19, r.y + 2, r.h - 4, d.messageLines, d.messageRows, d.messageTop);
}

void Desktop::paintViewer(Canvas& c, Modal page) {
  Skin p{c, *this, foreground(page)};
  if (page == Modal::MemoryView) {
    const int width = std::min(w - 20, 1120), height = std::min(h - 24, 820);
    Rect dialog{(w - width) / 2, (h - height) / 2, width, height};
    p.window(dialog, "Snapshot viewer - " + memoryTitle);
    const int x = dialog.x + 12, inner = width - 24;
    int y = dialog.y + 33;
    p.value({x, y, inner, 20}, memoryView.summary, memoryView.summary, Bold, Navy);
    y += 24;
    if (!memoryView.warnings.empty()) {
      string warnings;
      for (const auto& line : memoryView.warnings) {
        if (!warnings.empty()) warnings += '\n';
        warnings += line;
      }
      p.value({x, y, inner, 20}, memoryView.warnings.front(), warnings, Normal, Red);
      y += 23;
    }
    const int bottom = dialog.y + height - 79;
    const int charWidth = std::max(1, c.measure("0", Fixed));
    const int leftW = std::clamp(inner - 8 - 36 - 68 * charWidth, 200, 314);
    Rect fields{x, y, leftW, bottom - y};
    memoryHexRect = {x + leftW + 8, y, inner - leftW - 8, bottom - y};
    const auto& bytes = memoryHexRect;
    p.well(fields);
    p.well(bytes);
    memoryRows = std::max(1, (fields.h - 8) / 19);
    const int count = int(memoryFields.size());
    memoryTop = std::clamp(memoryTop, 0, std::max(0, count - memoryRows));
    for (int j = 0; j < memoryRows && memoryTop + j < count; ++j) {
      int index = memoryTop + j;
      const auto& f = memoryFields[index];
      Rect row{fields.x + 3, fields.y + 4 + j * 19, fields.w - 24, 19};
      p.reg(row, MemoryRow, index);
      const bool selected = index == memorySel;
      if (selected) p.fill(row, Navy);
      const bool first = !index || memoryFieldSections[index] != memoryFieldSections[index - 1];
      p.word(row.x + 5, row.y + 10, clipped(f.name, row.w - 8, c, Normal), Normal,
             selected ? White : first ? Navy : Black);
    }
    p.scroll(fields.x + fields.w - 19, fields.y + 2, fields.h - 4, count, memoryRows, memoryTop);
    const int available = (bytes.w - 35) / charWidth;
    const int columns = available >= 67 ? 16 : 8;
    const int rows = std::max(1, (bytes.h - 10) / 16);
    if (columns != memoryColumns || rows != memoryHexRows) {
      memoryColumns = columns;
      memoryHexRows = rows;
      scrollHex(0);
    }
    const auto* selected = memorySel >= 0 && memorySel < count ? &memoryFields[memorySel] : nullptr;
    for (size_t j = 0; j < memoryHexLines.size(); ++j) {
      const auto& text = memoryHexLines[j];
      const auto line = memoryColumns == 16 && int(text.size()) > available ? groupedHex(text) : text;
      const auto lineStart = memoryHexStart + uint32_t(j * memoryColumns);
      Rect row{bytes.x + 5, bytes.y + 5 + int(j * 16), bytes.w - 29, 16};
      if (selected && selected->start < lineStart + memoryColumns &&
          selected->start + std::max(1u, selected->length) > lineStart)
        p.fill(row, 0xcfe0ff);
      p.value(row, line, text, Fixed);
    }
    p.scroll(bytes.x + bytes.w - 19, bytes.y + 2, bytes.h - 4,
             int((memoryData.size() + memoryColumns - 1) / memoryColumns), rows,
             int(memoryHexStart / memoryColumns), DetailPageUp, DetailPageDown, DetailScrollTrack);
    if (selected) {
      const auto label = memoryFieldSections[memorySel] + "  /  " + selected->name;
      p.value({x, bottom + 5, inner - 108, 20}, label, label, Bold, Navy);
      p.value({x, bottom + 25, inner - 108, 20}, selected->value, selected->value, Fixed);
      string detail = selected->origin;
      if (!selected->checksum.empty()) detail += "    " + selected->checksum;
      if (!selected->note.empty()) detail += "    " + selected->note;
      p.value({x, bottom + 45, inner - 108, 20}, detail, detail, Normal, Deep);
    }
    p.push({x + inner - 94, bottom + 36, 94, 27}, Cancel, "Close");
    return;
  }
  if (page == Modal::MemoryEdit) {
    int width = std::min(w - 48, 760), height = std::min(h - 44, 590);
    Rect dialog{(w - width) / 2, (h - height) / 2, width, height};
    p.window(dialog, memoryTitle);
    int x = dialog.x + 18, right = dialog.x + width - 18;
    int inputX = x + 118, inputW = right - inputX;
    int y = dialog.y + 44;
    auto row = [&](const string& label, Control id, const string& value,
                   const string& hint, bool mono = true) {
      p.word(x, y + 12, label);
      p.input({inputX, y, inputW, 24}, id, value, hint, mono);
      y += 31;
    };
    row("IMEI", MemoryEditImei, memoryEditForm.imei, "15 digits");
    row("Original IMEI", MemoryEditOriginalImei, memoryEditForm.originalImei, "Optional 15 digits");
    row("Security code", MemoryEditSeccode, memoryEditForm.seccode, "Five digits");
    row("Device serial", MemoryEditSerial, memoryEditForm.serial, "Optional 9 uppercase A-Z/0-9");
    row("COBBA", MemoryEditCobba, memoryEditForm.cobba, "8 hex digits; from board profile");
    row("MSID", MemoryEditMsid, memoryEditForm.msid, "Optional 13-byte override");
    row("Flash CRC", MemoryEditFlashCrc, memoryEditForm.flashCrc, "Optional explicit flash seed");
    row("SIMlock slot", MemoryEditSimlock, memoryEditForm.simlockSlot,
        "Optional INDEX:48-hex-chars (24-byte pair slot)");
    p.choice(x, y + 10, MemoryEditClearCounter, "Clear security counter",
             memoryEditForm.clearCounter);
    p.choice(x + 230, y + 10, MemoryEditFixSimlock, "Set SIMlock canonical open",
             memoryEditForm.fixSimlock);
    y += 30;
    Rect preview{x, y, right - x, dialog.y + height - 76 - y};
    p.group(preview, "Preview");
    std::vector<Row> rows;
    if (!memoryEditError.empty()) rows.push_back({memoryEditError, Red});
    else if (!memoryEditPreviewed)
      rows.push_back({"Choose Preview changes to check the copy before saving.", Deep});
    else {
      rows.push_back({memoryEditResult.diff.summary, Navy, Bold});
      for (const auto& warning : memoryEditResult.warnings) rows.push_back({warning, Red});
      for (const auto& change : memoryEditResult.changes) rows.push_back({change, Black});
      for (const auto& delta : memoryEditResult.diff.identityDelta) rows.push_back({delta, Black});
      if (!memoryEditResult.diff.ranges.empty()) rows.push_back({"Changed byte ranges", Navy, Bold});
    }
    p.document(preview.inset(8), rows, memoryEditPreviewed ?
               std::span<const DiffRange>(memoryEditResult.diff.ranges) : std::span<const DiffRange>{});
    int by = dialog.y + height - 38;
    p.push({x, by, 147, 27}, MemoryEditPreview, "Preview changes");
    p.push({x + 155, by, 170, 27}, memoryEditPreviewed ? MemoryEditSave : Nil, "Save as snapshot");
    p.push({right - 94, by, 94, 27}, Cancel, "Cancel");
    return;
  }
  const int width = std::min(w - 36, 908), height = std::min(h - 36, 670);
  Rect dialog{(w - width) / 2, (h - height) / 2, width, height};
  const bool identity = page == Modal::IdentityDiff;
  p.window(dialog, identity ? "Compare identity revisions" : "Compare snapshots");
  std::vector<Row> rows;
  if (identity) {
    rows.push_back({identityDiffTitle, Navy, Bold});
    rows.push_back({identityDiff.summary, Black});
    auto fields = [&](const std::vector<IdentityFieldDiff>& list) {
      for (const auto& f : list) {
        const auto before = f.before.empty() ? "(unset)" : f.before;
        const auto after = f.after.empty() ? "(unset)" : f.after;
        string line = f.name + "    " + before + (f.changed ? "   ->   " + after : "");
        rows.push_back({line, f.changed ? Red : Deep, Fixed});
      }
    };
    rows.push_back({"Identity fields", Navy, Bold});
    fields(identityDiff.fields);
    rows.push_back({"Field sources", Navy, Bold});
    fields(identityDiff.provenance);
  } else {
    rows.push_back({memoryTitle, Navy, Bold});
    rows.push_back({memoryDiff.summary, Black});
    if (!memoryDiff.storedSettings.empty()) rows.push_back({memoryDiff.storedSettings, Navy, Bold});
    if (!memoryDiff.identityDelta.empty()) rows.push_back({"Identity changes", Navy, Bold});
    for (const auto& delta : memoryDiff.identityDelta) rows.push_back({delta, Black});
    if (!memoryDiff.recipeNotes.empty()) rows.push_back({"Recipe expectations", Navy, Bold});
    for (const auto& note : memoryDiff.recipeNotes) rows.push_back({note, Deep});
    rows.push_back({"Changed byte ranges", Navy, Bold});
  }
  p.document({dialog.x + 13, dialog.y + 37, width - 26, height - 86}, rows,
             identity ? std::span<const DiffRange>{} : std::span<const DiffRange>(memoryDiff.ranges));
  p.word(dialog.x + 15, dialog.y + height - 24, "Select a line to copy it. Ctrl+A selects the full comparison.",
         Normal, Deep);
  p.push({dialog.x + width - 106, dialog.y + height - 38, 94, 27}, Cancel, "Close");
}
}  // namespace dct3::ui
