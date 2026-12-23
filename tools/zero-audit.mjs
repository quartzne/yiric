#!/usr/bin/env node
import { execFileSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";

const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");

const FORBIDDEN_NAMES = new Set([
  "Cargo.toml",
  "Cargo.lock",
  "rust-toolchain.toml",
  "rustfmt.toml",
  "clippy.toml",
]);

const TEXT_EXT = new Set([
  ".md",
  ".yml",
  ".yaml",
  ".cmake",
  ".txt",
  ".cpp",
  ".hpp",
  ".h",
  ".c",
  ".yiri",
  ".mjs",
  ".js",
  ".sh",
  ".ps1",
  ".json",
  ".toml",
  ".py",
  ".gd",
  ".hlsl",
  ".slang",
  ".in",
  ".patch",
  ".cfg",
]);

const PATTERNS = [
  { re: /\bcargo\s+(build|run|test|fmt|clippy|doc|install)\b/i, why: "cargo command" },
  { re: /\brustup\b/i, why: "rustup" },
  { re: /\brustc\b/i, why: "rustc" },
  { re: /\bcrates\//, why: "crates/ path" },
  { re: /\.rs\b/, why: ".rs reference" },
  { re: /\bRust\b/, why: "Rust implementation reference" },
];

function skipRel(rel) {
  const norm = rel.split(path.sep).join("/");
  if (norm.startsWith("tests/conformance/")) return true;
  if (norm === "tools/zero-audit.mjs") return true;
  return false;
}

const listed = execFileSync("git", ["ls-files", "-z"], { cwd: ROOT })
  .toString("utf8")
  .split("\0")
  .filter(Boolean);

const hits = [];
for (const rel of listed) {
  if (skipRel(rel)) continue;
  const name = path.basename(rel);
  if (rel === "crates" || rel.startsWith("crates/") || rel.startsWith("crates\\")) {
    hits.push(`${rel}: tracked crates/ path`);
  }
  if (name.endsWith(".rs")) {
    hits.push(`${rel}: tracked .rs file`);
    continue;
  }
  if (FORBIDDEN_NAMES.has(name)) {
    hits.push(`${rel}: forbidden ${name}`);
    continue;
  }
  const ext = path.extname(name);
  if (!TEXT_EXT.has(ext) && name !== "CMakeLists.txt") continue;
  const full = path.join(ROOT, rel);
  let text;
  try {
    text = fs.readFileSync(full, "utf8");
  } catch {
    continue;
  }
  const lines = text.split(/\r?\n/);
  for (let i = 0; i < lines.length; i++) {
    for (const p of PATTERNS) {
      if (p.re.test(lines[i])) {
        hits.push(`${rel}:${i + 1}: ${p.why}: ${lines[i].trim()}`);
      }
    }
  }
}

if (hits.length) {
  process.stderr.write(hits.join("\n") + "\n");
  process.stderr.write(`zero-audit: ${hits.length} hit(s)\n`);
  process.exit(1);
}
process.stdout.write("zero-audit: ok\n");
