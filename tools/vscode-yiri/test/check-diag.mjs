import fs from "node:fs";
import path from "node:path";
import { createRequire } from "node:module";
import { execFileSync } from "node:child_process";
import { fileURLToPath } from "node:url";

const here = path.dirname(fileURLToPath(import.meta.url));
const ext = path.resolve(here, "..");
const repo = path.resolve(ext, "..", "..");
const require = createRequire(import.meta.url);
const diag = require(path.join(ext, "diag.js"));

let failures = 0;
let checks = 0;
function eq(got, want, what) {
  checks++;
  const g = JSON.stringify(got);
  const w = JSON.stringify(want);
  if (g !== w) {
    failures++;
    console.log(`FAIL ${what}\n  got  ${g}\n  want ${w}`);
  }
}

{
  const text = [
    "a/lib.yiri:9:31: error: undefined name `x`",
    '{"file":"a/lib.yiri","line":9,"col":31,"severity":"error","message":"undefined name `x`","import_chain":["k.yiri","a/lib.yiri"]}',
    "k.yiri:6:8: error: cannot find module `m`: no m.yiri in the directories searched",
    "  searched . (the importing file's directory)",
    '{"file":"k.yiri","line":6,"col":8,"end_line":6,"end_col":9,"severity":"error","message":"cannot find module `m`","notes":["searched . (the importing file\'s directory)"],"future_field":1}',
    '{"file":"k.yiri","line":0,"col":1,"severity":"error","message":"line 0 is not a position"}',
    '{"file":"k.yiri","line":1,"col":1,"severity":"note","message":"unknown severity"}',
    "{ not json",
    "k.yiri: imported `m` declares resource `r`; an imported file may only hold fn, struct and const",
    "yiric: 2 error(s), 0 warning(s)",
    "",
  ].join("\r\n");
  const r = diag.parseDiagOutput(text);
  eq(r.diags.length, 2, "two valid JSON diagnostics");
  eq(r.diags[0], { file: "a/lib.yiri", line: 9, col: 31, severity: "error", message: "undefined name `x`", import_chain: ["k.yiri", "a/lib.yiri"] }, "first diagnostic, CRLF stripped");
  eq([r.diags[1].end_line, r.diags[1].end_col, r.diags[1].notes], [6, 9, ["searched . (the importing file's directory)"]], "span and notes kept, unknown field ignored");
  eq(r.bad, 3, "line 0, unknown severity and broken JSON are rejected");
  eq(r.orphans, ["k.yiri: imported `m` declares resource `r`; an imported file may only hold fn, struct and const"], "only the position-less message is an orphan");
}
{
  const line = "    out_buf[d.x] = /* 값 */ missing_dj;";
  eq(diag.byteColToIndex(line, 30, false), 27, "byte col 30 -> UTF-16 index 27");
  eq(diag.byteColToIndex(line, 1, false), 0, "col 1 -> 0");
  eq(diag.byteColToIndex(line, 500, false), line.length, "past the end clamps");
  eq(diag.diagRange({ line: 8, col: 30 }, () => line), { start: { line: 7, character: 27 }, end: { line: 7, character: 37 } }, "no end_*: the identifier at line:col");
  const nb = "    out_buf[d.x]\u00a0= 1u;";
  eq(diag.byteColToIndex(nb, 17, false), 16, "first byte of U+00A0");
  eq(diag.byteColToIndex(nb, 18, false), 16, "second byte rounds down to the character");
  eq(diag.byteColToIndex(nb, 19, true), 17, "end after U+00A0");
  eq(diag.diagRange({ line: 9, col: 18, end_line: 9, end_col: 19 }, () => nb), { start: { line: 8, character: 16 }, end: { line: 8, character: 17 } }, "span inside a multi-byte character covers it");
  eq(diag.byteColToIndex("\u{1F600}x", 5, false), 2, "after an astral character");
  eq(diag.tokenSpan("a + bc", 2), [2, 3], "punctuation is one character");
  eq(diag.tokenSpan("a + bc", 5), [4, 6], "inside a word extends both ways");
  eq(diag.tokenSpan("", 0), [0, 0], "empty line");
}
{
  const src = "// import commented;\n/* import blocked;\n   import still_blocked; */ import after_block;\n  import gilib;\nlet import_x = 1;\n";
  eq(diag.findImports(src).map((x) => [x.name, x.line, x.start, x.end]), [["after_block", 2, 35, 46], ["gilib", 3, 9, 14]], "comments are not imports");
  const strSrc = 'let s = "/* import in_string; */"; import a; import b;\nprint("import quoted;");\n';
  eq(diag.findImports(strSrc).map((x) => [x.name, x.line, x.start, x.end]), [["a", 0, 42, 43], ["b", 0, 52, 53]], "strings are not imports");
  eq(diag.moduleOf("C:/x/lib/camlib.yiri"), "camlib", "module name from the file name");
  eq(diag.expandLibPath("${workspaceFolder}/lib", { workspaceFolder: null }), null, "no workspace -> entry skipped");
  eq(diag.expandLibPath("${env:YL}/x", { env: { YL: "/opt" } }), "/opt/x", "env expansion");
  const lib = diag.buildYiriLib(["${fileDirname}", "rel", "${workspaceFolder}/lib"], { fileDirname: path.resolve("/w/k"), workspaceFolder: path.resolve("/w") }, path.resolve("/w"), ["/e1", "/e1"].join(path.delimiter), path.delimiter);
  eq(lib.split(path.delimiter), [path.resolve("/w/k"), path.resolve("/w/rel"), path.resolve("/w/lib"), "/e1"], "YIRI_LIB order, relative entries, env appended once");
}

let yiric = null;
const ai = process.argv.indexOf("--yiric");
if (ai > 0 && process.argv[ai + 1]) {
  yiric = process.argv[ai + 1];
  if (yiric.includes("/") || yiric.includes("\\")) yiric = path.resolve(yiric);
}
if (!yiric) {
  for (const c of ["yiric.exe", "yiric"]) {
    const p = path.join(repo, "build", c);
    if (fs.existsSync(p)) {
      yiric = p;
      break;
    }
  }
}
function run(file) {
  try {
    execFileSync(yiric, ["--check", "--diag-json", file], { cwd: path.dirname(file), stdio: ["ignore", "pipe", "pipe"], env: { ...process.env, YIRI_LIB: "" } });
    return { code: 0, stderr: "" };
  } catch (e) {
    return { code: e.status, stderr: e.stderr ? e.stderr.toString("utf8") : "" };
  }
}
if (!yiric) {
  console.log("live: skipped (no --yiric and no build/yiric)");
} else {
  const nested = path.join(repo, "tests", "regression", "diagnostics", "import_nested_lib_error.yiri");
  const r = run(nested);
  if (r.code === 2 && /unknown flag --diag-json/.test(r.stderr)) {
    failures++;
    console.log(`FAIL ${yiric} does not know --diag-json`);
  } else {
    const p = diag.parseDiagOutput(r.stderr);
    eq(r.code, 1, "nested fixture exits 1");
    eq(p.diags.map((d) => [path.basename(d.file), d.line, d.col, d.import_chain.length]), [["nestleaflib.yiri", 2, 21, 3], ["nestmidlib.yiri", 5, 16, 2]], "nested: each library error in its own file with its chain");
    eq(p.diags.map((d) => path.resolve(path.dirname(nested), d.import_chain[0])), [nested, nested], "chains start at the checked file");
    eq([p.bad, p.orphans], [0, []], "nothing unreadable, nothing without a position");
    const bytes = path.join(repo, "tests", "regression", "cli", "diag_json_bytes.yiri");
    const b = diag.parseDiagOutput(run(bytes).stderr);
    const lines = fs.readFileSync(bytes, "utf8").split(/\r?\n/);
    eq(b.diags.map((d) => diag.diagRange(d, (n) => lines[n] || "")), [{ start: { line: 7, character: 27 }, end: { line: 7, character: 37 } }], "byte column after Hangul -> the identifier's UTF-16 range");
    const nbsp = path.join(repo, "tests", "regression", "cli", "diag_json_nbsp.yiri");
    const n = diag.parseDiagOutput(run(nbsp).stderr);
    eq(n.diags.map((d) => [d.col, d.end_col, d.message]), [[17, 19, "unexpected invisible character U+00A0; delete it or write a space"]], "one diagnostic for a character of two bytes");
    const cp949 = path.join(repo, "tests", "regression", "cli", "names_not_utf8.yiri");
    const w = diag.parseDiagOutput(run(cp949).stderr);
    eq(w.diags.map((d) => d.message), ["`\ufffd\ufffd`", "`max\ufffd\ufffd`"].map((t) => `unexpected characters ${t}: the file is not UTF-8 here; save it as UTF-8`), "non-UTF-8 bytes arrive as U+FFFD");
    const rec = path.join(repo, "tests", "regression", "cli", "const_rec_import.yiri");
    const c = run(rec);
    const cp = diag.parseDiagOutput(c.stderr);
    eq([c.code, cp.bad, cp.orphans], [1, 0, []], "recursion through a const: exits 1, nothing without a position");
    eq(cp.diags.map((d) => [path.basename(d.file), d.line, d.col, d.severity, (d.import_chain || []).length]), [["crecleaflib.yiri", 3, 15, "error", 3], ["const_rec_import.yiri", 5, 13, "error", 0]], "recursion through a const: each error in the file of its const");
    const leaf = fs.readFileSync(path.join(path.dirname(rec), "crecleaflib.yiri"), "utf8").split(/\r?\n/);
    eq(cp.diags[0] && diag.diagRange(cp.diags[0], (i) => leaf[i] || ""), { start: { line: 2, character: 14 }, end: { line: 2, character: 21 } }, "recursion through a const: the called function's name is marked");
    console.log(`live: ${yiric}`);
  }
}

console.log(`checks: ${checks}`);
if (failures) {
  console.log(`\n${failures} FAILURE(S)`);
  process.exit(1);
}
console.log("OK: diag-json reader self-check passed");
