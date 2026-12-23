#include "yiri/ast.hpp"
#include "yiri_host_rt.hpp"
#include <cctype>
#include <cstring>
#include <exception>

namespace yiri {
namespace {

std::optional<Kw> lookup_kw(const std::string& s) {
  if (s == "resource") return Kw::Resource;
  if (s == "struct") return Kw::Struct;
  if (s == "fn") return Kw::Fn;
  if (s == "let") return Kw::Let;
  if (s == "const") return Kw::Const;
  if (s == "if") return Kw::If;
  if (s == "else") return Kw::Else;
  if (s == "while") return Kw::While;
  if (s == "for") return Kw::For;
  if (s == "return") return Kw::Return;
  if (s == "break") return Kw::Break;
  if (s == "continue") return Kw::Continue;
  if (s == "true") return Kw::True;
  if (s == "false") return Kw::False;
  if (s == "inout") return Kw::Inout;
  if (s == "module") return Kw::Module;
  if (s == "import") return Kw::Import;
  if (s == "enum") return Kw::Enum;
  return {};
}

std::string describe(const Token& t) {
  switch (t.kind) {
    case TokKind::Ident: return "identifier `" + t.text + "`";
    case TokKind::IntLit: return "integer `" + std::to_string(t.u) + "`";
    case TokKind::UIntLit: return "integer `" + std::to_string(t.u) + "u`";
    case TokKind::FloatLit: return "float `" + std::to_string(t.f) + "`";
    case TokKind::StrLit: return "string `\"" + t.text + "\"`";
    case TokKind::Kw: {
      const char* n[] = {"Resource","Struct","Fn","Let","Const","If","Else","While","For",
                         "Return","Break","Continue","True","False","Inout","Module","Import","Enum"};
      return std::string("keyword `") + n[int(t.kw)] + "`";
    }
    case TokKind::Eof: return "end of file";
    default: return "`punct`";
  }
}

struct Lexer {
  const std::string& src;
  size_t pos = 0;
  std::vector<Token> toks;
  Diagnostics diags;
  uint8_t peek() const { return pos < src.size() ? uint8_t(src[pos]) : 0; }
  uint8_t at(size_t o) const { return pos + o < src.size() ? uint8_t(src[pos + o]) : 0; }
  void push(TokKind k, size_t start) { toks.push_back({k, Span::make(start, pos), {}, 0, 0, {}}); }
  void run() {
    while (pos < src.size()) {
      uint8_t b = peek();
      if (b == ' ' || b == '\t' || b == '\r' || b == '\n') { pos++; continue; }
      if (b == '/' && at(1) == '/') {
        while (pos < src.size() && peek() != '\n') pos++;
        continue;
      }
      if (b == '/' && at(1) == '*') {
        size_t start = pos;
        pos += 2;
        bool closed = false;
        while (pos < src.size()) {
          if (src[pos] == '*' && at(1) == '/') { pos += 2; closed = true; break; }
          pos++;
        }
        if (!closed) diags.error("unterminated block comment", Span::make(start, pos));
        continue;
      }
      if (std::isdigit(b)) { lex_number(); continue; }
      if (b == '"') { lex_string(); continue; }
      if (b == '_' || std::isalpha(b)) { lex_ident(); continue; }
      lex_punct();
    }
    toks.push_back({TokKind::Eof, Span::make(src.size(), src.size()), {}, 0, 0, {}});
  }
  void lex_ident() {
    size_t start = pos;
    while (pos < src.size() && (src[pos] == '_' || std::isalnum(uint8_t(src[pos])))) pos++;
    std::string text = src.substr(start, pos - start);
    Token t;
    t.span = Span::make(start, pos);
    if (auto kw = lookup_kw(text)) {
      t.kind = TokKind::Kw;
      t.kw = *kw;
    } else {
      t.kind = TokKind::Ident;
      t.text = std::move(text);
    }
    toks.push_back(std::move(t));
  }
  bool eat_u() {
    if (peek() == 'u') { pos++; return true; }
    return false;
  }
  void lex_number() {
    size_t start = pos;
    if (peek() == '0' && (at(1) == 'x' || at(1) == 'X')) {
      pos += 2;
      size_t ds = pos;
      while (std::isxdigit(peek())) pos++;
      if (pos == ds) {
        diags.error("hex literal has no digits", Span::make(start, pos));
        Token t{TokKind::IntLit, Span::make(start, pos), {}, 0, 0, {}};
        toks.push_back(t);
        return;
      }
      uint64_t v = 0;
      try {
        v = std::stoull(src.substr(ds, pos - ds), nullptr, 16);
      } catch (const std::exception&) {
        diags.error("hex literal out of range", Span::make(start, pos));
      }
      bool u = eat_u();
      Token t{u ? TokKind::UIntLit : TokKind::IntLit, Span::make(start, pos), {}, v, 0, {}};
      toks.push_back(t);
      return;
    }
    bool isf = false;
    while (pos < src.size()) {
      uint8_t c = peek();
      if (std::isdigit(c)) pos++;
      else if (c == '.' && std::isdigit(at(1))) { isf = true; pos++; }
      else if ((c == 'e' || c == 'E') && (std::isdigit(at(1)) || at(1) == '-' || at(1) == '+')) {
        isf = true; pos++;
        if (peek() == '-' || peek() == '+') pos++;
      } else break;
    }
    if (peek() == 'f') { isf = true; pos++; }
    else if (!isf) eat_u();
    std::string text = src.substr(start, pos - start);
    Token t;
    t.span = Span::make(start, pos);
    if (isf) {
      std::string n = text;
      if (!n.empty() && n.back() == 'f') n.pop_back();
      t.kind = TokKind::FloatLit;
      try {
        t.f = yiri::parse_float(n);
      } catch (const std::exception&) {
        diags.error("float literal out of range", t.span);
      }
    } else {
      bool u = !text.empty() && text.back() == 'u';
      if (u) text.pop_back();
      t.kind = u ? TokKind::UIntLit : TokKind::IntLit;
      try {
        t.u = std::stoull(text);
      } catch (const std::exception&) {
        diags.error("integer literal out of range", t.span);
      }
    }
    toks.push_back(t);
  }
  void lex_string() {
    size_t start = pos;
    pos++;
    std::string value;
    while (true) {
      if (pos >= src.size() || peek() == '\n') {
        diags.error("unterminated string literal", Span::make(start, pos));
        break;
      }
      if (peek() == '"') { pos++; break; }
      if (peek() == '\\') {
        pos++;
        uint8_t c = peek();
        if (c == 'n') value += '\n';
        else if (c == 't') value += '\t';
        else if (c == '"') value += '"';
        else if (c == '\\') value += '\\';
        else {
          diags.error(std::string("unknown escape `\\") + char(c) + "`",
                      Span::make(pos ? pos - 1 : 0, pos + 1));
          value += char(c);
        }
        if (pos < src.size()) pos++;
      } else {
        value += char(peek());
        pos++;
      }
    }
    Token t{TokKind::StrLit, Span::make(start, pos), value, 0, 0, {}};
    toks.push_back(t);
  }
  void lex_punct() {
    size_t start = pos;
    uint8_t b = peek();
    uint8_t two = at(1);
    auto two_tok = [&](TokKind k) {
      pos += 2;
      push(k, start);
    };
    if (b == '-' && two == '>') return two_tok(TokKind::Arrow);
    if (b == '+' && two == '=') return two_tok(TokKind::PlusEq);
    if (b == '-' && two == '=') return two_tok(TokKind::MinusEq);
    if (b == '*' && two == '=') return two_tok(TokKind::StarEq);
    if (b == '/' && two == '=') return two_tok(TokKind::SlashEq);
    if (b == '=' && two == '=') return two_tok(TokKind::EqEq);
    if (b == '!' && two == '=') return two_tok(TokKind::NotEq);
    if (b == '<' && two == '=') return two_tok(TokKind::LtEq);
    if (b == '>' && two == '=') return two_tok(TokKind::GtEq);
    if (b == '&' && two == '&') return two_tok(TokKind::AndAnd);
    if (b == '|' && two == '|') return two_tok(TokKind::OrOr);
    if (b == '<' && two == '<') return two_tok(TokKind::Shl);
    if (b == '>' && two == '>') return two_tok(TokKind::Shr);
    TokKind k;
    switch (b) {
      case '(': k = TokKind::LParen; break;
      case ')': k = TokKind::RParen; break;
      case '{': k = TokKind::LBrace; break;
      case '}': k = TokKind::RBrace; break;
      case '[': k = TokKind::LBracket; break;
      case ']': k = TokKind::RBracket; break;
      case ',': k = TokKind::Comma; break;
      case ';': k = TokKind::Semi; break;
      case ':': k = TokKind::Colon; break;
      case '.': k = TokKind::Dot; break;
      case '@': k = TokKind::At; break;
      case '?': k = TokKind::Question; break;
      case '=': k = TokKind::Assign; break;
      case '+': k = TokKind::Plus; break;
      case '-': k = TokKind::Minus; break;
      case '*': k = TokKind::Star; break;
      case '/': k = TokKind::Slash; break;
      case '%': k = TokKind::Percent; break;
      case '<': k = TokKind::Lt; break;
      case '>': k = TokKind::Gt; break;
      case '&': k = TokKind::Amp; break;
      case '|': k = TokKind::Pipe; break;
      case '^': k = TokKind::Caret; break;
      case '~': k = TokKind::Tilde; break;
      case '!': k = TokKind::Bang; break;
      default:
        diags.error(std::string("unexpected character `") + char(b) + "`",
                    Span::make(start, start + 1));
        pos++;
        return;
    }
    pos++;
    push(k, start);
  }
};

struct Parser {
  std::vector<Token> toks;
  size_t pos = 0;
  Diagnostics diags;
  const Token& tok() const { return toks[pos]; }
  TokKind cur() const { return tok().kind; }
  Span cspan() const { return tok().span; }
  bool at_eof() const { return cur() == TokKind::Eof; }
  Token advance() {
    Token t = toks[pos];
    if (t.kind != TokKind::Eof) pos++;
    return t;
  }
  bool eat(TokKind k) {
    if (cur() == k) { advance(); return true; }
    return false;
  }
  bool eat_kw(Kw k) {
    if (cur() == TokKind::Kw && tok().kw == k) { advance(); return true; }
    return false;
  }
  bool expect(TokKind k, const char* what) {
    if (eat(k)) return true;
    diags.error(std::string("expected ") + what + ", found " + describe(tok()), cspan());
    return false;
  }
  std::string expect_ident(const char* what) {
    if (cur() == TokKind::Ident) return advance().text;
    diags.error(std::string("expected ") + what + ", found " + describe(tok()),
                toks[pos ? pos - 1 : 0].span);
    return "<error>";
  }
  void sync_item() {
    while (!at_eof()) {
      if (cur() == TokKind::At || (cur() == TokKind::Kw &&
          (tok().kw == Kw::Resource || tok().kw == Kw::Struct || tok().kw == Kw::Fn ||
           tok().kw == Kw::Const || tok().kw == Kw::Module || tok().kw == Kw::Import ||
           tok().kw == Kw::Enum)))
        return;
      advance();
    }
  }
  void sync_stmt() {
    while (!at_eof()) {
      if (cur() == TokKind::Semi) { advance(); return; }
      if (cur() == TokKind::RBrace) return;
      advance();
    }
  }

  std::optional<Literal> parse_literal() {
    Token t = advance();
    Literal l;
    if (t.kind == TokKind::IntLit) { l.kind = LitKind::Int; l.u = t.u; return l; }
    if (t.kind == TokKind::UIntLit) { l.kind = LitKind::UInt; l.u = t.u; return l; }
    if (t.kind == TokKind::FloatLit) { l.kind = LitKind::Float; l.f = t.f; return l; }
    if (t.kind == TokKind::StrLit) { l.kind = LitKind::Str; l.s = t.text; return l; }
    if (t.kind == TokKind::Kw && t.kw == Kw::True) { l.kind = LitKind::Bool; l.b = true; return l; }
    if (t.kind == TokKind::Kw && t.kw == Kw::False) { l.kind = LitKind::Bool; l.b = false; return l; }
    if (t.kind == TokKind::Minus) {
      Token n = advance();
      if (n.kind == TokKind::IntLit) { l.kind = LitKind::Int; l.u = uint64_t(-int64_t(n.u)); return l; }
      if (n.kind == TokKind::FloatLit) { l.kind = LitKind::Float; l.f = -n.f; return l; }
    }
    return {};
  }

  std::vector<Annotation> parse_annotations() {
    std::vector<Annotation> out;
    while (eat(TokKind::At)) {
      Span start = toks[pos ? pos - 1 : 0].span;
      std::string name = expect_ident("annotation name");
      std::vector<AnnotationArg> args;
      if (eat(TokKind::LParen)) {
        while (!at_eof() && cur() != TokKind::RParen) {
          Span as = cspan();
          std::optional<std::string> key;
          if (cur() == TokKind::Ident && pos + 1 < toks.size() && toks[pos + 1].kind == TokKind::Colon) {
            key = advance().text;
            advance();
          }
          auto v = parse_literal();
          if (v) {
            Span end = toks[pos ? pos - 1 : 0].span;
            args.push_back({key, *v, Span::make(as.start, end.end)});
          } else {
            diags.error("expected a literal in annotation arguments", cspan());
            advance();
          }
          if (!eat(TokKind::Comma)) break;
        }
        expect(TokKind::RParen, "`)` after annotation arguments");
      }
      Span end = toks[pos ? pos - 1 : 0].span;
      out.push_back({name, std::move(args), Span::make(start.start, end.end)});
    }
    return out;
  }

  std::optional<TypeName> parse_type() {
    Span sp = cspan();
    if (cur() != TokKind::Ident) {
      diags.error("expected a type, found " + describe(tok()), toks[pos ? pos - 1 : 0].span);
      return {};
    }
    std::string name = advance().text;
    if (eat(TokKind::Lt)) {
      auto inner = parse_type();
      if (!inner) return {};
      TypeName t;
      t.name = name;
      t.inner = std::make_unique<TypeName>(std::move(*inner));
      if (eat(TokKind::Comma)) {
        auto inner2 = parse_type();
        if (!inner2) return {};
        t.inner2 = std::make_unique<TypeName>(std::move(*inner2));
      }
      Span end = cspan();
      if (cur() == TokKind::Shr) {
        toks[pos].kind = TokKind::Gt;
      } else {
        expect(TokKind::Gt, "`>` after type argument");
      }
      t.span = Span::make(sp.start, end.end);
      return t;
    }
    TypeName t;
    t.name = name;
    t.span = sp;
    return t;
  }

  std::optional<Expr> parse_expr();
  std::optional<Expr> parse_binary(int min_prec);
  std::optional<Expr> parse_unary();
  std::optional<Expr> parse_postfix();
  std::optional<Expr> parse_primary();
  std::optional<std::vector<CallArg>> parse_call_args();
  std::optional<Block> parse_block();
  std::optional<Stmt> parse_stmt();
  std::optional<LetStmt> parse_let(std::vector<Annotation> anns, bool semi);
  std::optional<ConstDecl> parse_const();
  std::optional<AssignOp> eat_assign();

  File parse_file() {
    File f;
    while (!at_eof()) {
      if (eat_kw(Kw::Module)) {
        f.module_name = expect_ident("module name");
        expect(TokKind::Semi, "`;` after module");
        f.host = true;
        continue;
      }
      if (eat_kw(Kw::Import)) {
        f.imports.push_back(expect_ident("import name"));
        expect(TokKind::Semi, "`;` after import");
        continue;
      }
      auto anns = parse_annotations();
      if (eat_kw(Kw::Enum)) {
        EnumDecl e;
        e.span = cspan();
        e.name = expect_ident("enum name");
        expect(TokKind::LBrace, "`{` after enum");
        while (!at_eof() && cur() != TokKind::RBrace) {
          e.tags.push_back(expect_ident("enum tag"));
          if (!eat(TokKind::Comma)) break;
        }
        expect(TokKind::RBrace, "`}` after enum");
        Item it;
        it.kind = ItemKind::Enum;
        it.en = std::move(e);
        f.items.push_back(std::move(it));
        f.host = true;
        continue;
      }
      if (cur() == TokKind::Kw && tok().kw == Kw::Resource) {
        ResourceDecl r;
        r.span = cspan();
        advance();
        r.name = expect_ident("resource name");
        expect(TokKind::Colon, "`:` after resource name");
        auto ty = parse_type();
        if (!ty) { sync_item(); continue; }
        r.ty = std::move(*ty);
        expect(TokKind::Semi, "`;` after resource declaration");
        Item it;
        it.kind = ItemKind::Resource;
        it.resource = std::move(r);
        f.items.push_back(std::move(it));
        continue;
      }
      if (cur() == TokKind::Kw && tok().kw == Kw::Const) {
        auto c = parse_const();
        if (!c) { sync_item(); continue; }
        Item it;
        it.kind = ItemKind::Const;
        it.cst = std::move(*c);
        f.items.push_back(std::move(it));
        continue;
      }
      if (cur() == TokKind::Kw && tok().kw == Kw::Struct) {
        Span start = cspan();
        advance();
        StructDecl s;
        s.name = expect_ident("struct name");
        expect(TokKind::LBrace, "`{` after struct name");
        while (!at_eof() && cur() != TokKind::RBrace) {
          Span fs = cspan();
          FieldDecl fd;
          fd.name = expect_ident("field name");
          expect(TokKind::Colon, "`:` after field name");
          auto ty = parse_type();
          if (!ty) { sync_stmt(); continue; }
          fd.ty = std::move(*ty);
          fd.span = Span::make(fs.start, toks[pos ? pos - 1 : 0].span.end);
          s.fields.push_back(std::move(fd));
          if (!eat(TokKind::Comma)) break;
        }
        expect(TokKind::RBrace, "`}` after struct fields");
        s.span = Span::make(start.start, toks[pos ? pos - 1 : 0].span.end);
        Item it;
        it.kind = ItemKind::Struct;
        it.strukt = std::move(s);
        f.items.push_back(std::move(it));
        continue;
      }
      if (cur() == TokKind::Kw && tok().kw == Kw::Fn) {
        Span start = anns.empty() ? cspan() : anns[0].span;
        advance();
        FnDecl fn;
        fn.annotations = std::move(anns);
        fn.name = expect_ident("function name");
        expect(TokKind::LParen, "`(` after function name");
        while (!at_eof() && cur() != TokKind::RParen) {
          Span ps = cspan();
          Param p;
          auto pa = parse_annotations();
          if (pa.size() > 1) diags.error("a parameter can have at most one annotation", pa[1].span);
          if (!pa.empty()) p.annotation = pa[0];
          p.inout = eat_kw(Kw::Inout);
          p.name = expect_ident("parameter name");
          expect(TokKind::Colon, "`:` after parameter name");
          auto ty = parse_type();
          if (!ty) break;
          p.ty = std::move(*ty);
          p.span = Span::make(ps.start, toks[pos ? pos - 1 : 0].span.end);
          fn.params.push_back(std::move(p));
          if (!eat(TokKind::Comma)) break;
        }
        expect(TokKind::RParen, "`)` after parameters");
        if (eat(TokKind::Arrow)) {
          auto ty = parse_type();
          if (ty) fn.ret = std::move(*ty);
        }
        if (eat(TokKind::Semi)) continue;
        auto body = parse_block();
        if (!body) { sync_item(); continue; }
        fn.body = std::move(*body);
        fn.span = Span::make(start.start, fn.body.span.end);
        Item it;
        it.kind = ItemKind::Function;
        it.fn = std::move(fn);
        f.items.push_back(std::move(it));
        continue;
      }
      diags.error("expected a declaration (resource/struct/fn/const), found " + describe(tok()),
                  cspan());
      sync_item();
    }
    return f;
  }
};

std::optional<AssignOp> Parser::eat_assign() {
  switch (cur()) {
    case TokKind::Assign: advance(); return AssignOp::Assign;
    case TokKind::PlusEq: advance(); return AssignOp::Add;
    case TokKind::MinusEq: advance(); return AssignOp::Sub;
    case TokKind::StarEq: advance(); return AssignOp::Mul;
    case TokKind::SlashEq: advance(); return AssignOp::Div;
    default: return {};
  }
}

std::optional<ConstDecl> Parser::parse_const() {
  Span start = cspan();
  advance();
  ConstDecl c;
  c.name = expect_ident("const name");
  if (eat(TokKind::Colon)) {
    auto ty = parse_type();
    if (!ty) return {};
    c.ty = std::move(*ty);
  }
  expect(TokKind::Assign, "`=` in const declaration");
  auto v = parse_expr();
  if (!v) return {};
  c.value = std::make_unique<Expr>(std::move(*v));
  Span end = cspan();
  expect(TokKind::Semi, "`;` after const declaration");
  c.span = Span::make(start.start, end.end);
  return c;
}

std::optional<LetStmt> Parser::parse_let(std::vector<Annotation> anns, bool semi) {
  Span start = anns.empty() ? cspan() : anns[0].span;
  advance();
  LetStmt s;
  s.annotations = std::move(anns);
  s.name = expect_ident("variable name");
  if (eat(TokKind::Colon)) {
    auto ty = parse_type();
    if (!ty) return {};
    s.ty = std::move(*ty);
  }
  if (eat(TokKind::Assign)) {
    auto v = parse_expr();
    if (!v) return {};
    s.init = std::make_unique<Expr>(std::move(*v));
  }
  Span end = cspan();
  if (semi) expect(TokKind::Semi, "`;` after let statement");
  s.span = Span::make(start.start, end.end);
  return s;
}

std::optional<Block> Parser::parse_block() {
  Span start = cspan();
  if (!expect(TokKind::LBrace, "`{` to start a block")) return {};
  Block b;
  while (!at_eof() && cur() != TokKind::RBrace) {
    auto s = parse_stmt();
    if (s) b.stmts.push_back(std::move(*s));
    else sync_stmt();
  }
  Span end = cspan();
  expect(TokKind::RBrace, "`}` to close a block");
  b.span = Span::make(start.start, end.end);
  return b;
}

std::optional<Stmt> Parser::parse_stmt() {
  if (cur() == TokKind::At) {
    auto anns = parse_annotations();
    if (!(cur() == TokKind::Kw && tok().kw == Kw::Let)) {
      diags.error("annotations on statements are only allowed on `let`", cspan());
      return {};
    }
    auto l = parse_let(std::move(anns), true);
    if (!l) return {};
    Stmt s;
    s.kind = StmtKind::Let;
    s.let = std::move(*l);
    s.span = s.let.span;
    return s;
  }
  if (cur() == TokKind::Kw && tok().kw == Kw::Let) {
    auto l = parse_let({}, true);
    if (!l) return {};
    Stmt s;
    s.kind = StmtKind::Let;
    s.let = std::move(*l);
    s.span = s.let.span;
    return s;
  }
  if (cur() == TokKind::Kw && tok().kw == Kw::Const) {
    auto c = parse_const();
    if (!c) return {};
    Stmt s;
    s.kind = StmtKind::Const;
    s.cst = std::move(*c);
    s.span = s.cst.span;
    return s;
  }
  if (cur() == TokKind::Kw && tok().kw == Kw::If) {
    Span start = cspan();
    advance();
    auto cond = parse_expr();
    if (!cond) return {};
    auto then = parse_block();
    if (!then) return {};
    Stmt s;
    s.kind = StmtKind::If;
    s.cond = std::make_unique<Expr>(std::move(*cond));
    s.then_b = std::move(*then);
    if (eat_kw(Kw::Else)) {
      s.has_else = true;
      if (cur() == TokKind::Kw && tok().kw == Kw::If) {
        auto nested = parse_stmt();
        if (!nested) return {};
        s.else_b.stmts.push_back(std::move(*nested));
        s.else_b.span = s.else_b.stmts[0].span;
      } else {
        auto eb = parse_block();
        if (!eb) return {};
        s.else_b = std::move(*eb);
      }
    }
    s.span = Span::make(start.start, toks[pos ? pos - 1 : 0].span.end);
    return s;
  }
  if (cur() == TokKind::Kw && tok().kw == Kw::While) {
    Span start = cspan();
    advance();
    auto cond = parse_expr();
    if (!cond) return {};
    auto body = parse_block();
    if (!body) return {};
    Stmt s;
    s.kind = StmtKind::While;
    s.cond = std::make_unique<Expr>(std::move(*cond));
    s.then_b = std::move(*body);
    s.span = Span::make(start.start, s.then_b.span.end);
    return s;
  }
  if (cur() == TokKind::Kw && tok().kw == Kw::For) {
    Span start = cspan();
    advance();
    expect(TokKind::LParen, "`(` after for");
    Stmt s;
    s.kind = StmtKind::For;
    if (cur() == TokKind::Kw && tok().kw == Kw::Let) {
      auto l = parse_let({}, false);
      if (!l) return {};
      auto init = std::make_unique<Stmt>();
      init->kind = StmtKind::Let;
      init->let = std::move(*l);
      init->span = init->let.span;
      s.init = std::move(init);
    } else {
      auto t = parse_expr();
      if (!t) return {};
      auto op = eat_assign();
      if (!op) {
        diags.error("for-loop initializer must be `let` or an assignment", cspan());
        return {};
      }
      auto v = parse_expr();
      if (!v) return {};
      auto init = std::make_unique<Stmt>();
      init->kind = StmtKind::Assign;
      init->target = std::make_unique<Expr>(std::move(*t));
      init->aop = *op;
      init->value = std::make_unique<Expr>(std::move(*v));
      s.init = std::move(init);
    }
    expect(TokKind::Semi, "`;` after for-loop initializer");
    auto cond = parse_expr();
    if (!cond) return {};
    s.cond = std::make_unique<Expr>(std::move(*cond));
    expect(TokKind::Semi, "`;` after for-loop condition");
    auto tgt = parse_expr();
    if (!tgt) return {};
    auto op = eat_assign();
    if (!op) {
      diags.error("for-loop step must be an assignment", cspan());
      return {};
    }
    auto val = parse_expr();
    if (!val) return {};
    auto st = std::make_unique<Stmt>();
    st->kind = StmtKind::Assign;
    st->target = std::make_unique<Expr>(std::move(*tgt));
    st->aop = *op;
    st->value = std::make_unique<Expr>(std::move(*val));
    s.step = std::move(st);
    expect(TokKind::RParen, "`)` after for-loop clauses");
    auto body = parse_block();
    if (!body) return {};
    s.then_b = std::move(*body);
    s.span = Span::make(start.start, s.then_b.span.end);
    return s;
  }
  if (cur() == TokKind::Kw && tok().kw == Kw::Break) {
    Span start = cspan();
    advance();
    Span end = cspan();
    expect(TokKind::Semi, "`;` after break");
    Stmt s;
    s.kind = StmtKind::Break;
    s.span = Span::make(start.start, end.end);
    return s;
  }
  if (cur() == TokKind::Kw && tok().kw == Kw::Continue) {
    Span start = cspan();
    advance();
    Span end = cspan();
    expect(TokKind::Semi, "`;` after continue");
    Stmt s;
    s.kind = StmtKind::Continue;
    s.span = Span::make(start.start, end.end);
    return s;
  }
  if (cur() == TokKind::Kw && tok().kw == Kw::Return) {
    Span start = cspan();
    advance();
    Stmt s;
    s.kind = StmtKind::Return;
    if (cur() != TokKind::Semi) {
      auto v = parse_expr();
      if (!v) return {};
      s.value = std::make_unique<Expr>(std::move(*v));
    }
    Span end = cspan();
    expect(TokKind::Semi, "`;` after return");
    s.span = Span::make(start.start, end.end);
    return s;
  }
  auto e = parse_expr();
  if (!e) return {};
  Span sp = e->span;
  if (auto op = eat_assign()) {
    auto v = parse_expr();
    if (!v) return {};
    Span end = cspan();
    expect(TokKind::Semi, "`;` after assignment");
    Stmt s;
    s.kind = StmtKind::Assign;
    s.target = std::make_unique<Expr>(std::move(*e));
    s.aop = *op;
    s.value = std::make_unique<Expr>(std::move(*v));
    s.span = Span::make(sp.start, end.end);
    return s;
  }
  Span end = cspan();
  expect(TokKind::Semi, "`;` after expression");
  Stmt s;
  s.kind = StmtKind::Expr;
  s.value = std::make_unique<Expr>(std::move(*e));
  s.span = Span::make(sp.start, end.end);
  return s;
}

static std::optional<std::pair<BinOp, int>> binop(TokKind k) {
  switch (k) {
    case TokKind::OrOr: return {{BinOp::Or, 1}};
    case TokKind::AndAnd: return {{BinOp::And, 2}};
    case TokKind::Pipe: return {{BinOp::BitOr, 3}};
    case TokKind::Caret: return {{BinOp::BitXor, 4}};
    case TokKind::Amp: return {{BinOp::BitAnd, 5}};
    case TokKind::EqEq: return {{BinOp::Eq, 6}};
    case TokKind::NotEq: return {{BinOp::NotEq, 6}};
    case TokKind::Lt: return {{BinOp::Lt, 7}};
    case TokKind::LtEq: return {{BinOp::LtEq, 7}};
    case TokKind::Gt: return {{BinOp::Gt, 7}};
    case TokKind::GtEq: return {{BinOp::GtEq, 7}};
    case TokKind::Shl: return {{BinOp::Shl, 8}};
    case TokKind::Shr: return {{BinOp::Shr, 8}};
    case TokKind::Plus: return {{BinOp::Add, 9}};
    case TokKind::Minus: return {{BinOp::Sub, 9}};
    case TokKind::Star: return {{BinOp::Mul, 10}};
    case TokKind::Slash: return {{BinOp::Div, 10}};
    case TokKind::Percent: return {{BinOp::Mod, 10}};
    default: return {};
  }
}

std::optional<Expr> Parser::parse_expr() {
  auto e = parse_binary(0);
  if (!e) return {};
  if (eat(TokKind::Question)) {
    auto th = parse_expr();
    if (!th) return {};
    expect(TokKind::Colon, "`:` in ternary expression");
    auto el = parse_expr();
    if (!el) return {};
    Expr t;
    t.kind = ExprKind::Ternary;
    t.span = Span::make(e->span.start, el->span.end);
    t.a = std::make_unique<Expr>(std::move(*e));
    t.b = std::make_unique<Expr>(std::move(*th));
    t.c = std::make_unique<Expr>(std::move(*el));
    return t;
  }
  return e;
}

std::optional<Expr> Parser::parse_binary(int min_prec) {
  auto lhs = parse_unary();
  if (!lhs) return {};
  while (auto bp = binop(cur())) {
    if (bp->second < min_prec) break;
    BinOp op = bp->first;
    int prec = bp->second;
    advance();
    auto rhs = parse_binary(prec + 1);
    if (!rhs) return {};
    Expr e;
    e.kind = ExprKind::Binary;
    e.bop = op;
    e.span = Span::make(lhs->span.start, rhs->span.end);
    e.a = std::make_unique<Expr>(std::move(*lhs));
    e.b = std::make_unique<Expr>(std::move(*rhs));
    lhs = std::move(e);
  }
  return lhs;
}

std::optional<Expr> Parser::parse_unary() {
  UnOp op;
  bool match = false;
  if (cur() == TokKind::Minus) { op = UnOp::Neg; match = true; }
  else if (cur() == TokKind::Bang) { op = UnOp::Not; match = true; }
  else if (cur() == TokKind::Tilde) { op = UnOp::BitNot; match = true; }
  if (match) {
    Span start = cspan();
    advance();
    auto e = parse_unary();
    if (!e) return {};
    Expr u;
    u.kind = ExprKind::Unary;
    u.uop = op;
    u.span = Span::make(start.start, e->span.end);
    u.a = std::make_unique<Expr>(std::move(*e));
    return u;
  }
  return parse_postfix();
}

std::optional<std::vector<CallArg>> Parser::parse_call_args() {
  expect(TokKind::LParen, "`(`");
  std::vector<CallArg> args;
  while (!at_eof() && cur() != TokKind::RParen) {
    Span start = cspan();
    std::optional<std::string> name;
    if (cur() == TokKind::Ident && pos + 1 < toks.size() && toks[pos + 1].kind == TokKind::Colon) {
      name = advance().text;
      advance();
    }
    auto v = parse_expr();
    if (!v) return {};
    CallArg a;
    a.name = name;
    a.value = std::make_unique<Expr>(std::move(*v));
    a.span = Span::make(start.start, toks[pos ? pos - 1 : 0].span.end);
    args.push_back(std::move(a));
    if (!eat(TokKind::Comma)) break;
  }
  expect(TokKind::RParen, "`)` after arguments");
  return args;
}

std::optional<Expr> Parser::parse_postfix() {
  auto expr = parse_primary();
  if (!expr) return {};
  while (true) {
    if (cur() == TokKind::LParen) {
      auto args = parse_call_args();
      if (!args) return {};
      if (expr->kind != ExprKind::Ident) {
        diags.error("only plain names are callable", expr->span);
        return {};
      }
      Expr c;
      c.kind = ExprKind::Call;
      c.name = expr->name;
      c.args = std::move(*args);
      c.span = Span::make(expr->span.start, toks[pos ? pos - 1 : 0].span.end);
      expr = std::move(c);
    } else if (eat(TokKind::Dot)) {
      std::string name = expect_ident("member name");
      if (cur() == TokKind::LParen) {
        auto args = parse_call_args();
        if (!args) return {};
        Expr m;
        m.kind = ExprKind::Method;
        m.name = name;
        m.a = std::make_unique<Expr>(std::move(*expr));
        m.args = std::move(*args);
        m.span = Span::make(m.a->span.start, toks[pos ? pos - 1 : 0].span.end);
        expr = std::move(m);
      } else {
        Expr m;
        m.kind = ExprKind::Member;
        m.name = name;
        m.a = std::make_unique<Expr>(std::move(*expr));
        m.span = Span::make(m.a->span.start, toks[pos ? pos - 1 : 0].span.end);
        expr = std::move(m);
      }
    } else if (eat(TokKind::LBracket)) {
      auto idx = parse_expr();
      if (!idx) return {};
      Span end = cspan();
      expect(TokKind::RBracket, "`]` after index");
      Expr i;
      i.kind = ExprKind::Index;
      i.a = std::make_unique<Expr>(std::move(*expr));
      i.b = std::make_unique<Expr>(std::move(*idx));
      i.span = Span::make(i.a->span.start, end.end);
      expr = std::move(i);
    } else break;
  }
  return expr;
}

std::optional<Expr> Parser::parse_primary() {
  Span sp = cspan();
  Token t = advance();
  Expr e;
  e.span = sp;
  if (t.kind == TokKind::IntLit) { e.kind = ExprKind::Literal; e.lit.kind = LitKind::Int; e.lit.u = t.u; return e; }
  if (t.kind == TokKind::UIntLit) { e.kind = ExprKind::Literal; e.lit.kind = LitKind::UInt; e.lit.u = t.u; return e; }
  if (t.kind == TokKind::FloatLit) { e.kind = ExprKind::Literal; e.lit.kind = LitKind::Float; e.lit.f = t.f; return e; }
  if (t.kind == TokKind::StrLit) { e.kind = ExprKind::Literal; e.lit.kind = LitKind::Str; e.lit.s = t.text; return e; }
  if (t.kind == TokKind::Kw && t.kw == Kw::True) { e.kind = ExprKind::Literal; e.lit.kind = LitKind::Bool; e.lit.b = true; return e; }
  if (t.kind == TokKind::Kw && t.kw == Kw::False) { e.kind = ExprKind::Literal; e.lit.kind = LitKind::Bool; e.lit.b = false; return e; }
  if (t.kind == TokKind::Ident) { e.kind = ExprKind::Ident; e.name = t.text; return e; }
  if (t.kind == TokKind::LParen) {
    auto inner = parse_expr();
    if (!inner) return {};
    expect(TokKind::RParen, "`)` after expression");
    return inner;
  }
  diags.error("expected an expression, found " + describe(t), sp);
  return {};
}

}

ParseOut parse_source(const std::string& src) {
  Lexer lx{src};
  lx.toks.reserve(src.size() / 8);
  lx.run();
  Parser p;
  p.toks = std::move(lx.toks);
  p.diags = std::move(lx.diags);
  File f = p.parse_file();
  ParseOut o;
  o.file = std::move(f);
  o.diags = std::move(p.diags);
  return o;
}

bool looks_host(const File& f) {
  if (f.host || !f.module_name.empty()) return true;
  for (auto& it : f.items) {
    if (it.kind == ItemKind::Enum) return true;
    if (it.kind == ItemKind::Function) {
      for (auto& a : it.fn.annotations)
        if (a.name == "host" || a.name == "kernel") {
          if (a.name == "host") return true;
        }
    }
  }
  return false;
}

}
