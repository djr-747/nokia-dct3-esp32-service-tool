#include "skin.hpp"

namespace dct3::ui {
Rect Desktop::menuBox(int index, bool library) const {
  if (library) {
    constexpr int edges[] = {5, 56, 134, 216, 283, 336};
    const auto dialog = libraryRect();
    return {dialog.x + edges[index], dialog.y + 27, edges[index + 1] - edges[index], 23};
  }
  return {5 + index * 61, 1, 60, 21};
}

void Desktop::chooseMenu(int i) {
  static const std::vector<Item> menus[] = {
      {{"Open image...\tCtrl+O", Open},
       {"FIASCO package...", Package},
       {"Add another file...", Add},
       {"Clear images", ClearFiles},
       {"Choose base...", PickSource},
       {"Clear base", ClearBase},
       {"Set output...", PickOutput},
       {"Reset output", ClearOutput},
       {"Save log...\tCtrl+S", SaveLog},
       {"Exit", Exit}},
      {{"Profile details", Profile},
       {"Check bridge", State},
       {"Serial passthrough...\tF8", Passthrough},
       {"Service / identity...", Service},
       {"Wake from charging (FBUS)", WakePhone},
       {"Power off phone (MBUS)", PowerOffPhone},
       {"External EEPROM", SerialMemoryMenu},
       {"Refresh ports", Refresh},
       {"Identify\tF2", Identify},
       {"Read range\tF3", Read},
       {"Backup twice\tF4", Backup},
       {"Local emulator", Emulator},
       {"Run emulator", Resume},
       {"LCD + lights", Lcd}},
      {{"Plan\tF5", PlanIt},
       {"Simulate\tF6", Simulate},
       {"Verify\tF7", Verify},
       {"Flash layout...", FlashLayout},
       {"LZ4 reads and verification", CompressRead},
       {"LZ4 writes", CompressWrite},
       {"Writer preflight", Preflight},
       {"Provision image...", Provision},
       {"Recovery write mode", RecoveryMode},
       {"Write...", Write},
       {"Stop\tEsc", Stop}},
      {{"Handset library...\tCtrl+L", StoreProfiles},
       {"Inspect files", Inspect},
       {"Compare files", Compare},
       {"Split full image", Split},
       {"Join raw parts", Join},
       {"Assemble 0B packs", Assemble},
       {"Check backup", Audit},
       {"Offline chip", ChipList}},
      {{"Quick start\tF1", Help}, {"About...", About}}};
  if (i < 0 || i >= int(std::size(menus))) return;
  if (modal == Modal::Popup) dismiss();
  menuIndex = i;
  auto commands = modal == Modal::Profiles ? libraryMenu(i) : menus[i];
  for (auto& item : commands) {
    if (item.id == SerialMemoryMenu) item.enabled = model().board.i2c.kib != 0;
    if (item.id == Lcd) item.enabled = model().panel != Panel::None;
    if (item.id == Stop) item.enabled = busy && !stopping;
    if (item.id == Resume) item.enabled = emulated();
    if (!supports(item.id)) item.enabled = false;
  }
  popup(Menu, std::move(commands), 0, 256);
}

void Desktop::popup(Control id, std::vector<Item> rows, int selected, int width) {
  require(!rows.empty(), "No choices available");
  if (modal == Modal::Popup && owner == Menu && submenu(id)) {
    parentMenu = ParentMenu{pop, highlight, std::move(items)};
  } else {
    popupReturn = modal;
    popupFocus = focus;
    parentMenu.reset();
  }
  pendingSubmenu = -1;
  owner = id;
  modal = Modal::Popup;
  items = std::move(rows);
  highlight = std::clamp(selected, 0, int(items.size()) - 1);
  pop.w = width;
  if (id == Menu) {
    while (highlight < int(items.size()) && !items[highlight].enabled) ++highlight;
    if (highlight == int(items.size())) highlight = 0;
  }
  positionPopup();
  top = std::clamp(highlight - visibleRows / 2, 0, int(items.size()) - visibleRows);
  setFocus(picking() ? Choice : Nil);
}

// Re-evaluate anchors after resize and after drawing the underlying form.
void Desktop::positionPopup() {
  const int previousRows = visibleRows;
  visibleRows = std::min(16, int(items.size()));
  const int width = std::min(pop.w, w - 32);
  int height = visibleRows * 22 + 6;
  if (owner == Menu) {
    const Rect item = menuBox(menuIndex, popupReturn == Modal::Profiles);
    pop = {item.x, item.y + item.h + 1, width, height};
  } else if (parentMenu) {
    const Rect anchor = menuBox(menuIndex, popupReturn == Modal::Profiles);
    parentMenu->box.x = anchor.x;
    parentMenu->box.y = anchor.y + anchor.h + 1;
    const Rect parent = parentMenu->box;
    int x = parent.x + parent.w - 2;
    if (x + width > w - 5) x = parent.x - width + 2;
    int y = parent.y + 3 + parentMenu->selected * 22;
    pop = {std::clamp(x, 4, w - width - 5), std::min(y, h - height - 5), width, height};
  } else if (dropdown(owner)) {
    const auto it = std::find_if(controls.begin(), controls.end(),
                                 [&](const Hit& hit) { return hit.id == owner; });
    // A keyboard command may arrive before the first paint. Wait for its
    // control to be registered, never substitute a menu-bar coordinate.
    if (it == controls.end()) return;
    auto box = it->box;
    if (owner == PortList) {
      const auto field = std::find_if(controls.begin(), controls.end(),
                                      [](const Hit& h) { return h.id == Port; });
      if (field != controls.end()) {
        box.w = box.x + box.w - field->box.x;
        box.x = field->box.x;
      }
    }
    const int listWidth = owner == PortList ? box.w : std::max(width, box.w);
    const int below = h - box.y - box.h - 5;
    const int above = box.y - 5;
    const bool up = below < height && above > below;
    visibleRows = std::min(visibleRows, std::max(1, ((up ? above : below) - 6) / 22));
    height = visibleRows * 22 + 6;
    pop = {std::clamp(box.x, 4, w - listWidth - 5),
           up ? box.y - height : box.y + box.h, listWidth, height};
  } else {
    height = std::max(height, 96);
    pop = {(w - width) / 2, (h - height - 78) / 2 + 20, width, height};
  }
  top = std::clamp(top, 0, int(items.size()) - visibleRows);
  if (dropdown(owner) && visibleRows != previousRows)
    top = std::clamp(top, std::max(0, highlight - visibleRows + 1), highlight);
}

void Desktop::restoreParentMenu() {
  if (!parentMenu) return;
  pendingSubmenu = -1;
  owner = Menu;
  items = std::move(parentMenu->entries);
  pop = parentMenu->box;
  highlight = parentMenu->selected;
  visibleRows = int(items.size());
  top = 0;
  parentMenu.reset();
  dirty = true;
}

string Desktop::pickerTitle() const {
  switch (owner) {
    case TreeSnapshotPick:
      return treeSnapshotAction == SnapshotAction::CompareWith ? "Compare with another snapshot" :
             treeSnapshotAction == SnapshotAction::Write ? "Choose a snapshot to prepare for writing" :
                                             "Choose a snapshot";
    case TreeIdentityPick: return treeIdentityAction == "diff-second" ?
                                   "Compare with another revision" : "Choose an identity revision";
    case TreeBoardPick: return "Choose a handset for this firmware";
    case TreeFiascoScopePick: return "Choose firmware components";
    case TreeFiascoPartPick: return "Choose a firmware version and language pack";
    case TreeFiascoEepromPick: return "Choose how to handle phone settings";
    case TreeRecipePick: return "Choose a recipe";
    case ActiveBoardPick: return "Select active handset";
    case BasePick: return "Choose a backup for Base";
    case ProvBasePick: return "Choose a provisioning source";
    case ProvRecipePick: return "Choose a firmware recipe";
    case IdentityLibraryPick: return "Choose an identity from the library";
    case Package: return "Choose a FIASCO language pack";
    default: return "Select an item";
  }
}

void Desktop::paintPopup(Canvas& c) {
  Skin p{c, *this};
  auto checked = [&](const Item& item) {
    switch (item.id) {
      case CompressRead: return options.request.compressRead;
      case CompressWrite: return options.request.compressWrite;
      case RecoveryMode: return options.recovery;
      case Lcd: return lcd();
      case Emulator: return emulated();
      case ChipList: return owner == ChipList && (item.v < 0 ? !options.geometry :
                                      options.geometry && options.geometry->id == chips[item.v].id);
      default: return false;
    }
  };
  auto drawMenu = [&](Rect box, const std::vector<Item>& entries, int selected, Control choice) {
    p.fill({box.x + 3, box.y + 3, box.w, box.h}, Deep);
    p.raised(box);
    const int start = choice == Choice ? top : 0;
    const int rows = (box.h - 6) / 22;
    const bool scroll = int(entries.size()) > rows;
    for (int j = 0; j < rows && j + start < int(entries.size()); ++j) {
      const int i = j + start;
      const auto& item = entries[i];
      Rect row{box.x + 3, box.y + 3 + 22 * j, box.w - 6 - (scroll ? 18 : 0), 22};
      p.reg(row, choice, i);
      const bool picked = i == selected && item.enabled;
      if (picked) p.fill(row, Navy);
      const auto ink = !item.enabled ? Shadow : picked ? White : Black;
      if (checked(item)) {
        for (int j = 0; j < 9; ++j)
          p.fill({row.x + 5 + j, row.y + (j < 3 ? 10 + j : 16 - j), 1, 3}, ink);
      }
      const auto tab = item.title.find('\t');
      int room = row.w - 42;
      if (tab != string::npos) {
        auto shortcut = item.title.substr(tab + 1);
        const int size = c.measure(shortcut, Normal);
        p.word(row.x + row.w - 12 - size, row.y + 11, shortcut, Normal, ink);
        room -= size + 5;
      }
      p.word(row.x + 22, row.y + 11, clipped(item.title.substr(0, tab), room, c, Normal), Normal, ink);
      if (choice == ParentChoice || owner == Menu) {
        if (submenu(item.id))
          for (int j = 0; j < 4; ++j)
            p.fill({row.x + row.w - 12 + j, row.y + 8 + j, 1, 7 - 2 * j}, ink);
      }
    }
    if (scroll) p.scroll(box.x + box.w - 20, box.y + 3, box.h - 6, int(entries.size()), rows, start);
  };
  if (menuIndex >= 0)
    for (int i = 0; i < 5; ++i) p.reg(menuBox(i, popupReturn == Modal::Profiles), Menu, i);
  if (parentMenu)
    drawMenu(parentMenu->box, parentMenu->entries, parentMenu->selected, ParentChoice);
  if (owner == Menu || submenu(owner)) {
    drawMenu(pop, items, highlight, Choice);
    return;
  }
  const bool picker = picking();
  if (picker) {
    Rect outer{pop.x - 12, pop.y - 38, pop.w + 24, pop.h + 120};
    p.window(outer, pickerTitle());
    const auto& text = items[highlight].title;
    const auto lines = p.wrap(text, pop.w, Normal);
    int y = pop.y + pop.h;
    for (int i = 0; i < std::min(2, int(lines.size())); ++i)
      p.value({pop.x - 3, y + 6 + 16 * i, pop.w + 6, 16}, lines[i], text, Normal, Deep);
    p.word(pop.x, y + 58, "Ctrl+C copies the full selection", Normal, Deep);
    p.push({pop.x + pop.w - 190, y + 45, 92, 26}, SelectChoice, "OK");
    p.push({pop.x + pop.w - 92, y + 45, 92, 26}, Cancel, "Cancel");
  } else {
    p.fill({pop.x + 3, pop.y + 3, pop.w, pop.h}, Deep);
  }
  const int count = int(items.size());
  const bool scroll = count > visibleRows;
  p.well(pop);
  for (int j = 0; j < visibleRows && j + top < count; ++j) {
    const auto& item = items[j + top];
    const bool picked = j + top == highlight;
    Rect r{pop.x + 3, pop.y + 3 + 22 * j, pop.w - 6 - (scroll ? 18 : 0), 22};
    p.reg(r, Choice, j + top);
    if (picked) p.fill(r, Navy);
    p.word(r.x + 6, r.y + 11, clipped(item.title, r.w - 10, c, Normal), Normal,
           picked ? White : Black);
  }
  if (scroll) p.scroll(pop.x + pop.w - 20, pop.y + 3, pop.h - 6, count, visibleRows, top);
}

void Desktop::selectItem(int i) {
  if (i < 0 || i >= int(items.size())) return;
  auto item = items[i];
  if (!item.enabled) return;
  auto from = owner;
  if (from == Menu && submenu(item.id) &&
      (item.id != SerialMemoryMenu || model().board.i2c.kib)) {
    highlight = i;
    perform(item.id);
    return;
  }
  dismiss();
  if (from == Menu || from == SerialMemoryMenu) {
    perform(item.id, item.v);
    return;
  }
  if (from == TreeRecipePick) {
    if (item.v >= 0 && item.v < int(treeRecipes.size())) {
      const auto recipe = treeRecipes[size_t(item.v)];
      if (treeComposeForWrite) {
        treeComposeForWrite = false;
        chooseRecipeWriteOptions(treeOwner, recipe);
      } else {
        composeTreeRecipe(recipe);
      }
    }
    return;
  }
  if (from == ActiveBoardPick) {
    if (item.v >= 0 && item.v < int(treeBoardList.size())) {
      activateBoard(treeBoardList[size_t(item.v)]);
      reviewSelectedIdentity();
    } else if (item.v == -1) {
      openStore();
      if (modal == Modal::Profiles) perform(TreeAddHandset);
    } else if (item.v == -2) clearBoard();
    return;
  }
  if (from == BasePick) {
    if (item.v >= 0 && item.v < int(treeBaseList.size())) {
      selectBase(treeBaseList[size_t(item.v)]);
    } else if (item.v == -1) {
      browse(PickSource);
    } else if (item.v == -2) {
      selectBase({});
    } else if (item.v == -3) {
      alert("Choose base", "Board " + activeBoard +
                               " has no verified backup snapshot. Run Backup first, or choose "
                               "a backup pair file/folder.");
    }
    return;
  }
  if (from == IdentityLibraryPick) {
    if (item.v >= 0 && item.v < int(identityCandidates.size()))
      applyIdentityCandidate(identityCandidates[size_t(item.v)]);
    return;
  }
  if (from == ProvBasePick) {
    if (item.v == 0) {
      chooseProvisionRecipe();
      return;
    }
    if (item.v == 1) {
      auto backup = activeBoard.empty() ? std::string() : latestVerifiedBackup(activeBoard, &model());
      if (backup.empty()) {
        alert("Provision base", "Active board has no verified backup or readback snapshot.");
        return;
      }
      provisionForm.base = boardSnapshotReference(activeBoard, backup);
      say("Provision base set to active board backup " + backup, 0x006026);
    } else if (item.v == 2) {
      browse(ProvBaseBrowse);
      return;
    } else if (item.v == 3) {
      provisionForm.base.clear();
    }
    modal = Modal::Provision;
    this->owner = Nil;
    setFocus(Nil);
    dirty = true;
    return;
  }
  if (from == ProvRecipePick) {
    if (item.v < 0 || item.v >= int(provRecipeList.size())) return;
    auto id = provRecipeList[size_t(item.v)];
    provisionForm.base = "recipe://" + id;
    say("Provision base set to library recipe " + id, 0x006026);
    modal = Modal::Provision;
    this->owner = Nil;
    setFocus(Nil);
    dirty = true;
    return;
  }
  if (from == TreeBoardPick) {
    if (item.v >= 0 && item.v < int(treeBoardList.size()))
      chooseRecipeWriteOptions(treeBoardList[size_t(item.v)], treeFlashRecipe);
    return;
  }
  if (from == TreeFiascoScopePick) {
    if (item.v < 0 || item.v > 2) return;
    chooseFiascoComponent(item.v == 0 ? "mcu" : item.v == 1 ? "ppm" : "program");
    return;
  }
  if (from == TreeFiascoPartPick) {
    if (item.v < 0 || item.v >= int(treeFiascoPartChoices.size())) return;
    const auto choice = treeFiascoPartChoices[size_t(item.v)];
    treeFiascoScope = choice.scope;
    treeFiascoPack = choice.pack;
    treeFiascoVersion = choice.version;
    if (choice.scope == "program") chooseFiascoEeprom();
    else
      composeRecipeForWrite(treeFiascoOwner, treeFiascoRecipeId, choice.scope, choice.pack,
                            choice.version, "none");
    return;
  }
  if (from == TreeFiascoEepromPick) {
    if (item.v < 0 || item.v >= int(treeFiascoEepromChoices.size())) return;
    composeRecipeForWrite(treeFiascoOwner, treeFiascoRecipeId, treeFiascoScope, treeFiascoPack,
                          treeFiascoVersion, treeFiascoEepromChoices[size_t(item.v)]);
    return;
  }
  if (from == TreeIdentityPick) {
    if (item.v < 0 || item.v >= int(treeIdentityList.size())) return;
    auto id = treeIdentityList[size_t(item.v)].id;
    auto action = treeIdentityAction;
    if (action == "diff-first") {
      treeIdentityBase = id;
      chooseTreeIdentity("diff-second");
    } else if (action == "diff-second") {
      openIdentityDiff(treeIdentityOwner, treeIdentityBase, id);
    }
    return;
  }
  if (from == TreeSnapshotPick) {
    if (item.v < 0 || item.v >= int(treeSnapshotList.size())) return;
    useSnapshot(treeSnapshotList[size_t(item.v)].id);
    return;
  }
  if (from == BridgeEcho) {
    bridge.echo = item.v == 0 ? "wire" : item.v == 1 ? "local" : "off";
    return;
  }
  if (from == PowerList) {
    if (item.id == Emulator) perform(Emulator);
    else {
      if (emulated()) {
        available = ports();
        port = available.size() == 1 ? available.front() : "";
      }
      options.request.power = powerSetups[item.v].mode;
      saveUiPreference(PowerList);
      say(connectionHint(options.request.power, &model()));
    }
    setFocus(PowerList);
    return;
  }
  if (from == Mode && options.target.scope != Scope(item.v)) {
    options.target.scope = Scope(item.v);
    stagedIdentityDecision.clear();
    reviewSelectedIdentity();
  }
  if (from == FlashCapacity) {
    const auto& stock = modelOf(model().name);
    layoutForm.fitted = &configuredWindow(stock, item.v, item.v == 4 ? stock.flashMap()
                                                                      : FlashMap::Direct);
    setFocus(FlashCapacity);
  }
  if (from == Package) {
    const auto& p = packages.at(size_t(item.v));
    forgetStagedInput();
    options.choose(p);
    options.target = Target{.bounds = options.target.bounds};
    marker = p.ppm;
    say("Selected  " + p.summary());
    advise();
    start(Inspect);
  }
  if (from == Phone && std::string_view(model().name) != models[item.v].name)
    changePhone(models[item.v]);
  if (from == ThModel && handsetForm.model != &models[item.v]) {
    handsetForm.model = &models[item.v];
    handsetForm.identified = false;
    handsetForm.identifyNote.clear();
  }
  if (from == PortList) port = item.title;
  if (from == ChipList) {
    options.geometry = item.v < 0 ? nullptr : &chips[item.v];
    say("Offline geometry  " + item.title);
  }
}
}  // namespace dct3::ui
