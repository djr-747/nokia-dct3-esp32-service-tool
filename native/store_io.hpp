#pragma once
// On-disk representation shared by the store and the portable archive codec.
#include "core.hpp"
#include "json.hpp"

namespace dct3::store_io {
bool validSha(std::string_view sha);
bool validId(std::string_view id);
Json readJsonFile(const fs::path& path);
void writeReplace(const fs::path& path, View data);
void writeJsonReplace(const fs::path& path, const Json& value);
}  // namespace dct3::store_io
