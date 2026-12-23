# Documentation index

The repository's [README](../../README.md) explains what yiri is. If you are new here, work through [Getting started](getting-started.md) first, then
pick the documents you need.

## Writing kernels

| You want to | Document |
|---|---|
| build yiri, compile a kernel and switch it to the wavefront schedule | [Getting started](getting-started.md) |
| look up the rules for syntax, types, built-in functions and schedules | [Language reference](language.md) |
| see short kernels that each use one feature | [Examples](../../examples/README.md) |
| look up the options, output files, exit codes and environment variables of `yiric` and `yiri` | [Command-line tools](cli.md) |
| use syntax highlighting and diagnostics in VS Code | [VS Code extension](../../tools/vscode-yiri/README.md) |

## Using yiri in an engine

| You want to | Document |
|---|---|
| read the manifest, create the buffers, bind them and dispatch | [Host contract](host-contract.md) |
| see a small program that links `yiri::manifest` | [`samples/host-plan`](../../samples/host-plan) |
| see a complete program that runs a kernel on Vulkan and writes a picture | [`samples/render`](../../samples/render/README.md) |
| validate manifests automatically | [`schema/yiri-manifest-v1.schema.json`](../../schema/yiri-manifest-v1.schema.json) |
| find out why the GPU hangs or the device is lost | [When the GPU hangs or the device is lost](gpu-tracking.md) |
| decide whether you can move to a new version | [Versions and compatibility](compatibility.md) |
| see what is in this version | [CHANGELOG](../../CHANGELOG.md) |

## Building tools and working on the compiler

| You want to | Document |
|---|---|
| exchange the AST with a tool that creates or edits kernels | [XML interchange format](xml-interchange.md) |
| read diagnostics in an editor or an automated build | ["Machine-readable diagnostics" in Command-line tools](cli.md#machine-readable-diagnostics) |
| see how the compiler works and where its code is | [Architecture](architecture.md) |

## Working with coding agents

The documents for agents exist only in English.

| You want to | Document |
|---|---|
| give an agent the rules for working in this repository | [AGENTS.md](../../AGENTS.md) |
| have it write yiri kernels | [writing-yiri.md](../agents/writing-yiri.md) |
| have it change the compiler | [compiler.md](../agents/compiler.md) |
| have it change the kernels in `lib/yiri-Denoiser` | [denoiser-contract.md](../agents/denoiser-contract.md), [denoiser-brief.md](../agents/denoiser-brief.md) |
