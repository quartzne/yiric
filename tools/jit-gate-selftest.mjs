#!/usr/bin/env node

import { spawnSync } from "node:child_process";
import { existsSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const repo = process.cwd();
const tools = process.argv[2] ?? dirname(fileURLToPath(import.meta.url));
for (const script of ["jit-diff.mjs", "jit-diag.mjs"]) {
  if (!existsSync(join(tools, script))) {
    console.error(`jit-gate-selftest: ${join(tools, script)} not found`);
    process.exit(2);
  }
}

const missing = join(repo, "tmp", "jit-gate-selftest-no-such-binary");
const notRunnable = repo;
const node = process.execPath;

const scenarios = [
  {
    name: "jit-diag: a missing reference compiler is an infrastructure failure",
    script: "jit-diag.mjs", args: ["--conformance"], env: { YIRIC: missing, YIRI_JIT: node },
    status: 2, out: /reference compiler not found/,
  },
  {
    name: "jit-diag: a missing VM runner is an infrastructure failure",
    script: "jit-diag.mjs", args: ["--conformance"], env: { YIRIC: node, YIRI_JIT: missing },
    status: 2, out: /VM runner not found/,
  },
  {
    name: "jit-diag: a reference that exists but cannot run is an infrastructure failure",
    script: "jit-diag.mjs", args: ["--regression"], env: { YIRIC: notRunnable, YIRI_JIT: node },
    status: 2, out: /did not run/,
  },
  {
    name: "jit-diff: a missing bootstrap seed is an infrastructure failure",
    script: "jit-diff.mjs", args: [], env: { YIRIC: node, YIRI_JIT: node, YIRIC_SEED: missing },
    status: 2, out: /not found/,
  },
  {
    name: "jit-diff: a reference that exits non-zero on a corpus entry fails the entry, VM agreeing or not",
    script: "jit-diff.mjs", args: [], env: { YIRIC: node, YIRI_JIT: node, YIRIC_SEED: node },
    status: 1, out: /golden says 0/,
  },
  {
    name: "jit-diff: a reference and a VM that cannot run are not two equal failures",
    script: "jit-diff.mjs", args: [], env: { YIRIC: notRunnable, YIRI_JIT: notRunnable, YIRIC_SEED: node },
    status: 1, out: /did not run/,
  },
];

let failed = 0;
for (const s of scenarios) {
  const r = spawnSync(node, [join(tools, s.script), ...s.args], {
    cwd: repo, env: { ...process.env, ...s.env }, encoding: "utf8", timeout: 300_000, maxBuffer: 64 * 1024 * 1024,
  });
  const text = `${r.stdout ?? ""}${r.stderr ?? ""}`;
  const why = [];
  if (r.status !== s.status) why.push(`exit ${r.status ?? r.signal ?? r.error?.code}, want ${s.status}`);
  if (!s.out.test(text)) why.push(`output lacks ${s.out}`);
  console.log(`${why.length ? "FAIL" : "ok  "} ${s.name}${why.length ? ` -- ${why.join("; ")}` : ""}`);
  if (why.length) failed++;
}
console.log(`\njitGateSelftest: ${scenarios.length - failed}/${scenarios.length} scenarios behave`);
process.exit(failed ? 1 : 0);
