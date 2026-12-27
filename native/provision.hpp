#pragma once
#include "core.hpp"
#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace dct3 {
constexpr uint8_t AlgoRom4 = 0x82;
constexpr uint8_t AlgoRom6 = 0x83;
constexpr uint32_t Rom6IdentityBlockLen = 0x38;
constexpr uint32_t Rom6IdentitySecCodeOff = 0x110;
constexpr uint32_t Rom6IdentitySecCsumOff = 0x11C;

uint8_t algoForModel(const Model& m);
int luhnDigit(std::string_view imei14);
bool parseImei(std::string_view input, std::string& imei14, std::string& imei15);

std::array<uint8_t, 4> defaultFlashCrc(std::string_view model);
std::array<uint8_t, 4> defaultHash4(std::string_view model, uint8_t algo);
std::array<uint8_t, 13> mintMsid(uint8_t algo, View flashCrc, View cobba, View hash4);
void decodeMsid(View msid, std::array<uint8_t, 4>& flashCrc,
                std::array<uint8_t, 4>& cobba, std::array<uint8_t, 4>& hash);
void ppmCrc(std::array<uint8_t, 12>& buf);
std::array<uint8_t, 4> decodeFaidFlashCrc(const Model& m, View record, View cobba);
std::array<uint8_t, 12> encodeRecord(View plain, uint8_t algo, uint8_t mode, View cobba);
std::array<uint8_t, 12> decodeRecord(View record, uint8_t algo, uint8_t mode, View cobba);
std::array<uint8_t, 12> encodeImeiRecord(std::string_view imei14, uint8_t algo, View cobba,
                                         uint8_t defByte9 = 0x00);
std::array<uint8_t, 12> encodeRom6Lock2(uint8_t algo, View cobba);

struct ProvisionIdentity {
  uint8_t algo = 0;
  std::array<uint8_t, 13> msid{};
  std::array<uint8_t, 4> cobba{}, flashCrc{}, hash{};
  std::array<uint8_t, 12> faid{}, lock1{}, lock2{}, imei{};
  std::array<uint8_t, 7> imeiBcd{};
  std::string imei14, imei15;
  // Optional custom SIMlock pairs (10 x 24-byte pair slots). When set,
  // baking writes these raw slots instead of deriving them from lock1/lock2.
  std::array<std::array<uint8_t, 24>, 10> simlockPairs{};
  bool customSimlock = false;
};

ProvisionIdentity buildIdentity(const Model& m, std::string_view imei, View cobba,
                                std::optional<View> flashCrc = std::nullopt,
                                std::optional<View> hash4 = std::nullopt,
                                bool rom6LockPair = true);
std::string identitySummary(const ProvisionIdentity& id);

struct Rom6IdentityView {
  std::string imei, originalImei, seccode, serial;
  uint32_t originalOffset = 0, securityOffset = 0;
  bool valid() const {
    return !imei.empty() || !originalImei.empty() || !seccode.empty() || !serial.empty();
  }
};
// Decode identity evidence from a complete in-flash image's active ROM6
// settings frame without modifying the image. Empty fields are unavailable or
// malformed.
Rom6IdentityView inspectRom6Identity(const Model& model, View image);
// Compare the effective field in two images without interpreting it or
// attributing it to a command. A backup still requires two identical images.
SettingsReadback checkStoredSettings(const Model& model, View first, View second);

bool locateRom6Identity(View eeprom, uint32_t& payloadOff);
bool resolveRom6Field(View eeprom, uint32_t payloadOff, uint16_t off, uint8_t* out, size_t len);
void updateRom6Faid(Bytes& eeprom, const ProvisionIdentity& identity);
void bakeRom6Identity(Bytes& eeprom, const Model& m, const ProvisionIdentity& id,
                      std::string_view seccode = "12345", std::string_view serial = {},
                      std::string_view originalImei = {});
bool repairCalibration(Bytes& image, const Model& m);
void provisionRom6Image(Bytes& image, const Model& m, const ProvisionIdentity& id,
                        std::string_view seccode = "12345", std::string_view serial = {},
                        std::string_view originalImei = {});
uint32_t rom6OriginalImeiOffset(const Model& m);
uint32_t rom6SecurityCodeOffset(const Model& m);

Bytes mbusFrame(uint8_t dst, uint8_t src, uint8_t type, View payload, uint8_t seq);
Bytes mbusAck(uint8_t dst, uint8_t src, uint8_t seq);
Bytes mbusSecurity(uint8_t cmd, View data, uint8_t seq, uint8_t selector = 0x4F,
                   View after = {});
Bytes mbusCommand(uint8_t cmd, uint8_t sub, bool includeSub, View arg, uint8_t seq);
Bytes mbusPrologue(unsigned step, uint8_t seq);
struct MbusParsed {
  uint8_t dst = 0, src = 0, type = 0, seq = 0;
  Bytes payload;
};
std::optional<MbusParsed> parseMbusFrame(View frame);
}  // namespace dct3
