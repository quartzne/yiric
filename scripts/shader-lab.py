"""Make a folder that measures the speed of the generated shaders on the card of another computer.

    python scripts/shader-lab.py OUT [--yiric build/yiric.exe] [--lab build/yiri_shader_lab.exe] [--dxc DXC]

OUT receives the program, the shaders, the scripts and run.cmd. Copy the folder to the other computer and start run.cmd there (3 to 6 minutes for each
card). It writes results-<computer>.txt next to itself. The other computer needs nothing but its graphics driver, and no window opens.

Compared are `old` (the passes switched off with YIRI_OPT_SKIP), `new` (the default) and `hand` (the HLSL written by hand in bench/kernels/control).
The outputs are compared bit for bit. `yiri_shader_lab --help` explains the scripts and how to read the results.
  1-rays      ray flags (tir_opt_ray.yiri): the kernels of the benchmark, shadow rays, nearest hits and ambient light
  2-ties      a scene in which every triangle exists twice: which of two triangles at the same distance stays? A difference here is an answer, not an error
  3-filters   flattened loops over neighbours (tir_opt_flat.yiri): number of taps x work for each tap; `all` is ordinary data, `none` rejects every tap
  4-chain     the GI tracer, ReSTIR and the denoiser in the Cornell box (1280x720); left out if the kernels of the tracer are not in the source tree
  5-lists     loops that read the numbers of their neighbours from a buffer (particles, meshes); the last word says how full the lists are
A line that says "words differ" can mean that the driver has fused multiplications and additions differently, which the default allows. The lines whose names
end in -nc are compiled with --fp-contract off and have to be equal.
"""
from pathlib import Path
import argparse
import json
import math
import os
import shutil
import struct
import subprocess

ROOT = Path(__file__).resolve().parents[1]

RAY = {
    'shadow': ('buffer<uint>', '''    let q = ray_query();
    q.trace(scene, flags: 0u, mask: 0xFFu, ray_make(origins[i].xyz, 0.001, dirs[i].xyz, 1000.0));
    while q.proceed() { if q.candidate_is_nonopaque_triangle() { q.commit_candidate(); } }
    res[i] = q.committed() ? 0u : 1u;
'''),
    'closest': ('buffer<float4>', '''    let q = ray_query();
    q.trace(scene, flags: 0u, mask: 0xFFu, ray_make(origins[i].xyz, 0.001, dirs[i].xyz, 1000.0));
    while q.proceed() { if q.candidate_is_nonopaque_triangle() { q.commit_candidate(); } }
    res[i] = float4(-1.0, 0.0, 0.0, 0.0);
    if q.committed() {
        let h = q.committed_hit();
        res[i] = float4(h.t, h.bary.x, h.bary.y, float(h.primitive));
    }
'''),
    'ambient': ('buffer<float>', '''    let open = 0.0;
    for (let k = 0u; k < 8u; k += 1u) {
        let z = rand01(i * 16u + k * 2u) * 2.0 - 1.0;
        let a = rand01(i * 16u + k * 2u + 1u) * 6.2831853;
        let r = sqrt(max(1.0 - z * z, 0.0));
        let q = ray_query();
        q.trace(scene, flags: 0u, mask: 0xFFu, ray_make(origins[i].xyz, 0.001, float3(r * cos(a), z, r * sin(a)), 3.0));
        while q.proceed() { if q.candidate_is_nonopaque_triangle() { q.commit_candidate(); } }
        if !q.committed() { open += 1.0; }
    }
    res[i] = open / 8.0;
'''),
}
RAY_SRC = '''resource scene: accel;
resource origins: buffer<float4>;
resource dirs: buffer<float4>;
resource res: %s;

fn hash_u32(x: uint) -> uint {
    let s = x * 747796405u + 2891336453u;
    let w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}
fn rand01(seed: uint) -> float { return float(hash_u32(seed) & 0x00FFFFFFu) / 16777216.0; }

@kernel
@numthreads(64, 1, 1)
fn %s(@dispatch_id id: uint3) {
    let i = id.x;
%s}
'''

WEIGHT = {
    'light': '            let k = 1.0;\n',
    'heavy': '            let k = pow(max(dot(gt.xyz, g.xyz), 0.0), 8.0) * exp(0.0 - abs(gt.w - g.w) * 3.0);\n'
             '            if k < 0.001 { continue; }\n',
    'most': '            let k = pow(max(dot(gt.xyz, g.xyz), 0.0), 8.0) * exp(0.0 - abs(gt.w - g.w) * 3.0);\n'
            '            k = k * pow(max(dot(gt.xyz, c.xyz) * 1.5, 0.01), 0.1) * exp(0.0 - abs(gt.x - c.y) * 0.1);\n'
            '            k = k * pow(max(dot(gt.xyz, c.xyz) * 2.5, 0.01), 0.2) * exp(0.0 - abs(gt.x - c.y) * 0.2);\n'
            '            if k < 0.001 { continue; }\n',
}
FILTER_SRC = '''struct Params { w: uint, h: uint, step: int, thr: float }

resource p: constant<Params>;
resource src_g: buffer<float4>;
resource src_c: buffer<float4>;
resource dst: buffer<float4>;

@kernel
@numthreads(64, 1, 1)
fn flt(@dispatch_id id: uint3) {
    let w = int(p.w);
    let h = int(p.h);
    let i = id.x;
    let x = int(i %% p.w);
    let y = int(i / p.w);
    let g = src_g[i];
    let c = src_c[i];
    let s = c.xyz;
    let sw = 1.0;
    for (let row = 0; row < %d; row++) {
        for (let n = 0; n < %d; n++) {
            let px = x + (%s) * p.step;
            let py = y + (%s) * p.step;
            if px < 0 || py < 0 || px >= w || py >= h { continue; }
            let j = uint(py * w + px);
            let gt = src_g[j];
            if abs(gt.w - g.w) > p.thr { continue; }
%s            let ct = %s;
            s += ct.xyz * k;
            sw += k;
        }
    }
    dst[i] = float4(s.x / sw, s.y / sw, s.z / sw, 1.0);
}
'''
FILTERS = [('3x3', 3, 3, 'heavy', 2), ('5x5', 5, 5, 'light', 2), ('5x5', 5, 5, 'heavy', 2), ('5x5', 5, 5, 'most', 2), ('7x7', 7, 7, 'heavy', 2),
           ('8', 1, 8, 'heavy', 2), ('16', 1, 16, 'light', 2), ('16', 1, 16, 'heavy', 2), ('16', 1, 16, 'most', 2), ('32', 1, 32, 'heavy', 2),
           ('5x5', 5, 5, 'light', 1), ('16', 1, 16, 'light', 1)]

LIST_SRC = '''struct Params { fill: uint }

resource p: constant<Params>;
resource pos: buffer<float4>;
resource nbr: buffer<uint>;
resource dst: buffer<float4>;

@kernel
@numthreads(64, 1, 1)
fn lst(@dispatch_id id: uint3) {
    let i = id.x;
    let me = pos[i];
    let s = float3(0.0);
    let n = 0.0;
    for (let k = 0u; k < %du; k += 1u) {
        let h = nbr[i * %du + k];
        if h >= p.fill { continue; }
        let j = (i + h) & 262143u;
        let d = pos[j].xyz - me.xyz;
%s        s += d * w;
        n += w;
    }
    dst[i] = float4(s / max(n, 0.001), n);
}
'''
LISTS = [('12-light', 12, '        let w = 1.0;\n'), ('32-light', 32, '        let w = 1.0;\n'),
         ('32-heavy', 32, '        let w = exp(0.0 - dot(d, d)) / (length(d) + 0.1);\n'),
         ('32-cut', 32, '        let r = dot(d, d);\n        if r >= 2.0 { continue; }\n        let w = (2.0 - r) * (2.0 - r) * pos[j].w;\n')]

W, H = 1280, 720


class Bundle:
    def __init__(self, args):
        self.out = Path(args.out).resolve()
        self.yiric, self.dxc = str(Path(args.yiric).resolve()), args.dxc
        self.count = 0
        self.parts = []
        (self.out / 'shaders').mkdir(parents=True, exist_ok=True)
        (self.out / 'data').mkdir(exist_ok=True)
        shutil.copy(args.lab, self.out / 'yiri_shader_lab.exe')

    def run(self, cmd, env=None):
        r = subprocess.run(cmd, capture_output=True, env=dict(os.environ, YIRI_LIB=str(ROOT / 'lib'), YIRI_DXC=self.dxc, **(env or {})))
        if r.returncode:
            raise SystemExit('%s\n%s' % (' '.join(map(str, cmd)), (r.stdout + r.stderr).decode('utf-8', 'replace')))

    def compile(self, name, src, extra=()):
        man = None
        for which, env in (('old', {'YIRI_OPT_SKIP': 'flatten,ray-flags'}), ('new', {})):
            for target in ('spirv', 'dxil'):
                pfx = self.out / 'shaders' / ('%s-%s' % (name, which))
                self.run([self.yiric, str(src), '--target', target, '--schedule', 'megakernel', '-o', str(pfx), *extra], env)
                man = json.loads(Path(str(pfx) + '.yiri.json').read_text(encoding='utf-8'))
                os.remove(str(pfx) + '.yiri.json')
                self.count += 1
        k = man['kernels'][0]
        return k['name'], [(b['slot'], b['name'], b['kind']) for b in k['bindings']]

    def text(self, name, text, extra=()):
        src = self.out / 'shaders' / (name + '.yiri')
        src.write_text(text, encoding='utf-8', newline='\n')
        return self.compile(name, src, extra)

    def hand(self, name, src, entry):
        for ext, flags in (('spv', ['-spirv', '-fspv-target-env=vulkan1.3']), ('dxil', [])):
            self.run([self.dxc, str(src), '-T', 'cs_6_5', '-E', entry, '-HV', '2021', *flags, '-Fo', str(self.out / 'shaders' / ('%s-hand.%s.%s' % (name, entry, ext)))])

    def script(self, name, lines):
        self.parts.append(name)
        for api, ext in (('vk', 'spv'), ('dx12', 'dxil')):
            o = []
            for line in lines:
                if line.startswith(('time ', 'check ')):
                    head, what = line.split('{')
                    kernel, entry, which = what.rstrip('}').split(':')
                    line = head + ' '.join('%s=shaders/%s-%s.%s.%s' % (w, kernel, w, entry, ext) for w in which.split(','))
                elif line.startswith('dispatch {'):
                    kernel, entry, rest = line[len('dispatch {'):].split(':')
                    line = 'dispatch shaders/%s-new.%s.%s%s' % (kernel, entry, ext, rest.lstrip('}'))
                o.append(line)
            (self.out / ('%s-%s.txt' % (name, api))).write_text('\n'.join(o) + '\n', encoding='utf-8', newline='\n')


def rays(b):
    kernels = ROOT / 'bench' / 'kernels'
    for k, entry in (('visibility', 'trace_visibility'), ('reflect_gi', 'trace_gi'), ('path_trace', 'path_trace')):
        b.compile(k, kernels / (k + ('_wavefront.yiri' if k == 'path_trace' else '.yiri')))
        b.hand(k, kernels / 'control' / (k + '_control.hlsl'), entry)
    for k, (ty, body) in RAY.items():
        b.text(k, RAY_SRC % (ty, k, body))
    b.text('closest-nc', RAY_SRC % (RAY['closest'][0], 'closest', RAY['closest'][1]), ['--fp-contract', 'off'])
    scene = ['accel  grid grid 128 0.25', 'accel  room room 300', 'accel  soft room 300 nonopaque', 'buffer up 16777216 rays 24', 'buffer org 16777216 frand4 -9 9 0',
             'buffer dir 16777216 dirs', 'buffer mat 4194304 mod 8', 'buffer out 16777216 zero']
    sets, times = [], []
    for s, rays_from in (('grid', 'up'), ('room', 'org'), ('soft', 'org')):
        sets += ['set a_%s 0=%s 1=%s 2=out' % (s, s, rays_from), 'set b_%s 0=%s 1=%s 2=out 3=mat' % (s, s, rays_from), 'set c_%s 0=%s 1=%s 2=dir 3=out' % (s, s, rays_from)]
        times += ['time visibility-%s a_%s 16384 1 1 {visibility:trace_visibility:hand,old,new}' % (s, s), 'time reflect_gi-%s a_%s 16384 1 1 {reflect_gi:trace_gi:hand,old,new}' % (s, s),
                  'time path_trace-%s b_%s 16384 1 1 {path_trace:path_trace:hand,old,new}' % (s, s)]
        if s != 'grid':
            times += ['time %s-%s c_%s 16384 1 1 {%s:%s:old,new}' % (k, s, s, k, k) for k in RAY]
    b.script('1-rays', scene + sets + times)
    b.script('2-ties', ['accel  hard twin 300', 'accel  soft twin 300 nonopaque'] + [l for l in scene if ' org ' in l or ' dir ' in l or ' out ' in l] +
             ['set hard 0=hard 1=org 2=dir 3=out', 'set soft 0=soft 1=org 2=dir 3=out', 'check ties-opaque hard 16384 1 1 {closest-nc:closest:old,new}',
              'check ties-nonopaque soft 16384 1 1 {closest-nc:closest:old,new}'])


def filters(b):
    size, groups = W * H * 16, W * H // 64
    thr = lambda x: struct.unpack('<I', struct.pack('<f', x))[0]
    lines = ['buffer g %d frand4 -1 1 1' % size, 'buffer c %d rand 0 4' % size, 'buffer d %d zero' % size,
             'uniform u_all 16 uints %d %d 1 %d' % (W, H, thr(10.0)), 'uniform u_none 16 uints %d %d 1 %d' % (W, H, thr(-1.0)),
             'set all 0=u_all 1=g 2=c 3=d', 'set none 0=u_none 1=g 2=c 3=d']
    for shape, rows, taps, weight, loads in FILTERS:
        dx, dy = ('n - %d' % (taps // 2), 'row - %d' % (rows // 2)) if rows > 1 else ('(n & 7) - 3', '(n >> 3) - 1')
        text = FILTER_SRC % (rows, taps, dx, dy, WEIGHT[weight], 'src_c[j]' if loads == 2 else 'gt')
        name = 'f%s-%s%s' % (shape, weight, '' if loads == 2 else '-one')
        b.text(name, text)
        b.text(name + '-nc', text, ['--fp-contract', 'off'])
        lines += ['time %s-%s %s %d 1 1 {%s:flt:old,new}' % (name, s, s, groups, name) for s in ('all', 'none')]
        lines += ['check %s-nc all %d 1 1 {%s-nc:flt:old,new}' % (name, groups, name)]
    b.script('3-filters', lines)


def lists(b):
    n = 262144
    lines = ['buffer pos %d frand4 -1 1 1' % (n * 16), 'buffer nbr %d hash 512' % (n * 32 * 4), 'buffer dst %d zero' % (n * 16)]
    for fill, limit in (('all', 512), ('half', 256), ('few', 64)):
        lines += ['uniform u_%s 16 uints %d 0 0 0' % (fill, limit), 'set %s 0=u_%s 1=pos 2=nbr 3=dst' % (fill, fill)]
    for name, slots, tap in LISTS:
        b.text('l' + name, LIST_SRC % (slots, slots, tap))
        lines += ['time l%s-%s %s %d 1 1 {l%s:lst:old,new}' % (name, fill, fill, n // 64, name) for fill in ('all', 'half', 'few')]
    b.script('5-lists', lines)

def box(c, h, mat):
    v, n, ix = [], [], []
    for a in range(3):
        for s in (1, -1):
            nn = [0.0] * 3
            nn[a] = float(s)
            ai, bi = [(1, 2), (2, 0), (0, 1)][a][::s]
            b0 = len(v)
            for su, sv in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                p = [c[k] + nn[k] * h[a] for k in range(3)]
                p[ai] += su * h[ai]
                p[bi] += sv * h[bi]
                v.append(p)
                n.append(nn)
            ix += [b0 + k for k in (0, 1, 2, 0, 2, 3)]
    return v, n, ix, mat


def sphere(c, r, radial, rings, mat):
    v, n, ix = [], [], []
    for j in range(rings + 2):
        w, y = math.sin(math.pi * j / (rings + 1)), r * math.cos(math.pi * j / (rings + 1))
        for i in range(radial + 1):
            u = 2 * math.pi * i / radial
            p = [math.sin(u) * r * w, y, math.cos(u) * r * w]
            l = math.sqrt(sum(q * q for q in p))
            if i > 0 and j > 0:
                d = len(v)
                e = d - radial - 1
                ix += [e - 1, d - 1, e, e, d - 1, d]
            v.append([c[k] + p[k] for k in range(3)])
            n.append([q / l for q in p])
    return v, n, ix, mat


def cornell(b):
    white, light = (0.73, 0.72, 0.70, 1, 0, 0, 0, 0), (0.05, 0.05, 0.05, 1, 7.0, 6.44, 5.46, 0)
    parts = [box((0, 0, 0), (5, 0.05, 6), white), box((0, 7, 0), (5, 0.05, 6), white), box((0, 3.5, -6), (5, 3.5, 0.05), white), box((0, 3.5, 6), (5, 3.5, 0.05), white),
             box((-5, 3.5, 0), (0.05, 3.5, 6), (0.68, 0.09, 0.07, 1, 0, 0, 0, 0)), box((5, 3.5, 0), (0.05, 3.5, 6), (0.10, 0.52, 0.12, 1, 0, 0, 0, 0)),
             box((0, 6.9, -1), (2.8, 0.05, 2.4), light), sphere((-2.1, 1.25, -2.2), 1.25, 48, 24, (0.94, 0.95, 0.97, 0.02, 0, 0, 0, 1)),
             sphere((2.1, 1.25, -0.4), 1.25, 48, 24, (0.92, 0.76, 0.42, 0.28, 0, 0, 0, 1)), box((-2.4, 1.7, -4.6), (0.85, 1.7, 0.85), white)]
    v, n, ix, mats, tri, emit = [], [], [], [], [], []
    for part, (pv, pn, pi, mat) in enumerate(parts):
        if mat[4] > 0:
            emit += range(len(ix) // 3, (len(ix) + len(pi)) // 3)
        ix += [len(v) + k for k in pi]
        v += pv
        n += pn
        mats += mat
        tri += [part] * (len(pi) // 3)
    flat = lambda rows, pad: [q for r in rows for q in r + [0.0] * pad]
    files = {'verts3': ('f', flat(v, 0)), 'verts': ('f', flat(v, 1)), 'normals': ('f', flat(n, 1)), 'indices': ('I', ix), 'materials': ('f', mats), 'tri_material': ('I', tri), 'emissive': ('I', emit)}
    for name, (fmt, d) in files.items():
        (b.out / 'data' / (name + '.bin')).write_bytes(struct.pack('<%d%s' % (len(d), fmt), *d))
    shutil.copy(ROOT / 'spike' / 'godot-view' / 'bluenoise64.f32', b.out / 'data' / 'bluenoise.bin')
    return len(emit)


def camera(frame, sample, tuning, emitters):
    def pose(n):
        yaw = 0.35 + 0.004 * max(n, 0)
        cy, sy = math.cos(yaw), math.sin(yaw)
        return [0.2 * math.sin(yaw * 2), 3.6, 4.2], [-sy, 0, -cy], [cy, 0, -sy], [0, 1, 0]
    a, p = pose(frame), pose(frame - 1)
    tan, flags = math.tan(math.radians(37.5)), 1 | 2 | 4 | 8 | 16 | 512 | 4194304 | 8388608
    q = a[0] + [1.0] + a[1] + [sample] + a[2] + [0] + a[3] + [0] + [W, H, tan, frame] + p[0] + [1.0] + p[1] + [0] + p[2] + [0] + p[3] + [0] + [W, H, tan, flags] + [4.0, emitters, 0, 0] + tuning
    return ' '.join('%.9g' % x for x in q)


ALIAS = {'in_radiance': 'raw_out', 'in_position': 'sgeo', 'in_normal': 'snrm', 'in_surface': 'sprim', 'in_albedo': 'rkd', 'in_view': 'sdir'}


def resource(name, kind, cam, now):
    if kind == 'accel':
        return 'scene'
    if kind == 'constant':
        return cam
    if kind == 'push':
        return 'push'
    if name.startswith('hist_'):
        return '%s_%d' % (name.replace('_read', '').replace('_write', ''), 1 - now if name.endswith('_read') else now)
    if name in ('geo_a', 'geo_b', 'tr_a', 'tr_b', 'tr_c', 'tr_d'):
        return '%s_%d' % (name, now)
    if name in ('pgeo_a', 'pgeo_b', 'ptr_a', 'ptr_b', 'ptr_c', 'ptr_d'):
        return '%s_%d' % (name[1:], 1 - now)
    if name in ('in_a', 'in_b', 'in_c'):
        return 'tr_%s_%d' % (name[-1], now)
    if name in ('out_a', 'out_b', 'out_c', 's_a', 's_b', 's_c'):
        return 'sr_' + name[-1]
    return ALIAS.get(name, name)


def chain(b, frames=12):
    emitters = cornell(b)
    gi, dn = ROOT / 'spike' / 'godot-view', ROOT / 'lib' / 'yiri-Denoiser'
    steps = [('gi', gi, 'cam_%d' % j, '') for j in range(4)] + [('rs_temporal', gi, 'cam_0', ''), ('rs_spatial', gi, 'cam_0', ''), ('rs_resolve', gi, 'cam_0', '')]
    steps += [('dn_temporal', dn, 'dn_0', ''), ('dn_variance', dn, 'dn_0', '')]
    steps += [('dn_atrous_b' if k % 2 == 0 else 'dn_atrous_a', dn, 'dn_%d' % (1 << k), '-%d' % (1 << k)) for k in range(5)] + [('dn_resolve', dn, 'dn_0', ''), ('dn_stabilize', dn, 'dn_0', '')]
    info = {k: b.compile(k, d / (k + '.yiri')) for k, d in {s[0]: s[1] for s in steps}.items()}
    word = lambda x: '%08x' % struct.unpack('<I', struct.pack('<f', x))[0]
    push = {'rs_temporal': '%s %s 4 0' % (word(5.0), word(10.0)), 'rs_spatial': '4 %s 0 %s 0' % (word(24.0 * H / 400.0), word(10.0))}
    cams = {'cam_%d' % j: (j, [0, 192.0, 1.0, 0.0]) for j in range(4)}
    cams.update({'dn_%d' % s: (0, [s, 1 if s == 1 else 0, 0, 0]) for s in (0, 1, 2, 4, 8, 16)})
    fixed = ('verts', 'normals', 'indices', 'materials', 'tri_material', 'emissive', 'bluenoise')
    lines = ['accel scene mesh data/verts3.bin data/indices.bin'] + ['buffer %s %d file data/%s.bin' % (n, (b.out / 'data' / (n + '.bin')).stat().st_size, n) for n in fixed]
    lines += ['uniform %s 192 floats %s' % (c, camera(0, s, t, emitters)) for c, (s, t) in cams.items()]
    sets, made = [], []
    for now in (0, 1):
        for i, (k, _, cam, _) in enumerate(steps):
            bind = [(slot, resource(n, kind, cam, now), kind) for slot, n, kind in info[k][1]]
            made += [r for _, r, kind in bind if kind == 'buffer' and r not in fixed and r not in made]
            sets.append('set s%d_%d %s' % (i, now, ' '.join('%d=%s' % (slot, r) for slot, r, _ in bind)))
    lines += ['buffer %s %d zero' % (r, W * H * 16) for r in made] + sets
    for f in range(frames):
        lines += ['fill %s floats %s' % (c, camera(f, s, t, emitters)) for c, (s, t) in cams.items()]
        for i, (k, _, cam, tag) in enumerate(steps):
            if k in push:
                lines.append('push ' + push[k])
            if f == frames - 1 and cam not in ('cam_2', 'cam_3'):
                lines.append('time %s%s s%d_%d %d 1 1 {%s:%s:old,new}' % (k, '-more' if cam == 'cam_1' else tag, i, f & 1, W * H // 64, k, info[k][0]))
            lines.append('dispatch {%s:%s:} s%d_%d %d 1 1' % (k, info[k][0], i, f & 1, W * H // 64))
    b.script('4-chain', lines)


RUN = '''@echo off
rem measures old and new shaders on this computer's graphics card; no window opens, nothing is installed
cd /d "%~dp0"
set OUT=results-%COMPUTERNAME%.txt
set LAB="%~dp0yiri_shader_lab.exe"
echo yiri shader lab > "%OUT%"
for %%S in (@PARTS@) do (
  for %%A in (vk dx12) do (
    echo %%S %%A
    echo ==== %%S-%%A >> "%OUT%"
    if %%A==vk (%LAB% run --budget 800 %%S-%%A.txt >> "%OUT%" 2>&1) else (%LAB% run --dx12 --budget 800 %%S-%%A.txt >> "%OUT%" 2>&1)
  )
)
echo ==== stats >> "%OUT%"
%LAB% stats shaders.lst >> "%OUT%" 2>&1
echo done: %OUT%
'''


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('out')
    ap.add_argument('--yiric', default=str(ROOT / 'build' / 'yiric.exe'))
    ap.add_argument('--lab', default=str(ROOT / 'build' / 'yiri_shader_lab.exe'))
    ap.add_argument('--dxc', default=os.environ.get('YIRI_DXC') or os.path.join(os.environ.get('VULKAN_SDK', ''), 'Bin', 'dxc.exe'))
    b = Bundle(ap.parse_args())
    rays(b)
    filters(b)
    if (ROOT / 'spike' / 'godot-view' / 'gi.yiri').is_file():
        chain(b)
    else:
        print('4-chain is left out: the kernels of the GI tracer are not part of this source tree')
    lists(b)
    (b.out / 'shaders.lst').write_text(''.join('shaders/%s\n' % p.name for p in sorted((b.out / 'shaders').glob('*.spv'))), encoding='utf-8', newline='\n')
    (b.out / 'run.cmd').write_text(RUN.replace('@PARTS@', ' '.join(b.parts)), encoding='ascii', newline='\r\n')
    print('%d shaders in %s' % (b.count, b.out))


if __name__ == '__main__':
    main()
