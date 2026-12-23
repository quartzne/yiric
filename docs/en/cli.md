# Command-line tools

yiri has two command-line programs.

- `yiric` is the compiler. It takes one source file and writes shaders and a manifest.
- `yiri` installs `yiric`, finds it and runs it. It also has the commands that show the contents of a manifest and the allocation plan.

If you have not run `yiri install`, read `./build/yiric` and `./build/yiri` wherever this document says `yiric` and `yiri`.

## `yiric`

```text
yiric <input.yiri> [options]
```

There is one input file. Options can come before or after it. An option that has a value takes it as the next argument, as in `--opt 0`. The form
`--opt=0` is not accepted.

```bash
yiric kernel.yiri -o out/k                          # out/k.<entry>.spv, out/k.yiri.json
yiric kernel.yiri --target dxil -o out/k            # out/k.<entry>.dxil, out/k.yiri.json
yiric kernel.yiri --schedule megakernel -o out/k    # ignore @wavefront and make one shader
yiric kernel.yiri --check --deny-warnings           # check only, write no files
yiric kernel.yiri --emit-spvasm -o out/k            # also print the SPIR-V assembly to standard output
```

### Options

These options determine the output.

| Option | Meaning |
|---|---|
| `-o`, `--output <path>` | The prefix of the output files. Without this option, they are written next to the input file and take its name. Only the output of `--target cpp` goes to the current directory. The rules are in [Output files](#output-files) |
| `-t`, `--target <name>` | `spirv` (default), `dxil`, `hlsl` or `cpp`. See [Targets](#targets) |
| `--schedule <name>` | `auto` (default) follows the `@wavefront` of each kernel. `megakernel` ignores it and compiles each kernel to one entry point |
| `--spirv-entry-main` | Uses the name `main` for every entry point inside the SPIR-V modules. The file names and the manifest stay the same. Use it for engines that require the entry point to be named `main`, such as Godot. It has no effect on other targets |

These options are for checks and diagnostics.

| Option | Meaning |
|---|---|
| `--check` | Finds the same errors and warnings as compiling does, and then stops. It writes no files. It [does not see everything](#what---check-does-not-see) |
| `--deny-warnings` | Fails with exit code 1 if there is any warning. [Warnings](#warnings) lists the kinds of warnings |
| `--diag-json` | Prints one additional line for each diagnostic: a JSON object with the same content. The format is described in [Machine-readable diagnostics](#machine-readable-diagnostics) |

These options are for looking at intermediate results or exchanging them with other tools. The shaders and the manifest are still written.

| Option | Meaning |
|---|---|
| `--emit-spvasm` | With `--target spirv`, prints the SPIR-V assembly of each entry point to standard output. The entry points are sorted by name, and each starts with a line `; entry <name>` |
| `--emit-hlsl` | With `--target hlsl` or `dxil`, prints the generated HLSL to standard output |
| `--emit-xml <path>` | Writes the AST as XML, with the imports merged in. The format is described in [XML interchange format](xml-interchange.md) |
| `--from-xml` | Reads the input file as XML instead of source |

These options change the generated code. Normally you keep the defaults. Change them when you look for the cause of a problem or compare results.

| Option | Meaning |
|---|---|
| `--opt 0\|1` | Compiler optimizations. The default is 1. With 0, the generated code is not optimized |
| `--fp-contract on\|off` | Whether a multiplication and an addition may be fused into one FMA. The default is `on`. With `off`, the floating-point additions, subtractions and multiplications are marked `NoContraction` in SPIR-V and declared `precise` in HLSL. Use it when you compare the results of [the two schedules](host-contract.md#schedules-and-results) |
| `--wave-queue wave\|parity` | The queue and the sort of `sort: "material"` kernels. `wave` (default) combines the atomic operations of each wave (subgroup in Vulkan) and puts only the values that shading reads into the queue. `parity` does one atomic operation per hit and puts in all values of the hit. With `parity`, the compiler adds no wave operations to the shaders |
| `--wave-state live\|parity` | The ray state that is stored between wavefront stages. `live` (default) stores only the values that are used across stages, divides them among several buffers, and lets each stage read and write only the fields that it needs. `parity` keeps the whole state in one buffer and does not reduce it in this way |

If you change `--wave-queue` or `--wave-state`, the generated buffers in the manifest can change, their number as well as their `stride`, and so can
the field `rounds`. Always use shaders and a manifest that come from the same compilation.

These options are for work on the compiler itself. With `--dump-types`, `--emit-tir` or `--emit-tir-wave`, no shaders and no manifest are written.

| Option | Meaning |
|---|---|
| `--dump-types` | Prints one line `id start end type` for each expression. Start and end are byte offsets in the source file |
| `--emit-tir` | Prints the compiler's intermediate representation (TIR). `@wavefront` is ignored. The default of `--opt` becomes 0. The option cannot be combined with `--wave-queue` or `--wave-state` |
| `--emit-tir-wave` | Prints the same, but after the `@wavefront` kernels have been split into stages. The default of `--opt` becomes 0 |
| `--tir-verify-each` | Verifies the TIR after every optimization pass. If something is wrong, it names the pass and stops |
| `--spv-selftest <file>`, `--tir-selftest`, `--tir-spv-selftest <dir>`, `--tir-hlsl-selftest <dir>` | Self-tests of the compiler. They run without an input file |

In addition, `-h` and `--help` print the help and exit, and `-V` and `--version` print the version in the form `yiric v1 (language v1)` and exit.

It is an error to give `--target` or `--schedule` twice. For the other options, the last value wins.

### Targets

| Target | Output | External tool |
|---|---|---|
| `spirv` | One SPIR-V 1.6 module per entry point, for Vulkan 1.3 or later | None. `yiric` writes it itself |
| `dxil` | One DXIL file per entry point, with shader model 6.5 | `dxc` |
| `hlsl` | One HLSL file with all entry points. Compile it with `dxc -T cs_6_5 -HV 2021 -E <entry>`. If a kernel uses `half`, add `-enable-16bit-types` | None |
| `cpp` | One C++ source file. Only for [host files](#host-profile) | None |

`--target dxil` looks for `dxc` in the environment variable `YIRI_DXC`, in `PATH` and in `Bin` (or `bin`) below `VULKAN_SDK`, in that order.
`yiri doctor` shows which one is found and whether it can compile. The Vulkan SDK for Windows includes `dxc`.

`yiric` runs `dxc` for several entry points at the same time. It prints the messages of `dxc` in the order of the entry points, as if it had run them
one after the other. If `dxc` fails for one entry point, no `.dxil` file of these entry points is left, not even one from an earlier run. If you stop
`yiric` while `dxc` runs, the manifest is missing, and temporary `.hlsl` files can remain next to the output. You can delete them.

`--target hlsl` and `--target dxil` refuse kernels that cannot be used on D3D12. The message gives the position and the name. Declarations that the
kernel does not use and functions that it does not call do not matter. The following is refused:

- Resources that HLSL would lay out differently from the manifest, for example `buffer<float3>`. All the rules are in [Host
  contract](host-contract.md#element-layout-and-stride).
- `@numthreads` with more than 1024 threads, or with z above 64.
- `sort_buckets` above 255.
- A `buffer<T>` in which one element is larger than 2048 bytes.
- `.sample` on an integer texture.
- A kernel that never ends. This is a kernel in which every path leads to a loop whose condition is always true and that contains no `break` and no
  `return`.
- A kernel whose blocks are nested more than 256 levels deep in HLSL. The blocks of the functions that it calls count too, and so does every
  `else if`.

If the name of a resource, a struct, a field or a function is an HLSL reserved word (such as `sample` or `pass`), `yiric` changes the name only inside
the HLSL, and warns. Names that clash with an HLSL type or built-in function are changed without a warning. The names in the manifest stay the same.

The name of a kernel is also the name of its HLSL entry point, so `--target hlsl` cannot change it. It therefore ends with an error if the name of a
kernel is a reserved word, or if a kernel uses the HLSL built-in function of the same name (for example, a kernel `normalize` that calls
`normalize(v)`). `--target dxil` does compile such kernels. It changes the name only inside the HLSL that it passes to `dxc`. Here too, the file names
and the names in the manifest stay the same.

### Output files

| Target | Files |
|---|---|
| `spirv` | `<prefix>.<entry>.spv`, `<prefix>.yiri.json` |
| `dxil` | `<prefix>.<entry>.dxil`, `<prefix>.yiri.json` |
| `hlsl` | `<prefix>.hlsl`, `<prefix>.yiri.json` |
| `cpp` | The value of `-o` with `.cpp` appended. If it already ends in `.cpp`, it is used as it is. Without `-o`, the file is `<input name>.cpp` in the current directory |

`<entry>` is `stages[].entry` in the manifest, and the schedule determines it. If a source file has several kernels, there are entry points for each
kernel, and one manifest lists them all.

| Schedule | Entry points |
|---|---|
| megakernel | `<kernel>` |
| `sort: "none"` | `<kernel>_init`, `<kernel>_bounce`, `<kernel>_resolve` |
| `sort: "material"` | Nine: `<kernel>` followed by `_init`, `_queue_reset`, `_generate`, `_prepare_dispatch`, `_sort_count`, `_sort_offsets`, `_sort_scatter`, `_shade` and `_resolve` |

`<prefix>` is the value of `-o`, cut off at the last `.` in the file name. `-o` takes the first part of a file name, not a directory.

| Value of `-o` | Prefix | Manifest |
|---|---|---|
| `out/k` | `out/k` | `out/k.yiri.json` |
| `out/k.spv` | `out/k` | `out/k.yiri.json` |
| `out/v1.2` | `out/v1` | `out/v1.yiri.json`. There is a warning, because the part that was cut off is not `spv`, `dxil`, `hlsl`, `json`, `yiri` or `xml` |
| `out/` | `out/` | `out/.yiri.json`. If you give only a directory, you get files whose names start with a dot, and a warning |

- If the output directory does not exist, it is created, including any missing parent directories. If this fails, `yiric` prints
  `yiric: cannot create directory …` and exits with 1.
- If a file cannot be written, `yiric` prints `yiric: cannot write <path>` and exits with 1. A file that is incomplete because the disk is full is
  deleted.
- The files are written in this order: shaders, manifest, XML. If one of them cannot be written, or if `dxc` refuses a shader, `yiric` deletes the
  shaders and the manifest that this run has written, and exits with 1. So if there is a manifest, the shaders that it lists are there too.
- When everything has been written, `yiric` prints `yiric: wrote <path>` for every shader, HLSL, XML and C++ file. It does not print this for the
  manifest.
- An output never replaces a source. If an output has the name of the source or of an imported file, or if `--emit-xml` names another output of the
  same run, `yiric` exits with 2. `--from-xml k.xml --emit-xml k.xml` is allowed and rewrites the file.
- If the text for standard output, such as that of `--emit-spvasm`, cannot be written completely, `yiric` exits with 1. The shaders and the manifest
  have already been written at that point.
- If compiling fails, the old manifest with the same prefix is deleted. A run that exits with 2 because of the command line deletes nothing, and
  neither does a run whose input file does not exist.
- Old shader files are not deleted. If you compile again with the same prefix and a different schedule, the files for the entry points of the previous
  schedule remain. A host reads only the entry points that are listed in the manifest.

Only the output of `--emit-spvasm`, `--emit-hlsl`, `--dump-types`, `--emit-tir`, `--emit-tir-wave`, the self-tests, the help and the version goes to
standard output. Diagnostics and the `wrote` lines go to standard error.

### Import search path

For `import name;`, `yiric` looks for `name.yiri` first in the directory of the importing file and then in the directories listed in `YIRI_LIB`, in
order.

```bash
YIRI_LIB=/path/to/lib yiric kernel.yiri -o out/k
```

In PowerShell, set the environment variable first. It stays set until you close the window.

```powershell
$env:YIRI_LIB = "C:\path\to\lib"
yiric kernel.yiri -o out/k
```

Separate several directories with `;` or `:`. A `:` after a single letter is read as a drive (`C:/lib`), so use `;` after a relative directory whose
name is one letter long. If the module is not found, the message lists the directories that were searched, in order.

```text
kernel.yiri:1:8: error: cannot find module `tone`: no tone.yiri in the directories searched
  searched . (the importing file's directory)
  searched /path/to/lib (YIRI_LIB)
  YIRI_LIB adds directories to search after the importing file's own, separated by `;` or `:`
yiric: 1 error(s), 0 warning(s)
```

### Diagnostics

A diagnostic is one line in the form `<file>:<line>:<col>: error: <message>` or `<file>:<line>:<col>: warning: <message>`, and it goes to standard
error. If the run ends because of errors in the source, the last line gives the counts.

```text
kernel.yiri:18:5: error: undefined name `visibilty`
yiric: 1 error(s), 0 warning(s)
```

- Lines and columns are counted from 1. Columns count UTF-8 bytes, so one Korean character takes three columns.
- A problem in an imported file is reported with the path of that file and the position in it. With `--from-xml`, line and column refer to the XML
  file.
- A problem that does not belong to a particular place is reported without a position. Examples are `yiric: cannot read kernel.yiri` and
  `yiric: no @kernel entry point to compile in lib.yiri`.
- Errors in the step that generates code, after names and types have been checked (code-generation errors), have the same form and also give a
  position. Comparing two vectors with `==` is such an error.
- `yiric` takes at most 49,999 operators in a row in one expression. A chain of module constants can have any length, but a constant that calls your
  functions, or in which `&&` or `||` skips its right side, can lead through at most 399 other constants. The [Language reference](language.md#limits)
  lists all limits.
- If `dxc` rejects a shader with `--target dxil`, its messages appear unchanged. Examples are a loop that never ends, but only for some inputs, and a
  statement that stores the result of dividing an integer by 0. `yiric` adds a warning with the position in the source for each place that may be the
  cause. The position in the messages of `dxc` refers to the HLSL file `<prefix>.<entry>.hlsl`, which `yiric` writes temporarily and then deletes. Add
  `--emit-hlsl` to see that HLSL.
- An error that contains the words `internal compiler error` is a bug in the compiler, not in the source. Open an issue and attach the source.

### Warnings

Warnings do not change the exit code. With `--deny-warnings`, `yiric` exits with 1 if there is any warning, and writes no shaders and no manifest.
This applies to compiling as well as to `--check`, `--dump-types`, `--emit-tir` and `--emit-tir-wave`. Warnings come in two forms, and both count.

| Form | What it reports |
|---|---|
| `<file>:<line>:<col>: warning: …` | Problems in the source: an unclosed comment or an unknown escape, names, types and the rules for kernels, a number of bounces that cannot be counted, numbers in XML that are too large, infinite or not a number, places that may be the reason why `dxc` refuses a shader |
| `yiric: warning: …` | Notes about the command line and about names: the part cut off from the value of `-o`, an `-o` that names only a directory, an `--emit-xml` that has no effect, `--emit-spvasm`, `--emit-hlsl` or `--spirv-entry-main` for a host file, names that are HLSL reserved words |

Do not ignore the warning that the bounces of a wavefront kernel cannot be counted (``the number of rounds of `…`'s bounce loop cannot be counted``).
It means that `bounces` in the manifest can differ from the number of iterations of the loop in the kernel, and that the result can therefore differ
from that of the megakernel. In automated builds, guard against it with `--deny-warnings`.

### What `--check` does not see

For a file with a kernel, `--check` finds the same errors and warnings in the source as compiling with `--target spirv`. If it exits with 0, the file
compiles to SPIR-V with the same options. The following shows up only when you compile:

- Errors from `dxc`. If you add `--target hlsl` or `--target dxil`, `--check` also finds the errors and warnings that occur only with that target, but
  it does not run `dxc`.
- A kernel so large that its SPIR-V needs more than 4194303 ids.
- A missing `@kernel`. This is why you can also use `--check` on library files, which are meant to be imported. In a library, it checks only names and
  types. Code-generation errors in the library appear when you check a kernel that imports it.

Some libraries use the name of a resource that the importing file declares. If you check such a library on its own, you get an `undefined name` error.
Check it through a kernel that imports it.

### Exit codes

| Code | Meaning |
|---:|---|
| 0 | Success. Also 0 if there are only warnings |
| 1 | A problem in the source or the environment: syntax, imports, types, code-generation errors, warnings with `--deny-warnings`, a file without `@kernel`, a refusal by `--target dxil` or `hlsl`, a missing or failing `dxc`, files that cannot be read or written |
| 2 | A problem with the command line: an unknown option or value, a missing or empty value (`-o ""`), no input file, an output that would replace a source or another output, `--emit-spvasm` or `--emit-hlsl` with a target they do not fit, `--target cpp` for a kernel, another target for a host file |

### Host profile

Besides kernels for the GPU, you can write programs in yiri that run on the CPU. This is called the host profile, and `yiric` itself is written this
way. You do not need it to write kernels.

The contents of a file decide which of the two it is. With a `module` line, it is a host file. Without one, it is a kernel file if it has at least one
`@kernel`. If it has no `@kernel` either, it is a host file if it has an `enum` or an `@host`. A file with none of the four is treated as a library
that kernels import. If a file has both a `module` line and a `@kernel`, compiling it to a shader and `--check` both exit with 2. With `--target cpp`
it is a host file, and a warning says that `@kernel` does nothing in it.

```bash
yiric tool.yiri --check
yiric tool.yiri --target cpp -o out/tool      # out/tool.cpp
```

`--target cpp` only checks whether named arguments, as in `add(a: 1, b: 2)`, are correct. It checks no other names and no types, so run `--check`
first. The C++ file it writes is C++20. It includes `cpp/include/yiri_host_rt.hpp` from the repository, and you compile it together with
`cpp/src/host_rt.cpp`. The file is UTF-8, so pass `/utf-8` to MSVC.

## Machine-readable diagnostics

With `--diag-json`, each diagnostic that has a position gets a second line on standard error, directly after its text line: a JSON object with the
same content. The text lines and the exit code stay the same. The option works both with `--check` and when compiling normally.

Suppose that `apply.yiri` imports `shade.yiri`, and that `shade.yiri` uses the undeclared name `exposure`.

```text
$ yiric apply.yiri --check --diag-json
shade.yiri:2:16: error: undefined name `exposure`
{"file":"shade.yiri","line":2,"col":16,"severity":"error","message":"undefined name `exposure`","import_chain":["apply.yiri","shade.yiri"]}
yiric: 1 error(s), 0 warning(s)
```

Text lines do not start with `{`. A program that reads the output only has to parse the lines that start with `{` as JSON.

| Field | Meaning |
|---|---|
| `file` | The path that is printed in the text line |
| `line`, `col` | The start position. Counted from 1, `col` in UTF-8 bytes |
| `end_line`, `end_col` | The end position, which is itself not included. Present only in diagnostics whose end is known: most syntax errors, errors and warnings from the step that reads the characters or the XML, and imports that were not found. Diagnostics from the check of names and types and from later steps do not have it. If it is missing, mark the token at the start position |
| `severity` | `"error"` or `"warning"` |
| `message` | The text of the diagnostic |
| `import_chain` | Present only in diagnostics from an imported file. The paths along the chain of imports from the input file to that file, including both ends |
| `notes` | Present only if there are additional lines. In the text, they are indented by two spaces. The directories that were searched for an import appear here, and so does the place where a constant with a mistake is used |

- The strings are valid UTF-8. Bytes that are not UTF-8 are replaced by U+FFFD.
- Fields may be added. Ignore fields that you do not know.
- Messages without a position, messages from `dxc` and the line with the counts at the end appear only as text. If the exit code is not 0 and there is
  no object with `"error"`, show the text lines.

The [VS Code extension](../../tools/vscode-yiri/README.md) reads this output.

## `yiri`

### Install

```bash
./build/yiri install
```

This copies `yiri` and `yiric` to `bin` below the install root. Existing files are overwritten, so you also use this command to switch to a new
version. The two programs contain the C++ runtime, so on Windows they do not need the Visual C++ Redistributable. The environment variable `YIRI_HOME`
determines the install root. Without it, the install root is:

| OS | Install root |
|---|---|
| Windows | `%LOCALAPPDATA%\yiri` |
| Others | `~/.yiri` |

If `YIRI_HOME` is `%USERPROFILE%`, `%LOCALAPPDATA%` or `$HOME` itself, `yiri` refuses to install. Use a directory below it. If the install root
already contains a directory named `env`, or a file `env` that `yiri install` did not write, `yiri install` copies nothing and exits with 1.

**The packages.** On Windows, the installer from the [releases page](https://github.com/quartzne/yiric/releases) runs `yiri install` for you and shows its message if it fails. With
`/VERYSILENT /SUPPRESSMSGBOXES`, the installer opens no window, and its exit code is 0 only if the installation succeeded. It also puts yiri in the list
of installed apps in the Windows settings and keeps a copy of `yiri.exe` for that entry in `%LOCALAPPDATA%\Programs\yiri`. On Linux, you run
`./yiri install` in the folder of the unpacked archive.

**Windows.** `yiri install` puts `bin` at the front of the user `PATH`. Terminals that you open after that find `yiri`. It also gives `.yiri` files
the yiri icon in Explorer. For this, it writes only the path of the picture to the current user's registry
(`HKCU\Software\Classes\.yiri\DefaultIcon`), so it needs no administrator rights, and the program that opens the files does not change. If another
program has already registered `.yiri`, it changes nothing and tells you so.

**Linux and macOS.** `yiri install` does not change `PATH`. It writes a file `env` to the install root and prints the line that belongs in your
shell's startup file. You add that line yourself. You have to do this only once.

```bash
echo '. "$HOME/.yiri/env"' >> ~/.bashrc    # ~/.zshrc for zsh
```

If you installed with a different `YIRI_HOME`, use the `env` file below that directory. The line that `yiri install` prints contains this path.

| Option | Meaning |
|---|---|
| `--no-path` | Only copies the two programs. `PATH` and the file icon stay as they are |
| `--no-icon` | Does not set the file icon |

`yiri install` does not install `dxc`. If it cannot find `dxc`, it says so at the end.

### Uninstall

```bash
yiri uninstall
```

This deletes the installed files. Anything else in the install root stays as it is. On Windows it also removes the entry in the user `PATH` and the
registration of the file icon. With `--keep-path`, `PATH` stays as it is. On Linux and macOS, you delete the line from your shell's startup file
yourself.

If you used the installer for Windows, remove yiri in the list of installed apps in the Windows settings. That entry runs `yiri uninstall` and then
removes itself. If you run only `yiri uninstall`, the entry stays until you remove it there. In both cases `YIRI_HOME` has to be the same as when you
installed.

Windows cannot delete the file of a program that is running. If you uninstall with the installed `yiri`, it therefore moves its own `yiri.exe` to the
temporary directory and tells you where it is. You can delete the moved file later. If moving is not possible either (this happens when the temporary
directory is on another drive), it prints the path of the file that is left and exits with 1.

### Which `yiric` is used

`yiri` looks for `yiric` in this order and runs the first one it finds:

1. The installed one (`<install root>/bin`)
2. The one that the environment variable `YIRI_YIRIC` points to
3. The one in the same directory as the `yiri` that is running
4. The one in the directory above that

A newly built `./build/yiri` therefore also uses the installed `yiric` if there is one. To use the new compiler, call `./build/yiric` directly or run
`./build/yiri install` again. `yiri which` tells you which one is used now. `yiri install` starts its search at number 2.

### Commands

| Command | What it does |
|---|---|
| `yiri install [--no-path] [--no-icon]` | [Install](#install) |
| `yiri uninstall [--keep-path]` | [Uninstall](#uninstall) |
| `yiri init [dir]` | Writes a small kernel, `kernel.yiri`, to `dir` or, without `dir`, to the current directory. If the file already exists, it exits with 1 |
| `yiri check <file.yiri…> [options]` | Runs `yiric <file> --check` for each file. Arguments that do not end in `.yiri` are passed on to `yiric` as options. The exit code is that of the last file that failed. Directories are not accepted. For a directory, use `yiri compile <dir> --check` |
| `yiri compile <dir> [-o <outdir>] [options]` | [Compiles a directory](#yiri-compile-dir) |
| `yiri list <file>` | Prints the names of the kernels, their schedules and their stages |
| `yiri plan <file> [options]` | [Prints the allocation plan](#yiri-plan) |
| `yiri validate <file…>` | Checks whether manifests conform to schema 1. If they do, it prints nothing and exits with 0. If not, it prints the reason and exits with 1 |
| `yiri doctor` | Prints the versions, the install location, `PATH`, and the `yiric`, `dxc` and `spirv-val` that would be used. Then it reports, in one line each, whether compiling to SPIR-V, compiling to DXIL and running on the GPU will work. The exit code is always 0 |
| `yiri which` | Prints the path of the `yiric` that would run. If there is none, it exits with 1 |
| `yiri home`, `yiri env` | `yiri home` prints the install root, and `yiri env` the path of the `bin` below it |
| `yiri version`, `-V`, `--version` | Prints the version of `yiri` and the path of the `yiric` that would be used |
| `yiri help`, `-h`, `--help` | The help. Running `yiri` without arguments gives the same |
| `yiri help <command>`, `yiri <command> --help` | How to use that command. This only prints and does not run the command |
| `yiri <file.yiri> [options]`, `yiri compile <file.yiri> [options]` | Passes the arguments to `yiric` unchanged |

If the first argument is none of these commands, all arguments go to `yiric`. There is one exception: a word that does not start with `-`, is not an
existing file and does not contain `.`, `/`, `\` or `:` is treated as a mistyped command. In that case, `yiri` prints ``yiri: unknown command `…` ``
and exits with 2.

`install`, `uninstall`, `doctor`, `which`, `home`, `env` and `version` ignore arguments that they do not know, and print `yiri: warning: ignoring …`
for each one.

`yiri doctor` actually compiles a small kernel in the temporary directory. If that does not work, the same line gives the reason and what to install.
It does not use the GPU. It looks only at the version of the installed Vulkan driver, so it cannot tell whether the device supports ray queries.

The `<file>` of `list`, `plan` and `validate` is a manifest or a source file. If the name does not end in `.json`, it is treated as a source file:
`yiri` compiles it in the temporary directory to get the manifest, and then deletes the result. The diagnostics of `yiric` still appear on standard
error. The compilation follows the `@wavefront` in the source. To see the kernel as a megakernel, give the manifest that `yiric --schedule megakernel`
writes.

### `yiri plan`

This command prints what an engine has to prepare to run the kernel, and in what order it has to dispatch. The output is the result of
`yiri::plan_kernel`.

```text
$ yiri plan out/path.yiri.json --rays 1048576
kernel path_trace schedule wavefront
required scene origins material_ids albedo radiance
generated yiri_path_trace_state slot 5 bytes 37748736
generated yiri_path_trace_state1 slot 6 bytes 12582912
generated yiri_path_trace_alive slot 7 bytes 4194304
sequence path_trace_init path_trace_bounce path_trace_bounce path_trace_bounce path_trace_bounce path_trace_resolve
```

`required` lists the names of the resources that the engine fills in. `generated` is a buffer that the host has to create, with its size. There can be
several with ray state, as here. `sequence` is the dispatch order. Indirect dispatches are marked `(indirect)`. Stages that have no work in a bounce
are left out, as the field [`rounds`](host-contract.md#stages) of the manifest says.

| Option | Meaning |
|---|---|
| `--rays N` | The ray count. The default is 1024 |
| `--width W`, `--height H` | The image size. A kernel whose `dispatch` is `extent` needs both |
| `--bounces N` | The number of bounces to run. Without this option, `bounces` from the manifest is used. A plan holds at most 1,048,576 dispatches |

If the manifest has several kernels, only the first one is planned. If a value is not a number or is out of range, `yiri` exits with 2. If no plan is
possible, for example because the ray count is greater than `capacity`, because one dispatch has more than 2^32-1 groups or because there are too many
dispatches, it exits with 1.

### `yiri compile <dir>`

This command compiles the `*.yiri` files that are directly in the directory, one after the other, sorted by name. It does not look into
subdirectories.

- Here, `-o` is an output directory and not a prefix. The outputs of each file get the prefix `<outdir>/<file name without .yiri>`, so `tone.v1.yiri`
  is written to `<outdir>/tone.v1.*`. Without `-o`, the output is written next to the sources. Only the `.cpp` of a host file goes to the current
  directory.
- Other options are passed to `yiric` for every file. For a host file, `--target cpp` is passed instead of the target you gave. `--emit-xml` names one
  file, so you can use it only if there is just one source to write as XML.
- A library that another file in the same directory imports is skipped, and `yiri` prints `yiri: skipping <file>: a library imported by <file>`. The
  library is included when the importing file is compiled. The same is true with `--check`, so the answer is the same as when compiling, and errors in
  the library appear when the importing file is checked. If you give an option that works with a library alone, such as `--dump-types`, `--emit-tir`
  or `--emit-xml`, libraries are not skipped.
- A library that no file in the directory imports is processed on its own. `--check` accepts it, but compiling it fails, because it has no `@kernel`.
- If a file fails, the remaining files are still compiled, and the exit code is that of the last file that failed. The last line names the files that
  failed: `yiri: 1 of 3 files failed: …`. `yiri check` with several files does the same. If there are no `.yiri` files, the command exits with 2.

### Exit codes

Exit code 0 means success, 1 means failure, and 2 means a problem with the command line. `check`, `compile` and the form that passes a source directly
return the exit code of `yiric` unchanged.

## Environment variables

| Variable | Read by | Meaning |
|---|---|---|
| `YIRI_HOME` | `yiri`, VS Code extension | The install root |
| `YIRI_YIRIC` | `yiri`, `yiri_bench` | The path of the `yiric` to use. If there is an installed `yiric`, `yiri` uses that one first |
| `YIRI_LIB` | `yiric`, VS Code extension | The directories to search for imports. See [Import search path](#import-search-path) |
| `YIRI_DXC` | `yiric`, `yiri`, `yiri_bench` | The path of `dxc` |
| `YIRI_D3D12_DEBUG` | D3D12 reference runtime | With `1`, the runtime turns on the debug layer and GPU-based validation when it creates a device. This needs the optional Windows feature "Graphics Tools". The D3D12 programs in the repository fail if there is any warning or error message |
| `YIRI_GPU_TRACE`, `YIRI_GPU_TIMEOUT_MS` | Vulkan reference runtime | For finding the stage in which the GPU hung. See [When the GPU hangs or the device is lost](gpu-tracking.md) |

The following variables do the same as the corresponding options of `yiric`. Use them to pass an option through a program that runs `yiric` for you,
such as the benchmark.

| Variable | Values | Same option |
|---|---|---|
| `YIRI_OPT` | `0`, `1` | `--opt` |
| `YIRI_FP_CONTRACT` | `on`, `off` | `--fp-contract` |
| `YIRI_WAVE_QUEUE` | `wave`, `parity` | `--wave-queue` |
| `YIRI_WAVE_STATE` | `live`, `parity` | `--wave-state` |

If you give the option as well, the option wins. If a variable is used, `yiric` prints a line such as `yiric: opt 0 (YIRI_OPT)`. If its value is
invalid, `yiric` prints `yiric: ignoring …` and ignores it. The variables are read when you compile. `--check` also reads them, so that it gives the
same answer as compiling, but it does not print that line. `--emit-tir-wave` reads only the last two, and `--emit-tir` reads none.

The remaining variables are for developing the compiler. Their meaning can change, and they can disappear.

| Variable | Values | Meaning |
|---|---|---|
| `YIRI_TIR_VERIFY_EACH` | `1` | The same as `--tir-verify-each` |
| `YIRI_TIR_VERIFY_DUMP` | `1` | Also prints the TIR when that verification fails |
| `YIRI_OPT_SKIP` | `flatten`, `ray-flags`, `flatten,ray-flags` | Switches off the named [optimization passes](architecture.md#optimization), so that you can measure what they bring |
| `YIRI_WAVE_SORT_ROUNDS` | `0` to `64` | With `0`, the sort of `--wave-queue wave` uses one atomic operation per item. Any other value groups the threads of a wave that have the same key, which is the default |
| `YIRI_WAVE_SORT_RUNS` | `0` to `64` | Into how many runs of neighbouring items the sort divides the queue. `0` and `1` do not divide it. Without the variable, a kernel with a ray state of 240 bytes or more uses up to 64, all others do not divide. A run has at least 4,096 × `sort_buckets` items, so a small frame is sorted in one piece |

## Non-ASCII paths on Windows

Programs built with MSVC, or with Clang for the MSVC ABI, read arguments, environment variables and the path of the temporary directory as UTF-8. You
can use paths with Korean or other non-ASCII characters regardless of the system code page, and this also holds when `yiric` calls `dxc`. This needs
Windows 10 version 1903 or later. Programs built with MinGW follow the system code page.

The paths in diagnostics are UTF-8 too. If Korean characters look garbled in a console with code page 949, change the code page with `chcp 65001`.

The same programs can also use paths longer than 260 characters. The Windows setting for long paths (`LongPathsEnabled`) has to be on. `dxc` cannot
open long paths, so give `-o` a short path when you use `--target dxil`.

Non-ASCII paths and long paths are enabled by settings inside the executable. An engine that links a reference runtime follows the settings of its own
executable. To pass such paths to the runtime, embed `cmake/yiri-utf8.manifest` in the engine's executable.
