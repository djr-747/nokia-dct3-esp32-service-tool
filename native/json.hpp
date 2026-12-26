#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace dct3 {
// A small self-contained JSON value used by the local profile and recipe
// store. It supports the JSON subset needed for manifests: null, booleans,
// signed 64-bit integers, strings, arrays and objects.
struct Json {
  using Array = std::vector<Json>;
  using Object = std::map<std::string, Json>;
  using Value = std::variant<std::nullptr_t, bool, int64_t, std::string, Array, Object>;

  Json() : value(nullptr) {}
  Json(std::nullptr_t) : value(nullptr) {}
  Json(bool b) : value(b) {}
  Json(int n) : value(int64_t(n)) {}
  Json(int64_t n) : value(n) {}
  Json(uint32_t n) : value(int64_t(n)) {}
  Json(std::string s) : value(std::move(s)) {}
  Json(const char* s) : value(std::string(s ? s : "")) {}
  Json(Array a) : value(std::move(a)) {}
  Json(Object o) : value(std::move(o)) {}

  Value value;

  static Json makeObject() { return Json(Object{}); }
  static Json makeArray() { return Json(Array{}); }

  bool isNull() const { return std::holds_alternative<std::nullptr_t>(value); }
  bool isBool() const { return std::holds_alternative<bool>(value); }
  bool isNumber() const { return std::holds_alternative<int64_t>(value); }
  bool isString() const { return std::holds_alternative<std::string>(value); }
  bool isArray() const { return std::holds_alternative<Array>(value); }
  bool isObject() const { return std::holds_alternative<Object>(value); }

  bool asBool(bool fallback = false) const;
  int64_t asInt(int64_t fallback = 0) const;
  const std::string& asString() const;
  std::string stringOr(std::string fallback = {}) const;
  Array& array();
  const Array& array() const;
  Object& object();
  const Object& object() const;

  Json& operator[](const std::string& key);
  const Json& operator[](const std::string& key) const;
  const Json& at(const std::string& key) const;
  bool contains(const std::string& key) const;
  void push(Json value);

  std::string dump(int indent = 2) const;
  void dumpTo(std::string& out, int indent, int depth) const;
};

Json parseJson(std::string_view text);
}  // namespace dct3
