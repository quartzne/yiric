<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/yiri-dark.svg">
  <img src="docs/assets/yiri.svg" alt="yiri icon: a wolf in profile with its eyes closed" width="120" height="120">
</picture>

English | [한국어](README.ko.md) | [日本語](README.ja.md)

# yiri

**A language for real-time ray tracing kernels**

> [!WARNING]
> **This is an experimental project.** It has not been used in a shipping product yet, and the only GPU it has been tested on is an AMD Radeon
> RX 9070 XT. Test it on your own hardware before you rely on it.

The syntax is C-like, and the compiler is called `yiric`. In a kernel, you write only what a single ray does. With an annotation, you choose whether the
kernel runs as one shader or is split into several stages. The compiler does the splitting. Compiling produces SPIR-V for Vulkan or DXIL for D3D12,
together with a JSON manifest that tells the engine what to bind and in what order to dispatch. yiri is for graphics programmers who trace rays with ray
queries in compute shaders, in their own engine or renderer.

![Tilted slabs of ice glow blue-green on a bright plain with brown ridges. Jupiter, a little more than half lit, stands in a black sky above the horizon, and the small moon Io to the left of it.](docs/assets/europa.png)

This is the ice of Europa, a moon of Jupiter. It was rendered by [`europa.yiri`](samples/render/europa.yiri), a path tracer written in yiri. Light enters
the blocks, scatters inside and comes out blue-green, as in real ice.

![A glass sphere, a golden sphere and an orange sphere stand half under water in a tiled pool. A white sphere and a glass of water stand on the edge.](docs/assets/render.png)

This is a pool with spheres and glass, rendered by [`pool.yiri`](samples/render/pool.yiri). The guide of [`samples/render`](samples/render/README.md) shows
how to render both pictures yourself and explains how they work.

## A kernel

```yiri
resource scene: accel;
resource origins: buffer<float4>;
resource radiance: buffer<float4>;
resource material_ids: buffer<uint>;

// ... TMIN, TMAX, MAX_BOUNCE, struct PathState, fn sky, fn albedo

@kernel
@numthreads(64, 1, 1)
@wavefront(queue: "hits", sort: "material")
fn path_trace(@dispatch_id dtid: uint3) {
    let idx = dtid.x;
    let o = origins[idx];
    let state = PathState(float3(1.0, 1.0, 1.0), float3(0.0, 0.0, 0.0));
    let pos = o.xyz;
    let dir = normalize(float3(0.0, 1.0, 0.0));

    for (let bounce = 0; bounce < MAX_BOUNCE; bounce += 1) {
        let r = ray_make(pos, TMIN, dir, TMAX);
        let q = ray_query();
        q.trace(scene, flags: 0u, mask: 0xFFu, r);
        while q.proceed() {
            if q.candidate_is_nonopaque_triangle() {
                q.commit_candidate();
            }
        }

        if !q.committed() {
            state.accum += state.throughput * sky(dir);
            break;
        } else {
            let h = q.committed_hit();
            @sort_key let mat = material_ids[h.primitive];
            state.throughput = state.throughput * albedo(mat);
            pos = pos + dir * h.t;
            dir = normalize(dir + float3(0.01, 0.02, 0.03));
        }
    }

    radiance[idx] = float4(state.accum.x, state.accum.y, state.accum.z, 1.0);
}
```

This is the kernel in [`examples/wavefront-sort.yiri`](examples/wavefront-sort.yiri). The declarations that `// ...` stands for are in that file. The
body follows the path of one ray from start to finish. Only two things determine how it runs: the `@wavefront` line, and `@sort_key`, which marks the
value to sort by.

| Schedule | What you write in the source | What the compiler produces |
|---|---|---|
| megakernel | No `@wavefront`. If there is one, `--schedule megakernel` ignores it | One shader. Each thread runs the bounce loop to the end |
| wavefront with sorting | `@wavefront(sort: "material")` and `@sort_key` | Nine stages. Each bounce traces the rays, puts the hits in a queue, sorts them by the key and then shades them |
| wavefront without sorting | `@wavefront(sort: "none")`. Leave out `@sort_key` | Three stages. Each bounce is a separate dispatch, without a queue |

All three do the same computation. The compiler generates the queue, the sort, the ray state passed from stage to stage, and the indirect dispatches.
It writes the buffer sizes and the dispatch order to the manifest. Which schedule is faster depends on the kernel and the scene. With yiri you can
switch between them and measure, without rewriting the kernel.

## Measurements

Kernels written in yiri ran within 3% of the speed of hand-written HLSL for the same computation. Which schedule was faster depended on the cost of
shading: the megakernel for kernels with cheap shading, wavefront with sorting for kernels with expensive shading.

Everything was measured on a single AMD Radeon RX 9070 XT with 1,048,576 rays. Each time is the minimum of 200 measurements with GPU timestamps, taken
after a warm-up that raises the GPU clock.

**Comparison with hand-written HLSL.** Three kernels (`visibility`, `reflect_gi`, `path_trace_wavefront`) were compiled as megakernels. On Vulkan,
they ran alternately with [HLSL](bench/kernels/control) that was written by hand for the same computation and compiled with `dxc`. Over three runs,
the HLSL time divided by the yiri time was 99.4% to 102.8%, and the outputs were identical bit for bit. One execution takes less than 0.1 ms, so
differences of this size are measurement noise.

**Comparison of the schedules.** `path_trace_heavy` is a path tracer in which the cost of shading differs from material to material. For material ID
`m` (0 to 7), the shading loop runs `m × cost + 8` times. There are two bounces, the scene has 16,384 triangles, and half of the rays hit something on
the first bounce. The same source was compiled as a megakernel and as wavefront with sorting, and both were measured at increasing costs.

| Cost | megakernel (ms) | wavefront (ms) | Speed ratio, Vulkan | Speed ratio, D3D12 |
|---:|---:|---:|---:|---:|
| 24 | 0.2540 | 0.6587 | 0.39x | 0.42x |
| 60 | 0.5954 | 0.7020 | 0.85x | 0.81x |
| 120 | 1.1594 | 0.8170 | 1.42x | 1.34x |
| 240 | 2.2780 | 1.0873 | 2.10x | 2.00x |
| 480 | 4.4409 | 1.6526 | 2.69x | 2.62x |
| 960 | 8.8241 | 2.8205 | 3.13x | 3.11x |

The speed ratio is the megakernel time divided by the wavefront time. If it is greater than 1, the wavefront schedule is faster. Both times were
measured on Vulkan with driver 32.0.32031.5009. The D3D12 ratios were measured with an earlier driver.

- The order reverses between a cost of 60 and a cost of 120. For kernels with almost no shading, the wavefront schedule is much slower: the ratio was
  0.15x for `path_trace` (with sorting) and 0.18x for `path_trace_nosort` (without sorting).
- In a scene with 4,194,304 triangles, the number of materials and the number of sort buckets were each set to 8, 64 and 256. The wavefront schedule
  was faster in all nine cases (Vulkan, 1.20x to 1.86x).
- For kernels that use no random numbers, the outputs of the two schedules were identical bit for bit. A kernel that picks directions with random
  numbers differed by 1.85e-11 on average, because the driver fuses multiplications and additions in different places in each shader. Compiled with
  `--fp-contract off`, this kernel gave identical outputs too.

**Not measured.** There are no numbers for this compiler from NVIDIA or Intel GPUs. All the kernels above were written for benchmarking. Neither a
frame of a renderer nor a real material graph was measured.

You can repeat the Vulkan measurements with the commands below. You need the Vulkan SDK and `dxc` ([Build and install](#build-and-install)), and a GPU
that supports Vulkan 1.3 and `VK_KHR_ray_query`. The D3D12 numbers were measured with `yiri_dx12_wave_smoke`.

```bash
cmake --build build --config Release --target yiric yiri_bench
./build/yiri_bench
```

## Build and install

You do not have to build yiri yourself. The [releases page](https://github.com/quartzne/yiric/releases) has these files. `<N>` is the number of the
version:

| File | What it is for |
|---|---|
| `yiri-cli-v<N>-windows-x64-setup.exe` | The command line on Windows. The installer copies `yiric` and `yiri` to your user folder and adds them to `PATH`. It needs no administrator rights |
| `yiri-cli-v<N>-linux-x64.tar.gz` | The command line on Linux. Unpack it and run `./yiri install` in its folder |
| `yiri-lib-v<N>-windows-x64.zip` | For an engine on Windows: the headers, the static libraries for Release and Debug, the CMake package, the documents and the samples |
| `yiri-lib-v<N>-linux-x64.tar.gz` | The same for an engine on Linux |

The installer is not signed, so Windows warns you when you start it for the first time, and `SHA256SUMS` on the same page holds the checksums of the
files. How to use the library package is described in [Host contract](docs/en/host-contract.md#cmake-package). On macOS, build yiri from source.

To build from source, you need a C++20 compiler and CMake 3.20 or later. The other tools are used only if they are present. If one is missing, only
the parts that need it are left out.

| If you have | You can |
|---|---|
| Vulkan SDK | Build the Vulkan reference runtime and the GPU tests, and measure with `yiri_bench`. Tests that validate the output with `spirv-val` are added |
| `dxc` | Compile with `--target dxil`. `yiric` looks for it in `YIRI_DXC`, `PATH` and `VULKAN_SDK`, in that order. The Vulkan SDK for Windows includes it |
| Windows SDK | Build the D3D12 reference runtime and the viewers |
| Python 3, Node.js | Run a few additional tests that check the repository |

```bash
git clone https://github.com/quartzne/yiric
cd yiric
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release -LE runtime --output-on-failure
```

- The repository uses the SHA-256 object format. Cloning it needs Git 2.30 or later, and it cannot be a submodule of a repository that uses SHA-1.
- On Windows, run the commands in PowerShell. The full build and the tests take several minutes each. With `-j 8`, `ctest` runs eight tests at a time.
- If you only need the compiler, `cmake --build build --config Release --target yiri` builds `yiric` and `yiri` and nothing else.
- `yiric`, `yiri` and `yiri_bench` are placed directly in `build/`.
- `-LE runtime` leaves out the tests that need a GPU. If you have a GPU that supports ray queries, run the tests without this option.
- With Visual Studio, do not leave out `--config Release` or `-C Release`. Without `-C`, `ctest` cannot run the tests. With this generator, CMake
  warns that `CMAKE_BUILD_TYPE` is not used. You can ignore that warning.
- Turn off the parts you do not need when you configure. `-DYIRI_BUILD_RUNTIME=OFF` leaves out the reference runtimes, `-DYIRI_BUILD_BENCH=OFF` the
  benchmark, and `-DYIRI_BUILD_VIEW=OFF` the Windows viewers and the D3D12 test programs (`yiri_dx12_smoke`, `yiri_dx12_wave_smoke`).

After the build, install yiri with `yiri install` to use it from the command line, and with `cmake --install` to use it from an engine.

```bash
./build/yiri install
cmake --install build --config Release --prefix "$PWD/inst"
```

`yiri install` copies `yiri` and `yiric` to your user folder. On Windows it also adds them to `PATH`, so you only have to open a new terminal. On
Linux and macOS it prints one line at the end (`. "$HOME/.yiri/env"`), which you add to your shell's startup file yourself. `cmake --install` installs
the headers, the static libraries and the CMake package along with the two programs. Both programs contain the C++ runtime, so they also run on
machines without the Visual C++ Redistributable.

`yiri doctor` tells you whether your machine can compile to SPIR-V, compile to DXIL and run kernels on the GPU. If something does not work, it also
prints the reason and what to install.

## First kernel

```bash
yiri init hello                                 # hello/kernel.yiri
yiric hello/kernel.yiri -o out/hello            # out/hello.trace_visibility.spv, out/hello.yiri.json
yiri plan out/hello.yiri.json --rays 1048576    # what the engine has to prepare, and the dispatch order

yiric examples/wavefront-sort.yiri -o out/wf    # nine stages
yiric examples/wavefront-sort.yiri --schedule megakernel -o out/wf_mega    # same source, one shader
yiri list out/wf.yiri.json                      # schedule and stages
```

If you have not installed yiri, call `./build/yiri` and `./build/yiric` instead. [Getting started](docs/en/getting-started.md) explains these steps
one by one and goes on to switch a kernel to the wavefront schedule.

## Use from an engine

A game ships the compiled shaders and the manifest. It does not need the compiler ([What to ship](docs/en/host-contract.md#what-to-ship)).

For each kernel, the manifest lists the stages to dispatch and the resources to bind. Here is one line from `stages` and one from `bindings` in
`out/wf.yiri.json`:

```text
{ "entry": "path_trace_shade", "dispatch": "queue", "per_bounce": true }
{ "slot": 7, "name": "yiri_path_trace_state", "kind": "buffer", "generated": true, "stride": 64, "domain": "rays" }
```

The first is the shading stage, which runs as an indirect dispatch in every bounce. The second says to create a buffer with 64 bytes per ray and bind
it to slot 7. Buffers that the compiler generates to split a kernel into stages are marked `"generated": true`, like this one, and the host allocates
them. The other bindings are the `resource` declarations in the source, and the engine fills them in by name. The slot is the binding number in
descriptor set 0 on Vulkan and the register number on D3D12.

You can read the JSON yourself or use the C++ library `yiri::manifest`. This library calls no GPU API. It computes the allocation sizes and the list
of dispatches, and the engine carries them out with its own RHI. In this example, `allocate`, `dispatch` and `dispatch_indirect` are functions of the
engine.

```cpp
#include <yiri/manifest.hpp>
// ...
yiri::Manifest manifest;
std::string err;
if (!yiri::Manifest::from_json(json_text, manifest, err)) return false;

yiri::HostRequest request;
request.ray_count = 1920 * 1080;

yiri::HostPlan plan;
if (!yiri::plan_kernel(manifest.kernels[0], request, plan, err)) return false;

for (const yiri::PlannedBuffer& b : plan.buffers) {
  if (b.generated) allocate(b.slot, b.bytes);
}
for (const yiri::PlannedDispatch& d : plan.sequence) {
  if (d.indirect) dispatch_indirect(d.entry);
  else dispatch(d.entry, d.groups_x, d.groups_y, d.groups_z);
}
```

```cmake
find_package(yiri 1 CONFIG REQUIRED)
target_link_libraries(engine PRIVATE yiri::manifest)
```

The reference runtimes for Vulkan and D3D12 (`yiri::runtime_vk`, `yiri::runtime_dx12`) are libraries that do all of it themselves, from allocation to
dispatches and barriers. They can use your engine's device and command buffer. All the rules that an engine has to follow are in
[Host contract](docs/en/host-contract.md). [`samples/render`](samples/render/README.md) is a complete example that runs a kernel on Vulkan and writes a
picture, and [`samples/host-plan`](samples/host-plan) is a small one that only reads a manifest.

## Documentation

| Document | Contents |
|---|---|
| [Getting started](docs/en/getting-started.md) | A tutorial, from the build to a wavefront kernel |
| [Language reference](docs/en/language.md) | The rules for syntax, types, built-in functions and schedules |
| [Examples](examples/README.md) | Small kernels that each show one feature |
| [Command-line tools](docs/en/cli.md) | The options of `yiric` and `yiri`, environment variables, machine-readable diagnostics |
| [Host contract](docs/en/host-contract.md) | How to read the manifest and run the kernels in an engine |
| [Documentation index](docs/en/README.md) | Everything else: the architecture of the compiler, compatibility, XML, what to do when the GPU hangs |

## Status

- **Versions.** Package v1, language v1, manifest schema 1, XML interchange format 1. Releases are counted: whatever a release changes, the number
  goes up by one. In every later version, source code that compiles now keeps compiling with the same meaning, and the command line, the manifest, the
  XML, the installed headers and the CMake package stay compatible. The details are in [Versions and compatibility](docs/en/compatibility.md).
- **Operating systems.** yiri is developed on Windows. CI builds and tests it on Windows with MSVC, on Ubuntu with GCC and Clang, and on macOS with
  Clang. The machines of CI have no GPU. On Linux, the Vulkan runtime has therefore been built, but it has never run a kernel. On macOS, it is not
  built. The D3D12 runtime and the viewers are built only on Windows.
- **GPU.** Kernels that trace rays need `VK_KHR_ray_query` on Vulkan or raytracing tier 1.1 on D3D12. The compiler writes SPIR-V 1.6, so you need
  Vulkan 1.3 or later. The AMD Radeon RX 9070 XT is the only GPU on which the output of this compiler has been measured and tested.
- **Godot.** To run wavefront kernels in Godot 4.8, you have to start Godot with `--generate-spirv-debug-info`. With its default settings, Godot
  re-optimizes the SPIR-V and breaks the loops in the stages, and the device is lost. Compile the kernels with `--spirv-entry-main`.
- **Scope.** yiri covers only ray queries in compute shaders. It has no ray tracing pipeline (raygen and closest-hit shaders), no windows, no cameras
  and no scene management. The D3D12 reference runtime has never been run inside the frame of another engine.

## License

[BSD 3-Clause](LICENSE). Copyright (c) 2026, quartzne.

The shaders and manifests that you compile with yiri belong to you, and they do not need yiri's license notice. The same goes for the code that the
compiler adds to them, such as sorting and queues. The denoiser is an exception. If you distribute shaders compiled from the kernels in
[`lib/yiri-Denoiser`](lib/yiri-Denoiser/README.md), include the text of [`LICENSE`](LICENSE) with them.
