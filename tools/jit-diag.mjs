#!/usr/bin/env node

import { execFileSync } from "node:child_process";
import { existsSync, readFileSync } from "node:fs";
import { join } from "node:path";

const repo = process.cwd();
const group = process.argv[2] === "--regression" ? "regression" : "conformance";
const exe = (name) => join(repo, "build", process.platform === "win32" ? `${name}.exe` : name);
const yiric = process.env.YIRIC || exe("yiric");
const jit = process.env.YIRI_JIT || exe("yiri_jit");
const compiler = join(repo, "selfhost", "compiler", "main.yiri");
const base = join(repo, "tests", group, "diagnostics");
const index = JSON.parse(readFileSync(join(base, "index.json"), "utf8"));

for (const [what, exe] of [["reference compiler", yiric], ["VM runner", jit]]) {
  if (/[\\/]/.test(exe) && !existsSync(exe)) {
    console.error(`jit-diag: ${what} not found: ${exe}`);
    console.error("(build the bootstrap first, or set YIRIC / YIRI_JIT)");
    process.exit(2);
  }
}

function runWith(exe, args) {
  try {
    const out = execFileSync(exe, args, { cwd: repo, encoding: "utf8", stdio: ["ignore", "pipe", "pipe"],
                                          timeout: 300_000, maxBuffer: 256 * 1024 * 1024 });
    return { code: 0, stdout: out, stderr: "", infra: null };
  } catch (e) {
    const infra = e.status == null ? (e.code ?? e.signal ?? "no exit status") : null;
    return { code: e.status ?? null, stdout: e.stdout ?? "", stderr: e.stderr ?? "", infra };
  }
}

const help = runWith(yiric, ["--help"]);
if (help.infra) {
  console.error(`jit-diag: reference compiler did not run (${help.infra}): ${yiric}`);
  process.exit(2);
}
const spvasm = (help.stdout + help.stderr).includes("--emit-spvasm");
const flags = ["--target", "spirv", ...(spvasm ? ["--emit-spvasm"] : [])];

let pass = 0, fail = 0;
const failures = [];
for (const t of index) {
  const src = join(base, `${t.name}.yiri`);
  const refPrefix = join(repo, "tmp", "jitdiag-ref", t.name);
  const vmPrefix = join(repo, "tmp", "jitdiag-vm", t.name);
  const ref = runWith(yiric, [src, ...flags, "-o", refPrefix]);
  const vm = runWith(jit, [compiler, src, ...flags, "-o", vmPrefix]);

  if (ref.infra || vm.infra) {
    fail++;
    failures.push(`${t.name}: infrastructure failure -- ${ref.infra ? `reference did not run (${ref.infra})` : `VM did not run (${vm.infra})`}`);
    continue;
  }
  let bad = false;
  if (vm.code !== t.code) {
    bad = true;
    failures.push(`${t.name}: exit ref=${t.code} vm=${vm.code}${vm.stderr ? ` (${vm.stderr.trim().split("\n").pop()})` : ""}`);
  } else {
    for (const sub of t.contains ?? []) {
      if (!vm.stderr.includes(sub)) {
        bad = true;
        failures.push(`${t.name}: stderr missing "${sub}"`);
        break;
      }
    }
  }
  if (!bad && vm.code === 0 && ref.code === 0 && vm.stdout !== ref.stdout) {
    bad = true;
    failures.push(`${t.name}: stdout${spvasm ? " (--emit-spvasm)" : ""} differs ref=${ref.stdout.length} vm=${vm.stdout.length}`);
  }
  if (ref.code !== t.code) {
    bad = true;
    failures.push(`${t.name}: REFERENCE exit ${ref.code} != golden ${t.code}`);
  }
  if (bad) fail++; else pass++;
}
console.log(`jitDiag[${group}]: ${pass} pass, ${fail} fail` + (spvasm ? "" : " (reference has no --emit-spvasm)"));
for (const f of failures) console.log("  - " + f);
process.exit(fail ? 1 : 0);
