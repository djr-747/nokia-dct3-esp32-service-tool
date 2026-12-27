#pragma once
#include "service.hpp"

namespace dct3 {
// Last operation in a provisioning session. Never replay this request.
void resetUiSettings(ServiceLink& link, ServiceBus bus, uint8_t seq,
                     const ServiceOptions& options, ServiceResult& result,
                     const std::function<void(const std::string&)>& log);
}  // namespace dct3
