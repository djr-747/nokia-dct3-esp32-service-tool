#pragma once
#include "link.hpp"

namespace dct3 {
inline constexpr char Version[] = "DCT3 Flasher 0.2.3";
inline constexpr const char* ScopeNames[] = {"program", "mcu", "ppm", "eeprom",
                                             "raw",     "full", "blank"};
inline constexpr const char* ScopeLabels[] = {"MCU + PPM",      "MCU only",     "PPM only",
                                              "EEPROM only",    "Raw at address", "Full flash",
                                              "Erase range"};
struct Options {
  std::string command = "gui", eepromAction, imageAction, knkAction;
  Request request;
  Target target;
  std::vector<fs::path> files;
  std::string packageCode;
  void choose(const FiascoPackage& p) {
    files = p.files;
    packageCode = p.embedded ? p.pack : "";
  }
  fs::path source, output, snapshot;
  fs::path mcu, ppm, eeprom;
  const Chip* geometry = nullptr;
  std::string approval;
  std::string reviewedSource;
  std::string imei, cobba, msid, flashCrc, seccode, serial;
  std::string bus = "mbus";
  std::string echo = "wire";
  fs::path tty, portLink;
  unsigned pulseMs = 0;
  bool detailed = false, stay = false, simlock = false, verifyOnly = false, readService = false;
  bool resetSettings = true, powerOffService = false;
  bool imageChecksums = false, imageImei = false, imageSeccode = false, imageClearCounter = false;
  bool fast = false, verify = true, verifySpecified = false;
  bool fixChecksums = false, allowChecksumMismatch = false, knkFull = false;
};
struct Review {
  Pair source;
  bool verified;
  Bytes desired;
  Plan changes;
  std::string digest;
  std::string warning;
  std::vector<std::string> checksumIssues;
  bool checksumKilled = false;
};
struct FastReview {
  const Model* model = nullptr;
  const Chip* chip = nullptr;
  Bytes desired;
  Plan changes;
  std::string digest, warning;
  fs::path backupPath;
  std::optional<Digest> backupDigest;
  uint32_t end = 0;
  bool haveBackup = false, touchesSettings = false, emulated = false;
  std::vector<std::string> checksumIssues;
  bool checksumKilled = false;
};
Options parse(const std::vector<std::string>& args);
std::string help();
Review review(const Options& opt, const Observer& obs, bool physical);
FastReview fastReview(const Options& opt, const Observer& obs, const Chip* knownChip = nullptr);
void run(Options opt, const Observer& obs);
#ifndef _WIN32
void passthrough(const Options& opt, const Observer& obs);
#endif
int desktop(const Options& opt);
}  // namespace dct3
