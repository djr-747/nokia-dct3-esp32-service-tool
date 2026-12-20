#pragma once
// C3R1 status word at offset 12, shared by the ARM writer and native host.
// NOR_SR_ERROR carries the device status register in the low byte.
enum Dct3NorStatus {
  NOR_OK = 0,
  NOR_BAD_JOB = 1,
  NOR_WRONG_DEVICE = 2,
  NOR_BAD_MAP = 3,
  NOR_STALE = 4,
  NOR_REQUIRES_ERASE = 5,
  NOR_PROTECTED = 6,
  NOR_TIMEOUT = 7,
  NOR_VERIFY_ERROR = 8,
  NOR_LOCK_FAILURE = 9,
  NOR_SR_ERROR = 0x100,
};
