"use strict";

const path = require("path");

const SUMMARY = /^yiric: \d+ error\(s\), \d+ warning\(s\)$/;
const TEXT_DIAG = /^.+:\d+:\d+: (error|warning): /;

function isPosInt(v) {
  return Number.isInteger(v) && v >= 1;
}

function isStrArray(v) {
  return Array.isArray(v) && v.every((s) => typeof s === "string");
}

function checkDiag(o) {
  if (!o || typeof o !== "object" || Array.isArray(o)) return null;
  if (typeof o.file !== "string" || o.file === "") return null;
  if (!isPosInt(o.line) || !isPosInt(o.col)) return null;
  if (o.severity !== "error" && o.severity !== "warning") return null;
  if (typeof o.message !== "string") return null;
  const d = { file: o.file, line: o.line, col: o.col, severity: o.severity, message: o.message };
  if (isPosInt(o.end_line) && isPosInt(o.end_col)) {
    d.end_line = o.end_line;
    d.end_col = o.end_col;
  }
  if (isStrArray(o.import_chain) && o.import_chain.length >= 2) d.import_chain = o.import_chain.slice();
  if (isStrArray(o.notes) && o.notes.length > 0) d.notes = o.notes.slice();
  return d;
}

function parseDiagOutput(text) {
  const diags = [];
  const orphans = [];
  let bad = 0;
  for (const raw of String(text).split(/\r?\n/)) {
    const line = raw.replace(/\r$/, "");
    if (line.trim() === "") continue;
    if (line.startsWith("{")) {
      let o = null;
      try {
        o = JSON.parse(line);
      } catch {
        o = null;
      }
      const d = checkDiag(o);
      if (d) diags.push(d);
      else bad++;
      continue;
    }
    if (line.startsWith("  ")) continue;
    if (SUMMARY.test(line) || TEXT_DIAG.test(line)) continue;
    orphans.push(line);
  }
  return { diags, orphans, bad };
}

function byteColToIndex(lineText, col, roundUp) {
  const target = Math.max(0, col - 1);
  let bytes = 0;
  let idx = 0;
  for (const ch of lineText) {
    if (bytes >= target) return idx;
    const cp = ch.codePointAt(0);
    const n = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    if (bytes + n > target) return roundUp ? idx + ch.length : idx;
    bytes += n;
    idx += ch.length;
  }
  return lineText.length;
}

const WORD = /[A-Za-z0-9_]/;

function tokenSpan(lineText, idx) {
  if (idx >= lineText.length) return [lineText.length, lineText.length];
  if (WORD.test(lineText[idx])) {
    let s = idx;
    let e = idx;
    while (s > 0 && WORD.test(lineText[s - 1])) s--;
    while (e < lineText.length && WORD.test(lineText[e])) e++;
    return [s, e];
  }
  const cp = lineText.codePointAt(idx);
  return [idx, idx + (cp > 0xffff ? 2 : 1)];
}

function diagRange(d, lineAt) {
  const sl = d.line - 1;
  const sText = lineAt(sl);
  const sc = byteColToIndex(sText, d.col, false);
  if (d.end_line !== undefined) {
    const el = d.end_line - 1;
    const ec = byteColToIndex(el === sl ? sText : lineAt(el), d.end_col, true);
    if (el > sl || (el === sl && ec > sc)) {
      return { start: { line: sl, character: sc }, end: { line: el, character: ec } };
    }
  }
  const [a, b] = tokenSpan(sText, sc);
  return { start: { line: sl, character: a }, end: { line: sl, character: b } };
}

function stripComments(line, state) {
  let out = "";
  let i = 0;
  while (i < line.length) {
    if (state.inBlock) {
      const e = line.indexOf("*/", i);
      if (e < 0) return out;
      out += " ".repeat(e + 2 - i);
      i = e + 2;
      state.inBlock = false;
      continue;
    }
    if (line.startsWith("//", i)) return out;
    if (line.startsWith("/*", i)) {
      state.inBlock = true;
      out += "  ";
      i += 2;
      continue;
    }
    if (line[i] === '"') {
      out += '"';
      i++;
      while (i < line.length) {
        const c = line[i];
        i++;
        if (c === "\\" && i < line.length) {
          out += "  ";
          i++;
          continue;
        }
        if (c === '"') {
          out += '"';
          break;
        }
        out += " ";
      }
      continue;
    }
    out += line[i];
    i++;
  }
  return out;
}

const IMPORT = /\bimport\s+([A-Za-z_][A-Za-z0-9_]*)\s*;/g;

function findImports(text) {
  const out = [];
  const state = { inBlock: false };
  const lines = String(text).split(/\r?\n/);
  for (let n = 0; n < lines.length; n++) {
    const code = stripComments(lines[n], state);
    IMPORT.lastIndex = 0;
    let m;
    while ((m = IMPORT.exec(code)) !== null) {
      const start = code.indexOf(m[1], m.index + 6);
      out.push({ name: m[1], line: n, start, end: start + m[1].length });
    }
  }
  return out;
}

function moduleOf(file) {
  return path.basename(file).replace(/\.yiri$/, "");
}

function expandLibPath(entry, vars) {
  let missing = false;
  const s = String(entry).replace(/\$\{([^}]+)\}/g, (_, k) => {
    let v;
    if (k.startsWith("env:")) v = (vars.env || {})[k.slice(4)];
    else v = vars[k];
    if (v === undefined || v === null || v === "") {
      missing = true;
      return "";
    }
    return v;
  });
  if (missing || s.trim() === "") return null;
  return s;
}

function buildYiriLib(entries, vars, base, envLib, delimiter) {
  const out = [];
  const seen = new Set();
  const add = (p) => {
    const key = process.platform === "win32" ? p.toLowerCase() : p;
    if (!seen.has(key)) {
      seen.add(key);
      out.push(p);
    }
  };
  for (const e of entries || []) {
    const x = expandLibPath(e, vars);
    if (x === null) continue;
    add(path.isAbsolute(x) ? path.normalize(x) : path.resolve(base, x));
  }
  for (const p of String(envLib || "").split(delimiter)) if (p.trim() !== "") add(p);
  return out.join(delimiter);
}

module.exports = {
  parseDiagOutput,
  checkDiag,
  byteColToIndex,
  tokenSpan,
  diagRange,
  findImports,
  moduleOf,
  expandLibPath,
  buildYiriLib,
};
