#include "json.hpp"
#include "core.hpp"
#include <cctype>
#include <cstdlib>
#include <sstream>

namespace dct3 {
namespace {
[[noreturn]] void bad(const std::string& why) { throw Error("Invalid JSON: " + why); }
void appendUtf8(std::string& out, uint32_t cp) {
  if (cp <= 0x7F) out.push_back(char(cp));
  else if (cp <= 0x7FF) {
    out.push_back(char(0xC0 | (cp >> 6)));
    out.push_back(char(0x80 | (cp & 0x3F)));
  } else if (cp <= 0xFFFF) {
    out.push_back(char(0xE0 | (cp >> 12)));
    out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(char(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(char(0xF0 | (cp >> 18)));
    out.push_back(char(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(char(0x80 | (cp & 0x3F)));
  }
}
struct Parser {
  std::string_view text;
  size_t pos = 0;
  void ws() {
    while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\r' ||
                                 text[pos] == '\n'))
      ++pos;
  }
  char take() {
    if (pos >= text.size()) bad("unexpected end");
    return text[pos++];
  }
  void expect(char c) {
    ws();
    if (pos >= text.size() || text[pos] != c)
      bad(std::string("expected '") + c + "' at offset " + std::to_string(pos));
    ++pos;
  }
  bool literal(std::string_view word) {
    ws();
    if (text.substr(pos, word.size()) != word) return false;
    pos += word.size();
    return true;
  }
  uint32_t hex4() {
    uint32_t n = 0;
    for (int i = 0; i < 4; ++i) {
      char c = take();
      n <<= 4;
      if (c >= '0' && c <= '9') n |= uint32_t(c - '0');
      else if (c >= 'a' && c <= 'f') n |= uint32_t(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') n |= uint32_t(c - 'A' + 10);
      else bad("bad unicode escape at offset " + std::to_string(pos - 1));
    }
    return n;
  }
  std::string string() {
    expect('"');
    std::string out;
    while (true) {
      char c = take();
      if (c == '"') return out;
      if (c != '\\') {
        if (unsigned(c) < 0x20) bad("control character in string");
        out.push_back(c);
        continue;
      }
      char e = take();
      switch (e) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
          uint32_t cp = hex4();
          if (cp >= 0xD800 && cp <= 0xDBFF) {
            if (pos + 2 > text.size() || text[pos] != '\\' || text[pos + 1] != 'u')
              bad("unpaired high surrogate");
            pos += 2;
            uint32_t low = hex4();
            if (low < 0xDC00 || low > 0xDFFF) bad("bad low surrogate");
            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
          } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            bad("unpaired low surrogate");
          }
          appendUtf8(out, cp);
          break;
        }
        default: bad("bad string escape");
      }
    }
  }
  Json value() {
    ws();
    if (pos >= text.size()) bad("unexpected end");
    char c = text[pos];
    if (c == '{') {
      ++pos;
      Json::Object obj;
      ws();
      if (pos < text.size() && text[pos] == '}') {
        ++pos;
        return Json(std::move(obj));
      }
      while (true) {
        ws();
        if (pos >= text.size() || text[pos] != '"') bad("object key must be a string");
        auto key = string();
        expect(':');
        auto v = value();
        if (!obj.emplace(std::move(key), std::move(v)).second)
          bad("duplicate object key");
        ws();
        if (pos >= text.size()) bad("unterminated object");
        if (text[pos] == '}') {
          ++pos;
          return Json(std::move(obj));
        }
        if (text[pos] != ',') bad("expected ',' or '}'");
        ++pos;
      }
    }
    if (c == '[') {
      ++pos;
      Json::Array arr;
      ws();
      if (pos < text.size() && text[pos] == ']') {
        ++pos;
        return Json(std::move(arr));
      }
      while (true) {
        arr.push_back(value());
        ws();
        if (pos >= text.size()) bad("unterminated array");
        if (text[pos] == ']') {
          ++pos;
          return Json(std::move(arr));
        }
        if (text[pos] != ',') bad("expected ',' or ']'");
        ++pos;
      }
    }
    if (c == '"') return Json(string());
    if (literal("true")) return Json(true);
    if (literal("false")) return Json(false);
    if (literal("null")) return Json(nullptr);
    if (c == '-' || (c >= '0' && c <= '9')) {
      size_t start = pos;
      if (text[pos] == '-') ++pos;
      if (pos >= text.size() || !std::isdigit(static_cast<unsigned char>(text[pos])))
        bad("bad number");
      while (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos]))) ++pos;
      if (pos < text.size() && (text[pos] == '.' || text[pos] == 'e' || text[pos] == 'E'))
        bad("fractional numbers are not supported");
      auto slice = text.substr(start, pos - start);
      std::string tmp(slice);
      errno = 0;
      char* end = nullptr;
      long long n = std::strtoll(tmp.c_str(), &end, 10);
      if (errno || !end || *end) bad("number out of range");
      return Json(int64_t(n));
    }
    bad("unexpected character at offset " + std::to_string(pos));
  }
};
void escapeString(std::string& out, const std::string& s) {
  out.push_back('"');
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          static const char* digits = "0123456789abcdef";
          out += "\\u00";
          out.push_back(digits[c >> 4]);
          out.push_back(digits[c & 15]);
        } else out.push_back(char(c));
    }
  }
  out.push_back('"');
}
void newline(std::string& out, int indent, int depth) {
  if (indent < 0) return;
  out.push_back('\n');
  out.append(size_t(indent * depth), ' ');
}
}  // namespace

bool Json::asBool(bool fallback) const {
  return isBool() ? std::get<bool>(value) : fallback;
}
int64_t Json::asInt(int64_t fallback) const {
  if (isNumber()) return std::get<int64_t>(value);
  if (isBool()) return std::get<bool>(value) ? 1 : 0;
  return fallback;
}
const std::string& Json::asString() const {
  if (!isString()) throw Error("JSON value is not a string");
  return std::get<std::string>(value);
}
std::string Json::stringOr(std::string fallback) const {
  return isString() ? std::get<std::string>(value) : std::move(fallback);
}
Json::Array& Json::array() {
  if (!isArray()) value = Array{};
  return std::get<Array>(value);
}
const Json::Array& Json::array() const {
  if (!isArray()) throw Error("JSON value is not an array");
  return std::get<Array>(value);
}
Json::Object& Json::object() {
  if (!isObject()) value = Object{};
  return std::get<Object>(value);
}
const Json::Object& Json::object() const {
  if (!isObject()) throw Error("JSON value is not an object");
  return std::get<Object>(value);
}
Json& Json::operator[](const std::string& key) {
  if (!isObject()) value = Object{};
  return object()[key];
}
const Json& Json::operator[](const std::string& key) const { return at(key); }
const Json& Json::at(const std::string& key) const {
  const auto& obj = object();
  auto it = obj.find(key);
  if (it == obj.end()) throw Error("Missing JSON key '" + key + "'");
  return it->second;
}
bool Json::contains(const std::string& key) const {
  return isObject() && std::get<Object>(value).contains(key);
}
void Json::push(Json v) { array().push_back(std::move(v)); }
void Json::dumpTo(std::string& out, int indent, int depth) const {
  if (isNull()) out += "null";
  else if (isBool()) out += std::get<bool>(value) ? "true" : "false";
  else if (isNumber()) out += std::to_string(std::get<int64_t>(value));
  else if (isString()) {
    escapeString(out, std::get<std::string>(value));
  } else if (isArray()) {
    const auto& arr = std::get<Array>(value);
    if (arr.empty()) {
      out += "[]";
      return;
    }
    out.push_back('[');
    for (size_t i = 0; i < arr.size(); ++i) {
      if (i) out.push_back(',');
      newline(out, indent, depth + 1);
      arr[i].dumpTo(out, indent, depth + 1);
    }
    newline(out, indent, depth);
    out.push_back(']');
  } else {
    const auto& obj = std::get<Object>(value);
    if (obj.empty()) {
      out += "{}";
      return;
    }
    out.push_back('{');
    size_t i = 0;
    for (const auto& [key, val] : obj) {
      if (i++) out.push_back(',');
      newline(out, indent, depth + 1);
      escapeString(out, key);
      out += (indent < 0 ? ":" : ": ");
      val.dumpTo(out, indent, depth + 1);
    }
    newline(out, indent, depth);
    out.push_back('}');
  }
}
std::string Json::dump(int indent) const {
  std::string out;
  dumpTo(out, indent, 0);
  if (indent >= 0) out.push_back('\n');
  return out;
}
Json parseJson(std::string_view text) {
  Parser p{text};
  // Tolerate a UTF-8 BOM on files created by Windows editors.
  if (text.size() >= 3 && unsigned(static_cast<unsigned char>(text[0])) == 0xEF &&
      unsigned(static_cast<unsigned char>(text[1])) == 0xBB &&
      unsigned(static_cast<unsigned char>(text[2])) == 0xBF)
    p.pos = 3;
  auto v = p.value();
  p.ws();
  if (p.pos != p.text.size()) bad("trailing data at offset " + std::to_string(p.pos));
  return v;
}
}  // namespace dct3
