# Writing yiri kernels

This is for a coding agent that has to write or change a `.yiri` kernel and has never seen the language. Every code block that contains `@kernel`
compiles as it stands; blocks with a `// ...` line are fragments. Quoted messages are what `yiric` prints, with `…` where a name or the rest of the
sentence was cut.

yiri looks like HLSL written with `fn` and `let`. Do not rely on that: a real number never becomes an integer by itself (section 6), and section 13
lists programs that compile and mean something else than they would in HLSL. Read both before you write arithmetic with pixel coordinates.

The full reference is [docs/en/language.md](../en/language.md). What an engine does with the result is in
[docs/en/host-contract.md](../en/host-contract.md).

## 1. The smallest kernel, and how to check it

```yiri
resource scene: accel;
resource origins: buffer<float4>;
resource visibility: buffer<uint>;

@kernel
@numthreads(64, 1, 1)
fn trace_visibility(@dispatch_id dtid: uint3) {
    if dtid.x >= origins.len() {
        return;
    }
    let origin = origins[dtid.x].xyz;

    let q = ray_query();
    q.trace(scene, flags: 0u, mask: 0xFFu, ray_make(origin, 0.001, float3(0.0, 1.0, 0.0), 1000.0));
    while q.proceed() {
        if q.candidate_is_nonopaque_triangle() {
            q.commit_candidate();
        }
    }

    visibility[dtid.x] = q.committed() ? 0u : 1u;
}
```

`yiric visibility.yiri -o out/visibility` writes `out/visibility.trace_visibility.spv` (one file per entry) and the manifest
`out/visibility.yiri.json`, which tells the host the stages and bindings. In a checkout of this repository the compiler is `build/yiric` after a
build, and output belongs below `build/`, which git ignores.

| command | what it proves |
|---|---|
| `yiric k.yiri -o out/k --deny-warnings` | the whole compiler accepts it. **Use this as your gate** |
| `yiric k.yiri --check --deny-warnings` | the same errors and warnings as above, without writing files. With `--target dxil` also what D3D12 refuses, without dxc. Of a library (no `@kernel`) only the syntax and the types |
| `yiric k.yiri -o out/k --target dxil` | D3D12 takes it (section 4), and dxc accepts it. Needs dxc |
| `yiric k.yiri -o out/k --schedule megakernel` | a `@wavefront` kernel also compiles as one shader (section 9) |
| `spirv-val --target-env vulkan1.3 out/k.<entry>.spv` | the SPIR-V is valid |

`yiric` exits with 0 on success, 1 when it refuses the source, 2 when the command line is wrong or does not fit the file. `--diag-json` adds one JSON
object per positioned diagnostic on stderr.

## 2. The syntax in one file

```yiri
const STEPS = 4;
const SCALE: float = 2.0;
const WEIGHTS = float[3](0.25, 0.5, 0.25);
const MODE_SWAP = 1;

struct Cell {
    color: float3,
    count: uint,
    samples: float[4],
}

resource source: texture2d<float4>;
resource target: rwtexture2d<float4>;
resource cells: buffer<Cell>;

fn luminance(c: float3) -> float {
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

fn accumulate(inout cell: Cell, c: float3) {
    cell.samples[cell.count % 4u] = luminance(c);
    cell.color += c;
    cell.count += 1u;
}

fn classify(v: float) -> int {
    if v < 0.1 {
        return 0;
    } else if v < 0.9 {
        return MODE_SWAP;
    }
    return 2;
}

@kernel
@numthreads(8, 8, 1)
fn tour(@dispatch_id pixel: uint3, @group_index lane: uint) {
    let size = target.size();
    if pixel.x >= size.x || pixel.y >= size.y {
        return;
    }

    let last = int2(size) - 1;
    let cell: Cell;
    let sum = float3(0.0);
    for (let i = 0; i < 3; i++) {
        let p = clamp(int2(pixel.xy) + int2(i - 1, 0), int2(0, 0), last);
        let c = source.load(p).rgb;
        if luminance(c) <= 0.0 {
            continue;
        }
        sum += c * WEIGHTS[i];
        accumulate(cell, c);
    }

    let x = luminance(sum);
    let steps = 0;
    while x > 1.0 && steps < STEPS {
        x *= 0.5;
        steps += 1;
    }
    do {
        x = x * SCALE;
        steps -= 1;
    } while steps > 0;

    switch classify(x) {
        case 0:
            sum = float3(0.0);
            break;
        case MODE_SWAP:
        case 2:
            sum.xy = sum.yx;
            break;
        default:
            break;
    }

    let tint = lane % 2u == 0u ? float3(1.0) : float3(0.9, 0.9, 1.0);
    cells[pixel.y * size.x + pixel.x] = cell;
    target[pixel.xy] = float4(sum * tint, 1.0);
}
```

Rules of form:

- Statements end in `;`. Bodies always have braces. There is no bare `{ … }` block. Parentheses around a condition are optional.
- A struct has commas between fields (a trailing one is fine) and no `;` after the closing brace. It cannot have the name of a built-in type
  (`float3`, `sampler`, `accel` …); `ray`, `hit` and `buffer` get a warning.
- `for` needs `let name = …`, a condition and one increment. All three must be there. The variable ends with the loop.
- `++` and `--` are statements, before or after the operand. They are not expressions; neither is `=`.
- Every `let` can be assigned again. There is no `var` or `mut`. `let x: T;` without a value is zero, each time the statement runs.
- A name may be declared once per block. An inner block may hide it, and the body of a function may declare the name of a parameter again.
- `const` works at module level, outside of functions, and inside functions. The names in the initializer of a module-level `const` are those of the
  module, never locals of the place where it is used. An `enum` has no effect in a kernel file: write a `const` for each value. At module level there
  is nothing else that holds a value: no global variables, no `groupshared`.
- Items of a file may come in any order. A function can be called above its definition.
- `else if`, `break`, `continue`, `return` work as in C. `switch` differs, see section 5.
- Comments are `// …` and `/* … */`; block comments do not nest.
- Identifiers are ASCII: `[A-Za-z_][A-Za-z0-9_]*`. Do not name anything `t` plus digits (`t0`, `t1`), textures included: the compiler reserves them.
  Avoid names that start with `yiri_`.
- Keywords, not usable as names:
  `resource struct fn let const if else while for return break continue true false inout module import enum switch case default do`.
- Literals: `42` is `int`, `42u` and `0xFFu` are `uint`, `1.0`, `1e-3`, `1.0f` are `float`. Suffixes are lower case. `1.` and `.5` are errors.

## 3. Types

| kind | types | notes |
|---|---|---|
| scalar | `bool` `int` `uint` `float` `half` | 32 bits, `half` 16. There is no 8, 16 or 64-bit integer and no `double` |
| vector | `float2..4` `int2..4` `uint2..4` | no vectors of `bool` or `half` |
| matrix | `float3x3` `float4x4` | no constructor, no element access, no matrix × vector. `+ - * /` between two of one type work component by component: `*` is not a matrix product. Pass rows as `float4` fields instead |
| array | `T[N]` | `N` is an integer literal, not a name. Elements: scalar, vector, matrix, struct, `ray`, `hit`. No arrays of arrays |
| struct | `struct S { … }` | by value; may nest |
| ray tracing | `ray` `hit` `ray_query` | section 8 |
| resource | section 4 | only as `resource` declarations |

**Constructors.** `bool(x)` `int(x)` `uint(x)` `float(x)`; `float3(x)` repeats a scalar; `float3(a, b, c)` and `float4(v3, 1.0)` join components whose
number must add up; `float3(v4)` and `float(v3)` drop the last components; `uint2(v2)` converts. A struct is built from all its fields in order:
`Cell(c, 1u, float[4](0.0, 0.0, 0.0, 0.0))`. An array names its type: `float[3](a, b, c)`. There is no C cast `(uint)x`.

**`half`.** There is no `half(x)`. A `half` comes from a `half` buffer, from an integer literal (`let one: half = 1;`), or from passing a number to a
`half` parameter, which converts silently: `fn to_half(x: half) -> half { return x; }`. A buffer that holds `half` has no `stride` in the manifest,
and a `@wavefront` kernel cannot keep a `half` between stages. Use `float` unless the data is 16 bits wide.

**Where a value may change its type by itself:**

| place | accepted besides the same type |
|---|---|
| `let x: T = e;`, `x = e;`, array elements | `int` ↔ `uint`, and an integer **literal** where `T` is `float` or `half` |
| `x += e;` and the like | whatever `x + e` accepts (section 6), if its type may be assigned to `x`. `f += n` works for a `float` `f` and an `int` `n`; `n += f` and `v += 0.5` with `v: uint3` do not |
| `return e;` | `int` ↔ `uint` only. `return 1;` in a function that returns `float` is an error |
| a function argument | any number to any number, but never `float` or `half` to `int` or `uint`: write `f(int(x))`. An `inout` argument is converted in both directions, so an `int` variable does not fit a `float` parameter. Vectors must match exactly |
| a field in a struct constructor, an argument of `ray_make` | any number, but never a real one for an integer; for a vector field also a scalar (it repeats) or a vector of the same size. A field also takes a `bool` for a number and a number for a `bool` |
| `const x: T = e;`, the `let` of a `for` | any number, but never a real one for an integer: write `int(2.5)`; also a scalar or a vector of the same size for a vector. A warning if `e` is not already allowed by the first row |
| a condition of `if`, `while`, `for`, `do`, `?:` | any number: true if not 0 |
| the index of a buffer, an array or a vector | `int` or `uint`: write `buf[uint(x)]` |
| the coordinates of a texture | nothing: exactly the types of section 4 |

`-1` is not a literal but a negation, so `let x: float = -1;` is an error. Write `-1.0`. Where the table does not say so, vectors do not convert by
themselves: from `uint3` to `int3` write `int3(v)`.

**Arrays.** Assignment and value parameters copy the whole array. `a[i]` with a constant out of range is an error; with a run-time index it is clamped
to the last element, for reads and writes, and the same holds for `v[i]` on a vector. Functions cannot return an array: return a struct that holds it,
or fill an `inout` parameter. There is no length query for arrays.

## 4. Resources and other declarations

```yiri
struct Camera {
    eye: float3,
    tan_half_fov: float,
    forward: float3,
    frame: uint,
}

struct Step {
    index: uint,
    scale: float,
    offset: float2,
}

resource scene: accel;
resource counts: buffer<uint>;
resource albedo: texture2d<float4>;
resource ids: texture2d<uint, r16_uint>;
resource image: rwtexture2d<float4, rgba16_float>;
resource fog: texture3d<float4, rgba16_float>;
resource density: rwtexture3d<float, r32_float>;
resource linear_clamp: sampler;
resource camera: constant<Camera>;
resource step_params: push<Step>;

@kernel
@numthreads(8, 8, 1)
fn read_everything(@dispatch_id p: uint3) {
    let uv = (float2(p.xy) + step_params.offset) / float2(image.size());
    let texel = albedo.load(p.xy);
    let filtered = albedo.sample(linear_clamp, uv);
    let volume = fog.sample(linear_clamp, float3(uv, 0.5)) + fog.load(int3(p));
    counts[ids.load(p.xy) % counts.len()] += 1u;
    density[p] = density[p] * step_params.scale + float(camera.frame);
    image[p.xy] = texel + filtered + volume;
}
```

| resource | what you can do | HLSL |
|---|---|---|
| `buffer<T>` | `b[i]` read and write, `b[i].field = …`, `b.len() -> uint` | `RWStructuredBuffer<T>` |
| `texture2d<T>`, `texture2d<T, F>` | `.load(int2 or uint2) -> T`, `.sample(sampler, float2) -> T`, `.size() -> uint2` | `Texture2D<T>` |
| `rwtexture2d<T>`, `rwtexture2d<T, F>` | `t[int2 or uint2]` read and write, `.size() -> uint2` | `RWTexture2D<T>` |
| `texture3d<…>` | `.load(int3 or uint3)`, `.sample(sampler, float3)`, `.size() -> uint3` | `Texture3D<T>` |
| `rwtexture3d<…>` | `t[int3 or uint3]`, `.size() -> uint3` | `RWTexture3D<T>` |
| `sampler` | first argument of `.sample` | `SamplerState` |
| `constant<S>` | read `c.field`. `S` is a struct | `ConstantBuffer<S>` |
| `push<S>` | read `p.field`. One per file, at most 128 bytes, fields are 32-bit scalars and vectors | root constants |
| `accel` | first argument of `q.trace` | `RaytracingAccelerationStructure` |

- `.sample` and `.load` always use mip 0. There is no mip argument, no gradient, no gather, no comparison sampler.
- Sampling filters, so sample only `float` textures. Read integer textures with `.load`.
- A resource is used by its name. It cannot be stored in a `let`, passed to a function (not with `inout` either) or returned. A function reads the
  global name directly.
- `constant<S>` and `push<S>` are read field by field. `let c = camera;` does not compile.
- The order of the `resource` lines is the binding order (slot 0, 1, 2 …). Inserting one in the middle renumbers the rest; append instead.
- A kernel's manifest lists only the resources that the kernel reaches. The slot numbers keep their gaps.
- The format argument fixes the texel type: `r8_unorm` `r16_float` `r16_unorm` `r32_float` → `float`; `r8_uint` `r16_uint` `r32_uint` → `uint`;
  `rg8_unorm` `rg16_float` `rg32_float` → `float2`; `rgba8_unorm` `rgba8_snorm` `rgba16_float` `rgba16_unorm` `rgba16_snorm` `rgba32_float`
  `rgb10a2_unorm` → `float4`. The host must then bind an image of exactly that format.

**Buffer layout** is std430: a 3-component vector is 12 bytes, aligned to 16; a struct is padded to its largest alignment. The manifest gives the size
of an element as `stride`. A `constant<S>` is laid out as std140.

**If the kernel must also run on D3D12**, `--target hlsl` and `--target dxil` refuse (`--check --target dxil` says it without dxc):

- `buffer<float3>`, `buffer<int3>`, `buffer<uint3>`: use `float4`, or put the vector into a struct.
- `float3x3` in a `buffer`: use three `float3` fields.
- a field of a `constant` that HLSL puts elsewhere: a `float3` right after one scalar, a scalar after a struct that does not fill its last 16 bytes.
  Put wide fields first or fill the gap. `Camera` above does this. Structs in a `buffer` need no such care; the compiler pads them.
- an element of a `buffer` above 2048 bytes, `.sample` on an integer texture.
- a kernel that never ends: every way through it leads to a loop such as `while true` without `break` or `return`. An endless loop that only some
  inputs reach is refused by dxc. For SPIR-V both compile without a word and hang the GPU.
- a thread group of more than 1024 threads, or with more than 64 in `z`.
- `sort_buckets` above 255.
- blocks nested more than 256 deep in the HLSL, those of called functions and each `else if` included.

**Kernels.** `@kernel` and `@numthreads(x, y, z)` (three positive integer literals) are required, a return type is not allowed. The parameters are
system values: `@dispatch_id`, `@group_id`, `@group_thread_id` (`uint3`) and `@group_index` (`uint`). They cannot be `inout`. With `y` or `z` above 1
the host dispatches over width × height, otherwise over a ray count. A file may hold several kernels; they share the resources and get one entry each
in the manifest. Their names must differ in more than upper and lower case, because each names a shader file. Do not call a kernel from another
function.

**Functions** return with `-> T`, or nothing. Parameters are copies and can be assigned; `inout x: T` writes back, and the call looks the same:
`f(x)`. An `inout` argument may be a variable, a field, a swizzle, an element of an array or a buffer, a texel of a `rwtexture`. No overloading,
default values, generics, function values or recursion.

**Modules.** `import name;` loads `name.yiri` from the directory of the importing file, then from the directories in `YIRI_LIB`. The names land in the
same global namespace. An imported file may hold `fn`, `struct` and `const`; a `resource` or `@kernel` in it is an error. Its functions may use
resources by name. The main file has to declare them if one of its functions, or the initializer of a module-level `const`, reaches such a function.
A complete pair is in section 14.

## 5. `switch`

- The selector is an `int` or `uint`. A label is an integer literal or the name of a module-level `const` that holds one, with or without a `-` before
  it. No arithmetic. It must fit the type of the selector: no `case -1:` for a `uint`.
- There is no fallthrough. Every case, the last one too, must end in `break;`, `continue;` or `return`, or in an `if`/`else` where both sides do.
  Labels may be stacked: `case 1: case 2:`.
- `break` leaves the `switch`, not the loop around it. To leave the loop, set a flag or return.
- Braces after `case 0:` are a syntax error; the statements follow directly.

## 6. Operators and the type of the result

Precedence as in C, lowest first: `?:`, `||`, `&&`, `|`, `^`, `&`, `== !=`, `< <= > >=`, `<< >>`, `+ -`, `* / %`, unary `- ! ~`. So `(a & 1u) == 0u`
needs its parentheses.

| operands of `+ - * / % & \| ^` | the result is |
|---|---|
| the same type | that type |
| a vector and a scalar | the vector's type. `uint2 + 0.5` is an error |
| two vectors of the same size | the type of the **left** one |
| `float` and another scalar | `float` |
| `int`, `uint`, `half` mixed | the type of the **left** one. `n - h` with an `int` `n` is an error, `1 - h` is `half` |

The operation itself runs in the wider type (`int` < `uint` < `half` < `float`); then the result is converted to the type above. A real number never
becomes an integer by itself: where the type above is an integer and one operand is not, it is an error. **Convert integer vectors first:**
`float2(pixel.xy) + 0.5`.

- `<<` and `>>` have the type of the left operand; the amount counts modulo 32. `>>` keeps the sign of an `int`.
- Integers wrap at 32 bits. `/` truncates toward zero, `%` has the sign of the left operand. Division by zero gives an undefined value. `%` works on
  floats too.
- Comparisons take numbers and give `bool`; `==` also takes two `bool`. Only scalars: `v < w` on vectors does not compile, and there is no `any` or
  `all`.
- `&&`, `||` and `!` need `bool`. `bool` has no arithmetic: write `b ? 1.0 : 0.0`, `float(b)` or `uint(b)`.
- `a && b` and `a || b` skip `b` when `b` calls a function of yours or a method, reads a resource or does an atomic operation, so
  `i < buf.len() && buf[i] > 0.0` is safe. The name of a module-level `const` in `b` counts as its initializer. A wave function in `b` always runs.
  `c ? a : b` **always evaluates both sides**.
- `int` against `uint` compares as `uint`: `-1 < 1u` is false.
- Test for NaN with `isnan(x)`. `x != x` works too, but on D3D12 with `--opt 0` dxc makes it false when the two sides are copies of one value.
- `c ? a : b` has the type of `a`; `b` is converted unless that would cut it, and an integer literal beside a real number is real: `c ? 1 : 0.5` is
  `float`. A `bool` beside a number is an error. The condition is a scalar, or a number vector of the width of `a` and `b`, which then selects per
  component.
- Swizzles use `xyzw` or `rgba`, not mixed, up to 4 letters, also on the left side: `v.xy = v.yx;`.
- An argument may carry a name (`flags: 0u`). It must be the name of the parameter at that place, or it is an error: names do not reorder arguments.
  The names of the built-ins stand in section 7; `trace` has `scene`, `flags`, `mask`, `r`, and `.sample` has `s`, `uv` (`uvw` in 3D). The components
  of a vector, the elements of an array and the `buf[i]` of an atomic have none.

## 7. Built-in functions

This is the whole list. `F` is `float`, `half` or a float vector; `N` is any number or vector.

| function | notes |
|---|---|
| `abs(x: N) -> N` `sign(x: N) -> N` | |
| `min(a: N, b: N) -> N` `max(a: N, b: N) -> N` `clamp(x: N, lo: N, hi: N) -> N` | stay integer for integers |
| `saturate(x: F) -> F` `floor(x: F) -> F` `ceil(x: F) -> F` `frac(x: F) -> F` | |
| `sqrt(x: F) -> F` `rsqrt(x: F) -> F` `exp(x: F) -> F` `exp2(x: F) -> F` `log(x: F) -> F` `log2(x: F) -> F` `pow(x: F, y: F) -> F` | |
| `sin(x: F) -> F` `cos(x: F) -> F` `tan(x: F) -> F` `asin(x: F) -> F` `acos(x: F) -> F` `atan(x: F) -> F` `atan2(y: F, x: F) -> F` | radians |
| `lerp(a: F, b: F, t: F) -> F` | |
| `dot(a: floatK, b: floatK) -> float` `length(v: F) -> float` `normalize(v: F) -> F` | |
| `cross(a: float3, b: float3) -> float3` | 3 components; another width is an error |
| `reflect(i: F, n: F) -> F` | `i` points at the surface, `n` has length 1 |
| `isnan(x: float) -> bool` `isinf(x: float) -> bool` | scalar `float` or `half` |
| `atomic_add(buf[i], v: uint) -> uint` `atomic_min(buf[i], v: uint) -> uint` | `buf` is a `buffer<uint>`; returns the old value |
| `wave_lane() -> uint` `wave_active_sum(x: N) -> N` | lane index and sum over the active lanes of a subgroup |
| `ray_make(origin: float3, tmin: float, dir: float3, tmax: float) -> ray` `ray_query() -> ray_query` | section 8 |

**The result has the type of the first argument.** The other arguments widen to it: `max(v, 0.0)`, `lerp(a3, b3, t)`, `clamp(v, 0.0, 1.0)` work. Put
the vector first: `max(0.0, v)` does not compile. An integer literal in the first place becomes real beside a real number, so `max(0, x)`, `pow(2, x)`
and `lerp(0, 1, t)` are real. Another integer there is an error if the result would be cut: write `sqrt(float(n))`. A `bool` is an error everywhere.

A function or a struct of yours with the name of a built-in wins over it, in imported files too. Give it another name.

Functions that do not exist, and what to write instead:

| HLSL / GLSL | yiri |
|---|---|
| `mix` `fract` `inversesqrt` `atan(y, x)` | `lerp` `frac` `rsqrt` `atan2(y, x)` |
| `step(e, x)` | `x >= e ? 1.0 : 0.0` |
| `smoothstep(a, b, x)` | `let s = saturate((x - a) / (b - a));` then `s * s * (3.0 - 2.0 * s)` |
| `round(x)` `trunc(x)` `rcp(x)` `mad(a, b, c)` `distance(a, b)` | `floor(x + 0.5)` `float(int(x))` `1.0 / x` `a * b + c` `length(a - b)` |
| `fmod(x, y)` | `x % y` |
| `any(v)` `all(v)` | `v.x \|\| v.y`, `v.x && v.y`, with a comparison for each component |
| `mul(M, v)` | `float3(dot(row0.xyz, v), dot(row1.xyz, v), dot(row2.xyz, v))` with the rows as `float4` fields |
| `asuint` `asfloat` `countbits` `firstbitlow` | nothing: there is no bit cast. Hash integers, not floats |
| `InterlockedMax(b[i], v)` | `atomic_min(b[i], ~v)`, and read the maximum as `~b[i]` |
| `ddx` `ddy` | nothing |

## 8. Ray queries

```yiri
// ...
let q = ray_query();
q.trace(scene, flags: 0u, mask: 0xFFu, ray_make(origin, 0.001, dir, 1000.0));
while q.proceed() {
    if q.candidate_is_nonopaque_triangle() {
        q.commit_candidate();
    }
}
if q.committed() {
    let h = q.committed_hit();
    // ...
}
```

Write it in exactly this order. Keep `q` a `let` of the function that traces: no copy, no field, no array element, no parameter, no return value. To
share code, put the whole query into a function that returns what you need. `q.trace` may be called again on the same `q`. The other methods take no
arguments; one is an error.

- `h.t: float`, `h.primitive: uint` (triangle index), `h.instance: uint` (index of the instance, not its custom id), `h.bary: float2` (weights of
  vertices 1 and 2; vertex 0 has `1.0 - h.bary.x - h.bary.y`). There is no normal, material or geometry index: fetch them from your own buffers.
- `flags` are the bits D3D12 and Vulkan share: `1u` treat all as opaque, `2u` treat all as non-opaque, `4u` stop at the first hit (shadow rays), `16u`
  cull back faces, `32u` cull front faces, `64u` skip opaque, `128u` skip non-opaque geometry. Combine with `|`.
- Write the loop in the plain form above and leave `flags` at `0u`. The compiler sees that it accepts every triangle and adds `1u`, and `4u` if you
  read only `q.committed()`. A counter, a `break` or a write in the loop prevents this.
- A candidate has no accessor: inside the loop you cannot read its distance, triangle or barycentrics, so alpha testing cannot be written.
- The fields of a `ray` are `origin`, `tmin`, `dir`, `tmax`. They can be assigned.

## 9. The wavefront schedule

Without `@wavefront` the whole kernel is one shader, a **megakernel**. With it, the compiler cuts the bounce loop into stages and keeps the state of a
ray in buffers between them. The source stays the same; `--schedule megakernel` ignores the annotation. The wavefront schedule pays off when shading
is expensive and neighbouring rays need different code or data; with cheap shading the megakernel is faster. Compile both and measure. Section 14 has
a complete kernel.

```yiri
// ...
@kernel
@numthreads(64, 1, 1)
@wavefront(queue: "hits", sort: "material", sort_buckets: 32)
fn trace_paths(@dispatch_id dtid: uint3) {
    // ...
}
```

| argument | meaning |
|---|---|
| `sort: "none"` (default) | three stages: `<kernel>_init`, `_bounce`, `_resolve`. No queue. `@sort_key` is an error |
| `sort: "material"` | nine stages; hits are sorted by `@sort_key` before shading. Use it when shading is expensive and differs between hits |
| `sort_buckets: N` | 1 to 1024, on D3D12 at most 255, default 8. A key goes to bucket `key % N`. Give the number of different keys. Only with `sort: "material"` |
| `queue: "…"` | a name for the queue. It chooses nothing |
| `capacity: N` | queue size, only with `sort: "material"`. Leave it out: the host then uses the ray count, and planning fails if it is smaller than that |

The kernel must have this shape:

1. `@numthreads(N, 1, 1)`.
2. One bounce loop at the top level of the kernel, best `for (let i = 0; i < N; i += 1)`. The host runs the loop, so the compiler must know the count:
   start, condition and step use only `i` and integer constants (literals, module-level `const`, arithmetic on them), and nothing else writes to `i`.
   `i <= N`, `i != N`, a loop that counts down and `const N = BASE * 2;` are fine. A bound known only at run time, a local variable as the bound and
   `while true` are refused: run to a constant and leave early with `break`. A `while` loop, or an `int` variable with a `uint` bound (`i < 4u`),
   compiles with a warning and may run a different number of rounds than the megakernel.
3. In the loop body exactly one trace, at the top level, or inside one `if` without `else` that ends the body. Trace the bounce ray in the kernel
   itself, not in a function. More rays (shadow rays) are fine in functions, or inside the hit branch.
4. After the trace, the first `if` on the same level must test `q.committed()`, alone or combined with `&&`, `||`, `!`. No `switch` may stand before
   it. With `sort: "none"` the `if` may be missing.
5. With `sort: "material"` the hit branch must start with these two lines, and the key is a `uint`:

```yiri
// ...
let h = q.committed_hit();
@sort_key let material_id = triangle_material[h.primitive];
// ...
```

In the loop, `break` ends the path and the code after the loop still runs for that ray; `continue` ends the round; `return` ends the ray completely.
All three mean the same in the megakernel.

- **A `ray_query` does not survive a stage cut.** Reading `q` after the `@sort_key` line, after the bounce loop or in a later round is an error, and
  so is reading a query from before the loop inside it. The megakernel accepts all of them. Use `h`, or copy what you need into a variable first.
- Everything that is still needed after a cut is stored in memory for every ray. Keep it small: do not carry arrays. Fields of `constant` and `push`,
  `len()` and `size()` cost nothing: every stage reads them again. The state cannot hold a `half`, a struct with a `ray` field, or an array of
  3-component vectors, matrices, `ray` or `hit`.
- The stages skip threads beyond the ray count. The megakernel does not, so keep the check if you compile both.
- No other kernel may have the name of a stage (`<kernel>_init` …), not even in other letter case, and no resource the name of a generated buffer
  (`yiri_<kernel>_state` …).
- The generated buffers and `rounds` in the manifest are the business of the host. Their names and number are not promised: do not build on them.
- Check the manifest: `"schedule": "wavefront"` and the expected `"bounces"`. The plan of the host holds at most 1,048,576 dispatches in all rounds
  together.

## 10. Threads and memory

There are no barriers, no `groupshared` memory and no way to order threads inside a dispatch. A thread sees its own writes; what other threads wrote
is only certain in the next dispatch. The host puts a barrier between dispatches.

- Split "write, then read what others wrote" into two kernels (section 14, `exposure.yiri`).
- `b[0] += 1u;` from several threads loses values: it reads, adds and writes in three steps. Use `atomic_add(b[0], 1u);`.
- Atomics are `atomic_add` and `atomic_min` on `buffer<uint>` elements. Nothing on `int`, `float`, struct fields, textures or local arrays. For a sum
  of floats use fixed point: `uint(x * 1024.0)`, and make sure it cannot overflow.
- Buffer indices are not checked. Compare with `b.len()`. Texel coordinates are not checked either: clamp them against `.size()`.
- The dispatch is rounded up to whole groups, so threads outside the image or the ray count run too. Return early for them.
- `@uniform let n = …;` asks the compiler to warn if the value differs between threads. It changes nothing else.

## 11. Coming from HLSL or GLSL

| you would write | in yiri |
|---|---|
| `float3 v = a;` | `let v = a;` or `let v: float3 = a;` |
| `static const float W[3] = {…};` | `const W = float[3](…);` |
| `void main(uint3 id : SV_DispatchThreadID)` with `[numthreads(8, 8, 1)]` | `@kernel @numthreads(8, 8, 1) fn main_pass(@dispatch_id id: uint3)` |
| `RWStructuredBuffer<T> b : register(u1);` | `resource b: buffer<T>;` The position in the file is the slot |
| `t.Load(int3(p, 0))`, `texelFetch(t, p, 0)` | `t.load(p)` |
| `t.SampleLevel(s, uv, 0)`, `textureLod(t, uv, 0.0)` | `t.sample(s, uv)` |
| `RayDesc r; r.Origin = o; …` | `ray_make(o, tmin, d, tmax)` |
| `RayQuery<RAY_FLAG_NONE> q; q.TraceRayInline(…)` | `let q = ray_query(); q.trace(…)` |
| `out float x`, `inout float x` | `inout x: float` |
| `InterlockedAdd(b[i], 1, old);` | `let old = atomic_add(b[i], 1u);` |
| `#include`, `#define`, `#if` | `import`, `const`, nothing |
| `for (;;)` | `while true` |

## 12. Errors and what they mean

Every mistake in the source is reported as `file:line:col: error: …`, in the imported file if the mistake is there. A line that starts with `yiric:`
has no position: it is about the command line, a missing `@kernel`, names that HLSL reserves, or dxc.

`yiric` checks syntax and types first and generates code only when that finds no error. So fixing the last type error can bring new errors: compile
again until it exits with 0. With `--deny-warnings` a warning fails too; the last rows of the table are warnings. After a syntax error the parser
continues and reports more; fix the first message and compile again.

| message | usual cause | fix |
|---|---|---|
| `expected a declaration`, many times | `void main(…)`, a `let` or `static` outside of functions, `;` after a struct | `fn`, `const`, drop the `;` |
| ``expected `;` `` then `expected expression` | a C declaration, `var x`, a cast `(uint)x`, `1U`, `x = i++` | `let`, `uint(x)`, `1u`, two statements |
| `expected identifier` | a keyword as a name, or a literal like `1.` | rename; `1.0` |
| ``a `for` declares its variable: …`` | `for (i = 0; …)` | `for (let i = 0; …)` |
| ``expected `=`, `+=`, `-=`, another assignment, `++` or `--` in the step of a `for`, …`` | `for (…; …; i + 1)` | `i += 1` |
| ``undefined name `…` `` | a function that does not exist (`step`, `mul`, `round`), `half(x)`, `float3x3(…)`, a missing `resource`, a local name in the initializer of a module-level `const` | section 7; the line below the message says where the `const` is used |
| `type mismatch` | a variable `int` or a negated literal where `float` is expected, a scalar for a vector, `int3` for `uint3`, `const N: int = 2.5;` | convert: `float(n)`, `-1.0`, `float3(s)`, `int(2.5)` |
| `` `…` gives the type of its first argument, `float`, and argument 2 is a `float3`; … ``, `` `?:` has the type of its first arm, `float`, and the second arm is a `float3`; … `` | a scalar as the first argument of a built-in or the first arm of `?:`, with a vector after it | the vector first, or `float3(s)` |
| `… which would cut the fraction; …`, `… would be cut …; …` | a real number where the result or the parameter is an integer: `pixel.xy + 0.5`, `sqrt(n)`, `c ? n : 0.5`, `f(1.5)` | convert first, as the message says |
| `return type mismatch` | `return 0;` in a function that returns `float` | `return 0.0;` |
| `argument type mismatch` | a vector of another type or size | convert it |
| ``argument 2 of `…` is named `…`, not `…`: …`` | names in another order than the parameters, or a wrong name | the declared order, or no names |
| `texture2d.load requires one int2 or uint2 coordinate` | the whole `@dispatch_id` | `t.load(id.xy)` |
| `cannot apply arithmetic to these types` | arithmetic on `bool`, `!` on a number, missing parentheses around `&` | `b ? 1.0 : 0.0`, `x == 0u`, `(a & 1u) == 0u` |
| ``` `&&` and `\|\|` need bool operands ``` | a number used as a condition | compare it |
| ``` `float3` takes one argument or components adding to 3 ``` | wrong number of components | count them |
| ``` `…` is not assignable ``` | writing to a `const` or to a resource without an index | use a `let` |
| ``` `…` returns nothing, so its call has no value; … ``` | `let x = f();`, `if f() { … }` with an `f` that has no `->` | call it as a statement |
| ``function `…` takes 1 argument, got 2: …`` | a wrong number of arguments | the message shows the parameters |
| ``an index into `…` must be an int or uint scalar, not `float`; …`` | `buf[x]` with a real number or a `bool` | `buf[uint(x)]` |
| ``` `.sample` on a `texture2d` takes a `float2` coordinate, not a `uint2`: … ``` | a pixel number where a coordinate from 0 to 1 belongs | `t.load(id.xy)`, or `(float2(id.xy) + 0.5) / float2(t.size())` |
| `` `.sample` takes a sampler resource and one coordinate, got 1 argument(s); … ``, `` `.sample` reads a `texture2d` or a `texture3d`, not a `rwtexture2d<float4>`; … `` | no sampler, a mip level, a `rwtexture` | `t.sample(s, uv)`; `t[p]` for a `rwtexture` |
| ``duplicate name `…` ``, ``duplicate field `…` …``, ``duplicate parameter `…` …`` | declared twice in a block; overloading; the same name in an imported file; two fields `pad` | rename |
| ``` `t0` is reserved: … ``` | a name of `t` and digits | rename |
| `resource type must be …` | `rwbuffer<…>`, `StructuredBuffer<…>` | section 4 |
| ``unknown annotation `@…`: …`` | a misspelled name, `@groupshared` | the message lists the names that fit there |
| ``kernel parameter `…` needs a system-value annotation: …`` | a plain parameter on a kernel | use a resource |
| ``` `@numthreads` takes exactly three arguments, got 1 ``` | `@numthreads(64)` | `@numthreads(64, 1, 1)` |
| ``ray query used before `trace` `` | no `q.trace`, or `q` passed to a function | section 8 |
| `recursion is not allowed in kernels: …` | a function that reaches itself, through others or through the initializer of a module-level `const` too | write a loop |
| ``const `…` refers to itself (…); …`` | a ring of module-level `const` | give one of them a value of its own |
| ``` `switch` case falls through: end it with `break;`, … ``` | a case without an end | add `break;` |
| ``` `case` label must be an integer constant: … ``` | `case 1 + 1:`, `case 1.0:`, a local name | a literal, or a module-level `const` that holds one |
| ``index 4 is out of range for `float[4]`: …`` | constant index | valid indices end at N - 1 |
| ``array length must be an integer literal, not the name `N`: …`` | `float[N]` | write the number |
| ``cannot find module `…`: …`` | wrong directory | next to the file, or `YIRI_LIB` |
| ``imported `…` declares resource `…`; …`` | a resource in a library | move it to the main file |
| ``` `+` needs vectors of the same width, not `float3` and `float2`; … ``` | vectors of different size in one operation | make them equal |
| ``` `==` compares numbers, not a vector (`float3`); … ``` | comparing vectors | compare components |
| ``the condition of `if` must be a `bool` or a number, not a `uint2`; …`` | a vector as a condition | test components |
| ``` `*` works on two matrices of the same type, … ``` | matrix × vector | `dot` with rows |
| ``` `cross` takes two 3-component vectors, not `float4`; … ``` | `cross(a4, b4)` | `cross(a4.xyz, b4.xyz)` |
| ``` `…` is a resource, not a value: … ``` | a resource stored in a `let` or returned | use its name |
| ``parameter `…` of `…` cannot be a `buffer<float>`: a resource cannot be copied; …``, ``the result of `…` cannot be a `buffer<float>`: …`` | a resource as a parameter, `inout` or not, or as a result | use its name in the function |
| ``resource `…` is a `buffer<…>`, and `…` holds no data, …`` | a struct without fields as an element | give the struct a field |
| ``struct `float3` has the name of a built-in type, and `float3` always means that type; …`` | a struct named like a scalar, a vector, a matrix, `void`, `sampler`, `accel` or `ray_query` | rename the struct |
| `` `ray_make` works with the built-in type `ray` (…), and the struct `ray` of this program has other fields; … `` | your own `struct ray` or `struct hit` | rename the struct |
| ``a 2D texture is addressed with an `int2` or `uint2`, not a `uint3`; …`` | a `rwtexture2d` indexed with `uint3` or with real numbers | `t[id.xy]`, `t[int2(p)]` |
| ``cannot assign to `…`: only the host writes a `constant<T>`; …`` | writing to `constant<S>` or `push<S>` | it is read-only |
| ``` `…` is a `constant<…>` resource, which is read one field at a time, … ``` | `let c = camera;` | read its fields |
| ``` `…` has 2 field(s), but the call gives 1; … ``` | an incomplete struct constructor | give every field |
| ``` `…` returns a `float`, but this `return` gives no value; … ``` | `return;` in a function with a result | return a value |
| `yiric: no @kernel entry point to compile in …` | you compiled a library | compile the file that imports it |
| ``` `…` is an HLSL reserved word, and the name of a kernel is … ```, ``kernel `…` has the name of an HLSL builtin that its own HLSL uses, …`` | with `--target hlsl`: a kernel called `sample`, `pass`, `linear` …, or a kernel `normalize` that calls `normalize` | rename the kernel |
| ``the `module` line makes this a host file, …``, `this is a host file (…), …` | a `module` line, or an `enum` and no `@kernel` | remove it |
| ``the elements of `…` are 12 bytes apart in HLSL and 16 in the manifest, …``, ``` `…` is at byte 4 in HLSL and at byte 16 in the layout of the manifest, … ```, ``the columns of the matrix `…` are 12 bytes apart in HLSL …`` | a layout D3D12 cannot take | section 4 |
| ``one element of `…` takes 2052 bytes, and Direct3D 12 takes at most 2048; …`` | a large struct in a `buffer`, with `--target hlsl` or `dxil` | several buffers |
| ``… is a group of 2048 threads, and Direct3D 12 takes at most 1024; …`` | a thread group too large for `--target hlsl` or `dxil` | a smaller group |
| ``` `sort_buckets: 256` of `…` is more than the queue holds with Direct3D 12, … ``` | more than 255 buckets, with `--target hlsl` or `dxil` | at most 255 |
| `this loop never ends: …`, `yiric: dxc failed for entry …` with the warning `nothing leaves this loop, …` | `while true` without a way out, with `--target hlsl` or `dxil` | `break` or `return`, on every path |
| ``kernel `blur` differs from kernel `Blur` only in the case of its letters, …`` | the names of two kernels, or of a kernel and a stage | rename one |
| ``kernel `…` makes more than 100000 calls, …`` | functions that call functions many times over: every call puts a copy into the shader | a loop, or fewer calls |
| ``` `@wavefront` needs a bounce loop, and `…` has none: … ``` | no trace in the bounce loop, or it is inside a function | trace in the loop |
| ``the number of rounds of `…`'s bounce loop must be known when the kernel is compiled; …`` | the loop head | section 9, rule 2 |
| ``the trace that starts a round of `…` is inside a `switch`; …`` (or an inner loop, or an `if` with an `else`) | the first trace of the loop body | move it to the top level of the loop body |
| ``a `do`/`while` loop cannot be the bounce loop of `…`, …`` | the loop | write it as a `for` |
| ``the bounce loop of `…` traces more than one ray at its top level, …`` | a second `q.trace` beside the first | put it into a function or into the hit branch |
| ``the bounce loop of `…` has statements after the `if` that holds the trace; …`` | code after that `if` | move it inside, or above it |
| ``the first `if` after the trace of `…` must test `q.committed()`, …`` | another `if` comes first | test `q.committed()` first |
| ``` `@sort_key` is not allowed when sort is "none" ``` | the annotation without sorting | remove `@sort_key`, keep the `let` |
| ``for sort: "material" the hit branch of `…` must start with `let h = q.committed_hit();`, …`` | code before it | move it below the `@sort_key` line |
| ``the hit branch of the `if` on `q.committed()` in `…` is empty, …`` | `if !q.committed() { break; }` with the hit code after it | put the hit code into the `else` |
| ``the ray query `…` is not traced in the stage of `…` that reads it here: …`` | `q` used after `@sort_key`, after the loop or in a later round | use `h`, or copy what you need first |
| ``` `…` (`half`) lives across a wavefront stage cut of `…`, … ``` | the ray state cannot hold this type | a `float`, or keep the value within a stage |
| ``the bounce loop of `…` runs up to 900000 rounds, and the plan of the host lists every dispatch of every round, at most 1048576: …`` | warning: more rounds than a host can plan | a smaller bound |
| ``this statement does nothing: the result of `==` is not used; …`` | warning: `a == b;` as a statement | `a = b;` |
| ``the declaration `fn …` differs from the definition `fn …`, …``, ``the declaration `fn …` has no definition; …`` | warning: a function line that ends in `;` | remove it, functions need no declaration |
| ``struct `…` has the name of a built-in type …`` | warning: your own `ray`, `hit`, `buffer` … | rename the struct |
| ``enum `…` does nothing in a kernel file; …`` | warning: an `enum` beside a kernel | a `const` for each value |

A library file that uses a resource by name does not pass `--check` on its own; check a file that imports it.

## 13. Programs that compile and are wrong

| you write | what happens | write |
|---|---|---|
| `o[0] == 1.0;` | nothing is stored. A warning | `o[0] = 1.0;` |
| `i < n ? b[i] : 0.0` | `b[i]` is read even if `i` is out of range | an `if` |
| your own `fn lerp(…)`, `struct lerp` or `struct ray` | used instead of the built-in, also by imported files. A warning only for `ray` and `hit` | another name |
| a function with a result that can reach its end | an undefined value. A warning | return on every path |
| `if near { q.trace(…); }`, then `q.committed()` | undefined where the trace did not run | read `q` in the same branch |
| `a[i]` with `i` out of range, also negative | the last element | check `i` |
| `d.x - 1` at 0 | 4294967295 | `int(d.x) - 1` |
| `p % n` with a negative `int` `p` | negative or 0, not a wrapped index | `(p + n) % n` while `p >= -n` |
| `i < n` with `i: int` below 0 and `n: uint` | compared as `uint`: false | `i < int(n)` |
| `0xFFFFFFFF`, `3000000000` | `int`, a negative number. A warning for the decimal one | add `u` |
| `c.x = 1.0;` on a `const` vector | changes it, with a warning | use a `let` |
| `.sample` on `texture2d<uint>` | compiles for SPIR-V with a warning; `--target hlsl` and `dxil` refuse it | `.load` |
| `break;` in a `switch` in a loop | the loop goes on | a flag, or `return` |

## 14. Complete kernels

All of them compile with `--deny-warnings` for SPIR-V and DXIL, and pass `spirv-val`.

### A camera ray and a shadow ray: `shadow.yiri`

```yiri
struct Camera {
    eye: float3,
    tan_half_fov: float,
    right: float3,
    aspect: float,
    up: float3,
    frame: uint,
    forward: float3,
    exposure: float,
}

resource scene: accel;
resource camera: constant<Camera>;
resource image: rwtexture2d<float4>;

const TMAX = 10000.0;
const ANY_HIT = 4u;
const SUN_DIR = float3(0.36, 0.86, 0.36);

fn occluded(origin: float3, dir: float3) -> bool {
    let q = ray_query();
    q.trace(scene, flags: ANY_HIT, mask: 0xFFu, ray_make(origin, 0.001, dir, TMAX));
    while q.proceed() {
        if q.candidate_is_nonopaque_triangle() {
            q.commit_candidate();
        }
    }
    return q.committed();
}

@kernel
@numthreads(8, 8, 1)
fn primary(@dispatch_id pixel: uint3) {
    let size = image.size();
    if pixel.x >= size.x || pixel.y >= size.y {
        return;
    }

    let ndc = (float2(pixel.xy) + 0.5) / float2(size) * 2.0 - 1.0;
    let dir = normalize(camera.forward
        + camera.right * (ndc.x * camera.tan_half_fov * camera.aspect)
        - camera.up * (ndc.y * camera.tan_half_fov));

    let q = ray_query();
    q.trace(scene, flags: 0u, mask: 0xFFu, ray_make(camera.eye, 0.001, dir, TMAX));
    while q.proceed() {
        if q.candidate_is_nonopaque_triangle() {
            q.commit_candidate();
        }
    }

    let color = float3(0.45, 0.6, 0.9);
    if q.committed() {
        let h = q.committed_hit();
        let position = camera.eye + dir * h.t;
        let sun = normalize(SUN_DIR);
        color = occluded(position - dir * 0.001, sun) ? float3(0.05) : float3(0.8);
    }
    image[pixel.xy] = float4(color * camera.exposure, 1.0);
}
```

### A path tracer with sorted shading: `paths.yiri`

```yiri
struct Material {
    albedo: float3,
    roughness: float,
    emission: float3,
    metallic: float,
}

struct Path {
    throughput: float3,
    radiance: float3,
    seed: uint,
}

resource scene: accel;
resource ray_origins: buffer<float4>;
resource ray_dirs: buffer<float4>;
resource indices: buffer<uint>;
resource normals: buffer<float4>;
resource triangle_material: buffer<uint>;
resource materials: buffer<Material>;
resource radiance: buffer<float4>;

const TMIN = 0.001;
const TMAX = 10000.0;
const MAX_BOUNCE = 6;
const TWO_PI = 6.2831853;

fn hash(x: uint) -> uint {
    let s = x * 747796405u + 2891336453u;
    let w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}

fn next_random(inout seed: uint) -> float {
    seed = hash(seed);
    return float(seed & 0x00FFFFFFu) / 16777216.0;
}

fn sky(dir: float3) -> float3 {
    return lerp(float3(0.9, 0.9, 0.9), float3(0.3, 0.5, 0.9), saturate(dir.y * 0.5 + 0.5));
}

fn tangent(n: float3) -> float3 {
    let s = n.z >= 0.0 ? 1.0 : -1.0;
    let a = -1.0 / (s + n.z);
    return float3(1.0 + s * n.x * n.x * a, s * n.x * n.y * a, -s * n.x);
}

fn cosine_sample(n: float3, u1: float, u2: float) -> float3 {
    let r = sqrt(u1);
    let phi = TWO_PI * u2;
    let t = tangent(n);
    let b = cross(n, t);
    return normalize(t * (r * cos(phi)) + b * (r * sin(phi)) + n * sqrt(1.0 - u1));
}

fn shading_normal(h: hit, dir: float3) -> float3 {
    let first = h.primitive * 3u;
    let n0 = normals[indices[first]].xyz;
    let n1 = normals[indices[first + 1u]].xyz;
    let n2 = normals[indices[first + 2u]].xyz;
    let n = normalize(n0 * (1.0 - h.bary.x - h.bary.y) + n1 * h.bary.x + n2 * h.bary.y);
    return dot(n, dir) > 0.0 ? -n : n;
}

@kernel
@numthreads(64, 1, 1)
@wavefront(queue: "hits", sort: "material", sort_buckets: 32)
fn trace_paths(@dispatch_id dtid: uint3) {
    let index = dtid.x;
    if index >= ray_origins.len() {
        return;
    }
    let position = ray_origins[index].xyz;
    let dir = ray_dirs[index].xyz;
    let path = Path(float3(1.0), float3(0.0), hash(index));

    for (let bounce = 0; bounce < MAX_BOUNCE; bounce += 1) {
        let q = ray_query();
        q.trace(scene, flags: 0u, mask: 0xFFu, ray_make(position, TMIN, dir, TMAX));
        while q.proceed() {
            if q.candidate_is_nonopaque_triangle() {
                q.commit_candidate();
            }
        }

        if q.committed() {
            let h = q.committed_hit();
            @sort_key let material_id = triangle_material[h.primitive];
            let m = materials[material_id];
            let n = shading_normal(h, dir);

            path.radiance += path.throughput * m.emission;
            path.throughput *= m.albedo;
            position = position + dir * h.t;

            let u1 = next_random(path.seed);
            let u2 = next_random(path.seed);
            dir = cosine_sample(n, u1, u2);
        } else {
            path.radiance += path.throughput * sky(dir);
            break;
        }
    }

    radiance[index] = float4(path.radiance, 1.0);
}
```

It compiles to nine entries, `trace_paths_init` to `trace_paths_resolve`, with `"bounces": 6`. Without the `@wavefront` line, or with
`--schedule megakernel`, it is the single entry `trace_paths`. For `sort: "none"` remove the annotation `@sort_key`, not the `let`.

### A texture filter that respects depth: `blur.yiri`

```yiri
struct BlurPass {
    axis: int2,
    depth_scale: float,
    strength: float,
}

resource color: texture2d<float4>;
resource depth: texture2d<float>;
resource pass_params: push<BlurPass>;
resource output: rwtexture2d<float4>;

const WEIGHTS = float[5](0.0625, 0.25, 0.375, 0.25, 0.0625);

@kernel
@numthreads(8, 8, 1)
fn blur(@dispatch_id pixel: uint3) {
    let size = output.size();
    if pixel.x >= size.x || pixel.y >= size.y {
        return;
    }

    let center = int2(pixel.xy);
    let last = int2(size) - 1;
    let center_depth = depth.load(center);
    let sum = float4(0.0);
    let total = 0.0;

    for (let k = 0; k < 5; k++) {
        let p = clamp(center + pass_params.axis * (k - 2), int2(0, 0), last);
        let gap = abs(depth.load(p) - center_depth) * pass_params.depth_scale;
        let weight = WEIGHTS[k] * exp(-gap);
        sum += color.load(p) * weight;
        total += weight;
    }

    output[pixel.xy] = lerp(color.load(center), sum / total, pass_params.strength);
}
```

The host dispatches it twice in one command buffer, with `axis` (1, 0) and (0, 1), and swaps the images. The push constants differ per dispatch.

### A reduction with atomics: `exposure.yiri`

```yiri
resource color: texture2d<float4>;
resource histogram: buffer<uint>;
resource stats: buffer<uint>;

const BINS = 64u;
const MIN_SLOT = 0u;
const INVERTED_MAX_SLOT = 1u;
const COUNT_SLOT = 2u;
const FIXED_ONE = 1024.0;

@kernel
@numthreads(64, 1, 1)
fn exposure_clear(@dispatch_id slot: uint3) {
    if slot.x < histogram.len() {
        histogram[slot.x] = 0u;
    }
    if slot.x < stats.len() {
        stats[slot.x] = slot.x == COUNT_SLOT ? 0u : 0xFFFFFFFFu;
    }
}

@kernel
@numthreads(8, 8, 1)
fn exposure_reduce(@dispatch_id pixel: uint3) {
    let size = color.size();
    if pixel.x >= size.x || pixel.y >= size.y {
        return;
    }

    let c = color.load(pixel.xy).xyz;
    let luminance = max(dot(c, float3(0.2126, 0.7152, 0.0722)), 0.000001);
    let level = saturate((log2(luminance) + 10.0) / 20.0);
    let bin = min(uint(level * float(BINS)), BINS - 1u);
    let quantized = uint(min(luminance, 1000000.0) * FIXED_ONE);

    atomic_add(histogram[bin], 1u);
    atomic_min(stats[MIN_SLOT], quantized);
    atomic_min(stats[INVERTED_MAX_SLOT], ~quantized);
    atomic_add(stats[COUNT_SLOT], 1u);
}
```

Two kernels, because a thread cannot wait for the others to finish clearing. The maximum is `~stats[INVERTED_MAX_SLOT]`. To average, a third kernel
reads the histogram.

### A kernel that imports a module: `sampling.yiri` and `occlusion.yiri`

`sampling.yiri` holds no resource. `segment_blocked` uses `scene`, so a file that calls it has to declare `scene`.

```yiri
const TWO_PI = 6.2831853;

struct Basis {
    t: float3,
    b: float3,
}

fn basis_from_normal(n: float3) -> Basis {
    let s = n.z >= 0.0 ? 1.0 : -1.0;
    let a = -1.0 / (s + n.z);
    let t = float3(1.0 + s * n.x * n.x * a, s * n.x * n.y * a, -s * n.x);
    return Basis(t, cross(n, t));
}

fn hash_to_unit(x: uint) -> float {
    let s = x * 747796405u + 2891336453u;
    let w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return float(((w >> 22u) ^ w) & 0x00FFFFFFu) / 16777216.0;
}

fn cosine_direction(n: float3, u1: float, u2: float) -> float3 {
    let frame = basis_from_normal(n);
    let r = sqrt(u1);
    let phi = TWO_PI * u2;
    return normalize(frame.t * (r * cos(phi)) + frame.b * (r * sin(phi)) + n * sqrt(1.0 - u1));
}

fn segment_blocked(origin: float3, dir: float3, distance: float) -> bool {
    let q = ray_query();
    q.trace(scene, flags: 4u, mask: 0xFFu, ray_make(origin, 0.001, dir, distance));
    while q.proceed() {
        if q.candidate_is_nonopaque_triangle() {
            q.commit_candidate();
        }
    }
    return q.committed();
}
```

`occlusion.yiri`, in the same directory:

```yiri
import sampling;

struct OcclusionPass {
    sample_offset: uint,
    radius: float,
}

resource scene: accel;
resource positions: buffer<float4>;
resource normals: buffer<float4>;
resource occlusion: buffer<float>;
resource settings: push<OcclusionPass>;

const SAMPLES = 8;

@kernel
@numthreads(64, 1, 1)
fn ambient_occlusion(@dispatch_id point: uint3) {
    let index = point.x;
    if index >= positions.len() {
        return;
    }

    let n = normals[index].xyz;
    let origin = positions[index].xyz + n * 0.001;
    let open = 0.0;
    for (let i = 0; i < SAMPLES; i++) {
        let seed = (index * uint(SAMPLES) + uint(i)) * 2u + settings.sample_offset;
        let dir = cosine_direction(n, hash_to_unit(seed), hash_to_unit(seed + 1u));
        open += segment_blocked(origin, dir, settings.radius) ? 0.0 : 1.0;
    }
    occlusion[index] = open / float(SAMPLES);
}
```

## 15. Before you hand in a kernel

1. `yiric k.yiri -o out/k --deny-warnings` exits with 0.
2. `spirv-val --target-env vulkan1.3` accepts every `.spv`.
3. If D3D12 matters: `--target dxil` works.
4. For a `@wavefront` kernel: the manifest says `"schedule": "wavefront"` with the right `"bounces"`, and `--schedule megakernel` compiles too.
5. You went through section 13 once.
6. Threads outside the image or the ray count return early, and every buffer index is in range.
7. New resources are appended, not inserted, if a host already binds this kernel by slot.
