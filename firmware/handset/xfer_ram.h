#pragma once
#include <stdint.h>

// Configure the external bus from the board profile. Test both polarities
// on opposite sides of the 64 KiB boundary before enabling compression.
static inline uint32_t xfer_probe_ram(uint32_t busc, uint32_t config) {
  if (!busc || (config != 0x61u && config != 0x65u)) return 1;
  if (*(volatile uint8_t*)0x40002u != (uint8_t)config)
    *(volatile uint8_t*)0x40002u = (uint8_t)config;
  *(volatile uint32_t*)0x40000u = busc;
  if (*(volatile uint32_t*)0x40000u != busc) return 2;
  // Scratch locations clear of the loader, packets, state and stack, even
  // when the second bank mirrors the first. Do not touch 0x110000 until
  // A16 is proven independent. A mirror there would overwrite the loader.
  volatile uint32_t* a = (volatile uint32_t*)0x10a000u;
  volatile uint32_t* b = (volatile uint32_t*)0x11a000u;
  volatile uint32_t* c = (volatile uint32_t*)0x11ff00u;
  *a = 0x13572468u;
  *b = 0x24681357u;
  *c = 0x5a5aa5a5u;
  __asm__ __volatile__("" ::: "memory");
  if (*a != 0x13572468u || *b != 0x24681357u || *c != 0x5a5aa5a5u) return 3;
  *a = ~0x13572468u;
  *b = ~0x24681357u;
  *c = ~0x5a5aa5a5u;
  __asm__ __volatile__("" ::: "memory");
  if (*a != ~0x13572468u || *b != ~0x24681357u || *c != ~0x5a5aa5a5u) return 4;
  return 0;
}
