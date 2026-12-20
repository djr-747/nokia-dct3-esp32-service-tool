#pragma once
// Send RS01 payloads LSB first. The handset latches on the rising edge.
// Keep the clock low until the separate clock sense and data both agree.
// Keep this loop in IRAM even when the caller is compiled for flash.
IRAM_ATTR __attribute__((noinline)) void writePayloadByte(uint8_t b, unsigned setup, unsigned low,
                                                        unsigned high) {
  const uint32_t lowCycles = (setup > low ? setup : low) * CyclesPerUs;
  const uint32_t highCycles = high * CyclesPerUs;
  constexpr uint32_t sense = (1u << RED) | DAT;
  unsigned first = firstLow, sent = bitsSent;
  for (int j = 0; j < 8; ++j) {
    const bool v = (b >> j) & 1;
    GPIO.out_w1tc = CLK;
    const uint32_t start = cycles();
    if (v)
      GPIO.out_w1ts = DAT;
    else
      GPIO.out_w1tc = DAT;
    waitCycles(start, lowCycles);
    uint32_t p = GPIO.in;
    if (v && !(p & sense)) {
      // Open drain. Allow one extra rise interval, then check the line
      // stays high for setup. Never pulse FCLK a second time for a bit.
      waitCycles(cycles(), 8 * CyclesPerUs);
      p = GPIO.in;
      if ((p & sense) == DAT) {
        waitCycles(cycles(), 2 * CyclesPerUs);
        p = GPIO.in;
      }
    }
    if ((p & sense) != (v ? DAT : 0u)) {
      firstError = sent;
      firstWire = (((p >> RED) & 1u) << 1) | ((p >> WHITE) & 1u);
      firstWanted = unsigned(v);
      ++errors;
      break;
    }
    GPIO.out_w1ts = CLK;
    waitCycles(cycles(), highCycles);
    ++sent;
    if (!(GPIO.in & (1u << BLUE)) && !first) first = sent;
  }
  firstLow = first;
  bitsSent = sent;
}
