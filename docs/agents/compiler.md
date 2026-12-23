# Changing the compiler

This is for a coding agent that changes `yiric`. It describes the parts of the compiler, the rules they rely on, and the steps of the common changes.
The sources carry no comments: these rules are written down here and nowhere else. **If you change one of them, change this file in the same commit.**

How to build, which tests to run and what may not change is in [AGENTS.md](../../AGENTS.md). The language is described in
[docs/en/language.md](../en/language.md), kernels for practice in [writing-yiri.md](writing-yiri.md).

1. [Overview](#1-overview)
2. [The language the compiler is written in](#2-the-language-the-compiler-is-written-in)
3. [The bootstrap](#3-the-bootstrap)
4. [The front end](#4-the-front-end)
5. [TIR, the intermediate representation](#5-tir-the-intermediate-representation)
6. [From the syntax tree to TIR](#6-from-the-syntax-tree-to-tir)
7. [Cutting a wavefront kernel into stages](#7-cutting-a-wavefront-kernel-into-stages)
8. [The passes](#8-the-passes)
9. [The verifier](#9-the-verifier)
10. [The two back ends](#10-the-two-back-ends)
11. [The manifest and the layout rules](#11-the-manifest-and-the-layout-rules)
12. [Diagnostics](#12-diagnostics)
13. [Recipes](#13-recipes)
14. [Goldens](#14-goldens)
15. [Finding a bug](#15-finding-a-bug)

## 1. Overview

```text
 .yiri ─ lexer ─ parser ─┐
                         ├─ syntax tree ─ imports merged ─ checker ─ syntax tree + type table
 .xml ──── from_xml ─────┘                                                  │
                                                                      tir_from_unit
                                                                            │
                                                              TIR: typed SSA, structured control flow
                                                                            │  twave_lower_cfg   @wavefront kernels become stages; manifest text
                                                                            │  tir_opt_run       passes
                                                         ┌──────────────────┴──────────────────┐
                                                spv_from_tir_entry                     hlsl_from_tir_entry
                                                         │                                     │
                                                    spv_encode                             HLSL text
                                                         │                                     │ dxc
                                                       .spv                                  .dxil
```

What `main()` in `main.yiri` does with a kernel file, in this order:

| step | function | file |
|---|---|---|
| read the source, or the XML with `--from-xml` | `parse_unit_ex`, `from_xml` | `parser`, `xml` |
| load every imported file once, by its resolved path | `load_imports` | `main` |
| find the imported functions that nothing in the main file reaches | `lib_unreached` | `reach` |
| put imported items first, the main file last | `merge_kernel_units` | `main` |
| check types and rules | `check_unit_lib` | `sema` |
| refuse what only the finished module shows, such as a long recursion (section 4) | `crec_check` | `const_rec` |
| drop unreached imported functions that use undeclared names | `low_drop_dangling` | `lower`, `reach` |
| `--emit-xml`: make the text, which is written last | `to_xml` | `xml` |
| refuse outputs that would replace a source or each other | `out_clash` | `main` |
| number the expressions, record their types | `number_exprs`, `type_unit`, called by `low_kernels` | `lower` |
| build TIR, verify it, refuse what is too large for a shader | `tir_from_unit`, `low_verify`, `low_limits`, called by `low_kernels` | `tir_build`, `lower` |
| cut `@wavefront` kernels, write the manifest text, verify again | `twave_lower_cfg`, called by `low_kernels` | `tir_wave` |
| refuse what HLSL or D3D12 does not take (`--target hlsl\|dxil`, also with `--check`): kernel names, layouts, group sizes, `sort_buckets` above 255, endless kernels, integer `.sample` | `hlsl_run`, `hlsl_errors` | `main`, `hlsl_new` |
| optimize and verify again (`--opt 1`, the default) | `tir_opt_run` | `tir_opt` |
| write one `.spv` per entry, or HLSL and one `.dxil` per entry (dxc runs side by side, `hlsl_dxc_run`), then the manifest and the XML; a failure removes them (`out_undo`) | `spv_new_backend`, `hlsl_new_backend_w` | `main`, `hlsl_new` |

Mistakes in a source are found before the passes run. What goes wrong after `hlsl_errors` is a fault of the compiler, except for files that cannot be
written, `dxc`, and what can only be judged in the finished text: a kernel name (`hlsl_names`), the depth of the braces (`hlsl_depth_error`), an
integer `.sample` that the passes leave (`hlsl_samples_left`), the number of ids of a SPIR-V module. `--check` takes the same steps up to the end of
`low_kernels`, and with `--target hlsl` or `dxil` all of `hlsl_new_backend_w` up to writing. So it prints what compiling prints, except what dxc says
and the number of ids. For a file without a kernel it ends after `crec_check`.

Only the main file may declare resources, and its items come last, so the binding slots (the order of the resource declarations) do not depend on
imports. A compile that fails deletes the manifest that an earlier run left under the same output prefix; one that ends with 2 because of the command
line, or whose input does not exist, touches nothing. `out_begin` deletes the old manifest before the first shader is written, so a run that is killed
leaves none. Report every `wrote` line after the last file. Everything a person reads goes to stderr; stdout holds only what `--emit-*`,
`--dump-types`, the self tests, `--help` and `--version` print.

A file with a `module` line is a **host unit**: a program for the CPU. `yiric --target cpp` turns it into one C++ file (`emit_host` in `hostcpp`),
without checking types; `--check` checks them. Both check the names of arguments, because C++ does not have them. The compiler itself is such a
program.

### The files in `selfhost/compiler/`

| file | content | prefix of its names |
|---|---|---|
| `main` | command line, imports, order of the steps, output files | |
| `lexer` `parser` | tokens; the syntax tree (`Expr`, `Stmt`, `Item`, `Unit`, `TypeN`), numbering of expressions | `EX_*` `ST_*` `IT_*` `BOP_*` `AOP_*` |
| `sema` | the checker and the type table | `sema_` `check_` |
| `types` | names, sizes and alignments of types; `broadcast_ty`, the result type of mixed operands | |
| `kernel` | names of the entries and stages, HLSL words that cause a message | |
| `reach` | which imported functions are reached | `reach_` |
| `const_rec` | recursion, judged by the calls in the finished module | `crec_` |
| `lower` `low_diag` | the steps that compiling and `--check` share, the limits of a shader; the diagnostics of these steps | `low_` |
| `diagnostics` | one place that prints a diagnostic, as text and as JSON; which file an item came from (`SrcMap`) | |
| `xml` | the syntax tree to XML and back | `xml_` `x_` |
| `hostcpp` | host units to C++ | `emit_` |
| `tir` | the data of the IR, constructors, queries | `tir_` `TOP_*` `TTY_*` |
| `tir_verify` `tir_dump` | control flow analysis and verifier; text form | `tir_` |
| `tir_build` `tir_build_expr` | syntax tree to TIR: units and statements; expressions and conversions | `tbld_` |
| `tir_wave_cut` `tir_wave_plan` `tir_wave` `tir_wave_rq` `tir_wave_man` | wavefront: analysis and choice of the ray state; its buffers, and where stages read and write it; making the stages; ray queries read in another stage; the manifest (of all kernels) | `tw_` `twp_` `tws_` `twave_` `twr_` `twm_` |
| `tir_opt` `tir_opt_core` | order of the passes; helpers they share | `topt_` |
| `tir_opt_inline` `tir_opt_mem` `tir_opt_fold` `tir_opt_cfg` `tir_opt_flat` `tir_opt_ray` | the passes | `topt_` |
| `tir_spv` `tir_spv_ty` `tir_spv_cont` | TIR to SPIR-V: instructions; types, layouts, constants; repair of continue constructs | `tsp_` `tspc_` |
| `spv` `spv_ops` | SPIR-V module writer; opcode and enum tables, generated by `scripts/gen-spv-ops.py` | `spv_` `Spv*` |
| `tir_hlsl` `tir_hlsl_lay` `hlsl_new` | TIR to HLSL; padding members and layouts that differ; what HLSL and D3D12 refuse, and the driver that calls dxc | `thl_` `thy_` `hlsl_` |
| `tir_selftest` `tir_spv_selftest` `tir_hlsl_selftest` | hand-made modules for `--tir-selftest`, `--tir-spv-selftest <dir>`, `--tir-hlsl-selftest <dir>` | |
| `util` | strings, number formatting, output files | |

All files become one C++ translation unit, so every top-level name in the compiler must be unique. Use the prefix of the file you are in.

The C++ side: `cpp/src/` is the **seed**, a small compiler for host units only. `cpp/include/yiri_host_rt.hpp` and `cpp/src/host_rt.cpp` are the
runtime of generated host programs. `cpp/src/pool_alloc.cpp` replaces `operator new` with a faster allocator for small objects, in `yiric`,
`yiric_stage1` and `yiri_jit` only. It is empty with AddressSanitizer and with MinGW (libstdc++ can be a DLL that does not see the replaced
`operator new`). `cpp/vm/` interprets host units (section 3).

## 2. The language the compiler is written in

Host units use the syntax of kernels with these differences:

- `int` and `uint` have 64 bits, `float` is a `double`. There is `string`; `s[i]` is a byte, `+` joins, `==` compares. `<` does not take strings.
- `vec<T>` with `len push clear` and `v[i]`; `map<T>` with `string` keys and `has get set`. There is no way to shorten a `vec`: keep a length beside
  it.
- **Every value argument is a deep copy**, and so is `let it: Item = u.items[i];`. Passing a `TMod`, a `Unit`, an `Expr` or a `vec` by value copies
  all of it on each call. In a function that runs for each expression the time then grows with the square of the source. Take such things as `inout`,
  also when you only read them, and read fields where they are (`u.items[i].name`). That is why every function of the IR has `inout m: TMod` first and
  the checker passes `inout u: Unit`. Nothing marks a parameter that is only read: keep it unchanged yourself.
- `val_take(x)` returns the value of `x` and leaves `x` empty, without a copy. Use it where a tree or a table moves into another one and the source is
  not read again.
- `vec_grow(v, n, x)` pushes `x` until `v` has `n` elements, and takes the room at once. Use it for every table instead of a loop with `push`.
- `let x: int;` without a value is **not** zero: it becomes a plain C++ declaration. Give numbers and `bool` a value. `string`, `vec` and `map` start
  empty.
- Recursion works. `yiric` asks for 64 MB of stack, and the parser and the XML reader refuse more than 500 nested levels (`NEST_MAX`) and 50000 or
  more operators in a row (`CHAIN_MAX`, both in `parser`), so a function may recurse over the tree. A row `a + b + c + …` is one level of `EX_BIN` for
  each term: a function that follows the left operand needs a small frame, with the work in another function (`sema_chain`, `tbld_chain`, `xml_chain`,
  `x_chain`). If the source decides how long something else is (constants, calls), walk it with a work list.
- `fail("…")` prints and exits with 1.
- There are no arrays `T[N]`, no vectors and no resources. `enum` can be declared but not used in expressions; write integer `const`s.
- Built-in functions: `print eprint fail`, `args env_get run_argv run_cmd run_all`,
  `read_file write_file try_write_file remove_file file_exists make_dirs`, `parse_int parse_float int_to_str float_to_str`,
  `str_len str_byte str_slice str_eq str_from_byte str_push`, `bytes_push_u32 bytes_u32_at`, `f32_round f32_bits f32_from_bits i32_wrap u32_wrap`,
  `vec_new map_new vec_grow val_take`. `read_file` and `write_file` end the program if they fail; `try_write_file` returns `false`. Write the outputs
  of `yiric` with `write_output` in `util`.
- `run_all(exe, argvs)` runs a program once for each argument list, several at a time. It prints nothing. It returns three strings for each list, in
  the order of the lists: exit code, stdout, stderr. On Windows the children live in a job object and end when the caller is stopped. On POSIX, if
  descriptors run out, it waits until one of its children has ended and tries again.
- A new host built-in goes into the tables of `sema.yiri` (`host_builtin_ret` and the number of arguments beside it), `hostcpp.yiri` and
  `cpp/src/host_emit.cpp`, into the runtime, and into `cpp/vm/`.
- Append with `str_push(s, x)`; `s = s + x` in a loop copies the string each time.

The compiler must be compiled by the seed, which knows only a part of the language. In `selfhost/compiler/`:

- Do not use `switch`, `do`/`while`, arrays, `++`, `--`, or a compound assignment other than `+=`, `-=`, `*=`, `/=`. The seed does not know them.
- Give every `let` that receives the result of a call its type: `let v: int = tir_load(m, p);`. The seed and `yiric` infer types with separate code; a
  written type keeps their C++ equal.
- Do not name anything `t` followed by digits (`t0`): the checker reserves these names.
- Functions may be used before they are defined. A line `fn f(…) -> T;` without a body makes nothing; `--check` warns if it differs from the
  definition or has none.

Neither the seed nor `yiric --target cpp` checks types, so a type error in these sources shows up as a C++ error in `stage1.cpp`. For a message with a
position run `yiric selfhost/compiler/main.yiri --check`. It checks the whole compiler in less than a second, and `main.yiri` can be replaced by the one
module you changed. The test `reg.cli.check_compiler_itself` runs it, so a source that the seed accepts and the checker does not is a failure.

## 3. The bootstrap

```text
yiric_seed   (C++, cpp/src)               compiles  selfhost/compiler/*.yiri  →  build/bootstrap/stage1.cpp  →  yiric_stage1
yiric_stage1                              compiles  the same sources          →  build/bootstrap/stage2.cpp  →  yiric
fixed point: stage1.cpp and stage2.cpp are equal byte by byte
```

`yiric` is not linked before the two files are equal (target and test `bootstrap_fixed_point`, `cmake/YiriBootstrap.cmake`). The rule proves that the
seed and the compiler agree about the language the compiler is written in.

If the comparison fails, look at the first difference between the two files. The usual causes:

- a `let` without a type whose type the seed infers differently: write the type.
- you changed `hostcpp.yiri` but not `cpp/src/host_emit.cpp`, or the other way round. A change of what C++ comes out for syntax that the compiler
  itself uses has to be made in both. The same holds for the lexer and the parser (`cpp/src/lexparse.cpp`).
- the compiler's sources use syntax the seed does not know: then `stage1.cpp` is not even written.

New host syntax that the compiler does not use needs no change in the seed (`switch` in `hostcpp.yiri` is an example).

**A faster loop.** Configure with `-DYIRI_BUILD_JIT=ON` and run the compiler's sources in the interpreter instead of building them:

```sh
build/yiri_jit selfhost/compiler/main.yiri k.yiri -o build/scratch/k --emit-spvasm
```

The arguments after `main.yiri` are those of `yiric`. The interpreter needs no C++ build after a change of a `.yiri` file. It has the parser of the
seed, so it runs only programs that keep to the syntax in section 2. It is slower than the built compiler, and it does not replace the bootstrap:
build and run the tests before you finish. `ctest -L jit` compares the interpreter with `yiric` (needs Node.js).

Build in Release. A Debug bootstrap is many times slower.

## 4. The front end

**Parser.** It builds the tree and reports syntax errors, recovers and goes on. Rules about meaning belong into `sema`, because `--from-xml` does not
pass through the parser. Two rules are in both: `@numthreads` has three positive literals, and the name of an annotation is a known one
(`is_known_ann`; a new annotation also goes into `ann_home` and `unknown_ann_msg`). `x++;` becomes `x += 1;`, so nothing behind the parser knows it.
An array type is one text everywhere: `"float[4]"`.

**Finding names.** `find_item(u, kind, name)` finds an item of a unit through a table that is built when the number of items changes. So never rename
an item, or change its kind, once it is in a unit. The checker and the builder keep the visible names in a table too. A scope ends with
`env_cut(env, mark)` in the checker and `tbld_unbind(b, mark)` in the builder, which bring back the names that were hidden. Never set the count
directly.

**Places.** Every node knows where it stands, as a byte offset in its own file: `start` and `end` of `Expr` and `Stmt`, `start` of `TypeN`, `at` of
`Item`, `Field`, `Param` and `Ann` (the name, or the `@`). The XML reader fills in the place of the element. A new node, or a new call of one of these
constructors, has to give the place too, or its diagnostics stand at 1:1.

**Warnings of the lexer and the parser.** The lexer prints its own and adds them to `warns`, which every caller hands on. What the syntax alone shows
(an annotation that does nothing where it stands, the same one twice) the parser stores in `Item.notes`; `sema_unit` prints it.

**Fields of `Stmt` for `switch` and `do`.** `ST_SWITCH`: `e` selector, `body` the `ST_CASE`s. `ST_CASE`: `init` the labels as `ST_EXPR`, `has_else`
true if there is a `default`, `body` the statements. `ST_DO`: `body`, and `e` the condition.

**Checker.** `check_unit_lib` walks the merged unit and reports. `type_unit` walks it again in the same way with reporting switched off and stores the
type of each expression by `Expr.id`. The TIR builder reads only this table; it does not infer types. Consequences:

- `number_exprs` runs after the imports are merged. A type is a string as in the source (`"float3"`, `"buffer<Ray>"`,
  `"texture2d<float4, rgba8_unorm>"`); `""` means no type or an error.
- An integer literal in a place that accepts it as `float` or `half` (`lit_widens`) gets that wider type in the table.
- If you add an expression form, handle it in `check_expr_raw`. Keep its operands in `kids`: `expr_walk` (parser) numbers what it finds there.

**Names of functions.** `builtin_ret_ty` is also the list of the built-in functions (`is_builtin_fn`). A user's function of the same name wins, unless
the number of arguments fits only the built-in, and so does the constructor of a struct (`sema_struct_call`). A kernel never hides a built-in, and
constructors (`float3(…)`, `ray_query()`) win over everything. The names of the scalars, vectors and matrices, `void`, `sampler`, `accel` and
`ray_query` always mean the built-in type, so a struct with such a name is an error; a struct `ray` or `hit` takes the place of the built-in one, with
a warning (`sema_struct_name`). `sema_fn_wins` decides about calls for the checker, for the builder (`tbld_call_fn`) and for every walk that follows
calls. Ask it before you compare a name with a built-in.

**Named arguments.** `Expr.key` holds the name. `sema_arg_names` compares it with the name that belongs to the place: a parameter, a field, or an
entry of `builtin_params`. Names never reorder arguments, so the builder does not look at them. Only the arguments of annotations are found by `key`.

**The language is frozen in one direction**: a source that compiles today must compile tomorrow. When you find something that should have been
refused, report it as a warning, not as an error. `Sema.demote` turns errors into warnings while it is set, as in the initializers of module
constants; `sema_err_always` ignores it, and `sema_warn` reports a warning directly. `sema_err_live` is for mistakes that give a wrong value: an error
in a function and in the initializer of a constant that a kernel uses (`sema_live_items`), a warning in a constant that nobody uses. For a constant
that is used it adds a note with the place of the use (`sema_use_note`). The errors that the builder finds in an initializer get the same note from
the fields `cname utop uitem uat` of `LowDiag`.

**Unreached imported functions** (`Sema.lenient`): an identifier that is not declared, and the chain of indices, fields and methods on it, is no error
in them. All other rules hold.

**Module constants** have no storage. Each use lowers the initializer again, always in the scope of the module (`tbld_const_value`): locals of the
place of use are not visible in it, and a name that the module does not have is an error of the checker. Therefore a call or a resource read in an
initializer happens at every use. `tbld_const_graph` knows which constants use which: one that leads back to itself is an error at its initializer. A
constant with a chain of more than 16 others behind it, or whose expansion lowers more than 4096 initializers, lowers each constant it needs once per
block instead, as long as none of them calls a function or skips the right side of `&&` or `||`. A constant that leads through more than 399 others
that do is an error (`TBLD_CONST_NEST` counts the constant itself too).

**Recursion.** The checker refuses a function that calls itself and two that call each other. Longer circles, and circles through the initializer of a
module constant, can be harmless: no kernel reaches them, a local name cuts them, or the passes remove the call. So `const_rec` lets the names only
raise a suspicion. Then `crec_build` makes the module that the same command line would write, cut and optimized, and `crec_check` looks at the calls
left in it. A circle that a kernel reaches is an error with the way back; another one is a warning. The answer may therefore depend on `--opt`,
`--schedule` and `--target`. `crec_build` repeats the steps of `low_kernels` and the passes: change them together. The same module decides whether a
shader contains a type that it cannot hold, such as a struct with a `void` field, or a resource whose element holds no data (`crec_odd_errors`).

## 5. TIR, the intermediate representation

TIR is a typed SSA form. Its control flow is structured as SPIR-V demands, with two exceptions (below, "Control flow"). One module (`TMod`) holds all
functions of the unit.

### Storage

Everything is a flat array and an integer id; -1 means "none".

| array | element | fields |
|---|---|---|
| `tys` | `TTy`: interned type | `kind a b name f0 nf`. Same structure, same id. Structs are told apart by name |
| `fty` `fname` | fields of all structs | field `i` of struct `t` is `fty[tys[t].f0 + i]` |
| `insts` | `TInst`: every instruction | `op ty func blk prev next a b c o0 on src lit flit name flags` |
| `ops` | operands of all instructions | operand `k` of `i` is `ops[insts[i].o0 + k]`, `k < insts[i].on` |
| `blks` | `TBlk`: basic block | `func first last prev next hdr merge cont` |
| `fns` | `TFn`: function | `name ret p0 np bfirst blast nblk lastvar kernel lx ly lz dead`. `lastvar`: the last variable at the head of the entry block, where the next one goes. `dead`: resources and functions that only an expression without code names (section 6); only the manifest reads it |
| `globals` | ids of `TOP_GLOBAL` | in the order of creation |
| `strs` | interned strings | names of built-in functions |

- **A value is the id of the instruction that makes it.** Constants, globals, parameters and undefined values are instructions too. Its type is
  `insts[v].ty`.
- Ids count through the whole module, not per function. Only the text form numbers per function.
- Instructions live in three places: module level (`func` and `blk` are -1: constants, `undef`, globals), function level (`blk` is -1: parameters,
  with consecutive ids from `p0`), and in a block.
- The blocks of a function are a linked list; the first one is the entry. The list is the order of printing and of output.
- `src` is the byte offset in the file the code came from, -1 if unknown. Constants are shared, so theirs is -1. `tir_set_src` sets it for the
  following instructions.
- **Ids are never reused or renumbered.** A deleted instruction gets the op `TOP_DEAD` and leaves its block; a deleted block gets `func = -1`. Code
  that walks blocks does not meet them. Code that walks `insts` must skip `TOP_DEAD`. Only function ids are renumbered, by `drop-fns`.
- Flags: `TIF_NOCONTRACT` (do not fuse this `add`, `sub`, `mul`; set by `--fp-contract off`), `TIF_PRECISE_HLSL` (only the HLSL back end looks at it:
  the result goes into a `precise` variable), `TIF_EAGER_HLSL` (a load that `flatten` has moved: the HLSL back end writes it as a statement of its
  own, because dxc would put a branch around it inside `?:`), `TIF_UNROLL` (on the terminator of a loop header: SPIR-V gets the loop control `Unroll`;
  HLSL ignores it).

### Types

| kind | text form | notes |
|---|---|---|
| `TTY_VOID` `TTY_BOOL` | `void` `bool` | |
| `TTY_INT` `TTY_FLOAT` | `i32` `u32` `f32` `f16` | |
| `TTY_VEC` | `f32x3` | 2 to 4 components |
| `TTY_MAT` | `mat<f32x4, 4>` | column type and number of columns. `floatRxC` is `mat<f32xR, C>` |
| `TTY_ARRAY` `TTY_RTARRAY` | `[f32; 4]` `[f32]` | |
| `TTY_STRUCT` | its name | `ray` = `{ origin, tmin, dir, tmax }` and `hit` = `{ t, primitive, instance, bary }` are structs with a mark |
| `TTY_PTR` | `ptr<function, f32>` | what it points to, and the storage class |
| `TTY_BUFFER` `TTY_CONSTANT` `TTY_PUSH` | `buffer<T>` `constant<S>` `push<S>` | types of resources |
| `TTY_TEX2D` `TTY_RWTEX2D` `TTY_TEX3D` `TTY_RWTEX3D` | `texture2d<f32x4, rgba8_unorm>` | 2D and 3D are separate kinds on purpose: code that forgets 3D stops instead of making 2D code. `tir_ty_img_dims` gives 2, 3 or 0 |
| `TTY_SAMPLER` `TTY_ACCEL` `TTY_RAY_QUERY` | `sampler` `accel` `ray_query` | |

Storage classes (`TSC_*`) and input variables (`TBI_*`) have the numbers of SPIR-V. `tir_ty_from_sema` turns a type string of the checker into a type.

### Instructions

There are **no implicit conversions**. Both operands of an arithmetic or comparison instruction have the same type; the type also decides between
signed, unsigned and float. A scalar meets a vector only after `splat`; int, uint, half and float only after `convert`.

| instruction | operands → result | attributes and rules |
|---|---|---|
| `TOP_CONST` | → scalar | `lit` or `flit`. `i32`, `u32` wrapped to 32 bits, `f32` rounded. An `f16` constant keeps the unrounded source value: read it with `tir_const_fval` |
| `TOP_CONST_COMPOSITE` `TOP_CONST_NULL` `TOP_UNDEF` | parts → composite | interned like all constants |
| `TOP_GLOBAL` | → pointer | `a` set, `b` binding, `c` input variable |
| `TOP_PARAM` | → value | `a` index |
| `TOP_ADD` `SUB` `MUL` `DIV` | x, y → type of x | int, float; matrices of float component by component |
| `TOP_REM` | x, y | truncated, sign of x, for negative operands too. How SPIR-V gets it: section 10 |
| `TOP_AND` `OR` `XOR` | x, y | bits of int, or logic of bool. Both sides are always computed |
| `TOP_SHL` `SHR` | x, y | y may differ in signedness. `SHR` is arithmetic for signed x |
| `TOP_EQ` `NE` `LT` `LE` `GT` `GE` | x, y → bool per component | ordered for float, only `NE` is unordered |
| `TOP_NEG` `NOT` `BNOT` | x | number, bool, int |
| `TOP_SELECT` | c, x, y | c is a bool, or a bool vector of the same width |
| `TOP_CONVERT` | x → target type | same number of components, another element type |
| `TOP_SPLAT` | scalar → vector | |
| `TOP_CONSTRUCT` | parts → composite | vector: components add up; struct: one per field; matrix: one per column |
| `TOP_EXTRACT` `TOP_INSERT` | x (, v) | `a` literal index |
| `TOP_EXTRACT_DYN` `TOP_INSERT_DYN` | x, i (, v) | vectors only |
| `TOP_SHUFFLE` | x, y → vector | `b` number of components, `a` their indices, 4 bits each (`tir_shuffle_comp`) |
| `TOP_VAR` | → `ptr<function, T>` | always at the head of the entry block, wherever it is created |
| `TOP_LOAD` `TOP_STORE` | p / p, v | |
| `TOP_ACCESS` | base, i0, i1, … → pointer | struct indices are constants |
| `TOP_RES_ELEM` | res, i / res → pointer | element of a buffer; the whole struct of a `constant` or `push` |
| `TOP_BUF_LEN` | res → `u32` | number of elements |
| `TOP_CALL` | arguments → return type | `a` function |
| `TOP_BUILTIN` | arguments → given type | `a` name in `strs`. The names of the language, and `wave_ballot wave_ballot_count wave_prefix_count wave_read_first wave_is_first`, which only the slicer makes |
| `TOP_ATOMIC` | p, v → old value | `a` `TATOM_*`; device scope, relaxed |
| `TOP_IMG_FETCH` `SAMPLE` `READ` `WRITE` `SIZE` | image handle, … | sampling always names its level |
| `TOP_RQ_INIT` `PROCEED` `CONFIRM` `GET` | `ray_query` pointer, … | `GET`: `a` `TRQ_*`, `b` 1 committed, 0 candidate |
| `TOP_PHI` | value, block, value, block, … | first in the block; one pair for each predecessor, unreachable ones too |
| `TOP_BR` | | `a` target |
| `TOP_BR_COND` | c | `a` if true, `b` if false |
| `TOP_SWITCH` | selector | `a` default block, `b` and `c` place and size of the case table |
| `TOP_RET` `TOP_UNREACHABLE` | (v) | |

The case table of a switch (pairs of literal and block) lies in `ops` **outside** the operand range, so code that walks operands does not mistake
block ids for values. Read it with `tir_switch_n/lit/blk`, change it with `tir_switch_set_table`. If you copy a switch, give the copy its own table:
the copied `b` still points to the old one.

Image, sampler and acceleration structure handles come from a `load` of the resource global. An `inout` parameter is a `ptr<function, T>` parameter,
and its argument is a `TOP_VAR` or another pointer parameter.

### Control flow

- Every block ends in exactly one terminator. Unreachable blocks too. Nothing branches to the entry block.
- A **selection header** ends in `br_cond` or `switch` and names its merge block (`tir_selection_merge`).
- A **loop header** ends in `br` or `br_cond` and names merge and continue target (`tir_loop_merge`). They differ. Exactly one back edge goes to the
  header, from a block that the continue target dominates. There are two exceptions. If the body always leaves and nothing reaches the continue
  target, that block is only `br header`, and no reachable back edge is needed. If the step, or the condition of a `do`/`while`, never comes back
  because it calls a function that loops for ever or ends without `return`, the loop has no back edge; then no way from the continue target may lead
  to the merge or to a `ret` (`tir_step_stops`).
- A block between the continue target and the back edge may end in `unreachable`. SPIR-V allows neither this nor a loop without a back edge; its back
  end repairs both (section 10).
- The header dominates its merge. No block is the merge of two headers. The merge of a selection is not the continue target of a loop.
- `break` is a branch to the merge of the innermost loop or `switch`, `continue` one to the continue target of the innermost loop. A `br_cond` in a
  block that is not a header is allowed only if one side goes to the merge or the continue target of an enclosing loop, or if both sides are the same
  block. A `br_cond` in a loop header has one side that goes to such a block.
- The targets of a `switch` are its merge, or blocks whose only predecessor is the header. There is no fallthrough. Without `default`, the default
  target is the merge.
- `do`/`while`: the header only branches to the body, the condition is computed in the continue block, which ends in `br_cond c, header, merge`.
- A definition dominates its uses. The value of a phi dominates the end of the predecessor it belongs to.
- A kernel (`tir_fn_kernel`) returns nothing and has no parameters. System values are input globals.

### Making TIR

`tir_fn_new` makes a function together with its entry block, which becomes the current block. The constructors append to the current block
(`tir_set_block` changes it) and return the id of the instruction. They do not check: a wrong instruction is made and the verifier finds it. Values
that a loop feeds back get their phi first and the operand later, with `tir_phi_add`. `tir_v1(a)` to `tir_v4(…)` make short operand lists.

```yiri
// ...
let bt: int = tir_block(m);
let be: int = tir_block(m);
let bm: int = tir_block(m);
tir_selection_merge(m, bm);
tir_br_cond(m, c, bt, be);
tir_set_block(m, bt);
let x1: int = tir_bin(m, TOP_ADD, a, b);
tir_br(m, bm);
tir_set_block(m, be);
tir_br(m, bm);
tir_set_block(m, bm);
let x: int = tir_phi(m, tir_val_ty(m, a));
tir_phi_add(m, x, x1, bt);
tir_phi_add(m, x, a, be);
// ...
```

### The text form

`--emit-tir` prints it, the verifier uses it in its messages.

```text
global @b: ptr<storage_buffer, buffer<u32>> set(0) binding(0)
global @dispatch_id: ptr<input, u32x3> builtin(global_invocation_id)

fn bump(%x.0: ptr<function, f32>) -> void {
^0:
    %1 = load f32 %x.0  ; src 52
    %2 = add f32 %1, f32 1.5  ; src 52
    store %x.0, %2  ; src 52
    ret
}
```

`^n` is the place of the block in the function. `%n` or `%name.n` is a value, numbered per function, parameters first. A constant is written at its
use with its type. A `selection_merge ^n` or `loop_merge ^n, continue ^m` line stands before the terminator. `; src n` is the byte offset in the
source file. ` nocontract` and ` unroll` mark the flags.

## 6. From the syntax tree to TIR

`tir_from_unit` returns its errors (section 12); an empty list means success. It lowers every kernel as one shader. `@wavefront` is applied later.

- All structs and functions are declared first, then filled, so the order in the source does not matter.
- One global per resource, set 0, binding = its position among the resource declarations.
- **Every local variable is a `TOP_VAR` with loads and stores**, value parameters and system values too. The pass `mem2reg` makes SSA of them. So the
  builder makes no phis for variables, only for `&&` and `||`.
- The left side of an assignment is a *place* (`TBldPlace`). From a pointer (variable, `inout` parameter, buffer element) fields, single components
  and indices extend one access chain. Swizzles of several letters and texels are read, changed and written back as a whole. The right side is
  computed first.
- An `inout` argument that is a variable of the right type is passed as it is. Everything else goes through a temporary variable and is written back
  after the call.
- `break` and `continue` are noted and connected when the loop is closed, so the blocks stay in the order of the source. Code after `return`, `break`
  or `continue` goes into a new, unreachable block.
- `let x: T;` stores zero each time it runs.
- **What cannot be lowered has the value -1.** The function that finds the mistake reports it (`tbld_err`) and returns -1; whoever gets a -1 returns
  -1 too and says nothing. A place that failed has the base `TBLD_BAD`. A `let` with such an initializer binds its name to -1. So one mistake gives
  one line.
- Code that nothing reaches is lowered like other code, because the manifest lists the resources that it names. That includes the step of a `for`
  whose body always leaves; `tbld_dead_steps` then gives the loop the `br header` of section 5. The condition of such a `do`/`while` is not lowered:
  what it names goes into `TFn.dead`. Only a source in XML could leave the loop from inside a step, and the reader refuses that (`x_step_leaves` in
  `xml`), because the step must lead back to the header.

**The limits of a shader** (`low_limits`). A call becomes a copy, so the calls of a kernel are counted through the functions it calls, 100000 at most
(`LOW_CALLS_MAX`), and so are its nested blocks, 1000 (`LOW_NEST_MAX`). SPIR-V takes 16383 labels in a `switch`, 16383 fields, 255 structs inside each
other and 255 parameters, and an element of a buffer that a kernel uses must be smaller than 4 GB. These limits hold for every target and every
`--opt`, so that a source has one answer. Only `--target spirv` has the limit of 65532 elements written in one array (`low_spirv_limits`).

**The conversion rules.** They define what mixed expressions mean, so they are part of the language:

0. Compute by the rules below, then convert the result to the type in the table of the checker. The checker refuses every mixture whose table type is
   an integer although an operand is real, and gives an integer literal the type of the real number beside it (`sema_arith_ty`, `sema_builtin_ty`,
   `sema_ternary_ty`), so this conversion never cuts.
1. An integer literal whose table type is `float` or `half` is a constant of that type.
2. Arithmetic, comparison and bit operations: the common type is the higher of `bool < int < uint < half < float`, and a scalar splats to the width of
   the vector. Vectors of different width, or a matrix with anything else, are an error. `& | ^` need an integer common type. Comparisons take only
   scalars.
3. Shifts keep the type of the left operand; the right one only gets the same number of components.
4. Built-in functions: all arguments get the common type. `abs sign min max clamp wave_active_sum` keep integers, all others lift them to `f32`. The
   result has the type of the first argument, so a wider argument behind it is an error. `dot` and `length` give a `float`.
5. Assignment, `let`, `return`, arguments, constructor components: convert to the receiving type; a scalar into a vector is converted, then splatted.
6. A constructor with one argument also cuts a longer vector. With several it converts each component and joins.
7. A condition that is not `bool` becomes `x != 0`.
8. A buffer index is an `int` or a `uint` and becomes `u32`. A texel coordinate is an integer vector of the width of the texture and becomes `u32x2`
   or `u32x3`.
9. Constants are folded at once where the value is certain (conversions except float to int, splats, constructors, `-`, `!`). `half` constants are
   read with `tir_const_fval`.
10. `&&` and `||` become a selection with a phi if the right side has a user call, a method, an atomic or a resource access (`tbld_has_effect`).
    Otherwise they are `TOP_AND`, `TOP_OR`. The name of a module constant counts as its initializer, so `a && READY` does not call what `READY` calls
    when `a` is false. Mathematical and wave functions do not count: moving a wave function into a branch would change its value. `?:` computes both
    arms and selects. It has the type of its first arm; a second arm that is wider or would be cut is an error, and an integer literal takes the type
    of a real arm beside it.

An index into an array or a vector is folded if it is a constant in range (the checker refuses a number that is not); otherwise it becomes
`min(uint(i), N - 1)`. Both back ends and both schedules therefore touch the same element. A constant table (`const W = float[5](…)`) with a run-time
index is copied into a variable and read through an access chain.

## 7. Cutting a wavefront kernel into stages

`twave_lower_cfg` runs **before the passes**, on the TIR of the builder, because there every value that crosses a cut goes through a variable. Each
stage is a new function that clones a region of the kernel's blocks. The original kernel is removed. Kernels without `@wavefront`, and all with
`--schedule megakernel`, are left alone.

| `sort` | stages |
|---|---|
| `"none"` | `_init`, `_bounce`, `_resolve` |
| `"material"` | `_init`, `_queue_reset`, `_generate`, `_prepare_dispatch`, `_sort_count`, `_sort_offsets`, `_sort_scatter`, `_shade`, `_resolve` |

**Shape** (`tw_shape`): the bounce loop is the last top-level loop that contains a trace. The trace stands at the top level of its body, or in one
`if` without `else` at the end of the body. The hit branch for `"material"` starts with the `committed_hit` binding and the `@sort_key` binding; the
cut lies behind them. A shape that cannot be cut is an error at the statement that is in the way (`tw_err`).

**The number of rounds** has to be known here: the stages do not test the loop condition, the host runs `bounces` rounds. `tw_trip_of` counts a loop
whose start, condition and step use nothing but constants and the loop variable, an `int` or `uint` that changes only in the step and does not wrap.
It has a formula for `i < N` and `i <= N` with a constant step; other loops it runs, up to 65,535 rounds (`tw_eval`: 32-bit integers, no real numbers,
no calls). If it cannot count but the condition has a constant bound, `tw_bound_of` warns and takes the bound as if the loop went there in steps of 1.
Without such a bound the kernel is an error. A loop whose condition is false from the start (`tw_never_runs`) gets `bounces` 1, the least that the
schema allows, and `_init` writes `yiri_alive = 0`. A loop with more rounds than a plan has room for gets a warning (`TW_PLAN_MAX`, 1,048,576
dispatches, the limit of `yiri::plan_kernel`); 2^32 rounds are an error.

**Edges** (`tws_edge`). When a stage clones the kernel's control flow, these edges change:

| edge of the kernel | in the stage |
|---|---|
| to the merge of the bounce loop (`break`) | write `yiri_alive = 0`, write the state, return |
| to the continue target (end of the body, `continue`) | clone the step if it is carried, write the state, return |
| to the loop header | from the code before the loop: write the whole state with `yiri_alive = 1` (0 if the loop never runs), then return, or go on with the body if this is the first round (below). Elsewhere: end of a round |
| end of the hit setup, `_generate` only | put a work item into the queue, count its key (below), write the state, return |
| `return` before or in the loop | write `yiri_alive = 2`, return |

The step is *carried* if the body or the code after the loop reads what it sets, or if it writes to a buffer or an image (`tw_lcarried`,
`tw_writes_out`). Each edge gets its own exit block, and its own copy of a carried step (`tws_step_copies`), so that they lie in the construct the
edge comes from. If two edges from different constructs share one, `spirv-val` refuses the module; `tir_verify` does not see it. `_bounce` clones the
hit side of the `committed` branch a second time, because the code behind the branch needs different exits for hit and miss.

`yiri_alive`: 0 the path ended (`_resolve` still runs the code after the loop), 1 alive, 2 the ray is finished (nothing more runs), 3 new (the code
before the loop has not run yet). Stages that trace return at once if it is 0 or 2. `_resolve` returns at once if it is 2. The tests for 2 exist only
in kernels that have such a `return`.

**The first round.** If the code before the loop only reads and computes (`tw_first_round`), `_init` writes `yiri_alive = 3` and nothing else, and the
first `_generate` or `_bounce` runs that code. It stays in `_init` if it writes to a resource, traces, uses wave operations, or reads a buffer or an
image that the first stage of a round writes (`tw_acts`, `tw_res_use`): in that case a ray could see what another ray has just written.

**The ray state** (`tir_wave_cut.yiri`, from `tw_lclass` on). A *unit* is a variable, or a field of a struct variable. A unit is stored if it is live
at a cut, except:

- the `@dispatch_id` parameter, which every stage sets to `uint3(ray, 0, 0)`, unless the kernel writes to it;
- values that are cheap to get again (`tw_remat_val`): one single store before the loop, a tree of at most 8 instructions of integer arithmetic,
  comparisons, logic and moves over constants, `@dispatch_id`, and what stays the same during a frame: `len()`, `size()`, and fields of `constant` and
  `push` at constant places (`tw_frame_const`). No float arithmetic (fused operations could differ between stages), no other memory, no calls;
- hit and sort key, which travel in the work item.

If in doubt, the analysis stores: a partial store is also a read, an `inout` argument reads and writes the whole variable. A missing value would be a
silent error on the GPU. When you add an instruction that takes a pointer, look at `tw_lclass`. A unit that is chosen but cannot be stored (an array of
3-component vectors, a `half`, a `ray` inside a struct) is an error that names the variable (`tws_state_errs`).

**The buffers of the state** (`tir_wave_plan.yiri`). `twp_plan` decides, before any stage is cloned, which fields share a buffer and where each stage
loads and stores them. What the GPU time follows is the number of cache lines a stage touches, not the number of bytes.

- The fields are divided among at most seven buffers (`TWP_MAX_GROUPS`); `yiri_alive` has one more of its own. Vectors and matrices are split into
  scalar members, so there is no padding.
- `twp_sites` notes where the stages read and write each field. `twp_cluster` first joins fields that are touched at the same places, then joins
  groups as long as the estimated cost (`twp_line`) falls. The numbers in that estimate were fitted on one card.
- A field is loaded in front of the block of its first use, and stored where a path has changed it (`tws_node_loads`, `tws_node_stores`,
  `tws_repack`), not in the head and at the end of the stage.
- The components of a vector are loaded in the order y, x, z. On AMD this gives the bits of the megakernel. Do not tidy it up.

**Ray queries** cannot be stored, because a query exists only within one call of a shader. If a stage reads a query that another stage has traced, the
value is undefined, and neither `spirv-val` nor dxc reports it. `twr_check` in `tir_wave_rq` follows every query through the region of each stage and
through the functions that get it: a read that no trace of the stage comes before is an error, one that only some paths trace before is a warning.

**Names.** The stages are called `<kernel>_init` and so on, the buffers `yiri_<kernel>_state`, `_header`, `_items`, `_sorted`, `_dispatch`, the
structs `YiriWorkItem_<kernel>` and `YiriQueueHeader`. A kernel, a resource or a struct of the user that takes one of them is an error (a struct only
if its fields differ). The other names give way to the user's and get a `_` at the end: the buffers `_state1` … `_alive`, `_runs` (`twp_free`) and the
structs `YiriRayState_<kernel>`, `YiriRayState1_<kernel>` …, `YiriRayAlive_<kernel>`, `YiriQueueRuns_<kernel>` (`tws_struct_free`). Only with
`--wave-state parity` is a different struct `YiriRayState_<kernel>` still an error. A new name must give way in the same manner, because refusing it
would break sources that compile today. A new stage name goes into `kernel_stages`.

**Queue and sorting.** Generated buffers get the slots after the user's resources: header (`count`, `cursor`, `bucket_count[B]`, `bucket_offset[B]`),
items, sorted items, the first buffer of the state, indirect arguments, then the other buffers of the state and the counters of the runs; for `"none"`
only those of the state. `B` is the largest `sort_buckets` of all kernels in the file. It only sets the size of the two arrays: a counting sort over
`key % sort_buckets`, with the number of the kernel itself, orders the items. Work items hold the ray index, the key and only those hit fields that
`_shade` reads.

- **Atomics.** The stages take slots with one atomic operation per group of lanes, not per lane (`tws_wave_add`: ballot, prefix count, first lane
  adds, broadcast). In the sort, `tws_wave_groups` groups the lanes of a wave by key in a loop that does not touch memory, and then one atomic
  instruction adds the sizes of all groups. A lane leaves the loop exactly once, so every item is counted exactly once.
- **Four dispatches a round** (`TWItem.few`). `_generate` puts items at `cursor` and counts their keys. `_prepare_dispatch` closes the queue
  (`count = cursor`), adds up the offsets and sets `cursor` and the counts to 0 for the next round. So `_queue_reset` has work in the first round
  only, and `_sort_count` and `_sort_offsets` are empty. The manifest says so with `rounds` (1, 0, 0). A host that ignores `rounds` and runs all seven
  must get the same result: keep it that way.
- **Runs** (`tws_run_count`). A kernel with 240 bytes of state or more (`TWQ_RUN_STATE`) is sorted in up to 64 runs of neighbouring items, so that the
  state of one run stays in the cache while `_shade` goes through all keys. A run has at least 4,096 × `sort_buckets` items (`TWQ_RUN_ITEMS`), so a
  small frame is sorted in one piece. The counters are in the buffer `_runs`, all seven stages have work, and the manifest has no `rounds`.
- `count` is the number of items of the round from the end of `_prepare_dispatch` on, in every variant. This is promised to hosts.

`--wave-queue parity` and `--wave-state parity` choose a simpler form of each: one atomic operation per item, and a state in one buffer that is read
and written as a whole. They exist to find out whether a wrong result comes from these optimizations.

The strides of the state buffers (`tws_strides`) and of the items in the manifest are computed separately from the SPIR-V layout, and compared. The
message ``internal compiler error in the wavefront stages of `k`: the ray state takes … bytes, the manifest says …`` means that two of the layout
rules in section 11 disagree.

## 8. The passes

`tir_opt_run(m, cfg)` with `TOptCfg { level, contract_off, verify_each }`. Level 0 does nothing. Level 1, in `tir_optimize_ex`:

```text
clean → inline → drop-fns → clean → mem2reg
then at most 12 rounds, until nothing changes:
    fold → cfg → mem2reg → cse → load-forward → dce
flatten, and if it changed anything, one more round of the above
ray-flags
layout
```

| pass | function | what it does |
|---|---|---|
| clean | `topt_clean_fn` | removes unreachable blocks, repairs phis. Merge and continue targets of reachable headers stay, emptied down to one terminator |
| inline | `topt_inline_module` | expands every call, callees first. Calls between functions that call each other in a circle stay |
| drop-fns | `topt_drop_fns` | removes functions that no kernel reaches |
| mem2reg | `topt_m2r_fn` | variables whose address does not escape become values. Structs are split into fields, vectors are not split. Variables with a run-time index stay in memory |
| fold | `topt_fold_fn` | constants, identities of integers and bools, phis with one value, branches and switches with a known target |
| cfg | seven steps, below | |
| cse | `topt_cse_fn` | equal pure instructions, along the dominator tree. Loads only from read-only memory. Image reads only if the function writes no image. No wave functions |
| load-forward | `topt_lf_fn` | within one block, a load takes the value of an earlier store or load of the same address. Two buffers may be the same memory |
| dce | `topt_dce_fn` | keeps `store`, `atomic`, `img_write`, `rq_init`, `rq_proceed`, `rq_confirm`, `call`, terminators, and what they need |
| flatten | `topt_flat_fn` in `tir_opt_flat` | turns the whole body of an innermost loop with 2 to 32 constant rounds and no `break` into one block with `select`s. A conditional load from a storage buffer gets the index `select(cond, j, i)`, where `i` is the index of an earlier access to the same buffer that dominates it. Never computed ahead of its condition: side effects, wave functions, ray queries, images, integer division by something that may be 0 or -1, float to int, an index that may be out of range |
| ray-flags | `topt_ray_fn` in `tir_opt_ray` | adds bits to the flags operand of `rq_init`, from what the `proceed` loop does and what is read of the committed hit. Changes nothing else. The number of `proceed` rounds may change, so a query whose number of candidates can become a value is left alone |
| layout | `tir_fn_sort_rpo` | blocks in reverse postorder |

`cfg` runs for each function: clean, empty selections (become `select`), empty switches, loops that run once, moving merges, clean, joining blocks.
*Loops that run once* come from the inliner: a callee with several `return`s is wrapped into a loop whose merge is the point after the call, and each
`return` is a `break`. `topt_remerge_fn` removes such a loop by collecting the breaks at the merge of a selection. It must not enclose the merge of a
selection that stays (`topt_remerge_traps`, `topt_remerge_sound`) and must not touch a switch whose merge more than one path reaches. Where it cannot,
the loop stays; that is valid.

`--fp-contract off` marks after the passes (`tir_mark_nocontract`). `YIRI_OPT_SKIP` switches `flatten`, `ray-flags` or both off. The limits of
`flatten` (32 rounds, `TOPT_FLAT_COST`, `TOPT_FLAT_LONE`) were measured on one card; it loses where nearly every neighbour is rejected.

### What every pass must keep

- The module verifies after the pass, not only at the end.
- A block has one terminator, phis come first, variables stand at the head of the entry.
- If a selection header loses its `br_cond` or `switch`, its mark goes too. Merge and continue blocks of live headers are never deleted.
- A pass that cuts the last way to a continue target has to end this block with `br header`: `topt_dead_cont_fn`, called after inlining a function and
  after folding all functions.
- Phis have one pair for each current predecessor. Remove the pair when you remove an edge (`topt_phi_drop`), rename it when a block takes over the
  end of another (`topt_retarget_succs`).
- Replace `old` by `new` only if `new` dominates `old`.
- Side effects keep their number and order. Nothing moves from one block to another, with two exceptions: two blocks joined by an unconditional edge
  become one, and `flatten` computes pure instructions ahead of their condition. Wave functions depend on the lanes that run them, so moving, merging
  or folding them changes results.
- The result is what the GPU computes. **If it is not certain, do not fold.**
- Do not make instructions that you throw away again. The HLSL names a constant table by the id of its instruction (`yiri_k<id>`), so an extra id
  changes the text of kernels that have nothing to do with your change.

### What is left out on purpose

- Identities of floats (`x * 1`, `x + 0`, `x - x`): they differ for denormals, -0 and NaN.
- Folding float division and remainder, square roots, `exp`, `log`, `pow`, trigonometry, `frac`, `dot`, `length`, `cross`, `lerp` and anything `f16`:
  the device is allowed to be less exact than the compiler.
- Forwarding loads between blocks, and removing stores to buffers: other threads may see them.
- Unrolling loops, splitting vectors into components (the driver does both, and does worse with loops that are unrolled before it sees them).

### Working with `TOpt`

There are no use lists. Write `topt_replace(o, m, old, new)`; every pass resolves operands as it meets them (`topt_resolve`) and finally over the
whole function (`topt_sweep`). `topt_kill` deletes one instruction. Set `o.changed = true` when you changed something, or the loop ends too early; do
not set it when you did not, or it runs all 12 rounds. A function that no step changed in a whole round is not visited again, so a change that you do
not report is also a pass that does not run.

**Graphs are kept.** Ask for the graph of a function with `topt_cfg(o, m, f)`; it is in `o.cs[f]`. After you add, remove or join blocks or change a
terminator, call `topt_stale(o, f)`. `topt_forget(o)` drops all of them: call it when the numbers of the functions change, and before a fixed point
that follows a pass that does not know this rule. `--tir-verify-each` compares every kept graph with a fresh one. After a change of the control flow,
a `TCfg` in your hands is wrong: change one thing, return, let the caller call again.

**Tables are kept.** A table by instruction or block id is a `TTab` in `TOpt`. `topt_tab_open` starts a new one without clearing the array, and an
entry that was not set since reads as -1. Do not make an array of the size of the module for each function: in a file with many kernels that takes
most of the time.

## 9. The verifier

`tir_verify(m)` returns one string per error, in the form ``fn name ^block: %3 = add: text``; `tir_verify_src` also gives the byte offsets. It runs
after the builder, after the slicer, after the passes, and between them on demand (section 15). It checks:

- the type table, the constants and the globals;
- every block: not empty, terminator last and only there, phis first, variables only at the head of the entry;
- all the rules under "Control flow" in section 5, including back edges and the targets of a `switch`;
- that definitions dominate uses, in reachable blocks;
- the operand and result types of every instruction, and that no operand is `TOP_DEAD`;
- kernels: no result, no parameters. Calls: a pointer argument is a variable or a pointer parameter.

It is stricter than `spirv-val` about branches that leave a loop, but it does not replace it. `spirv-val` also knows the rules of Vulkan, layouts and
the width of `cross`, and two rules about structure: nothing enters a selection except through its header, and every block of a continue construct
leads to the back edge. The gate `new_backend_val` runs both on every kernel of the repository.

If the verifier refuses the output of the builder, the builder is wrong, or the checker let something through. The user then sees
`internal compiler error: the generated code does not verify (…)` (`low_verify`). Give the checker or the builder a message of its own for that case.

## 10. The two back ends

Both take a verified module and one entry, and lower only what the entry reaches (`--target hlsl` writes the whole module, `hlsl_from_tir`). Neither
verifies nor optimizes. They stop with `tir_bug` at something they do not know. **They must compute the same values**: a change in one usually needs
the other.

| | SPIR-V (`tir_spv`) | HLSL (`tir_hlsl`) |
|---|---|---|
| output | SPIR-V 1.6 for Vulkan 1.3, binary, written directly | text; dxc makes DXIL: `-T cs_6_5 -E <entry> -HV 2021`, plus `-enable-16bit-types` if there is an `f16` |
| control flow | block by block, merges are copied. Before that `tspc_fn` repairs the continue constructs and `tir_fn_sort_rpo` sorts the blocks | rebuilt into `if`, `for (;;)`, `switch` |
| phi | `OpPhi` | a variable at the head of the function, assigned on every edge |
| values | one id each | one `_N` each, or written into the expression that uses it, if that is safe |
| resources | set 0, binding = slot | `register(<class><slot>)`: `t` acceleration structure and `texture*`, `u` buffer and `rwtexture*`, `b` constant and push, `s` sampler |
| buffer layout | `Offset`, `ArrayStride` by std430. A type may exist three times: plain, `_std430`, `_std140` | padding members `yiri_pad<k>` bring the packing of dxc to std430 |
| `constant<S>` | std140 block | `ConstantBuffer<S>`. `--target hlsl` and `dxil` refuse layouts that differ (`thy_differs`) |
| `push<S>` | push constant block, no binding | `ConstantBuffer<yiri_push_S>` with padding |
| `bool` in memory | `i32`, compared with 0 on load | `bool`, 4 bytes |
| whole structs from memory | `OpCopyLogical`; with a `bool` inside, member by member | assignment |
| shift amount | masked with `& 31` by the lowering | HLSL masks |
| `%` of signed integers | `x - x / y * y`. Vulkan leaves `OpSRem` undefined for negative operands; it is used only if both are surely not negative (`tsp_nonneg`) | `%` |
| matrices | operations column by column, `ColMajor` | `transpose` where a column is needed |
| array constants | `OpConstantComposite` | `static const T yiri_k<id>[N]` |
| no fused operations | `NoContraction` on `add`, `sub`, `mul` | `precise` variables, also for division and functions that dxc expands (`tir_opt_expands_fp`) |
| names | kept as debug names; the entry name stays, or `main` with `--spirv-entry-main` | a name that HLSL uses gets `_yiri` (below) |
| capabilities | collected from use (`tsp_caps`) | |
| ray query variable | `OpTypeRayQueryKHR`. The flags `0x100` and `0x200` need `RayTraversalPrimitiveCullingKHR` | `RayQuery<…>` with the constant flags that all its traces share, `RAY_FLAG_NONE` if the query is an argument of a call (`thl_rq_type`) |

**Tables for all entries.** `spv_run` and `thl_run` make the tables of a module once, and every entry uses them. At its end, an entry takes back what
it wrote (`tsp_wipe`, `thl_wipe`). So a new field in `THl`, or a new table in either back end, needs a line in the wipe. Otherwise the text of a
kernel depends on the kernels before it. The test `dxc_side_by_side` compares two orders of the same kernels.

**dxc side by side.** `hlsl_dxc_run` writes the HLSL of all entries, runs dxc for them with `run_all`, the longest text first, and prints what they
said in the order of the entries. If one fails, the entries behind it are not reported, but their `.dxil` is deleted too.

Points that are easy to get wrong:

- **SPIR-V**: a constant is made at its first use. An operand that is not lowered yet (a value from the back edge) gets its id early. In `spv.yiri`
  make all operands of an instruction before you open it: helpers that write into another section may be called in between, those that write into the
  function body may not. An entry lists every global it reaches in its interface.
- **SPIR-V**: from every block of a continue construct a way has to lead to the back edge, so no such block may end in `OpUnreachable`. `tspc_fn` in
  `tir_spv_cont` makes it a branch to the merge of the construct around it, and gives a loop without a back edge one that is never taken. A value that
  no longer dominates its uses then goes through a variable (`tspc_rejoin`). This is done here and not in a pass, so that a module that was valid
  before keeps its bytes.
- **SPIR-V**: `spirv-val` refuses a constant negative index, even where the code never runs. A buffer index that the passes folded to one is written
  as the `uint` with the same bits (`tsp_buf_index`).
- **HLSL**: a value is written into its user only if it has one use, in the same block (`thl_pure`). A read of memory also needs that no side effect
  lies between (`thl_memread`). Wave functions and values marked for no contraction are never written in. An instruction that is a statement in HLSL
  (`GetDimensions`, `Interlocked…`) is neither pure nor a read there.
- **HLSL**: a bare `1` has no type there. Where no other operand gives it one (the left side of a shift, two literals, `-`, `~`), it is written as
  `int(1)` (`thl_typed`). A comparison of a float with itself is written with `isnan`, because dxc folds `x != x` to false.
- **HLSL**: `+`, `-`, `*` and unary minus on `int` are computed in `uint` and converted back once at the end of the chain (`int((uint(x) + 1u))`). dxc marks
  arithmetic on `int` as `nsw` and folds the comparisons, divisions and shifts behind it as if it could not overflow. A constant shift amount is masked
  with 31.
- **HLSL**: `continue` repeats the continue block at each place where it occurs, because HLSL would skip it. Inside a `switch`, HLSL's `break` leaves
  the switch; leaving the loop around it goes over a flag `yiri_ladder_N`.
- **HLSL**: names made by the compiler are `_N` and `yiri_…`. If a user's name is the same, an underscore is added (`thl_take`, `thl_gname`,
  `thl_sname`).
- **HLSL**: which names are taken depends on what they name. `thl_reserved` holds for everything, `thl_reserved_top` for functions, structs and
  resources, `thl_reserved_struct` and `thl_reserved_fn` add to it. A function may not be called like any built-in function of HLSL, also one that we
  never write: if the arguments fit, dxc calls its own function and says nothing.
- **HLSL**: the name of a kernel is known outside. `--target hlsl` refuses one that dxc does not take as an entry (`thl_bad_entry`), or that hides a
  built-in the kernel uses (`hlsl_names`). `--target dxil` uses another name in the temporary text and for `-E` (`hlsl_from_tir_entry`); files and
  manifest keep the user's.
- **HLSL**: a ray query that no reached code uses is not written (`thl_rq_unused`). dxc would mark the shader as one with ray tracing, remove the
  query, and then refuse its own output. A kernel that another function calls needs a prototype.

dxc is looked up in `YIRI_DXC`, then `PATH`, then `%VULKAN_SDK%\Bin`.

## 11. The manifest and the layout rules

`tir_wave_man.yiri` writes the manifest for every kernel: from the TIR before cutting (resources, slots, what a kernel and the functions it calls
name, in unreached code too: `twm_used`), the annotations, and the result of the slicer. It is text, compared byte by byte with goldens. The schema is
`schema/yiri-manifest-v1.schema.json`, the reader `cpp/manifest/`. New optional fields are allowed, because the schema and the readers accept fields
they do not know (test `manifest_schema`); everything else in it is frozen (see AGENTS.md).

A layout is computed in four places that must agree:

| place | used for |
|---|---|
| `pack_size`, `pack_align`, `arr_pack_size` in `types.yiri` | checks, single fields in `tir_hlsl_lay.yiri` |
| `twm_*` in `tir_wave_man.yiri` | `stride` and `size` in the manifest. 0 means "not known": then the field is left out, never guessed |
| `tsp_size`, `tsp_align`, `tsp_stride` in `tir_spv_ty.yiri` | SPIR-V decorations |
| `thy_*` in `tir_hlsl_lay.yiri` | padding of HLSL structs; the places of HLSL and of the manifest, compared field by field (`thy_differs`) |

The host allocates `count * stride` bytes, and the shader derives the count from the size. A stride that is too small drops rays without a message.
After a change here run the tests `new_backend_dxil`, which reads the strides back out of the DXIL, and `wave_state_selfcheck`. `new_backend_dxil`
compiles every kernel with the default `--opt 1`; one with the line `// gate: --opt 0` goes through at `--opt 0` as well.

## 12. Diagnostics

Every mistake in a source has a position. It goes through `emit_diag_full` in `diagnostics.yiri`, which prints ``file:line:col: error: …`` and, with
`--diag-json`, one JSON line. An offset counts in the file that the item came from, not in the main file.

| step | report with | which file |
|---|---|---|
| parser, XML reader | `parse_error_at`, `x_diag` | the one being read |
| checker | `sema_err(s, offset, text)`, `sema_warn` | the one of the current item; `sema_err_in` for another item |
| recursion | `crec_say` | the one of the item you name |
| builder | `tbld_err(b, offset, text)` | the one of the function, or of the constant whose initializer is being lowered |
| slicer | `tw_err(sl, offset, text)`, `tw_warn` | the one of the kernel |
| driver | `emit_error`, `decl_error` | the main file |

- The builder and the slicer print nothing. They return `LowDiag`s (`item at part sev msg`); offset -1 stands for the declaration of the item, or of
  its field or parameter `part`. `low_put` drops repetitions, `low_report` sorts by position and prints. The verifier's texts take the same way
  (`low_verify`).
- No manifest and no shader is written before `low_stop` has seen all errors and warnings, because `--deny-warnings` must not leave them behind. So
  count every warning that you print: in `s.warns`, `SrcMap.warns` (lexer) or `LowCtx.warns`.
- A line that begins with `yiric: ` has no position and no JSON. It is for the command line, files, `dxc` and the summary, not for a mistake in a
  source.
- `tir_bug` is for what no source should be able to cause: `internal compiler error: …; please report it with this file`.
- A mistake that a user can make deserves a message from the checker, which also sees files without a kernel. For those `--check` ends before the
  builder. So if the checker learns to see what only the builder refused, it may only warn: the file is accepted today.
- A message names the thing in backticks, says what is wrong and what to write instead. Write types as in the source, with `tir_ty_src` (`float3`) or
  `tir_ty_a` (with its article), not with `tir_ty_str` (`f32x3`).
- Do not drop anything silently: an option, an annotation argument or a name without effect gets at least a warning.
- One mistake, one message. An expression of type `<error>` keeps later checks quiet, in the builder the value -1 does.
- The wording is not part of the compatibility promise, but tests hold parts of it: search `tests/` for the old text.

## 13. Recipes

### Add a built-in function

Take `exp2(x)` as the model; `git grep -n '"exp2"' selfhost` shows every place. In this order:

1. `sema.yiri`: the number of arguments in `builtin_arity_ok`, the result type in `builtin_ret_ty`, the names of the parameters in `builtin_params`
   if it is not a single `x`. Refuse argument types that make no sense, with a message, as `sema_cross_args` does.
2. `tir_build_expr.yiri`: the name in `tbld_is_builtin`. In `builtin_keeps_int` (`sema.yiri`) if it keeps integers. In `tbld_builtin` if the result is
   not of the common argument type. If existing instructions can express it, build those here, and you are done with the back ends.
3. `tir_verify.yiri`: its class in `tir_builtin_class`, and a new class with its own check if none fits.
4. `tir_spv.yiri`: `tsp_glsl_inst` for a GLSL.std.450 instruction, otherwise `tsp_i_builtin`. A new capability also needs a field in `TSpv` and a line
   in `tsp_caps`.
5. `tir_hlsl.yiri`: the list in `thl_builtin_rhs`, or its own case; the HLSL name in `thl_reserved`, so that a user's identifier of the same name is
   renamed.
6. `tir_opt.yiri`: `tir_opt_expands_fp` if dxc expands it into several float operations. `tir_opt_fold.yiri` only if the result is exact on every
   device. Its price in `topt_flat_builtin` (`tir_opt_flat.yiri`) if it is not a plain operation.
7. If it depends on the lanes that run it, make `tir_builtin_is_wave` true for it, and its result varying in `check_expr_raw`, as for `wave_lane`.
8. Tests: a kernel in `tests/regression/kernels/` with every argument type, a diagnostic for the wrong use, the name in the list of
   `tir_spv_selftest.yiri`.
9. `tools/vscode-yiri/syntaxes/yiri.tmLanguage.json`, the reference in three languages, `docs/agents/writing-yiri.md`, the changelog.

**Compatibility.** A user's function or struct wins over a built-in of the same name (`sema_fn_wins`, `sema_struct_call`). So a source that defines
`fn step(…)` keeps its meaning when `step` becomes a built-in; add a test that shows it for the new name. Constructors are different, because they win
over a user's function. A new one, such as `half(…)` or `float3x3(…)`, takes its name away from functions that have it today: ask first (AGENTS.md). A
new type must lose to a user's struct of the same name; do not add its name to those that `sema_struct_name` refuses.

### Add a statement

1. `lexer.yiri`: a keyword, if it needs one. **A new keyword breaks sources that use the word as a name.** Recognize it by its place in the parser
   instead, or ask first (AGENTS.md).
2. `parser.yiri`: a constant `ST_*`, the parsing in `parse_stmt`. Reuse the fields of `Stmt`. If it has expressions in new places, extend
   `expr_walk_stmts`.
3. `sema.yiri`: the rules in `check_stmts`, and in `sema_flow_stmt` whether the code goes on after the statement. Then look at every function that
   walks nested statements: reserved names, traces in `@wavefront` kernels, calls and recursion, local names, arrays, exits at the end of a `switch`
   case (`sema_v11_ends`), stray `continue`. Most of them follow `init`, `body`, `else_b` and `step` of any statement and need no change if you use
   these fields. `git grep -n else_b selfhost` finds all of them, in the other files too.
4. `reach.yiri`: `reach_calls_stmts`, for the same reason.
5. `tir_build.yiri`: `tbld_stmt`, the source position in `tbld_stmt_src`; and `tbld_refs_stmt` in `tir_build_expr.yiri`. Build only the shapes of
   section 5. No pass and no back end needs to know a new statement.
6. `tir_wave_cut.yiri`: `twn_walk`, which follows the scopes of the source to name the fields of the state.
7. `xml.yiri`: writer and reader, and the row of the element in `x_form`. A document that could be read stays readable.
8. `hostcpp.yiri`: C++ for it, if host units may use it. The compiler's own sources may not.
9. Tests: goldens for a kernel that uses it in every position (in loops, in a `switch`, in a bounce loop under both schedules), diagnostics, the XML
   round trip (every golden test includes it), a host probe in `selfhost/probes/` that runs it on the CPU.
10. The grammar of the VS Code extension, the reference, `writing-yiri.md`, the changelog. The language version rises by one.

### Add an instruction to TIR

`tir.yiri` (constant, name in `tir_op_name`, constructor, `tir_has_result`), `tir_verify.yiri` (`tir_type_err`), `tir_dump.yiri` if its attributes
should be printed. Then decide for each pass: does `dce` have to keep it, may `cse` merge it (`topt_cse_ok`), does it end what `load-forward`
remembers, does `mem2reg` see its pointer operand as an escape, may `flatten` compute it ahead of its condition (`topt_flat_cost`), is it a side
effect in a `proceed` loop (`topt_ray_loop`)? In the slicer: `tw_lclass` if it takes a pointer, `tw_writes_out`, `tw_acts` and `tw_res_use` if it
reads or writes a resource, `twr_step` and `twr_read` if it takes a ray query, `tws_clone` and `tws_copy_blocks` if it carries block ids or a table,
`tw_remat_op` if it may be computed again. Both back ends; in HLSL also `thl_pure` and `thl_memread`. All three self tests. Finally this file.

### Add a pass

1. Write `fn topt_<name>_fn(inout o: TOpt, inout m: TMod, f: int) -> bool` in one of the `tir_opt_*` files.
2. Call it for every function in `tir_optimize_ex`, followed by `topt_check(o, m, "<name>")`. The name appears in the messages of `--tir-verify-each`.
3. Keep the rules in section 8. Set `o.changed`, use `topt_cfg`, and call `topt_stale` when you changed blocks or terminators.
4. If it is worth measuring, give it a name in `topt_skips`, so that `YIRI_OPT_SKIP` can switch it off.
5. The order of results must not depend on the order of a `map`: output is compared byte by byte, on all platforms.
6. Compile everything with `YIRI_TIR_VERIFY_EACH=1` (the gate `new_backend_val` does), compare sizes before and after with `scripts/tir-opt-size.ps1`,
   and run the GPU tests: a wrong transformation passes every other test.
7. Many goldens change. Review them as section 14 says, and say in the commit why the new code is equal.

### Add a flag

`main.yiri`: parse it, name it in `usage()`, refuse it where it has no meaning. If it changes the module, put it into `CRecCfg` too, so that the
recursion check looks at the same module. A flag, its values and its exit codes are part of the promise from the first release on. Add cases in
`tests/regression/cli/index.json`, and the flag to the command line document in three languages.

## 14. Goldens

A golden test compiles a kernel with the default options and compares three files byte by byte: `<stem>.spvasm` (the text of all entries),
`<stem>.yiri.json`, `<stem>.xml`. Then it compiles the XML and compares again. Both `yiric` and `yiric_stage1` must match.

| directory | content |
|---|---|
| `tests/conformance/` | the language as a whole. Does not grow with bugs. See its README |
| `tests/regression/kernels/` | one kernel for each bug or feature |

**To rebake one**, on purpose, after you know why it changed:

```sh
cmake -D UPDATE=1 -D YIRIC=$PWD/build/yiric \
      -D SRC=$PWD/tests/regression/kernels/<name>.yiri \
      -D GOLD_DIR=$PWD/tests/regression/kernels/<name> \
      -D OUT_DIR=$PWD/build/golden/<name> \
      -P cmake/YiriConformanceCheck.cmake
```

Use absolute paths, and `yiric.exe` on Windows. `GOLD_DIR` must exist. For the conformance kernels it is
`tests/conformance/kernels/<group>/<stem>`, and `index.json` names the source. `-D UPDATE=1` still checks the XML round trip. Without it the
command only compares.

**Review the difference before you commit it.** Never rebake to make a red test green.

1. Which files changed? `.xml` only changes with the syntax tree. `.yiri.json` only changes with resources, stages or the state; ask yourself what a
   host sees. `.spvasm` changes with almost everything.
2. SPIR-V ids shift after the first new instruction. Compare the TIR instead: `yiric k.yiri --emit-tir-wave --opt 1` with the old and the new
   compiler. It is numbered per function.
3. Read at least one changed kernel to the end. Does it compute the same? `spirv-val` must accept it.
4. If the passes, the slicer or a back end changed, run the changed kernels on a GPU. A golden cannot see a wrong value or a hang.
5. Say in the commit message whether the change corrects something that contradicted the reference, or changes only the generated code.

**To add one**: put `<name>.yiri` into `tests/regression/kernels/`, add `{ "name": "<name>", "code": 0 }` to `index.json` there, create the
directory `<name>/`, bake it, configure again. Two tests appear, and configuring asks you to raise `tests/gate-count.txt`.

## 15. Finding a bug

First find the step that is wrong, from the end:

| question | how |
|---|---|
| Is it a pass? | `--opt 0`, then `YIRI_OPT_SKIP=flatten` and `YIRI_OPT_SKIP=ray-flags`. If only `--opt 0` is right, use `--tir-verify-each` and compare `--emit-tir` with `--opt 0` and `--opt 1` |
| Is it the slicer? | `--schedule megakernel`. Then `--wave-state parity`, then `--wave-queue parity` |
| Is it a back end? | compare `--emit-spvasm` with `--target hlsl --emit-hlsl`. Both come from the same TIR |
| Is it fused arithmetic? | `--fp-contract off` |
| Is it the builder? | `--emit-tir` prints the TIR even if the verifier refuses it, and then what the verifier says |
| Is it the checker? | `--dump-types` prints `id start end type` for each expression, with byte offsets |

| switch | effect |
|---|---|
| `--emit-tir` | TIR of the builder, every kernel as one shader. `--opt 1` adds the passes (default here: 0) |
| `--emit-tir-wave` | the same after cutting into stages |
| `--emit-spvasm` | SPIR-V of all entries on stdout, sorted by name, in the format of `spirv-dis --raw-id` |
| `--emit-hlsl` | with `--target hlsl` or `dxil`: the HLSL on stdout |
| `--tir-verify-each`, or `YIRI_TIR_VERIFY_EACH=1` | verifies after every pass and stops with ``tir_opt: after `<pass>`: …`` at the first that breaks a rule |
| `YIRI_TIR_VERIFY_DUMP=1` | also prints the TIR at that point |
| `--wave-queue parity\|wave`, `--wave-state parity\|live` | simpler or optimized queue and state; also `YIRI_WAVE_QUEUE`, `YIRI_WAVE_STATE` |
| `YIRI_OPT_SKIP=flatten`, `ray-flags`, `flatten,ray-flags` | leaves the named passes out |
| `YIRI_WAVE_SORT_ROUNDS=0..64` | 0: one atomic operation per item in the sort. Any other value: lanes with the same key are grouped (default) |
| `YIRI_WAVE_SORT_RUNS=0..64` | number of runs of the sort. 0 and 1: no runs. Default: by the size of the state. A run has at least 4,096 × `sort_buckets` items |
| `YIRI_OPT`, `YIRI_FP_CONTRACT` | the same as `--opt`, `--fp-contract`, for programs that start `yiric` themselves |
| `--tir-selftest`, `--spv-selftest <file>`, `--tir-spv-selftest <dir>`, `--tir-hlsl-selftest <dir>` | the built-in tests of the IR, the SPIR-V writer and the two back ends |

When it compiles, the compiler prints a line for each variable that it uses or cannot read, for example `yiric: opt 0 (YIRI_OPT)`; the two `VERIFY`
variables have none. `--check` uses the variables too, without a line. `--emit-tir` and `--emit-tir-wave` do not look at `YIRI_OPT` and
`YIRI_FP_CONTRACT`, but with `--opt 1` they follow `YIRI_OPT_SKIP`.

Then make the kernel smaller until a few lines are left, and add it to `tests/regression/kernels/` with the fix. If the bug is a refusal or a
wrong message, it belongs into `diagnostics/`, `cli/` or `schedule/` beside it.

Scripts: `scripts/tir-gate.ps1` builds and verifies the TIR of every kernel in the repository, `scripts/tir-wave-selfcheck.py` checks the stages with
an analysis of its own (reads before writes, stale fields, strides), `scripts/tir-opt-size.ps1` compares sizes. For speed, `yiri_shader_lab` runs two
versions of a shader in turn in one submission and compares their outputs; `yiri_shader_lab --help` explains its scripts. `scripts/shader-lab.py`
makes a folder that measures the card of another computer (without the GI chain, whose kernels are not in the repository). `yiri_bench` also measures
wavefront frames in parts if `YIRI_BENCH_CACHE_MB` gives the size of the last-level cache in MB. For a GPU that hangs see
[docs/en/gpu-tracking.md](../en/gpu-tracking.md).
