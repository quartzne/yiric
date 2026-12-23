# Examples

These are twelve small kernels. The later ones build on what you learn from the earlier ones, so read them in the order below. To look up the syntax,
see the [Language reference](../docs/en/language.md). To use the compiled output in an engine, see [Host contract](../docs/en/host-contract.md).

## Compiling

After you have built the repository, `yiric` is directly in `build/`. The same commands also work in PowerShell.

```bash
./build/yiric examples/visibility.yiri -o out/visibility
```

This creates `out/visibility.trace_visibility.spv` and `out/visibility.yiri.json`. The first is the SPIR-V of the kernel `trace_visibility`, and the
second is the manifest for the host. If `out/` does not exist, `yiric` creates it. All twelve kernels compile without warnings with `--target spirv`
and with `--target dxil`. `--target dxil` needs dxc.

You can also look at the same kernel in other forms.

```bash
./build/yiric examples/visibility.yiri --check
./build/yiric examples/visibility.yiri --emit-spvasm -o out/visibility
./build/yiric examples/visibility.yiri --target hlsl --emit-hlsl -o out/visibility
```

`--check` only checks the kernel and writes no files. `--emit-spvasm` also prints the SPIR-V assembly to standard output, and `--emit-hlsl` does the
same with the HLSL.

## Reading order

| | File | What you learn |
|---:|---|---|
| 1 | [visibility.yiri](visibility.yiri) | The form of a kernel, resources, a single ray |
| 2 | [closest-hit.yiri](closest-hit.yiri) | The values you can read from a hit |
| 3 | [hitscan.yiri](hitscan.yiri) | Origins and directions from the host |
| 4 | [structs.yiri](structs.yiri) | Structs and functions |
| 5 | [view-primary.yiri](view-primary.yiri) | Camera constants, an output texture, a dispatch over the image size |
| 6 | [megakernel-path.yiri](megakernel-path.yiri) | The bounce loop |
| 7 | [wavefront-fused.yiri](wavefront-fused.yiri) | The one line that changes the schedule |
| 8 | [wavefront-sort.yiri](wavefront-sort.yiri) | Ray sorting and the sort key |
| 9 | [sample-texture.yiri](sample-texture.yiri) | Textures, samplers, a kernel without rays |
| 10 | [arrays.yiri](arrays.yiri) | Fixed-size arrays and constant tables |
| 11 | [uniform.yiri](uniform.yiri) | The `@uniform` check |
| 12 | [wave.yiri](wave.yiri) | Wave functions |

## Tracing rays

### visibility.yiri

For each point, this kernel traces one shadow ray upward. It writes 0 if the ray is blocked and 1 if it is not. The three `resource` declarations at
the top of the file are everything that the kernel receives. The order of the declarations gives the binding numbers, so `scene` is 0, `origins` is 1
and `visibility` is 2. The function marked `@kernel` is the entry point, `@numthreads(64, 1, 1)` is the size of the thread group, and `@dispatch_id`
is the index of the thread.

This part looks the same in all examples that trace rays.

```yiri
// ...
let q = ray_query();
q.trace(scene, flags: 0u, mask: 0xFFu, r);
while q.proceed() {
    if q.candidate_is_nonopaque_triangle() {
        q.commit_candidate();
    }
}
```

`q.trace` sets the ray, and `q.proceed` traverses the acceleration structure. The device accepts opaque triangles as hits by itself. `q.proceed`
returns `true` when it has found a candidate that the kernel has to decide on. This loop accepts all non-opaque triangles as hits too. After the loop,
`q.committed()` tells you whether there is a closest hit.

[visibility.yiri.json](visibility.yiri.json) is the manifest that you get when you compile this kernel.

### closest-hit.yiri

This kernel writes the values that `q.committed_hit()` returns to a buffer. The fields are the distance `t`, the triangle index `primitive`, the
instance index `instance` and the barycentric coordinates `bary`. To store an integer in a `float4`, the kernel converts it with `float(h.primitive)`.
For a ray that misses, it writes -1 in place of `t`.

### hitscan.yiri

This kernel reads not only the origins but also the directions from a buffer. This is how the GPU can test a whole batch of rays from game code at
once. The result is the distance, the instance index and the triangle index.

### structs.yiri

This kernel moves the shading into functions. It declares `struct Surface` and creates one with `Surface(tint, 0.25)`, giving the values in the order
of the fields. `surface_for` returns a struct, and `schlick` takes and returns scalars. A variable declared with `let` can be assigned again, so
`color` starts with the color for a miss and changes only if there is a hit.

## Drawing to the screen

### view-primary.yiri

This kernel traces a ray from the camera for each pixel. Where the ray hits something, it traces another one, a shadow ray toward the sun.

- The camera comes in as a `constant<CameraParams>`. `params` holds the width, the height and the tangent of half the vertical field of view. The
  `stride` in the manifest is the size of this block, 80 bytes.
- The result is written to a `rwtexture2d<float4>` with `radiance[pix] = …`. `pix` is a `uint2`.
- Because of `@numthreads(8, 8, 1)`, the `dispatch` in the manifest is `extent`. The host calculates the group counts from the width and the height
  instead of the ray count. If the image size is not a multiple of 8, some threads are outside the image. The kernel therefore compares `dtid` with
  the size at the very beginning and returns early for these threads.

If you have a device that supports Vulkan and ray queries, you can render Sponza with this kernel. Build `yiri_bench` on a machine with the Vulkan
SDK, and then run `scripts/view-sponza.sh` (on Windows, `scripts/view-sponza.ps1`). This writes `build/bench/view_primary.bmp`. The first run
downloads the scene files with `curl`.

## Same algorithm, different schedules

Numbers 6 to 8 are path tracers with the same body. The body of the kernel says only what a single ray does. An annotation determines how the work is
split up on the GPU.

### megakernel-path.yiri

The bounce loop traces up to four rays. On a miss, the kernel adds the color of the sky and ends the loop with `break`. On a hit, it multiplies
`throughput` by the color of the surface and sets the origin and the direction of the next ray. There is no schedule annotation, so the whole loop is
one shader.

### wavefront-fused.yiri

This file adds one line to the kernel.

```yiri
// ...
@wavefront(queue: "hits", sort: "none")
```

The compiler splits the kernel into three stages: `init`, `bounce` and `resolve`. `bounce` handles the ray and the shading of one bounce, and the host
dispatches it four times. Values that a later stage uses are passed on in buffers that the compiler generates.

### wavefront-sort.yiri

This file turns on sorting and says what to sort by.

```yiri
// ...
@wavefront(queue: "hits", sort: "material")
// ...
let h = q.committed_hit();
@sort_key let mat = material_ids[h.primitive];
```

There are now nine stages. Each bounce traces the rays, puts only the hits into the queue, sorts them by `mat` and then shades them. After sorting,
hits with the same material are next to each other, so the threads of a wave (subgroup in Vulkan) mostly run the same code. `@sort_key` goes on the
`let` directly after `committed_hit()`, and the value must be a `uint`.

There are 8 sort buckets by default. The key modulo the number of buckets selects the bucket. If you have more materials, state the number, as in
`sort_buckets: 32`. The limit is 1024, or 255 with `--target dxil`.

| | megakernel-path | wavefront-fused | wavefront-sort |
|---|---|---|---|
| Stages | 1 | 3 | 9 |
| Dispatches per frame | 1 | 6 | 19 |
| Buffers that the compiler generates | None | Ray state | Ray state, two queues, queue header, indirect arguments |

In wavefront-sort, a bounce takes four dispatches. The other three stages of a bounce have little or nothing to do in this kernel, and the manifest
tells the host when to leave them out.

Which one is faster depends on the cost of shading and on the scene. On the device used for the measurements (AMD RX 9070 XT), the megakernel was
faster when shading was as cheap as in these examples, and the version with sorting was faster when the cost differed a lot between materials. The
measurements are in the [README](../README.md). To compare the two schedules without changing the source, use `--schedule megakernel`, which ignores
`@wavefront`.

```bash
./build/yiric examples/wavefront-sort.yiri -o out/wf
./build/yiric examples/wavefront-sort.yiri --schedule megakernel -o out/wf_mega
./build/yiri list out/wf.yiri.json
./build/yiri plan out/wf.yiri.json --rays 2073600
```

`list` prints the stages, and `plan` prints the allocation sizes and the dispatch order. If you compile the three kernels of this section with
`--schedule megakernel`, you get the same SPIR-V, byte for byte.

## Other language features

### sample-texture.yiri

This is a compute kernel without rays and without an acceleration structure. It reads a `texture2d<float4>` with a `sampler` and writes to an 8×8
`rwtexture2d<float4>`. The `for`, which runs only once, and the `continue` in it are there to show the syntax.

### arrays.yiri

This is a horizontal five-tap blur filter. The weights are a table in the module constant `B3`, and the taps that were read are kept in the local
array `taps`. The index of an array or a vector can be a variable. An index that is out of range refers to the last element. A constant index that is
out of range is a compile error.

Texture coordinates are not clamped automatically. The kernel therefore gets the size of the image with `src.size()` and limits the coordinates with
`clamp`. At the left and right edges, it reads the outermost texel repeatedly. Threads outside the image return at the very beginning of the kernel.

### uniform.yiri

`@uniform` states that a value is the same in all threads. If it is not, the compiler warns. If you change `64u` in the example to `dtid.y + 64u`, you
get ``warning: `@uniform` binding has a varying initializer``.

### wave.yiri

`wave_lane()` is the index of a thread within its wave, and `wave_active_sum(1u)` is the number of threads in the same wave that are running together
at that point. The device determines the size of a wave, so the result differs from device to device.

## Benchmark kernels

`bench/kernels/` contains the kernels that `yiri_bench` measures. `path_trace_wavefront.yiri` does the same computation as `wavefront-sort.yiri`, and
`path_trace_nosort.yiri` the same as `wavefront-fused.yiri`. In `path_trace_heavy.yiri`, the cost of shading differs from material to material, and
the host controls this cost with a buffer.
