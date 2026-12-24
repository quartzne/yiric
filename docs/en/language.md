# yiri language reference

yiri is a language for real-time ray tracing kernels. A kernel is a compute shader that describes the work of one thread, and it traces rays with ray
queries. With an annotation, you choose whether the kernel runs as a whole or is split into several stages, without changing its body.

This document contains all the rules of language v1. It is written for people who have written compute shaders in HLSL or GLSL. If you are new to
yiri, it is easier to work through [Getting started](getting-started.md) first. [cli.md](cli.md) describes the command line, and
[host-contract.md](host-contract.md) describes how to use the compiled output in an engine. Example kernels are in
[examples](../../examples/README.md).

- [How to read this document](#how-to-read-this-document)
- [First kernel](#first-kernel)
- [Lexical elements](#lexical-elements): comments, names, keywords, literals
- [Types](#types): scalars, vectors, matrices, arrays, type conversion, memory layout
- [Declarations](#declarations): resources, structs, constants, functions, kernels
- [Statements](#statements): `let`, assignment, `if`, loops, `switch`, `return`
- [Expressions and operators](#expressions-and-operators): precedence, types in arithmetic, integer rules, comparison and logic
- [Built-in functions](#built-in-functions)
- [Rays and ray queries](#rays-and-ray-queries)
- [Textures](#textures)
- [Atomic operations](#atomic-operations)
- [Divergence and wave functions](#divergence-and-wave-functions)
- [Schedules](#schedules): `@wavefront`, the sort key, the stages the compiler generates
- [Modules and imports](#modules-and-imports)
- [Host profile](#host-profile)
- [Limits](#limits)
- [Undefined behavior](#undefined-behavior)
- [Warnings](#warnings)
- [What the language does not have](#what-the-language-does-not-have)
- [Grammar summary](#grammar-summary)

## How to read this document

If you break a rule, one of three things happens:

| Word | Meaning |
|---|---|
| Error | Compilation stops and no shader is written |
| Warning | The compiler reports it on standard error and continues |
| Undefined | The compiler does not prevent it. The result depends on the GPU and the driver |

A mistake in the source is reported with its position, in the form `file:line:col: error: …` or `file:line:col: warning: …`. If the mistake is in an
imported file, the position is the one in that file.

Errors come from two steps. The first step checks the syntax and the types, and the second one generates the code. This document calls an error in the
second step a **code-generation error**. If the first step finds an error, the second one does not run, so you see code-generation errors only after
you have fixed all errors from the first step.

`yiric --check` runs both steps and writes no files. If it exits with 0, the kernel compiles to SPIR-V with the same options. For a library file,
which has no kernel, it runs only the first step. Code-generation errors in a library appear when you check or compile a kernel that imports it.

A code block with a `// ...` line is a fragment: the code around it is left out. A block without such a line is a complete file.

## First kernel

This kernel traces a ray upward from each point. It writes 0 if something blocks the ray and 1 if nothing does.

```yiri
resource scene: accel;
resource origins: buffer<float4>;
resource visibility: buffer<uint>;

const TMIN = 0.001;
const TMAX = 1000.0;

@kernel
@numthreads(64, 1, 1)
fn trace_visibility(@dispatch_id id: uint3) {
    let origin = origins[id.x].xyz;
    let r = ray_make(origin, TMIN, float3(0.0, 1.0, 0.0), TMAX);

    let q = ray_query();
    q.trace(scene, flags: 0u, mask: 0xFFu, r);
    while q.proceed() {
        if q.candidate_is_nonopaque_triangle() {
            q.commit_candidate();
        }
    }

    visibility[id.x] = q.committed() ? 0u : 1u;
}
```

- A `resource` is something that the engine provides. The order of the declarations gives the binding numbers: `scene` is 0, `origins` is 1 and
  `visibility` is 2.
- The function marked `@kernel` is the entry point of the shader, and `@numthreads` is the size of the thread group. `@dispatch_id` is the index of
  this thread, the same as `SV_DispatchThreadID` in HLSL.
- `ray_make` creates the ray that you pass to `trace`. The loop then runs until `proceed` returns false. A non-opaque triangle appears as a candidate,
  and it becomes a hit only if you call `commit_candidate`. After the loop, `committed` tells you whether the ray has hit anything.
- `let` creates a variable. If you do not write a type, the variable has the type of its initializer.

Save this file as `visibility.yiri` and compile it.

```bash
yiric visibility.yiri -o out/visibility
```

This writes the shader `out/visibility.trace_visibility.spv` and the manifest `out/visibility.yiri.json`, which describes the bindings and how to
dispatch the kernel.

If you know HLSL, these are the differences that you run into first:

- You declare variables with `let`: `let c: float3 = v;` or `let c = v;`, not `float3 c = v;` ([`let` and `const`](#let-and-const)).
- You convert with `float(x)`, not `(float)x` ([Type conversion](#type-conversion)).
- `if`, `for` and `while` always need braces ([`if`](#if)).
- The ternary operator always evaluates both sides. Use `if` for a range check ([The ternary operator](#the-ternary-operator)).
- A floating-point number never becomes an integer implicitly. `id.xy + 0.5` is an error, so write `float2(id.xy) + 0.5`
  ([Types in arithmetic](#types-in-arithmetic), [Arguments of different types](#arguments-of-different-types)).
- Where a `float` is expected, you can write `1` but not `-1` ([Type conversion](#type-conversion)).
- There is no matrix product. `*` on matrices multiplies component by component ([Matrices](#matrices)).
- Vectors cannot be compared ([Comparison and logic](#comparison-and-logic)).
- Array indices are clamped to the range of the array, buffer indices are not ([Arrays](#arrays), [Resources](#resources)).

## Lexical elements

### Comments

`//` starts a comment that runs to the end of the line. `/* … */` is a comment up to the closing `*/`. Comments with `/* */` do not nest. If the `*/`
is missing, the rest of the file is a comment, and the compiler warns.

Outside comments and strings, only ASCII characters are allowed. A name with any other character is an `is not a name` error, reported once per name.
Symbols and invisible spaces are `unexpected character` and `unexpected invisible character` errors. Save the file as UTF-8 without a BOM. If it
starts with a BOM, or if text outside comments is not UTF-8, an error says so. Spaces and line breaks separate tokens and have no other meaning.

### Names

A name starts with an ASCII letter or `_`, followed by ASCII letters, digits and `_`. Names are case-sensitive.

- A name that consists of `t` followed by digits (`t0`, `t12`) cannot be used for a variable, a function, a struct or a texture (error). The compiler
  gives such names to temporary values. You can use them as field names in a struct.
- Do not use names that start with `yiri_`. The buffers that the compiler creates have names like `yiri_<kernel>_state`. In a `@wavefront` kernel, a
  clash with a name that the compiler creates is usually an error: a resource cannot have the name of a [generated
  buffer](#stages-the-compiler-generates), and another kernel cannot have the name of a stage (`<kernel>_init` …). Do not name a struct
  `YiriRayState_<kernel>`, `YiriQueueHeader` or `YiriWorkItem_<kernel>`.
- The names of types and built-in functions (`buffer`, `ray`, `hit`, `min` …) are not keywords, so you can use them as variable names.
- If you declare a **function** with the name of a built-in function, your function is called instead of the built-in one. This includes declarations
  and calls in imported files. A call whose number of arguments fits only the built-in function goes to the built-in function. The same is true for a
  **struct**: if you declare `struct reflect { … }`, a call `reflect(…)` with as many values as the struct has fields creates that struct. The name of
  a type that has a constructor (`float` `int` `uint` `bool`, the vectors, `ray_query`) is always the constructor. A function with such a name is
  never called, and the compiler warns. The name of a kernel does not hide a built-in function.
- The name of a kernel becomes a part of the name of its shader file. Two kernels whose names differ only in upper and lower case are therefore an
  error. A kernel whose name differs only in this way from a stage that `@wavefront` generates (`<kernel>_init` …) is an error too.
- `--target hlsl` reports an error if the name of a kernel is an HLSL reserved word or type (`linear`, `sample`, `pass` …), or if a kernel uses the
  HLSL built-in function of the same name. The reason is that the name of the entry point cannot be changed in that file. `--target dxil` compiles
  such a kernel. For other declarations, only the name inside the HLSL is changed (with a warning if it is a reserved word), and the manifest keeps
  the original name.

### Keywords

```text
break  case  const  continue  default  do  else  enum  false  fn  for
if  import  inout  let  module  resource  return  struct  switch  true  while
```

`module` and `enum` belong to the [host profile](#host-profile).

### Literals

| Form | Type | Examples |
|---|---|---|
| Decimal integer, hexadecimal integer | `int` | `42` `0xFF` |
| Integer with `u` | `uint` | `42u` `0xFFu` |
| Number with at least one of these: decimal point, exponent, `f` | `float` | `1.0` `1e-3` `1.0f` `2f` |
| `true` `false` | `bool` | |
| `"…"` | String. Only for arguments of annotations and in the host profile | `"material"` |

- The only suffixes are the lowercase letters `u` and `f`. `42U`, `1.0F` and `1.0h` are errors.
- A decimal point needs a digit on both sides. `1.` and `.5` are errors. There are no binary literals and no digit separators, and `010` is 10.
- There are no negative literals. `-1` is an expression: the literal `1` with a unary `-`. This matters in [Type conversion](#type-conversion).
- An integer literal is truncated to 32 bits, with a warning if it is out of range. `4294967296` is 0, and `3000000000` becomes a negative `int`. Add
  `u` to large values. A decimal number that does not even fit in 64 bits is an error.
- A hexadecimal number is taken as a bit pattern, so there is no warning up to 32 bits. `0xFFFFFFFF` is the `int` -1. Beyond 32 bits, the compiler
  warns and keeps only the lower 32 bits.
- A floating-point number beyond the range of `float` (`1.0e39`) becomes infinity, with a warning. So does a number of 65520 or more where a `half` is
  expected. A number that is also beyond the range of a 64-bit floating-point number is an error.
- In a string you can write `\n` `\t` `\"` `\\`. Any other escape causes a warning, and so does a string that is not closed by the end of the line.

## Types

### Scalars

| Type | Meaning |
|---|---|
| `bool` | True or false. In a buffer it takes 4 bytes: 0 is false, everything else is true |
| `int` `uint` | Signed 32-bit integer, unsigned 32-bit integer |
| `float` | 32-bit floating-point number |
| `half` | 16-bit floating-point number |

There are few places where you can use `half`. There are no `half` vectors, and there is no constructor `half(x)`. A floating-point literal is a
`float`, so `let h: half = 0.5;` is an error. You get a `half` value in one of these ways:

- Read it from a `buffer<half>` or from a struct with a `half` field.
- Initialize it with an integer literal: `let h: half = 1;`
- Pass a number to a function with a `half` parameter, or to the constructor of a struct with a `half` field.
- Declare a constant with the type, as in `const h: half = 0.5;`. The compiler warns that the value is converted.

If a buffer contains `half`, the manifest gives no `stride` for it. The ray state of a [wavefront](#schedules) kernel cannot hold a `half`.

### Vectors

There are `float2` `float3` `float4`, `int2` `int3` `int4`, and `uint2` `uint3` `uint4`. There are no vectors of `bool` or `half`.

You select components with `x y z w` or `r g b a`. The two sets cannot be mixed. One letter gives a scalar, two to four letters give a vector (a
swizzle). When you read, you can change the order and repeat letters.

```yiri
// ...
let v = float4(1.0, 2.0, 3.0, 4.0);
let a = v.xyz;            // 1, 2, 3
let b = v.wwx;            // 4, 4, 1
v.x = 5.0;
v.yz = float2(6.0, 7.0);
v.a *= 2.0;
```

A component that does not exist and a mix of the two sets (`v.xg`) are `invalid swizzle` errors. If you repeat a letter on the left side of an
assignment (`v.xx = …`), the last value wins.

To select a component by number, write `v[i]`. The rules are the same as for the index of an [array](#arrays).

### Matrices

There are `float3x3` and `float4x4`, but you can do little with them. You can use them as variables, struct fields, parameters and return values, read
them from buffers and write them to buffers, and apply `+ - * /` component by component to two matrices of the same type. **`*` is not the matrix
product. It multiplies component by component.**

There are no matrices of other sizes (`float2x2`, `float3x4` …). As the type of a field, a parameter or a buffer element, they are errors. There is no
constructor, no element access (`m[0]`), no matrix-vector product, no product with a scalar, no remainder `%`, no negation `-m` and no comparison. If
you need a transform, store the rows as `float4` and multiply with `dot`.

```yiri
struct Transform {
    row0: float4,
    row1: float4,
    row2: float4,
}

struct Point {
    pos: float3,
    id: uint,
}

resource world: constant<Transform>;
resource points: buffer<Point>;

fn transform_point(p: float3) -> float3 {
    let h = float4(p, 1.0);
    return float3(dot(world.row0, h), dot(world.row1, h), dot(world.row2, h));
}

@kernel
@numthreads(64, 1, 1)
fn move_points(@dispatch_id id: uint3) {
    if id.x >= points.len() { return; }
    points[id.x].pos = transform_point(points[id.x].pos);
}
```

### Arrays

`T[N]` is an array of `N` elements. `T` is a scalar, a vector, a matrix, a struct, `ray` or `hit`. `N` is an integer **literal** from 1 to 2147483647.
You cannot use the name of a constant or an expression.

```yiri
// constant table
const B3 = float[5](0.0625, 0.25, 0.375, 0.25, 0.0625);

resource src: texture2d<float4>;
resource dst: rwtexture2d<float4>;

@kernel
@numthreads(8, 8, 1)
fn blur_x(@dispatch_id id: uint3) {
    let size = src.size();
    if id.x >= size.x || id.y >= size.y { return; }

    let sum = float4(0.0);
    let taps: float4[5];                      // filled with 0
    for (let k = 0; k < 5; k++) {
        let x = clamp(int(id.x) + k - 2, 0, int(size.x) - 1);
        taps[k] = src.load(int2(x, int(id.y)));
        sum += taps[k] * B3[k];
    }
    dst[id.xy] = sum;
}
```

- **Creating.** `T[N](a, b, …)` creates an array. It needs exactly `N` elements. `let a: T[N];` fills the array with 0.
- **Copying.** An array is a value. If you assign it or pass it to a function, the whole array is copied. It is an error if the lengths differ.
- **Index.** The index is an `int` or `uint` scalar. A floating-point index is an error.
  - A constant index that is out of range is an error. A constant index is an integer literal or the name of a module constant that holds one, with or
    without a `-` in front.
  - Any other index `i` is clamped to `min(uint(i), N - 1)`. An index out of range, negative or too large, refers to the last element. This includes
    an index that is written as an expression, such as `a[2 + 2]`.
- Arithmetic and comparison between arrays are errors. Write them element by element.

Arrays are not allowed in the following places. All of these are errors.

| Place | Instead |
|---|---|
| Array of arrays `T[N][M]` | Flatten it to `T[N*M]` |
| Return type of a function | Return a struct with an array field, or fill an `inout` parameter |
| Element of a resource `buffer<float[4]>` | Wrap it in a struct |
| In the struct of a `constant<T>` or a `push<T>` | Put it into a module constant or a `buffer` |
| Array of resources, array of `ray_query` | Declare them one by one |

If a struct in a buffer contains an array, the elements must be scalars, vectors with 2 or 4 components, or structs. `float3[N]` is an error because
its stride differs between SPIR-V and DXIL.

### Ray types

`ray`, `hit` and `ray_query` are described in [Rays and ray queries](#rays-and-ray-queries). You use `ray` and `hit` like structs with fixed fields.

### Type conversion

Most conversions are not implicit. To convert a value, call the name of the type like a function (a constructor).

| Expression | Result |
|---|---|
| `float(x)` `int(x)` `uint(x)` `bool(x)` | Converts to one scalar. If you pass a vector, its first component is used |
| `float3(s)` | Puts the scalar into every component |
| `float3(v3)` | Converts each component (from `int3` to `float3`) |
| `float3(v4)` | Uses only the first components |
| `float4(v3, s)`, `float4(v2, v2)`, `float4(a, b, c, d)` | Joins scalars and vectors. It is an error if the numbers of components do not add up |

`float3(v2)`, which would widen a narrow vector, is a code-generation error.

- Converting a floating-point number to an integer drops the fraction. `int(-2.9)` is -2. For values outside the range of the integer and for NaN, the
  result is undefined.
- Converting between `int` and `uint` keeps the bits. `uint(-1)` is 4294967295.
- `bool(x)` is `x != 0`. A `bool` that is converted to a number is 0 or 1.

These are the places where values are converted implicitly, and what each place accepts:

| Place | Accepted | Otherwise |
|---|---|---|
| `let x: T = e;`, `x = e;`, elements in an array constructor | The same type; conversion between `int` and `uint`; an integer literal where `float` or `half` is expected | Error |
| `return e;` | The same type; conversion between `int` and `uint`. Integer literals are not converted either, so `return 1;` in a `float` function is an error | Error |
| Compound assignment such as `x += e;` | If `x + e` is allowed ([Types in arithmetic](#types-in-arithmetic)) and its type can be assigned to `x` | Error |
| Argument of a function | The same type; conversion between numeric scalars, but not from a floating-point number to an integer. With `inout`, the same rule applies to the value on its way back, so an `int` variable cannot be passed to a `float` parameter | Error |
| Value in a struct constructor | Scalar to scalar (`bool` too), scalar to vector, vector to vector of the same width, but not a floating-point number to an integer | Error |
| Argument of `ray_make` | Numeric scalar to numeric scalar, scalar to vector, vector to vector of the same width. `bool` is not accepted | Error |
| `const` with a type | Numeric scalar to numeric scalar, scalar to vector, vector to vector of the same width, but not a floating-point number to an integer. Other conversions that an assignment does not allow cause a warning | See [Constants](#constants) |
| Condition of `if`, `while`, `for`, `do` | `bool` and numeric scalars (true if not 0) | Code-generation error |
| Index of a buffer, an array or a vector | An `int` or `uint` scalar | Error. Write `buf[uint(x)]` |
| Coordinates of a texture | The type in the table of [Textures](#textures) | Error |

Three points need care:

- **In a `let` and in an assignment, only integer literals become floating-point numbers implicitly.** `let a: float = 1;` works, but
  `let a: float = -1;` is an error, because `-1` is not a literal but an expression. Write `-1.0`. The `N` of `const N = 3;` is not a literal either.
- **A floating-point number never becomes an integer implicitly.** To drop the fraction, write `int(x)` or `uint(x)`. This is also true for a `const`
  with a type and for the `let` of a `for`.
- An assignment does not convert the component type of a vector. `let p: int2 = id.xy;` is an error. Write `int2(id.xy)`.

### Memory layout

Buffer elements and `push<T>` are laid out by the std430 rules.

| Type | Size | Alignment | Stride as a buffer element |
|---|---:|---:|---:|
| `bool` `int` `uint` `float` | 4 | 4 | 4 |
| 2-component vector | 8 | 8 | 8 |
| 3-component vector | 12 | 16 | 16 |
| 4-component vector | 16 | 16 | 16 |
| `float3x3` | 48 | 16 | 48 |
| `float4x4` | 64 | 16 | 64 |
| `hit` | 24 | 8 | 24 |
| `half` | 2 | 2 | 2 |
| `ray` | 32 | 16 | 32 |
| `T[N]` | Stride of `T` × `N` | Alignment of `T` | |
| Struct | The fields one after the other, each at its own alignment, with the end rounded up to the alignment of the struct | The largest alignment among the fields | Same as the size |

A scalar fits into the 4 bytes after a 3-component vector. `{ pos: float3, id: uint }` takes 16 bytes, but in the other order,
`{ id: uint, pos: float3 }` takes 32 bytes. The manifest gives the stride as `stride`, and the host uses that value. If the element contains `half` or
`ray`, there is no `stride`.

`constant<T>` is laid out as std140. This is the same as above, except that the size and the alignment of nested structs, of `hit` and of the whole
block are rounded up to a multiple of 16. A `hit` therefore takes 32 bytes.

If the kernel is also meant for D3D12, there are more restrictions. `--target hlsl` and `--target dxil` refuse a resource that the kernel uses if its
layout in HLSL would differ from the table above.

- `buffer<T>`: when `T` is a 3-component vector, or when `T` contains a `float3x3`.
- `constant<T>`: when HLSL puts a field in a different place. Examples are a `float3` directly after a `uint`, and a `float` after a struct that does
  not fill its last 16 bytes. Put the large fields first, or add fields that fill the gap. The whole rule is in
  [host-contract.md](host-contract.md#element-layout-and-stride).

## Declarations

A file is a sequence of declarations. Resources, structs, constants and functions share one set of names, so two declarations with the same name are
an error. You can use a name before the line that declares it. The order matters only for resources.

Local variables and parameters can hide names at module level, and a variable in an inner block can hide one in an outer block. Declaring the same
name twice in one block is an error. The body of a function can declare the name of a parameter again. In `let x = x + 1;`, which hides an outer `x`,
the `x` on the right is the outer one.

### Resources

```yiri
struct Camera {
    eye: float3,
    fov: float,
}

struct FrameParams {
    index: uint,
    seed: uint,
}

resource scene: accel;
resource camera: constant<Camera>;
resource params: push<FrameParams>;
resource samples: buffer<float4>;
resource albedo: texture2d<float4>;
resource linear_clamp: sampler;
resource radiance: rwtexture2d<float4, rgba16_float>;

@kernel
@numthreads(8, 8, 1)
fn accumulate(@dispatch_id id: uint3) {
    let i = (id.x + id.y * radiance.size().x + params.seed) % samples.len();
    let base = albedo.sample(linear_clamp, float2(0.5, 0.5));
    radiance[id.xy] += samples[i] * base * camera.fov / float(params.index + 1u);
}
```

| Type | What it is | How to use it |
|---|---|---|
| `accel` | Acceleration structure | First argument of `q.trace(scene, …)` |
| `buffer<T>` | Read-write buffer. `T` is a scalar, a vector, a matrix, a struct, `ray` or `hit` | `buf[i]`, `buf[i].field = x;`, `buf.len()` |
| `constant<T>` | Constant buffer. `T` is a struct | `camera.eye`. Read-only |
| `push<T>` | Push constants, which can change with every dispatch. `T` is a struct | `params.index`. Read-only |
| `texture2d<T>` `texture2d<T, F>` | Read-only texture | `.load`, `.sample`, `.size` |
| `rwtexture2d<T>` `rwtexture2d<T, F>` | Read-write texture | `img[p]`, `.size` |
| `texture3d<T>` `texture3d<T, F>` | Read-only 3D texture | `.load`, `.sample`, `.size` |
| `rwtexture3d<T>` `rwtexture3d<T, F>` | Read-write 3D texture | `img[p]`, `.size` |
| `sampler` | Sampler | First argument of `.sample` |

**Numbers.** Resources get slot numbers in the order of their declaration, starting at 0. On Vulkan, this is the binding number in descriptor set 0.
On D3D12, it is the register number, and the kind of resource decides the letter: `t` (`accel`, `texture2d`, `texture3d`), `u` (`buffer`,
`rwtexture2d`, `rwtexture3d`), `b` (`constant`, `push`) or `s` (`sampler`). Resources of different kinds never share a number. A resource that a
kernel does not use is left out of the manifest for that kernel, and the numbers of the others do not change.

**A resource is not a value.** You cannot store it in a variable, pass it to a function (not with `inout` either) or return it from a function
(code-generation error). Inside a function, use it directly by its name. A `buffer<T>` or `constant<T>` whose struct holds no data is an error if a
kernel uses it, and causes a warning if it is only declared.

**Buffers.** There is no separate type for read-only buffers. A type that cannot be an element is an error where the buffer is declared, even if you
never use the buffer: a name that is not declared, a matrix that does not exist such as `float2x2`, a `sampler` or another buffer, or a `ray_query`.
The index is an `int` or `uint` scalar. Unlike an array index, it is not clamped. A negative constant index (`buf[-1]`) is an error, but apart from
that, reading or writing out of range is undefined, so compare the index with `buf.len()` first. `buf.len()` is the number of elements that fit into
the bound buffer, and its type is `uint`. If the element is a struct, you can read and write a single field.

**`constant<T>` and `push<T>`.** You can only read them field by field. Using the resource as a whole, as in `let c = camera;`, or assigning to a
field is a code-generation error. If a field of a `constant<T>` is a struct, you can read that field as a whole.

`constant<T>` is a buffer, so all dispatches that are submitted together see the same values. `push<T>` consists of bytes that the host records into
the command buffer for each dispatch (push constants on Vulkan, root constants on D3D12). Use it to run the same kernel several times with different
values. During one run of the kernel, all threads and all stages see the same values. Breaking one of these rules for `push<T>` is an error:

- A file contains at most one.
- There is at least one field. The fields are `bool` `int` `uint` `float` and vectors with 2 to 4 components, nothing else.
- The size is at most 128 bytes.

`push<T>` also takes a slot number, but it is not a descriptor. On Vulkan, there is no binding with that number.

The element type `T` and the storage format `F` of textures are described in [Textures](#textures).

### Structs

```yiri
struct Surface {
    albedo: float3,
    roughness: float,
}

resource surfaces: buffer<Surface>;

@kernel
@numthreads(1, 1, 1)
fn write_one(@dispatch_id id: uint3) {
    let s = Surface(float3(0.8, 0.7, 0.6), 0.25);
    s.roughness = 0.5;
    surfaces[id.x] = s;
}
```

Commas separate the fields, and the last comma is optional. To create a value, call the name of the struct like a function. Give the values of all
fields in the order of declaration. A wrong number of values is a code-generation error. `let s: Surface;` fills all fields with 0.

You can put the name of the field in front of a value, as in `Surface(albedo: c, roughness: 0.25)`. **Names do not change the order.** A name that
does not belong to the field at its position is an error. The names of [function](#functions) arguments follow the same rule.

A field can be a scalar, a vector, a matrix, an array, another struct, `ray` or `hit`. A `ray_query` or a resource as a field is an error. A struct
cannot contain itself either. Containing itself through another struct or an array is also an error, reported at that field. To refer to another value
of the same type, keep the values in a buffer and store an index. Field names must be unique. If two are the same, the second one is an error, so name
the fields that only fill gaps `pad0`, `pad1` and so on. There are no methods and no default values, and structs cannot be compared (error).

A struct cannot have the name of a built-in type: a scalar, a vector, a matrix, `void`, `sampler`, `accel` or `ray_query` (error). If you declare a
struct named `ray` or `hit`, it is used in place of the built-in type, and the compiler warns. Its fields have the types that
the struct gives them. `ray_make`, `.trace` and `.committed_hit` fill and read the fields by position, so they work with the struct if it has the same
number of fields with the same types in the same order. Otherwise, or if a field has the name of a built-in field that stands at another position, using
them is an error. A struct with the name of a resource type that takes `<…>`, such as `buffer`, causes a warning.

### Constants

```yiri
// ...
const MAX_BOUNCE = 4;
const BIAS = -0.5;
const TILE: uint = 64;
const HALF_PI = PI / 2.0;
const PI = 3.14159265;
const OFFSETS = int2[4](int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1));
```

A `const` at module level must have an initializer. If you do not write a type, the constant gets the type of the initializer. `1.0 / 2.0` is a
`float`, `4u * 2u` is a `uint`, and `1 / 2` is the `int` 0. An initializer can use constants that are declared before or after it, and it can call
functions and constructors. Names in an initializer refer to the module. A local variable of the same name at the place where you use the constant
does not change its value. A local variable does not stand in for a name that the module does not have, either.

Wherever the name of a constant is used, it is replaced by the initializer. If the initializer reads a resource, the resource is therefore read again
at every use.

If a constant is declared with a type and the initializer has a different one, this is what happens:

| Initializer | Module `const` | `const` in a function |
|---|---|---|
| Conversion that also works in an assignment: `const W: float = 2;` | Converted | Converted |
| Other number that is not cut: `const F: float = -3;`, `const V: float3 = 1.0;` | Converted, with a warning | Converted, with a warning |
| Floating-point number for an integer: `const N: int = 2.5;` | Error if a kernel uses the constant, warning if nothing does | Error |
| Between a number and `bool`: `const B: bool = 1;` | Converted, with a warning | Warning. The constant has the type of the initializer |
| No conversion possible: `const X: float = float3(1.0);` | Warning. Using the constant is a code-generation error | Warning. The constant has the type of the initializer |

Some mistakes in the initializer of a module `const` give a wrong value: an index out of range, a floating-point number that would be cut to an
integer, a constructor with the wrong number of components, a swizzle with a component that the vector does not have. They are errors if a kernel uses
the constant and warnings if none does. The same is true of an unknown name and an unknown field. Such an error also says where the constant is used.
Using a constant whose initializer refers to the constant itself is an error, even if the reference goes through other constants.

The value of a `half` constant is the nearest `half`. With `const H: half = 50001;`, `float(H)` is 50016.

A `const` in a function is a local variable that cannot be assigned again. You can also initialize it with a value that is known only at run time.

### Functions

```yiri
resource scores: buffer<float>;

fn schlick(cosine: float, f0: float) -> float {
    return f0 + (1.0 - f0) * pow(1.0 - cosine, 5.0);
}

fn next_random(inout state: uint) -> float {
    state = state * 747796405u + 2891336453u;
    let word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return float((word >> 22u) ^ word) / 4294967296.0;
}

@kernel
@numthreads(64, 1, 1)
fn test(@dispatch_id id: uint3) {
    let state = id.x;
    let a = next_random(state);
    scores[id.x] = schlick(a, 0.04) + next_random(state);
}
```

- The return type is written as `-> type`. If the function returns nothing, leave it out (`-> void` is accepted too). A call to such a function can
  only be a statement. Using it as a value (`x = float4(f());`, `if f() { … }`) is an error.
- Parameters are passed by value. If the function changes a parameter, nothing changes for the caller. Parameter names must be unique (if two are the
  same, the second one is an error).
- You can name the arguments of a call: `schlick(cosine: a, f0: 0.04)`. A name must be that of the parameter at its position (otherwise it is an
  error), and names do not change the order. You can also name only some of the arguments. For built-in functions and methods, use the names in the
  tables of [Built-in functions](#built-in-functions). The values in the constructor of a vector or an array and the first argument of an atomic
  operation have no names (writing one is an error).
- An `inout` parameter returns its changed value to the caller. The argument must be something that you can assign to (otherwise it is an error): a
  variable, a field, an array element, a swizzle, a buffer element or a texel of a read-write texture. A buffer element is read before the call and
  written after the call has finished. Do not pass the same variable to two `inout` parameters.
- You can call functions regardless of the order in which they are declared. A declaration that ends in `;` instead of a body
  (`fn f(x: uint) -> uint;`) is allowed but not necessary. A call always follows the definition. If the number or the types of the parameters or the
  return type in the declaration differ from the definition, or if there is no definition, the compiler warns. Calling a function that has no
  definition is an error.
- Two functions with the same name are an error. There is no overloading by parameter type.
- Functions that are never called are checked too.
- Recursion is not allowed. A function that calls itself is an error, and so are two functions that call each other. A cycle of three or more
  functions is an error if a kernel reaches it, and a warning if none does. It is also recursion if a function uses a module constant whose
  initializer calls the function again.
- If a function with a return value reaches its end without a `return`, the result is undefined. The compiler warns about functions in which this can
  happen.

### Kernels

```yiri
resource ids: buffer<uint4>;

@kernel
@numthreads(8, 8, 1)
fn show_ids(
    @dispatch_id id: uint3,
    @group_id group: uint3,
    @group_thread_id local: uint3,
    @group_index index: uint,
) {
    ids[index] = uint4(id.xy, group.x, local.x);
}
```

A function marked `@kernel` is the entry point of a shader. The following rules apply to kernels, and breaking one is an error:

- It must have `@numthreads(x, y, z)`: three integer literals of 1 or more, whose product fits in 32 bits. The compiler does not check whether they
  exceed the limits of the device. However, `--target hlsl` and `--target dxil` refuse a kernel that exceeds the limits of D3D12
  ([Limits](#limits)).
- It has no return type.
- Every parameter must have a system-value annotation, and it cannot be `inout`. A kernel without parameters is allowed.

| Annotation | Type | HLSL | GLSL |
|---|---|---|---|
| `@dispatch_id` | `uint3` | `SV_DispatchThreadID` | `gl_GlobalInvocationID` |
| `@group_id` | `uint3` | `SV_GroupID` | `gl_WorkGroupID` |
| `@group_thread_id` | `uint3` | `SV_GroupThreadID` | `gl_LocalInvocationID` |
| `@group_index` | `uint` | `SV_GroupIndex` | `gl_LocalInvocationIndex` |

A file can contain several kernels. They share the resource declarations, and the manifest has one item for each kernel. A kernel has one entry point,
a `@wavefront` kernel has one for each [stage](#stages-the-compiler-generates). Calling a kernel with parameters from another function is a
code-generation error.

The host dispatches a kernel as `dispatch` in the manifest says. This is `"extent"` (image size) if the `y` or `z` of `@numthreads` is greater than 1,
and `"rays"` (ray count) otherwise. The group count is rounded up, so if the size is not a multiple of the group size, there are extra threads. They
run the body too, and the kernel has to filter them out itself: `if id.x >= origins.len() { return; }`

An annotation that the compiler does not know is an error, wherever it appears. `@wavefrnt(…)` does not compile. A known annotation in a place where
it does nothing (`@numthreads` on a function that is not a kernel) causes a warning. On a field of a struct, every annotation is an error. If the same
annotation appears twice in one place, or if a parameter has two system values, the first one counts and the compiler warns.

## Statements

A statement ends with `;`. A block in braces can only be the body of a function, an `if` or a loop. A block on its own and an empty statement `;` are
errors. An expression can be a statement too, and its value is discarded: `q.proceed();` A statement that is only an operation, such as `a == b;`,
does nothing, and the compiler warns.

### `let` and `const`

```yiri
// ...
let a = 1.0;              // the type is float
let b: float3;            // filled with 0
let c: uint = 1;
const d = b.x + a;        // cannot be assigned again
```

A `let` needs a type or an initializer. Without an initializer, the variable is filled with 0, and inside a loop it is filled again in every
iteration. Every `let` variable can be assigned again. Each statement declares one variable.

Assigning to a `const` again is an error. Do not assign to a field or a component of a local `const` (`d.x = 1.0;`): this only causes a warning, and
the value does change.

Only `@uniform` ([Divergence and wave functions](#divergence-and-wave-functions)) and `@sort_key` ([Sort key](#sort-key)) can stand before a `let`.
Any other annotation there is an error, and so is an annotation on any other statement.

### Assignment

There is `=`, and there are the compound assignments `+=` `-=` `*=` `/=` `%=` `&=` `|=` `^=` `<<=` `>>=`. The left side is a variable, a field, a
swizzle, an element of an array or a component of a vector, a buffer element, or a texel of a read-write texture.

`x op= e` follows the same rules as `x op e`. `i++;` `++i;` `i--;` `--i;` are short for `i += 1;` and `i -= 1;`. They also work for floating-point
numbers and vectors, but not for `bool` (error).

Assignments and `++` are statements, not expressions. `a = b = 1;`, `if (a = 1)` and `x = i++;` are errors. `+=` on a buffer element consists of three
operations: it reads, adds and writes. If several threads do this to the same element, some of the additions are lost. Use
[atomic operations](#atomic-operations) in that case.

### `if`

```yiri
// ...
if x > 1.0 {
    y = 1.0;
} else if x > 0.5 {
    y = 0.5;
} else {
    y = 0.0;
}
```

The parentheses around the condition are optional, but the braces are required.

### Loops

```yiri
// ...
for (let i = 0; i < 4; i++) {
    sum += float(i);
}

while sum > 1.0 {
    sum *= 0.5;
}

do {
    sum += 0.25;
} while sum < 2.0;
```

- In the parentheses of a `for` you write all three parts: one `let`, a condition, and one assignment or `++` or `--`. You cannot leave a part empty
  or extend it with commas. The variable is visible only in the loop. If you write a type and the initializer is a number of another type, the
  compiler only warns and converts the value, unlike with any other `let`. However, a floating-point number for an integer, as in `let i: int = 0.5`,
  is an error.
- `do` runs the body once before it tests the condition. It must end with `;`. Variables declared in the body are not visible in the condition.
- `break;` leaves the innermost loop or `switch`. `continue;` goes to the next iteration of the innermost loop; a `for` runs its increment first, and
  a `do` tests its condition first. A `break` without a loop or `switch` to leave is an error, and so is a `continue` outside a loop.

### `switch`

```yiri
// ...
switch kind {
    case 0:
        color = float3(1.0, 0.0, 0.0);
        break;
    case 1:
    case 2:                         // 1 and 2 go to the same case
        color = float3(0.0, 1.0, 0.0);
        break;
    case MAT_GLASS:                 // a module constant that holds an integer
        if thin { break; }          // leaves the switch
        color = float3(0.0, 0.0, 1.0);
        break;
    default:
        return;
}
```

- The selector is an `int` or `uint` scalar and is evaluated only once. Any other type is an error.
- A `case` takes only an integer literal, an integer literal with one `-` in front, or the name of a module `const` that holds such a value. The name
  can have one `-` in front too. Arithmetic and local constants are errors.
- The value of a label must fit the type of the selector. For a `uint`, `case -1:` is an error. A hexadecimal number is taken as a bit pattern, so for
  an `int`, `case 0xFFFFFFFF:` is -1. A name stands for the value of its constant.
- Two labels with the same value, two `default` labels, and a `switch` with neither a `case` nor a `default` are errors. `default` is optional and can
  stand anywhere. Without a `default`, no case runs if no label matches.
- **There is no fallthrough.** The last statement of a case must be `break;`, `continue;` or `return`, or an `if … else …` in which both sides end
  that way. Anything else is the error `` `switch` case falls through ``. The same is true for the last case.
- Each case has a scope of its own. Do not put the statements of a case in braces.
- `break` in a case leaves only the `switch`. To end the loop around it, set a flag in a variable and use `break` after the `switch`.

### `return`

`return` ends the function. In a function that returns a value, write `return expression;`, otherwise `return;`. In a kernel, it ends the work of the
thread.

## Expressions and operators

### Precedence

The higher an operator stands in the table, the more tightly it binds. This is the same as in C and HLSL.

| Operators | Meaning | Associativity |
|---|---|---|
| `f(…)` `x.y` `x.f(…)` `x[i]` | Call, member, method, index | Left to right |
| `-x` `!x` `~x` | Negation, logical not, bitwise not | Right to left |
| `*` `/` `%` | Multiplication, division, remainder | Left to right |
| `+` `-` | Addition, subtraction | Left to right |
| `<<` `>>` | Shift | Left to right |
| `<` `<=` `>` `>=` | Comparison | Left to right |
| `==` `!=` | Equal, not equal | Left to right |
| `&` | Bitwise and | Left to right |
| `^` | Bitwise xor | Left to right |
| `\|` | Bitwise or | Left to right |
| `&&` | Logical and | Left to right |
| `\|\|` | Logical or | Left to right |
| `c ? a : b` | Ternary operator | Right to left |

Bitwise operators bind less tightly than comparisons, so use parentheses. `flags & 1u == 0u` is read as `flags & (1u == 0u)`, which is an error. Write
`(flags & 1u) == 0u`. There is no unary `+`. `a--b` is read as `a -- b`, which is an error, so write `a - -b` with spaces.

### Types in arithmetic

| Operands | Type of the result |
|---|---|
| Both of the same type | That type |
| A vector and a scalar | The type of the vector |
| Vectors of the same width with different component types | The type of the **left** vector |
| Scalars, one of them `float` | `float` |
| Other scalars (a mix of `int`, `uint`, `half`) | The type of the **left** operand |

The computation uses the wider of the two component types (`int` < `uint` < `half` < `float`), and the result is converted to the type in the table.
**If the type in the table is an integer and one operand is a floating-point number, it is an error.** An integer literal becomes a `half` next to a
`half` (`2 * h`). Mixing vectors of different widths is a code-generation error. There is no arithmetic on `bool` (error). Matrices allow only
`+ - * /` between two of the same type, component by component.

The row for a vector and a scalar, and the rows with a word in bold, differ from C and HLSL. If you mix types, you get results like these:

| Expression | Type | Value |
|---|---|---|
| `1 + 2u` | `int` | 3 |
| `2u + 1` | `uint` | 3 |
| `0.5 * int3(1, 2, 3)` | Error | Write `0.5 * float3(v)` |
| `int3(1, 2, 3) + float3(0.5)` | Error | Write `float3(v) + float3(0.5)` |
| `float3(0.5) + int3(1, 2, 3)` | `float3` | 1.5, 2.5, 3.5 |
| `(0 - 1 + 0u) / 2` | `int` | 0. In C and HLSL it is 2147483647 |

If the component types differ, convert first and then compute, as in `0.5 * float3(v)`.

### Integer rules

- A result beyond 32 bits wraps around. `2147483647 + 1` is -2147483648, and `0u - 1u` is 4294967295.
- `/` drops the fraction, and `%` has the sign of the left operand. `-7 / 2` is -3, `-7 % 3` is -1 and `7 % -3` is 1. `%` on floating-point numbers
  has the sign of the left operand too.
- Division by 0 and the remainder of a division by 0 are undefined. So are `-2147483648 / -1` and `-2147483648 % -1`.
- If you compare an `int` with a `uint`, both are converted to `uint`. `-1 < 1u` is false.
- Both operands of a shift must be integers, and the result has the type of the left one. Only the lower 5 bits of the shift amount are used.
  `1 << 33` is 2. `>>` keeps the sign of an `int` and shifts zeros into a `uint`.
- `& | ^ ~` work only on integers. On `bool` they are an error. Use `&&`, `||` and `!=` instead.

### Comparison and logic

A comparison gives a `bool`. Vectors cannot be compared with each other (code-generation error). Compare the components: `a.x == b.x && a.y == b.y`.
Comparing structs or arrays is an error. `bool` allows only `==` and `!=`. If a floating-point comparison involves NaN, only `!=` is true, and all
other comparisons are false. To test for NaN, use `isnan(x)`. `x != x` works too, but in a D3D12 shader compiled with `--opt 0`, `dxc` makes the
comparison of two copies false, for example `y != x` after `let y = x;`.

`!`, `&&` and `||` accept only `bool`. If `n` is an integer, `!n` is an error. Write `n == 0u` or the like.

If the right side of `&&` or `||` contains a call to one of your functions, a method call, an atomic operation or a resource read, it is not evaluated
when the left side already decides the result. So `i < buf.len() && buf[i] > 0.0` is safe. If the right side contains none of these, both sides are
evaluated, and the result is the same. [Wave functions](#wave-functions) belong to this second case: in `c && wave_active_sum(x) > 1.0`, all lanes
take part in the sum, whatever `c` is. The name of a module constant on the right side counts as if its initializer were written there.

### The ternary operator

`c ? a : b` **always evaluates both `a` and `b`** and then selects one of them. If they are function calls, both functions are called; if they are
buffer reads, both elements are read. Even `i < n ? buf[i] : 0.0`, meant as a range check, reads out of range. If only one side may be evaluated, use
`if`.

`a` and `b` have one type. If both are numbers, `b` is converted to the type of `a`, and a scalar after a vector is used for every component. An
integer literal on either side takes the floating-point type of the other side, so `c ? 1 : 2.5` is a `float`. If a floating-point number would still
be cut to an integer (`c ? n : 2.5`, `c ? id.xy : uv`), it is an error. A `bool` next to a number, vectors of different widths, and a scalar `a` with
a vector `b` are errors too.

The condition is a `bool` or a numeric scalar. If the condition is a vector of integers or floating-point numbers, and `a` and `b` are vectors of the
same width, each component is selected separately: `a` where the component is not 0.

### Order of evaluation

- Operands and arguments are evaluated from left to right.
- An assignment evaluates the right side first and then the index on the left side. A compound assignment evaluates the index on the left side only
  once.
- The driver may fuse a floating-point multiplication and an addition into one operation (FMA), so the last digit of a result can differ.
  With `--fp-contract off`, nothing is fused ([cli.md](cli.md)).

## Built-in functions

This is the complete list. In the tables, `F` and `N` stand for sets of types, and the same letter in one row means the same type. For example,
`abs(x: N) -> N` exists for every type in `N`, as `abs(x: float) -> float`, `abs(x: int3) -> int3` and so on. For vectors, the functions work
component by component.

- `F`: `float` `half` `float2` `float3` `float4`
- `N`: `F` and `int` `uint` `int2` `int3` `int4` `uint2` `uint3` `uint4`

### Arithmetic functions

| Signature | Value | Note |
|---|---|---|
| `abs(x: N) -> N` | Absolute value | |
| `sign(x: N) -> N` | -1, 0, 1 | |
| `min(a: N, b: N) -> N` | The smaller one | If one of them is NaN, it is not defined which one you get |
| `max(a: N, b: N) -> N` | The larger one | As above |
| `clamp(x: N, lo: N, hi: N) -> N` | `min(max(x, lo), hi)` | Undefined if `lo > hi` |
| `saturate(x: F) -> F` | `clamp(x, 0, 1)` | |
| `lerp(a: F, b: F, t: F) -> F` | `a * (1 - t) + b * t` | |
| `floor(x: F) -> F` | The largest integer that is not greater than `x` | |
| `ceil(x: F) -> F` | The smallest integer that is not less than `x` | |
| `frac(x: F) -> F` | `x - floor(x)` | `frac(-0.25)` is 0.75 |

### Powers and trigonometric functions

| Signature | Value | Undefined for |
|---|---|---|
| `sqrt(x: F) -> F` | Square root | `x < 0` |
| `rsqrt(x: F) -> F` | `1 / sqrt(x)` | `x <= 0` |
| `pow(x: F, y: F) -> F` | `x` to the power of `y` | `x < 0`, and `x == 0` with `y <= 0` |
| `exp(x: F) -> F` | e to the power of `x` | |
| `exp2(x: F) -> F` | 2 to the power of `x` | |
| `log(x: F) -> F` | Natural logarithm | `x <= 0` |
| `log2(x: F) -> F` | Base-2 logarithm | `x <= 0` |
| `sin(x: F) -> F` `cos(x: F) -> F` `tan(x: F) -> F` | Trigonometric functions, in radians | |
| `asin(x: F) -> F` `acos(x: F) -> F` | Inverse trigonometric functions | `abs(x) > 1` |
| `atan(x: F) -> F` | The result is from -π/2 to π/2 | |
| `atan2(y: F, x: F) -> F` | Angle of the point (x, y). The result is from -π to π | Both 0 |

### Vector functions

| Signature | Value | Note |
|---|---|---|
| `dot(a: float2, b: float2) -> float` `dot(a: float3, b: float3) -> float` `dot(a: float4, b: float4) -> float` | Dot product | Two scalars are a code-generation error |
| `length(v: F) -> float` | Length | |
| `normalize(v: F) -> F` | `v / length(v)` | Undefined if the length is 0 |
| `cross(a: float3, b: float3) -> float3` | Cross product | Vectors of any width other than 3 are an error |
| `reflect(i: F, n: F) -> F` | `i - 2 * dot(n, i) * n` | `n` must have length 1 |

### Classification functions

| Signature | Value |
|---|---|
| `isnan(x: float) -> bool` `isnan(x: half) -> bool` | Whether `x` is NaN |
| `isinf(x: float) -> bool` `isinf(x: half) -> bool` | Whether `x` is infinite |

Passing a vector or an integer is an error.

### Arguments of different types

- **The result has the type of the first argument** (`length` and `dot` always give a `float`).
- If the first argument is a vector, the others are vectors of the same width or scalars. A scalar is used for every component: `max(v, 0.0)`,
  `lerp(a, b, 0.5)`. A scalar as the first argument with a vector after it is a code-generation error. For `dot`, either argument can be the scalar.
- The computation uses the widest type among the arguments, and the result is converted to the type of the first one. **If the result would be cut to
  an integer, it is an error.** Examples are `min(n, 0.5)`, `sqrt(n)` and `max(-1, x)`. Write `sqrt(float(n))`.
- An integer literal becomes a floating-point number, even as the first argument, if another argument is a floating-point number or if the function
  takes `F`. `sqrt(2)` is 1.414, and `min(0, x)` has the type of `x`.
- `floor`, `ceil`, `frac`, `saturate`, `lerp`, `cross` and `reflect` give an integer if all arguments are integers, literals included. None of the
  functions above takes a `bool` (error).
- If you mix `int` and `uint` in `min`, `max` or `clamp`, they are compared as `uint`. `min(-1, 1u)` is 1.

### Constructors and other functions

| Signature | Described in |
|---|---|
| `bool(x)` `int(x)` `uint(x)` `float(x)` | [Type conversion](#type-conversion) |
| `float2(…)` `float3(…)` `float4(…)` `int2(…)` `int3(…)` `int4(…)` `uint2(…)` `uint3(…)` `uint4(…)` | [Type conversion](#type-conversion) |
| `ray_make(origin: float3, tmin: float, dir: float3, tmax: float) -> ray` | [Rays and hits](#rays-and-hits) |
| `ray_query() -> ray_query` | [Ray queries](#ray-queries) |
| `atomic_add(buf[i], v: uint) -> uint` `atomic_min(buf[i], v: uint) -> uint` | [Atomic operations](#atomic-operations) |
| `wave_lane() -> uint` `wave_active_sum(x: N) -> N` | [Wave functions](#wave-functions) |

These are all the methods. You call them with a dot after the value.

| Called on | Methods | Described in |
|---|---|---|
| `buffer<T>` | `len() -> uint` | [Resources](#resources) |
| `texture2d<T>` `rwtexture2d<T>` | `size() -> uint2` | [Textures](#textures) |
| `texture3d<T>` `rwtexture3d<T>` | `size() -> uint3` | [Textures](#textures) |
| `texture2d<T>` | `load(p: int2) -> T` `load(p: uint2) -> T` `sample(s: sampler, uv: float2) -> T` | [Textures](#textures) |
| `texture3d<T>` | `load(p: int3) -> T` `load(p: uint3) -> T` `sample(s: sampler, uvw: float3) -> T` | [Textures](#textures) |
| `ray_query` | `trace` `proceed` `candidate_is_nonopaque_triangle` `commit_candidate` `committed` `committed_hit` | [Ray queries](#ray-queries) |

## Rays and ray queries

### Rays and hits

| Type | Fields |
|---|---|
| `ray` | `origin: float3`, `tmin: float`, `dir: float3`, `tmax: float` |
| `hit` | `t: float`, `primitive: uint`, `instance: uint`, `bary: float2` |

You create a ray with `ray_make(origin, tmin, dir, tmax)`. You can also fill one with 0 by writing `let r: ray;` and then assign to its fields. There
are no constructors `ray(…)` or `hit(…)`.

These are the fields of `hit`:

- `t`: the distance along the ray. The point that was hit is `r.origin + r.dir * h.t`. If the length of `dir` is not 1, `t` is measured in units of
  that length.
- `primitive`: the index of the triangle within its geometry. No field gives the index of the geometry, so if a bottom-level acceleration structure
  (BLAS) holds several geometries, you cannot tell which one was hit.
- `instance`: the index of the instance within the top-level acceleration structure (TLAS). It is not the value that the engine has assigned to the
  instance.
- `bary`: the weights of the second and the third vertex. Interpolate the values of the vertices with
  `a * (1.0 - h.bary.x - h.bary.y) + b * h.bary.x + c * h.bary.y`.

A hit contains no normal and no material. Look them up in your buffers with `primitive` and `instance`.

### Ray queries

```yiri
resource scene: accel;
resource points: buffer<float4>;
resource lit: buffer<float>;

// Shadow ray. It ends as soon as it hits anything.
fn occluded(p: float3, dir: float3, tmax: float) -> bool {
    let q = ray_query();
    q.trace(scene, flags: 0x4u, mask: 0xFFu, ray_make(p, 0.001, dir, tmax));
    while q.proceed() {
        if q.candidate_is_nonopaque_triangle() {
            q.commit_candidate();
        }
    }
    return q.committed();
}

@kernel
@numthreads(64, 1, 1)
fn shadow(@dispatch_id id: uint3) {
    let sun = normalize(float3(0.3, 0.9, 0.2));
    lit[id.x] = occluded(points[id.x].xyz, sun, 1000.0) ? 0.0 : 1.0;
}
```

You create a ray query with `let q = ray_query();`. `let q: ray_query;` does the same. A ray query is always a local variable. You cannot copy it,
assign it, pass it to a function by value, return it from a function, or put it into a struct or an array (error). If you want to move the tracing
into a function, create the ray query in that function and return only the result, like `occluded` above.

| Method | What it does |
|---|---|
| `q.trace(scene, flags, mask, r)` | Prepares the ray. `scene` is an `accel` resource, `flags` and `mask` are integers, and `r` is a `ray` |
| `q.proceed() -> bool` | Moves on to the next candidate. Returns false when there is nothing more to look at |
| `q.candidate_is_nonopaque_triangle() -> bool` | Whether the current candidate is a non-opaque triangle |
| `q.commit_candidate()` | Accepts the current candidate as a hit. Call it only when the method above returns true |
| `q.committed() -> bool` | Whether there is an accepted triangle hit. Call it after `proceed` has returned false |
| `q.committed_hit() -> hit` | The closest hit. If `committed()` is false, the value is undefined |

- Calling another method before `trace` is an error. Tracing a ray query of the same name in an inner block does not trace the outer one. Calling
  `trace` again starts from the beginning with a new ray.
- The arguments of `trace` are positional. Their names are `scene`, `flags`, `mask` and `r` (`ray` also works in place of `r`), and you can leave them
  out. A name in the wrong position is an error, so a call with `flags:` and `mask:` swapped does not compile.
- The other methods take no arguments (writing one is an error). A floating-point number or a `bool` for `flags` or `mask` is an error too.
- An opaque triangle does not appear as a candidate. It becomes a hit directly. If the whole scene is opaque, `while q.proceed() { }` is enough.
- There is no method that reads the distance or the triangle index of a candidate. You can therefore only accept all non-opaque triangles or reject
  all of them. You cannot decide for each one separately, as you would for an alpha test.
- `mask` uses the lower 8 bits. An instance is skipped if its mask and `mask` have no bit in common.

The bits of `flags` have the same values in Vulkan and DXR. Combine them with `|`.

| Value | Meaning |
|---|---|
| `0x1` | Treat all triangles as opaque |
| `0x2` | Treat all triangles as non-opaque |
| `0x4` | End at the first hit. Used for shadow rays |
| `0x10` `0x20` | Skip back-facing triangles / front-facing triangles |
| `0x40` `0x80` | Skip opaque geometry / non-opaque geometry |

**Flags that the compiler adds.** The compiler can see what a `proceed()` loop does with the candidates, and it can tell the driver so in advance. If
the loop does nothing but accept every non-opaque triangle, it adds `0x1`. If the loop accepts none, it adds `0x80`. In both cases it also skips
geometry that consists of boxes (AABBs), which a yiri kernel cannot hit anyway. If the kernel then reads only `committed()` and not the hit, it adds
`0x4`. So you do not have to write these flags yourself. A loop that counts the candidates, leaves with `break` or has another effect keeps the flags
that you have written, and with `--opt 0` the compiler adds none.

The result stays the same, with one exception. If two triangles lie at exactly the same distance, neither Vulkan nor DXR says which of them is the
hit, and the added flags can change it.

## Textures

```yiri
resource src: texture2d<float4>;
resource smp: sampler;
resource dst: rwtexture2d<float4, rgba16_float>;
resource volume: texture3d<float, r32_float>;

@kernel
@numthreads(8, 8, 1)
fn resolve(@dispatch_id id: uint3) {
    let size = dst.size();
    if id.x >= size.x || id.y >= size.y { return; }

    let uv = (float2(id.xy) + 0.5) / float2(size);
    let filtered = src.sample(smp, uv);
    let exact = src.load(id.xy);
    let fog = volume.sample(smp, float3(uv, 0.5));
    dst[id.xy] = lerp(exact, filtered, fog);
}
```

| | `texture2d` | `rwtexture2d` | `texture3d` | `rwtexture3d` |
|---|---|---|---|---|
| Sampling `.sample(s, uv)` | `float2` | Not available | `float3` | Not available |
| Reading a texel `.load(p)` | `int2`, `uint2` | Not available | `int3`, `uint3` | Not available |
| Reading and writing `t[p]` | Not available | `int2`, `uint2` | Not available | `int3`, `uint3` |
| Size `.size()` | `uint2` | `uint2` | `uint3` | `uint3` |

- **`.sample`** reads a filtered value at coordinates from 0 to 1. The sampler that the host has created decides how to filter and what happens at the
  edges. A compute shader has no derivatives, so it always reads mip 0. Integer textures cannot be filtered; use `.load` for them. On an integer 3D
  texture, `.sample` is an error. On an integer 2D texture, the compiler warns, and `--target hlsl` and `--target dxil` refuse it.
- **`.load`** reads the texel at integer coordinates from mip 0, without filtering.
- **`t[p]`** is a texel of a read-write texture. Assignment, compound assignment and assignment to a single component (`img[p].x = 1.0;`) work.
  Compound assignment and assignment to a component read the texel, change it and write it back. On a 2D texture, `img[id]` with a `uint3` is a
  code-generation error, so write `img[id.xy]`.
- **`.size()`** is the size of mip 0, in the order width, height, depth.
- Coordinates are not checked against the size of the image. Reading or writing outside the image is undefined, so limit the coordinates with `clamp`
  first.
- Indexing a `texture2d` and using `.load` or `.sample` on a `rwtexture2d` are errors. A `.sample` with a wrong number of arguments or a wrong sampler
  is an error too.
- It is an error if the type of the coordinates is not the one in the table. To read by pixel index, use `.load(id.xy)`, not `.sample`. To select a
  texel with floating-point numbers, convert them, as in `img[int2(p)]`.

The element type `T` is `float`, `int`, `uint` or a vector of these. Any other type (`half`, `bool`, matrices, structs) is an error. To store 16-bit
values, write a storage format, as in `texture2d<float, r16_float>`.

### Storage formats

As a second type argument, you can write the format of the image. The compiler then checks that the element type fits and records the format as
`format` in the manifest, and the host must bind an image of that format. If you do not write one, the host chooses the format.

| Element type | Formats |
|---|---|
| `float` | `r32_float`, `r16_float`\*, `r16_unorm`\*, `r8_unorm`\* |
| `float2` | `rg32_float`\*, `rg16_float`\*, `rg8_unorm`\* |
| `float4` | `rgba32_float`, `rgba16_float`, `rgba8_unorm`, `rgba8_snorm`, `rgba16_unorm`\*, `rgba16_snorm`\*, `rgb10a2_unorm`\* |
| `uint` | `r32_uint`, `r16_uint`\*, `r8_uint`\* |

The formats marked with \*, and `rwtexture2d` and `rwtexture3d` without a format, need additional device features ([Limits](#limits)). A name that is
not in the table is an error, and so is a format for another element type.

## Atomic operations

```yiri
struct Item {
    pos: float3,
    id: uint,
}

resource input: buffer<Item>;
resource kept: buffer<Item>;
resource counter: buffer<uint>;
resource nearest: buffer<uint>;

@kernel
@numthreads(64, 1, 1)
fn compact(@dispatch_id id: uint3) {
    if id.x >= input.len() { return; }
    let it = input[id.x];
    if it.pos.y < 0.0 { return; }

    let slot = atomic_add(counter[0u], 1u);
    if slot < kept.len() {
        kept[slot] = it;
    }
    atomic_min(nearest[it.id % nearest.len()], id.x);
}
```

| Function | What it does |
|---|---|
| `atomic_add(buf[i], v: uint) -> uint` | Adds `v` to `buf[i]` |
| `atomic_min(buf[i], v: uint) -> uint` | Stores the smaller of `buf[i]` and `v` in `buf[i]` |

Both return the value from **before** the change. The first argument must be an element of a `buffer<uint>`, written directly in the call. Struct
fields, vector components, `buffer<int>`, local arrays and textures are not accepted. The second argument must be a `uint`, so write `1u`, not `1`.

There are no other atomic operations. To subtract, use `atomic_add(buf[i], 0u - n)`. To find a maximum, work with inverted bits: collect the values
with `atomic_min(buf[i], ~v)`, and when you read the result, invert it back with `~buf[i]`.

An atomic operation protects only that one element. It does not determine when values written to other memory become visible. There are no barriers
and there is no group-shared memory, so within a dispatch, threads can exchange values only through atomic operations and wave functions. If a thread
has to read an element that another thread has written, use separate dispatches. The host inserts the barrier between dispatches.

## Divergence and wave functions

A GPU bundles threads and runs them together. The bundle is a wave (a subgroup in Vulkan), and one thread in it is a lane. A value that can differ
from lane to lane is called varying, and a value that is the same in all lanes is called uniform. When the lanes split at a varying condition, the
wave runs both sides one after the other and gets slower. This is divergence.

### `@uniform`

If you put `@uniform` on a `let`, the compiler looks at the initializer and warns if it is varying. The value and the generated code stay the same.

```yiri
resource lights: buffer<float4>;
resource tiles: buffer<uint>;

@kernel
@numthreads(64, 1, 1)
fn count_tiles(@dispatch_id id: uint3) {
    @uniform let n = lights.len();
    @uniform let count = (n + 63u) / 64u;
    tiles[id.x] = count;
}
```

| Counts as varying | Counts as uniform |
|---|---|
| All parameters of a kernel (`@group_id` too) | Literals and constants |
| All values read from resources (fields of `constant<T>` and `push<T>` too) | `.len()` and `.size()` |
| Results of a ray query, `wave_lane()`, `wave_active_sum()` | What is computed only from uniform values |
| An expression with at least one varying value, a function call with a varying argument | Parameters of functions that are not kernels |

This is a shallow check. It looks only at the initializer of the `let`. It does not see values that are assigned later, values that change inside
divergent control flow, resources that a called function reads, arguments of a struct constructor, or values that come through a local `const`. The
absence of a warning does not mean that the value is uniform.

### Wave functions

| Function | Value |
|---|---|
| `wave_lane() -> uint` | The index of this lane in its wave |
| `wave_active_sum(x: N) -> N` | The sum of `x` over the lanes that are running together at this point |

Inside an `if`, only the lanes that have entered it are included in the sum. The GPU decides how wide a wave is and how the threads are bundled. Write
the kernel so that its result does not depend on this.

## Schedules

The body of a kernel describes only what one ray does. An annotation decides how this work is split up and in what order it runs.

| Annotation | Schedule | When to use it |
|---|---|---|
| None | megakernel. One kernel runs from start to end | When you trace rays only once, or when shading is cheap |
| `@wavefront(sort: "none")` | A separate dispatch for every bounce | When you want to split by bounce but have nothing to sort by |
| `@wavefront(sort: "material")` | Every bounce traces the rays, groups the hits by the sort key and shades them | When the cost of shading differs a lot between materials |

The wavefront schedule carries the ray state from stage to stage in memory, so it has a fixed cost. If shading is cheap, the megakernel is faster. If
you compile the same source with `yiric --schedule megakernel`, `@wavefront` is ignored, so you can compare the two schedules directly.

```yiri
resource scene: accel;
resource origins: buffer<float4>;
resource radiance: buffer<float4>;
resource material_ids: buffer<uint>;

const MAX_BOUNCE = 4;

fn albedo(id: uint) -> float3 {
    let f = float(id % 8u) * 0.125;
    return float3(0.9 - f * 0.4, 0.8 - f * 0.3, 0.7 + f * 0.2);
}

@kernel
@numthreads(64, 1, 1)
@wavefront(sort: "material", sort_buckets: 8)
fn path_trace(@dispatch_id id: uint3) {
    let pos = origins[id.x].xyz;
    let dir = float3(0.0, 1.0, 0.0);
    let throughput = float3(1.0);
    let light = float3(0.0);

    for (let bounce = 0; bounce < MAX_BOUNCE; bounce += 1) {
        let q = ray_query();
        q.trace(scene, flags: 0u, mask: 0xFFu, ray_make(pos, 0.001, dir, 1000.0));
        while q.proceed() {
            if q.candidate_is_nonopaque_triangle() {
                q.commit_candidate();
            }
        }

        if q.committed() {
            let h = q.committed_hit();
            @sort_key let mat = material_ids[h.primitive];
            throughput *= albedo(mat);
            pos += dir * h.t;
            dir = normalize(dir + float3(0.01, 0.02, 0.03));
        } else {
            light += throughput * float3(0.5, 0.7, 1.0);
            break;
        }
    }

    radiance[id.x] = float4(light, 1.0);
}
```

### Arguments of `@wavefront`

Every argument is written with its name. It is an error if the name is missing or unknown, if the same name appears twice, or if a value is not in the
table (the only exception is a negative `capacity`, which causes a warning and is ignored). `@wavefront` alone uses the default for all of them.

| Argument | Value | Default | Meaning |
|---|---|---|---|
| `sort` | `"none"` or `"material"` | `"none"` | Whether the hits are sorted before shading |
| `sort_buckets` | 1 to 1024. With `--target hlsl` and `dxil`, 1 to 255 | 8 | Number of sort buckets. Hits with the same `key % sort_buckets` are grouped together. With `sort: "none"` it is not used and causes a warning |
| `capacity` | Integer of 1 or more | Ray count | Number of items that fit into the hit queue. If it is smaller than the ray count, `yiri::plan_kernel` refuses it. With `sort: "none"` there is no queue, so it has no effect and causes a warning |
| `queue` | String | `"hits"` | Name of the queue in the manifest. It has nothing to do with sorting |

Set `sort_buckets` to the number of different keys. If there are more keys than buckets, a bucket mixes several materials, and sorting helps less. If
there are more different keys than the limit, use the limit: 1024, or 255 with `--target hlsl` and `dxil`.

### The shape of the kernel

For the compiler to split a kernel into stages, the body must have the following shape. Anything else is an error.

1. The `y` and `z` of `@numthreads` are 1.
2. At the top level of the kernel body there is a `for` or `while` that contains a `trace`. This is the **bounce loop**. If there are several such
   loops, only the last one is split into stages, and the earlier ones run as a whole in the first stage. A loop inside an `if` or inside another
   loop, and a `do … while`, cannot be the bounce loop.
3. The `trace` that starts a bounce is either the only one at the top level of the bounce loop's body, or stands inside a single `if` without an
   `else`. No statement follows that `if`. Write this `trace` in the kernel itself. A `trace` inside a function does not count.
4. The first `if` after that `trace` at the same level tests `q.committed()`. You can write it as it is, put a `!` in front of it, combine it with
   other conditions through `&&` or `||`, or store it in a variable first. Do not put a `switch` before this `if`. With `sort: "none"`, the `if` is
   optional.
5. With `sort: "material"`, the first statement of the hit branch is `let h = q.committed_hit();`, and the `@sort_key let` follows directly after it.
   Leaving with `if !q.committed() { break; }` and writing the hit code after it works only with `sort: "none"`.

The rest is up to you. You can use statements before and after the loop, inner loops, `switch`, `continue` and `return`. If a bounce traces more rays,
such as shadow rays, put them into a function or into the hit branch. There they can also stand in an `if`, a loop, a `do ... while` or a `switch`.

**A ray query does not survive from one stage to the next.** Reading `q` in the following places is an error. For the hit, use the copy that you have
stored in `h`.

- A `q` that was traced before the loop, read inside the loop or after it
- A `q` that was traced inside the loop, read in the next bounce or after the loop
- With `sort: "material"`, a `q` that was traced before the sort key, read after `@sort_key`

If the stage traces `q` again but can also reach the read without doing so, you get a warning instead of an error. With `--schedule megakernel` there
are no stages, so the same source compiles.

### Sort key

Put `@sort_key` on the `let` that directly follows the one with `committed_hit()`. Its type must be `uint`. The compiler does not guess what to group
the hits by. Use the value on which the shading code branches, usually the material ID. It is an error if the key is missing with `sort: "material"`,
and also if there is a key with `sort: "none"`. In a kernel without `@wavefront`, the annotation does nothing and causes a warning, but its place and
type are checked in the same way.

### Number of bounces

The stages of a wavefront kernel do not test the condition of the bounce loop. The compiler counts the iterations of the loop and writes the number to
`bounces` in the manifest, and the host repeats the stages that many times. The number must therefore be known at compile time. The usual form is
`for (let i = 0; i < N; i += 1)`. The compiler can count a `for` that follows these rules:

- The start value, the condition and the increment use only `i` and constants. A constant is an integer literal, a module constant, or an integer
  expression made of these. The expression can use operators, `?:`, `min`, `max`, `int(…)` and `uint(…)`. Floating-point numbers, other functions and
  local variables are not allowed.
- The condition uses `<` `<=` `>` `>=` or `!=`, and the increment is an assignment such as `i += K`, `i++`, `i -= K` or `i *= K`.
- If `i` is an `int`, no `uint` is mixed in.
- The body does not change `i`.

`bounces` is then the same as the number of iterations that the loop runs in the megakernel. For `i < N; i += K` with the start value `S`, it is
`(N - S) / K`, rounded up. Loops with another condition or increment, such as `i > 0; i -= 1`, are counted up to 65535 iterations. A longer one is
treated like a loop in which only the bound is a constant (below).

This is what happens with other forms:

- If the bound is not a constant as described above, it is an error. Examples are `i < n` with an `n` that is known only at run time, `while true`,
  and `i < 4 && c` with a `c` that is known only at run time. Let the loop run up to a constant, and write the condition for leaving it early as a
  `break` in the body.
- If only the bound `N` is a constant, the compiler counts as if the loop went in steps of 1, writes this number to `bounces` and warns. Examples are
  `while i < 4`, a `for` that changes `i` in its body, and a `for` that compares an `int` `i` with the `uint` `4u`. The number is `N` for `i < N` and
  `N + 1` for `i <= N`. For a loop that counts down, it is the distance from the constant start value to `N`. This can differ from the number of
  iterations in the megakernel.
- If the loop never runs (`i < 0`), its body does not run under the wavefront schedule either. `bounces` is 1, and the compiler warns.

### Leaving the bounce loop

| Statement | Meaning |
|---|---|
| `break;` | The path of this ray ends. The remaining bounces are skipped, and the statements after the loop run |
| `continue;` | This bounce ends, and the next one begins |
| `return;` | The work for this ray ends. The statements after the loop do not run either |

The meaning is the same as in the megakernel. A `break` in an inner loop or a `switch` leaves only that loop or `switch`.

### Stages the compiler generates

These are the stages of a kernel `k`. Each stage has one entry point and one shader file. The Dispatch column says what determines the group count:
`rays` follows the ray count, `queue` follows the number of hits in the queue, and `single` runs one group.

With `sort: "none"` there are three stages.

| Entry point | Dispatch | When | What it does |
|---|---|---|---|
| `k_init` | `rays` | Once at the start | Prepares the rays. Runs the statements before the bounce loop, unless the first `k_bounce` does |
| `k_bounce` | `rays` | Every bounce | The body of the bounce loop |
| `k_resolve` | `rays` | Once at the end | The statements after the bounce loop |

With `sort: "material"` there are nine, and the seven in the middle run in this order in every bounce.

| Entry point | Dispatch | When | What it does |
|---|---|---|---|
| `k_init` | `rays` | Once at the start | Prepares the rays. Runs the statements before the bounce loop, unless the first `k_generate` does |
| `k_queue_reset` | `single` | Every bounce | Empties the queue |
| `k_generate` | `rays` | Every bounce | The body from its start to the sort key. Rays that miss finish the body here, and hits go into the queue |
| `k_prepare_dispatch` | `single` | Every bounce | Writes the arguments of the indirect dispatches from the number of hits |
| `k_sort_count` | `queue` | Every bounce | Counts the hits in each bucket |
| `k_sort_offsets` | `single` | Every bounce | Computes where each bucket starts |
| `k_sort_scatter` | `queue` | Every bounce | Moves the hits into bucket order |
| `k_shade` | `queue` | Every bounce | The rest of the body, after the sort key |
| `k_resolve` | `rays` | Once at the end | The statements after the bounce loop |

If the statements before the bounce loop only read and compute, the first bounce usually runs them, and `k_init` only marks the rays as new. This
saves writing the ray state to memory and reading it back.

Not every stage has work in every bounce. In most kernels, `k_generate` also counts the hits in each bucket, and `k_prepare_dispatch` computes where
each bucket starts and empties the queue for the next bounce. Then `k_queue_reset` is needed only in the first bounce, and `k_sort_count` and
`k_sort_offsets` are not needed at all. The manifest says so in the field [`rounds`](host-contract.md#stages), and the host leaves these stages out.
In a kernel with a very large ray state, all seven stages have work in every bounce.

The compiler also declares the buffers that the stages use, and the host [allocates them](host-contract.md#generated-buffers). These generated buffers
get the slot numbers after your own resources, and they are marked `"generated": true` in the manifest. The numbers of your resources do not change.

| Buffer | Present with | Contents |
|---|---|---|
| `yiri_k_state` `yiri_k_state1` `yiri_k_state2` … `yiri_k_alive` | Both | The state of each ray, divided among several buffers |
| `yiri_k_header` | `sort: "material"` | The number of hits, and the count and the start position of each bucket |
| `yiri_k_items` `yiri_k_sorted` | `sort: "material"` | The hit queue and the sorted queue |
| `yiri_k_dispatch` | `sort: "material"` | The arguments of the indirect dispatches |
| `yiri_k_runs` | `sort: "material"` with a very large ray state | The counters of the sort |

How many buffers there are for the ray state, and what each one contains, is not promised. The manifest lists the buffers of each kernel. If a
resource of yours is called `yiri_k_alive`, `yiri_k_runs`, or `yiri_k_state` with a number, the generated buffer gets another name. The other names in
the table cause an error.

[host-contract.md](host-contract.md) explains how the host allocates the buffers and dispatches the stages.

### Keeping the ray state small

The ray state contains only the values that have to pass from one stage to another. These are variables that are set before the loop and read inside
or after it, variables that carry a value from one bounce to the next, and, with `sort: "material"`, variables that are set before the sort key and
read after it. Each field of a struct is considered on its own. You can see the size in the manifest: add up the `stride` of all buffers with
`domain: "rays"`. This memory is read and written in every bounce, so the smaller it is, the better.

- Some values are not stored, because each stage can get them again: constants, values that a few integer operations compute from `@dispatch_id`, like
  `let idx = id.x;`, fields of `constant<T>` and `push<T>`, the `len()` of a buffer and the `size()` of a texture. This holds for a variable that is
  set only once, before the loop.
- Results of floating-point operations, values read from buffers, and system values other than `@dispatch_id` are stored.
- The state cannot hold `half`. The same is true for a `ray` that is a field of a struct, and for arrays of 3-component vectors, matrices, `ray` or
  `hit`. All of these are code-generation errors. A `ray` in a variable of its own can be stored.

### Differences between the two schedules

Both schedules do the same computation for each ray. However, there are these differences:

- The driver fuses multiplications and additions in different places, so the last digit of a floating-point result can differ. With
  `--fp-contract off`, nothing is fused, but for a large kernel the last digits can [still differ](host-contract.md#schedules-and-results).
- The rays run in a different order. A kernel that relies on the value returned by `atomic_add`, or on a buffer that another ray has written, gives
  different results.
- In each stage, a wave consists of different rays, so `wave_lane` and `wave_active_sum` have different values.
- Under the wavefront schedule, the `y` and `z` of `@dispatch_id` are 0. Code that the compiler generates filters out the threads beyond the ray
  count. In a megakernel, the kernel has to do this itself.

## Modules and imports

You can keep functions, structs and constants in another file and import them. Each file is one module. Write a library in `lighting.yiri`,

```yiri
// lighting.yiri
const PI = 3.14159265;

fn lambert(normal: float3, to_light: float3) -> float {
    return max(dot(normal, to_light), 0.0) / PI;
}
```

and import it in the file with the kernel.

```yiri
import lighting;

resource normals: buffer<float4>;
resource shade: buffer<float>;

@kernel
@numthreads(64, 1, 1)
fn light_points(@dispatch_id id: uint3) {
    if id.x >= normals.len() { return; }
    shade[id.x] = lambert(normals[id.x].xyz, float3(0.0, 1.0, 0.0));
}
```

`import name;` looks for `name.yiri`. It looks first in the directory of the importing file and then, in order, in the directories listed in the
environment variable `YIRI_LIB`. The directories are separated by `;` or `:`. A `:` that follows a drive letter, as in `C:\lib`, is not a separator.
If a library imports another file, the search for that file starts in the directory of the library. You cannot use a path or a string. If the file is
not found, it is an error, and the message lists the directories that were searched.

- If the same file is imported several times, it is read only once. Two files can import each other.
- All imported names go into one set. This includes the names that a library imports. There are no namespaces, so two declarations with the same name
  are an error.
- An imported file cannot contain `resource` or `@kernel` (error). The order of the resources determines the binding numbers, so they are declared
  only in the main file.
- A function in a library can use a resource that the main file declares, by its name. If the main file does not declare that name, it is an error.
  There is one exception: a library function that no chain of calls reaches, neither from a function of the main file nor from the initializer of a
  module constant, may use undeclared names. Such a function is left out of the output. Any other mistake in syntax or types is an error in these
  functions too.

## Host profile

yiri has a separate part for writing programs that run on the CPU. The compiler `yiric` is written in it. You do not need it to write kernels.

```yiri
module hello;

fn fact(n: int) -> int {
    if n <= 1 { return 1; }
    return n * fact(n - 1);
}

fn main() -> int {
    let names: vec<string> = vec_new();
    names.push("yiri");
    let ages: map<int> = map_new();
    ages.set(names[0], fact(3));
    if ages.has("yiri") {
        print(names[0] + " " + int_to_str(ages.get("yiri")) + "\n");
    }
    return 0;
}
```

A file with a `module name;` line is a host file. So is a file without any `@kernel` that has a function marked `@host` or an `enum`. **Do not write a
`module` line in a kernel file.** The file would be read as a host file, and both compiling and `--check` report the error
``the `module` line makes this a host file``, which points to that line.

`yiric hello.yiri --target cpp -o out/hello` turns a host file into one C++ source file. It does not check the types, so run
`yiric hello.yiri --check` first. [cli.md](cli.md#host-profile) describes how to build the C++ source.

These are the differences from kernels:

- `int` and `uint` are 64-bit integers, and `float` is a 64-bit floating-point number. There is a type `string`: `+` joins two strings, `==` compares
  them, and `s[i]` is a byte.
- There are `vec<T>` and `map<T>` (its keys are strings). There are no arrays `T[N]`, no vectors, no matrices, no `half`, no resources, and none of
  the built-in functions described above.
- A `let` without an initializer is not filled with 0. Write an initializer for numbers and `bool`. `string`, `vec` and `map` start empty.
- Recursion is allowed. The program starts at `fn main() -> int`.
- You can declare an `enum`, but nothing more. There is no expression that uses its values, so use integer `const` declarations instead. In a file
  with a kernel, an `enum` causes a warning.

| Called on | Methods |
|---|---|
| `string` | `len()`, `byte(i)`, `slice(a, b)` |
| `vec<T>` | `len()`, `push(x)`, `clear()`, `v[i]` |
| `map<T>` | `has(k)`, `get(k)`, `set(k, x)`, `m[k]` |

| Function | What it does |
|---|---|
| `print(s)` `eprint(s)` `fail(s)` | Writes to standard output / writes to standard error / writes to standard error and ends the program with exit code 1 |
| `args() -> vec<string>` `env_get(name) -> string` | The command-line arguments (number 0 is the name of the program), an environment variable (an empty string if it does not exist) |
| `read_file(path) -> string` `write_file(path, data)` `try_write_file(path, data) -> bool` `file_exists(path) -> bool` `remove_file(path)` `make_dirs(path) -> bool` | Files and directories. If `read_file` or `write_file` fails, the program ends. `try_write_file` does not end it but returns false |
| `run_cmd(cmd) -> int` `run_argv(exe, args) -> int` | Runs another program and returns its exit code |
| `run_all(exe, argvs) -> vec<string>` | Runs a program once for each argument list in `argvs`, a `vec<vec<string>>`, several at a time. The result has three strings for each list, in the order of the lists: the exit code, the standard output and the standard error |
| `int_to_str(v) -> string` `float_to_str(v) -> string` `parse_int(s) -> int` `parse_float(s) -> float` | Conversion between numbers and strings |
| `str_len(s) -> int` `str_byte(s, i) -> int` `str_slice(s, a, b) -> string` `str_eq(a, b) -> bool` `str_from_byte(c) -> string` `str_push(inout s, x)` | Strings. `str_push` appends `x` to `s` |
| `bytes_push_u32(inout b, w)` `bytes_u32_at(b, i) -> int` | Appends a 32-bit integer to a `string` that is used as a sequence of bytes, and reads one from it |
| `f32_round(x) -> float` `f32_bits(x) -> int` `f32_from_bits(b) -> float` `i32_wrap(x) -> int` `u32_wrap(x) -> int` | Emulates the 32-bit arithmetic of the GPU |
| `vec_new()` `map_new()` | An empty `vec` and an empty `map` |
| `vec_grow(inout v, n, x)` | Appends `x` to the `vec` `v` until it has `n` elements |
| `val_take(inout x)` | Returns the value of `x` and leaves `x` empty (a number becomes 0). Use it to move a large value without copying it |

## Limits

| What | Limit | Beyond it |
|---|---|---|
| Length of an array | 2147483647. In practice, GPU memory and the driver set a lower limit | Error |
| Elements in one array constructor | 65532 with `--target spirv` | Error. Use two arrays, or read the values from a `buffer` |
| Size of one element of a `buffer<T>` | 2048 bytes with `--target hlsl` and `dxil` | Error |
| `push<T>` | 128 bytes, one per file | Error |
| Chain of module constants that use each other | None. Only a constant that calls your functions, or in which `&&` or `\|\|` skips its right side, can lead through at most 399 other constants | Error |
| `@numthreads` | The product of the three must fit in 32 bits. With `--target hlsl` and `dxil`, `z` is at most 64 and the product at most 1024 | Error. The compiler does not check the limits of the device. Vulkan guarantees 128, 128 and 64 for the three axes and a product of 128 on every device |
| Group count of a dispatch | 65535 per axis. This is the limit of D3D12 and the value that Vulkan guarantees | The compiler does not check it |
| Nesting in the source | 500 levels. From the body of the function on, every block and every `else if` counts as one level. In the expression inside them, every pair of parentheses, argument, index, field, unary operator and value of `?:` counts as one more. Types can also be nested 500 levels deep | Error |
| Blocks nested in a kernel | 1000 levels, counted through the functions that it calls. With `--target hlsl` and `dxil`, 256 levels of braces in the HLSL, in which the body of the kernel and every `else if` count too | Error |
| Operators in a row in one expression | 49999. A row such as `a + b + c + …` is one level of nesting, however long it is | Error |
| Calls that a kernel makes | 100000. A call inside a function counts again for every place that calls the function. A call in a loop counts once. For a module constant that calls functions, the limit is the same | Error. Compiling gets slow long before that |
| Functions with an early `return` that call each other in a chain | None | From a few hundred functions on, compiling takes very long |
| `sort_buckets` | 1024. With `--target hlsl` and `dxil`, 255 | Error |

The following limits are so high that you will hardly ever meet them. Beyond them, there is an error too: 65535 characters in a name, 16383 fields in
a struct, 255 levels of structs inside structs, 255 parameters in a function, 16383 labels in a `switch`, and 5000 files in a chain in which each file
imports the next. One element of a buffer must be smaller than 4 GB, and a bounce loop must run fewer than 2^32 times.

Shaders are written as SPIR-V 1.6 for Vulkan 1.3 and as DXIL for shader model 6.5. The following need additional device features:

| What you use | What it needs on Vulkan |
|---|---|
| Ray queries | `rayQuery` of `VK_KHR_ray_query` |
| `half` | `shaderFloat16`. In a `buffer<T>` also `storageBuffer16BitAccess`, in a `constant<T>` also `uniformAndStorageBuffer16BitAccess` |
| Reading / writing a `rwtexture2d` or `rwtexture3d` without a format | `shaderStorageImageReadWithoutFormat` / `shaderStorageImageWriteWithoutFormat` |
| Formats marked with \* in [Storage formats](#storage-formats) | `shaderStorageImageExtendedFormats` |
| `wave_lane` / `wave_active_sum` | Basic / arithmetic subgroup operations in the compute stage |
| `@wavefront(sort: "material")` | Ballot subgroup operations in the compute stage |

On D3D12, ray queries need raytracing tier 1.1.

## Undefined behavior

The compiler does not prevent any of this, so the kernel has to avoid it:

- Reading or writing beyond the length of a buffer or the size of a texture
- Several threads writing to the same buffer element or texel without atomic operations, or one thread reading it while another one writes to it
- Dividing an integer by 0, the remainder of a division by 0, `-2147483648 / -1`, `-2147483648 % -1`
- Converting a floating-point number outside the range of the integer, or NaN, to an integer
- Arguments outside the ranges in the tables of the built-in functions (`sqrt` of a negative number, `normalize` of a vector of length 0 …)
- A function with a return value that ends without a `return`
- The value of `committed_hit()` when `committed()` is false
- Reading a ray query on a path without a `trace`. This applies to a `q` that is traced only inside an `if` and read after it, and to a wavefront
  kernel with the warning `may not be traced in the stage of`

The following, however, is defined. Integers wrap around when they overflow. A shift uses only the lower 5 bits of the amount. The index of an array
or a vector is clamped to the last element. A `let` without an initializer is 0.

## Warnings

The following compiles, but it is better not to leave it as it is. The table gives only the essential part of each message.

| Warning | What it means and what to do |
|---|---|
| `` `@uniform` binding has a varying initializer `` | The value can differ from lane to lane. Remove `@uniform` or change the expression |
| `the value is converted to` | The written type and the type of the initializer differ, so the value changes. Write the initializer in the written type |
| `keeps the type` | The type written on a `const` in a function has been ignored |
| `type mismatch`, `undefined name`, `unknown field`, `unknown type`, `is out of range`, `is negative`, `would be cut`, `invalid swizzle` | As a warning, this means that a module constant is declared incorrectly. If a kernel uses it, the warning usually becomes an error. Do not use the constant until you have corrected it |
| `does not fit`, `is too large for` | A literal is outside the range of its type and becomes another value or infinity. Add `u` or change the value |
| `can reach its end without a` | A function with a return value can end without a `return`. The result is then undefined, so put a `return` at the end |
| ``changes a `const` `` | A field or a component of a constant is being changed. Use `let` |
| `recursion is not allowed in kernels` | As a warning, this means recursion among functions that no kernel calls, or a call that the compiler has removed. If a kernel reaches it, it becomes an error, so use a loop instead |
| `is never called` | The function has the same name as the constructor of a type. Rename it |
| ``the declaration `fn …` `` | A function declaration without a body differs from the definition, or there is no definition. Correct the declaration or remove it |
| `has the name of a built-in type` | A struct named `ray` or `hit` is used in place of the built-in type, or a struct has the name of a resource type such as `buffer`. Rename it |
| `holds no data, so no kernel can use it` | The struct in a `buffer<T>` or `constant<T>` holds no data. Add a field |
| `texels cannot be filtered` | `.sample` is used on an integer texture. Read it with `.load` |
| ``a `let` cannot hold a resource`` | A variable is declared with the type of a resource. The compilation then fails |
| `this statement does nothing` | The result of an operation is not used. If you wanted to assign, write `=` instead of `==` |
| `does nothing in a kernel file` | An `enum` has no effect in a file with a kernel. Write a `const` for each value |
| `may not be traced in the stage of` | There is a path on which a ray query that was traced in another stage is read |
| `cannot be counted` | `bounces` can differ from the number of iterations in the megakernel |
| `the plan of the host lists every dispatch of every round` | The bounces are too many for the plan of the host, which holds at most 1,048,576 dispatches. Lower the bound of the loop, or let the host request fewer `bounces` |
| `never runs` | The condition of the bounce loop is false from the start, so the body does not run |
| `capacity is ignored`, `must be positive`, `sort_buckets is ignored`, `does not choose sorting`, `` `@sort_key` is ignored `` | An argument of `@wavefront` does not have the intended effect |
| `does nothing`, `is ignored on parameter`, `takes no arguments; the ones given here are ignored`, ``duplicate `@…` `` | The annotation or its argument does nothing. Move it to the place that the message names, or remove it |
| `is an HLSL reserved word` | The declaration gets another name in the HLSL |
| `unterminated`, `unknown escape`, `has no digits`, `has more than 64 bits` | A comment, a string or a number is written incorrectly |

With `--deny-warnings`, the compilation fails if there is at least one warning ([cli.md](cli.md)).

## What the language does not have

- Ray tracing pipelines (raygen, closest-hit and miss shaders and shader tables), access to the data of a candidate, intersection with shapes that are
  not triangles
- Raster pipelines, and concepts of an engine such as cameras, windows and scenes
- Group-shared memory and barriers
- Pointers and references (except `inout`), recursion, function overloading, generics, macros, conditional compilation, namespaces
- Arrays of resources and bindless resources, read-only buffers, selection of a mip level, cube maps and array textures
- Reinterpreting the bits of a value as another type (`asuint`, `asfloat`), packing of 16-bit floating-point numbers (`f32tof16`)
- Vectors of `bool` and `half`, 64-bit numbers in kernels
- Assignment and `++` inside expressions, the comma operator, `goto`, `break` with a label
- Schedules that use several queues

For functions that HLSL and GLSL have and yiri does not, write this instead:

| Missing | Instead |
|---|---|
| `step(e, x)` | `x >= e ? 1.0 : 0.0` |
| `smoothstep(a, b, x)` | `let t = saturate((x - a) / (b - a));` and then `t * t * (3.0 - 2.0 * t)` |
| `round(x)` | `floor(x + 0.5)`. A value exactly halfway is rounded up |
| `trunc(x)` | `float(int(x))`. Correct only within the range of `int` |
| `fmod(x, y)` | `x % y` |
| `distance(a, b)` | `length(a - b)` |
| `mad(a, b, c)` | `a * b + c` |
| `rcp(x)` | `1.0 / x` |
| `any(v)` | `v.x != 0u \|\| v.y != 0u` |
| `all(v)` | `v.x != 0u && v.y != 0u` |
| `mul(m, v)` | A `dot` for each row ([Matrices](#matrices)) |
| `InterlockedMax` | `atomic_min` with inverted bits ([Atomic operations](#atomic-operations)) |

Some functions have a different name than in GLSL. `mix` is `lerp`, `fract` is `frac`, `inversesqrt` is `rsqrt`, and `atan` with two arguments is
`atan2`.

## Grammar summary

`{ }` means zero or more times, `[ ]` means optional, and `|` separates alternatives. What is in quotes is written literally.

```text
file        = { declaration }
declaration = "import" name ";"
            | "resource" name ":" type ";"
            | "const" name [ ":" type ] "=" expression ";"
            | "struct" name "{" [ field { "," field } [ "," ] ] "}"
            | { annotation } "fn" name "(" [ parameter { "," parameter } [ "," ] ] ")" [ "->" type ] ( block | ";" )
            | "module" name ";"                                      (host profile)
            | "enum" name "{" [ name { "," name } [ "," ] ] "}"      (host profile)
field       = name ":" type
parameter   = { annotation } [ "inout" ] name ":" type
annotation  = "@" name [ "(" [ value { "," value } [ "," ] ] ")" ]
value       = [ name ":" ] [ "-" ] literal
type        = name [ "<" type [ "," type ] ">" ] [ "[" integer "]" ]

block       = "{" { statement } "}"
statement   = { annotation } "let" name [ ":" type ] [ "=" expression ] ";"
            | "const" name [ ":" type ] "=" expression ";"
            | "if" expression block [ "else" ( block | if-statement ) ]
            | "while" expression block
            | "do" block "while" expression ";"
            | "for" "(" let-statement expression ";" assignment ")" block
            | "switch" expression "{" case { case } "}"
            | "break" ";" | "continue" ";" | "return" [ expression ] ";"
            | assignment ";" | expression ";"
case        = label { label } statement { statement }
label       = "case" expression ":" | "default" ":"
assignment  = expression assignment-operator expression | expression "++" | expression "--" | "++" expression | "--" expression

expression  = binary [ "?" expression ":" expression ]
binary      = unary { binary-operator unary }                        (precedence: see the table above)
unary       = ( "-" | "!" | "~" ) unary | postfix
postfix     = primary { "(" arguments ")" | "." name [ "(" arguments ")" ] | "[" expression "]" }
primary     = literal | name | "(" expression ")" | name "[" integer "]" "(" arguments ")"    (the last one is an array constructor)
arguments   = [ [ name ":" ] expression { "," [ name ":" ] expression } [ "," ] ]
```
