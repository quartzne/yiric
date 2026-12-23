#include "yiri/compile.hpp"
#include "yiri/ty.hpp"
#include <cmath>
#include <cstdio>

namespace yiri {

std::optional<Ty> builtin_ty(const std::string& n) {
  if (n == "bool") return Ty::prim(TyK::Bool);
  if (n == "int") return Ty::prim(TyK::Int);
  if (n == "uint") return Ty::prim(TyK::UInt);
  if (n == "float") return Ty::prim(TyK::Float);
  if (n == "half") return Ty::prim(TyK::Half);
  if (n == "void") return Ty::prim(TyK::Void);
  if (n == "string") return Ty::prim(TyK::String);
  if (n == "float2") return Ty::vec(TyK::Float, 2);
  if (n == "float3") return Ty::vec(TyK::Float, 3);
  if (n == "float4") return Ty::vec(TyK::Float, 4);
  if (n == "int2") return Ty::vec(TyK::Int, 2);
  if (n == "int3") return Ty::vec(TyK::Int, 3);
  if (n == "int4") return Ty::vec(TyK::Int, 4);
  if (n == "uint2") return Ty::vec(TyK::UInt, 2);
  if (n == "uint3") return Ty::vec(TyK::UInt, 3);
  if (n == "uint4") return Ty::vec(TyK::UInt, 4);
  if (n == "float3x3") return Ty::mat(3, 3);
  if (n == "float4x4") return Ty::mat(4, 4);
  if (n == "ray") return Ty::prim(TyK::Ray);
  if (n == "hit") return Ty::prim(TyK::Hit);
  if (n == "ray_query") return Ty::prim(TyK::RayQuery);
  if (n == "accel") return Ty::prim(TyK::Accel);
  if (n == "sampler") return Ty::prim(TyK::Sampler);
  return {};
}

static Ty unknown_ty(const std::string& name) {
  Ty t = Ty::prim(TyK::Error);
  t.name = name;
  return t;
}

Ty resolve_ty(const TypeName& tn, const std::unordered_map<std::string, Ty>& structs, Diagnostics* d) {
  if (tn.inner) {
    Ty inner = resolve_ty(*tn.inner, structs, d);
    if (tn.name == "buffer") return Ty::wrap(TyK::Buffer, inner);
    if (tn.name == "texture2d") return Ty::wrap(TyK::Tex, inner);
    if (tn.name == "rwtexture2d") return Ty::wrap(TyK::RwTex, inner);
    if (tn.name == "constant") return Ty::wrap(TyK::ConstBuf, inner);
    if (tn.name == "vec") return Ty::wrap(TyK::VecH, inner);
    if (tn.name == "map") {
      Ty val = tn.inner2 ? resolve_ty(*tn.inner2, structs, d) : inner;
      return Ty::wrap(TyK::MapH, val);
    }
    if (d) d->error("unknown generic type `" + tn.name + "`", tn.span);
    return unknown_ty(tn.name);
  }
  if (auto b = builtin_ty(tn.name)) return *b;
  auto it = structs.find(tn.name);
  if (it != structs.end()) return it->second;
  if (d) d->error("unknown type `" + tn.name + "`", tn.span);
  return unknown_ty(tn.name);
}

std::string Ty::cpp() const {
  switch (k) {
    case TyK::Bool: return "bool";
    case TyK::Int: return "int64_t";
    case TyK::UInt: return "uint64_t";
    case TyK::Float: return "double";
    case TyK::Void: return "void";
    case TyK::String: return "Str";
    case TyK::VecH: return "Vec<" + inner->cpp() + ">";
    case TyK::MapH: return "Map<" + inner->cpp() + ">";
    case TyK::Enum:
    case TyK::Struct: return name;
    case TyK::Error: return name.empty() ? "int64_t" : name;
    default: return "int64_t";
  }
}

Ty field_ty(const Ty& ty, const std::string& name) {
  if (ty.k == TyK::ConstBuf && ty.inner) return field_ty(*ty.inner, name);
  if (ty.k == TyK::Struct) {
    for (auto& f : ty.fields)
      if (f.name == name) return f.ty;
    return Ty::prim(TyK::Error);
  }
  if (ty.k == TyK::Vec) {
    if (name.size() == 1) return Ty::prim(ty.scalar);
    return Ty::vec(ty.scalar, int(name.size() < size_t(ty.n) ? name.size() : size_t(ty.n)));
  }
  if (ty.k == TyK::Ray) {
    if (name == "origin" || name == "dir") return Ty::vec(TyK::Float, 3);
    if (name == "tmin" || name == "tmax") return Ty::prim(TyK::Float);
  }
  if (ty.k == TyK::Hit) {
    if (name == "t") return Ty::prim(TyK::Float);
    if (name == "primitive" || name == "instance") return Ty::prim(TyK::UInt);
    if (name == "bary") return Ty::vec(TyK::Float, 2);
  }
  return Ty::prim(TyK::Error);
}

std::string literal_text(const Literal& lit) {
  switch (lit.kind) {
    case LitKind::Int: return std::to_string(int64_t(lit.u));
    case LitKind::UInt: return std::to_string(lit.u) + "u";
    case LitKind::Float: {
      if (std::isfinite(lit.f) && lit.f == std::floor(lit.f)) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.1f", lit.f);
        return buf;
      }
      char buf[64];
      std::snprintf(buf, sizeof(buf), "%.15g", lit.f);
      return buf;
    }
    case LitKind::Bool: return lit.b ? "true" : "false";
    case LitKind::Str: {
      std::string o = "\"";
      for (char c : lit.s) {
        if (c == '"') o += "\\\"";
        else if (c == '\\') o += "\\\\";
        else if (c == '\n') o += "\\n";
        else o += c;
      }
      o += '"';
      return o;
    }
  }
  return "0";
}

}
