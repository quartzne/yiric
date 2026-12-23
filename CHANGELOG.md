# CHANGELOG

## v1

This is the first public release, with language v1, manifest schema 1 and XML interchange format 1.
[Versions and compatibility](docs/en/compatibility.md) says what is promised for every later version.

The release has an installer for Windows and an archive for Linux with the command line, and a library package for engines for each of the two systems.
The library package for Windows contains Release and Debug libraries for Visual Studio 2022.

### Language

- The scalars `bool`, `int`, `uint`, `float` and `half`, vectors of `float`, `int` and `uint` with 2 to 4 components, the matrices `float3x3` and
  `float4x4`, `struct`, fixed-size arrays `T[N]`, and constant tables declared as module-level `const`.
- The resources `accel`, `buffer<T>`, `constant<T>`, `push<T>`, `sampler`, `texture2d<T>`, `rwtexture2d<T>`, `texture3d<T>` and `rwtexture3d<T>`. A
  texture can specify its storage format. Slots follow the order of declaration.
- `if`, `for`, `while`, `do`/`while`, `switch` without fallthrough, compound assignment, the ternary operator, functions with `inout` parameters, and
  arguments that can be named.
- Ray queries in compute shaders, built-in math functions, `.sample` and `.load` on textures, `atomic_min` and `atomic_add`, `wave_lane` and
  `wave_active_sum`.
- The schedule annotations `@wavefront` (`queue`, `sort`, `sort_buckets`, `capacity`) and `@sort_key`. `@uniform` checks whether a value differs
  between threads.
- With `import`, several kernels can share functions, structs and constants.
- The rules are in the [Language reference](docs/en/language.md).

### The compiler `yiric`

- Writes SPIR-V 1.6 without external tools. For DXIL it generates HLSL and compiles it with `dxc`, several entry points at the same time. You can also
  get only the HLSL.
- Splits `@wavefront` kernels into three stages (`sort: "none"`) or nine (`sort: "material"`). With `--schedule megakernel` it compiles the same
  source to a single shader.
- Optimizes the kernels. It adds ray flags where the traversal loop and the values that are read allow it, and turns small loops that read
  neighbouring elements into one block without branches.
- In wavefront kernels, it stores only what later stages need and divides it among several buffers, so that a stage touches little memory. In most
  kernels that sort, a bounce takes four dispatches.
- In both SPIR-V and DXIL, the memory layout of buffer elements matches the `stride` in the manifest. `--target hlsl` and `--target dxil` refuse
  resources for which this is not possible, and other kernels that D3D12 does not accept, with the position in the source.
- Reports errors in the source as `file:line:col`, including those in imported files. With `--diag-json`, it also reports them as JSON.
- With `--check`, it finds the same errors as compiling a kernel to SPIR-V, without writing any files. If you add `--target hlsl` or `--target dxil`,
  it also finds what that target refuses.
- If a compilation fails, no shader, manifest or XML of that run is left behind.
- Writes the AST as XML and reads it back. In the XML it reports everything that the source could not say as an error, with the position.
- The compiler is written in yiri. The build compiles it with a small compiler written in C++ and then checks that the result compiles itself to the
  same C++ again.

### Manifest and host libraries

- `yiri::manifest`: reads and validates the manifest. `yiri::plan_kernel` computes the allocation sizes and the list of dispatches. It leaves out
  stages that have no work in a bounce, which the field `rounds` of the manifest says. The library calls no GPU API.
- `yiri::runtime_vk`, `yiri::runtime_dx12`: the reference runtimes for Vulkan and D3D12. They create their own device or use the engine's, and record
  into the engine's command buffer. They support constants set per dispatch, binding sets in which only the resources differ, 3D textures and GPU
  times per stage.
- Both runtimes refuse out-of-range copies and dispatches before they are submitted. They also refuse a shader that uses a feature the device does not
  have, and name the feature.
- A wavefront frame can run in parts, so that the ray state of a part fits into the cache of the GPU. `yiri::plan_kernel` plans the parts, and the
  Vulkan runtime runs them.
- On devices with `VK_AMD_buffer_marker`, the Vulkan runtime reports the stage in which the GPU hung if you set `YIRI_GPU_TRACE=1`.
- The CMake package `yiri` and the JSON schema of the manifest are installed.

### The command-line tool `yiri`

- Installs `yiric` in your user folder, finds it and runs it. On Windows, it adds the programs to `PATH` and gives `.yiri` files an icon.
- `yiri init`, `check`, `compile`, `list`, `plan`, `validate`, `doctor`. `doctor` tells you whether your machine can compile to SPIR-V, compile to
  DXIL and run kernels on the GPU. For each command, `--help` shows how to use it.
- `yiri` and `yiric` contain the C++ runtime, so they do not need the Visual C++ Redistributable.

### Editor

- VS Code extension: syntax highlighting, diagnostics when you open or save a file, file icons. You package and install it yourself from the
  repository.

### Kernels

- `examples/`: 12 kernels that each show one feature.
- `lib/`: functions for cameras and GI (`camlib`, `gilib`), and the kernels of `yiri-Denoiser`, which reduce the noise in images rendered with one
  sample per pixel (1 spp). The denoiser consists only of kernel sources. There is no program that runs it.
- `samples/`: `render`, a path tracer with its own Vulkan host that renders the ice of Europa or a pool and writes a PNG file, and `host-plan`, a small
  program that reads a manifest and prints the plan.

### Benchmark and tests

- `yiri_bench`: a comparison with hand-written HLSL, and a comparison of the times and outputs of the two schedules. With `--view` it downloads the
  Sponza scene, renders it and writes a BMP.
- The tests compare the SPIR-V, the manifest and the XML that the compiler writes with stored results, byte for byte, and check the diagnostics and
  the command line. If the tools are present, every kernel in the repository is validated with `spirv-val` and `dxc`. CI runs on Ubuntu (GCC, Clang)
  and on Windows (MSVC). A development version shortly before v1 also passed the tests on macOS (Clang).

### Known limitations

- Measurements and GPU tests were done on a single AMD Radeon RX 9070 XT. NVIDIA and Intel GPUs and the Vulkan runtime on Linux have not been checked.
  On macOS, the runtimes are not built.
- In a wavefront kernel, the number of iterations of the bounce loop must be known when the kernel is compiled. The compiler counts `for` loops whose
  start, condition and step are determined by constants. If it cannot count the iterations, it warns or refuses to compile.
- To run wavefront kernels in Godot 4.8, you have to start Godot with `--generate-spirv-debug-info`.
- On an AMD Radeon RX 9070 XT with driver 32.0.32031.5009, a D3D12 megakernel whose bounce loop counts down and skips iterations with `% 3` gave wrong
  values. Vulkan and the wavefront schedule gave the right ones.
- Ray tracing pipelines (raygen and closest-hit shaders) are not covered.
