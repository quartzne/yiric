#!/usr/bin/env node

import { execFileSync } from "node:child_process";
import { mkdirSync, readFileSync, readdirSync, rmSync, existsSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";

const repo = process.cwd();
const exe = (name) => join(repo, "build", process.platform === "win32" ? `${name}.exe` : name);
const yiric = process.env.YIRIC || exe("yiric");
const jit = process.env.YIRI_JIT || exe("yiri_jit");
const compiler = join(repo, "selfhost", "compiler", "main.yiri");

if (!existsSync(yiric)) {
  console.error(`jit-diff: reference compiler not found: ${yiric}`);
  console.error("(build the bootstrap first, or set YIRIC)");
  process.exit(2);
}
if (!existsSync(jit)) {
  console.error(`jit-diff: VM runner not found: ${jit}`);
  process.exit(2);
}
const seed = process.env.YIRIC_SEED || join(dirname(yiric), process.platform === "win32" ? "yiric_seed.exe" : "yiric_seed");
if (!existsSync(seed)) {
  console.error(`jit-diff: bootstrap seed not found: ${seed}`);
  console.error("(build the bootstrap first, or set YIRIC_SEED)");
  process.exit(2);
}

const index = JSON.parse(readFileSync(join(repo, "tests", "conformance", "index.json"), "utf8"));

function run(exe, args) {
  const out = { code: 0, stdout: "", stderr: "", infra: null };
  try {
    const opts = { cwd: repo, encoding: "utf8", stdio: ["ignore", "pipe", "pipe"], maxBuffer: 256 * 1024 * 1024 };
    out.stdout = execFileSync(exe, args, { ...opts, timeout: 300_000, killSignal: "SIGKILL" });
  } catch (e) {
    out.stdout = e.stdout ?? "";
    out.stderr = e.stderr ?? "";
    if (e.status == null) {
      out.code = null;
      out.infra = e.code ?? e.signal ?? "no exit status";
    } else {
      out.code = e.status;
    }
  }
  return out;
}

const help = run(yiric, ["--help"]);
const spvasm = (help.stdout + help.stderr).includes("--emit-spvasm");

function compile(exe, argsForCompiler, src, prefix) {
  const args = [...argsForCompiler, src, "--target", "spirv", "-o", prefix,
                "--emit-xml", `${prefix}.xml`];
  if (spvasm) args.push("--emit-spvasm");
  return run(exe, args);
}

let failed = 0;
let mismatch = 0;
let total = 0;
const failures = [];

for (const t of index) {
  const src = join(repo, t.source);
  const stem = t.stem;
  total++;
  const outRef = join(repo, "tmp", "jitdiff-ref", t.group, stem);
  const outJit = join(repo, "tmp", "jitdiff-jit", t.group, stem);
  rmSync(outRef, { recursive: true, force: true });
  rmSync(outJit, { recursive: true, force: true });
  mkdirSync(outRef, { recursive: true });
  mkdirSync(outJit, { recursive: true });

  const refPrefix = join(outRef, stem);
  const jitPrefix = join(outJit, stem);

  const ref = compile(yiric, [], src, refPrefix);
  const jv = compile(jit, [compiler], src, jitPrefix);

  const want = t.code ?? 0;
  if (ref.infra || jv.infra || ref.code !== want) {
    failed++;
    failures.push(ref.infra || jv.infra
      ? `${stem}: ${ref.infra ? `reference did not run (${ref.infra})` : `VM did not run (${jv.infra})`}`
      : `${stem}: reference exited ${ref.code}, golden says ${want}${jv.code === want ? " (VM succeeded)" : ""}`);
    process.stdout.write(`FAIL ${t.group}/${stem}\n`);
    continue;
  }
  let bad = false;
  if (ref.code !== jv.code) {
    bad = true;
    failures.push(`${stem}: exit ref=${ref.code} vm=${jv.code}${jv.stderr ? ` (${jv.stderr.trim().split("\n").pop()})` : ""}`);
  }
  if (ref.stdout !== jv.stdout) {
    bad = true;
    failures.push(`${stem}: stdout${spvasm ? " (--emit-spvasm)" : ""} differs ref=${ref.stdout.length} vm=${jv.stdout.length}`);
  }
  const refFiles = readdirSync(outRef).sort();
  const jitFiles = readdirSync(outJit).sort();
  for (const name of new Set([...refFiles, ...jitFiles])) {
    const rp = join(outRef, name);
    const jp = join(outJit, name);
    const refExists = refFiles.includes(name);
    const jitExists = jitFiles.includes(name);
    if (refExists !== jitExists) {
      bad = true;
      failures.push(`${name}: reference ${refExists ? "produced" : "missing"} but VM ${jitExists ? "produced" : "missing"}`);
      continue;
    }
    const a = readFileSync(rp);
    const b = readFileSync(jp);
    if (a.length !== b.length || !a.equals(b)) {
      bad = true;
      failures.push(`${name}: bytes differ ref=${a.length} jit=${b.length}`);
    }
  }
  if (refFiles.length === 0 && ref.code === 0) {
    bad = true;
    failures.push(`${stem}: reference succeeded but wrote nothing`);
  }
  if (bad) mismatch++;
  const mark = bad ? "DIFF" : "ok  ";
  process.stdout.write(`${mark} ${t.group}/${stem} (${refFiles.length} files${spvasm ? ", spvasm" : ""})\n`);
}

const probeDir = join(repo, "cpp", "vm", "probes");
const probeTmp = join(repo, "tmp", "jitdiff-probes");
mkdirSync(probeTmp, { recursive: true });
const lf = (s) => s.replace(/\r\n/g, "\n");

let probes = 0;
let probesFailed = 0;
const probeFailures = [];

function report(name, why) {
  probes++;
  if (why.length) {
    probesFailed++;
    for (const w of why) probeFailures.push(`${name}: ${w}`);
  }
  process.stdout.write(`${why.length ? "FAIL" : "ok  "} probe/${name}\n`);
}

function firstDiff(got, want) {
  const a = lf(got).split("\n");
  const b = lf(want).split("\n");
  for (let i = 0; i < Math.max(a.length, b.length); i++)
    if (a[i] !== b[i]) return `stdout line ${i + 1}: got ${JSON.stringify(a[i] ?? null)}, want ${JSON.stringify(b[i] ?? null)}`;
  return "stdout differs";
}

function probe(name, exe, args, want) {
  const r = run(exe, args);
  const why = [];
  if (r.infra) {
    why.push(`did not run (${r.infra})`);
  } else {
    const code = want.code ?? 0;
    if (r.code !== code) why.push(`exit ${r.code}, want ${code}${r.stderr ? ` (${r.stderr.trim().split("\n").pop()})` : ""}`);
    if (want.stdout !== undefined && lf(r.stdout) !== lf(want.stdout)) why.push(firstDiff(r.stdout, want.stdout));
    for (const sub of want.stderr ?? [])
      if (!r.stderr.includes(sub)) why.push(`stderr lacks ${JSON.stringify(sub)}: ${JSON.stringify(r.stderr.trim().slice(0, 200))}`);
  }
  report(name, why);
  return r;
}

const writeProbeSrc = (file, text) => {
  const p = join(probeTmp, file);
  mkdirSync(dirname(p), { recursive: true });
  writeFileSync(p, text);
  return p;
};
const vmProbe = (name, prog, args, want) => probe(name, jit, [join(probeDir, prog), ...args], want);

for (const wantLine of lf(readFileSync(join(probeDir, "vm_semantics.expected"), "utf8")).split("\n").filter(Boolean)) {
  const name = wantLine.split(" ")[0];
  vmProbe(`vm_semantics/${name}`, "vm_semantics.yiri", [name], { stdout: `${wantLine}\n` });
}

vmProbe("args_after_input", "args_echo.yiri", ["--version", "-h", "--help", "-V", "x"], { stdout: "--version\n-h\n--help\n-V\nx\n" });

vmProbe("recursion_ok", "deep_recursion.yiri", ["100"], { stdout: "100\n" });
vmProbe("recursion_guard", "deep_recursion.yiri", ["50000"], { code: 70, stderr: ["recursion too deep"] });

const lit = (expr) => `module lit;\n\nfn main() -> int {\n    let x = ${expr};\n    return 0;\n}\n`;
for (const [name, expr, want] of [
  ["lex_float_range", "1e999", { code: 1, stderr: ["float literal out of range"] }],
  ["lex_int_range", "99999999999999999999", { code: 1, stderr: ["integer literal out of range"] }],
  ["lex_uint_range", "99999999999999999999u", { code: 1, stderr: ["integer literal out of range"] }],
  ["lex_hex_range", "0xFFFFFFFFFFFFFFFFF", { code: 1, stderr: ["hex literal out of range"] }],
  ["lex_max_ok", "18446744073709551615u", {}],
])
  probe(name, jit, [writeProbeSrc(`${name}.yiri`, lit(expr))], want);

probe("names_of_builtins", jit,
      [writeProbeSrc("names_of_builtins.yiri",
                     "module m;\n\nstruct run_all {\n    vec_grow: int,\n}\n\nfn val_take(s: string) -> int {\n    return s.len();\n}\n\n" +
                       "fn vec_grow(v: int, n: int, x: int) -> int {\n    return v * 100 + n * 10 + x;\n}\n\n" +
                       "fn main() -> int {\n    let kept: string = \"kept\";\n    let k: int = val_take(kept);\n    let ra: run_all = run_all(vec_grow(3, 2, 1));\n" +
                       "    print(int_to_str(k) + kept + \" \" + int_to_str(ra.vec_grow) + \"\\n\");\n    return 0;\n}\n")],
      { stdout: "4kept 321\n" });

const impMain = writeProbeSrc("seed-import/main.yiri",
                              "module seed_import;\n\nimport helper;\n\nfn main() -> int {\n    return helper_value();\n}\n");
writeProbeSrc("seed-import/helper.yiri", "module helper;\n\nfn helper_value() -> int {\n    return 1 +;\n}\n");
probe("seed_import_diag", seed, [impMain, "--target", "cpp", "-o", join(probeTmp, "seed-import", "out.cpp")],
      { code: 1, stderr: ["helper.yiri:4:15: error"] });
const utSrc = writeProbeSrc("seed-type/ut.yiri", "module ut;\n\nfn main() -> int {\n    let x: flaot = 2.5;\n    return 0;\n}\n");
const utOut = join(probeTmp, "seed-type", "ut.cpp");
const utRun = probe("seed_unknown_type", seed, [utSrc, "--target", "cpp", "-o", utOut], {});
if (!utRun.code && !utRun.infra) {
  const cpp = readFileSync(utOut, "utf8");
  report("seed_unknown_type_text", /\n\s*flaot x = 2\.5;/.test(cpp) ? [] : [`no \`flaot x = 2.5;\` in the output`]);
}
const shadowSrc = join(repo, "selfhost", "probes", "shadow.yiri");
const shadowSeedOut = join(probeTmp, "seed-shadow", "seed.cpp");
const shadowYiricOut = join(probeTmp, "seed-shadow", "yiric.cpp");
mkdirSync(dirname(shadowSeedOut), { recursive: true });
const shadowSeed = run(seed, [shadowSrc, "--target", "cpp", "-o", shadowSeedOut]);
const shadowYiric = run(yiric, [shadowSrc, "--target", "cpp", "-o", shadowYiricOut]);
report("seed_shadow_parity",
       shadowSeed.code !== 0 || shadowYiric.code !== 0
         ? [`emit failed (seed ${shadowSeed.code ?? shadowSeed.infra}, yiric ${shadowYiric.code ?? shadowYiric.infra})`]
         : readFileSync(shadowSeedOut, "utf8") === readFileSync(shadowYiricOut, "utf8") ? [] : ["seed and yiric emit different C++"]);

console.log(`\njitDiff: ${total} corpus files, ${mismatch} mismatches, ${failed} infrastructure failures` +
            (spvasm ? "" : " (reference has no --emit-spvasm: compared .spv bytes only)"));
console.log(`jitDiff: ${probes} probes, ${probesFailed} failed`);
if (mismatch > 0 || failed > 0 || probesFailed > 0) {
  console.log("failures:");
  for (const f of failures) console.log("  - " + f);
  for (const f of probeFailures) console.log("  - " + f);
  process.exit(1);
}
