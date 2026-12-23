#include "json.hpp"
#include <optional>
#include <string_view>

namespace yiri::json {
namespace {
constexpr int kMaxDepth = 128;

void append_utf8(std::string& out, uint32_t cp) {
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

struct Parser {
  std::string_view s;
  size_t i = 0;
  int depth = 0;

  explicit Parser(std::string_view in) : s(in) {}

  std::string err(const std::string& msg) const { return msg + " at byte " + std::to_string(i); }

  std::optional<unsigned char> peek() const {
    if (i >= s.size()) return std::nullopt;
    return static_cast<unsigned char>(s[i]);
  }

  std::optional<unsigned char> bump() {
    auto c = peek();
    if (c) i += 1;
    return c;
  }

  void skip_ws() {
    while (true) {
      auto c = peek();
      if (!c) break;
      if (*c == ' ' || *c == '\t' || *c == '\n' || *c == '\r')
        i += 1;
      else
        break;
    }
  }

  bool expect(unsigned char c, std::string& e) {
    skip_ws();
    auto got = bump();
    if (got && *got == c) return true;
    if (got) {
      e = err(std::string("expected '") + static_cast<char>(c) + "' got '" +
              static_cast<char>(*got) + "'");
    } else {
      e = err(std::string("expected '") + static_cast<char>(c) + "', got end of input");
    }
    return false;
  }

  bool parse_value(Json& out, std::string& e);
  bool parse_lit(std::string_view lit, Json v, Json& out, std::string& e);
  bool parse_number(Json& out, std::string& e);
  bool parse_hex4(uint32_t& out, std::string& e);
  bool parse_string(std::string& out, std::string& e);
  bool parse_array(Json& out, std::string& e);
  bool parse_object(Json& out, std::string& e);
};

bool Parser::parse_lit(std::string_view lit, Json v, Json& out, std::string& e) {
  for (unsigned char b : lit) {
    if (bump() != b) {
      e = err(std::string("invalid literal, expected ") + std::string(lit));
      return false;
    }
  }
  out = std::move(v);
  return true;
}

bool Parser::parse_number(Json& out, std::string& e) {
  const size_t start = i;
  auto digits = [&]() {
    const size_t from = i;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') i += 1;
    return i > from;
  };
  std::string bad;
  auto not_whole = [&]() {
    if (bad.empty()) bad = err("only unsigned integers are allowed in the manifest");
  };
  if (peek() == static_cast<unsigned char>('-')) {
    not_whole();
    i += 1;
  }
  bool ok = digits();
  const auto text = s.substr(start, i - start);
  if (ok && peek() == static_cast<unsigned char>('.')) {
    not_whole();
    i += 1;
    ok = digits();
  }
  if (ok && (peek() == static_cast<unsigned char>('e') || peek() == static_cast<unsigned char>('E'))) {
    not_whole();
    i += 1;
    if (peek() == static_cast<unsigned char>('+') || peek() == static_cast<unsigned char>('-')) i += 1;
    ok = digits();
  }
  if (!ok) {
    e = err("expected a digit");
    return false;
  }
  uint64_t v = 0;
  if (bad.empty()) {
    for (char c : text) {
      const auto d = static_cast<uint64_t>(c - '0');
      if (v > (UINT64_MAX - d) / 10) {
        bad = err("integer out of range");
        break;
      }
      v = v * 10 + d;
    }
  }
  out = Json::number(bad.empty() ? v : 0);
  out.not_u64 = std::move(bad);
  return true;
}

bool Parser::parse_hex4(uint32_t& out, std::string& e) {
  out = 0;
  for (int k = 0; k < 4; k++) {
    auto c = bump();
    uint32_t d = 0;
    if (c && *c >= '0' && *c <= '9')
      d = *c - '0';
    else if (c && *c >= 'a' && *c <= 'f')
      d = *c - 'a' + 10;
    else if (c && *c >= 'A' && *c <= 'F')
      d = *c - 'A' + 10;
    else {
      e = err("expected four hex digits after \\u");
      return false;
    }
    out = out * 16 + d;
  }
  return true;
}

bool Parser::parse_string(std::string& out, std::string& e) {
  if (!expect('"', e)) return false;
  out.clear();
  while (true) {
    auto oc = bump();
    if (!oc) {
      e = err("unterminated string");
      return false;
    }
    unsigned char c = *oc;
    if (c == '"') return true;
    if (c == '\\') {
      auto esc = bump();
      if (!esc) {
        e = err("unterminated string escape");
        return false;
      }
      switch (*esc) {
        case '"':
          out.push_back('"');
          break;
        case '\\':
          out.push_back('\\');
          break;
        case '/':
          out.push_back('/');
          break;
        case 'n':
          out.push_back('\n');
          break;
        case 't':
          out.push_back('\t');
          break;
        case 'r':
          out.push_back('\r');
          break;
        case 'b':
          out.push_back('\b');
          break;
        case 'f':
          out.push_back('\f');
          break;
        case 'u': {
          uint32_t cp = 0;
          if (!parse_hex4(cp, e)) return false;
          if (cp >= 0xD800 && cp <= 0xDBFF) {
            uint32_t lo = 0;
            if (!(i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u')) {
              e = err("unpaired surrogate in \\u escape");
              return false;
            }
            i += 2;
            if (!parse_hex4(lo, e)) return false;
            if (lo < 0xDC00 || lo > 0xDFFF) {
              e = err("unpaired surrogate in \\u escape");
              return false;
            }
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
          } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            e = err("unpaired surrogate in \\u escape");
            return false;
          }
          append_utf8(out, cp);
          break;
        }
        default:
          e = err(std::string("unknown escape '\\") + static_cast<char>(*esc) + "'");
          return false;
      }
      continue;
    }
    if (c < 0x20) {
      e = err("unescaped control character in string");
      return false;
    }
    size_t need = 1;
    if (c >= 0xF0)
      need = 4;
    else if (c >= 0xE0)
      need = 3;
    else if (c >= 0xC0)
      need = 2;
    out.push_back(static_cast<char>(c));
    for (size_t k = 1; k < need && i < s.size(); k++) {
      const auto cc = static_cast<unsigned char>(s[i]);
      if (cc < 0x80 || cc > 0xBF) break;
      out.push_back(static_cast<char>(cc));
      i += 1;
    }
  }
}

bool Parser::parse_array(Json& out, std::string& e) {
  if (!expect('[', e)) return false;
  skip_ws();
  Json arr;
  arr.kind = Json::Kind::Array;
  if (peek() == static_cast<unsigned char>(']')) {
    i += 1;
    out = std::move(arr);
    return true;
  }
  while (true) {
    Json item;
    if (!parse_value(item, e)) return false;
    arr.a.push_back(std::move(item));
    skip_ws();
    auto c = peek();
    if (c == static_cast<unsigned char>(',')) {
      i += 1;
      continue;
    }
    if (c == static_cast<unsigned char>(']')) {
      i += 1;
      out = std::move(arr);
      return true;
    }
    e = err("expected ',' or ']' in array");
    return false;
  }
}

bool Parser::parse_object(Json& out, std::string& e) {
  if (!expect('{', e)) return false;
  skip_ws();
  Json obj;
  obj.kind = Json::Kind::Object;
  if (peek() == static_cast<unsigned char>('}')) {
    i += 1;
    out = std::move(obj);
    return true;
  }
  while (true) {
    skip_ws();
    std::string key;
    if (!parse_string(key, e)) return false;
    if (!expect(':', e)) return false;
    Json value;
    if (!parse_value(value, e)) return false;
    obj.o.insert_or_assign(std::move(key), std::move(value));
    skip_ws();
    auto c = peek();
    if (c == static_cast<unsigned char>(',')) {
      i += 1;
      continue;
    }
    if (c == static_cast<unsigned char>('}')) {
      i += 1;
      out = std::move(obj);
      return true;
    }
    e = err("expected ',' or '}' in object");
    return false;
  }
}

bool Parser::parse_value(Json& out, std::string& e) {
  skip_ws();
  auto c = peek();
  if (!c) {
    e = err("unexpected end of input");
    return false;
  }
  switch (*c) {
    case '{':
    case '[': {
      if (depth >= kMaxDepth) {
        e = err("JSON nested more than " + std::to_string(kMaxDepth) + " levels deep");
        return false;
      }
      depth += 1;
      const bool ok = *c == '{' ? parse_object(out, e) : parse_array(out, e);
      depth -= 1;
      return ok;
    }
    case '"': {
      std::string s;
      if (!parse_string(s, e)) return false;
      out = Json::str(std::move(s));
      return true;
    }
    case 't':
      return parse_lit("true", Json::boolean(true), out, e);
    case 'f':
      return parse_lit("false", Json::boolean(false), out, e);
    case 'n':
      return parse_lit("null", Json::null(), out, e);
    default:
      if (*c == '-' || (*c >= '0' && *c <= '9')) return parse_number(out, e);
      e = err(std::string("unexpected '") + static_cast<char>(*c) + "'");
      return false;
  }
}

std::string_view strip_bom(std::string_view text) {
  if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF &&
      static_cast<unsigned char>(text[1]) == 0xBB && static_cast<unsigned char>(text[2]) == 0xBF)
    return text.substr(3);
  return text;
}

}

bool parse(const std::string& text, Json& out, std::string& err) {
  Parser p(strip_bom(text));
  if (!p.parse_value(out, err)) return false;
  p.skip_ws();
  if (p.i != p.s.size()) {
    err = p.err("trailing data after JSON value");
    return false;
  }
  return true;
}

}
