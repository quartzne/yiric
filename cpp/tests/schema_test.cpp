#include "../manifest/json.hpp"
#include "yiri/manifest.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using yiri::json::Json;
using Kind = Json::Kind;

static int g_fail = 0;

#define CHECK(cond)                                                                 \
  do {                                                                              \
    if (!(cond)) {                                                                  \
      std::cerr << "fail: " << #cond << " (" << __FILE__ << ":" << __LINE__ << ")\n"; \
      g_fail++;                                                                     \
    }                                                                               \
  } while (0)

static std::string read_file(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream os;
  os << in.rdbuf();
  return os.str();
}

static fs::path repo_root() {
  const fs::path here(std::u8string(reinterpret_cast<const char8_t*>(__FILE__)));
  return here.parent_path().parent_path().parent_path();
}

static const Json* field(const Json& o, const std::string& key) {
  return o.o.find(key);
}

static bool same(const Json& a, const Json& b) {
  return a.kind == b.kind && a.b == b.b && a.n == b.n && a.not_u64 == b.not_u64 && a.s == b.s;
}

static bool is_type(const Json& v, const std::string& type) {
  if (type == "object") return v.kind == Kind::Object;
  if (type == "array") return v.kind == Kind::Array;
  if (type == "string") return v.kind == Kind::String;
  if (type == "boolean") return v.kind == Kind::Bool;
  if (type == "integer") return v.kind == Kind::Number && v.not_u64.empty();
  std::cerr << "fail: the checker does not know the type `" << type << "`\n";
  g_fail++;
  return false;
}

static std::string violation(const Json& root, const Json& rule, const Json& v, const std::string& at) {
  for (const auto& [word, arg_at] : rule.o.index) {
    const Json& arg = rule.o.values[arg_at];
    if (word == "$schema" || word == "$id" || word == "$defs" || word == "title" || word == "description") {
      continue;
    } else if (word == "$ref") {
      const std::string prefix = "#/$defs/";
      const Json* defs = field(root, "$defs");
      const Json* target = defs && arg.s.rfind(prefix, 0) == 0 ? field(*defs, arg.s.substr(prefix.size())) : nullptr;
      if (!target) return at + ": unknown $ref " + arg.s;
      if (auto e = violation(root, *target, v, at); !e.empty()) return e;
    } else if (word == "type") {
      if (!is_type(v, arg.s)) return at + ": is not of type " + arg.s;
    } else if (word == "const") {
      if (!same(v, arg)) return at + ": is not the only value allowed";
    } else if (word == "enum") {
      if (std::none_of(arg.a.begin(), arg.a.end(), [&](const Json& a) { return same(v, a); }))
        return at + ": `" + v.s + "` is not one of the values";
    } else if (word == "required") {
      for (const auto& name : arg.a)
        if (v.kind == Kind::Object && !field(v, name.s)) return at + ": lacks " + name.s;
    } else if (word == "properties") {
      for (const auto& [name, sub] : arg.o.index)
        if (const Json* x = v.kind == Kind::Object ? field(v, name) : nullptr)
          if (auto e = violation(root, arg.o.values[sub], *x, at + "." + name); !e.empty()) return e;
    } else if (word == "additionalProperties" && arg.kind == Kind::Bool) {
      const Json* known = field(rule, "properties");
      for (const auto& [name, x] : v.o.index)
        if (!arg.b && !(known && field(*known, name))) return at + ": may not have " + name;
    } else if (word == "items") {
      for (size_t i = 0; i < v.a.size(); i++)
        if (auto e = violation(root, arg, v.a[i], at + "[" + std::to_string(i) + "]"); !e.empty()) return e;
    } else if (word == "minItems") {
      if (v.kind == Kind::Array && v.a.size() < arg.n) return at + ": has too few items";
    } else if (word == "maxItems") {
      if (v.kind == Kind::Array && v.a.size() > arg.n) return at + ": has too many items";
    } else if (word == "minLength") {
      if (v.kind == Kind::String && v.s.size() < arg.n) return at + ": is too short";
    } else if (word == "minimum") {
      if (v.kind == Kind::Number && v.n < arg.n) return at + ": is too small";
    } else if (word == "maximum") {
      if (v.kind == Kind::Number && v.n > arg.n) return at + ": is too large";
    } else {
      std::cerr << "fail: the checker does not know the word `" << word << "`\n";
      g_fail++;
    }
  }
  return {};
}

static Json g_schema;

static std::string by_schema(const std::string& text) {
  Json v;
  std::string err;
  if (!yiri::json::parse(text, v, err)) return "not JSON: " + err;
  return violation(g_schema, g_schema, v, "$");
}

static std::string by_reader(const std::string& text) {
  yiri::Manifest m;
  std::string err;
  return yiri::Manifest::from_json(text, m, err) ? std::string() : err;
}

static const char* BASE = R"({
  "schema": 1,@R@
  "kernels": [ {
    "name": "k", "schedule": "megakernel", "numthreads": [64, 1, 1],@K@
    "stages": [ { @S@"entry": "k", "dispatch": "rays", "per_bounce": false } ],
    "bindings": [
      { "slot": 0, "name": "o", "kind": "buffer", "stride": 4, "generated": false },
      { "slot": 1, "name": "s", "kind": "buffer", "generated": true, @B@"stride": 16, "domain": "rays" }
    ]
  } ]
})";

static std::string with(const std::string& place, const std::string& what) {
  std::string t = BASE;
  for (const char* p : {"@R@", "@K@", "@S@", "@B@"}) {
    const std::string put = place == p ? what + "," : "";
    const size_t at = t.find(p);
    CHECK(at != std::string::npos);
    t.replace(at, 3, put);
  }
  return t;
}

static std::string swapped(const std::string& from, const std::string& to) {
  std::string t = with("", "");
  const size_t at = t.find(from);
  CHECK(at != std::string::npos);
  t.replace(at, from.size(), to);
  return t;
}

static void unknown_fields_are_allowed() {
  CHECK(by_schema(with("", "")).empty());
  CHECK(by_reader(with("", "")).empty());
  for (const char* place : {"@R@", "@K@", "@S@", "@B@"}) {
    for (const char* value : {"null", "true", "\"text\"", "7", "-1", "0.5", "-2.5e-3", "1E+400", "36893488147419103232",
                              "[1, -2, {\"a\": 0.1}]", "{\"stride\": -4, \"domain\": \"extent\"}"}) {
      const std::string text = with(place, std::string("\"x_later\": ") + value);
      const std::string s = by_schema(text);
      const std::string r = by_reader(text);
      if (!s.empty() || !r.empty()) {
        std::cerr << "fail: x_later = " << value << " at " << place << ": schema `" << s << "`, reader `" << r << "`\n";
        g_fail++;
      }
    }
  }
}

static void known_fields_stay_strict() {
  struct Case {
    const char* from;
    const char* to;
    bool reader;
  };
  const Case cases[] = {
      {"\"schema\": 1", "\"schema\": 2", true},
      {"\"schema\": 1", "\"schema\": \"1\"", true},
      {"\"schema\": 1,", "", true},
      {"\"kernels\": [", "\"kernel\": [", true},
      {"\"numthreads\": [64, 1, 1]", "\"numthreads\": [64, 1]", true},
      {"\"numthreads\": [64, 1, 1]", "\"numthreads\": [64, 0, 1]", true},
      {"\"numthreads\": [64, 1, 1]", "\"numthreads\": [64, -1, 1]", true},
      {"\"numthreads\": [64, 1, 1]", "\"numthreads\": [64, 1.5, 1]", true},
      {"\"numthreads\": [64, 1, 1],", "", true},
      {"\"megakernel\"", "\"hybrid\"", true},
      {"\"name\": \"k\", ", "", true},
      {"\"name\": \"k\", ", "\"name\": \"k\", \"sort_buckets\": 1025, ", true},
      {"\"name\": \"k\", ", "\"name\": \"k\", \"capacity\": 0, ", true},
      {"\"name\": \"k\", ", "\"name\": \"k\", \"bounces\": -3, ", true},
      {"\"dispatch\": \"rays\"", "\"dispatch\": \"tiles\"", true},
      {"\"per_bounce\": false", "\"per_bounce\": 0", true},
      {", \"per_bounce\": false", "", false},
      {"\"kind\": \"buffer\"", "\"kind\": \"texture4d\"", true},
      {"\"kind\": \"buffer\", ", "", false},
      {"\"slot\": 0", "\"slot\": -1", true},
      {"\"stride\": 16", "\"stride\": 0", true},
      {"\"stride\": 16", "\"stride\": \"16\"", true},
      {"\"domain\": \"rays\"", "\"domain\": \"tiles\"", true},
      {"\"domain\": \"rays\"", "\"domain\": \"extent\"", false},
      {"\"domain\": \"rays\"", "\"domain\": \"rays\", \"format\": \"bogus\"", true},
  };
  for (const auto& c : cases) {
    const std::string text = swapped(c.from, c.to);
    if (by_schema(text).empty()) {
      std::cerr << "fail: the schema accepts `" << c.from << "` -> `" << c.to << "`\n";
      g_fail++;
    }
    if (by_reader(text).empty() == c.reader) {
      std::cerr << "fail: the reader " << (c.reader ? "accepts" : "refuses") << " `" << c.from << "` -> `" << c.to << "`\n";
      g_fail++;
    }
  }
  CHECK(by_reader(swapped("\"stride\": 16", "\"stride\": 1.5")).find("only unsigned integers") != std::string::npos);
  CHECK(by_reader(swapped("\"stride\": 16", "\"stride\": 99999999999999999999")).find("out of range") !=
        std::string::npos);
  for (const char* bad : {"-", "1.", "1e", "--1", "+1", ".5", "1.e3"})
    CHECK(!by_reader(with("@K@", std::string("\"x_later\": ") + bad)).empty());
}

static void every_tracked_manifest_fits() {
  size_t n = 0;
  for (const char* dir : {"tests", "examples", "samples"}) {
    for (const auto& e : fs::recursive_directory_iterator(repo_root() / dir)) {
      const std::string name = e.path().filename().string();
      const std::string tail = ".yiri.json";
      if (name.size() < tail.size() || name.compare(name.size() - tail.size(), tail.size(), tail) != 0) continue;
      const std::string text = read_file(e.path());
      n++;
      if (auto s = by_schema(text); !s.empty()) {
        std::cerr << "fail: " << name << ": " << s << "\n";
        g_fail++;
      }
      if (auto r = by_reader(text); !r.empty()) {
        std::cerr << "fail: " << name << ": " << r << "\n";
        g_fail++;
      }
    }
  }
  std::cout << "schema_test: " << n << " manifests\n";
  CHECK(n >= 60);
}

int main() {
  std::string err;
  const std::string text = read_file(repo_root() / "schema" / "yiri-manifest-v1.schema.json");
  if (!yiri::json::parse(text, g_schema, err)) {
    std::cerr << "cannot read the schema file: " << err << "\n";
    return 1;
  }
  unknown_fields_are_allowed();
  known_fields_stay_strict();
  every_tracked_manifest_fits();
  if (g_fail) {
    std::cerr << g_fail << " check(s) failed\n";
    return 1;
  }
  std::cout << "schema_test: ok\n";
  return 0;
}
