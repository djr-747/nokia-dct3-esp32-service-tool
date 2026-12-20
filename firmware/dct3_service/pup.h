#pragma once
#include <driver/gpio.h>
#include <esp_timer.h>
#include <stddef.h>
#include <stdint.h>
constexpr gpio_num_t CHARGER = GPIO_NUM_21;
constexpr gpio_num_t WHITE = GPIO_NUM_18;  // FRX, phone input
constexpr gpio_num_t BLUE = GPIO_NUM_19;   // FTX, phone output
constexpr gpio_num_t RED = GPIO_NUM_27;    // separate input, wired to FCLK
constexpr gpio_num_t FCLK = GPIO_NUM_25;
// Bench-tunable resident payload write timing in microseconds (setup/low/high).
// The default is the proven boot-ROM-safe timing; station payloads can be
// calibrated faster without changing the initial loader upload.
extern uint8_t pupPaySetup, pupPayLow, pupPayHigh;
extern uint8_t pupReadLow, pupReadHigh, pupReadGap;
void initBus();
void useDefaultBt2();
bool selectBt2(const uint8_t* image, size_t size, uint32_t expectedCrc);
void runProbe(const char* args, esp_timer_handle_t cutoff);
void runRead(const char* args, esp_timer_handle_t cutoff);
#ifdef DCT3_FAMILY
void runFamily(const char* args, esp_timer_handle_t cutoff);
void clearPlan();
void runResident(const char* args, esp_timer_handle_t cutoff);
void abortResident(esp_timer_handle_t cutoff);
bool residentActive();
#endif
#ifdef DCT3_RESTORE
void runBatch(const char* args, esp_timer_handle_t cutoff);
#endif
