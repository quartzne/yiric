import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const here = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(here, "..");
const g = JSON.parse(fs.readFileSync(path.join(root, "syntaxes", "yiri.tmLanguage.json"), "utf8"));
const pkg = JSON.parse(fs.readFileSync(path.join(root, "package.json"), "utf8"));
JSON.parse(fs.readFileSync(path.join(root, "language-configuration.json"), "utf8"));

let failures = 0;
const fail = (m) => { failures++; console.log("FAIL " + m); };

let nRegex = 0;
(function walk(node, where) {
  if (Array.isArray(node)) { node.forEach((n, i) => walk(n, `${where}[${i}]`)); return; }
  if (node && typeof node === "object") {
    for (const k of ["match", "begin", "end"]) {
      if (typeof node[k] === "string") {
        nRegex++;
        try { new RegExp(node[k], "g"); } catch (e) { fail(`${where}.${k}: ${e.message}`); }
      }
    }
    for (const [k, v] of Object.entries(node)) walk(v, `${where}.${k}`);
  }
})(g, "grammar");
console.log(`regexes compiled: ${nRegex}`);

(function walk(node) {
  if (Array.isArray(node)) { node.forEach(walk); return; }
  if (node && typeof node === "object") {
    if (typeof node.include === "string" && node.include.startsWith("#") && !g.repository[node.include.slice(1)]) {
      fail(`unresolved include ${node.include}`);
    }
    Object.values(node).forEach(walk);
  }
})(g);

const gram = pkg.contributes.grammars[0];
if (gram.scopeName !== g.scopeName) fail("package.json scopeName != grammar scopeName");
if (!fs.existsSync(path.join(root, gram.path))) fail("grammar path missing");
if (!fs.existsSync(path.join(root, pkg.contributes.languages[0].configuration))) fail("language configuration missing");

function expand(patterns) {
  const out = [];
  for (const p of patterns || []) {
    if (p.include) {
      const r = g.repository[p.include.slice(1)];
      const container = r.patterns && !r.begin && !r.match;
      out.push(...(container ? expand(r.patterns) : [r]));
    } else out.push(p);
  }
  return out;
}
const rxCache = new Map();
const rx = (s) => { if (!rxCache.has(s)) rxCache.set(s, new RegExp(s, "g")); return rxCache.get(s); };

function tokenize(line, stateIn) {
  const stack = stateIn ? [...stateIn] : [{ rule: null, scopes: [g.scopeName] }];
  const toks = [];
  let pos = 0;
  const emit = (a, b, scopes) => { if (b > a) toks.push({ text: line.slice(a, b), scopes }); };
  function emitCaptured(m, scopes, name, captures) {
    const base = name ? [...scopes, ...name.split(" ")] : scopes;
    const s = m.index, e = m.index + m[0].length;
    if (!captures) { emit(s, e, base); return; }
    const spans = [];
    for (const [k, v] of Object.entries(captures)) {
      const i = Number(k);
      if (i === 0) { spans.push([s, e, v.name]); continue; }
      if (m.indices && m.indices[i]) spans.push([m.indices[i][0], m.indices[i][1], v.name]);
    }
    spans.sort((a, b) => a[0] - b[0]);
    let cur = s;
    for (const [a, b, n] of spans) {
      emit(cur, a, base);
      emit(a, b, [...base, ...n.split(" ")]);
      cur = b;
    }
    emit(cur, e, base);
  }
  let guard = 0;
  while (pos < line.length && guard++ < 10000) {
    const top = stack[stack.length - 1];
    const pats = expand(top.rule ? top.rule.patterns : g.patterns);
    let best = null;
    if (top.rule && top.rule.end) {
      const r = rx(top.rule.end); r.lastIndex = pos;
      const re = new RegExp(r.source, "dg"); re.lastIndex = pos;
      const m = re.exec(line);
      if (m) best = { m, kind: "end" };
    }
    for (const p of pats) {
      const src = p.match ?? p.begin;
      const re = new RegExp(src, "dg"); re.lastIndex = pos;
      const m = re.exec(line);
      if (!m) continue;
      if (m[0].length === 0) continue;
      if (!best || m.index < best.m.index) best = { m, kind: p.begin ? "begin" : "match", p };
    }
    if (!best) { emit(pos, line.length, top.scopes); break; }
    emit(pos, best.m.index, top.scopes);
    if (best.kind === "end") {
      emitCaptured(best.m, top.scopes, null, top.rule.endCaptures);
      stack.pop();
    } else if (best.kind === "match") {
      emitCaptured(best.m, top.scopes, best.p.name, best.p.captures);
    } else {
      const sc = best.p.name ? [...top.scopes, ...best.p.name.split(" ")] : top.scopes;
      emitCaptured(best.m, top.scopes, best.p.name, best.p.beginCaptures);
      stack.push({ rule: best.p, scopes: sc });
    }
    pos = best.m.index + best.m[0].length;
  }
  return { toks, state: stack };
}

function tokenizeText(text) {
  let st = null; const all = [];
  for (const line of text.split(/\r?\n/)) { const r = tokenize(line, st); st = r.state; all.push(r.toks); }
  return all;
}

let nAssert = 0;
function expect(line, tokenText, scopePart) {
  nAssert++;
  const { toks } = tokenize(line);
  const hit = toks.find((t) => t.text === tokenText && t.scopes.some((s) => s.includes(scopePart)));
  if (!hit) {
    const seen = toks.filter((t) => t.text === tokenText).map((t) => t.scopes.slice(1).join(" ") || "(none)");
    fail(`'${tokenText}' in \`${line}\` expected scope ~ ${scopePart}; got ${seen.length ? seen.join(" | ") : "token not found"}`);
  }
}
function expectNot(line, tokenText, scopePart) {
  nAssert++;
  const { toks } = tokenize(line);
  if (toks.some((t) => t.text === tokenText && t.scopes.some((s) => s.includes(scopePart))))
    fail(`'${tokenText}' in \`${line}\` must NOT have scope ~ ${scopePart}`);
}

expect("switch kind {", "switch", "keyword.control");
for (const k of ["case", "default", "do", "if", "else", "while", "for", "return", "break", "continue"])
  expect(`${k} x`, k, "keyword.control");
expect("let x = 1;", "let", "storage.modifier");
expect("const MAX_BOUNCE = 8;", "const", "storage.modifier");
expect("fn f(inout a: float3) {", "inout", "storage.modifier");
expect("import gilib;", "import", "keyword.control.import");
expect("module m;", "module", "keyword.control.import");
expect("enum Kind { A, B }", "enum", "storage.type");
expect("struct Pass {", "struct", "storage.type");
expect("struct Pass {", "Pass", "entity.name.type");
expect("resource scene: accel;", "resource", "storage.type");
expect("x = true;", "true", "constant.language");
expect("fn schlick(cosine: float, f0: float) -> float {", "schlick", "entity.name.function");
expect("fn schlick(cosine: float, f0: float) -> float {", "cosine", "variable.parameter");
expect("fn schlick(cosine: float, f0: float) -> float {", "float", "support.type");
expect("void visibility(@dispatch_id dtid: uint3) {", "visibility", "entity.name.function");
expect("void visibility(@dispatch_id dtid: uint3) {", "dtid", "variable.parameter");
expect("void visibility(@dispatch_id dtid: uint3) {", "uint3", "support.type");
expect("fn k(@dispatch_id d: uint3) {", "d", "variable.parameter");
expect("resource pass: push<PassParams>;", "push", "support.type.resource");
expect("resource pass: push<PassParams>;", "PassParams", "entity.name.type");
expect("resource density: rwtexture3d<float, r32_float>;", "rwtexture3d", "support.type.resource");
expect("resource density: rwtexture3d<float, r32_float>;", "r32_float", "storage-format");
expect("resource irradiance: texture3d<float4, rgba16_float>;", "texture3d", "support.type.resource");
expect("resource mask: rwtexture2d<float, r8_unorm>;", "r8_unorm", "storage-format");
expect("resource history_count: texture2d<uint, r16_uint>;", "r16_uint", "storage-format");
expect("resource camera: constant<CameraParams>;", "constant", "support.type.resource");
expect("resource samp: sampler;", "sampler", "support.type.resource");
expect("resource scene: accel;", "accel", "support.type.resource");
expect("resource v: buffer<uint>;", "uint", "support.type");
expect("let q: ray_query;", "ray_query", "support.type.rt");
expect("let h: hit = q.committed_hit();", "hit", "support.type.rt");
expect("let m: float4x4;", "float4x4", "support.type");
expect("let w: vec<vec<int>>;", "vec", "support.type");
expect("const B3 = float[5](0.0625, 0.25, 0.375, 0.25, 0.0625);", "float", "support.type.builtin");
expect("const B3 = float[5](0.0625, 0.25, 0.375, 0.25, 0.0625);", "5", "constant.numeric");
expect("let taps: float4[5];", "float4", "support.type.builtin");
expect("let pv: PathVertex[4];", "PathVertex", "entity.name.type");
expectNot("let c = taps[4];", "4", "support.type");
expect("let c = taps[4];", "4", "constant.numeric");
expect("@wavefront(queue: \"hits\", sort: \"material\")", "wavefront", "storage.modifier.annotation");
expect("@wavefront(queue: \"hits\", sort: \"material\")", "@", "punctuation.definition.annotation");
expect("@wavefront(queue: \"hits\", sort: \"material\")", "hits", "string.quoted.double");
expect("@kernel", "kernel", "meta.annotation");
expect("@numthreads(64, 1, 1)", "64", "constant.numeric");
expect("@sort_key let mat = ids[h.primitive];", "sort_key", "storage.modifier.annotation");
expect("@uniform let n = lights.len();", "uniform", "storage.modifier.annotation");
expect("let r = ray_make(o, 0.0, d, 1e30);", "ray_make", "support.function.builtin");
expect("let q = ray_query();", "ray_query", "support.function.builtin.rt");
expect("atomic_min(buf[i], v);", "atomic_min", "support.function.builtin");
expect("atomic_add(buf[i], 1u);", "atomic_add", "support.function.builtin");
expect("let l = wave_lane();", "wave_lane", "support.function.builtin.wave");
expect("let s = wave_active_sum(x);", "wave_active_sum", "support.function.builtin.wave");
expect("let a = sqrt(saturate(x));", "saturate", "support.function.builtin");
expect("let c = albedo.sample(samp, uv);", "sample", "support.function.method");
expect("let t = albedo.load(int2(x, y));", "load", "support.function.method");
expect("let n = lights.len();", "len", "support.function.method");
expect("let s2 = albedo.size();", "size", "support.function.method");
expect("q.trace(scene, flags: 0u, mask: 0xFFu, r);", "trace", "support.function.method");
expect("while q.proceed() {", "proceed", "support.function.method");
expect("if q.committed() {", "committed", "support.function.method");
expect("let t = q.committed_hit().t;", "t", "support.variable.property");
expect("let t = q.committed_hit().t;", "committed_hit", "support.function.method");
expect("let x = foo(1);", "foo", "entity.name.function.call");
expectNot("let length = 3;", "length", "support.function");
expect("let a = 42;", "42", "constant.numeric");
expect("let a = 0xFF;", "0xFF", "constant.numeric.hex");
expect("let a = 42u;", "42u", "constant.numeric");
expect("let a = 1.0;", "1.0", "constant.numeric.float");
expect("let a = .5;", ".5", "constant.numeric.float");
expect("let a = 1e-3;", "1e-3", "constant.numeric.float");
expect("let a = 1.0f;", "1.0f", "constant.numeric.float");
expect("q.trace(scene, flags: 0u, mask: 0xFFu, r);", "0xFFu", "constant.numeric.hex");
expect("x = 1; // trailing", "// trailing", "comment.line.double-slash");
expect("/* block */ x", " block ", "comment.block");
for (const [op, sc] of [["+=", "assignment.compound"], ["-=", "assignment.compound"], ["<<=", "assignment.compound"],
  [">>=", "assignment.compound"], ["&=", "assignment.compound"], ["|=", "assignment.compound"],
  ["^=", "assignment.compound"], ["%=", "assignment.compound"], ["*=", "assignment.compound"], ["/=", "assignment.compound"],
  ["++", "increment-decrement"], ["--", "increment-decrement"], ["&&", "logical"], ["||", "logical"],
  ["==", "comparison"], ["<<", "bitwise"], ["->", "arrow"]])
  expect(`a ${op} b`, op, "keyword.operator." + sc);
expect("for (let i = 0; i < n; i++) {", "++", "increment-decrement");
expect("let v = c ? a : b;", "?", "keyword.operator.ternary");

{
  const t = tokenizeText("/* a\n   float */\nlet x = 1;");
  nAssert++;
  if (!t[1].some((k) => k.text.includes("float") && k.scopes.includes("comment.block.yiri"))) fail("block comment did not span lines");
}
const files = [];
const ex = path.resolve(root, "..", "..", "examples");
if (fs.existsSync(ex)) for (const f of fs.readdirSync(ex)) if (f.endsWith(".yiri")) files.push(path.join(ex, f));
const tv = path.resolve(root, "..", "..", "tests", "regression", "cli");
for (const f of ["push_kernel.yiri", "host_switch_ok.yiri", "host_v11.yiri", "array_lower.yiri"]) {
  const p = path.join(tv, f); if (fs.existsSync(p)) files.push(p);
}
let nLines = 0, nUnscopedWords = 0;
const keywordish = new Set(["switch", "case", "default", "do", "push", "texture3d", "rwtexture3d", "atomic_min", "wave_lane"]);
for (const f of files) {
  const rows = tokenizeText(fs.readFileSync(f, "utf8"));
  rows.forEach((toks) => {
    nLines++;
    for (const t of toks) {
      if (keywordish.has(t.text) && t.scopes.length === 1) { nUnscopedWords++; fail(`${path.basename(f)}: '${t.text}' left unscoped`); }
    }
  });
}
console.log(`tokenized ${files.length} files / ${nLines} lines`);
console.log(`assertions: ${nAssert}`);
if (failures) { console.log(`\n${failures} FAILURE(S)`); process.exit(1); }
console.log("OK: grammar self-check passed");
