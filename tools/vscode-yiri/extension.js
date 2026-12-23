"use strict";

const vscode = require("vscode");
const cp = require("child_process");
const fs = require("fs");
const os = require("os");
const path = require("path");
const diag = require("./diag.js");

const TIMEOUT_MS = 30000;

let collection;
let output;
const store = new Map();
const owned = new Map();
const uris = new Map();
const importers = new Map();
const generation = new Map();
const running = new Map();
const warned = new Set();

const isWin = process.platform === "win32";
function keyOf(p) {
  const n = path.normalize(p);
  return isWin ? n.toLowerCase() : n;
}

function log(s) {
  if (output) output.appendLine(s);
}

function warnOnce(id, msg) {
  if (warned.has(id)) return;
  warned.add(id);
  log(msg);
  vscode.window.showWarningMessage(msg);
}

function isFile(p) {
  try {
    return fs.statSync(p).isFile();
  } catch {
    return false;
  }
}

function onPath(name) {
  const dirs = String(process.env.PATH || "").split(path.delimiter).filter((d) => d !== "");
  const names = isWin && path.extname(name) === "" ? [name + ".exe", name] : [name];
  for (const d of dirs) {
    for (const n of names) {
      const p = path.join(d.replace(/^"(.*)"$/, "$1"), n);
      if (isFile(p)) return p;
    }
  }
  return null;
}

function findYiric(setting, wsDir) {
  const exe = isWin ? "yiric.exe" : "yiric";
  let s = String(setting || "yiric").trim();
  if (s === "") s = "yiric";
  s = s.replace(/^~(?=$|[\\/])/, os.homedir());
  if (wsDir) s = s.replace(/\$\{workspaceFolder\}/g, wsDir);
  const bare = !s.includes("/") && !s.includes("\\");
  if (!bare) {
    const p = path.isAbsolute(s) ? s : path.resolve(wsDir || process.cwd(), s);
    return isFile(p) ? p : null;
  }
  const hit = onPath(s);
  if (hit) return hit;
  if (s !== "yiric" && s !== exe) return null;
  const homes = [];
  if (process.env.YIRI_HOME) homes.push(process.env.YIRI_HOME);
  if (isWin && process.env.LOCALAPPDATA) homes.push(path.join(process.env.LOCALAPPDATA, "yiri"));
  if (!isWin) homes.push(path.join(os.homedir(), ".yiri"));
  for (const h of homes) {
    const p = path.join(h, "bin", exe);
    if (isFile(p)) return p;
  }
  return null;
}

function readText(p) {
  const doc = vscode.workspace.textDocuments.find((d) => d.uri.scheme === "file" && keyOf(d.uri.fsPath) === keyOf(p));
  if (doc) return doc.getText();
  try {
    return fs.readFileSync(p, "utf8");
  } catch {
    return null;
  }
}

function resolveImport(name, fromFile, libDirs) {
  const cands = [path.join(path.dirname(fromFile), name + ".yiri")];
  for (const d of libDirs) cands.push(path.resolve(path.dirname(fromFile), d, name + ".yiri"));
  for (const c of cands) if (isFile(c)) return c;
  return null;
}

function importClosure(main, libDirs) {
  const seen = new Set([keyOf(main)]);
  const out = [];
  const todo = [main];
  while (todo.length) {
    const f = todo.pop();
    const text = readText(f);
    if (text === null) continue;
    for (const imp of diag.findImports(text)) {
      const r = resolveImport(imp.name, f, libDirs);
      if (!r || seen.has(keyOf(r))) continue;
      seen.add(keyOf(r));
      out.push(r);
      todo.push(r);
    }
  }
  return out;
}

function forgetImporter(mainKey) {
  for (const [k, m] of importers) {
    m.delete(mainKey);
    if (m.size === 0) importers.delete(k);
  }
}

function recordImporters(main, libs) {
  const mk = keyOf(main);
  forgetImporter(mk);
  for (const lib of libs) {
    const lk = keyOf(lib);
    if (lk === mk) continue;
    if (!importers.has(lk)) importers.set(lk, new Map());
    importers.get(lk).set(mk, main);
    if (owned.has(lk)) dropOwner(lk);
  }
}

function republish(fileKey) {
  const per = store.get(fileKey);
  const uri = uris.get(fileKey);
  if (!uri) return;
  if (!per || per.size === 0) {
    store.delete(fileKey);
    collection.delete(uri);
    return;
  }
  const seen = new Set();
  const all = [];
  for (const list of per.values()) {
    for (const d of list) {
      const k = `${d.range.start.line}:${d.range.start.character}:${d.severity}:${d.message}`;
      if (seen.has(k)) continue;
      seen.add(k);
      all.push(d);
    }
  }
  collection.set(uri, all);
}

function dropOwner(ownerKey) {
  const files = owned.get(ownerKey);
  if (!files) return;
  owned.delete(ownerKey);
  for (const fk of files) {
    const per = store.get(fk);
    if (per) per.delete(ownerKey);
    republish(fk);
  }
}

function publishOwner(ownerKey, byFile) {
  dropOwner(ownerKey);
  const files = new Set();
  for (const [fk, entry] of byFile) {
    uris.set(fk, entry.uri);
    if (!store.has(fk)) store.set(fk, new Map());
    store.get(fk).set(ownerKey, entry.diags);
    files.add(fk);
    republish(fk);
  }
  owned.set(ownerKey, files);
}

function workspaceDirOf(uri) {
  const ws = vscode.workspace.getWorkspaceFolder(uri);
  if (ws) return ws.uri.fsPath;
  const first = vscode.workspace.workspaceFolders && vscode.workspace.workspaceFolders[0];
  return first ? first.uri.fsPath : null;
}

function libDirsFor(main, uri) {
  const cfg = vscode.workspace.getConfiguration("yiri", uri);
  const wsDir = workspaceDirOf(uri);
  const vars = {
    workspaceFolder: wsDir,
    fileDirname: path.dirname(main),
    userHome: os.homedir(),
    env: process.env,
  };
  const mainDir = path.dirname(main);
  const envLib = String(process.env.YIRI_LIB || "")
    .split(path.delimiter)
    .map((p) => {
      const t = p.trim();
      if (t === "") return "";
      return path.isAbsolute(t) ? path.normalize(t) : path.resolve(mainDir, t);
    })
    .filter((p) => p !== "")
    .join(path.delimiter);
  const value = diag.buildYiriLib(cfg.get("libPaths") || [], vars, wsDir || mainDir, envLib, path.delimiter);
  return { value, dirs: value === "" ? [] : value.split(path.delimiter) };
}

const SEV = { error: vscode.DiagnosticSeverity.Error, warning: vscode.DiagnosticSeverity.Warning };

function toRange(r) {
  return new vscode.Range(r.start.line, r.start.character, r.end.line, r.end.character);
}

function wholeLine(lineAt, n) {
  return new vscode.Range(n, 0, n, Math.max(1, lineAt(n).length));
}

function lineReader(cache) {
  return (file) => {
    const k = keyOf(file);
    if (!cache.has(k)) {
      const t = readText(file);
      cache.set(k, t === null ? [] : t.split(/\r?\n/));
    }
    const lines = cache.get(k);
    return (n) => (n >= 0 && n < lines.length ? lines[n] : "");
  };
}

function realOf(p) {
  try {
    return fs.realpathSync.native(p);
  } catch {
    return p;
  }
}

function canon(p) {
  const k = keyOf(p);
  const docs = vscode.workspace.textDocuments.filter((d) => d.uri.scheme === "file");
  const same = docs.find((d) => keyOf(d.uri.fsPath) === k);
  if (same) return same.uri.fsPath;
  const real = realOf(p);
  const rk = keyOf(real);
  const linked = docs.find((d) => keyOf(realOf(d.uri.fsPath)) === rk);
  return linked ? linked.uri.fsPath : real;
}

function buildDiagnostics(main, cwd, parsed, exitCode, stderr) {
  const byFile = new Map();
  const cache = new Map();
  const reader = lineReader(cache);
  const add = (file, d) => {
    const fk = keyOf(file);
    if (!byFile.has(fk)) byFile.set(fk, { uri: vscode.Uri.file(file), diags: [] });
    byFile.get(fk).diags.push(d);
  };
  const mainKey = keyOf(main);
  const sites = new Map();
  for (const d of parsed.diags) {
    const file = keyOf(path.resolve(cwd, d.file)) === keyOf(main) ? main : canon(path.resolve(cwd, d.file));
    const lineAt = reader(file);
    const range = toRange(diag.diagRange(d, lineAt));
    const text = d.notes ? [d.message, ...d.notes].join("\n") : d.message;
    const vd = new vscode.Diagnostic(range, text, SEV[d.severity]);
    vd.source = "yiric";
    const related = [];
    const chain = d.import_chain ? d.import_chain.map((f) => (keyOf(path.resolve(cwd, f)) === keyOf(main) ? main : canon(path.resolve(cwd, f)))) : null;
    if (chain && keyOf(chain[chain.length - 1]) === keyOf(file)) {
      for (let i = 0; i + 1 < chain.length; i++) {
        const src = readText(chain[i]);
        const mod = diag.moduleOf(chain[i + 1]);
        const imp = src === null ? null : diag.findImports(src).find((x) => x.name === mod);
        if (!imp) continue;
        const r = new vscode.Range(imp.line, imp.start, imp.line, imp.end);
        related.push(new vscode.DiagnosticRelatedInformation(new vscode.Location(vscode.Uri.file(chain[i]), r), `imported here (\`import ${mod};\`)`));
        if (i === 0 && keyOf(chain[0]) === mainKey) {
          const sk = `${imp.line}:${imp.start}`;
          if (!sites.has(sk)) sites.set(sk, { range: r, module: mod, errors: 0, warnings: 0, related: [] });
          const s = sites.get(sk);
          if (d.severity === "error") s.errors++;
          else s.warnings++;
          if (s.related.length < 20) {
            s.related.push(new vscode.DiagnosticRelatedInformation(new vscode.Location(vscode.Uri.file(file), range), `${path.basename(file)}:${d.line}:${d.col}: ${d.severity}: ${d.message}`));
          }
        }
      }
    }
    if (related.length) vd.relatedInformation = related;
    add(file, vd);
  }
  for (const s of sites.values()) {
    const parts = [];
    if (s.errors) parts.push(`${s.errors} error(s)`);
    if (s.warnings) parts.push(`${s.warnings} warning(s)`);
    const vd = new vscode.Diagnostic(s.range, `imported module \`${s.module}\` has ${parts.join(" and ")}`, s.errors ? vscode.DiagnosticSeverity.Error : vscode.DiagnosticSeverity.Warning);
    vd.source = "yiric";
    vd.relatedInformation = s.related;
    add(main, vd);
  }
  if (exitCode !== 0) {
    const lineAt = reader(main);
    for (const o of parsed.orphans) {
      const vd = new vscode.Diagnostic(wholeLine(lineAt, 0), o, vscode.DiagnosticSeverity.Error);
      vd.source = "yiric";
      add(main, vd);
    }
    const anyError = parsed.diags.some((d) => d.severity === "error");
    if (!anyError && parsed.orphans.length === 0) {
      const first = String(stderr).split(/\r?\n/).find((l) => l.trim() !== "") || "";
      const vd = new vscode.Diagnostic(wholeLine(lineAt, 0), `yiric --check exited ${exitCode}${first ? ": " + first : ""}`, vscode.DiagnosticSeverity.Error);
      vd.source = "yiric";
      add(main, vd);
    }
  }
  if (!byFile.has(mainKey)) byFile.set(mainKey, { uri: vscode.Uri.file(main), diags: [] });
  return byFile;
}

function check(main) {
  const uri = vscode.Uri.file(main);
  const cfg = vscode.workspace.getConfiguration("yiri", uri);
  const wsDir = workspaceDirOf(uri);
  const yiric = findYiric(cfg.get("yiricPath"), wsDir);
  if (!yiric) {
    const want = String(cfg.get("yiricPath") || "yiric");
    const where = /[\\/]/.test(want) ? "no such file" : want === "yiric" ? "not on PATH and not in the `yiri install` home" : "not on PATH";
    warnOnce("no-yiric:" + want, `yiri: cannot find yiric "${want}" (${where}). Set yiri.yiricPath.`);
    return;
  }
  const lib = libDirsFor(main, uri);
  recordImporters(main, importClosure(main, lib.dirs));
  const mk = keyOf(main);
  const gen = (generation.get(mk) || 0) + 1;
  generation.set(mk, gen);
  const prev = running.get(mk);
  if (prev) {
    try {
      prev.kill();
    } catch {
    }
  }
  const cwd = path.dirname(main);
  const env = Object.assign({}, process.env, { YIRI_LIB: lib.value });
  const args = ["--check", "--diag-json", main];
  log(`$ YIRI_LIB=${lib.value} ${yiric} ${args.join(" ")}`);
  const child = cp.execFile(yiric, args, { cwd, env, timeout: TIMEOUT_MS, windowsHide: true, encoding: "buffer", maxBuffer: 64 * 1024 * 1024 }, (err, _stdout, stderrBuf) => {
    if (running.get(mk) === child) running.delete(mk);
    if (generation.get(mk) !== gen) return;
    const stderr = Buffer.isBuffer(stderrBuf) ? stderrBuf.toString("utf8") : String(stderrBuf || "");
    if (err && err.code === "ENOENT") {
      warnOnce("enoent:" + yiric, `yiri: cannot run ${yiric}. Set yiri.yiricPath.`);
      return;
    }
    if (err && err.killed) {
      log(`yiric did not finish within ${TIMEOUT_MS / 1000}s; no diagnostics for ${main}`);
      return;
    }
    const code = err ? (typeof err.code === "number" ? err.code : 1) : 0;
    log(`exit ${code}`);
    if (stderr.trim() !== "") log(stderr.replace(/\s+$/, ""));
    if (code === 2 && /unknown flag --diag-json/.test(stderr)) {
      warnOnce("old:" + yiric, `yiri: ${yiric} predates --diag-json. Point yiri.yiricPath at a newer build (build/yiric) or run \`yiri install\` from one.`);
      return;
    }
    const parsed = diag.parseDiagOutput(stderr);
    if (parsed.bad) log(`${parsed.bad} line(s) started with { but were not a diagnostic`);
    publishOwner(mk, buildDiagnostics(main, cwd, parsed, code, stderr));
  });
  running.set(mk, child);
}

function isYiriFile(doc) {
  return doc && doc.uri.scheme === "file" && (doc.languageId === "yiri" || doc.uri.fsPath.endsWith(".yiri"));
}

function targetsFor(file) {
  const mains = importers.get(keyOf(file));
  const live = mains ? [...mains.values()].filter(isFile) : [];
  return live.length ? live : [file];
}

function onDocument(doc, when) {
  if (!isYiriFile(doc)) return;
  const cfg = vscode.workspace.getConfiguration("yiri", doc.uri);
  if (when === "open" && !cfg.get("checkOnOpen", true)) return;
  if (when === "save" && !cfg.get("checkOnSave", true)) return;
  for (const t of targetsFor(doc.uri.fsPath)) check(t);
}

function onClose(doc) {
  if (!isYiriFile(doc)) return;
  const k = keyOf(doc.uri.fsPath);
  const open = vscode.workspace.textDocuments.filter((d) => d !== doc && isYiriFile(d));
  const stillOpenCovered = (ownerKey) =>
    open.some((d) => {
      const dk = keyOf(d.uri.fsPath);
      if (dk === ownerKey) return true;
      const m = importers.get(dk);
      return m !== undefined && m.has(ownerKey);
    });
  const owners = new Set();
  if (owned.has(k)) owners.add(k);
  const mains = importers.get(k);
  if (mains) for (const mk of mains.keys()) if (owned.has(mk)) owners.add(mk);
  for (const o of owners) {
    if (stillOpenCovered(o)) continue;
    dropOwner(o);
    forgetImporter(o);
  }
}

function activate(context) {
  collection = vscode.languages.createDiagnosticCollection("yiri");
  output = vscode.window.createOutputChannel("yiri");
  context.subscriptions.push(collection, output);
  context.subscriptions.push(vscode.workspace.onDidSaveTextDocument((d) => onDocument(d, "save")));
  context.subscriptions.push(vscode.workspace.onDidOpenTextDocument((d) => onDocument(d, "open")));
  context.subscriptions.push(vscode.workspace.onDidCloseTextDocument(onClose));
  context.subscriptions.push(
    vscode.commands.registerCommand("yiri.checkFile", () => {
      const ed = vscode.window.activeTextEditor;
      if (ed && isYiriFile(ed.document)) for (const t of targetsFor(ed.document.uri.fsPath)) check(t);
    })
  );
  for (const d of vscode.workspace.textDocuments) onDocument(d, "open");
}

function deactivate() {
  for (const c of running.values()) {
    try {
      c.kill();
    } catch {
    }
  }
  running.clear();
}

module.exports = { activate, deactivate };
