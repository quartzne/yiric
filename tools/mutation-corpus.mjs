#!/usr/bin/env node
import { spawnSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const yiric = process.env.YIRIC;
if (!yiric) {
  process.stderr.write("mutation-corpus: YIRIC is not set\n");
  process.exit(2);
}

const listed = [];
function collect(rel) {
  for (const entry of fs.readdirSync(path.join(ROOT, rel), { withFileTypes: true })) {
    const child = `${rel}/${entry.name}`;
    if (entry.isDirectory()) collect(child);
    else if (entry.isFile() && entry.name.endsWith(".yiri")) listed.push(child);
  }
}
for (const rel of ["examples", "bench/kernels", "selfhost/probes"]) collect(rel);
listed.sort();

if (listed.length === 0) {
  process.stderr.write("mutation-corpus: no corpus kernels\n");
  process.exit(1);
}

const mutations = [
  (s) => s.replace(/\bfn\b/, "fnn"),
  (s) => s.replace(/\bresource\b/, "resorce"),
  (s) => s.replace(/@numthreads/, "@numthreadz"),
];

const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "yiri-mut-"));
let failed = 0;
let ran = 0;

for (const rel of listed) {
  const src = fs.readFileSync(path.join(ROOT, rel), "utf8");
  for (let i = 0; i < mutations.length; i++) {
    const mutated = mutations[i](src);
    if (mutated === src) continue;
    ran++;
    const inPath = path.join(tmp, `m${ran}.yiri`);
    const outPrefix = path.join(tmp, `o${ran}`);
    fs.writeFileSync(inPath, mutated);
    const r = spawnSync(yiric, [inPath, "-o", outPrefix], {
      encoding: "utf8",
    });
    const stem = path.basename(outPrefix);
    const wrote = fs.readdirSync(tmp).some((f) => f.startsWith(stem + "."));
    const rejected = !r.error && !r.signal && r.status === 1 && !wrote;
    if (!rejected) {
      failed++;
      const why = r.error ? `spawn error: ${r.error.message}` : r.signal ? `signal ${r.signal}` : `exit ${r.status}`;
      process.stderr.write(
        `mutation-corpus: ${rel} mutation ${i} was not rejected (${why})\n`,
      );
    }
  }
}

fs.rmSync(tmp, { recursive: true, force: true });

if (ran === 0) {
  process.stderr.write("mutation-corpus: no mutations applied\n");
  process.exit(1);
}
if (failed) {
  process.stderr.write(`mutation-corpus: ${failed}/${ran} mutations accepted\n`);
  process.exit(1);
}
process.stdout.write(`mutation-corpus: ${ran} mutations rejected\n`);
