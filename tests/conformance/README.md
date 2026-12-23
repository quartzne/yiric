# Conformance tests

These files pin down the language and the output of `yiric` for the example and benchmark kernels. The set is fixed: it changes when the language or
the generated code changes on purpose, not when a bug is found. Kernels for bugs go to `tests/regression/`.

| path | content |
|---|---|
| `index.json` | the valid kernels: `source` (in `examples/` or `bench/kernels/`), `group`, `stem`, `code` |
| `kernels/<group>/<stem>/` | the goldens of one kernel |
| `diagnostics/index.json`, `diagnostics/*.yiri` | sources that must be refused or warned about: `name`, the exit `code`, and `contains`, regular expressions that stderr has to match |

## The goldens

| file | content |
|---|---|
| `<stem>.spvasm` | what `yiric <source> -o <prefix> --emit-spvasm` prints: the SPIR-V assembly of all entries, sorted by name, each after a line `; entry <name>` |
| `<stem>.yiri.json` | the manifest |
| `<stem>.xml` | the syntax tree, from `--emit-xml` |

All three come from a compile without options and without the environment variables that change the output. `cmake/YiriConformanceCheck.cmake` does
the following for each kernel:

1. compile it and compare the three files byte by byte;
2. check that every `; entry` has its `.spv`;
3. compile the XML with `--from-xml` and compare the three files again.

It runs once with `yiric` (`corpus.<group>.<stem>`) and once with the first stage of the bootstrap (`corpus.stage1.<group>.<stem>`). The diagnostics
run as `diag.<name>` and `diag.stage1.<name>`.

```sh
ctest --test-dir build -C Release -L conformance --output-on-failure
```

The goldens say nothing about the validity of the SPIR-V. The test `new_backend_val` gives the output for the same kernels to `spirv-val`, and
`new_backend_dxil` compiles them to DXIL.

## Changing a golden

Do not regenerate these files to make a test pass. Find out first why the output is different, and whether it is still right.

If the change is intended, rebake the kernels concerned with `-D UPDATE=1` and read the difference. The command and what to look for are in
[docs/agents/compiler.md](../../docs/agents/compiler.md#14-goldens). The commit message says whether the change corrects an output that
contradicted the reference, or only changes the generated code.

## Adding a kernel or a message

1. Kernel: write it to `examples/`, add an entry to `index.json`, create `kernels/<group>/<stem>/`, bake its goldens.
2. Message: write `diagnostics/<name>.yiri` and add an entry to `diagnostics/index.json`.
3. Configure again, and raise `tests/gate-count.txt` to the number that CMake prints.
