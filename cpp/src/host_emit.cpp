#include "yiri/compile.hpp"
#include "yiri/ty.hpp"
#include <cstdio>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace yiri {
namespace {
int host_rt_arity(const std::string& n) {
  if (n == "args" || n == "vec_new" || n == "map_new") return 0;
  if (n == "read_file" || n == "print" || n == "eprint" || n == "fail" || n == "parse_int" ||
      n == "parse_float" || n == "int_to_str" || n == "remove_file" || n == "make_dirs" ||
      n == "file_exists" || n == "run_cmd" || n == "env_get" || n == "float_to_str" ||
      n == "str_len" || n == "str_from_byte" || n == "f32_round" || n == "f32_bits" ||
      n == "f32_from_bits" || n == "i32_wrap" || n == "u32_wrap")
    return 1;
  if (n == "write_file" || n == "try_write_file" || n == "run_argv" || n == "str_byte" ||
      n == "str_eq" || n == "str_push" || n == "bytes_push_u32" || n == "bytes_u32_at")
    return 2;
  if (n == "str_slice") return 3;
  return -1;
}

struct HostTy {
  std::unordered_map<std::string, Ty> structs;
  std::unordered_map<std::string, Ty> env;
  struct FnSig {
    size_t arity;
    Ty ret;
  };
  std::unordered_map<std::string, std::vector<FnSig>> fns;

  const FnSig* user_fn(const std::string& name, size_t n) const {
    auto it = fns.find(name);
    if (it == fns.end()) return nullptr;
    for (const FnSig& f : it->second)
      if (f.arity == n) return &f;
    return nullptr;
  }

  Ty resolve(const TypeName& tn) { return resolve_ty(tn, structs, nullptr); }

  struct Hidden {
    std::string name;
    bool had = false;
    Ty old;
  };
  std::vector<Hidden> undo;
  void bind(const std::string& n, const Ty& t) {
    auto it = env.find(n);
    undo.push_back({n, it != env.end(), it != env.end() ? it->second : Ty()});
    env[n] = t;
  }
  void unwind(size_t mark) {
    for (; undo.size() > mark; undo.pop_back()) {
      if (undo.back().had) env[undo.back().name] = undo.back().old;
      else env.erase(undo.back().name);
    }
  }

  static int ty_rank(TyK k) {
    switch (k) {
      case TyK::Bool: return 1;
      case TyK::Int: return 2;
      case TyK::UInt: return 3;
      case TyK::Half: return 4;
      case TyK::Float: return 5;
      default: return 0;
    }
  }

  static Ty wider(const Ty& a, const Ty& b) {
    if (a.k == TyK::String || b.k == TyK::String) return Ty::prim(TyK::String);
    const int ra = ty_rank(a.k);
    const int rb = ty_rank(b.k);
    if (ra == 0) return b;
    if (rb == 0) return a;
    return rb > ra ? b : a;
  }

  Ty infer(const Expr& e) {
    switch (e.kind) {
      case ExprKind::Literal: {
        switch (e.lit.kind) {
          case LitKind::Int: return Ty::prim(TyK::Int);
          case LitKind::UInt: return Ty::prim(TyK::UInt);
          case LitKind::Float: return Ty::prim(TyK::Float);
          case LitKind::Bool: return Ty::prim(TyK::Bool);
          case LitKind::Str: return Ty::prim(TyK::String);
        }
        break;
      }
      case ExprKind::Ident:
        if (env.count(e.name)) return env[e.name];
        break;
      case ExprKind::Binary: {
        if (e.bop == BinOp::Eq || e.bop == BinOp::NotEq || e.bop == BinOp::Lt || e.bop == BinOp::LtEq ||
            e.bop == BinOp::Gt || e.bop == BinOp::GtEq || e.bop == BinOp::And || e.bop == BinOp::Or)
          return Ty::prim(TyK::Bool);
        if (!e.a) return Ty::prim(TyK::Int);
        Ty l = infer(*e.a);
        if (!e.b) return l;
        return wider(l, infer(*e.b));
      }
      case ExprKind::Unary:
        return e.uop == UnOp::Not ? Ty::prim(TyK::Bool) : infer(*e.a);
      case ExprKind::Ternary:
        return infer(*e.b);
      case ExprKind::Call:
        if (auto* f = user_fn(e.name, e.args.size())) return f->ret;
        if (e.name == "read_file" || e.name == "int_to_str" || e.name == "str_slice")
          return Ty::prim(TyK::String);
        if (e.name == "args") return Ty::wrap(TyK::VecH, Ty::prim(TyK::String));
        if (e.name == "parse_int" || e.name == "str_len" || e.name == "str_byte" || e.name == "run_cmd" ||
            e.name == "run_argv")
          return Ty::prim(TyK::Int);
        if (e.name == "bytes_u32_at" || e.name == "f32_bits" || e.name == "i32_wrap" || e.name == "u32_wrap")
          return Ty::prim(TyK::Int);
        if (e.name == "parse_float" || e.name == "f32_round" || e.name == "f32_from_bits")
          return Ty::prim(TyK::Float);
        if (e.name == "env_get" && e.args.size() == 1) return Ty::prim(TyK::String);
        if (e.name == "str_eq" || e.name == "make_dirs" || e.name == "try_write_file")
          return Ty::prim(TyK::Bool);
        if (e.name == "str_from_byte" || e.name == "float_to_str") return Ty::prim(TyK::String);
        if (e.name == "vec_new") return Ty::wrap(TyK::VecH, Ty::prim(TyK::Int));
        if (e.name == "map_new") return Ty::wrap(TyK::MapH, Ty::prim(TyK::Int));
        if (fns.count(e.name)) return fns[e.name].back().ret;
        if (structs.count(e.name)) return structs[e.name];
        break;
      case ExprKind::Method:
        if (e.name == "len") return Ty::prim(TyK::Int);
        if (e.name == "byte") return Ty::prim(TyK::Int);
        if (e.name == "slice") return Ty::prim(TyK::String);
        if (e.name == "has") return Ty::prim(TyK::Bool);
        if (e.name == "get") {
          auto r = infer(*e.a);
          return r.inner ? *r.inner : Ty::prim(TyK::Int);
        }
        break;
      case ExprKind::Member:
        return field_ty(infer(*e.a), e.name);
      case ExprKind::Index: {
        auto c = infer(*e.a);
        if (c.k == TyK::String) return Ty::prim(TyK::Int);
        if (c.inner) return *c.inner;
        break;
      }
    }
    return Ty::prim(TyK::Int);
  }
};

struct CppEm {
  std::string out;
  int indent = 0;
  HostTy* tys = nullptr;

  void line(const std::string& s) {
    for (int i = 0; i < indent; i++) out += "    ";
    out += s;
    out += '\n';
  }

  static const char* bop(BinOp op) {
    switch (op) {
      case BinOp::Add: return "+";
      case BinOp::Sub: return "-";
      case BinOp::Mul: return "*";
      case BinOp::Div: return "/";
      case BinOp::Mod: return "%";
      case BinOp::Eq: return "==";
      case BinOp::NotEq: return "!=";
      case BinOp::Lt: return "<";
      case BinOp::LtEq: return "<=";
      case BinOp::Gt: return ">";
      case BinOp::GtEq: return ">=";
      case BinOp::And: return "&&";
      case BinOp::Or: return "||";
      case BinOp::BitAnd: return "&";
      case BinOp::BitOr: return "|";
      case BinOp::BitXor: return "^";
      case BinOp::Shl: return "<<";
      case BinOp::Shr: return ">>";
    }
    return "+";
  }

  std::string expr(const Expr& e) {
    switch (e.kind) {
      case ExprKind::Literal:
        if (e.lit.kind == LitKind::Int) return std::to_string(int64_t(e.lit.u)) + "ll";
        if (e.lit.kind == LitKind::UInt) return std::to_string(e.lit.u) + "ull";
        if (e.lit.kind == LitKind::Float) {
          char buf[64];
          std::snprintf(buf, sizeof(buf), "%.17g", e.lit.f);
          std::string s(buf);
          if (s.find('.') == std::string::npos && s.find('e') == std::string::npos &&
              s.find('E') == std::string::npos)
            s += ".0";
          return s;
        }
        if (e.lit.kind == LitKind::Bool) return e.lit.b ? "true" : "false";
        return literal_text(e.lit);
      case ExprKind::Ident:
        return e.name;
      case ExprKind::Binary:
        return "(" + expr(*e.a) + " " + bop(e.bop) + " " + expr(*e.b) + ")";
      case ExprKind::Unary: {
        const char* o = e.uop == UnOp::Neg ? "-" : e.uop == UnOp::Not ? "!" : "~";
        return std::string("(") + o + expr(*e.a) + ")";
      }
      case ExprKind::Ternary:
        return "(" + expr(*e.a) + " ? " + expr(*e.b) + " : " + expr(*e.c) + ")";
      case ExprKind::Call: {
        const bool user_call = tys && tys->user_fn(e.name, e.args.size()) != nullptr;
        if (!user_call && (e.name == "vec_new" || e.name == "map_new")) return "{}";
        std::string a;
        for (size_t i = 0; i < e.args.size(); i++) {
          if (i) a += ", ";
          a += expr(*e.args[i].value);
        }
        if (user_call) {
          if (host_rt_arity(e.name) == int(e.args.size())) return "::" + e.name + "(" + a + ")";
          return e.name + "(" + a + ")";
        }
        if (e.name == "read_file") return "read_file(" + a + ")";
        if (e.name == "write_file") return "write_file(" + a + ")";
        if (e.name == "print") return "print(" + a + ")";
        if (e.name == "eprint") return "eprint(" + a + ")";
        if (e.name == "fail") return "fail(" + a + ")";
        if (e.name == "parse_int") return "parse_int(" + a + ")";
        if (e.name == "parse_float") return "parse_float(" + a + ")";
        if (e.name == "int_to_str") return "int_to_str(" + a + ")";
        if (e.name == "args") return "args()";
        if (e.name == "str_len") return "str_len(" + a + ")";
        if (e.name == "str_byte") return "str_byte(" + a + ")";
        if (e.name == "str_slice") return "str_slice(" + a + ")";
        if (e.name == "str_eq") return "str_eq(" + a + ")";
        if (e.name == "str_from_byte") return "str_from_byte(" + a + ")";
        if (e.name == "float_to_str") return "float_to_str(" + a + ")";
        if (e.name == "run_cmd") return "run_cmd(" + a + ")";
        if (e.name == "run_argv") return "run_argv(" + a + ")";
        if (e.name == "remove_file") return "remove_file(" + a + ")";
        if (tys && tys->structs.count(e.name)) return e.name + "{" + a + "}";
        return e.name + "(" + a + ")";
      }
      case ExprKind::Method: {
        auto recv = expr(*e.a);
        std::string a;
        for (size_t i = 0; i < e.args.size(); i++) {
          if (i) a += ", ";
          a += expr(*e.args[i].value);
        }
        if (e.name == "len") return "int64_t(" + recv + ".size())";
        if (e.name == "byte") return "str_byte(" + recv + ", " + a + ")";
        if (e.name == "slice") return "str_slice(" + recv + ", " + a + ")";
        if (e.name == "push") return "yiri::vec_push(" + recv + ")(" + a + ")";
        if (e.name == "has") return "(" + recv + ".count(" + a + ") != 0)";
        if (e.name == "get") return recv + "[" + a + "]";
        if (e.name == "set") {
          if (e.args.size() >= 2)
            return "(" + recv + "[" + expr(*e.args[0].value) + "] = " + expr(*e.args[1].value) + ")";
        }
        return recv + "." + e.name + "(" + a + ")";
      }
      case ExprKind::Member:
        return expr(*e.a) + "." + e.name;
      case ExprKind::Index: {
        auto c = tys->infer(*e.a);
        if (c.k == TyK::String) return "str_byte(" + expr(*e.a) + ", " + expr(*e.b) + ")";
        return expr(*e.a) + "[" + expr(*e.b) + "]";
      }
    }
    return "0";
  }

  void emit_stmt(const Stmt& s) {
    switch (s.kind) {
      case StmtKind::Let: {
        Ty t = s.let.ty ? tys->resolve(*s.let.ty)
                        : (s.let.init ? tys->infer(*s.let.init) : Ty::prim(TyK::Int));
        tys->bind(s.let.name, t);
        if (s.let.init) line(t.cpp() + " " + s.let.name + " = " + expr(*s.let.init) + ";");
        else line(t.cpp() + " " + s.let.name + ";");
        break;
      }
      case StmtKind::Const: {
        Ty t = s.cst.ty ? tys->resolve(*s.cst.ty) : tys->infer(*s.cst.value);
        tys->bind(s.cst.name, t);
        line("const " + t.cpp() + " " + s.cst.name + " = " + expr(*s.cst.value) + ";");
        break;
      }
      case StmtKind::Assign: {
        const char* op = s.aop == AssignOp::Assign ? "=" : s.aop == AssignOp::Add ? "+="
                         : s.aop == AssignOp::Sub                               ? "-="
                         : s.aop == AssignOp::Mul                               ? "*="
                                                                                : "/=";
        line(expr(*s.target) + " " + op + " " + expr(*s.value) + ";");
        break;
      }
      case StmtKind::If: {
        line("if (" + expr(*s.cond) + ") {");
        indent++;
        size_t mark = tys->undo.size();
        for (auto& x : s.then_b.stmts) emit_stmt(x);
        tys->unwind(mark);
        indent--;
        if (s.has_else) {
          line("} else {");
          indent++;
          for (auto& x : s.else_b.stmts) emit_stmt(x);
          tys->unwind(mark);
          indent--;
          line("}");
        } else {
          line("}");
        }
        break;
      }
      case StmtKind::While: {
        line("while (" + expr(*s.cond) + ") {");
        indent++;
        size_t mark = tys->undo.size();
        for (auto& x : s.then_b.stmts) emit_stmt(x);
        tys->unwind(mark);
        indent--;
        line("}");
        break;
      }
      case StmtKind::For: {
        size_t mark = tys->undo.size();
        std::string init, cond, step;
        if (s.init) {
          if (s.init->kind == StmtKind::Let) {
            Ty t = s.init->let.ty ? tys->resolve(*s.init->let.ty)
                                  : (s.init->let.init ? tys->infer(*s.init->let.init)
                                                      : Ty::prim(TyK::Int));
            tys->bind(s.init->let.name, t);
            init = t.cpp() + " " + s.init->let.name + " = " +
                   (s.init->let.init ? expr(*s.init->let.init) : "0");
          } else if (s.init->kind == StmtKind::Assign) {
            init = expr(*s.init->target) + " = " + expr(*s.init->value);
          }
        }
        if (s.cond) cond = expr(*s.cond);
        if (s.step) {
          if (s.step->kind == StmtKind::Assign) {
            const char* op = s.step->aop == AssignOp::Assign ? "="
                             : s.step->aop == AssignOp::Add  ? "+="
                             : s.step->aop == AssignOp::Sub  ? "-="
                             : s.step->aop == AssignOp::Mul  ? "*="
                                                             : "/=";
            step = expr(*s.step->target) + " " + op + " " + expr(*s.step->value);
          }
        }
        line("for (" + init + "; " + cond + "; " + step + ") {");
        indent++;
        for (auto& x : s.then_b.stmts) emit_stmt(x);
        tys->unwind(mark);
        indent--;
        line("}");
        break;
      }
      case StmtKind::Return:
        if (s.value) line("return " + expr(*s.value) + ";");
        else line("return;");
        break;
      case StmtKind::Break:
        line("break;");
        break;
      case StmtKind::Continue:
        line("continue;");
        break;
      case StmtKind::Expr:
        if (s.value) line(expr(*s.value) + ";");
        break;
    }
  }

  void emit_fn(const FnDecl& fn, bool as_main) {
    std::string name = as_main ? "yiri_main" : fn.name;
    Ty ret = fn.ret ? tys->resolve(*fn.ret) : Ty::prim(TyK::Void);
    std::string params;
    auto saved = tys->env;
    const size_t mark = tys->undo.size();
    for (size_t i = 0; i < fn.params.size(); i++) {
      if (i) params += ", ";
      Ty t = tys->resolve(fn.params[i].ty);
      tys->env[fn.params[i].name] = t;
      if (fn.params[i].inout) params += t.cpp() + "& " + fn.params[i].name;
      else params += t.cpp() + " " + fn.params[i].name;
    }
    line((as_main ? std::string("int64_t") : ret.cpp()) + " " + name + "(" + params + ") {");
    indent++;
    for (auto& s : fn.body.stmts) emit_stmt(s);
    indent--;
    line("}");
    line("");
    tys->unwind(mark);
    tys->env = saved;
  }
};

std::string emit_unit(const std::vector<File>& files) {
  HostTy tys;
  for (auto& f : files) {
    for (auto& it : f.items) {
      if (it.kind == ItemKind::Struct)
        tys.structs[it.strukt.name] = Ty::strukt(it.strukt.name, {});
    }
  }
  for (auto& f : files) {
    for (auto& it : f.items) {
      if (it.kind == ItemKind::Struct) {
        std::vector<TyField> fields;
        for (auto& fd : it.strukt.fields)
          fields.push_back({fd.name, resolve_ty(fd.ty, tys.structs, nullptr)});
        tys.structs[it.strukt.name] = Ty::strukt(it.strukt.name, fields);
      }
      if (it.kind == ItemKind::Enum) {
        Ty t;
        t.k = TyK::Enum;
        t.name = it.en.name;
        tys.structs[it.en.name] = t;
      }
      if (it.kind == ItemKind::Function) {
        tys.fns[it.fn.name].push_back(
            {it.fn.params.size(),
             it.fn.ret ? resolve_ty(*it.fn.ret, tys.structs, nullptr) : Ty::prim(TyK::Void)});
      }
      if (it.kind == ItemKind::Const) {
        Ty t = Ty::prim(TyK::Int);
        if (it.cst.ty) t = resolve_ty(*it.cst.ty, tys.structs, nullptr);
        else if (it.cst.value && it.cst.value->kind == ExprKind::Literal) {
          if (it.cst.value->lit.kind == LitKind::Float) t = Ty::prim(TyK::Float);
          else if (it.cst.value->lit.kind == LitKind::Bool) t = Ty::prim(TyK::Bool);
          else if (it.cst.value->lit.kind == LitKind::Str) t = Ty::prim(TyK::String);
          else if (it.cst.value->lit.kind == LitKind::UInt) t = Ty::prim(TyK::UInt);
        }
        tys.env[it.cst.name] = t;
      }
    }
  }

  CppEm em;
  em.tys = &tys;
  em.out += "// generated by yiric — do not edit\n";
  em.out += "#include \"yiri_host_rt.hpp\"\n\n";
  em.out += "using namespace yiri;\n\n";

  for (auto& f : files) {
    for (auto& it : f.items) {
      if (it.kind == ItemKind::Enum) {
        em.line("enum class " + it.en.name + " : int64_t {");
        em.indent++;
        for (size_t i = 0; i < it.en.tags.size(); i++)
          em.line(it.en.tags[i] + " = " + std::to_string(i) +
                  (i + 1 == it.en.tags.size() ? "" : ","));
        em.indent--;
        em.line("};");
        em.line("");
      }
    }
  }
  for (auto& f : files) {
    for (auto& it : f.items) {
      if (it.kind == ItemKind::Const) {
        Ty t = it.cst.ty ? resolve_ty(*it.cst.ty, tys.structs, nullptr)
                         : em.tys->infer(*it.cst.value);
        tys.env[it.cst.name] = t;
        em.line("static const " + t.cpp() + " " + it.cst.name + " = " + em.expr(*it.cst.value) +
                ";");
        em.line("");
      }
      if (it.kind == ItemKind::Struct) {
        em.line("struct " + it.strukt.name + " {");
        em.indent++;
        for (auto& fd : it.strukt.fields)
          em.line(resolve_ty(fd.ty, tys.structs, nullptr).cpp() + " " + fd.name + ";");
        em.indent--;
        em.line("};");
        em.line("");
      }
    }
  }
  const FnDecl* main_fn = nullptr;
  std::vector<const FnDecl*> fns;
  for (auto& f : files) {
    for (auto& it : f.items) {
      if (it.kind != ItemKind::Function) continue;
      if (it.fn.name == "main") {
        main_fn = &it.fn;
        continue;
      }
      fns.push_back(&it.fn);
    }
  }
  for (auto* fn : fns) {
    Ty ret = fn->ret ? tys.resolve(*fn->ret) : Ty::prim(TyK::Void);
    std::string params;
    for (size_t i = 0; i < fn->params.size(); i++) {
      if (i) params += ", ";
      if (fn->params[i].inout)
        params += tys.resolve(fn->params[i].ty).cpp() + "& " + fn->params[i].name;
      else
        params += tys.resolve(fn->params[i].ty).cpp() + " " + fn->params[i].name;
    }
    em.line(ret.cpp() + " " + fn->name + "(" + params + ");");
  }
  if (main_fn) em.line("int64_t yiri_main();");
  em.line("");
  for (auto* fn : fns) em.emit_fn(*fn, false);
  if (main_fn) em.emit_fn(*main_fn, true);
  em.out += "int main(int argc, char** argv) {\n";
  em.out += "    g_args.clear();\n";
  em.out += "    for (int i = 0; i < argc; i++) g_args.push_back(argv[i]);\n";
  em.out += "    return (int)yiri_main();\n";
  em.out += "}\n";
  return em.out;
}

}

CompileOut compile_host(const std::string& src, const std::string& path,
                        const std::vector<std::pair<std::string, std::string>>& extras) {
  (void)path;
  CompileOut o;
  o.host = true;
  auto parsed = parse_source(src);
  o.diags = parsed.diags;
  if (o.diags.has_errors()) return o;
  std::vector<File> files;
  std::unordered_set<std::string> seen;
  for (auto& [name, text] : extras) {
    if (seen.count(name)) continue;
    seen.insert(name);
    auto p = parse_source(text);
    o.diags.extend(p.diags);
    if (p.diags.has_errors()) return o;
    files.push_back(std::move(p.file));
  }
  files.push_back(std::move(parsed.file));
  o.cpp = emit_unit(files);
  o.ok = !o.diags.has_errors();
  return o;
}

}
