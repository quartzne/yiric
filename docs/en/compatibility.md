# Versions and compatibility

This document says what stays the same and what can change when you move to a new version of yiri. It is for people who write kernels, people who use
`yiric` in their build, and people who develop an engine that reads the manifest.

## The four versions

There are four versions, each with a number of its own. The version of the package goes up with every release. The others go up only when the thing
they refer to changes.

| Version | Now | Where it is written | What it refers to |
|---|---|---|---|
| Package | v1 | `yiric --version`, `VERSION`, the CMake package | The release as a whole: programs, libraries and headers |
| Language | v1 | In parentheses in the output of `yiric --version` | The syntax and the meaning of `.yiri` files. [Language reference](language.md) |
| Manifest | schema 1 | `schema` in `*.yiri.json` | The fields of the manifest and their meaning. [Host contract](host-contract.md) |
| XML | 1 | `version` of the `<yiri>` element | The format of `--emit-xml` and `--from-xml`. [XML interchange format](xml-interchange.md) |

The versions of the package are simply counted: v1, v2, v3 and so on. Whatever a release changes, the number goes up by one, so the number does not
tell you how much has changed. The language version goes up by one when syntax or a feature is added. Source code for earlier versions still compiles
after that.

## What is promised

The following holds for every later version. What works with v1 keeps working with v2, v3 and so on. New features only add to what is there.

**Language.** Source code that compiles now also compiles with later versions, and it keeps its meaning. If a later version adds a built-in function
or a built-in type, a function or a struct of yours with the same name keeps its meaning. For example, in a program with `struct half2 { … }`, `half2`
is still that struct after a type `half2` has been added. If a later version accepts source code that is an error now, that does not break
compatibility. If the compiler behaves differently from the language reference, making it follow the reference counts as a bug fix. If this changes
the result of a kernel, the [CHANGELOG](../../CHANGELOG.md) says so.

The promise covers the meaning of the source, not the bytes of the output. The generated SPIR-V, DXIL and HLSL can differ from version to version, and
so can the generated buffers. Always use shaders and a manifest that come from the same compilation.

**Command line.** The options and commands of `yiric` and `yiri` (except the ones [below](#what-is-not-promised)), the exit codes, the rules for the names of output files, the position format of
diagnostics (`<file>:<line>:<col>`) and the fields of `--diag-json` are not removed and do not change their meaning. The same is true of these
environment variables:

- `YIRI_HOME`, `YIRI_YIRIC`, `YIRI_LIB`, `YIRI_DXC`, `YIRI_D3D12_DEBUG`
- `YIRI_OPT`, `YIRI_FP_CONTRACT`, `YIRI_WAVE_QUEUE`, `YIRI_WAVE_STATE`

**Manifest.** The meaning of the fields and values of schema 1 does not change. The changes that would break compatibility are listed
[below](#manifest-schema-1).

**XML.** Documents that can be read now can still be read by every later version.

**Headers and CMake package.** Code that uses `yiri/manifest.hpp`, `yiri/runtime.hpp`, `yiri/runtime_vk.hpp` and `yiri/runtime_dx12.hpp` still
compiles, and the names of the CMake package and its targets stay the same. The libraries are static, so rebuild your engine when you change the
package.

If a break should ever be unavoidable, there is a warning on standard error for at least one version before it. The [CHANGELOG](../../CHANGELOG.md) of
the version with the break says so at its very beginning, together with what you have to change.

## What is not promised

The following can change in any version, without a warning:

- The wording of diagnostics. In a program that reads them, rely on the position and the `severity` of `--diag-json`.
- New warnings. Any later version may add some, so a build that uses `--deny-warnings` can stop when you update `yiric`.
- The text that `--emit-spvasm`, `--emit-hlsl`, `--emit-tir`, `--emit-tir-wave` and `--dump-types` print.
- The names, the number, the slots, the `stride` and the contents of the generated buffers, and the number of dispatches in a bounce. The manifest
  lists them for each kernel. The only exception is the item count at the start of the buffer `yiri_<kernel>_header`, which the [Host
  contract](host-contract.md#generated-buffers) describes.
- How fast a kernel runs, and the size of a part that `yiri::part_rays_for_cache` suggests.
- The options for work on the compiler itself: `--dump-types`, `--emit-tir`, `--emit-tir-wave`, `--tir-verify-each`, `--spv-selftest`,
  `--tir-selftest`, `--tir-spv-selftest` and `--tir-hlsl-selftest`. They can also disappear.
- Environment variables for developing the compiler: `YIRI_TIR_VERIFY_*`, `YIRI_WAVE_SORT_*`, `YIRI_OPT_SKIP`.
- Environment variables for finding where the GPU hangs: `YIRI_GPU_TRACE`, `YIRI_GPU_TIMEOUT_MS`.
- The contents and the thresholds of the benchmark `yiri_bench`, the viewers (`yiri_view`, `yiri_dx12_view`), the environment variables that these
  programs read (`YIRI_BENCH_*`, `YIRI_VIEW_*`), and `scripts/`.
- The kernels and functions in `lib/`. They are not installed. If you want to use them, it is safest to copy them into your project.
- Headers that are not installed: `yiri_host_rt.hpp`, and `ast.hpp`, `bench.hpp`, `compile.hpp`, `ty.hpp` and `vm.hpp` in `yiri/`.

## Manifest schema 1

If any of the following changed, hosts that already exist would misread the manifest. The promise above therefore rules such a change out.
If it should ever be unavoidable, `schema` goes up to 2.

- Required fields: adding, removing or renaming one
- The meaning of values that `schedule`, `sort`, `dispatch`, `domain` and `kind` already have
- How the size of a generated buffer is calculated from `domain` and `stride`
- The relation between the `stride` of the queue header and `sort_buckets`. The `stride` is at least `8 + sort_buckets * 8`
- What a host has to do with and without `capacity`
- What `rounds` means: after that many bounces, a host may leave out the stage, and one that runs it in every bounce gets the same result

Optional fields that can be ignored may be added within schema 1. If your host reads the manifest itself, have it ignore fields that it does not know.
`yiri::manifest` and [`schema/yiri-manifest-v1.schema.json`](../../schema/yiri-manifest-v1.schema.json) also accept unknown fields with any value, and
are strict about the values of the fields they know.

New values of `kind`, `format` and `dispatch` may also be added within schema 1. They appear only for kernels that use a language feature added in the
same version, and never for kernels that already compiled before. A host that finds a value it does not know should stop with an error, as
`yiri::manifest` does.

## What is installed

What `cmake --install` installs is the public part of the package. The rest of the repository is internal implementation.

| Installed | Location |
|---|---|
| `yiric`, `yiri` | `bin/` |
| `yiri/manifest.hpp`, `yiri/runtime.hpp` | `include/` |
| `yiri/image_formats.inc`. A table of the names of the texture storage formats with their Vulkan and DXGI formats | `include/` |
| `yiri/runtime_vk.hpp`. If the Vulkan runtime was built | `include/` |
| `yiri/runtime_dx12.hpp`. If the D3D12 runtime was built | `include/` |
| The static libraries `yiri_manifest`, `yiri_runtime_vk`, `yiri_runtime_dx12`. On Windows, the names of the Debug libraries end in `d` | `lib/` |
| The CMake package `yiri` | `lib/cmake/yiri/` |
| The JSON schema of the manifest | `share/yiri/schema/` |
| Documents, examples and license | `share/doc/yiri/` |

The CMake target is `yiri::manifest`. If runtimes were built, there are also `yiri::runtime_vk` and `yiri::runtime_dx12`. State the version you need
in `find_package`. CMake accepts that version and every later one.

```cmake
find_package(yiri 1 CONFIG REQUIRED)
target_link_libraries(engine PRIVATE yiri::manifest)
```
