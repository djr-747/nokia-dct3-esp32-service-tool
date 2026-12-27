#pragma once
#include "link.hpp"
#include "provision.hpp"
#include <functional>

namespace dct3 {
// A handset timeout or reboot, distinct from an equipment, data or identity error.
struct ServiceUnavailable : Error { using Error::Error; };
struct ServiceLink {
  virtual ~ServiceLink() = default;
  virtual void write(View data) = 0;
  virtual Bytes read(unsigned timeoutMs) = 0;
  // Protect the supply before the first byte of the last mutating request.
  virtual void beginSettingsReset() {}
  virtual void wake() {}
  virtual Power power() const { return Power::Button; }
  bool relayPowered() const { return usesRelay(power()); }
};
enum class ServiceBus { Fbus, Mbus, Dsp5510 };

struct ServiceOptions {
  bool verifyOnly = false;
  bool writeImei = true;
  bool writeFaid = true;
  bool writeSimlock = false;
  bool resetSettings = true;
  unsigned timeoutMs = 4000;
  unsigned settleMs = 500;
  // Upper bound for the asynchronous reset, independent of normal command timing.
  unsigned resetTimeoutMs = 45000;
  std::function<void()> beforeReset{};
  std::function<void(const std::string&, uint32_t, uint32_t)> progress{};
};

struct ServiceResult {
  std::array<uint8_t, 13> msid{};
  std::array<uint8_t, 4> cobba{}, flashCrc{}, hash{};
  bool haveMsid = false;
  bool hasCobba() const {
    return cobba != std::array<uint8_t, 4>{} &&
           cobba != std::array<uint8_t, 4>{0xff, 0xff, 0xff, 0xff};
  }
  void requireHandset(std::string_view expected) const;
  unsigned restarts = 0;
  bool msidMatched = false;
  std::string imei15, originalImei, romver;
  uint8_t selector = 0x4F;
  std::string softwareVersion, productCode, languagePack, profile, mcuChecksum;
  std::string asicVersion, cobbaVersion, dspExternal, securityCode;
  std::string orderNumber, productSerial, basicProductCode;
  std::string manufactureMonth, purchaseDate;
  std::array<std::string, 4> simlock;
  bool haveSimlock = false;
  bool verified = false, originalVerified = false;
  // verified and originalVerified cover the pre-reset identity reads only.
  bool resetSent = false, resetReported = false, resetRejected = false;
  bool powerDownSent = false;
  std::string resetIssue;
  std::string resetSummary() const;
};

void wakeChargingPhone(Link& port, Power power, const Observer& obs);
ServiceResult powerDownPhone(Link& port, Power power, const Observer& obs);
ServiceResult readConnectedIdentity(const std::string& port, ServiceBus bus, Power power,
                                    const Observer& obs);
std::string serviceReplyText(View payload, size_t offset);
bool serviceParseSimlock(View data, std::array<std::string, 4>& locks);

ServiceResult runServiceProvision(ServiceLink& link, const ProvisionIdentity& id,
                                  const ServiceOptions& options = {},
                                  const std::function<void(const std::string&)>& log = {});
ServiceResult runServiceProvision(ServiceLink& link, const Model& model, std::string_view imei,
                                  std::optional<View> cobba = std::nullopt,
                                  std::optional<View> flashCrc = std::nullopt,
                                  std::optional<View> hash = std::nullopt,
                                  const ServiceOptions& options = {},
                                  const std::function<void(const std::string&)>& log = {});
ServiceResult readServiceIdentity(ServiceLink& link, const ServiceOptions& options = {},
                                  const std::function<void(const std::string&)>& log = {});
ServiceResult runServicePowerDown(ServiceLink& link, const ServiceOptions& options = {},
                                  const std::function<void(const std::string&)>& log = {});
ServiceResult runFbusServiceProvision(ServiceLink& link, const ProvisionIdentity& id,
                                      const ServiceOptions& options = {},
                                      const std::function<void(const std::string&)>& log = {});
ServiceResult runFbusServiceProvision(ServiceLink& link, const Model& model,
                                      std::string_view imei,
                                      std::optional<View> cobba = std::nullopt,
                                      std::optional<View> flashCrc = std::nullopt,
                                      std::optional<View> hash = std::nullopt,
                                      const ServiceOptions& options = {},
                                      const std::function<void(const std::string&)>& log = {});
ServiceResult readFbusServiceIdentity(ServiceLink& link, const ServiceOptions& options = {},
                                      const std::function<void(const std::string&)>& log = {});

class BridgeServiceLink final : public ServiceLink {
 public:
  BridgeServiceLink(Link& link, ServiceBus bus, Power power);
  ~BridgeServiceLink() override;
  BridgeServiceLink(const BridgeServiceLink&) = delete;
  BridgeServiceLink& operator=(const BridgeServiceLink&) = delete;
  void write(View data) override;
  Bytes read(unsigned timeoutMs) override;
  void beginSettingsReset() override;
  void wake() override;
  Power power() const override { return power_; }
  void waitForBoot(const Observer& obs);
  // Empty TX polls the bus. Return every byte, including any single-wire echo.
  Bytes transfer(View tx, unsigned waitMs);
  void close();
  void releaseAfterReset();

 private:
  Link& link_;
  Bytes pending_;
  ServiceBus bus_;
  Power power_;
  bool open_ = false;
  bool protectSupply_ = false;
  std::function<bool()> cancelled_{};
};
}  // namespace dct3
