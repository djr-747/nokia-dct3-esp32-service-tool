#pragma once
#include "link.hpp"
#include "provision.hpp"
#include <functional>

namespace dct3 {
struct ServiceLink {
  virtual ~ServiceLink() = default;
  virtual void write(View data) = 0;
  virtual Bytes read(unsigned timeoutMs) = 0;
  virtual void wake() {}
};
enum class ServiceBus { Fbus, Mbus };

struct ServiceOptions {
  bool verifyOnly = false;
  bool writeImei = true;
  bool writeFaid = true;
  bool writeSimlock = false;
  bool resetSettings = true;
  unsigned timeoutMs = 4000;
  unsigned settleMs = 500;
};

struct ServiceResult {
  std::array<uint8_t, 13> msid{};
  std::array<uint8_t, 4> cobba{}, flashCrc{}, hash{};
  bool haveMsid = false;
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
  bool resetSent = false, powerDownSent = false;
};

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
  BridgeServiceLink(Link& link, bool charger, unsigned bootWaitMs = 0,
                    ServiceBus bus = ServiceBus::Mbus);
  ~BridgeServiceLink() override;
  BridgeServiceLink(const BridgeServiceLink&) = delete;
  BridgeServiceLink& operator=(const BridgeServiceLink&) = delete;
  void write(View data) override;
  Bytes read(unsigned timeoutMs) override;
  void wake() override;
  // Empty TX polls the bus. Return every byte, including any single-wire echo.
  Bytes transfer(View tx, unsigned waitMs);

 private:
  Link& link_;
  Bytes pending_;
  ServiceBus bus_;
};
}  // namespace dct3
