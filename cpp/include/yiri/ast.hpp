#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace yiri {

struct Span {
  uint32_t start = 0;
  uint32_t end = 0;
  static Span make(size_t a, size_t b) { return Span{uint32_t(a), uint32_t(b)}; }
};

enum class Severity { Error, Warning };

struct Diagnostic {
  Severity severity = Severity::Error;
  std::string message;
  std::optional<Span> span;
  std::optional<std::string> note;
};

struct Diagnostics {
  std::vector<Diagnostic> items;
  void error(std::string m, Span s) { items.push_back({Severity::Error, std::move(m), s, {}}); }
  void warn(std::string m, Span s) { items.push_back({Severity::Warning, std::move(m), s, {}}); }
  void error_note(std::string m, Span s, std::string n) {
    items.push_back({Severity::Error, std::move(m), s, std::move(n)});
  }
  bool has_errors() const {
    for (auto& d : items)
      if (d.severity == Severity::Error) return true;
    return false;
  }
  void extend(Diagnostics& o) {
    items.insert(items.end(), o.items.begin(), o.items.end());
  }
};

enum class Kw {
  Resource, Struct, Fn, Let, Const, If, Else, While, For, Return, Break, Continue,
  True, False, Inout, Module, Import, Enum
};

enum class TokKind {
  Ident, IntLit, UIntLit, FloatLit, StrLit, Kw,
  LParen, RParen, LBrace, RBrace, LBracket, RBracket,
  Comma, Semi, Colon, Dot, At, Arrow, Question,
  Assign, Plus, Minus, Star, Slash, Percent,
  PlusEq, MinusEq, StarEq, SlashEq,
  EqEq, NotEq, Lt, LtEq, Gt, GtEq, AndAnd, OrOr,
  Amp, Pipe, Caret, Tilde, Bang, Shl, Shr, Eof
};

struct Token {
  TokKind kind = TokKind::Eof;
  Span span;
  std::string text;
  uint64_t u = 0;
  double f = 0;
  Kw kw = Kw::Fn;
};

enum class BinOp {
  Add, Sub, Mul, Div, Mod, Eq, NotEq, Lt, LtEq, Gt, GtEq, And, Or, BitAnd, BitOr, BitXor, Shl, Shr
};
enum class UnOp { Neg, Not, BitNot };
enum class AssignOp { Assign, Add, Sub, Mul, Div };

enum class LitKind { Int, UInt, Float, Bool, Str };
struct Literal {
  LitKind kind = LitKind::Int;
  uint64_t u = 0;
  double f = 0;
  bool b = false;
  std::string s;
};

struct TypeName {
  std::string name;
  std::unique_ptr<TypeName> inner;
  std::unique_ptr<TypeName> inner2;
  Span span;
  TypeName clone() const {
    TypeName t;
    t.name = name;
    t.span = span;
    if (inner) t.inner = std::make_unique<TypeName>(inner->clone());
    if (inner2) t.inner2 = std::make_unique<TypeName>(inner2->clone());
    return t;
  }
};

struct AnnotationArg {
  std::optional<std::string> key;
  Literal value;
  Span span;
};
struct Annotation {
  std::string name;
  std::vector<AnnotationArg> args;
  Span span;
};

struct Expr;
struct Stmt;
struct Block;

struct CallArg {
  std::optional<std::string> name;
  std::unique_ptr<Expr> value;
  Span span;
};

enum class ExprKind {
  Literal, Ident, Binary, Unary, Call, Method, Member, Index, Ternary
};

struct Expr {
  ExprKind kind = ExprKind::Ident;
  Span span;
  Literal lit;
  std::string name;
  BinOp bop = BinOp::Add;
  UnOp uop = UnOp::Neg;
  std::unique_ptr<Expr> a, b, c;
  std::vector<CallArg> args;
};

struct LetStmt {
  std::vector<Annotation> annotations;
  std::string name;
  std::optional<TypeName> ty;
  std::unique_ptr<Expr> init;
  Span span;
};

struct ConstDecl {
  std::string name;
  std::optional<TypeName> ty;
  std::unique_ptr<Expr> value;
  Span span;
};

enum class StmtKind { Let, Const, Assign, If, While, For, Return, Break, Continue, Expr };

struct Block {
  std::vector<Stmt> stmts;
  Span span;
};

struct Stmt {
  StmtKind kind = StmtKind::Expr;
  Span span;
  LetStmt let;
  ConstDecl cst;
  std::unique_ptr<Expr> target;
  AssignOp aop = AssignOp::Assign;
  std::unique_ptr<Expr> value;
  std::unique_ptr<Expr> cond;
  Block then_b, else_b;
  bool has_else = false;
  std::unique_ptr<Stmt> init;
  std::unique_ptr<Stmt> step;
};

struct FieldDecl {
  std::string name;
  TypeName ty;
  Span span;
};
struct Param {
  std::optional<Annotation> annotation;
  bool inout = false;
  std::string name;
  TypeName ty;
  Span span;
};
struct ResourceDecl {
  std::string name;
  TypeName ty;
  Span span;
};
struct StructDecl {
  std::string name;
  std::vector<FieldDecl> fields;
  Span span;
};
struct EnumDecl {
  std::string name;
  std::vector<std::string> tags;
  Span span;
};
struct FnDecl {
  std::string name;
  std::vector<Annotation> annotations;
  std::vector<Param> params;
  std::optional<TypeName> ret;
  Block body;
  Span span;
};

enum class ItemKind { Resource, Const, Struct, Function, Enum, Module, Import };
struct Item {
  ItemKind kind = ItemKind::Function;
  ResourceDecl resource;
  ConstDecl cst;
  StructDecl strukt;
  FnDecl fn;
  EnumDecl en;
  std::string name;
  Span span;
};

struct File {
  std::vector<Item> items;
  std::string module_name;
  std::vector<std::string> imports;
  bool host = false;
};

struct ParseOut {
  File file;
  Diagnostics diags;
};

ParseOut parse_source(const std::string& src);
bool looks_host(const File& f);

}
