#include "yiri/vm.hpp"
#include "yiri/compile.hpp"
#include "yiri_host_rt.hpp"
#include <cstdio>
#include <cstdlib>
#include <sstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif
#else
#include <sys/resource.h>
#endif

namespace yiri {
namespace vm {

CowStats g_cow;

std::string Val::render() const {
  switch (k) {
    case K::Nil: return "<nil>";
    case K::Int: return std::to_string(i);
    case K::UInt: return std::to_string(u);
    case K::Float: return yiri::float_to_str(f);
    case K::Bool: return b ? "true" : "false";
    case K::Str: return s ? *s : "";
    case K::Vec: {
      std::string o = "[";
      if (vec) {
        for (size_t n = 0; n < vec->size(); n++) {
          if (n) o += ", ";
          o += vec->at(n).render();
        }
      }
      o += "]";
      return o;
    }
    case K::Map: {
      std::string o = "{";
      if (map) {
        for (size_t n = 0; n < map->size(); n++) {
          if (n) o += ", ";
          o += "\"" + (*map)[n].first + "\": " + (*map)[n].second.render();
        }
      }
      o += "}";
      return o;
    }
    case K::Struct: {
      std::string o = sv + "{";
      for (size_t n = 0; n < fields->size(); n++) {
        if (n) o += ", ";
        o += fields->at(n).render();
      }
      o += "}";
      return o;
    }
  }
  return "<?>";
}

namespace {

struct AbortSignal {
  std::string msg;
};
enum class Flow { None, Break, Continue, Return };

constexpr uintptr_t kStackMargin = 48 * 1024;
constexpr uintptr_t kStackSlack = 256 * 1024;

inline uintptr_t stack_pos() {
#if defined(_MSC_VER) && !defined(__clang__)
  return reinterpret_cast<uintptr_t>(_AddressOfReturnAddress());
#else
  return reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
#endif
}

inline uintptr_t native_stack_floor() {
#ifdef _WIN32
  ULONG_PTR lo = 0, hi = 0;
  GetCurrentThreadStackLimits(&lo, &hi);
  if (hi <= lo + kStackMargin) return 0;
  return static_cast<uintptr_t>(lo) + kStackMargin;
#else
  struct rlimit rl;
  if (getrlimit(RLIMIT_STACK, &rl) != 0 || rl.rlim_cur == RLIM_INFINITY) return 0;
  const uintptr_t budget = static_cast<uintptr_t>(rl.rlim_cur);
  const uintptr_t here = stack_pos();
  if (budget <= kStackSlack + kStackMargin || here <= budget) return 0;
  return here - (budget - kStackSlack - kStackMargin);
#endif
}

inline bool has_call(const Expr& e) {
  if (e.kind == ExprKind::Call || e.kind == ExprKind::Method) return true;
  return (e.a && has_call(*e.a)) || (e.b && has_call(*e.b)) || (e.c && has_call(*e.c));
}
inline bool is_lvalue_chain(const Expr& e, bool pure = false) {
  switch (e.kind) {
    case ExprKind::Ident: return true;
    case ExprKind::Member: return is_lvalue_chain(*e.a, pure);
    case ExprKind::Index: return is_lvalue_chain(*e.a, pure) && !(pure && has_call(*e.b));
    default: return false;
  }
}

inline const TypeName* ty_ptr(const std::optional<TypeName>& t) { return t ? &*t : nullptr; }

inline const TypeName* map_value_type(const TypeName& t) {
  if (!t.inner || t.name.size() != 3 || t.name != "map") return nullptr;
  return t.inner2 ? t.inner2.get() : t.inner.get();
}

inline void coerce_to_declared(Val& v, const TypeName* ty) {
  if (!ty) return;
  switch (v.k) {
    case Val::K::Int:
      if (ty->name.size() == 5 && ty->name == "float") v = Val::mk_float((double)v.i);
      return;
    case Val::K::UInt:
      if (ty->name.size() == 5 && ty->name == "float") v = Val::mk_float((double)v.u);
      return;
    case Val::K::Map:
      if (const TypeName* mv = map_value_type(*ty)) v.mval = mv;
      return;
    default:
      return;
  }
}

inline int64_t as_int(const Val& v) {
  switch (v.k) {
    case Val::K::Int: return v.i;
    case Val::K::UInt: return (int64_t)v.u;
    case Val::K::Float:
      return (v.f >= -9223372036854775808.0 && v.f < 9223372036854775808.0)
                 ? (int64_t)v.f
                 : 0;
    case Val::K::Bool: return v.b ? 1 : 0;
    default: return 0;
  }
}
inline uint64_t as_uint(const Val& v) {
  switch (v.k) {
    case Val::K::Int: return (uint64_t)v.i;
    case Val::K::UInt: return v.u;
    case Val::K::Float:
      return (v.f >= 0.0 && v.f < 18446744073709551616.0) ? (uint64_t)v.f : 0;
    case Val::K::Bool: return v.b ? 1 : 0;
    default: return 0;
  }
}
inline int64_t wrap_add(int64_t a, int64_t b) {
  return (int64_t)((uint64_t)a + (uint64_t)b);
}
inline int64_t wrap_sub(int64_t a, int64_t b) {
  return (int64_t)((uint64_t)a - (uint64_t)b);
}
inline int64_t wrap_mul(int64_t a, int64_t b) {
  return (int64_t)((uint64_t)a * (uint64_t)b);
}
inline int64_t wrap_neg(int64_t a) { return (int64_t)(0ull - (uint64_t)a); }

inline int64_t wrap_div(int64_t a, int64_t b) {
  if (b == 0) return 0;
  if (b == -1) return wrap_neg(a);
  return a / b;
}
inline int64_t wrap_mod(int64_t a, int64_t b) {
  if (b == 0 || b == -1) return 0;
  return a % b;
}

inline double as_double(const Val& v) {
  switch (v.k) {
    case Val::K::Int: return (double)v.i;
    case Val::K::UInt: return (double)v.u;
    case Val::K::Float: return v.f;
    case Val::K::Bool: return v.b ? 1.0 : 0.0;
    default: return 0.0;
  }
}

inline bool is_builtin(const std::string& name) {
  return name == "read_file" || name == "write_file" || name == "print" ||
         name == "eprint" || name == "fail" || name == "parse_int" ||
         name == "parse_float" || name == "int_to_str" || name == "float_to_str" ||
         name == "args" || name == "str_len" || name == "str_byte" ||
         name == "str_slice" || name == "str_eq" || name == "str_from_byte" ||
         name == "run_cmd" || name == "run_argv" || name == "remove_file" ||
         name == "file_exists" || name == "make_dirs" || name == "try_write_file" ||
         name == "bytes_u32_at" || name == "f32_round" || name == "f32_bits" ||
         name == "f32_from_bits" || name == "i32_wrap" || name == "u32_wrap" ||
         name == "env_get" || name == "vec_new" || name == "map_new" || name == "run_all";
}

inline bool is_inout_builtin(const std::string& name) {
  return name == "str_push" || name == "bytes_push_u32" || name == "vec_grow" || name == "val_take";
}

struct Vm {
  const Program* pgm = nullptr;
  std::vector<std::string> argv;

  uint64_t st_evals = 0;
  uint64_t st_stmts = 0;
  uint64_t st_calls = 0;
  uint64_t st_str_cpy_bytes = 0;
  uint64_t st_mkstr_count = 0;
  uint64_t st_vmut_bytes = 0;
  uint64_t st_reads = 0;
  uint64_t st_writes = 0;
  uint64_t st_kind[9] = {0, 0, 0, 0, 0, 0, 0, 0, 0};
  Flow flow = Flow::None;
  Val ret_value;
  bool ret_has_value = false;

  struct Frame {
    struct Slot {
      const std::string* name;
      std::shared_ptr<Cell> cell;
    };
    std::vector<Slot> vars;
    Frame* parent = nullptr;

    std::shared_ptr<Cell>* find(const std::string& name) {
      for (Slot& s : vars)
        if (s.name == &name || *s.name == name) return &s.cell;
      return nullptr;
    }
    void bind(const std::string& name, std::shared_ptr<Cell> c) {
      if (auto* slot = find(name)) {
        *slot = std::move(c);
        return;
      }
      vars.push_back(Slot{&name, std::move(c)});
    }
  };
  std::unordered_map<std::string, std::shared_ptr<Cell>> globals;
  std::vector<std::string> fn_stack;
  uintptr_t stack_floor = 0;

  [[noreturn]] void abort(const std::string& msg) {
    std::string full = msg;
    if (!fn_stack.empty()) {
      full += "  [in ";
      constexpr size_t kMaxShown = 24;
      size_t shown = 0;
      for (size_t i = fn_stack.size(); i-- > 0;) {
        if (shown++ == kMaxShown) {
          full += "... +" + std::to_string(i + 1) + " more";
          break;
        }
        full += fn_stack[i];
        if (i) full += " -> ";
      }
      full += "]";
    }
    throw AbortSignal{full};
  }

  std::shared_ptr<Cell>* find_cell(Frame* fr, const std::string& name) {
    for (Frame* f = fr; f; f = f->parent)
      if (auto* slot = f->find(name)) return slot;
    auto it = globals.find(name);
    if (it != globals.end()) return &it->second;
    return nullptr;
  }

  LHS flatten(const LHS& l) {
    LHS out = l;
    while (out.cell && out.cell->alias) {
      LHS next;
      next.cell = out.cell->base;
      next.path = out.cell->path;
      for (auto& s : out.path) next.path.push_back(s);
      out = next;
    }
    return out;
  }

  Val read_cell(const std::shared_ptr<Cell>& c) {
    if (!c) abort("jit: null cell read");
    if (c->alias) {
      LHS l;
      l.cell = c->base;
      l.path = c->path;
      return read_lhs(l);
    }
    return c->v;
  }
  void write_cell(const std::shared_ptr<Cell>& c, const Val& v) {
    if (!c) abort("jit: null cell write");
    if (c->alias) {
      LHS l;
      l.cell = c->base;
      l.path = c->path;
      write_lhs(l, v);
      return;
    }
    c->v = v;
  }

  Val eval_expr(const Expr& e, Frame& env);
  LHS resolve_lhs(const Expr& e, Frame& env);
  Val read_lhs(const LHS& l);
  void write_lhs(const LHS& l, const Val& v);
  Val* place_of(const LHS& l);
  Val call_fn(const std::string& name, const std::vector<Val>* vals,
              const std::vector<std::shared_ptr<Cell>>* cells);
  Val call_builtin(const std::string& name, const std::vector<Val>& args);
  Val call_inout_builtin(const Expr& call, Frame& env);
  Val default_val(const TypeName& t, int depth = 0);
  Val map_default(const Val& m) { return m.mval ? default_val(*m.mval) : Val::mk_int(0); }
  void insert_default(const Expr& recv, Frame& env, const std::string& key, const Val& def);
  void exec_block(const Block& b, Frame& env);
  void exec_stmt(const Stmt& s, Frame& env);
};

LHS Vm::resolve_lhs(const Expr& e, Frame& env) {
  LHS out;
  if (e.kind == ExprKind::Ident) {
    auto* c = find_cell(&env, e.name);
    if (!c) abort("jit: unknown identifier `" + e.name + "` in assignment");
    out.cell = *c;
    return out;
  }
  if (e.kind == ExprKind::Member) {
    out = resolve_lhs(*e.a, env);
    Step st;
    st.k = Step::Kind::Field;
    st.f = e.name;
    out.path.push_back(std::move(st));
    return out;
  }
  if (e.kind == ExprKind::Index) {
    out = resolve_lhs(*e.a, env);
    Val idx = eval_expr(*e.b, env);
    Step st;
    st.k = Step::Kind::IndexVec;
    st.i = as_int(idx);
    out.path.push_back(std::move(st));
    return out;
  }
  abort("expression is not an lvalue");
  return out;
}

Val Vm::read_lhs(const LHS& l_in) {
  st_reads++;
  LHS l = flatten(l_in);
  if (!l.cell) abort("jit: null target cell");
  Val cur = l.cell->v;
  for (const Step& st : l.path) {
    if (st.k == Step::Kind::Field) {
      if (cur.k != Val::K::Struct) abort("jit: field access on non-struct");
      auto si = pgm->structs.find(cur.sv);
      if (si == pgm->structs.end()) abort("jit: unknown struct type `" + cur.sv + "`");
      const StructDecl* sd = si->second;
      bool found = false;
      for (size_t n = 0; n < sd->fields.size(); n++) {
        if (sd->fields[n].name == st.f) {
          if (n >= cur.fields->size()) abort("jit: struct field missing");
          cur = cur.fields->at(n);
          found = true;
          break;
        }
      }
      if (!found) abort("jit: no field `" + st.f + "` on struct `" + cur.sv + "`");
    } else {
      if (cur.k != Val::K::Vec) abort("jit: index on non-vec");
      if (!cur.vec) abort("jit: vec backing null");
      if (st.i < 0 || (size_t)st.i >= cur.vec->size()) abort("jit: index out of range");
      cur = cur.vec->at((size_t)st.i);
    }
  }
  return cur;
}

Val* Vm::place_of(const LHS& l_in) {
  LHS l = flatten(l_in);
  if (!l.cell) abort("jit: null write target");
  Val* cur = &l.cell->v;
  for (const Step& st : l.path) {
    if (st.k == Step::Kind::Field) {
      if (cur->k != Val::K::Struct) abort("jit: field write on non-struct");
      auto si = pgm->structs.find(cur->sv);
      if (si == pgm->structs.end()) abort("jit: unknown struct type `" + cur->sv + "`");
      const StructDecl* sd = si->second;
      bool found = false;
      for (size_t n = 0; n < sd->fields.size(); n++) {
        if (sd->fields[n].name == st.f) {
          cur->f_mut();
          if (n >= cur->fields->size()) cur->fields->resize(n + 1);
          cur = &cur->fields->at(n);
          found = true;
          break;
        }
      }
      if (!found) abort("jit: no field `" + st.f + "` on struct `" + cur->sv + "`");
    } else {
      if (cur->k != Val::K::Vec) abort("jit: index write on non-vec");
      if (!cur->vec) abort("jit: vec backing null");
      cur->v_mut();
      if (st.i < 0 || (size_t)st.i >= cur->vec->size()) abort("jit: index out of range");
      cur = &cur->vec->at((size_t)st.i);
    }
  }
  return cur;
}

void Vm::write_lhs(const LHS& l_in, const Val& v) {
  st_writes++;
  *place_of(l_in) = v;
}

Val Vm::call_builtin(const std::string& name, const std::vector<Val>& args) {
  auto need = [&](size_t n) {
    if (args.size() != n)
      abort("builtin `" + name + "` expects " + std::to_string(n) + " arg(s), got " +
            std::to_string(args.size()));
  };
  auto S = [&](const Val& v) -> const std::string& {
    if (v.k != Val::K::Str) abort("builtin `" + name + "` needs a string arg");
    return v.str();
  };
  if (name == "read_file") { need(1); return Val::mk_str(yiri::read_file(S(args[0]))); }
  if (name == "write_file") {
    need(2);
    yiri::write_file(S(args[0]), S(args[1]));
    return Val::mk_int(0);
  }
  if (name == "try_write_file") { need(2); return Val::mk_bool(yiri::try_write_file(S(args[0]), S(args[1]))); }
  if (name == "print") { need(1); yiri::print(S(args[0])); return Val::mk_int(0); }
  if (name == "eprint") { need(1); yiri::eprint(S(args[0])); return Val::mk_int(0); }
  if (name == "fail") { need(1); yiri::fail(S(args[0])); abort("unreachable"); }
  if (name == "parse_int") { need(1); return Val::mk_int(yiri::parse_int(S(args[0]))); }
  if (name == "parse_float") { need(1); return Val::mk_float(yiri::parse_float(S(args[0]))); }
  if (name == "int_to_str") { need(1); return Val::mk_str(yiri::int_to_str(as_int(args[0]))); }
  if (name == "float_to_str") { need(1); return Val::mk_str(yiri::float_to_str(as_double(args[0]))); }
  if (name == "args") {
    need(0);
    Val v = Val::mk_vec();
    for (auto& a : argv) v.vec->push_back(Val::mk_str(a));
    return v;
  }
  if (name == "str_len") { need(1); return Val::mk_int(yiri::str_len(S(args[0]))); }
  if (name == "str_byte") { need(2); return Val::mk_int(yiri::str_byte(S(args[0]), as_int(args[1]))); }
  if (name == "str_slice") {
    need(3);
    st_str_cpy_bytes += yiri::str_slice(S(args[0]), as_int(args[1]), as_int(args[2])).size();
    return Val::mk_str(yiri::str_slice(S(args[0]), as_int(args[1]), as_int(args[2])));
  }
  if (name == "str_eq") { need(2); return Val::mk_bool(yiri::str_eq(S(args[0]), S(args[1]))); }
  if (name == "str_from_byte") { need(1); return Val::mk_str(yiri::str_from_byte(as_int(args[0]))); }
  if (name == "run_cmd") { need(1); return Val::mk_int(yiri::run_cmd(S(args[0]))); }
  if (name == "run_argv") {
    need(2);
    const Val& exe = args[0];
    if (exe.k != Val::K::Str) abort("jit: run_argv exe must be a string");
    if (args[1].k != Val::K::Vec) abort("jit: run_argv args must be a vec<string>");
    std::vector<std::string> av;
    for (auto& a : args[1].v()) av.push_back(a.k == Val::K::Str ? a.str() : a.render());
    return Val::mk_int(yiri::run_argv(exe.str(), av));
  }
  if (name == "run_all") {
    need(2);
    if (args[1].k != Val::K::Vec) abort("jit: run_all args must be a vec<vec<string>>");
    std::vector<std::vector<std::string>> all;
    for (auto& one : args[1].v()) {
      if (one.k != Val::K::Vec) abort("jit: run_all args must be a vec<vec<string>>");
      all.emplace_back();
      for (auto& a : one.v()) all.back().push_back(S(a));
    }
    Val v = Val::mk_vec();
    for (auto& s : yiri::run_all(S(args[0]), all)) v.vec->push_back(Val::mk_str(std::move(s)));
    return v;
  }
  if (name == "remove_file") { need(1); yiri::remove_file(S(args[0])); return Val::mk_int(0); }
  if (name == "file_exists") { need(1); return Val::mk_bool(yiri::file_exists(S(args[0]))); }
  if (name == "make_dirs") { need(1); return Val::mk_bool(yiri::make_dirs(S(args[0]))); }
  if (name == "bytes_u32_at") { need(2); return Val::mk_int(yiri::bytes_u32_at(S(args[0]), as_int(args[1]))); }
  if (name == "f32_round") { need(1); return Val::mk_float(yiri::f32_round(as_double(args[0]))); }
  if (name == "f32_bits") { need(1); return Val::mk_int(yiri::f32_bits(as_double(args[0]))); }
  if (name == "f32_from_bits") { need(1); return Val::mk_float(yiri::f32_from_bits(as_int(args[0]))); }
  if (name == "i32_wrap") { need(1); return Val::mk_int(yiri::i32_wrap(as_int(args[0]))); }
  if (name == "u32_wrap") { need(1); return Val::mk_int(yiri::u32_wrap(as_int(args[0]))); }
  if (name == "env_get") {
    if (args.size() == 1) return Val::mk_str(yiri::env_get(S(args[0])));
    if (args.size() == 2) {
      Val v = Val::mk_str(yiri::env_get(S(args[0])));
      return v.str().empty() ? args[1] : v;
    }
    abort("jit: env_get expects 1 or 2 args");
  }
  if (name == "vec_new") { need(0); return Val::mk_vec(); }
  if (name == "map_new") { need(0); return Val::mk_map(); }
  abort("jit: unknown builtin `" + name + "`");
}

Val Vm::call_inout_builtin(const Expr& e, Frame& env) {
  const std::string& name = e.name;
  const size_t want = name == "val_take" ? 1 : name == "vec_grow" ? 3 : 2;
  if (e.args.size() != want)
    abort("builtin `" + name + "` expects " + std::to_string(want) + " arg(s), got " + std::to_string(e.args.size()));
  LHS l = resolve_lhs(*e.args[0].value, env);
  if (name == "val_take") {
    Val* p = place_of(l);
    Val r = std::move(*p);
    Val rest;
    switch (r.k) {
      case Val::K::Int: rest = Val::mk_int(0); break;
      case Val::K::UInt: rest = Val::mk_uint(0); break;
      case Val::K::Float: rest = Val::mk_float(0.0); break;
      case Val::K::Bool: rest = Val::mk_bool(false); break;
      case Val::K::Str: rest = Val::mk_str(""); break;
      case Val::K::Vec: rest = Val::mk_vec(); break;
      case Val::K::Map: rest = Val::mk_map(); rest.mval = r.mval; break;
      case Val::K::Struct: {
        TypeName t;
        t.name = r.sv;
        rest = default_val(t);
        break;
      }
      case Val::K::Nil: break;
    }
    *p = std::move(rest);
    st_writes++;
    return r;
  }
  Val x = eval_expr(*e.args[1].value, env);
  if (name == "vec_grow") {
    Val fill = eval_expr(*e.args[2].value, env);
    Val* p = place_of(l);
    if (p->k != Val::K::Vec) abort("jit: vec_grow needs a vec variable as its first argument");
    const int64_t n = as_int(x);
    if (n > 0 && static_cast<size_t>(n) > p->vec->size()) {
      p->v_mut();
      p->vec->resize(static_cast<size_t>(n), fill);
    }
    st_writes++;
    return Val::mk_int(0);
  }
  Val* p = place_of(l);
  if (p->k != Val::K::Str) abort("jit: `" + name + "` needs a string variable as its first argument");
  if (!p->s) {
    p->s = std::make_shared<std::string>();
  } else if (p->s.use_count() > 1) {
    g_cow.str_copies++;
    g_cow.str_bytes += p->s->size();
    p->s = std::make_shared<std::string>(*p->s);
  }
  if (name == "str_push") {
    if (x.k != Val::K::Str) abort("jit: str_push needs a string to append");
    yiri::str_push(*p->s, x.str());
  } else {
    yiri::bytes_push_u32(*p->s, as_int(x));
  }
  st_writes++;
  return Val::mk_int(0);
}

Val Vm::default_val(const TypeName& t, int depth) {
  if (depth > 32) abort("jit: type `" + t.name + "` nests too deeply");
  if (t.inner) {
    if (t.name == "vec") return Val::mk_vec();
    if (t.name == "map") {
      Val m = Val::mk_map();
      m.mval = map_value_type(t);
      return m;
    }
    return Val::mk_int(0);
  }
  if (t.name == "string") return Val::mk_str("");
  if (t.name == "float") return Val::mk_float(0.0);
  if (t.name == "bool") return Val::mk_bool(false);
  if (t.name == "uint") return Val::mk_uint(0);
  auto si = pgm->structs.find(t.name);
  if (si != pgm->structs.end()) {
    Val v = Val::mk_struct();
    v.sv = t.name;
    for (const FieldDecl& fd : si->second->fields) v.fields->push_back(default_val(fd.ty, depth + 1));
    return v;
  }
  return Val::mk_int(0);
}

void Vm::insert_default(const Expr& recv, Frame& env, const std::string& key, const Val& def) {
  Val* p = nullptr;
  try {
    p = place_of(resolve_lhs(recv, env));
  } catch (AbortSignal&) {
    return;
  }
  if (p->k != Val::K::Map) return;
  p->map_mut();
  p->map->push_back({key, def});
  st_writes++;
}

Val Vm::eval_expr(const Expr& e, Frame& env) {
  st_evals++;
  st_kind[(int)e.kind]++;
  switch (e.kind) {
    case ExprKind::Literal: {
      switch (e.lit.kind) {
        case LitKind::Int: return Val::mk_int((int64_t)e.lit.u);
        case LitKind::UInt: return Val::mk_uint(e.lit.u);
        case LitKind::Float: return Val::mk_float(e.lit.f);
        case LitKind::Bool: return Val::mk_bool(e.lit.b);
        case LitKind::Str: return Val::mk_str(e.lit.s);
      }
      break;
    }
    case ExprKind::Ident: {
      auto* slot = find_cell(&env, e.name);
      if (slot) {
        const std::shared_ptr<Cell>& c = *slot;
        if (c->alias) return read_cell(c);
        if (c->v.k == Val::K::Nil && pgm->item_consts.count(e.name)) {
          auto ci = pgm->item_consts.find(e.name);
          if (ci->second->kind == ItemKind::Const && ci->second->cst.value) {
            Frame only_globals;
            c->v = eval_expr(*ci->second->cst.value, only_globals);
            coerce_to_declared(c->v, ty_ptr(ci->second->cst.ty));
          }
        }
        return c->v;
      }
      auto et = pgm->enum_tags.find(e.name);
      if (et != pgm->enum_tags.end()) return Val::mk_int(et->second);
      abort("unknown identifier `" + e.name + "`");
    }
    case ExprKind::Binary: {
      if (e.bop == BinOp::And || e.bop == BinOp::Or) {
        Val a = eval_expr(*e.a, env);
        bool ba = a.truthy();
        if (e.bop == BinOp::And) return Val::mk_bool(ba && eval_expr(*e.b, env).truthy());
        return Val::mk_bool(ba || eval_expr(*e.b, env).truthy());
      }
      Val a = eval_expr(*e.a, env);
      Val b = eval_expr(*e.b, env);
      if (a.k == Val::K::Str && b.k == Val::K::Str) {
        switch (e.bop) {
          case BinOp::Add: return Val::mk_str(a.str() + b.str());
          case BinOp::Eq: return Val::mk_bool(a.str() == b.str());
          case BinOp::NotEq: return Val::mk_bool(a.str() != b.str());
          case BinOp::Lt: return Val::mk_bool(a.str() < b.str());
          case BinOp::LtEq: return Val::mk_bool(a.str() <= b.str());
          case BinOp::Gt: return Val::mk_bool(a.str() > b.str());
          case BinOp::GtEq: return Val::mk_bool(a.str() >= b.str());
          default: abort("operator not defined on strings");
        }
      }
      if (a.k == Val::K::Bool && b.k == Val::K::Bool) {
        switch (e.bop) {
          case BinOp::Eq: return Val::mk_bool(a.b == b.b);
          case BinOp::NotEq: return Val::mk_bool(a.b != b.b);
          default: break;
        }
      }
      bool is_f = a.k == Val::K::Float || b.k == Val::K::Float;
      if (is_f) {
        double x = as_double(a), y = as_double(b);
        switch (e.bop) {
          case BinOp::Add: return Val::mk_float(x + y);
          case BinOp::Sub: return Val::mk_float(x - y);
          case BinOp::Mul: return Val::mk_float(x * y);
          case BinOp::Div: return Val::mk_float(x / y);
          case BinOp::Eq: return Val::mk_bool(x == y);
          case BinOp::NotEq: return Val::mk_bool(x != y);
          case BinOp::Lt: return Val::mk_bool(x < y);
          case BinOp::LtEq: return Val::mk_bool(x <= y);
          case BinOp::Gt: return Val::mk_bool(x > y);
          case BinOp::GtEq: return Val::mk_bool(x >= y);
          default: abort("unsupported float op");
        }
      }
      bool is_u = a.k == Val::K::UInt || b.k == Val::K::UInt;
      if (is_u) {
        uint64_t x = as_uint(a), y = as_uint(b);
        switch (e.bop) {
          case BinOp::Add: return Val::mk_uint(x + y);
          case BinOp::Sub: return Val::mk_uint(x - y);
          case BinOp::Mul: return Val::mk_uint(x * y);
          case BinOp::Div: return Val::mk_uint(y == 0 ? 0 : x / y);
          case BinOp::Mod: return Val::mk_uint(y == 0 ? 0 : x % y);
          case BinOp::BitAnd: return Val::mk_uint(x & y);
          case BinOp::BitOr: return Val::mk_uint(x | y);
          case BinOp::BitXor: return Val::mk_uint(x ^ y);
          case BinOp::Shl: return Val::mk_uint((uint64_t)(x << (y & 63)));
          case BinOp::Shr: return Val::mk_uint(x >> (y & 63));
          case BinOp::Eq: return Val::mk_bool(x == y);
          case BinOp::NotEq: return Val::mk_bool(x != y);
          case BinOp::Lt: return Val::mk_bool(x < y);
          case BinOp::LtEq: return Val::mk_bool(x <= y);
          case BinOp::Gt: return Val::mk_bool(x > y);
          case BinOp::GtEq: return Val::mk_bool(x >= y);
          default: abort("unsupported uint op");
        }
      }
      {
        int64_t x = as_int(a), y = as_int(b);
        switch (e.bop) {
          case BinOp::Add: return Val::mk_int(wrap_add(x, y));
          case BinOp::Sub: return Val::mk_int(wrap_sub(x, y));
          case BinOp::Mul: return Val::mk_int(wrap_mul(x, y));
          case BinOp::Div: return Val::mk_int(wrap_div(x, y));
          case BinOp::Mod: return Val::mk_int(wrap_mod(x, y));
          case BinOp::BitAnd: return Val::mk_int(x & y);
          case BinOp::BitOr: return Val::mk_int(x | y);
          case BinOp::BitXor: return Val::mk_int(x ^ y);
          case BinOp::Shl: return Val::mk_int((int64_t)((uint64_t)x << (y & 63)));
          case BinOp::Shr: return Val::mk_int(x >> (y & 63));
          case BinOp::Eq: return Val::mk_bool(x == y);
          case BinOp::NotEq: return Val::mk_bool(x != y);
          case BinOp::Lt: return Val::mk_bool(x < y);
          case BinOp::LtEq: return Val::mk_bool(x <= y);
          case BinOp::Gt: return Val::mk_bool(x > y);
          case BinOp::GtEq: return Val::mk_bool(x >= y);
          default: abort("unsupported int op");
        }
      }
    }
    case ExprKind::Unary: {
      Val a = eval_expr(*e.a, env);
      switch (e.uop) {
        case UnOp::Neg:
          if (a.k == Val::K::Float) return Val::mk_float(-a.f);
          if (a.k == Val::K::UInt) return Val::mk_uint(0ull - a.u);
          return Val::mk_int(wrap_neg(as_int(a)));
        case UnOp::Not: return Val::mk_bool(!a.truthy());
        case UnOp::BitNot:
          if (a.k == Val::K::UInt) return Val::mk_uint(~a.u);
          return Val::mk_int(~as_int(a));
      }
      break;
    }
    case ExprKind::Ternary: {
      Val cond = eval_expr(*e.a, env);
      return cond.truthy() ? eval_expr(*e.b, env) : eval_expr(*e.c, env);
    }
    case ExprKind::Call: {
      auto fi = pgm->fns.find(e.name);
      const bool builtin_name = (is_builtin(e.name) || is_inout_builtin(e.name)) && !pgm->structs.count(e.name);
      if (fi != pgm->fns.end() &&
          (!builtin_name || fi->second->params.size() == e.args.size())) {
        const FnDecl* fn = fi->second;
        std::vector<Val> vals;
        std::vector<std::shared_ptr<Cell>> cells;
        vals.reserve(e.args.size());
        cells.reserve(e.args.size());
        for (size_t i = 0; i < e.args.size(); i++) {
          bool is_inout = i < fn->params.size() && fn->params[i].inout;
          if (is_inout) {
            LHS l = resolve_lhs(*e.args[i].value, env);
            auto c = std::make_shared<Cell>();
            c->alias = true;
            c->base = l.cell;
            c->path = l.path;
            cells.push_back(c);
            vals.push_back(Val{});
          } else {
            vals.push_back(eval_expr(*e.args[i].value, env));
            cells.push_back(nullptr);
          }
        }
        return call_fn(e.name, &vals, &cells);
      }
      if (builtin_name && is_inout_builtin(e.name)) return call_inout_builtin(e, env);
      if (builtin_name) {
        std::vector<Val> args;
        for (auto& a : e.args) args.push_back(eval_expr(*a.value, env));
        return call_builtin(e.name, args);
      }
      auto si = pgm->structs.find(e.name);
      if (si != pgm->structs.end()) {
        const StructDecl* sd = si->second;
        Val v = Val::mk_struct();
        v.sv = e.name;
        for (size_t n = 0; n < e.args.size(); n++) {
          Val a = eval_expr(*e.args[n].value, env);
          if (n < sd->fields.size()) coerce_to_declared(a, &sd->fields[n].ty);
          v.fields->push_back(std::move(a));
        }
        if (v.fields->size() != sd->fields.size())
          abort("struct `" + e.name + "` arg count mismatch");
        return v;
      }
      abort("jit: unknown function `" + e.name + "`");
    }
    case ExprKind::Method: {
      const bool mutates = e.name == "push" || e.name == "set" || e.name == "clear" ||
                           (e.name == "get" && is_lvalue_chain(*e.a));
      Val recv_own;
      LHS lrecv;
      if (mutates) {
        lrecv = resolve_lhs(*e.a, env);
      } else {
        recv_own = eval_expr(*e.a, env);
      }
      std::vector<Val> margs;
      for (auto& a : e.args) margs.push_back(eval_expr(*a.value, env));
      Val& recv = mutates ? *place_of(lrecv) : recv_own;
      auto SV = [&](const Val& v) -> const std::string& {
        if (v.k != Val::K::Str) abort("jit: string method on non-string");
        return v.str();
      };
      if (e.name == "len") {
        if (recv.k == Val::K::Str) return Val::mk_int((int64_t)recv.str().size());
        if (recv.k == Val::K::Vec) return Val::mk_int((int64_t)recv.v().size());
        if (recv.k == Val::K::Map) return Val::mk_int((int64_t)recv.map->size());
        abort("jit: len() on unsupported receiver");
      }
      if (e.name == "byte") {
        if (margs.size() != 1) abort("jit: byte() needs 1 arg");
        return Val::mk_int(yiri::str_byte(SV(recv), as_int(margs[0])));
      }
      if (e.name == "slice") {
        if (margs.size() != 2) abort("jit: slice() needs 2 args");
        return Val::mk_str(yiri::str_slice(SV(recv), as_int(margs[0]), as_int(margs[1])));
      }
      if (e.name == "push") {
        if (margs.size() != 1) abort("jit: push() needs 1 arg");
        if (recv.k != Val::K::Vec) abort("jit: push() on non-vec");
        recv.v_mut();
        recv.vec->push_back(margs[0]);
        st_writes++;
        return recv;
      }
      if (e.name == "clear") {
        if (!margs.empty()) abort("jit: clear() takes no args");
        if (recv.k == Val::K::Vec) {
          recv.vec = std::make_shared<std::vector<Val>>();
        } else if (recv.k == Val::K::Str) {
          recv.s = std::make_shared<std::string>();
        } else if (recv.k == Val::K::Map) {
          recv.map = std::make_shared<std::vector<std::pair<std::string, Val>>>();
        } else {
          abort("jit: clear() on unsupported receiver");
        }
        st_writes++;
        return Val::mk_int(0);
      }
      if (e.name == "has") {
        if (margs.size() != 1) abort("jit: has() needs 1 arg");
        if (recv.k != Val::K::Map) abort("jit: has() on non-map");
        std::string k = SV(margs[0]);
        for (auto& kv : *recv.map)
          if (kv.first == k) return Val::mk_bool(true);
        return Val::mk_bool(false);
      }
      if (e.name == "get") {
        if (margs.size() != 1) abort("jit: get() needs 1 arg");
        if (recv.k == Val::K::Vec) {
          int64_t i = as_int(margs[0]);
          if (i < 0 || (size_t)i >= recv.v().size()) abort("jit: index out of range");
          return recv.v()[(size_t)i];
        }
        if (recv.k == Val::K::Map) {
          std::string k = SV(margs[0]);
          for (auto& kv : *recv.map)
            if (kv.first == k) return kv.second;
          Val def = map_default(recv);
          recv.map_mut();
          recv.map->push_back({k, def});
          st_writes++;
          return def;
        }
        abort("jit: get() on unsupported receiver");
      }
      if (e.name == "set") {
        if (margs.size() != 2) abort("jit: set() needs 2 args");
        std::string k = SV(margs[0]);
        if (recv.k != Val::K::Map) abort("jit: set() on non-map");
        coerce_to_declared(margs[1], recv.mval);
        recv.map_mut();
        for (auto& kv : *recv.map) {
          if (kv.first == k) {
            kv.second = margs[1];
            st_writes++;
            return margs[1];
          }
        }
        recv.map->push_back({k, margs[1]});
        st_writes++;
        return margs[1];
      }
      abort("jit: unsupported method `." + e.name + "`");
    }
    case ExprKind::Member: {
      Val base = eval_expr(*e.a, env);
      if (base.k != Val::K::Struct)
        abort("member access on non-struct: ." + e.name + " base kind " +
              std::to_string((int)base.k) + " sv=" + base.sv);
      auto si = pgm->structs.find(base.sv);
      if (si == pgm->structs.end()) abort("jit: unknown struct type `" + base.sv + "`");
      const StructDecl* sd = si->second;
      for (size_t n = 0; n < sd->fields.size(); n++) {
        if (sd->fields[n].name == e.name) {
          if (n >= base.fields->size()) abort("jit: struct field missing");
          return base.fields->at(n);
        }
      }
      abort("jit: no field `" + e.name + "` on struct `" + base.sv + "`");
    }
    case ExprKind::Index: {
      Val base = eval_expr(*e.a, env);
      Val idx = eval_expr(*e.b, env);
      if (base.k == Val::K::Vec) {
        int64_t i = as_int(idx);
        if (i < 0 || (size_t)i >= base.v().size()) abort("jit: index out of range");
        return base.v()[(size_t)i];
      }
      if (base.k == Val::K::Map) {
        if (idx.k != Val::K::Str) abort("jit: map index must be a string");
        const std::string& k = idx.str();
        for (auto& kv : *base.map)
          if (kv.first == k) return kv.second;
        Val def = map_default(base);
        if (is_lvalue_chain(*e.a, true)) {
          base = Val{};
          insert_default(*e.a, env, k, def);
        }
        return def;
      }
      if (base.k == Val::K::Str) return Val::mk_int(yiri::str_byte(base.str(), as_int(idx)));
      abort("jit: Index on unsupported receiver");
    }
  }
  abort("jit: unsupported expression kind");
  return Val{};
}

Val Vm::call_fn(const std::string& name, const std::vector<Val>* vals,
                const std::vector<std::shared_ptr<Cell>>* cells) {
  auto fi = pgm->fns.find(name);
  if (fi == pgm->fns.end()) abort("jit: undefined function `" + name + "`");
  const FnDecl* fn = fi->second;
  fn_stack.push_back(fn->name);
  if (stack_floor && stack_pos() < stack_floor)
    abort("jit: native stack nearly exhausted -- recursion too deep (" +
          std::to_string(fn_stack.size()) + " calls)");
  st_calls++;
  flow = Flow::None;
  Frame fr;
  fr.vars.reserve(fn->params.size());
  for (size_t i = 0; i < fn->params.size(); i++) {
    const Param& p = fn->params[i];
    if (p.inout) {
      if (!cells || i >= cells->size() || !(*cells)[i])
        abort("jit: missing inout arg for `" + name + "`");
      fr.bind(p.name, (*cells)[i]);
    } else {
      Val v = (vals && i < vals->size()) ? (*vals)[i] : Val::mk_int(0);
      coerce_to_declared(v, &p.ty);
      auto c = std::make_shared<Cell>();
      c->v = std::move(v);
      fr.bind(p.name, std::move(c));
    }
  }
  exec_block(fn->body, fr);
  fn_stack.pop_back();
  Val out;
  if (flow == Flow::Return && ret_has_value) {
    out = std::move(ret_value);
    coerce_to_declared(out, ty_ptr(fn->ret));
  }
  flow = Flow::None;
  ret_has_value = false;
  ret_value = Val{};
  return out;
}

void Vm::exec_block(const Block& b, Frame& parent) {
  Frame fr;
  fr.parent = &parent;
  for (auto& s : b.stmts) {
    exec_stmt(s, fr);
    if (flow != Flow::None) break;
  }
}

void Vm::exec_stmt(const Stmt& s, Frame& env) {
  st_stmts++;
  if (flow != Flow::None) return;
  switch (s.kind) {
    case StmtKind::Let: {
      Val init = s.let.init ? eval_expr(*s.let.init, env)
                            : (s.let.ty ? default_val(*s.let.ty) : Val::mk_int(0));
      coerce_to_declared(init, ty_ptr(s.let.ty));
      auto c = std::make_shared<Cell>();
      c->v = std::move(init);
      env.bind(s.let.name, std::move(c));
      break;
    }
    case StmtKind::Const: {
      Val v = s.cst.value ? eval_expr(*s.cst.value, env) : Val::mk_int(0);
      coerce_to_declared(v, ty_ptr(s.cst.ty));
      auto c = std::make_shared<Cell>();
      c->v = std::move(v);
      env.bind(s.cst.name, std::move(c));
      break;
    }
    case StmtKind::Assign: {
      Val rhs = eval_expr(*s.value, env);
      LHS l = resolve_lhs(*s.target, env);
      Val cur = read_lhs(l);
      Val res;
      switch (s.aop) {
        case AssignOp::Assign:
          res = rhs;
          if (cur.k == Val::K::Float && (rhs.k == Val::K::Int || rhs.k == Val::K::UInt))
            res = Val::mk_float(as_double(rhs));
          else if (res.k == Val::K::Map && !res.mval && cur.k == Val::K::Map)
            res.mval = cur.mval;
          break;
        case AssignOp::Add:
          if (cur.k == Val::K::Str || rhs.k == Val::K::Str)
            res = Val::mk_str((cur.k == Val::K::Str ? cur.str() : cur.render()) +
                              (rhs.k == Val::K::Str ? rhs.str() : rhs.render()));
          else if (cur.k == Val::K::Float || rhs.k == Val::K::Float)
            res = Val::mk_float(as_double(cur) + as_double(rhs));
          else if (cur.k == Val::K::UInt || rhs.k == Val::K::UInt)
            res = Val::mk_uint(as_uint(cur) + as_uint(rhs));
          else
            res = Val::mk_int(wrap_add(as_int(cur), as_int(rhs)));
          break;
        case AssignOp::Sub:
          if (cur.k == Val::K::Float || rhs.k == Val::K::Float)
            res = Val::mk_float(as_double(cur) - as_double(rhs));
          else if (cur.k == Val::K::UInt || rhs.k == Val::K::UInt)
            res = Val::mk_uint(as_uint(cur) - as_uint(rhs));
          else
            res = Val::mk_int(wrap_sub(as_int(cur), as_int(rhs)));
          break;
        case AssignOp::Mul:
          if (cur.k == Val::K::Float || rhs.k == Val::K::Float)
            res = Val::mk_float(as_double(cur) * as_double(rhs));
          else if (cur.k == Val::K::UInt || rhs.k == Val::K::UInt)
            res = Val::mk_uint(as_uint(cur) * as_uint(rhs));
          else
            res = Val::mk_int(wrap_mul(as_int(cur), as_int(rhs)));
          break;
        case AssignOp::Div:
          if (cur.k == Val::K::Float || rhs.k == Val::K::Float)
            res = Val::mk_float(as_double(cur) / as_double(rhs));
          else if (cur.k == Val::K::UInt || rhs.k == Val::K::UInt)
            res = Val::mk_uint(as_uint(rhs) == 0 ? 0 : as_uint(cur) / as_uint(rhs));
          else
            res = Val::mk_int(wrap_div(as_int(cur), as_int(rhs)));
          break;
      }
      write_lhs(l, res);
      break;
    }
    case StmtKind::If: {
      Val c = eval_expr(*s.cond, env);
      if (c.truthy())
        exec_block(s.then_b, env);
      else if (s.has_else)
        exec_block(s.else_b, env);
      break;
    }
    case StmtKind::While: {
      Frame body;
      body.parent = &env;
      while (true) {
        Val c = eval_expr(*s.cond, env);
        if (!c.truthy()) break;
        body.vars.clear();
        flow = Flow::None;
        for (auto& st : s.then_b.stmts) {
          exec_stmt(st, body);
          if (flow != Flow::None) break;
        }
        if (flow == Flow::Return) return;
        if (flow == Flow::Break) break;
      }
      flow = Flow::None;
      break;
    }
    case StmtKind::For: {
      Frame scope;
      scope.parent = &env;
      Frame body;
      body.parent = &scope;
      if (s.init) exec_stmt(*s.init, scope);
      while (true) {
        Val c = s.cond ? eval_expr(*s.cond, scope) : Val::mk_bool(true);
        if (!c.truthy()) break;
        body.vars.clear();
        flow = Flow::None;
        for (auto& st : s.then_b.stmts) {
          exec_stmt(st, body);
          if (flow != Flow::None) break;
        }
        if (flow == Flow::Return) return;
        if (flow == Flow::Break) break;
        flow = Flow::None;
        if (s.step) exec_stmt(*s.step, scope);
      }
      flow = Flow::None;
      break;
    }
    case StmtKind::Return: {
      ret_has_value = false;
      ret_value = Val{};
      if (s.value) {
        ret_value = eval_expr(*s.value, env);
        ret_has_value = true;
      }
      flow = Flow::Return;
      break;
    }
    case StmtKind::Break: flow = Flow::Break; break;
    case StmtKind::Continue: flow = Flow::Continue; break;
    case StmtKind::Expr:
      if (s.value) eval_expr(*s.value, env);
      break;
  }
}

}

int run_host(const Program& prog, const std::string& entry,
             const std::vector<std::string>& argv, std::string& err) {
  Vm vm;
  vm.pgm = &prog;
  vm.argv = argv;
  vm.stack_floor = native_stack_floor();
  for (auto& kv : prog.item_consts) {
    auto c = std::make_shared<Cell>();
    c->v = Val{};
    vm.globals[kv.first] = std::move(c);
  }
  try {
    Val ret = vm.call_fn(entry, nullptr, nullptr);
    if (std::getenv("YIRI_JIT_STATS")) {
      std::fprintf(stderr,
                   "[jit-stats] evals=%llu stmts=%llu calls=%llu reads=%llu writes=%llu "
                   "slice_bytes=%llu kinds=L:%llu,I:%llu,B:%llu,U:%llu,C:%llu,M:%llu,Mem:%llu,Idx:%llu,T:%llu\n",
                   (unsigned long long)vm.st_evals, (unsigned long long)vm.st_stmts,
                   (unsigned long long)vm.st_calls, (unsigned long long)vm.st_reads,
                   (unsigned long long)vm.st_writes,
                   (unsigned long long)vm.st_str_cpy_bytes,
                   (unsigned long long)vm.st_kind[0], (unsigned long long)vm.st_kind[1],
                   (unsigned long long)vm.st_kind[2], (unsigned long long)vm.st_kind[3],
                   (unsigned long long)vm.st_kind[4], (unsigned long long)vm.st_kind[5],
                   (unsigned long long)vm.st_kind[6], (unsigned long long)vm.st_kind[7],
                   (unsigned long long)vm.st_kind[8]);
      fprintf(stderr,
              "[jit-cow] vec_copies=%llu vec_elems=%llu field_copies=%llu field_elems=%llu "
              "str_makes=%llu str_bytes=%llu map_copies=%llu map_elems=%llu\n",
              (unsigned long long)g_cow.vec_copies, (unsigned long long)g_cow.vec_elems,
              (unsigned long long)g_cow.field_copies, (unsigned long long)g_cow.field_elems,
              (unsigned long long)g_cow.str_copies, (unsigned long long)g_cow.str_bytes,
              (unsigned long long)g_cow.map_copies, (unsigned long long)g_cow.map_elems);
    }
    return (int)as_int(ret);
  } catch (AbortSignal& a) {
    err = a.msg;
    return -1;
  }
}

}
}
