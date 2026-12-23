#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace yiri::json {

struct Json {
  enum class Kind { Null, Bool, Number, String, Array, Object };
  Kind kind = Kind::Null;
  bool b = false;
  uint64_t n = 0;
  std::string not_u64;
  std::string s;
  std::vector<Json> a;
  std::unordered_map<std::string, Json> o;

  static Json null() { return {}; }
  static Json boolean(bool v) {
    Json j;
    j.kind = Kind::Bool;
    j.b = v;
    return j;
  }
  static Json number(uint64_t v) {
    Json j;
    j.kind = Kind::Number;
    j.n = v;
    return j;
  }
  static Json str(std::string v) {
    Json j;
    j.kind = Kind::String;
    j.s = std::move(v);
    return j;
  }

  bool as_object(const std::unordered_map<std::string, Json>*& out, std::string& err) const {
    if (kind != Kind::Object) {
      err = "expected JSON object";
      return false;
    }
    out = &o;
    return true;
  }
  bool as_array(const std::vector<Json>*& out, std::string& err) const {
    if (kind != Kind::Array) {
      err = "expected JSON array";
      return false;
    }
    out = &a;
    return true;
  }
  bool as_str(const std::string*& out, std::string& err) const {
    if (kind != Kind::String) {
      err = "expected JSON string";
      return false;
    }
    out = &s;
    return true;
  }
  bool as_u64(uint64_t& out, std::string& err) const {
    if (kind != Kind::Number) {
      err = "expected JSON number";
      return false;
    }
    if (!not_u64.empty()) {
      err = not_u64;
      return false;
    }
    out = n;
    return true;
  }
  bool as_u32(uint32_t& out, std::string& err) const {
    uint64_t n64 = 0;
    if (!as_u64(n64, err)) return false;
    if (n64 > 0xffffffffull) {
      err = "integer does not fit in uint32";
      return false;
    }
    out = static_cast<uint32_t>(n64);
    return true;
  }
  bool as_bool(bool& out, std::string& err) const {
    if (kind != Kind::Bool) {
      err = "expected JSON bool";
      return false;
    }
    out = b;
    return true;
  }
};

bool parse(const std::string& text, Json& out, std::string& err);

}
