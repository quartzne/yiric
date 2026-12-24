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

On Vulkan, three kernels written in yiri ran 1% to 6.5% faster than hand-written HLSL for the same computation, because the compiler adds ray flags
that the HLSL does not use. Which schedule was faster depended on the cost of shading: the megakernel for kernels with cheap shading, wavefront with
sorting for kernels with expensive shading.

Everything was measured on a single AMD Radeon RX 9070 XT with driver 32.0.32031.5009. Unless another size is given, there are 1,048,576 rays. All
times are GPU timestamps. Unless the text says otherwise, they were measured on Vulkan with `yiri_bench`. It first raises the GPU clock with a warm-up
and then gives the minimum of 200 measurements.

**Comparison with hand-written HLSL.** Three kernels (`visibility`, `reflect_gi`, `path_trace_wavefront`) were compiled as megakernels. On Vulkan,
they ran alternately with [HLSL](bench/kernels/control) that was written by hand for the same computation and compiled with `dxc`. The outputs were
identical bit for bit. The table shows the HLSL time divided by the yiri time, from the lowest to the highest of six runs:

| Kernel | HLSL time / yiri time |
|---|---:|
| `visibility` | 101.0% to 101.6% |
| `reflect_gi` | 102.8% to 104.3% |
| `path_trace_wavefront` | 106.1% to 106.5% |

The ray flags alone make this difference. The hand-written HLSL uses none. The compiler sees that these kernels accept every triangle as a hit, and
tells the driver so with flags. If you write the same flags into the HLSL by hand, the difference disappears on Vulkan, and on D3D12 the hand-written
path tracer is up to 10% faster than the one written in yiri, depending on the scene.

**Comparison of the schedules.** `path_trace_heavy` is a path tracer in which the cost of shading differs from material to material. For material ID
`m` (0 to 7), the shading loop runs `m × cost + 8` times. There are two bounces, the scene has 16,384 triangles, and half of the rays hit something on
the first bounce. The same source was compiled as a megakernel and as wavefront with sorting, and both were measured at increasing costs.

| Cost | megakernel (ms) | wavefront (ms) | Speed ratio, Vulkan | Speed ratio, D3D12 |
|---:|---:|---:|---:|---:|
| 24 | 0.2549 | 0.4024 | 0.63x | 0.62x |
| 60 | 0.5985 | 0.4467 | 1.34x | 1.40x |
| 120 | 1.1644 | 0.5713 | 2.04x | 2.13x |
| 240 | 2.2494 | 0.8434 | 2.68x | 2.77x |
| 480 | 4.4260 | 1.4090 | 3.14x | 3.21x |
| 960 | 8.8077 | 2.5780 | 3.42x | 3.51x |

The speed ratio is the megakernel time divided by the wavefront time. If it is greater than 1, the wavefront schedule is faster. The two times were
measured on Vulkan. Each Vulkan number, including the ratio, is the median of six runs of `yiri_bench`, and each D3D12 ratio is the median of three
sessions. The D3D12 ratios were measured with frames repeated to about 25 ms in one submission, so that the card runs at the same clock for both
schedules. The program `yiri_dx12_wave_smoke` in the repository uses short submissions and shows up to 0.71x and 1.57x at costs 24 and 60.

- On Vulkan, the two schedules are equally fast at a cost of about 41. For kernels with almost no shading, the megakernel is much faster: the ratio
  was 0.20x for `path_trace` (with sorting) and 0.32x for `path_trace_nosort` (without sorting). These two were measured under a long load, so that
  the card reaches its full clock. `yiri_bench` shows higher ratios for them, because the megakernel is so short that the card runs at a lower clock.
- In a scene with 4,194,304 triangles, the number of materials and the number of sort buckets were each set to 8, 64 and 256. The wavefront schedule
  was faster in all nine cases (Vulkan, 1.36x to 2.23x).
- A global illumination tracer with a large ray state took 0.97 ms as a megakernel and 4.5 ms as wavefront (1280×800, Vulkan, average of three
  sessions). [Running the frame in parts](docs/en/host-contract.md#running-a-frame-in-parts) of 131,072 rays brought the wavefront schedule to 2.9 ms.
  This kernel is not in the repository.
- For the kernels of the benchmark that use no random numbers, the outputs of the two schedules were identical bit for bit. A kernel that picks
  directions with random numbers differed by 1.85e-11 on average, because the driver fuses multiplications and additions in different places in each
  shader. Compiled with `--fp-contract off`, this kernel gave identical outputs too. This does not hold for every kernel: in a large one, such as the
  global illumination tracer, the last digits can still differ.

**Not measured.** There are no numbers for this compiler from NVIDIA or Intel GPUs. Except for the global illumination tracer, all the kernels above
were written for benchmarking. Neither a frame of a renderer nor a real material graph was measured.

You can repeat the Vulkan measurements with the commands below, except for the HLSL with ray flags, the global illumination tracer and the two ratios
measured under a long load. You need the Vulkan SDK and `dxc` ([Build and install](#build-and-install)), and a GPU that supports Vulkan 1.3 and
`VK_KHR_ray_query`. The D3D12 ratios in the table were measured with a separate program that is not in the repository.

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
{ "slot": 7, "name": "yiri_path_trace_state", "kind": "buffer", "generated": true, "stride": 36, "domain": "rays" }
```

The first is the shading stage, which runs as an indirect dispatch in every bounce. The second says to create a buffer with 36 bytes per ray and bind
it to slot 7. Buffers that the compiler generates to split a kernel into stages are marked `"generated": true`, like this one, and the host allocates
them. This kernel has seven of them, and you do not need to know what they contain. The other bindings are the `resource` declarations in the source,
and the engine fills them in by name. The slot is the binding number in descriptor set 0 on Vulkan and the register number on D3D12.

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
| [Code of conduct](CODE_OF_CONDUCT.md) | The rules for contributions, also for the use of coding agents |
| [Documentation index](docs/en/README.md) | Everything else: the architecture of the compiler, compatibility, XML, what to do when the GPU hangs |

## Status

- **Versions.** Package v1, language v1, manifest schema 1, XML interchange format 1. Releases are counted: whatever a release changes, the number
  goes up by one. In every later version, source code that compiles now keeps compiling with the same meaning, and the command line, the manifest, the
  XML, the installed headers and the CMake package stay compatible. The details are in [Versions and compatibility](docs/en/compatibility.md).
- **Operating systems.** yiri is developed on Windows. CI builds and tests it on Windows with MSVC and on Ubuntu with GCC and Clang. The machines of CI
  have no GPU. On Linux, the Vulkan runtime has therefore been built, but it has never run a kernel. macOS is tested only now and then: the last time was
  a development version shortly before v1, which passed all tests with Clang on Apple silicon. The runtimes are not built there. The D3D12 runtime and
  the viewers are built only on Windows.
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
