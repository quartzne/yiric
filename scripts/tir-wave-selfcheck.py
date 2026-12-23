#!/usr/bin/env python3
"""Check the wavefront stages of the compiler with rules written apart from its own analysis.

    python scripts/tir-wave-selfcheck.py <yiric> <file.yiri> [<file.yiri> ...]
    python scripts/tir-wave-selfcheck.py --tree <repository> [--min N] <yiric>
        every wavefront kernel in the directories that the gates scan; fewer than N files is a failure (test wave_state_selfcheck)

For the stages of `--wave-state live`, the default:
  1. No local variable is read before it is defined. A value that is missing from the ray state shows up like this.
  2. A stage that leaves a member of the state stale (the variable changed after it was read, and was not written back) is followed by no stage that
     reads the member. A member is never read into a variable that may hold a newer value, and only the present value of the variable is written back.
  3. The state is read and written member by member. Only `init`, and the first round of rule 7, write whole states, one for each buffer.
  4. `generate` and `bounce` read `yiri_alive` first and leave a dead ray alone.
  5. The state is divided among buffers (`yiri_<kernel>_state`, `_state1`, ..., `_alive`). For each of them the size by the rules of std430 equals the
     `stride` in the manifest, the binding equals the `slot`, and no padding could be filled by a later member. `yiri_alive` has a buffer of its own.
  6. Where the kernel returns in its prologue or in the bounce loop, the stage writes `yiri_alive = 2`, and the later stages leave that ray alone.
  7. If `init` writes only `yiri_alive = 3`, the first round runs the prologue. That path reads no state that it has not written itself, and it never
     leaves `yiri_alive` at 3.
It also prints how many bytes of state each stage reads and writes per ray.

The exit code is 1 if a rule is broken.
"""
import json
import os
import re
import subprocess
import sys
import tempfile

def run(cmd, cwd=None):
    p = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    return p.returncode, p.stdout, p.stderr


STAGE_RE = re.compile(r"^(\w+)_(init|queue_reset|generate|prepare_dispatch|sort_count|sort_offsets|sort_scatter|shade|bounce|resolve)$")


def split_top(s):
    out, depth, cur = [], 0, ""
    for ch in s:
        if ch in "{<[":
            depth += 1
        if ch in "}>]":
            depth -= 1
        if ch == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def after_type(s):
    depth = 0
    for i, ch in enumerate(s):
        if ch in "<[":
            depth += 1
        if ch in ">]":
            depth -= 1
        if ch == " " and depth == 0:
            return s[i + 1:]
    return ""


def tir_structs(dump):
    out = {}
    for m in re.finditer(r"^struct (\w+) \{ (.*) \}$", dump, re.M):
        fields = []
        for part in split_top(m.group(2)):
            name, ty = part.split(": ", 1)
            fields.append((name, ty))
        out[m.group(1)] = fields
    return out


def tir_functions(dump):
    out = {}
    for m in re.finditer(r"^fn (\w+)\(\) -> void kernel\([^)]*\) \{\n(.*?)^\}$", dump, re.S | re.M):
        out[m.group(1)] = m.group(2)
    return out

SCALARS = {"f32": 4, "i32": 4, "u32": 4, "bool": 4, "f16": 2}


def lay(ty, structs):
    ty = ty.strip()
    if ty in SCALARS:
        return SCALARS[ty], SCALARS[ty]
    m = re.match(r"^(f32|i32|u32|bool|f16)x([234])$", ty)
    if m:
        e = SCALARS[m.group(1)]
        n = int(m.group(2))
        return e * n, e * (2 if n == 2 else 4)
    m = re.match(r"^mat<(f32x[234]), ([234])>$", ty)
    if m:
        cs, ca = lay(m.group(1), structs)
        stride = (cs + ca - 1) // ca * ca
        return stride * int(m.group(2)), ca
    m = re.match(r"^\[(.*); (\d+)\]$", ty)
    if m:
        es, ea = lay(m.group(1), structs)
        stride = (es + ea - 1) // ea * ea
        return stride * int(m.group(2)), ea
    if ty in structs:
        off, worst = 0, 1
        for _, ft in structs[ty]:
            s, a = lay(ft, structs)
            worst = max(worst, a)
            off = (off + a - 1) // a * a + s
        return (off + worst - 1) // worst * worst, worst
    raise ValueError("unknown type " + ty)


class Inst:
    __slots__ = ("res", "op", "rest", "text")

    def __init__(self, res, op, rest, text):
        self.res, self.op, self.rest, self.text = res, op, rest, text


def parse_fn(body):
    blocks, order, cur = {}, [], None
    for line in body.splitlines():
        line = re.sub(r"  ; src \d+$", "", line.rstrip())
        if not line.strip():
            continue
        m = re.match(r"^\^(\d+):$", line)
        if m:
            cur = "^" + m.group(1)
            order.append(cur)
            blocks[cur] = []
            continue
        s = line.strip()
        m = re.match(r"^(%\S+) = (\S+) ?(.*)$", s)
        if m:
            blocks[cur].append(Inst(m.group(1), m.group(2), m.group(3), s))
        else:
            op, _, rest = s.partition(" ")
            blocks[cur].append(Inst(None, op, rest, s))
    return order, blocks


def succs(insts):
    t = insts[-1]
    if t.op == "br":
        return [t.rest.strip()]
    if t.op == "br_cond":
        parts = [p.strip() for p in t.rest.split(",")]
        return [parts[1], parts[2]]
    if t.op == "switch":
        out = []
        for b in re.findall(r"\^\d+", t.rest):
            if b not in out:
                out.append(b)
        return out
    return []


def operands(inst):
    return re.findall(r"%[A-Za-z_0-9.]+", inst.rest)


class Fn:
    def __init__(self, name, body, structs, mid):
        self.name = name
        self.order, self.blocks = parse_fn(body)
        self.structs = structs
        self.mid = mid
        groups = set(g for g, _ in mid)
        self.forked = None
        self.vars = {}
        self.access = {}
        self.res = {}
        self.field = {}
        self.loadsrc = {}
        self.whole = {}
        self.alias = {}
        flow = flow_order(self)
        for b in flow + [b for b in self.order if b not in flow]:
            for i in self.blocks[b]:
                if i.op == "var":
                    self.vars[i.res] = re.match(r"ptr<function, (.*)>$", i.rest).group(1)
                if i.op == "res_elem":
                    m3 = re.match(r"^ptr<storage_buffer, (\w+)> ", i.rest)
                    if m3 and m3.group(1) in groups:
                        self.res[i.res] = m3.group(1)
                if i.op == "access":
                    m = re.match(r"ptr<(\w+), .*?> (%\S+), (.*)$", i.rest)
                    sc, base, idx = m.group(1), m.group(2), split_top(m.group(3))
                    first = None
                    m2 = re.match(r"^[iu]32 (\d+)$", idx[0])
                    if m2:
                        first = int(m2.group(1))
                    if base in self.res:
                        self.field[i.res] = self.mid[(self.res[base], first)]
                    elif base in self.access:
                        r, f0, n0, _ = self.access[base]
                        self.access[i.res] = (r, f0, n0 + len(idx), sc)
                    else:
                        self.access[i.res] = (base, first, len(idx), sc)
                if i.op == "load":
                    p = i.rest.split()[-1]
                    if p in self.field:
                        self.loadsrc[i.res] = {self.field[p]}
                if i.op == "extract" and after_type(i.rest).split(",")[0].strip() in self.whole:
                    ks = self.whole[after_type(i.rest).split(",")[0].strip()]
                    self.loadsrc[i.res] = {ks[int(i.rest.rsplit(",", 1)[1])]}
                if i.op == "phi":
                    vals = [v for v, b0 in re.findall(r"\[([^\[\]]+), (\^\d+)\]", i.rest) if b0 in flow]
                    if len(vals) == 1:
                        self.alias[i.res] = vals[0]
                        if vals[0] in self.loadsrc:
                            self.loadsrc[i.res] = self.loadsrc[vals[0]]
                if i.op == "construct":
                    parts = split_top(after_type(i.rest))
                    if parts and all(x in self.loadsrc for x in parts):
                        self.loadsrc[i.res] = set().union(*(self.loadsrc[x] for x in parts))
                        self.whole[i.res] = [min(self.loadsrc[x]) for x in parts]

    def root(self, p):
        if p in self.vars:
            return p, None, 0
        if p in self.access:
            r, f, n, _ = self.access[p]
            if r in self.vars:
                return r, f, n
        return None, None, 0

    def parts(self, v):
        t = self.vars[v]
        if t in self.structs:
            return [(v, k) for k in range(len(self.structs[t]))]
        return [(v, None)]

    def part(self, v, k):
        if self.vars[v] in self.structs:
            return (v, k)
        return (v, None)

    def events(self, i):
        reads, defs = [], []
        if i.op == "load":
            r, f, n = self.root(i.rest.split()[-1])
            if r:
                if n >= 1 and self.vars[r] in self.structs:
                    reads.append(self.part(r, f))
                else:
                    reads.extend(self.parts(r))
            return reads, defs
        if i.op == "store":
            p = i.rest.split(",")[0].strip()
            r, f, n = self.root(p)
            if r:
                if n == 0:
                    defs.extend(self.parts(r))
                elif self.vars[r] in self.structs and n == 1:
                    defs.append(self.part(r, f))
                elif self.vars[r] in self.structs:
                    reads.append(self.part(r, f))
                else:
                    reads.extend(self.parts(r))
            return reads, defs
        if i.op in ("var", "access"):
            return reads, defs
        for o in operands(i):
            r, _, _ = self.root(o)
            if r and self.vars[r] != "ray_query":
                reads.extend(self.parts(r))
        return reads, defs


def preds_of(fn):
    pr = {b: [] for b in fn.order}
    for b in fn.order:
        for s in succs(fn.blocks[b]):
            if s in pr:
                pr[s].append(b)
    return pr


def flow_order(fn):
    seen, post = {fn.order[0]}, []
    stack = [(fn.order[0], iter(succs(fn.blocks[fn.order[0]])))]
    while stack:
        b, it = stack[-1]
        for s in it:
            if s not in seen:
                seen.add(s)
                stack.append((s, iter(succs(fn.blocks[s]))))
                break
        else:
            post.append(b)
            stack.pop()
    return post[::-1]


def reachable(fn):
    return set(flow_order(fn))


def check_defined(fn):
    order = flow_order(fn)
    reach = set(order)
    pr = preds_of(fn)
    allc = set()
    for v in fn.vars:
        if fn.vars[v] != "ray_query":
            allc.update(fn.parts(v))
    inn = {b: (set() if b == fn.order[0] else set(allc)) for b in fn.order}
    out = {}
    changed = True
    while changed:
        changed = False
        for b in order:
            if b != fn.order[0]:
                ps = [p for p in pr[b] if p in reach and p in out]
                cur = set(allc)
                for p in ps:
                    cur &= out[p]
                if not ps:
                    cur = set()
                inn[b] = cur
            d = set(inn[b])
            for i in fn.blocks[b]:
                _, defs = fn.events(i)
                d.update(defs)
            if out.get(b) != d:
                out[b] = d
                changed = True
    probs = []
    for b in fn.order:
        if b not in reach:
            continue
        d = set(inn[b])
        for i in fn.blocks[b]:
            reads, defs = fn.events(i)
            for c in reads:
                if c not in d:
                    probs.append("%s %s: `%s` reads %s%s before it is defined on every path" %
                                 (fn.name, b, i.text, c[0], "" if c[1] is None else "." + str(c[1])))
            d.update(defs)
    return probs


def fork_first(name, body, structs, mid, alive_idx):
    fn = Fn(name, body, structs, mid)
    vals = set(v for v, ks in fn.loadsrc.items() if ks == {alive_idx})
    for b in fn.order:
        t = fn.blocks[b][-1]
        if t.op != "br_cond":
            continue
        cond, yes, no = [x.strip() for x in t.rest.split(",")]
        for i in fn.blocks[b]:
            mm = re.match(r"^bool (%\S+), u32 3$", i.rest) if i.op == "eq" and i.res == cond else None
            if mm and mm.group(1) in vals:
                out = []
                for to in (yes, no):
                    f = Fn(name, re.sub(r"(?m)^    br_cond %s, .*$" % re.escape(cond), lambda _: "    br " + to, body), structs, mid)
                    f.forked = b
                    out.append(f)
                return out
    return None


def stage_protocol(fn, alive_idx, kind, names):
    reach = reachable(fn)
    reads = set()
    whole_load = False
    whole_store = set()
    first_state = None
    place = {}
    loaded_from = {}
    packed = {}
    comp, again = {}, set()
    for b in flow_order(fn):
        for i in fn.blocks[b]:
            if i.op == "construct" and i.rest.split(" ", 1)[0] in set(g for g, _ in fn.mid):
                packed[i.res] = split_top(after_type(i.rest))
            if i.op == "load":
                p = i.rest.split()[-1]
                if p in fn.field:
                    k = fn.field[p]
                    if first_state is None:
                        first_state = (b, k)
                    if k != alive_idx:
                        reads.add(k)
                if p in fn.res:
                    whole_load = True
                r, f, n = fn.root(p)
                if r and n <= 1:
                    loaded_from[i.res] = fn.part(r, f) if n == 1 else (r, None)
            if i.op == "extract":
                src, ix = [x.strip() for x in after_type(i.rest).split(",")]
                if src in loaded_from:
                    loaded_from[i.res] = loaded_from[src]
                    comp[i.res] = int(ix)
            if i.op == "phi" and fn.alias.get(i.res) in loaded_from:
                loaded_from[i.res] = loaded_from[fn.alias[i.res]]
                comp[i.res] = comp.get(fn.alias[i.res])
            if i.op == "construct":
                parts = split_top(after_type(i.rest))
                srcs = set(loaded_from.get(x) for x in parts)
                if len(parts) > 1 and len(srcs) == 1 and None not in srcs and [comp.get(x) for x in parts] == list(range(len(parts))):
                    loaded_from[i.res] = srcs.pop()
                    again.add(i.res)
            if i.op == "store":
                p, v = [x.strip() for x in i.rest.split(",", 1)]
                if p in fn.res:
                    whole_store.add(fn.res[p])
                    for n, x in enumerate(packed.get(v, [])):
                        if x in loaded_from:
                            place.setdefault(fn.mid[(fn.res[p], n)], loaded_from[x])
                if v in fn.loadsrc:
                    r, f, n = fn.root(p)
                    if r and n <= 1:
                        for k in fn.loadsrc[v]:
                            place[k] = fn.part(r, f) if n == 1 else (r, None)
                if p in fn.field and v in loaded_from and fn.field[p] != alive_idx:
                    place.setdefault(fn.field[p], loaded_from[v])
    for v, t in fn.vars.items():
        base = re.match(r"^%(.*)\.\d+$", v)
        if not base:
            continue
        cands = [(base.group(1), (v, None))]
        if t in fn.structs:
            cands = [(base.group(1) + "_" + fname, (v, k)) for k, (fname, _) in enumerate(fn.structs[t])]
        for nm, cell in cands:
            for tail in [""] + ["_" + c for c in "xyzw"] + ["_%d" % n for n in range(16)]:
                if nm + tail in names:
                    place.setdefault(names.index(nm + tail), cell)
    cells = {}
    for k, c in place.items():
        cells.setdefault(c, set()).add(k)
    head, b = [], fn.order[0]
    while kind not in ("init", "first") and b not in head:
        head.append(b)
        ss = succs(fn.blocks[b])
        if b == fn.forked:
            b = ss[0]
        elif len(ss) == 2 and len(fn.blocks[ss[0]]) == 1 and fn.blocks[ss[0]][0].op == "ret":
            b = ss[1]
        else:
            break
    pr = preds_of(fn)
    odd = set()
    exposed = set()

    def walk(b, dirty, wrote, surely, fake, note):
        dirty, wrote, surely, fake = set(dirty), set(wrote), set(surely), set(fake)
        ver, at = {}, {}
        for i in fn.blocks[b]:
            if note:
                for c in set(fn.events(i)[0]) & fake:
                    odd.add("%s %s: `%s` reads %s, which the stage has not loaded from the ray state" % (fn.name, b, i.text, c[0]))
            if i.op == "load":
                if note and fn.field.get(i.rest.split()[-1], -1) not in surely | {-1}:
                    exposed.add(fn.field[i.rest.split()[-1]])
                r, f, n = fn.root(i.rest.split()[-1])
                if r and n <= 1:
                    c = fn.part(r, f) if n == 1 else (r, None)
                    at[i.res] = ver.get(c, 0)
                continue
            if i.op == "extract":
                src = after_type(i.rest).split(",")[0].strip()
                if src in at:
                    at[i.res] = at[src]
                continue
            if i.op == "store":
                p, v = [x.strip() for x in i.rest.split(",", 1)]
                if p in fn.field:
                    k = fn.field[p]
                    if k != alive_idx:
                        c = place.get(k)
                        if note and (loaded_from.get(v) != c or at.get(v) != ver.get(c, 0)):
                            odd.add("%s %s: `%s` stores something else than the current value of its variable" % (fn.name, b, i.text))
                        dirty.discard(k)
                    wrote.add(k)
                    surely.add(k)
                    continue
                if p in fn.res:
                    for (g, n), k in fn.mid.items():
                        if g == fn.res[p]:
                            x = packed[v][n] if v in packed else None
                            c = place.get(k)
                            if note and x in loaded_from and (loaded_from[x] != c or at.get(x) != ver.get(c, 0)):
                                odd.add("%s %s: `%s` packs something else than the current value of `%s`" % (fn.name, b, i.text, names[k]))
                            dirty.discard(k)
                            wrote.add(k)
                            surely.add(k)
                    continue
                r, f, n = fn.root(p)
                if v in again and r and n <= 1 and loaded_from[v] == (fn.part(r, f) if n == 1 else (r, None)):
                    continue
                if v in fn.loadsrc:
                    if r and n <= 1:
                        over = fn.loadsrc[v] & dirty
                        if note and over:
                            odd.add("%s %s: `%s` loads ray state field `%s` over a newer value" % (fn.name, b, i.text, names[min(over)]))
                        dirty -= fn.loadsrc[v]
                        fake.discard(fn.part(r, f) if n == 1 else (r, None))
                        continue
            rds, defs = fn.events(i)
            for c in set(defs) | set(rds):
                ver[c] = ver.get(c, 0) + 1
                if b in head and c in cells:
                    fake.add(c)
                else:
                    fake.discard(c)
                    dirty |= cells.get(c, set())
        return dirty, wrote, surely, fake

    every = set(fn.mid.values())
    out = {}
    changed = True
    while changed:
        changed = False
        for b in flow_order(fn):
            ps = [out[p] for p in pr[b] if p in out]
            d = set().union(*(x[0] for x in ps)) if ps else set()
            w = set().union(*(x[1] for x in ps)) if ps else set()
            m = set(every) if ps else set()
            for x in ps:
                m &= x[2]
            h = set().union(*(x[3] for x in ps)) if ps else set()
            new = walk(b, d, w, m, h, False)
            if out.get(b) != new:
                out[b] = new
                changed = True
    for b in fn.order:
        if b in reach:
            ps = [out[p] for p in pr[b] if p in out]
            both = [set().union(*(x[n] for x in ps)) if ps else set() for n in (0, 3)]
            m = set(every) if ps else set()
            for x in ps:
                m &= x[2]
            walk(b, both[0], set(), m, both[1], True)
    guards = set()
    alive_vals = set()
    for b in fn.order:
        for i in fn.blocks[b]:
            if i.op == "load" and fn.field.get(i.rest.split()[-1]) == alive_idx:
                alive_vals.add(i.res)
    alive_cmp = {}
    for b in fn.order:
        for i in fn.blocks[b]:
            if i.op in ("eq", "ne"):
                mm = re.match(r"^bool (%\S+), u32 (\d+)$", i.rest)
                if mm and mm.group(1) in alive_vals:
                    alive_cmp[i.res] = (i.op, int(mm.group(2)))
    for b in fn.order:
        t = fn.blocks[b][-1]
        if t.op == "br_cond":
            cond = t.rest.split(",")[0].strip()
            if b == fn.order[0] or cond in alive_cmp:
                guards.add(succs(fn.blocks[b])[0])
    after_push = set()
    stack = [b for b in fn.order if b in reach and any("_items, " in i.text for i in fn.blocks[b])]
    while stack:
        b = stack.pop()
        if b in after_push:
            continue
        after_push.add(b)
        stack.extend(succs(fn.blocks[b]))
    exits = []
    for b in fn.order:
        if b not in reach:
            continue
        ins = fn.blocks[b]
        if ins[-1].op != "ret":
            continue
        kill, done, fresh = False, False, False
        for i in ins:
            if i.op == "store":
                p, v = [x.strip() for x in i.rest.split(",", 1)]
                if fn.field.get(p) == alive_idx:
                    kill = kill or v == "u32 0"
                    done = done or v == "u32 2"
                    fresh = fresh or v == "u32 3"
        if b in guards:
            continue
        push = b in after_push
        dirty, writes, surely, _ = out[b]
        ek = "push" if push else ("kill" if kill else ("done" if done else "round"))
        if kind == "init":
            ek = "pack" if every <= surely else ("done" if done else ("fresh" if fresh else "abandon"))
        exits.append((b, ek, writes, dirty, surely))
    guard = None
    if first_state is not None and first_state[1] == alive_idx:
        ins = fn.blocks[first_state[0]]
        if first_state[0] == fn.forked:
            ins = fn.blocks[succs(ins)[0]]
            if any(i.op == "load" and i.rest.split()[-1] in fn.field for i in ins):
                ins = fn.blocks[first_state[0]]
        t = ins[-1]
        if t.op == "br_cond":
            cond = t.rest.split(",")[0].strip()
            tgt = succs(ins)[0]
            if cond in alive_cmp and fn.blocks[tgt][-1].op == "ret" and len(fn.blocks[tgt]) == 1:
                guard = alive_cmp[cond]
    guard_ok = True
    if kind in ("generate", "bounce"):
        guard_ok = guard is not None and guard_rejects(guard, 0) and not guard_rejects(guard, 1)
    return reads, exits, whole_load, whole_store, guard_ok, guard, sorted(odd), exposed - {alive_idx}


def guard_rejects(guard, v):
    op, n = guard
    return v == n if op == "eq" else v != n


def source_returns(yiric, path, kname):
    rc, dump, err = run([yiric, path, "--emit-tir", "--opt", "0"])
    if rc != 0:
        return None
    body = tir_functions(dump).get(kname)
    if body is None:
        return None
    order, blocks = parse_fn(body)

    def bfs(start, stop):
        seen, out, queue = set(), [], [start]
        while queue:
            b = queue.pop(0)
            if b in seen or b in stop or b not in blocks:
                continue
            seen.add(b)
            out.append(b)
            queue.extend(succs(blocks[b]))
        return out

    merge = {}
    for b in order:
        for i in blocks[b]:
            if i.op == "loop_merge":
                mm = re.match(r"^(\^\d+), continue \^\d+$", i.rest.strip())
                if mm:
                    merge[b] = mm.group(1)
    region = {h: set(bfs(h, {merge[h]})) for h in merge}
    top = [h for h in bfs(order[0], set()) if h in merge and not any(h in region[o] for o in merge if o != h)]
    cands = [h for h in top if any(i.op == "rq_init" for x in region[h] for i in blocks[x])]
    if not cands:
        return None
    hd = cands[-1]
    pro = [b for b in bfs(order[0], {hd}) if blocks[b][-1].op == "ret"]
    loop = [b for b in bfs(hd, {merge[hd]}) if blocks[b][-1].op == "ret"]
    return len(pro), len(loop)


def check_live(yiric, path, tmp):
    stem = os.path.splitext(os.path.basename(path))[0]
    od = os.path.join(tmp, stem + "_live")
    os.makedirs(od, exist_ok=True)
    rc, dump, err = run([yiric, path, "--emit-tir-wave", "--opt", "0", "--wave-state", "live"])
    if rc != 0:
        return ["live dump failed: " + err.strip()]
    rc, _, err = run([yiric, path, "--target", "spirv", "--wave-state", "live", "-o", os.path.join(od, stem)])
    if rc != 0:
        return ["live compile failed: " + err.strip()]
    with open(os.path.join(od, stem + ".yiri.json"), encoding="utf-8") as f:
        man = f.read()
    structs = tir_structs(dump)
    fns = tir_functions(dump)
    problems, rows = [], []
    kernels = [n[len("YiriRayState_"):] for n in structs if n.startswith("YiriRayState_")]
    if not kernels:
        return ["no wavefront state struct in the live dump"]
    nfields = 0
    glob = {}
    for m in re.finditer(r"^global @(\w+): ptr<storage_buffer, buffer<(\w+)>> set\(0\) binding\((\d+)\)$", dump, re.M):
        glob[m.group(2)] = (m.group(1), int(m.group(3)))
    mans = {x["name"]: x for x in json.loads(man)["kernels"]}
    for k in kernels:
        groups = [g for g in structs if re.match(r"^YiriRay(State\d*|Alive)_%s_*$" % re.escape(k), g) and g in glob]
        rays = {b["name"]: b for b in mans[k]["bindings"] if b["generated"] and b["domain"] == "rays"}
        if len(rays) != len(groups):
            problems.append("%s: %d ray state structs, but %d generated `rays` bindings" % (k, len(groups), len(rays)))
        mid, names, fields, sizes, strides = {}, [], [], [], []
        for g in groups:
            offs, off, worst, gs = [], 0, 1, []
            for _, t in structs[g]:
                sz, a = lay(t, structs)
                off = (off + a - 1) // a * a
                offs.append(off)
                off += sz
                worst = max(worst, a)
                gs.append((sz, a))
            size = (off + worst - 1) // worst * worst
            strides.append(size)
            b = rays.get(glob[g][0])
            if b is None or b["stride"] != size or b["slot"] != glob[g][1]:
                problems.append("%s: `%s` takes %d bytes at binding %d, the manifest says %s" %
                                (k, g, size, glob[g][1], "nothing" if b is None else "%d at %d" % (b["stride"], b["slot"])))
            for i in range(len(gs)):
                hs = offs[i] + gs[i][0]
                he = offs[i + 1] if i + 1 < len(gs) else hs
                for j in range(i + 1, len(gs)):
                    if he > hs and (hs + gs[j][1] - 1) // gs[j][1] * gs[j][1] + gs[j][0] <= he:
                        problems.append("%s: field `%s` fits the %d-byte hole at offset %d" % (k, structs[g][j][0], he - hs, hs))
                        break
            for i, (n, t) in enumerate(structs[g]):
                mid[(g, i)] = len(names)
                names.append(n)
                fields.append((n, t))
            sizes.extend(gs)
        size = sum(strides)
        alive_idx = names.index("yiri_alive")
        alone = [g for (g, _), n in mid.items() if n == alive_idx][0]
        if len(structs[alone]) != 1:
            problems.append("%s: yiri_alive shares its buffer with %d other fields" % (k, len(structs[alone]) - 1))
        nfields += len(fields) - 1
        kind_of = {}
        info = {}
        guards = {}
        for st, body in fns.items():
            mm = STAGE_RE.match(st)
            if not mm or mm.group(1) != k:
                continue
            kind = mm.group(2)
            if kind not in ("init", "generate", "shade", "bounce", "resolve"):
                continue
            views = [(kind, st, Fn(st, body, structs, mid))]
            fork = fork_first(st, body, structs, mid, alive_idx) if kind in ("generate", "bounce") else None
            if fork:
                views = [("first", st + " (first round)", fork[0]), (kind, st, fork[1])]
            for kind, st, fn in views:
                problems.extend(check_defined(fn))
                reads, exits, wl, ws, gok, guard, odd, exposed = stage_protocol(fn, alive_idx, kind, names)
                problems.extend(odd)
                if wl:
                    problems.append("%s: loads the whole ray state" % st)
                if ws and kind not in ("init", "first"):
                    problems.append("%s: stores the whole ray state" % st)
                if (kind == "first" or any(e[1] == "pack" for e in exits)) and ws != set(groups):
                    problems.append("%s: packs %d of the %d ray state buffers as a whole" % (st, len(ws), len(groups)))
                if not gok:
                    problems.append("%s: the first ray state read is not a yiri_alive guard" % st)
                if any(e[1] == "abandon" for e in exits):
                    problems.append("%s: returns on some path without packing the ray state or marking the ray done "
                                    "(yiri_alive = 2); the ray would carry the previous dispatch's state into the next "
                                    "stages" % st)
                if kind == "first" and any(alive_idx not in e[4] for e in exits):
                    problems.append("%s: leaves some ray marked as new (yiri_alive = 3)" % st)
                kind_of[kind] = st
                info[kind] = (reads, exits, exposed)
                guards[kind] = guard
        fresh = set(e[1] for e in info["init"][1]) == {"fresh"}
        if fresh != ("first" in info) or any(e[1] == "fresh" for e in info["init"][1]) != fresh:
            problems.append("%s: init marks new rays (yiri_alive = 3): %s, a stage runs their prologue: %s" %
                            (k, [e[1] for e in info["init"][1]], "first" in info))
        nret = source_returns(yiric, path, k)
        ndone = {kind: sum(1 for e in info[kind][1] if e[1] == "done") for kind in info}
        init_done = ndone.get("init", 0)
        if "first" in info:
            init_done += ndone["first"] - ndone["generate" if "generate" in info else "bounce"]
        body_done = sum(n for kind, n in ndone.items() if kind in ("generate", "shade", "bounce"))
        if nret is None:
            problems.append("%s: cannot find the bounce loop in the unsliced IR (--emit-tir)" % k)
        else:
            npro, nloop = nret
            if init_done != npro:
                problems.append("%s: the kernel returns in its prologue at %d place(s), but the stage that runs it "
                                "marks the ray done (yiri_alive = 2) at %d" % (k, npro, init_done))
            if (nloop == 0 and body_done > 0) or body_done < nloop:
                problems.append("%s: the kernel returns inside its bounce loop at %d place(s), but the bounce "
                                "stages mark the ray done (yiri_alive = 2) at %d" % (k, nloop, body_done))
        if init_done + body_done > 0:
            for kind in ("generate", "bounce"):
                g = guards.get(kind)
                if kind in info and (g is None or not guard_rejects(g, 2)):
                    problems.append("%s: the yiri_alive guard lets a finished ray (2) through" % kind_of[kind])
            g = guards.get("resolve")
            if "resolve" in info and (g is None or not guard_rejects(g, 2) or guard_rejects(g, 0)
                                      or guard_rejects(g, 1)):
                problems.append("%s: does not return for a finished ray (yiri_alive == 2) before reading the "
                                "ray state, so the post-loop tail runs where the megakernel returned"
                                % kind_of["resolve"])
            rows.append("  done: prologue marks %d, bounce stages %d (yiri_alive = 2; source returns: prologue %s, "
                        "loop %s)" % (init_done, body_done, nret[0] if nret else "?", nret[1] if nret else "?"))
        material = "shade" in info
        body_k = "generate" if material else "bounce"
        preds = {}
        for kind in info:
            preds[kind] = []

        def exits_of(kind, kinds):
            return [(kind, e) for e in info.get(kind, ([], [], []))[1] if e[1] in kinds]

        preds["first"] = exits_of("init", ("fresh",))

        if material:
            start = exits_of("init", ("pack",)) + exits_of("first", ("round",))
            preds["generate"] = start + exits_of("generate", ("round",)) + exits_of("shade", ("round",))
            preds["shade"] = exits_of("first", ("push",)) + exits_of("generate", ("push",))
            preds["resolve"] = preds["generate"] + [x for w in ("first", "generate", "shade") for x in exits_of(w, ("kill",))]
        else:
            preds["bounce"] = exits_of("init", ("pack",)) + exits_of("first", ("round",)) + exits_of("bounce", ("round",))
            preds["resolve"] = preds["bounce"] + exits_of("first", ("kill",)) + exits_of("bounce", ("kill",))
        stale_in = {kind: set() for kind in info}
        stale_after = {}
        for _ in range(16):
            changed = False
            for kind in info:
                for e in info[kind][1]:
                    b, ek, writes, dirty, surely = e
                    sa = dirty | (stale_in[kind] - surely)
                    if ek == "fresh":
                        sa = set(range(len(fields)))
                    if stale_after.get((kind, b)) != sa:
                        stale_after[(kind, b)] = sa
                        changed = True
            for kind in info:
                s = set()
                for pk, e in preds.get(kind, []):
                    s |= stale_after.get((pk, e[0]), set())
                if s != stale_in[kind]:
                    stale_in[kind] = s
                    changed = True
            if not changed:
                break
        for kind in info:
            bad = info[kind][2] & stale_in[kind]
            for f in sorted(bad):
                problems.append("%s: reads ray state field `%s`, which an earlier exit may leave stale" % (kind_of[kind], names[f]))
        read_any = set()
        for kind in info:
            if kind != "init":
                read_any |= info[kind][0]
        for f in range(len(fields)):
            if f != alive_idx and f not in read_any:
                problems.append("%s: ray state field `%s` is never read by a stage" % (k, names[f]))
        fsz = [s for s, _ in sizes]
        for kind in ("init", "first", "generate", "shade", "bounce", "resolve"):
            if kind not in info:
                continue
            reads, exits, _ = info[kind]
            alive_read = kind in ("first", "generate", "bounce") or (kind == "resolve" and guards.get("resolve") is not None)
            rb = sum(fsz[f] for f in reads) + (4 if alive_read else 0)
            wmax = {}
            for b, ek, writes, dirty, surely in exits:
                w = sum(fsz[f] for f in writes)
                wmax[ek] = max(wmax.get(ek, 0), w)
            rows.append("  %-28s read %3d B   write %s" % (kind_of[kind], rb, ", ".join("%s %d B" % (x, wmax[x]) for x in sorted(wmax))))
        rows.insert(0, "  %s: %s bytes (%s)" % (k, " + ".join(str(x) for x in strides), " | ".join(", ".join("%s %s" % nt for nt in structs[g]) for g in groups)))
    return problems, rows, nfields


TREE_DIRS = ("tests/conformance", "tests/regression/kernels", "tests/regression/schedule",
             "examples", "bench/kernels", "lib/yiri-Denoiser")


def rejected_fixtures(root):
    p = os.path.join(root, "tests", "regression", "schedule", "index.json")
    out = set()
    if os.path.isfile(p):
        with open(p, encoding="utf-8") as fh:
            for case in json.load(fh):
                if case.get("code", 0) != 0:
                    out.add(os.path.normcase(os.path.normpath(os.path.join(os.path.dirname(p), case["source"]))))
    return out


def tree_files(yiric, root):
    os.environ["YIRI_LIB"] = os.path.join(root, "lib")
    skip = rejected_fixtures(root)
    out = []
    for d in TREE_DIRS:
        for dp, _, fs in os.walk(os.path.join(root, d)):
            for f in fs:
                if not f.endswith(".yiri"):
                    continue
                p = os.path.join(dp, f)
                if os.path.normcase(os.path.normpath(p)) in skip:
                    continue
                with open(p, encoding="utf-8") as fh:
                    t = fh.read()
                if not re.search(r"(?m)^\s*@wavefront\(", t) or re.search(r"(?m)^[ \t]*module[ \t]+\w+[ \t]*;", t):
                    continue
                if run([yiric, p, "--check"])[0] == 0:
                    out.append(p)
    return sorted(out)


def main():
    argv = sys.argv[1:]
    tree = None
    need = 0
    while len(argv) >= 2 and argv[0] in ("--tree", "--min"):
        if argv[0] == "--tree":
            tree = argv[1]
        if argv[0] == "--min":
            need = int(argv[1])
        argv = argv[2:]
    if len(argv) < 1 or (tree is None and len(argv) < 2):
        print(__doc__)
        return 2
    yiric = argv[0]
    paths = argv[1:]
    if tree is not None:
        paths = paths + tree_files(yiric, tree)
    if len(paths) < need:
        print("tir-wave-selfcheck: only %d wavefront file(s), baseline %d -- kernels left the check" % (len(paths), need))
        return 1
    bad = 0
    with tempfile.TemporaryDirectory() as tmp:
        for path in paths:
            res = check_live(yiric, path, tmp)
            if isinstance(res, list):
                print("FAIL %s [live]: %s" % (path, "; ".join(res)))
                bad += 1
                continue
            problems, rows, nf = res
            if problems:
                bad += 1
                print("FAIL %s [live]" % path)
                for p in problems:
                    print("  " + p)
            else:
                print("ok   %s [live] (%d state fields)" % (path, nf))
                for r in rows:
                    print(r)
    print("tir-wave-selfcheck: %d file(s), %d check(s) failed" % (len(paths), bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
