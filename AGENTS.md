# Working in this repository

This is for coding agents. Read it before you change anything here.

yiri is a language for real-time ray tracing kernels. `yiric` compiles a `.yiri` file to SPIR-V or DXIL and writes a manifest that tells an engine
what to allocate, bind and dispatch. `yiri` is the toolchain command (install, check, validate, plan). `yiric` is written in yiri and compiles itself.

| you want to | read |
|---|---|
| write or change a kernel | [docs/agents/writing-yiri.md](docs/agents/writing-yiri.md) |
| change the compiler | [docs/agents/compiler.md](docs/agents/compiler.md) |
| change anything in `lib/yiri-Denoiser/` | [docs/agents/denoiser-brief.md](docs/agents/denoiser-brief.md) **first**. It limits what you may read |
| use the output in an engine | [docs/en/host-contract.md](docs/en/host-contract.md) |

## The rules in short

1. A source, a command line, a manifest or an engine that works today must work after your change. If it would not: stop and ask. See
   [Compatibility](#compatibility).
2. The compiler must compile itself to the same bytes twice. See [The bootstrap](#the-bootstrap).
3. A golden changes only when you know why, and never to make a test pass. See [Goldens](#goldens).
4. Before you finish, run every test that needs no GPU. Say which tests did not run.
5. Sources carry no comments, except licence notices. See [Style](#style).
6. Documents for people exist in English, Korean and Japanese. Change all three together. See [Documents](#documents).
7. You do not open issues or pull requests, comment or merge on your own. A person reads the whole change first and decides. See the
   [code of conduct](CODE_OF_CONDUCT.md#coding-agents).

## Layout

| path | content |
|---|---|
| `selfhost/compiler/` | the compiler, in yiri |
| `selfhost/probes/` | small host programs that the tests run on the CPU |
| `cpp/src/` | the seed: a small C++ compiler that compiles the compiler |
| `cpp/cli/` | `yiri` |
| `cpp/manifest/` | the library that reads and plans a manifest. No GPU API, no third-party code |
| `cpp/runtime/vk/`, `cpp/runtime/dx12/` | reference runtimes |
| `cpp/include/` | headers. Installed: `yiri/manifest.hpp`, `runtime.hpp`, `runtime_vk.hpp`, `runtime_dx12.hpp`, `image_formats.inc`. The rest is internal |
| `cpp/bench/`, `cpp/viewer/`, `cpp/vm/`, `cpp/tests/` | GPU benchmark, viewers, interpreter for the compiler's own source, C++ tests |
| `bench/kernels/` | kernels of the benchmark, with hand-written HLSL in `control/` |
| `examples/`, `lib/`, `samples/` | example kernels; kernels and modules to copy; two hosts that use the installed package (`render` writes a picture, `host-plan` only reads a manifest) |
| `schema/` | JSON schema of the manifest |
| `cmake/`, `scripts/`, `tools/` | build modules and test drivers; helper scripts; checks in JavaScript, the VS Code extension |
| `tests/conformance/`, `tests/regression/` | test cases with goldens. The version in the path is only a name |
| `tests/runtime/`, `tests/denoiser-plumbing/` | kernels for GPU tests |
| `docs/en/`, `docs/ko/`, `docs/ja/` | documents for people |
| `docs/agents/` | documents for agents |

Generated, do not edit by hand: `selfhost/compiler/spv_ops.yiri` (from `scripts/gen-spv-ops.py`), all goldens, everything under `build*/`.

## Build and test

You need CMake 3.20 and a C++20 compiler. These are optional, and tests or targets disappear without them: the Vulkan SDK (Vulkan runtime,
`spirv-val`), `dxc` (DXIL), Python 3 and Node.js (checks).

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release -LE runtime --output-on-failure -j 8
```

- `--config Release` and `-C Release` are needed with Visual Studio and do no harm elsewhere. Always build Release: a Debug bootstrap is many times
  slower.
- `yiric`, `yiri`, `yiri_bench` and the stages of the bootstrap land in `build/` itself.
- Building `yiric` compiles the compiler twice, and again after every change of a file in `selfhost/compiler/`. That takes minutes.
- `cmake --build build --config Release --target yiri` builds only `yiric` and `yiri`.
- Configuring prints the names of tests that are not registered on this machine. Read these lines and repeat them in your report.
- If someone else builds in the same checkout, use a directory of your own (`build-<name>`). `/build*` is ignored by git: put what you compile while
  you test there too.
- The tests start the built programs. Do not run them while a build is going on.

| option | default | |
|---|---|---|
| `YIRI_BUILD_RUNTIME` | ON | reference runtimes and their tests |
| `YIRI_BUILD_BENCH` | ON | `yiri_bench` |
| `YIRI_BUILD_SHADER_LAB` | ON on Windows, else OFF | `yiri_shader_lab`: driver statistics of compiled shaders, two versions timed in turn. Needs `YIRI_BUILD_BENCH` and the Vulkan SDK |
| `YIRI_BUILD_VIEW` | ON | viewers and D3D12 test programs (Windows) |
| `YIRI_BUILD_JIT` | OFF | `yiri_jit`, which runs the compiler's source without building it |
| `YIRI_ASAN`, `YIRI_UBSAN` | OFF | sanitizers. CI uses both on Linux |

### Which tests for which change

Run the narrow set while you work and **all tests without a GPU at the end**.

| you changed | narrow set |
|---|---|
| any file in `selfhost/compiler/` | before you build: `yiric selfhost/compiler/main.yiri --check` with a `yiric` you have. It checks the types of the whole compiler in less than a second; `reg.cli.check_compiler_itself` runs it too |
| lexer, parser, checker, messages | `ctest … -L "diagnostics\|cli"` |
| TIR builder, passes, a back end | `ctest … -L "corpus\|spirv\|dxil"`, then a GPU |
| the wavefront slicer, `tir_wave_*.yiri` | `ctest … -L "corpus\|schedule"` and `-R wave_state_selfcheck`, then a GPU |
| host C++ output, the seed, the host runtime | building `yiric` is the first test; then `-R "bootstrap_fixed_point\|host_"` and, with `-DYIRI_BUILD_JIT=ON`, `-L jit` |
| the manifest, `cpp/manifest/`, the schema | `-R "manifest_\|host_plan_sample"`, `-L "corpus\|schedule"` |
| `hlsl_new.yiri`, or how dxc is run | `-R dxc_side_by_side` needs no dxc. Then `-L dxil` |
| `cpp/src/host_rt.cpp`, `cpp/src/pool_alloc.cpp` | `-R "host_\|pool_alloc"` |
| `cpp/runtime/` | `-R runtime_host` needs no GPU. Then `-L runtime` on a GPU |
| `cpp/cli/` | `-R "^yiri\."` |
| how `yiric` or `yiri` is linked | `-R program_imports`: they must not need a C++ runtime that has to be installed. A new program for users belongs into `yiri_static_runtime(…)` at the end of `cpp/CMakeLists.txt` |
| `examples/`, `bench/kernels/`, `lib/yiri-Denoiser/` | `-R "new_backend"`: compiles every kernel there and in `tests/` for both targets. `-L corpus` for those with goldens |
| `lib/*.yiri` | compile a kernel that imports the module. No test covers these files |
| `tools/vscode-yiri/` | `-R vscode_diag_json`, and `node tools/vscode-yiri/test/check-grammar.mjs` |
| the version | `-R version_binaries` |
| test drivers in `cmake/` | `-R check_selftest` |
| any text file | `-R zero_audit`. It fails on the names of toolchains this project does not use; `tools/zero-audit.mjs` has the list |

**What no test without a GPU can see**: a wrong value that both schedules compute, a value that differs on the device, a hang. After a change of the
builder, the passes, the slicer, a back end or a runtime, run on a GPU with ray query:

```sh
ctest --test-dir build -C Release -L runtime --output-on-failure
build/yiri_bench
```

`yiri_bench` first compares megakernels of `bench/kernels/` with hand-written HLSL, results and times, for which it needs `dxc`. Then it runs kernels
under both schedules, megakernel and wavefront, and compares those in the same way. It ends with `GATE: PASS` or `GATE: FAIL`.

- A wrong kernel can hang the GPU and reset the display driver. If a person uses the machine, ask before you run anything on the GPU.
- Run one GPU program at a time, with a time limit, and end what you started. Timings are only comparable if nothing else uses the GPU.
- The viewers `yiri_view` and `yiri_dx12_view` open a window. They are for people. `yiri_bench --view` opens none: it downloads a scene, traces it on
  the GPU and writes a picture to `build/bench/`.
- The hosted CI (Linux with GCC and Clang, Windows with MSVC; macOS with Clang only when somebody starts `.github/workflows/macos.yml` by hand) has no GPU:
  a green run says nothing about these tests. If you could not run them, say so plainly.
- For a kernel that hangs: [docs/en/gpu-tracking.md](docs/en/gpu-tracking.md).

### Adding a test

A fix or a feature comes with a test that fails without it.

| kind | files | entry in `index.json` beside it |
|---|---|---|
| a kernel and its output | `tests/regression/kernels/<name>.yiri`, goldens in `<name>/` | `{ "name": …, "code": 0 }` |
| a refused source, or a warning | `tests/regression/diagnostics/<name>.yiri` | `name`, `code` (0 for a warning), `contains`: parts of stderr. CTest reads them as regular expressions, `-L jit` as plain text: write parts that mean the same in both |
| a command line | `tests/regression/cli/` | `name`, `args`, `code`. What must hold: `contains`, `excludes` (regular expressions for stdout and stderr), `no_output`, `outputs`, `outputs_absent` (endings of file names), `manifest_contains`, `manifest_excludes`. How to run it: `env`, `cwd_src`, `out_subdir`, `out_plant_file`, `plant_output`, `plant_dir`, `timeout` (seconds). An argument that starts with `@OUT@` lies in the output directory |
| the shape of a schedule | `tests/regression/schedule/` | `name`, `source`, `code`, and `sort_buckets`, `header_stride`, `capacity`, `bounces`, `args`, `contains`, `excludes`, `manifest_contains`, `manifest_excludes`, `tir_contains`, `tir_absent` |
| the `yiri` command | a case in `cmake/YiriManagerCheck.cmake`, registered in `cpp/CMakeLists.txt` | |
| C++ | `cpp/tests/`, registered in `cpp/CMakeLists.txt` | |

Every case in an index runs twice, with `yiric` and with `yiric_stage1`. Configure again after you changed an index.

`tests/gate-count.txt` holds the number of tests. If tests disappear, configuring fails. If you added some, it prints the number to write there: do so
in the same commit. A test that is registered only if a tool or a platform is present also needs its name in `YIRI_COND_GATES` in
`cmake/YiriInventory.cmake`. If you add or remove kernels, look at the lower limits `MIN_PASS`, `MIN_WAVE`, `MIN_STRIDE`, `MIN_CBUF`, `MIN_OPT0` and
the `--min` of `wave_state_selfcheck` in `cmake/YiriConformance.cmake`.

## The bootstrap

`yiric_seed` (C++) compiles `selfhost/compiler/` to `stage1.cpp`. The program built from it compiles the same sources to `stage2.cpp`. The two files
must be equal, byte by byte; only then `yiric` is linked. The test `bootstrap_fixed_point` checks it again.

- The compiler's sources may use only what the seed understands: no `switch`, no `do`, no arrays, no `++`, no `%=`.
- Give each `let` that takes the result of a call its type.
- A change of the C++ that the compiler emits usually has to be made twice: in `selfhost/compiler/hostcpp.yiri` and in `cpp/src/host_emit.cpp`.

[docs/agents/compiler.md](docs/agents/compiler.md) says how to read a failure and how to test without a build.

## Goldens

The tests under `corpus` compare the SPIR-V text, the manifest and the XML of a kernel byte by byte with committed files. They change on purpose only:

1. Find out why the output is different. If you cannot explain it, your change does something you do not know about.
2. Rebake exactly the files concerned with the command in [docs/agents/compiler.md](docs/agents/compiler.md#14-goldens), never all of them because it
   is easier.
3. Read the difference. Is the new code equal in meaning? Does a host see a different manifest?
4. Say in the commit message which of the two it is: a **correction** (the output contradicted the reference) or a **change of the generated code**
   (same meaning).

Generated code may change between releases; the meaning of a source may not.

`tests/conformance/` is the fixed surface of the language. Kernels for new bugs go to `tests/regression/`.

## Compatibility

Everything in this list keeps working in every later version. The details are in [docs/en/compatibility.md](docs/en/compatibility.md).

| promised | that means |
|---|---|
| the language, v1 | a source that compiles keeps compiling, with the same meaning |
| `yiric` and `yiri` | flags, commands, exit codes, names of output files, the position format `file:line:col`, the fields of `--diag-json` |
| environment | `YIRI_HOME` `YIRI_YIRIC` `YIRI_LIB` `YIRI_DXC` `YIRI_D3D12_DEBUG`, `YIRI_OPT` `YIRI_FP_CONTRACT` `YIRI_WAVE_QUEUE` `YIRI_WAVE_STATE` |
| manifest schema 1 | names, values and meaning of its fields; how a host computes sizes from them |
| XML 1 | documents that could be read can still be read |
| installed headers | sources that use them still compile |
| CMake package `yiri` | the targets `yiri::manifest`, `yiri::runtime_vk`, `yiri::runtime_dx12` |

Not promised: the generated code and its speed, the names, number, slots and layout of the generated buffers, the number of dispatches in a round, the
wording of messages, the options for work on the compiler (`--dump-types`, `--emit-tir`, `--emit-tir-wave`, `--tir-verify-each`, `--*-selftest`),
`YIRI_TIR_VERIFY_*`, `YIRI_WAVE_SORT_*`, `YIRI_OPT_SKIP`, benchmark, viewers, scripts, `lib/`, headers that are not installed.

**Adding is allowed. These are breaks**, also when they look like improvements:

- an error for a source that compiled, even a source that makes no sense. Give a warning instead.
- another meaning for a source that compiled. This includes a new keyword, another result type, another order of evaluation, and a new constructor
  such as `half(…)`, because constructors win over a user's function. A new built-in function is no break: there the user's function or struct wins. A
  new built-in type has to lose to a user's struct of the same name in the same way.
- a removed or renamed flag, value, file, field, header, function or CMake target; another exit code; a new required field in the manifest.
- another slot number for a resource.

**A correction is not a break**: where the compiler contradicts [the reference](docs/en/language.md), the reference wins, and code that relied on the
difference may change. Call it a correction in the commit message and in the changelog. If the reference is silent, what the compiler does is the
promise.

**If you cannot do the task without a break: stop before you implement it.** Say what would break, who would notice, and what the alternatives are,
and let the owner decide. If a break is approved, the old form first warns on stderr for at least one release. The changelog of the version
that removes it says so at its very beginning, with what to change.

Releases are counted: v1, v2, v3. Whatever a release changes, `VERSION` goes up by one, so the number does not tell whether something breaks. A new
language feature raises the language version by one. The version numbers stand in `VERSION`, in `CMakeLists.txt` (`YIRI_LANGUAGE_VERSION`), in
`selfhost/compiler/main.yiri` (`usage` and `--version`) and in the expected output in `tests/regression/cli/index.json`.

## Style

**No comments** in `.yiri`, C++, CMake, scripts and tests, except licence and copyright notices of code taken from elsewhere and the mark
`// gate: --opt 0`, which a test reads. Say what a reader has to know through names and small functions. What cannot be said that way belongs into `docs/agents/compiler.md` (how the compiler works), into the
documents (how to use it), or into the commit message (why it changed).

**Code.**

- Follow the file you are in. No reformatting, no renaming, no clean-up beside your change.
- yiri: 4 spaces. In the compiler, typed `let`s and the name prefix of the file.
- C++: C++20, 2 spaces, `snake_case` functions, `PascalCase` types. `yiri::manifest` and the runtimes use nothing but the standard library and the GPU
  API.
- Text files are UTF-8 with LF (`.gitattributes`). On Windows, take care that your tools do not write CRLF or a BOM.
- Code or text from another project needs a compatible licence, its notice in the file, and an entry in `NOTICE.md`. Never copy from a source whose
  licence you do not know.

**Messages of the tools** are English. Name the thing in backticks, say what is wrong and what to write instead:
`` `@numthreads` takes exactly three arguments, got 1 ``. Nothing the user wrote may be ignored without a warning.

**Commits.** English. The first line says where and what: `Passes: keep the merge of a switch that also returns`. The body says why, what changed in
the output, and which tests ran. One subject per commit. Do not commit `.spv`, `.dxil`, build directories or scratch files.

## Documents

| for | files | languages |
|---|---|---|
| people | `README.md`, `CHANGELOG.md`, `CODE_OF_CONDUCT.md`, `docs/en/`, `docs/ko/`, `docs/ja/`, `examples/README.md`, `samples/render/README.md`, `lib/yiri-Denoiser/README.md`, `tools/vscode-yiri/README.md` | English, Korean, Japanese |
| agents | `AGENTS.md`, `docs/agents/`, `tests/**/README.md` | English |

- The three versions have the same headings, tables and code. In `docs/en/`, `docs/ko/`, `docs/ja/` the files have the same names; elsewhere the
  Korean and Japanese files end in `.ko.md` and `.ja.md`. Only `CODE_OF_CONDUCT.md` is in the root, with its translations in `docs/ko/code-of-conduct.md` and
  `docs/ja/code-of-conduct.md`, because GitHub would otherwise show a translation as the code of conduct.
- **Change all three in the same commit.** If you cannot write one of the languages well, say so in your report instead of leaving it behind silently.
- A change of behaviour that a user can see belongs into the reference and into the changelog, in the same commit as the code.
- Compile every code block you touch. Take numbers, messages and flags from the program, not from memory.
- Write for someone who knows graphics programming and has never seen yiri. Plain sentences. No history of the project, no plans, no praise.
- Headings are targets of links. If you rename one, search for links to it.

## Before you report that you are done

- `ctest … -LE runtime` passes, on a build of the final sources. Quote the summary line.
- Name what did not run: GPU tests, tests that were not registered, other platforms.
- `git status` shows only what you meant to change.
- Say it if a golden, the manifest, a message or a document in one of three languages changed.
- Do not claim speed for hardware that nobody measured. The numbers in this repository come from one GPU, an AMD Radeon RX 9070 XT.

Do not run `yiri install` or `yiri uninstall` on somebody's machine unless they asked for it: on Windows they change the user's `PATH` and file
associations. To try them, set `YIRI_HOME` to a directory of your own and, on Windows, `YIRI_TEST_REGISTRY_ROOT` to a registry key of your own
(`Software\yiri-test-<name>`, below `HKCU`). That key must have a subkey `Environment`, or both commands fail with `cannot read user PATH`. This is what
`cmake/YiriManagerCheck.cmake` does. Remove both afterwards. `yiri <command> --help` only prints.
