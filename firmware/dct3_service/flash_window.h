#pragma once
#include "catalogue.h"
#include <string.h>

namespace dct3 {
// The board selects BusC, power, RAM, HPI and display wiring. A replacement
// NOR changes only the address window and its A21 mapping. Never infer the
// receiving board or a fitted part from firmware strings.
constexpr bool supportsWindow(const Model& board, unsigned mib) {
  if (mib == board.mib) return true;
  if (board.board.fixedWindow || !board.config || (mib != 1 && mib != 2 && mib != 4)) return false;
  if (mib == 1 && board.config != 0x61) return false;  // BT2 window
  return !board.settings || board.end() - board.settings < mib * MiB;
}

namespace detail {
constexpr Model fitted(Model board, uint8_t mib, FlashMap map) {
  board.board.flash = map;
  if (mib != board.mib) {
    // Retain the amount of protected space by default. Program bounds can
    // be narrowed independently, and entering this tail requires approval.
    if (board.settings) board.settings = Base + mib * MiB - (board.end() - board.settings);
    board.mib = mib;
    board.board.layout = Layout::Standard;
    board.calibCksum = board.calibStale = board.calibValue = 0;
    for (auto& address : board.ppm)
      if (address >= board.preserve()) address = 0;
  }
  return board;
}
// Stable addresses are shared by the station's open and bind commands and
// by copies of host requests, reviews and backup metadata.
constexpr unsigned boardCount = sizeof(models) / sizeof(models[0]);
struct Windows {
  Model table[boardCount][4]{};
  constexpr Windows() {
    for (unsigned i = 0; i < boardCount; ++i) {
      table[i][0] = fitted(models[i], 1, FlashMap::Direct);
      table[i][1] = fitted(models[i], 2, FlashMap::Direct);
      table[i][2] = fitted(models[i], 4, FlashMap::Direct);
      table[i][3] = fitted(models[i], 4, FlashMap::Linear);
    }
  }
};
inline constexpr Windows windows{};
}  // namespace detail

inline const Model* flashWindow(const Model& board, unsigned mib, FlashMap map) {
  if (map == FlashMap::Linear && mib != 4) return nullptr;
  for (unsigned i = 0; i < detail::boardCount; ++i) {
    const auto& stock = models[i];
    if (strcmp(stock.name, board.name)) continue;
    if (stock.mib == mib && stock.board.flash == map) return &stock;
    if (!supportsWindow(stock, mib) || !stock.config) return nullptr;
    return &detail::windows.table[i][mib == 1 ? 0 : mib == 2 ? 1 : map == FlashMap::Direct ? 2 : 3];
  }
  return nullptr;
}

// Stock keys are unchanged. An explicit suffix (e.g. 8210@4D) lets an
// older station reject an unknown window before starting a transaction.
inline const Model* findFlashProfile(const char* key) {
  const auto* suffix = strchr(key, '@');
  for (const auto& stock : models) {
    if (!suffix) {
      if (!strcmp(key, stock.name)) return &stock;
      continue;
    }
    const auto length = size_t(suffix - key);
    if (length != strlen(stock.name) || strncmp(key, stock.name, length)) continue;
    if (strlen(suffix) != 3 || (suffix[2] != 'I' && suffix[2] != 'D')) return nullptr;
    return flashWindow(stock, unsigned(suffix[1] - '0'),
                       suffix[2] == 'I' ? FlashMap::Linear : FlashMap::Direct);
  }
  return nullptr;
}
}  // namespace dct3
