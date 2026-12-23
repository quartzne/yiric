# Getting started

In this tutorial you install yiri, compile a kernel, read the manifest that comes with it, and switch a kernel with bounces to the wavefront schedule.
It is written for people who have used ray queries in HLSL or GLSL. You only compile here, so you don't need a GPU.

## 1. Install

You install two programs: the compiler `yiric` and the tool `yiri`. `yiric` writes SPIR-V itself, so you don't need another shader compiler.

**Windows.** Download `yiri-cli-v1-windows-x64-setup.exe` from the [releases page](https://github.com/quartzne/yiric/releases) and start it. The
installer is not signed, so Windows shows a warning at the first start. Choose "More info" and then "Run anyway". When the installer has finished, open
a new terminal.

**Linux.** Download `yiri-cli-v1-linux-x64.tar.gz` from the same page, unpack it and install from its folder. The programs run on Ubuntu 22.04
and on distributions with the same or a newer glibc (2.35).

```bash
tar -xzf yiri-cli-v1-linux-x64.tar.gz
cd yiri-cli-v1-linux-x64
./yiri install
```

At the end, `yiri install` prints the line `. "$HOME/.yiri/env"`. Add that line to your shell's startup file (`~/.bashrc` or `~/.zshrc`) and open a new
terminal.

**From source.** On macOS (not tested with this version), or if you want to build yiri yourself, you need a C++20 compiler and CMake 3.20 or later.

```bash
git clone https://github.com/quartzne/yiric
cd yiric
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --target yiri
./build/yiri install
```

On Windows, run the commands in PowerShell. `--target yiri` builds only `yiric` and `yiri`, which takes a few minutes. `yiri install` copies both to
your user folder. On Windows it also adds them to `PATH`, so you only have to open a new terminal. On macOS and Linux it prints the line for the startup
file. To follow along without installing, write `./build/yiric` and `./build/yiri` instead of `yiric` and `yiri` in the commands below.

Check that it works:

```text
$ yiric --version
yiric v1 (language v1)
```

## 2. The first kernel

If you have installed yiri, you can move to any working directory and start there.

```bash
yiri init hello
```

This creates `hello/kernel.yiri`:

```yiri
resource scene: accel;
resource origins: buffer<float4>;
resource visibility: buffer<uint>;

@kernel
@numthreads(64, 1, 1)
fn trace_visibility(@dispatch_id dtid: uint3) {
    let idx = dtid.x;
    let o = origins[idx];
    let r = ray_make(o.xyz, 0.001, float3(0.0, 1.0, 0.0), 1000.0);
    let q = ray_query();
    q.trace(scene, flags: 0u, mask: 0xFFu, r);
    while q.proceed() {
        if q.candidate_is_nonopaque_triangle() {
            q.commit_candidate();
        }
    }
    visibility[idx] = q.committed() ? 0u : 1u;
}
```

For each ray, the kernel reads the starting point from `origins` and traces the ray upward. It writes 0 if the ray hits something and 1 if it doesn't.

- `resource` declares a resource that the engine binds. The order of the declarations gives the binding numbers: `scene` is 0, `origins` is 1 and
  `visibility` is 2.
- The function marked `@kernel` is the entry point. `@numthreads` is the size of the thread group, and `@dispatch_id` is the same as
  `SV_DispatchThreadID` in HLSL.
- You can assign a new value to a variable declared with `let`. If you don't write a type, the variable gets the type of its initial value.
- The part from `ray_query()` to the end of the `while` loop is the standard form of a ray query. The GPU accepts opaque triangles by itself. The body
  of the loop decides whether a non-opaque triangle is accepted. This kernel accepts all of them.

## 3. Check and compile

```bash
yiric hello/kernel.yiri --check
```

If there is no problem, this prints nothing. If you had misspelled `visibility` as `visibilty` in the last statement, you would see this:

```text
hello/kernel.yiri:18:5: error: undefined name `visibilty`
yiric: 1 error(s), 0 warning(s)
```

Now compile the kernel. The value of `-o` is the first part of the output file names. If the `out` directory doesn't exist, `yiric` creates it.

```bash
yiric hello/kernel.yiri -o out/hello
```

| File | Contents |
|---|---|
| `out/hello.trace_visibility.spv` | SPIR-V of the entry point `trace_visibility` |
| `out/hello.yiri.json` | The manifest |

To get DXIL for D3D12, add `--target dxil`. For this you need `dxc`. `yiri doctor` tests whether compiling to DXIL works, and if it doesn't, tells you
what to install.

## 4. Read the manifest

The manifest is a JSON file that says what the engine needs to run this kernel.

```json
{
  "schema": 1,
  "kernels": [
    {
      "name": "trace_visibility",
      "schedule": "megakernel",
      "numthreads": [64, 1, 1],
      "stages": [
        { "entry": "trace_visibility", "dispatch": "rays", "per_bounce": false }
      ],
      "bindings": [
        { "slot": 0, "name": "scene", "kind": "accel", "generated": false },
        { "slot": 1, "name": "origins", "kind": "buffer", "stride": 16, "generated": false },
        { "slot": 2, "name": "visibility", "kind": "buffer", "stride": 4, "generated": false }
      ]
    }
  ]
}
```

- `bindings` lists what to bind. On Vulkan, `slot` is the binding number in descriptor set 0. `stride` is the size of one element in bytes, so for N
  rays you allocate 16 × N bytes for `origins` and 4 × N bytes for `visibility`.
- `stages` lists the entry points to dispatch. If `dispatch` is `rays`, the group count is the ray count divided by the first value of `numthreads`,
  rounded up. For 1,048,576 rays, that is 16,384 groups.

`yiri plan` does this calculation for you.

```text
$ yiri plan out/hello.yiri.json --rays 1048576
kernel trace_visibility schedule megakernel
required scene origins visibility
sequence trace_visibility
```

`required` lists the names of the resources that the engine fills in, and `sequence` is the dispatch order. With only one stage, there isn't much to
see yet.

## 5. A kernel with bounces

Save the following as `path.yiri`. It follows one path for up to four bounces.

```yiri
resource scene: accel;
resource origins: buffer<float4>;
resource material_ids: buffer<uint>;
resource albedo: buffer<float4>;
resource radiance: buffer<float4>;

const MAX_BOUNCE = 4;

fn sky(dir: float3) -> float3 {
    let t = saturate(dir.y * 0.5 + 0.5);
    return lerp(float3(1.0, 1.0, 1.0), float3(0.5, 0.7, 1.0), t);
}

@kernel
@numthreads(64, 1, 1)
fn path_trace(@dispatch_id dtid: uint3) {
    let pos = origins[dtid.x].xyz;
    let dir = float3(0.0, 1.0, 0.0);
    let throughput = float3(1.0, 1.0, 1.0);
    let light = float3(0.0, 0.0, 0.0);

    for (let bounce = 0; bounce < MAX_BOUNCE; bounce += 1) {
        let q = ray_query();
        q.trace(scene, flags: 0u, mask: 0xFFu, ray_make(pos, 0.001, dir, 1000.0));
        while q.proceed() {
            if q.candidate_is_nonopaque_triangle() {
                q.commit_candidate();
            }
        }

        if !q.committed() {
            light = throughput * sky(dir);
            break;
        } else {
            let h = q.committed_hit();
            let mat = material_ids[h.primitive];
            throughput *= albedo[mat].xyz;
            pos += dir * h.t;
            dir = normalize(dir + float3(0.01, 0.02, 0.03));
        }
    }

    radiance[dtid.x] = float4(light, 1.0);
}
```

The line that changes `dir` is an arbitrary expression, chosen to keep the example short. A real kernel would pick the next direction from the normal
and random numbers.

```text
$ yiric path.yiri -o out/path
yiric: wrote out/path.path_trace.spv
```

You get one shader. A kernel like this, in which each thread runs the bounce loop to the end, is called a megakernel. A GPU bundles threads and
executes the same instructions for all of them. If the rays in a bundle hit different materials or end at different times, the rest of the bundle
waits for the ray that takes the longest.

## 6. Split by bounce

Add one line below `@numthreads`. The body stays the same.

```yiri
// ...
@kernel
@numthreads(64, 1, 1)
@wavefront(sort: "none")
fn path_trace(@dispatch_id dtid: uint3) {
    // ...
}
```

```text
$ yiric path.yiri -o out/path
yiric: wrote out/path.path_trace_init.spv
yiric: wrote out/path.path_trace_bounce.spv
yiric: wrote out/path.path_trace_resolve.spv
$ yiri plan out/path.yiri.json --rays 1048576
kernel path_trace schedule wavefront
required scene origins material_ids albedo radiance
generated yiri_path_trace_state slot 5 bytes 37748736
generated yiri_path_trace_state1 slot 6 bytes 12582912
generated yiri_path_trace_alive slot 7 bytes 4194304
sequence path_trace_init path_trace_bounce path_trace_bounce path_trace_bounce path_trace_bounce path_trace_resolve
```

The compiler has split the kernel into three stages. `init` is the part before the loop, `bounce` is one iteration of the loop, and `resolve` is the
part after it. `bounces` in the manifest is 4, so `bounce` is dispatched four times.

Values that a later stage uses, such as `pos`, `dir`, `throughput` and `light`, are stored in memory and passed on. The compiler has made three
buffers for them. Values that the stages use together are in the same buffer. In the manifest these buffers are marked `"generated": true`. The host
only has to create each one with the given size and bind it to its slot, here 5, 6 and 7. It doesn't need to know what is inside, and it shouldn't
rely on the names or the number of these buffers: they can be different for another kernel or in another version.

The number of bounces is written to the manifest, so the compiler has to be able to count the iterations of the bounce loop. Write the loop as
`for (let i = 0; i < N; i += 1)`, where `N` is a number or a module-level `const`. A value that is only known at run time is an error. To end the loop
earlier, use `break` in the body.

## 7. Sort by material

This time, make two changes. Set `sort` to `"material"`, and put `@sort_key` on the material ID of the hit.

```yiri
// ...
@kernel
@numthreads(64, 1, 1)
@wavefront(sort: "material")
fn path_trace(@dispatch_id dtid: uint3) {
    // ...
            let h = q.committed_hit();
            @sort_key let mat = material_ids[h.primitive];
    // ...
}
```

If you compile again, you get nine stages. `yiri list out/path.yiri.json` shows their names. `init` runs once at the start, together with
`queue_reset`, which empties the queue. `resolve` runs once at the end. This is what happens in every bounce in between:

1. `generate` traces the rays, puts the hits into the queue and counts them by the value of `@sort_key`.
2. `prepare_dispatch` sets the group count of the next two stages from the number of items in the queue.
3. `sort_scatter` sorts the queue by the value of `@sort_key`.
4. `shade` does the shading in sorted order. As a result, threads that are bundled together mostly process the same material.

The other two stages, `sort_count` and `sort_offsets`, have nothing to do in this kernel. In the manifest they have `"rounds": 0`, so `yiri plan`
leaves them out. They do a part of the sorting in kernels that store a lot for each ray.

In the `sequence` line of `yiri plan`, the stages marked `(indirect)` are indirect dispatches. They run with the group count that step 2 has set. The
queue, the sorted queue and the buffer for the indirect arguments also appear in `generated` lines, with their sizes.

The sort uses the key modulo the number of buckets. The default is 8 buckets. If you have more materials, set the number to match, as in
`@wavefront(sort: "material", sort_buckets: 64)`. You can use up to 1024 buckets, or up to 255 with `--target dxil`.

## 8. Which schedule to use

Which one is faster depends on the kernel and the scene, so measure before you choose. With a single option, a kernel with `@wavefront` also compiles
as a megakernel.

```bash
yiric path.yiri -o out/path
yiric path.yiri --schedule megakernel -o out/path_mega
```

The shader in `out/path_mega` is the same as the one compiled from the source before you added `@wavefront`. When you choose for the first time, these
points help:

- A kernel that has little to do after a hit is faster as a megakernel. Splitting it into stages adds the cost of storing and loading the state.
- If the cost of shading is high and differs a lot between materials, `sort: "material"` becomes faster. [Measurements](../../README.md#measurements)
  in the README shows the cost at which it became faster than the megakernel.
- `sort: "none"` only splits the kernel, without a queue and without sorting. In this repository it was measured for one kernel with cheap shading,
  and there it was slower than the megakernel.

## What to read next

- [Examples](../../examples/README.md): small kernels that each show one feature
- [Language reference](language.md): the rules for syntax, types, built-in functions and schedules
- [Host contract](host-contract.md): how to read the manifest and run the kernels with Vulkan or D3D12
- [Command-line tools](cli.md): all options of `yiric` and `yiri`
- [VS Code extension](../../tools/vscode-yiri/README.md): syntax highlighting, and diagnostics when you save
