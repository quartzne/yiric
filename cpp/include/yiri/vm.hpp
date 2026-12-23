#pragma once

#include "yiri/ast.hpp"
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace yiri {
namespace vm {
struct CowStats {
  uint64_t vec_copies = 0, vec_elems = 0;
  uint64_t field_copies = 0, field_elems = 0;
  uint64_t str_copies = 0, str_bytes = 0;
  uint64_t map_copies = 0, map_elems = 0;
};
extern CowStats g_cow;

struct Val {
  enum class K { Nil, Int, UInt, Float, Bool, Str, Vec, Map, Struct };

  K k = K::Nil;
  bool b = false;
  int64_t i = 0;
  uint64_t u = 0;
  double f = 0;
  std::shared_ptr<std::string> s;
  std::shared_ptr<std::vector<Val>> vec;
  std::shared_ptr<std::vector<std::pair<std::string, Val>>> map;
  const TypeName* mval = nullptr;
  std::string sv;
  std::shared_ptr<std::vector<Val>> fields;

  static Val mk_int(int64_t v) { Val x; x.k = K::Int; x.i = v; return x; }
  static Val mk_uint(uint64_t v) { Val x; x.k = K::UInt; x.u = v; return x; }
  static Val mk_float(double v) { Val x; x.k = K::Float; x.f = v; return x; }
  static Val mk_bool(bool v) { Val x; x.k = K::Bool; x.b = v; return x; }
  static Val mk_str(std::string v) {
    Val x; x.k = K::Str;
    g_cow.str_copies++;
    g_cow.str_bytes += v.size();
    x.s = std::make_shared<std::string>(std::move(v));
    return x;
  }
  static Val mk_vec() {
    Val x; x.k = K::Vec;
    x.vec = std::make_shared<std::vector<Val>>();
    return x;
  }
  static Val mk_map() {
    Val x; x.k = K::Map;
    x.map = std::make_shared<std::vector<std::pair<std::string, Val>>>();
    return x;
  }
  static Val mk_struct() {
    Val x; x.k = K::Struct;
    x.fields = std::make_shared<std::vector<Val>>();
    return x;
  }

  const std::string& str() const { return *s; }
  const std::vector<Val>& fields_ref() const { return *fields; }
  void f_mut() {
    if (fields.use_count() > 1) {
      g_cow.field_copies++;
      g_cow.field_elems += fields->size();
      fields = std::make_shared<std::vector<Val>>(*fields);
    }
  }

  bool truthy() const {
    switch (k) {
      case K::Bool: return b;
      case K::Int: return i != 0;
      case K::UInt: return u != 0;
      case K::Float: return f != 0.0;
      case K::Str: return s && !s->empty();
      case K::Vec: return vec && !vec->empty();
      case K::Map: return map && !map->empty();
      default: return false;
    }
  }

  void map_mut() {
    if (!map) {
      map = std::make_shared<std::vector<std::pair<std::string, Val>>>();
    } else if (map.use_count() > 1) {
      g_cow.map_copies++;
      g_cow.map_elems += map->size();
      map = std::make_shared<std::vector<std::pair<std::string, Val>>>(*map);
    }
  }

  const std::vector<Val>& v() const { return *vec; }
  void v_mut() {
    if (vec.use_count() > 1) {
      g_cow.vec_copies++;
      g_cow.vec_elems += vec->size();
      vec = std::make_shared<std::vector<Val>>(*vec);
    }
  }

  std::string render() const;
};

struct Step {
  enum class Kind { Field, IndexVec } k = Kind::Field;
  std::string f;
  int64_t i = 0;
};

struct Cell {
  Val v;
  bool alias = false;
  std::shared_ptr<Cell> base;
  std::vector<Step> path;
};

struct LHS {
  std::shared_ptr<Cell> cell;
  std::vector<Step> path;
};

struct Program {
  std::unordered_map<std::string, const FnDecl*> fns;
  std::unordered_map<std::string, const StructDecl*> structs;
  std::unordered_map<std::string, int64_t> enum_tags;
  std::unordered_map<std::string, const Item*> item_consts;
};

int run_host(const Program& prog, const std::string& entry,
             const std::vector<std::string>& argv, std::string& err);

}
}
