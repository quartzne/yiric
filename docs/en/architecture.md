# Architecture

This document explains how `yiric` turns source code into SPIR-V and DXIL, in what steps the compiler itself is built, what the runtimes and the tests
do, and where the code for all of this is in the repository. It is for people who want to know how the compiler works or who want to change it. You do
not need it to write kernels or to use them in an engine.

The rules to follow when you change the compiler, and how to add a test, are in [docs/agents/compiler.md](../agents/compiler.md) (English only).

## Overview

```text
kernel.yiri ----> lexer, parser --+
kernel.xml -----> xml ------------+----> AST
                                          |
                                     import, sema
                                          |
                                      tir_build
                                          |
                                         TIR
                                          |
                                      tir_wave ---------> kernel.yiri.json
                                          |
                                       tir_opt
                                          |
                         +----------------+----------------+
                         |                                 |
                   tir_spv, spv                      tir_hlsl, dxc
                         |                                 |
                kernel.<entry>.spv                kernel.<entry>.dxil
```

1. Read the source and build the syntax tree (AST), merge the imported files, and check names, types and the rules for kernels.
2. Turn the AST into TIR. TIR is an intermediate representation in SSA form in which every value has a type. All later steps read and change TIR.
3. Split `@wavefront` kernels into stages and generate the manifest.
4. Optimize each stage.
5. Turn the TIR into SPIR-V or HLSL. DXIL is this HLSL, compiled with `dxc`.

The compiler uses no external tool to produce SPIR-V. The two targets are the same up to step 4. The manifest comes from step 3, so it does not depend
on the target.

## Where things are in the repository

| Directory | Contents |
|---|---|
| `selfhost/compiler/` | The compiler `yiric`, written in yiri |
| `selfhost/probes/` | Small programs that test the [host profile](language.md#host-profile) |
| `cpp/src/` | The [seed compiler](#bootstrap), which compiles the compiler for the first time, and `host_rt.cpp` and `pool_alloc.cpp`, which the compiler uses when it runs |
| `cpp/vm/` | `yiri_jit`, which runs host-profile programs directly |
| `cpp/cli/` | The command-line program `yiri` |
| `cpp/manifest/` | The library `yiri::manifest`, which reads a manifest and plans the dispatches |
| `cpp/runtime/vk/`, `cpp/runtime/dx12/` | The reference runtimes `yiri::runtime_vk` and `yiri::runtime_dx12` |
| `cpp/bench/`, `cpp/viewer/` | The benchmark and the viewers for Windows |
| `cpp/include/` | C++ headers. Only [some of them are installed](compatibility.md#what-is-installed) |
| `schema/` | The JSON schema of the manifest |
| `examples/`, `samples/` | Example kernels, and two C++ examples: one renders a picture, the other only reads a manifest |
| `lib/` | Kernel libraries to import, and the denoiser |
| `bench/kernels/` | The kernels of the benchmark. `control/` contains the hand-written HLSL that they are compared with |
| `tests/`, `cpp/tests/` | Inputs and golden files of the tests, C++ tests |
| `cmake/` | Bootstrap, registration of the tests, installation |
| `scripts/`, `tools/` | Scripts for development, and the [VS Code extension](../../tools/vscode-yiri/README.md) |

All `.yiri` files that are named below without a directory are in `selfhost/compiler/`.

## Compilation steps

`main.yiri` reads the command line and calls one step after the other. Each step has an option that prints its intermediate result. All options are
listed in [Command-line tools](cli.md#options).

### Reading

`lexer.yiri` turns the source into tokens, and `parser.yiri` turns the tokens into the AST. With `--from-xml`, `xml.yiri` builds the same AST from an
[XML document](xml-interchange.md). The later steps do not know which of the two the input was.

For a host file, `hostcpp.yiri` writes C++ source directly from the AST after the imports are merged, and the compilation ends there. The steps from
TIR on apply only to kernels.

### Imports and checks

`main.yiri` finds and reads the imported files. It merges all declarations into one unit, first the imported ones and then those of the input file.
`reach.yiri` finds the imported functions that no chain of calls from the input file reaches. If such a function uses a name that is not declared,
this is not an error, and the function is left out of the output.

`sema.yiri` checks names, types, and the rules for kernels and `@wavefront`. `const_rec.yiri` finds recursion through three or more functions.
Optimization may remove such calls, so `const_rec.yiri` builds the TIR, optimizes it, and decides by the calls that are left. `diagnostics.yiri`
produces the line and column of the diagnostics, and the JSON.

If there are no errors, `sema.yiri` makes a table with the type of every expression. The next step does not infer the types again but reads this
table. `--dump-types` prints it.

### TIR

`tir_build.yiri` turns statements into TIR, and `tir_build_expr.yiri` does the same for expressions. A small kernel shows what this looks like.

```yiri
resource src: buffer<float>;
resource dst: buffer<float>;

@kernel
@numthreads(64, 1, 1)
fn twice(@dispatch_id d: uint3) {
    let i = d.x;
    if i < dst.len() {
        dst[i] = src[i] * 2.0;
    }
}
```

With the kernel above saved as `double.yiri`, this is the output of `yiric double.yiri --emit-tir`. The option prints the TIR before optimization.

```text
global @src: ptr<storage_buffer, buffer<f32>> set(0) binding(0)
global @dst: ptr<storage_buffer, buffer<f32>> set(0) binding(1)
global @dispatch_id: ptr<input, u32x3> builtin(global_invocation_id)

fn twice() -> void kernel(64, 1, 1) {
^0:
    %d.0 = var ptr<function, u32x3>
    %i.1 = var ptr<function, u32>  ; src 127
    %2 = load u32x3 @dispatch_id
    store %d.0, %2
    %3 = access ptr<function, u32> %d.0, i32 0  ; src 135
    %4 = load u32 %3  ; src 135
    store %i.1, %4  ; src 127
    %5 = load u32 %i.1  ; src 147
    %6 = buf_len u32 @dst  ; src 151
    %7 = lt bool %5, %6  ; src 147
    selection_merge ^2
    br_cond %7, ^1, ^2  ; src 144
^1:
    %8 = load u32 %i.1  ; src 184
    %9 = res_elem ptr<storage_buffer, f32> @src, %8  ; src 180
    %10 = load f32 %9  ; src 180
    %11 = mul f32 %10, f32 2.0  ; src 180
    %12 = load u32 %i.1  ; src 175
    %13 = res_elem ptr<storage_buffer, f32> @dst, %12  ; src 171
    store %13, %11  ; src 171
    br ^2  ; src 144
^2:
    ret
}
```

- Resources are globals, and they get their `binding` in the order of declaration. Kernel parameters with an annotation become `builtin` inputs.
- Every local variable is a `var`, which is read with `load` and written with `store`. Optimization turns these into values.
- Every instruction states the type of its result. There are no implicit conversions. A conversion that the source leaves out, for example where a
  `float` and an `int` variable are added, appears as a `convert` instruction.
- The control flow is structured, as in SPIR-V. A block that branches names the block where the paths meet again, with `selection_merge` or
  `loop_merge`.
- `; src 180` gives the place in the source that the instruction comes from, as a byte offset.

The data structures and the functions that build them are in `tir.yiri`, and the code that prints them as text is in `tir_dump.yiri`.
`tir_verify.yiri` checks whether the TIR follows its rules: whether every block ends in a branch or `ret`, whether a value is defined before it is
used, whether the control flow is structured, and whether the types of the operands are correct. The compiler runs this check after it has built the
TIR, after it has split the kernels into stages, and after optimization. If the check fails, the fault is in the compiler, not in the kernel, and the
compiler stops without writing any shaders.

Some mistakes in a kernel show up only when the TIR is built or when the kernel is split into stages. Examples are an expression that compares two
vectors with `==`, and a bounce loop that cannot be split. These errors are also reported with their line and column in the source (`low_diag.yiri`).
`--check` goes as far as the split into stages, exactly like a compilation. Both call the same function in `lower.yiri`, so they report the same
errors. With `--target hlsl` or `--target dxil`, `--check` goes on until just before the files are written.

### Optimization

`tir_opt.yiri` runs the passes in the following order. With `--opt 0`, it runs none of them.

1. Remove unreachable blocks.
2. Expand all function calls in place (inlining). Kernels cannot contain recursion, so no calls are left. Drop the functions that no kernel reaches.
3. Turn local variables into SSA values (mem2reg). Structs are split into their fields, and vectors are handled as a whole.
4. Repeat the following until nothing changes, but at most twelve times:
   - Fold constants and simplify expressions.
   - Remove empty `if` and `switch` statements, replace a loop that runs only once with its body, and join blocks that follow each other in a straight
     line.
   - Do step 3 again.
   - Merge equal computations into one.
   - Within a block, do not read memory again that has already been read or written.
   - Remove instructions whose result is not used.
5. Turn the body of a small loop that reads neighbouring elements of a buffer, as a filter does, into one block without branches (`flatten`). Then do
   step 4 once more.
6. Add flags to the ray queries, as the language reference describes in [Ray queries](language.md#ray-queries) (`ray-flags`). The reference also names
   the one case in which a flag can change the result.

With `--opt 1`, the kernel above becomes the following. The globals are unchanged and are left out here.

```text
// ...
fn twice() -> void kernel(64, 1, 1) {
^0:
    %0 = load u32x3 @dispatch_id
    %1 = extract u32 %0, 0  ; src 135
    %2 = buf_len u32 @dst  ; src 151
    %3 = lt bool %1, %2  ; src 147
    selection_merge ^2
    br_cond %3, ^1, ^2  ; src 144
^1:
    %4 = res_elem ptr<storage_buffer, f32> @src, %1  ; src 180
    %5 = load f32 %4  ; src 180
    %6 = mul f32 %5, f32 2.0  ; src 180
    %7 = res_elem ptr<storage_buffer, f32> @dst, %1  ; src 171
    store %7, %6  ; src 171
    br ^2  ; src 144
^2:
    ret
}
```

The compiler makes no transformation that could give a value different from the one the GPU computes. It does not turn `x * 1.0` into `x`, and it does
not compute floating-point divisions or functions such as `sin` in advance. It does not remove instructions that write to a buffer, it does not move
instructions out of a loop, and it does not unroll loops.

Only step 5 moves instructions from one branch to another. A loop over the neighbours of a pixel often skips some of them with `continue`. Each branch
then makes the GPU wait for the memory that was read before it. After step 5 the whole body runs for every neighbour, and the results that the source
would have skipped are thrown away. The GPU can therefore fetch the elements of several iterations at once. Where the source would have skipped a
read, the loop reads an element that it has already read or written, so it never reads outside the buffer. The compiler does this only if the number
of iterations is a small constant and the body has no effect that another thread could see. The loop usually gets faster. It can get slower if nearly
all neighbours are skipped. `YIRI_OPT_SKIP=flatten` [switches the step off](cli.md#environment-variables), so that you can compare.

With `--fp-contract off`, floating-point additions, subtractions and multiplications are marked after optimization. The mark becomes `NoContraction`
in SPIR-V and `precise` in HLSL. In HLSL, divisions and the built-in functions that `dxc` expands into several operations (`dot`, `normalize`, `lerp`
and others) also get `precise`.

With `--tir-verify-each`, the TIR is checked after every pass. If something is wrong, the compiler prints the name of the pass and stops. Use this to
find out which pass is at fault.

| File | Passes |
|---|---|
| `tir_opt.yiri` | Order of the passes, the marks of `--fp-contract off` |
| `tir_opt_inline.yiri` | Inlining, dropping unused functions |
| `tir_opt_mem.yiri` | mem2reg, not reading memory again |
| `tir_opt_fold.yiri` | Constant folding, simplification |
| `tir_opt_cfg.yiri` | Cleaning up blocks, merging equal computations, removing unused instructions |
| `tir_opt_flat.yiri` | Loops that read neighbouring elements (step 5) |
| `tir_opt_ray.yiri` | Ray flags (step 6) |
| `tir_opt_core.yiri` | Data and helpers that the passes share |

### Writing SPIR-V

`tir_spv.yiri` handles the instructions and the module, `tir_spv_ty.yiri` handles the types and the memory layout. The compiler writes one SPIR-V 1.6
module for each entry point and includes only the globals that this entry point reaches. The capabilities are collected from the instructions and
types that are actually used.

`buffer<T>` has the std430 layout, `constant<T>` has the std140 layout. The same struct therefore has different types in SPIR-V, depending on whether
it is in a buffer, in a constant buffer or in a local variable. When a struct is read or written as a whole, this also produces a copy between the two
types (`OpCopyLogical`).

`%` on `int` is written as `x - x / y * y`, because on Vulkan the remainder instruction of SPIR-V has no defined value for negative operands. SPIR-V
requires that all blocks in the part of a loop that holds its `step` (the continue construct) lead back to the start of the loop. `tir_spv_cont.yiri`
repairs blocks that do not.

`spv.yiri` is a SPIR-V writer that knows nothing about TIR. It collects the instructions in the order that SPIR-V prescribes, and writes them as a
binary or prints them as assembly. The numbers and names of the instructions are in `spv_ops.yiri`. `scripts/gen-spv-ops.py` generates this file from
the Khronos grammar file, so do not edit it by hand.

### HLSL and DXIL

`tir_hlsl.yiri` turns TIR into HLSL. It rebuilds `if`, loops and `switch` from the blocks, and it writes a value that is used only once directly into
the expression. Names that clash with HLSL reserved words, types or built-in functions are changed. The kernel `twice` from above comes out like this:

```hlsl
// ...
    if (_1 < _2)
    {
        dst[_1] = (src[_1] * 2.0f);
    }
```

The layout of structs in HLSL differs from std430. `tir_hlsl_lay.yiri` inserts padding fields `yiri_pad<n>` where they are needed, so that the offsets
and the `stride` match the manifest. With `--target hlsl` and `--target dxil`, `hlsl_new.yiri` refuses resources for which this is not possible. [Host
contract](host-contract.md#element-layout-and-stride) says which resources these are. Other kernels that D3D12 does not accept, for example because of
the size of the thread group or because they never end, are refused here too.

`hlsl_new.yiri` writes the files. With `--target hlsl`, it writes all entry points into one file. With `--target dxil`, it writes a temporary HLSL
file for each entry point, compiles it with `dxc -T cs_6_5 -E <entry> -HV 2021` and deletes it. If the kernel uses `half`, it adds
`-enable-16bit-types`. `dxc` runs for several entry points at the same time. Its messages are collected and printed in the order of the entry points.

The name of the entry point in HLSL is the name of the kernel. If `dxc` does not accept this name for an entry point, as with `linear`,
`--target dxil` uses another name in the temporary HLSL and for `-E` only, and `--target hlsl` refuses the kernel with an error.

### Manifest

`tir_wave_man.yiri` generates the [manifest](host-contract.md#fields-of-the-manifest). It looks at the TIR before optimization. A resource that the
kernel names therefore stays in `bindings[]`, even if optimization has removed every access to it.

The manifest file is written after the shaders. If a file cannot be written, the compiler deletes the shaders and the manifest that it has written in
this run. If the compilation fails, the manifest with the same prefix is deleted, even one from an earlier compilation. So if there is a manifest, all
shaders that it lists are there, and shaders that an earlier compilation has left behind are not used together with a wrong manifest.

### Other files

| File | Contents |
|---|---|
| `types.yiri` | Functions that read the names of types, and the sizes in the memory layouts |
| `lower.yiri`, `low_diag.yiri` | The steps that a compilation and `--check` have in common, and the diagnostics of these steps |
| `kernel.yiri` | The names of the entry points and stages of a kernel, the list of HLSL reserved words |
| `util.yiri` | Helpers for strings and files |
| `tir_selftest.yiri`, `tir_spv_selftest.yiri`, `tir_hlsl_selftest.yiri` | The self-tests that are built into `yiric` |

## How a wavefront kernel is split

The compiler turns one megakernel into several stages at the level of TIR. `tir_wave_cut.yiri` decides where to cut and which values to carry between
the stages, `tir_wave_plan.yiri` decides in which buffer each value is stored and where a stage reads and writes it, and `tir_wave.yiri` builds the
stages. This happens before optimization, when every local variable is still a `var`, so every value that passes from one stage to the next goes
through a `var`.

The language reference lists the stages and the order in which they run, in
[Stages the compiler generates](language.md#stages-the-compiler-generates). This section explains how they come out of a kernel. The example is
`examples/wavefront-sort.yiri`. This command shows the result of the split.

```bash
yiric examples/wavefront-sort.yiri --emit-tir-wave --opt 1
```

### Where the kernel is cut

The bounce loop is the last loop at the top level of the kernel body that contains a `trace`. The compiler counts the iterations of this loop and
writes the number to `bounces` in the manifest. The stages do not test the condition of the loop, and the host repeats them `bounces` times. The
number must therefore be known at compile time. Which loops can be counted is described in the language reference, in
[Number of bounces](language.md#number-of-bounces).

| Part of the kernel | Stage |
|---|---|
| Before the bounce loop | `init`, or `generate` in the first bounce (see [Ray state](#ray-state)) |
| The body of the bounce loop from its start to the sort key, and the miss branch | `generate` |
| The rest of the body, after the sort key | `shade` |
| After the bounce loop | `resolve` |

With `sort: "none"`, the body is not cut and becomes the single stage `bounce`, which takes the place of `generate`.

A stage is a function with a copy of the blocks of its part of the original kernel. In front of them is code that computes the ray index and reads the
ray state. Branches that leave the part are replaced by code that writes the state and ends.

| In the kernel | In the stage |
|---|---|
| End of the body, `continue` | Runs the `step` of the loop, writes the state that has changed, and ends. The `step` is included only if it changes a value that is read later, or if it writes to a buffer or an image |
| `break` of the bounce loop | Writes the state and marks the path as ended. For this ray, only `resolve` still runs |
| `return` | Marks the ray as finished. For this ray, not even `resolve` runs |
| After the sort key | Writes the state and puts the hit into the queue |

The mark is kept in the field `yiri_alive` of the state. 1 means that the ray is alive, 0 that its path has ended with `break`, 2 that the ray has
ended with `return`, and 3 that the ray is new. `generate` and `bounce` read this field first, and if the ray has ended, they stop without reading the
rest of the state.

A ray query exists only within one execution of a shader, so it cannot be carried from stage to stage. `tir_wave_rq.yiri` finds kernels in which one
stage traces a ray query and another one reads it, and reports an error. If only some of the paths read it without tracing it, there is a warning.

### Ray state

For each cut, the compiler finds the variables that can be read again after it, and makes them fields of the ray state. Each field of a struct
variable is considered on its own. Vectors are split into their components.

The ray state is divided among several buffers, so that a stage touches only the memory that it needs. Fields that the stages read and write at the
same places share a buffer. `yiri_alive` has a buffer of its own, because it is all that a stage reads of a ray that has ended. This is the state of
the example kernel. It takes 52 bytes in three buffers.

```text
struct YiriRayState_path_trace { state_throughput_x: f32, state_throughput_y: f32, state_throughput_z: f32, pos_x: f32, pos_y: f32, pos_z: f32, dir_x: f32, dir_y: f32, dir_z: f32 }
struct YiriRayState1_path_trace { state_accum_x: f32, state_accum_y: f32, state_accum_z: f32 }
struct YiriRayAlive_path_trace { yiri_alive: u32 }
```

- `state_accum` is in a buffer of its own. Only the rays that miss add something to it, and `resolve` reads it. The other fields are read and written
  together in every bounce.
- The variable `idx` is not there. A value that is set only once, before the loop, and that can be computed again from `@dispatch_id` with at most
  eight instructions, is computed again in every stage. The same holds for what cannot change during a frame: a field of a `constant` or `push`
  resource, the length of a buffer and the size of a texture. A value that contains floating-point operations is not computed again but stored in the
  state. The driver may fuse multiplications and additions differently in shaders that are compiled separately, and the last bit could then differ
  from the megakernel.
- The loop variable `bounce` is not there either, because neither the body nor the code after the loop reads it.

A stage loads a field where it first needs it, and stores it only on the paths that have changed it. In the example, a ray that hits something never
loads `state_accum`.

**The first bounce.** If the code before the bounce loop only reads and computes, `init` does not run it. It writes 3 to `yiri_alive` and nothing else.
When `generate` (or `bounce`) finds a 3, it runs that code itself, writes the state and goes on with the body of the loop. This saves one trip of the
whole state to memory and back. `init` runs the code as before if it writes to a buffer or an image, traces a ray, uses wave functions, or reads a
buffer or an image that `generate` or `bounce` writes.

This is `resolve`, without the source positions. All it reads from the state is `state_accum`.

```text
fn path_trace_resolve() -> void kernel(64, 1, 1) {
^0:
    %0 = load u32x3 @dispatch_id
    %1 = extract u32 %0, 0
    %2 = buf_len u32 @yiri_path_trace_state
    %3 = ge bool %1, %2
    selection_merge ^2
    br_cond %3, ^1, ^2
^1:
    ret
^2:
    %4 = res_elem ptr<storage_buffer, YiriRayState1_path_trace> @yiri_path_trace_state1, %1
    %5 = access ptr<storage_buffer, f32> %4, i32 1
    %6 = load f32 %5
    %7 = access ptr<storage_buffer, f32> %4, i32 0
    %8 = load f32 %7
    %9 = access ptr<storage_buffer, f32> %4, i32 2
    %10 = load f32 %9
    %11 = construct f32x4 %8, %6, %10, f32 1.0
    %12 = res_elem ptr<storage_buffer, f32x4> @radiance, %1
    store %12, %11
    ret
}
```

The comparison at the start filters out the threads beyond the ray count. The ray count comes from the size of the buffer `yiri_path_trace_state`.

### Queue and sorting

`generate` puts one work item into the queue for each hit. The item contains the ray index, the sort key, and only those values of the hit that
`shade` reads. In the example kernel, the only one that is read after the sort key is `h.t`.

```text
struct YiriWorkItem_path_trace { ray_index: u32, sort_key: u32, hit_t: f32 }
```

The sort is a counting sort: count the items in each bucket, compute where each bucket starts, move the items into bucket order. The bucket is
`sort_key % sort_buckets`. The order within a bucket is not fixed, but every item has its ray index, so the result is the same.

In most kernels, `generate` counts an item when it puts it into the queue, and `prepare_dispatch` computes where the buckets start and sets the
counters back to 0 for the next bounce. Only `sort_scatter` is then left as a dispatch of its own. `sort_count` and `sort_offsets` are empty shaders,
and `queue_reset` has work only in the first bounce. The manifest says this with `rounds`, so a bounce takes four dispatches instead of seven.

If the ray state is large, the order after the sort has a price: `shade` goes through the state of all rays once for each key, and fetches it from
memory again each time. So if the state takes 240 bytes or more, the queue is divided into up to 64 runs of neighbouring items, and each run is sorted
by itself. The state of the rays of one run then stays in the cache. The counters of these sorts are in the buffer `yiri_<kernel>_runs`, and all seven
stages have work in every bounce.

A place in the queue is taken with an atomic addition. The lanes of a wave (subgroup in Vulkan) do not each do their own addition. Instead, the number
of lanes is added once, and the lanes divide the places among themselves. In the sort, the lanes with the same key do this together: a loop finds the
groups without touching memory, and then one atomic instruction adds the sizes of all groups. With `--wave-queue parity`, every lane does its own
addition, and no wave operations are used.

Both schedules do the same operations in the same order for each ray, so their results are the same. The exceptions are listed in the language
reference, in [Differences between the two schedules](language.md#differences-between-the-two-schedules).

## Bootstrap

`yiric` is written in yiri, so a different compiler has to compile it the first time. A small compiler written in C++ exists only for this task. It is
in `cpp/src/` and is called the seed compiler. To build yiri, you therefore need nothing but CMake and a C++20 compiler.

```text
cpp/src/                     --(C++ compiler)--> yiric_seed
selfhost/compiler/main.yiri  --(yiric_seed)----> stage1.cpp  --(C++ compiler)--> yiric_stage1
selfhost/compiler/main.yiri  --(yiric_stage1)--> stage2.cpp  --(C++ compiler)--> yiric
```

1. The seed `yiric_seed`, which is written in C++, is built.
2. The seed turns the sources of the compiler into the C++ file `stage1.cpp`. Building this file gives `yiric_stage1`.
3. `yiric_stage1` turns the same sources into `stage2.cpp`. If the two files differ in even one byte, the build fails.
4. Building `stage2.cpp` gives `yiric`.

The comparison in step 3 verifies that the compiler written in yiri translates its own sources in exactly the same way as the seed. The intermediate
files stay in `bootstrap/` in the build directory. The order of the steps is defined in `cmake/YiriBootstrap.cmake`.

Because of this structure, the sources of the compiler have some restrictions.

- They use only syntax that the seed knows. The seed supports only `--target cpp` for the host profile, and it does not know `switch`, `do … while`,
  arrays `T[N]`, `++` and `%=`. You can add code to the compiler that compiles these, but you cannot write that code itself with this syntax.
- Two pieces of code write C++: `cpp/src/host_emit.cpp` in the seed and `hostcpp.yiri` in the compiler. If you change one of them, change the other
  one so that it gives the same result.

The generated C++ uses `cpp/include/yiri_host_rt.hpp` and `cpp/src/host_rt.cpp`. These two files implement strings, `vec`, `map`, reading and writing
files, and running other programs.

### `yiri_jit`

`yiri_jit` is an interpreter that runs host-profile programs directly, without turning them into C++. It is an experimental tool, and it is built only
if you pass `-DYIRI_BUILD_JIT=ON` to CMake. After you have changed the sources of the compiler, you can run them without building again. The first
argument is the program to run, and the others are the arguments of that program.

```bash
./build/yiri_jit selfhost/compiler/main.yiri examples/visibility.yiri -o out/vis
```

The code is in `cpp/vm/`. It reads the source with the parser of the seed, so syntax that the seed does not know does not work here either.

## Runtimes and programs

`yiri::manifest` (`cpp/manifest/`) reads a manifest, checks that it is consistent, and computes the buffer sizes and the list of dispatches from the
size of the input. It uses no GPU API, so you can put it into any engine. [Host contract](host-contract.md#yiriplan_kernel) describes how to use it.

The reference runtimes carry out this plan. The tests, the benchmark and the viewers run on them. An engine with its own renderer does not need them.

| Task | `cpp/runtime/vk/` | `cpp/runtime/dx12/` |
|---|---|---|
| Device, buffers, textures, samplers | `gpu.cpp` | `device.cpp` |
| Pipelines, bindings, recording dispatches | `compute.cpp` | `pipeline.cpp` |
| Creating the stages and the generated buffers from the manifest | `staged.cpp` | `staged.cpp` |
| Submitting and waiting, uploading and reading data | `gpu.cpp` | `submit.cpp` |
| Comparing the features that a shader requires with those of the device | `features.hpp` | `features.hpp` |
| Checks before submission | `guard.cpp` | `submit.cpp` |
| Finding the stage that hangs, error information from the driver | `trace.cpp` | |
| Debug layer | | `debug.cpp` |

The last three rows are explained in [When the GPU hangs or the device is lost](gpu-tracking.md). The D3D12 runtime is built only on Windows.

A shader that uses a feature the device does not have is never passed to the driver. Creating the stage fails, and the error names the feature.

| Program | What it does |
|---|---|
| `yiri` | Installs `yiric` and runs it. Validates and shows manifests. Tells you whether compiling and running work on your machine |
| `yiri_bench` | Compares the shaders that yiri generates with hand-written HLSL, and runs the same kernel under both schedules to compare times and results |
| `yiri_shader_lab` | Measures compiled shaders without a manifest: what the driver makes of them, and the times and outputs of two versions that run in turn. Built only on Windows, unless you pass `-DYIRI_BUILD_SHADER_LAB=ON` to CMake |
| `yiri_dx12_smoke` | Runs one kernel on D3D12 to try it out. Built only on Windows |
| `yiri_dx12_wave_smoke` | Runs both schedules of the same kernel on D3D12 and compares times and results. Built only on Windows |
| `yiri_view`, `yiri_dx12_view` | Draw a scene in a window. Built only on Windows |

`yiric` and `yiri` are built so that they contain the C++ runtime (`cmake/YiriStaticRuntime.cmake`). They therefore also run on machines without the
Visual C++ Redistributable.

## Tests

The tests run with CTest.

```bash
ctest --test-dir build -C Release -LE runtime -j 4            # all tests that need no GPU
ctest --test-dir build -C Release -L conformance -j 4         # one label
ctest --test-dir build -C Release -R reg.kernel.loop-bound    # selected by name
```

The tests have labels. A test can have more than one.

| Label | What it checks |
|---|---|
| `conformance` | Whether the output for the example kernels and the benchmark kernels matches the golden files, and whether incorrect sources give the expected diagnostics. `tests/conformance/` |
| `regression` | Small kernels that cover one feature each, diagnostics, command-line options, schedules. `tests/regression/` |
| `corpus`, `diagnostics`, `schedule` | The two above, split by content. In this order: kernels that are compared with golden files, diagnostics, manifests and stages of wavefront kernels |
| `stage1` | The ones above, run once more with `yiric_stage1` |
| `spirv` | Compiles all kernels in the repository and validates them with `spirv-val` |
| `dxil` | Compiles all kernels in the repository with `dxc` and compares the `stride` in the DXIL with the manifest |
| `runtime` | Runs kernels on the GPU with the reference runtimes and checks the results |
| `cli` | The command-line programs `yiric` and `yiri` |
| `jit` | Whether `yiri_jit` gives the same output and diagnostics as `yiric` |

A golden file is a stored output. For each kernel there are the SPIR-V assembly (`.spvasm`), the manifest (`.yiri.json`) and the AST (`.xml`). The
tests check that the current output is the same as the golden files, down to the last character, and that the result is also the same when the XML is
compiled again with `--from-xml`. A golden file shows only that the output has changed. Whether the new output is correct has to be checked with
`spirv-val` and `dxc`, and by running it on a GPU.

Some tests do not compare with golden files but check a rule directly.

- `wave_state_selfcheck` reads the stages of split kernels and looks for a stage that reads a state field that has not been written before. This is
  done by `scripts/tir-wave-selfcheck.py`, a separate Python program that does not use the analysis of the compiler.
- `bootstrap_fixed_point` compares `stage1.cpp` with `stage2.cpp`.
- `dxc_side_by_side` puts a small test program in the place of `dxc` and checks the order of the messages and the files that are left after an error.
- `reg.cli.check_compiler_itself` checks the sources of the compiler with `yiric --check`, because the seed does not check types.
- `program_imports` checks that `yiric` and `yiri` do not depend on a C++ runtime that has to be installed separately.

`tests/gate-count.txt` holds the number of tests that must be registered. If fewer are registered, configuring with CMake fails, because the pass rate
alone does not show that tests have disappeared. If `spirv-val`, `dxc`, Python, Node.js or the Vulkan SDK is missing, the tests that need it are not
registered, and their names are printed when you configure.

CI (`.github/workflows/ci.yml`) builds and tests with GCC and Clang on Ubuntu and with MSVC on Windows. On Linux, it also tests a build with
AddressSanitizer and UndefinedBehaviorSanitizer. The jobs with GCC, Clang and MSVC install the Vulkan SDK, so they build the Vulkan runtime and run the
`spirv` and `dxil` tests. A build with Clang on macOS (`macos.yml` in the same folder) runs only when somebody starts it by hand. None of these machines has a GPU: the `runtime` tests have to be run separately on one that
does. The GPU tests and the benchmark have only been run on an AMD Radeon RX 9070 XT.

## Where to make a change

| What you want to change | Files |
|---|---|
| Syntax | `lexer.yiri`, `parser.yiri`, `xml.yiri`, `tools/vscode-yiri/syntaxes/` |
| Rules for names and types, diagnostics | `sema.yiri`, `types.yiri`, `const_rec.yiri` (recursion) |
| Built-in functions | `sema.yiri` (types), `tir_build_expr.yiri`, `tir_verify.yiri`, `tir_opt_fold.yiri` (constant folding), `tir_spv.yiri`, `tir_hlsl.yiri` |
| Optimization, ray flags | `tir_opt.yiri` and `tir_opt_*.yiri` |
| SPIR-V output | `tir_spv.yiri`, `tir_spv_ty.yiri`, `tir_spv_cont.yiri`, `spv.yiri` |
| HLSL and DXIL output | `tir_hlsl.yiri`, `tir_hlsl_lay.yiri`, `hlsl_new.yiri` |
| Rules for splitting into stages, which values are stored | `tir_wave_cut.yiri`, `tir_wave_rq.yiri` (ray query) |
| Into which buffers the ray state is divided, where it is read and written | `tir_wave_plan.yiri` |
| Code of the stages, queue and sorting | `tir_wave.yiri` |
| Fields of the manifest | `tir_wave_man.yiri`, `schema/`, `cpp/include/yiri/manifest.hpp`, `cpp/manifest/` |
| Buffer sizes and dispatch plan | `cpp/manifest/manifest.cpp` |
| Options of `yiric` | `main.yiri` |
| Commands of `yiri` | `cpp/cli/main.cpp` |
| Host profile | `cpp/src/`, `hostcpp.yiri`, `cpp/include/yiri_host_rt.hpp`, `cpp/vm/` |
