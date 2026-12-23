#pragma once
#include "yiri/ast.hpp"
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace yiri {
enum class TyK {
  Bool, Int, UInt, Float, Half, Void, Error, Ray, Hit, RayQuery, Accel, Sampler,
  Vec, Mat, Buffer, Tex, RwTex, ConstBuf, Struct, String, VecH, MapH, Enum
};

struct TyField;

struct Ty {
  TyK k = TyK::Error;
  TyK scalar = TyK::Float;
  int n = 0;
  int m = 0;
  std::string name;
  std::shared_ptr<Ty> inner;
  std::vector<TyField> fields;

  static Ty prim(TyK k);
  static Ty vec(TyK s, int n);
  static Ty mat(int n, int m);
  static Ty wrap(TyK k, Ty inner);
  static Ty strukt(std::string name, std::vector<TyField> fields);

  std::string cpp() const;
};

struct TyField {
  std::string name;
  Ty ty;
};

inline Ty Ty::prim(TyK k) {
  Ty t;
  t.k = k;
  return t;
}
inline Ty Ty::vec(TyK s, int n) {
  Ty t;
  t.k = TyK::Vec;
  t.scalar = s;
  t.n = n;
  return t;
}
inline Ty Ty::mat(int n, int m) {
  Ty t;
  t.k = TyK::Mat;
  t.n = n;
  t.m = m;
  return t;
}
inline Ty Ty::wrap(TyK k, Ty inner) {
  Ty t;
  t.k = k;
  t.inner = std::make_shared<Ty>(std::move(inner));
  return t;
}
inline Ty Ty::strukt(std::string name, std::vector<TyField> fields) {
  Ty t;
  t.k = TyK::Struct;
  t.name = std::move(name);
  t.fields = std::move(fields);
  return t;
}

std::optional<Ty> builtin_ty(const std::string& n);
Ty resolve_ty(const TypeName& tn, const std::unordered_map<std::string, Ty>& structs, Diagnostics* d);
Ty field_ty(const Ty& ty, const std::string& name);
std::string literal_text(const Literal& lit);

}
