#include "desktop.hpp"
#include <algorithm>

namespace dct3::ui {
void Desktop::scanRelease(const fs::path& path) {
  say("Checking FIASCO headers and data  " + pathText(path), Blue);
  startTask("Checking release", [path](Completion& result, const Observer& obs) {
    auto release = readFiascoFolder(path, nullptr, [&] { obs.checkpoint(); });
    for (const auto& warning : release.warnings) obs.say("Skipped  " + warning);
    require(!release.packages.empty(),
            "No complete FIASCO package. Try the release folder or Open an individual part.");
    result.packages = std::move(release.packages);
  });
}
void Desktop::importBundleFolder(const fs::path& path) {
  if (busy) return;
  say("Importing bundle tree  " + pathText(path), Blue);
  modal = Modal::Profiles;
  owner = Nil;
  error.clear();
  setFocus(Nil);
  startTask("Walking component folder",
            [path, store = profileStore(), model = options.request.model]
            (Completion& result, const Observer& obs) mutable {
    require(store.initialized(), "No store at " + pathText(store.root));
    // Cancellation may leave completed imports. Always refresh the library.
    result.refreshTreeAfter = true;
    auto tree = importBundleTree(store, path, model,
        [&](std::string_view label, uint32_t done, uint32_t total) {
          obs.checkpoint();
          obs.update(std::string(label), done, total);
        });
    for (const auto& c : tree.components) {
      if (c.classification == "ignored" || c.classification == "empty") continue;
      std::string line = c.status + "  " + c.classification + "  " + c.path;
      if (!c.type.empty()) line += "  " + c.type + "/" + c.format;
      if (!c.model.empty()) line += "  model " + c.model;
      if (!c.id.empty()) line += "  " + c.id;
      if (!c.summary.empty()) line += "  " + c.summary;
      obs.say(line);
      for (const auto& warning : c.warnings) obs.say("  WARNING " + warning);
    }
    result.librarySummary = tree.summary;
    obs.say("Bundle tree  " + tree.summary);
  });
}

void Desktop::browse(Control id) {
  browserReturn = modal;
  browserFocus = focus;
  owner = id;
  error.clear();
  browserCaption = (eepromInput(id) || id == EepInputBrowse)
              ? "Select an EEPROM backup folder, pair.txt or binary image"
          : id == TreePathBrowse
              ? "Select a backup folder, pair.txt or readable handset image"
          : id == TreeRecipeBrowse
              ? "Import firmware or EEPROM recipe file/folder"
          : id == TreeBundleBrowse
              ? "Import bundle / component folder"
          : id == TreeExportBrowse
              ? "Export profile bundle"
          : id == Open         ? "Open flash image"
          : id == Package    ? "Select a FIASCO file or release folder"
          : id == Add        ? "Add another image or part"
          : id == PickSource ? "Select a backup folder, pair.txt or full dump"
          : id == PickOutput ? "Choose an output folder or new name"
          : id == ProvMcuBrowse    ? "Select MCU image"
          : id == ProvPpmBrowse    ? "Select PPM image"
          : id == ProvEepromBrowse ? "Select virgin EEPROM image"
          : id == ProvBaseBrowse   ? "Select existing image or backup"
                             : "Save log";
  fs::path path;
  if (id == PickSource) {
    if (pathText(source).starts_with("board://")) {
      auto text = pathText(source).substr(8);
      auto slash = text.find('/');
      path = (options.storeRoot.empty() ? defaultStoreRoot() : options.storeRoot) / "boards" /
             (slash == std::string::npos ? text : text.substr(0, slash));
    } else
      path = fromText(source);
  }
  if (id == PickOutput) path = fromText(output);
  if (id == ProvMcuBrowse && !provisionForm.mcu.empty()) path = fromText(provisionForm.mcu);
  if (id == ProvPpmBrowse && !provisionForm.ppm.empty()) path = fromText(provisionForm.ppm);
  if (id == ProvEepromBrowse && !provisionForm.eeprom.empty())
    path = fromText(provisionForm.eeprom);
  if (id == ProvBaseBrowse && !provisionForm.base.empty()) {
    if (provisionForm.base.starts_with("board://") || provisionForm.base.starts_with("recipe://"))
      path = fs::current_path();
    else
      path = fromText(provisionForm.base);
  }
  if (id == EepInputBrowse && !eepromForm.input.empty()) path = fromText(eepromForm.input);
  if (id == TreePathBrowse && !handsetForm.path.empty()) path = fromText(handsetForm.path);
  if ((id == Open || id == Add || id == Package) && !options.files.empty())
    path = options.files[0].parent_path();
  if (path.empty()) path = folder.empty() ? fs::current_path() : folder;
  path = fs::absolute(path);
  auto dir = fs::is_directory(path) ? path : path.parent_path();
  readFolder(dir);
  if (id == SaveLog)
    browserText = workspace().stamp + "_" + model().name + "-session.log";
  else if (id == TreeExportBrowse)
    browserText = treeOwner.empty() ? "profile.dct3profile" : treeOwner + ".dct3profile";
  else if (!fs::is_directory(path))
    browserText = pathText(path.filename());
  modal = Modal::Browser;
  setFocus(PathInput);
}
void Desktop::readFolder(const fs::path& dir) {
  auto root = fs::canonical(dir);
  std::vector<Entry> result;
  for (auto& item : fs::directory_iterator(root)) {
    auto name = pathText(item.path().filename());
    std::error_code ec;
    bool folder = item.is_directory(ec);
    if (ec || (!folder && !item.is_regular_file(ec))) continue;
    result.push_back({name, folder});
  }
  std::sort(result.begin(), result.end(), [](const Entry& a, const Entry& b) {
    if (a.dir != b.dir) return a.dir;
    return lower(a.name) < lower(b.name);
  });
  entries = std::move(result);
  folder = root;
  top = 0;
  highlight = -1;
  browserText.clear();
  error.clear();
  setFocus(PathInput);
}
void Desktop::chooseFile(bool useFolder) {
  auto path = browserText.empty() ? folder : folder / fromText(browserText);
  if (useFolder) {
    if (!fs::is_directory(path)) path = folder;
  } else {
    require(!browserText.empty(), "Choose a file or enter a name");
    if (fs::is_directory(path)) {
      readFolder(path);
      return;
    }
  }
  auto name = pathText(path.lexically_normal());
  if (owner == TreeRecipeBrowse) {
    require(fs::is_directory(path) || fs::is_regular_file(path),
            "Choose a firmware or EEPROM file or FIASCO folder");
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    LibraryImportOptions opt;
    const auto* hint = treeNodes.at(treeSel).importModel;
    opt.model = hint && std::string_view(hint->name) != model().name ? hint : &model();
    auto result = importLibraryAsset(store, path, opt);
    say((result.existing ? "Existing recipe " : "Imported recipe ") + result.id + "  " +
            result.type + "  " + result.summary, Good);
    dismiss();
    refreshTree();
    return;
  }
  if (owner == TreeBundleBrowse) {
    require(fs::is_regular_file(path) || fs::is_directory(path),
            "Choose a .dct3profile bundle or component folder");
    importBundleFolder(path);
    return;
  }
  if (owner == TreeExportBrowse) {
    require(!fs::is_directory(path), "Choose a new bundle filename");
    require(!fs::exists(path), "Choose a new bundle filename");
    auto store = profileStore();
    require(store.initialized(), "No store at " + pathText(store.root));
    exportProfileBundle(store, treeOwner, path, false);
    say("Exported profile bundle  " + name, Good);
    dismiss();
    refreshTree();
    return;
  }
  if (eepromInput(owner)) {
    const auto action = owner;
    require(fs::is_directory(path) || fs::is_regular_file(path),
            "Choose a complete EEPROM image or backup directory");
    dismiss();
    startEeprom(action, path);
    return;
  }
  switch (owner) {
    case SaveLog: {
      std::string lines;
      for (auto& r : log) lines += r.line + "\n";
      saveText(path, lines);
      say("Log saved  " + name);
      break;
    }
    case PickSource:
      require(fs::is_directory(path) || fs::is_regular_file(path),
              "Choose an existing dump or backup");
      dismiss();
      selectBase(normalizeBaseInput(name));
      return;
    case PickOutput:
      require(!fs::exists(path) || fs::is_directory(path), "Choose a new file or an output folder");
      output = name;
      break;
    case EepInputBrowse:
      require(fs::is_directory(path) || fs::is_regular_file(path),
              "Choose a complete EEPROM image or backup directory");
      eepromForm.input = name;
      break;
    case TreePathBrowse:
      require(fs::is_directory(path) || fs::is_regular_file(path), "Choose a backup or image");
      handsetForm.path = name;
      break;
    case ProvMcuBrowse:
      require(fs::is_regular_file(path), "File not found");
      provisionForm.mcu = name;
      break;
    case ProvPpmBrowse:
      require(fs::is_regular_file(path), "File not found");
      provisionForm.ppm = name;
      break;
    case ProvEepromBrowse:
      require(fs::is_regular_file(path), "File not found");
      provisionForm.eeprom = name;
      break;
    case ProvBaseBrowse:
      require(fs::is_directory(path) || fs::is_regular_file(path),
              "Choose an existing image or backup folder");
      provisionForm.base = name;
      break;
    case Package:
      require(fs::is_directory(path) || fs::is_regular_file(path),
              "Choose a release file or folder");
      dismiss();
      scanRelease(path);
      return;
    case Open:
    case Add:
      require(fs::is_regular_file(path), "File not found");
      require(owner != Add || options.packageCode.empty(),
              "Open a new image to replace the chosen language pack");
      options.packageCode.clear();
      forgetStagedInput();
      if (owner == Open) options.files.clear();
      options.files.push_back(path);
      advise();
      dismiss();
      start(Inspect);
      return;
    default:
      break;
  }
  dismiss();
}
}  // namespace dct3::ui
