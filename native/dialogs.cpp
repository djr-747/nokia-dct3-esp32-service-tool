#include "desktop.hpp"
#include <algorithm>
#include <cctype>

namespace dct3::ui {
void Desktop::dismiss() {
  if (modal == Modal::Popup || modal == Modal::Info) {
    const bool popup = modal == Modal::Popup;
    if (popup) {
      pendingSubmenu = -1;
      parentMenu.reset();
      menuIndex = -1;
    }
    modal = popup ? popupReturn : infoReturn;
    if (popup) owner = Nil;
    auto next = popup ? popupFocus : infoFocus;
    if (next == TextValue) next = modal == Modal::Profiles ? TreeRow : Nil;
    setFocus(next);
    return;
  }
  if (modal == Modal::Question) {
    if (question == Question::BatteryRead) return finishBatteryPrompt(false);
    if (question == Question::DeleteIdentity) {
      question = Question::Write;
      pendingDeletion = {};
      modal = Modal::Profiles;
      setFocus(TreeRow);
      return;
    }
    if (question == Question::PostCheck) {
      progress = "Ready";
      lastResult = "Done";
      say("Post-boot check skipped", 0x006026);
    } else {
      progress = question == Question::Checksum ? "Checksum review cancelled"
                 : question == Question::Identity ? "Identity mismatch cancelled"
                                    : "Write cancelled";
      lastResult = "Idle";
    }
    approved = Options{};
    identityReview = {};
    if (question == Question::Service) {
      question = Question::Write;
      modal = Modal::Service;
      setFocus(SvcWrite);
      return;
    }
  }
  question = Question::Write;
  postCheckOwner.clear();
  auto parent = Modal::Closed;
  Control next = Nil;
  if (modal == Modal::Browser) {
    parent = browserReturn;
    next = browserFocus == TextValue ? Nil : browserFocus;
  } else if (modal == Modal::MemoryView || modal == Modal::MemoryEdit ||
             modal == Modal::MemoryDiff || modal == Modal::IdentityDiff ||
             modal == Modal::TreeHandset || modal == Modal::IdentityEdit ||
             modal == Modal::BindRecovery) {
    parent = Modal::Profiles;
    next = TreeRow;
    memoryEditPreviewed = false;
  }
  modal = parent;
  owner = Nil;
  error.clear();
  setFocus(next);
}
void Desktop::alert(const std::string& caption, const std::string& message) {
  if (modal == Modal::Question) dismiss();
  if (modal != Modal::Info) {
    infoReturn = modal;
    infoFocus = focus;
  }
  modal = Modal::Info;
  title = caption;
  body = message;
  setFocus(Nil);
}
void Desktop::scrollDetail(int v) {
  if (modal == Modal::MemoryView) return scrollHex(v);
  if (modal != Modal::Profiles) return;
  treeDetailTop = std::clamp(treeDetailTop + v, 0,
                             std::max(0, treeDetailLines - treeDetailRows));
  dirty = true;
}
void Desktop::selectScroll(int v) {
  if (modal == Modal::MemoryView) {
    if (memoryHexRect.has(mouseX, mouseY)) return scrollHex(v);
    memoryTop = std::clamp(memoryTop + v, 0, std::max(0, int(memoryFields.size()) - memoryRows));
  } else if (showsText()) {
    messageTop = std::clamp(messageTop + v, 0, std::max(0, messageLines - messageRows));
  } else if (modal == Modal::Profiles) {
    if (treeDetailRect.w > 0 && treeDetailRect.h > 0 &&
        treeDetailRect.has(mouseX, mouseY)) {
      scrollDetail(v);
      return;
    }
    int n = int(treeVisible.size());
    treeTop = std::clamp(treeTop + v, 0, std::max(0, n - treeRows));
  } else if (modal == Modal::Popup || modal == Modal::Browser) {
    int n = modal == Modal::Popup ? int(items.size()) : int(entries.size());
    top = std::clamp(top + v, 0, std::max(0, n - visibleRows));
  } else if (modal == Modal::Closed)
    logFromEnd = std::max(0, logFromEnd - v);
  dirty = true;
}
void Desktop::wheel(int direction) {
  if (!textMenu) selectScroll(direction * 3);
}
Hit Desktop::hit(int x, int y) const {
  for (auto it = controls.rbegin(); it != controls.rend(); ++it)
    if (it->box.has(x, y)) return *it;
  return {{0, 0, 0, 0}, Nil};
}
void Desktop::mouse(Canvas& canvas, int x, int y) {
  if (mouseX == x && mouseY == y) return;
  mouseX = x;
  mouseY = y;
  if (textMenu) {
    int row = textMenu->itemAt(x, y);
    if (row != textMenu->selected) {
      textMenu->selected = row;
      dirty = true;
    }
    return;
  }
  if (down == LogArea || down == StatusArea) extendText(canvas, x, y);
  if (down == focus && editing(down)) {
    anchor.byte = dragOrigin;
    extent.byte = inputPosition(canvas, x);
    dirty = true;
    return;
  }
  auto what = hit(x, y);
  if (modal == Modal::Popup) {
    pendingSubmenu = -1;
    if (owner == Menu && what.id == Choice && what.v >= 0 && what.v < int(items.size()) &&
        items[what.v].enabled && submenu(items[what.v].id)) {
      pendingSubmenu = what.v;
      submenuAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(240);
    }
    if (what.id == Menu && what.v != menuIndex)
      chooseMenu(what.v);
    else if (what.id == ParentChoice && parentMenu && what.v != parentMenu->selected) {
      restoreParentMenu();
      highlight = what.v;
    } else if (what.id == Choice && !picking() && highlight != what.v) {
      highlight = what.v;
      dirty = true;
    }
  }
  if (down != Nil) dirty = true;
}
void Desktop::press(Canvas& canvas, int x, int y, bool twice) {
  mouse(canvas, x, y);
  pendingSubmenu = -1;
  if (textMenu) {
    int row = textMenu->itemAt(x, y);
    textMenu.reset();
    down = Nil;
    dirty = true;
    if (row >= 0) clipboard(ClipboardAction(row));
    return;
  }
  Hit c = hit(x, y);
  if (modal == Modal::Popup) {
    if (c.id == Nil) {
      if (!picking()) dismiss();
      return;
    }
    if (c.id == Menu) {
      if (c.v == menuIndex) dismiss();
      else chooseMenu(c.v);
      return;
    }
    if (c.id == ParentChoice) {
      restoreParentMenu();
      highlight = c.v;
      if (!submenu(items.at(c.v).id)) perform(Choice, c.v);
      return;
    }
    if (c.id == Choice && picking()) {
      highlight = c.v;
      setFocus(Choice);
      if (twice) perform(Choice, c.v);
      return;
    }
  }
  if (c.id == TextValue && c.v >= 0 && c.v < int(textValues.size())) {
    setFocus(TextValue);
    selectedText = textValues[c.v];
    selectedGroup = c.group;
    return;
  }
  if (c.id == LogArea || c.id == StatusArea) {
    setFocus(c.id);
    textBox = c.box;
    if (focus == StatusArea) {
      statusPart = c.v;
      statusSnapshot = statusText(c.v);
    }
    extendText(canvas, x, y);
    anchor = extent;
    if (twice) {
      anchor.byte = 0;
      extent.byte = focus == StatusArea ? statusSnapshot.size()
                    : log.empty()      ? 0
                                       : log[extent.row].line.size();
    } else
      down = c.id;
    return;
  }
  if (busy && c.id != Stop && c.id != ReleasePower && c.id != PageUp &&
      c.id != PageDown && c.id != ScrollTrack)
    return;
  if (c.id == ImageFile) {
    if (twice) perform(Open);
    else setFocus(ImageFile);
    return;
  }
  if (twice && c.id == TreeRow) {
    openTreeItem(c.v);
    return;
  }
  if (twice && c.id == FileItem) {
    perform(FileItem, c.v);
    perform(SelectPath);
    return;
  }
  if (editing(c.id)) {
    const bool selected = focus == c.id;
    if (!selected || twice) setFocus(c.id);
    if (twice) return;
    textBox = c.box;
    dragFont = c.font;
    dragOrigin = inputPosition(canvas, x);
    if (selected) anchor.byte = extent.byte = dragOrigin;
    down = c.id;
    dirty = true;
    return;
  }
  if (modal == Modal::Closed) setFocus(Nil);
  else if (c.id != Nil && c.id != PageUp && c.id != PageDown && c.id != ScrollTrack &&
           c.id != DetailPageUp && c.id != DetailPageDown && c.id != DetailScrollTrack &&
           c.id != Choice && c.id != FileItem)
    setFocus(c.id);
  down = c.id;
  downValue = c.v;
  dirty = true;
}
void Desktop::release(Canvas& canvas, int x, int y) {
  if (down == focus && editing(down)) {
    if (x != mouseX || y != mouseY) mouse(canvas, x, y);
    down = Nil;
    dirty = true;
    return;
  }
  if (down == LogArea || down == StatusArea) {
    if (x != mouseX || y != mouseY) extendText(canvas, x, y);
    if (down == StatusArea && anchor == extent) {
      anchor.byte = 0;
      extent.byte = statusSnapshot.size();
    }
    down = Nil;
    dirty = true;
    return;
  }
  auto what = hit(x, y);
  bool action = down != Nil && down == what.id && what.v == downValue;
  down = Nil;
  dirty = true;
  if (action) perform(what.id, what.v);
}
void Desktop::key(Key k, const std::string& s, bool ctrl, bool shift, bool alt) {
  dirty = true;
  pendingSubmenu = -1;
  if (textMenu) return textMenuKey(k);
  if (!busy && (modal == Modal::Closed || modal == Modal::Profiles)) {
    if (k == Key::F10) return chooseMenu(0);
    if (alt && s.size() == 1) {
      std::string_view keys = modal == Modal::Closed ? "fpath" : "fhsrv";
      auto index = keys.find(lower(s));
      if (index != std::string_view::npos) return chooseMenu(int(index));
    }
  }
  if (k == Key::Escape) {
    if (parentMenu && modal == Modal::Popup)
      restoreParentMenu();
    else if (busy)
      perform(Stop);
    else if (modal != Modal::Closed)
      dismiss();
    else
      setFocus(Nil);
    return;
  }
  if (focus == LogArea && modal == Modal::Closed && (k == Key::Home || k == Key::End)) {
    setFocus(LogArea);
    logFromEnd = k == Key::Home ? std::max(0, int(log.size()) - logRows) : 0;
    return;
  }
  if (ctrl && lower(s) == "a" && !editing(focus) && modal != Modal::Closed) {
    setFocus(Nil);
    selectedDocument = true;
    const auto all = copyText();
    setFocus(TextValue);
    selectedDocument = true;
    selectedText = all;
    return;
  }
  if (ctrl && lower(s) == "a" && modal == Modal::Closed) {
    if (focus == StatusArea) {
      anchor.byte = 0;
      extent.byte = statusSnapshot.size();
      return;
    }
    if (focus == TextValue || focus == ImageFile) return;
    if ((focus == LogArea || focus == Nil) && !log.empty()) {
      setFocus(LogArea);
      extent = {int(log.size()) - 1, log.back().line.size()};
      return;
    }
  }
  if (busy) {
    if (powerPrompt == PowerPrompt::ReleaseAfterReset) {
      // A held Enter from the write review must not drop the supply.
      if (k == Key::Tab) setFocus(ReleasePower);
      else if (focus == ReleasePower && (k == Key::Enter || k == Key::Space))
        perform(ReleasePower);
      return;
    }
    if (modal == Modal::Passthrough) {
      if (k == Key::Enter || k == Key::Space) perform(Stop);
      return;
    }
    if (k == Key::PgUp || k == Key::PgDn) selectScroll(k == Key::PgUp ? -logRows : logRows);
    return;
  }
  if (showsText() && (k == Key::PgUp || k == Key::PgDn ||
                      (!editing(focus) && (k == Key::Up || k == Key::Down ||
                                          k == Key::Home || k == Key::End)))) {
    selectScroll(k == Key::Up ? -1 : k == Key::Down ? 1 :
                 k == Key::Home ? -messageLines : k == Key::End ? messageLines :
                 k == Key::PgUp ? -messageRows : messageRows);
    return;
  }
  if (modal == Modal::MemoryView) {
    if (ctrl && k == Key::Home) scrollHex(-int(memoryData.size()));
    else if (ctrl && k == Key::End) scrollHex(int(memoryData.size()));
    else if (ctrl && (k == Key::PgDn || k == Key::PgUp))
      scrollHex(k == Key::PgDn ? memoryHexRows : -memoryHexRows);
    else if (k == Key::Up) memorySelectField(memorySel - 1);
    else if (k == Key::Down) memorySelectField(memorySel + 1);
    else if (k == Key::PgUp) memorySelectField(memorySel - std::max(1, memoryRows - 1));
    else if (k == Key::PgDn) memorySelectField(memorySel + std::max(1, memoryRows - 1));
    else if (k == Key::Home) memorySelectField(0);
    else if (k == Key::End) memorySelectField(int(memoryFields.size()) - 1);
    else if (k == Key::Tab) advanceFocus(shift);
    else if (k == Key::Enter && focus == Cancel) dismiss();
    return;
  }
  if (modal == Modal::Profiles) {
    if (ctrl && lower(s) == "n") perform(TreeAddHandset);
    else if (ctrl && lower(s) == "i") perform(TreeImportBundle);
    else if (ctrl && lower(s) == "e") {
      for (const auto& item : libraryMenu(0))
        if (item.id == TreeExportBundle && item.enabled) perform(item.id);
    } else if (k == Key::Tab) advanceFocus(shift);
    else if (k == Key::F5) perform(TreeRefresh);
    else if (k == Key::DeleteKey && focus == TreeRow) perform(TreeDeleteIdentity);
    else if (k == Key::Up) moveTree(-1);
    else if (k == Key::Down) moveTree(1);
    else if (k == Key::PgUp) moveTree(-1, true);
    else if (k == Key::PgDn) moveTree(1, true);
    else if (k == Key::Home && !treeVisible.empty()) selectTreeNode(treeVisible.front());
    else if (k == Key::End && !treeVisible.empty()) selectTreeNode(treeVisible.back());
    else if (treeSel >= 0 && treeSel < int(treeNodes.size())) {
      const auto& n = treeNodes[treeSel];
      if (k == Key::Left) {
        if (n.hasChildren() && n.expanded) toggleTree(treeSel);
        else if (n.parent >= 0) selectTreeNode(n.parent);
      } else if (k == Key::Right && n.hasChildren()) {
        if (n.expanded) selectTreeNode(n.children.front());
        else toggleTree(treeSel);
      } else if (k == Key::Enter || k == Key::Space) {
        if (focus == TreeRow || focus == Nil) openTreeItem(treeSel);
        else if (focus != TextValue) {
          for (const auto& a : libraryActions())
            if (focus == a.id) return perform(a.id, a.v);
          if (focus == Cancel) perform(Cancel);
        }
      }
    }
    return;
  }
  if (modal != Modal::Closed && modal != Modal::Browser && modal != Modal::Popup) {
    if (k == Key::Tab) {
      advanceFocus(shift);
      return;
    }
    if (k == Key::Enter || (k == Key::Space && !editing(focus))) {
      if (focus == TextValue) return;
      if (focus != Nil && !editing(focus)) {
        perform(focus);
        return;
      }
      if (k == Key::Space) return;
      switch (modal) {
        case Modal::Passthrough: perform(BridgeStart); break;
        case Modal::FlashLayout: perform(FlashApply); break;
        case Modal::Provision: perform(ProvBuild); break;
        case Modal::InFlashEeprom: perform(InFlashBuild); break;
        case Modal::EepromProvision: perform(EepBuild); break;
        case Modal::Service: perform(SvcRead); break;
        case Modal::TreeHandset: perform(ThImport); break;
        case Modal::IdentityEdit: perform(IdSave); break;
        case Modal::BindRecovery: perform(BindSave); break;
        case Modal::MemoryEdit: perform(MemoryEditPreview); break;
        default: perform(Cancel); break;
      }
    } else if (ctrl && lower(s) == "a") setFocus(focus);
    else if (!s.empty() && !ctrl && !alt) paste(s);
    else editKey(k, shift);
    return;
  }
  if (modal == Modal::Browser || modal == Modal::Popup) {
    bool menu = modal == Modal::Popup;
    if (menu && menuIndex >= 0 && (k == Key::Left || k == Key::Right)) {
      if (parentMenu && k == Key::Left) restoreParentMenu();
      else if (owner == Menu && k == Key::Right && submenu(items.at(highlight).id))
        perform(Choice, highlight);
      else chooseMenu((menuIndex + (k == Key::Right ? 1 : 4)) % 5);
      return;
    }
    if (picking() && k == Key::Tab) {
      setFocus(focus == Cancel ? Choice : Cancel);
      return;
    }
    if (k == Key::Enter) {
      if (menu)
        perform(focus == Cancel ? Cancel : Choice, highlight);
      else if (focus == Cancel || focus == Folder || focus == NewFolder || focus == UpOne)
        perform(focus);
      else
        perform(SelectPath);
      return;
    }
    if (k == Key::Up || k == Key::Down || k == Key::PgUp || k == Key::PgDn ||
        (menu && (k == Key::Home || k == Key::End))) {
      int n = menu ? int(items.size()) : int(entries.size());
      if (!n) return;
      int delta = k == Key::Up     ? -1
                  : k == Key::Down ? 1
                  : k == Key::PgUp ? -visibleRows
                  : k == Key::PgDn ? visibleRows
                  : k == Key::Home ? -n
                                   : n;
      if (menu && owner == Menu && (k == Key::Up || k == Key::Down)) {
        for (int i = 0; i < n; ++i) {
          highlight = (highlight + delta + n) % n;
          if (items[highlight].enabled) break;
        }
      } else highlight = std::clamp(highlight + delta, 0, n - 1);
      top = std::clamp(top, std::max(0, highlight - visibleRows + 1), highlight);
      if (!menu) {
        perform(FileItem, highlight);
        setFocus(PathInput);
      }
      return;
    }
    if (menu) {
      if (!s.empty()) {
        for (size_t i = 1; i <= items.size(); ++i) {
          int ix = (highlight + int(i)) % int(items.size());
          if (items[ix].enabled && lower(items[ix].title).starts_with(lower(s))) {
            highlight = ix;
            top = std::max(0, highlight - visibleRows + 1);
            break;
          }
        }
      }
      return;
    }
    if (alt && k == Key::Left) {
      perform(UpOne);
      return;
    }
  }
  if (ctrl && lower(s) == "a") {
    setFocus(focus);
    return;
  }
  if (ctrl && lower(s) == "l" && modal == Modal::Closed) {
    perform(StoreProfiles);
    return;
  }
  if (ctrl && lower(s) == "o" && modal == Modal::Closed) {
    perform(Open);
    return;
  }
  if (ctrl && lower(s) == "s" && modal == Modal::Closed) {
    perform(SaveLog);
    return;
  }
  if (ctrl || alt) return;
  if (k == Key::Tab) {
    advanceFocus(shift);
    return;
  }
  if (k == Key::Enter || (k == Key::Space && !editing(focus))) {
    if (focus == LogArea || focus == TextValue) return;
    if (!editing(focus))
      perform(focus);
    else
      setFocus(Nil);
    return;
  }
  if (modal == Modal::Closed && k >= Key::F1 && k <= Key::F8) {
    constexpr Control cmds[] = {Help, Identify, Read, Backup, PlanIt, Simulate, Verify, Passthrough};
    perform(cmds[int(k) - int(Key::F1)]);
    return;
  }
  if (k == Key::PgUp || k == Key::PgDn) {
    selectScroll(k == Key::PgUp ? -logRows : logRows);
    return;
  }
  if (!s.empty() && focus != ImageFile)
    paste(s);
  else
    editKey(k, shift);
}
}  // namespace dct3::ui
