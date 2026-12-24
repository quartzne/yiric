# Host contract

This document describes what an engine has to do to run a kernel from the shaders and the manifest (`*.yiri.json`) that `yiric` writes: how large the
buffers are, what to bind to which slot, in what order to dispatch, and where the barriers go. It is written for engine programmers who know Vulkan or
D3D12. [Language reference](language.md) describes how to write kernels, and [Command-line tools](cli.md) how to compile them.

There are three ways to do this, and the same rules apply to all of them:

- Read the JSON yourself and record the commands as this document describes.
- Read it with the C++ library `yiri::manifest`, and use your engine's RHI to carry out the allocations and dispatches that `yiri::plan_kernel`
  computes. This library calls no GPU API.
- Link a reference runtime, `yiri::runtime_vk` (Vulkan) or `yiri::runtime_dx12` (D3D12).

## The files you get

```text
yiric kernel.yiri -o out/k                  # out/k.yiri.json, out/k.<entry>.spv
yiric kernel.yiri --target dxil -o out/k    # out/k.yiri.json, out/k.<entry>.dxil
```

There is one shader file per stage, and `<entry>` is `stages[].entry` in the manifest. Both targets write the same manifest. The entry point in the
SPIR-V module is also called `<entry>`. With `--spirv-entry-main`, the names inside all modules become `main`, but the file names and the manifest
stay the same.

### What to ship

Compile the kernels when you build your game, and ship only the results. The game does not need the compiler.

| File | In the game? |
|---|---|
| The manifest and the shaders that it names (`.spv` or `.dxil`) | Yes |
| `yiri::manifest`, `yiri::runtime_vk`, `yiri::runtime_dx12` | They are static libraries. If you link one, it becomes part of your executable, so there is no DLL to add |
| `yiric` and `dxc` | No |

The exception is a game that compiles kernels itself. Support for mods and reloading a shader while the game runs are examples. In that case, ship
`yiric` too. It is a single file and needs no installation. `dxc` is needed only for `--target dxil`.

The shaders and the manifest need no license notice, except for shaders compiled from the denoiser
([`lib/yiri-Denoiser`](../../lib/yiri-Denoiser/README.md)). If your program contains such shaders, one of these libraries or `yiric`, include the text
of [`LICENSE`](../../LICENSE) with it. If you ship `yiric`, include
[`NOTICE.md`](../../NOTICE.md) as well.

## What to do

Do this once, when you load a kernel:

1. Read the manifest and check it as described in [What to check when reading](#what-to-check-when-reading).
2. Create a Vulkan pipeline layout or a D3D12 root signature from `bindings`. All stages of a kernel use the same one.
3. For each stage, create a compute pipeline from its shader file.
4. Create the buffers with `"generated": true`. The ray count determines their size.

Do this in every frame:

1. Find your engine's resources by the kernel's `resource` names, and bind them to the slots.
2. Dispatch the stages in the [prescribed order](#order), and insert a barrier between consecutive stages.
3. Insert a barrier before the work that reads the result.

## What the device must support

If you give the driver a shader that uses a feature the device does not have, you get an error that says little about the cause, or the program
crashes. An engine that does the dispatching itself has to check the following first. The reference runtimes check it themselves: they refuse such a
kernel and name the missing feature. The Vulkan runtime also refuses a thread group that exceeds the `maxComputeWorkGroupSize` or the
`maxComputeWorkGroupInvocations` of the device.

### Vulkan

The modules are always SPIR-V 1.6, so you need a Vulkan 1.3 device and an `apiVersion` of 1.3 or later. Of the other features, you only have to enable
the ones that the kernel uses. The `OpCapability` instructions of a module show which ones it needs.

| What the kernel uses | `OpCapability` | What it needs |
|---|---|---|
| Ray queries | `RayQueryKHR`. In many kernels also `RayTraversalPrimitiveCullingKHR`, which the feature `rayQuery` covers too | `rayQuery` of `VK_KHR_ray_query`, `accelerationStructure` of `VK_KHR_acceleration_structure` |
| `@wavefront(sort: "material")` | `GroupNonUniform`, `GroupNonUniformBallot`. Not present if you compile with `--wave-queue parity` | Basic and ballot subgroup operations in compute shaders |
| `wave_lane`, `wave_active_sum` | `GroupNonUniform`, `GroupNonUniformArithmetic` | Basic and arithmetic subgroup operations |
| `half` | `Float16`. In a buffer also `StorageBuffer16BitAccess` or `UniformAndStorageBuffer16BitAccess` | `shaderFloat16` and the 16-bit storage feature with the same name |
| Textures with a storage format | `StorageImageExtendedFormats`. Not present for `r32_float`, `r32_uint`, `rgba32_float`, `rgba16_float`, `rgba8_unorm`, `rgba8_snorm` | `shaderStorageImageExtendedFormats` |
| `rwtexture2d`, `rwtexture3d` without a storage format | `StorageImageReadWithoutFormat` for reading, `StorageImageWriteWithoutFormat` for writing. If you assign to a single component, both are present | `shaderStorageImageReadWithoutFormat`, `shaderStorageImageWriteWithoutFormat`. On Vulkan 1.3, you do not need these features if the format of the bound image supports `VK_FORMAT_FEATURE_2_STORAGE_READ_WITHOUT_FORMAT_BIT` and `VK_FORMAT_FEATURE_2_STORAGE_WRITE_WITHOUT_FORMAT_BIT` |

A kernel that sorts needs up to 13 storage buffers besides your own, for the [buffers that the compiler generates](#generated-buffers). Each pipeline
layout contains all bindings of the kernel, so compare the number of its storage buffers with `maxPerStageDescriptorStorageBuffers`. The compiler does
not check it.

### D3D12

The DXIL uses the `cs_6_5` profile. Ray queries need raytracing tier 1.1, `sort: "material"` and `wave_*` need `WaveOps`, and `half` needs
`Native16BitShaderOpsSupported`. If you compile with `--wave-queue parity`, `sort: "material"` also runs without `WaveOps`. The DXIL contains no root
signature, so the host has to create one.

## Fields of the manifest

The machine-readable schema is [`schema/yiri-manifest-v1.schema.json`](../../schema/yiri-manifest-v1.schema.json). In later versions, the meaning of a
field does not change, but fields may be added. Ignore fields that you do not know. The schema file allows unknown fields too, so if your engine's loader
validates with this file, it does not fail on a field that was added later.

### Root

| Field | Value | Meaning |
|---|---|---|
| `schema` | `1` | Version of the manifest. If it is not 1, do not read the file |
| `kernels` | Array | The kernels, in the order in which the source file declares them |

### `kernels[]`

| Field | Value | Present | Meaning |
|---|---|---|---|
| `name` | String | Always | Name of the kernel function |
| `schedule` | `"megakernel"`, `"wavefront"` | Always | The schedule that the kernel was compiled for |
| `numthreads` | Three integers | Always | `@numthreads` of the kernel. Used to compute the group count |
| `stages` | Array | Always | The stages to dispatch |
| `bindings` | Array | Always | The resources that this kernel uses, and the buffers that the compiler has generated |
| `bounces` | Integer of 1 or more | For wavefront kernels | How many times to repeat the `per_bounce` stages |
| `sort` | `"material"`, `"none"` | For wavefront kernels | Whether the hits are sorted |
| `fused` | `true` | When `sort` is `"none"` | Tracing and shading happen in one stage |
| `sort_buckets` | 1 to 1024. With `--target hlsl` and `dxil`, at most 255 | When `sort` is `"material"` | Number of sort buckets. `stride` already accounts for them, so you do not have to compute a buffer size from this |
| `capacity` | Integer of 1 or more | When the kernel has `@wavefront(capacity: …)` | Element count of the queue buffers |
| `queue` | String | For wavefront kernels | Name of the queue. Not used for dispatching |

### `stages[]`

| Field | Value | Meaning |
|---|---|---|
| `entry` | String | The middle part of the shader file name, and the name of the SPIR-V entry point |
| `dispatch` | `"rays"`, `"extent"`, `"queue"`, `"single"` | How to determine the group count. See [Group count](#group-count) |
| `per_bounce` | Boolean | If `true`, the stage is dispatched in every bounce |
| `rounds` | Integer of 0 or more. Optional, only on `per_bounce` stages | The stage has work only in this many bounces, counted from the first. You may leave it out of all later ones. With 0, it never has work. Without the field, it has work in every bounce. See [Order](#order) |

### `bindings[]`

| Field | Value | Present | Meaning |
|---|---|---|---|
| `slot` | Integer | Always | The binding number on Vulkan and the register number on D3D12 |
| `name` | String | Always | The `resource` name in the kernel. The names of buffers that the compiler has generated start with `yiri_` |
| `kind` | See the tables below | Always | The kind of resource |
| `generated` | Boolean | Always | `true` for a buffer that the host creates, `false` for a resource that the engine fills in by name |
| `stride` | Integer (bytes) | For `buffer`, `constant`, `push`. Not present if the element contains `half` or `ray` | For `buffer` the stride of the elements, for `constant` and `push` the size of the whole block |
| `domain` | `"rays"`, `"queue"`, `"single"`, `"indirect"` | When `generated` is `true` | How to determine the element count. See [Generated buffers](#generated-buffers) |
| `format` | Name of a format | When the kernel gives a storage format for the texture | The bound image must have this format |

### What to check when reading

`yiri::Manifest::from_json` and `yiri validate` refuse a manifest that breaks one of these rules. An engine that reads the JSON itself has to check
the same things:

- `schema` is 1, and `numthreads` consists of three integers of 1 or more. `capacity` is 1 or more, and `sort_buckets` is 1 to 1024.
- A megakernel has one stage. A kernel with `sort: "none"` has `fused: true` and three stages. A kernel with `sort: "material"` has nine stages and a
  binding with `domain: "indirect"`.
- Within a kernel, no two bindings have the same `slot`. Gaps in the numbers are normal.
- A binding with `generated: true` has a `stride` of 1 or more and a `domain`.
- `rounds`, if present, is an integer of 0 or more.
- There is at most one binding with `kind: "push"`, and its `stride` is a multiple of 4 from 4 to 128.
- An unknown value of `schedule`, `sort`, `dispatch`, `kind`, `domain` or `format` counts as an error.

## Bindings

### Slots

The slot is the position of the `resource` declaration in the source file, counted from 0. A resource that a kernel does not use does not appear in
the `bindings` of that kernel, but the numbers of the others do not change. There can therefore be gaps, as in `1, 3, 6`. Use `slot`, not the position
in `bindings`. The buffers that the compiler generates get the numbers after all resources in the file.

All stages use the same numbers. The shader of a stage declares only the ones that it uses, so you can create one layout from all `bindings` and use
it for all pipelines.

Binding the same part of a buffer to two slots and writing through one of them is undefined. The shader declares that the slots are different buffers,
and the driver relies on this when it reorders reads and writes. If both slots are only read, they may share the same part.

### Vulkan

Everything is in descriptor set 0, and the binding number is `slot`. The descriptor count is 1, and the stage flag is `VK_SHADER_STAGE_COMPUTE_BIT`.

| `kind` | Descriptor type | What the engine provides |
|---|---|---|
| `accel` | `ACCELERATION_STRUCTURE_KHR` | The TLAS |
| `buffer` | `STORAGE_BUFFER` | A buffer created with `VK_BUFFER_USAGE_STORAGE_BUFFER_BIT` |
| `constant` | `UNIFORM_BUFFER` | A buffer created with `VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT` |
| `texture2d`, `texture3d` | `SAMPLED_IMAGE` | A view, and the layout that the image is in at the time of the dispatch |
| `rwtexture2d`, `rwtexture3d` | `STORAGE_IMAGE` | A view. The layout is `GENERAL` |
| `sampler` | `SAMPLER` | A sampler |
| `push` | None | Push constants. Do not create a binding with this number in set 0 |

### D3D12

The register number is `slot`, and the space is 0. The kind determines the letter. The numbers continue across the letters, so you get registers such
as `t0`, `b1`, `u2`.

| `kind` | Register | View |
|---|---|---|
| `accel` | `t` | SRV, `RAYTRACING_ACCELERATION_STRUCTURE`. `Location` is the GPU address of the TLAS |
| `texture2d`, `texture3d` | `t` | SRV, `TEXTURE2D` or `TEXTURE3D` |
| `buffer` | `u` | UAV of a structured buffer. `StructureByteStride` is the `stride` in the manifest, `NumElements` is the element count |
| `rwtexture2d`, `rwtexture3d` | `u` | UAV, `TEXTURE2D` or `TEXTURE3D` |
| `constant` | `b` | CBV. The size is `stride`, rounded up to a multiple of 256 |
| `push` | `b` | Root constants (`32BIT_CONSTANTS`), `stride / 4` of them |
| `sampler` | `s` | Sampler |

A `buffer<T>` is a UAV even if the kernel only reads it. Create the buffer with `D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS` and keep it in the
`UNORDERED_ACCESS` state. A buffer in an upload heap cannot leave the `GENERIC_READ` state, so you cannot bind it to a `buffer<T>`.

## Buffer sizes

### Element layout and `stride`

The elements of a `buffer<T>` are laid out as std430, and `stride` is their array stride. The engine allocates `element count × stride` bytes and
places the fields of its C++ struct where the rules below put them. Both targets have the same layout.

| Type | Size | Alignment |
|---|---:|---:|
| `bool`, `int`, `uint`, `float` | 4 | 4 |
| 2-component vector | 8 | 8 |
| 3-component vector | 12 | 16 |
| 4-component vector | 16 | 16 |
| `float3x3` | 48 | 16 |
| `float4x4` | 64 | 16 |
| `hit` | 24 | 8 |
| `T[N]` | Stride of `T` × `N` | Alignment of `T` |
| Struct | The fields one after the other, each at its own alignment, with the end rounded up to the alignment of the struct | The largest alignment among the fields |

The stride is the size, rounded up to the alignment. So the `stride` of a `buffer<float3>` is 16, not 12. A `bool` is a 4-byte integer that holds 0
or 1.

```yiri
struct Light {
    pos: float3,
    power: float,
    color: float3,
}
```

The `stride` of this struct is 32. In C++, you write it like this:

```cpp
struct Light {
  float pos[3];
  float power;
  float color[3];
  float pad;
};
static_assert(sizeof(Light) == 32);
```

If `T` contains `half` or `ray`, the manifest gives no `stride`. In this case, compute it by the rules above, with a size and an alignment of 2 for
`half`, and a size of 32 and an alignment of 16 for `ray`. The stride of a `buffer<half>` is 2.

A `constant<T>` is laid out as std140, and `stride` is the number of bytes of the whole block. There are two differences from the rules above. The
size and the alignment of nested structs and of `hit` are rounded up to a multiple of 16, and so is the end of the block. In a block, a `hit`
therefore takes 32 bytes, and a struct with a single `float` takes 16 bytes. A constant buffer cannot contain arrays.

`--target hlsl` and `--target dxil` refuse a resource that the kernel uses if HLSL places it differently from the manifest. The places are compared
field by field.

- `buffer<T>`: when `T` is a 3-component vector (its stride in HLSL is 12 bytes), or when `T` contains a `float3x3` (HLSL places its columns 12 bytes
  apart). You do not have to care about gaps in a struct, because the compiler fills them.
- `constant<T>`: when a field is in a different place. HLSL puts each field directly after the previous one. It moves a field to the next multiple of
  16 bytes only if the field would cross that boundary, or if it is a struct or a matrix. Examples are a `float3` directly after a `uint`, and a
  `float` after a struct that does not fill its last 16 bytes. Add fields that fill the gap, or put the large fields first.

### Generated buffers

The compiler declares the buffers with `"generated": true`, and the host allocates them. The size is `element count × stride`, and `domain` determines the element count.

| `domain` | Element count | Contents |
|---|---|---|
| `rays` | Ray count | The ray state that is passed from stage to stage. Usually in several buffers |
| `queue` | `capacity`, or the ray count if there is none. If the frame [runs in parts](#running-a-frame-in-parts), the ray count of one part is enough | The work items of the hits, and the same items sorted |
| `single` | 1 | The length of the queue and the counters of the sort |
| `indirect` | 3 | The group count `x`, `y`, `z` of the indirect dispatches |

- The names, the number and the `stride` of these buffers differ from kernel to kernel and from version to version. There can be several with
  `domain: "rays"`, because the compiler divides the ray state into buffers of values that are used together. You do not need to know how many there
  are: go through the `bindings`, allocate each generated buffer and bind it to its `slot`.
- GPU-only memory is enough. The host never has to read or write these buffers. Their contents belong to the compiler, with one exception: the first
  `uint` of the buffer `yiri_<kernel>_header` is the number of items in the queue of the current bounce, from the end of `prepare_dispatch` on. You
  can read it to see how many hits a bounce had.
- On Vulkan, the buffer whose `domain` is `indirect` also needs `VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT`.
- If `capacity` is smaller than the ray count, do not dispatch. If the frame runs in parts, what counts is the ray count of one part. The shaders do
  not check whether the queue overflows. In a kernel that has no buffer whose `domain` is `queue`, `capacity` has no effect, and `yiri::plan_kernel`
  does not look at it either.

### The range to bind

The range of the descriptor (`range` on Vulkan, `NumElements` on D3D12) must match `element count × stride` exactly. This is also true when you use a
part of a large buffer, or bind a buffer that is larger than needed. In the kernel, `buf.len()` is the number of bound bytes divided by `stride`, and
wavefront stages get the ray count from the length of a buffer with ray state. If the ranges of the `rays` buffers are larger than the ray count, the
extra threads of the last group run as rays too. If they are smaller, the last rays are missing, without an error.

A buffer without elements, such as the light list of a scene without lights, must have a `len()` of 0. However, neither API can bind a range of
length 0. On D3D12, bind a UAV that was created without a resource (a null UAV). On Vulkan, enable `nullDescriptor` of `VK_EXT_robustness2` and bind
`VK_NULL_HANDLE`. If you cannot use this feature, pass the element count separately, as a constant.

On Vulkan, a driver may count the bound range in units of 4 bytes, rounded up. On the AMD Radeon RX 9070 XT, the `len()` of a `buffer<half>` with one
element is 2, not 1. If the element count of a `buffer<half>` can be odd, pass that count as a constant too.

### Lifetime of the generated buffers

The contents of the generated buffers are used only from the first stage to the last. Nothing from the previous frame has an effect, so you do not
have to fill the buffers with 0. After the last stage has finished, you can use the same memory for something else.

Two frames that use the same generated buffers must not overlap on the GPU. If you record them one after the other on one GPU queue, with a barrier
between them, one set of buffers is enough. If they overlap on different GPU queues, keep one set for each queue.

## Textures and samplers

`kind` tells you the dimension. Bind a 2D view to a `texture2d` or `rwtexture2d`, and a 3D view to a `texture3d` or `rwtexture3d`. Kernels read only
mip 0. `.sample` filters with the sampler at LOD 0, and `.load` reads a texel of mip 0 as it is.

If there is a `format`, the image must have exactly that format. If there is none, the engine chooses a format of the same class (floating-point,
`int`, `uint`) as the type that the kernel reads and writes.

| `format` | Vulkan (`VK_FORMAT_`) | DXGI (`DXGI_FORMAT_`) | Type in the kernel |
|---|---|---|---|
| `r8_unorm` | `R8_UNORM` | `R8_UNORM` | `float` |
| `r8_uint` | `R8_UINT` | `R8_UINT` | `uint` |
| `rg8_unorm` | `R8G8_UNORM` | `R8G8_UNORM` | `float2` |
| `rgba8_unorm` | `R8G8B8A8_UNORM` | `R8G8B8A8_UNORM` | `float4` |
| `rgba8_snorm` | `R8G8B8A8_SNORM` | `R8G8B8A8_SNORM` | `float4` |
| `r16_float` | `R16_SFLOAT` | `R16_FLOAT` | `float` |
| `r16_unorm` | `R16_UNORM` | `R16_UNORM` | `float` |
| `r16_uint` | `R16_UINT` | `R16_UINT` | `uint` |
| `rg16_float` | `R16G16_SFLOAT` | `R16G16_FLOAT` | `float2` |
| `rgba16_float` | `R16G16B16A16_SFLOAT` | `R16G16B16A16_FLOAT` | `float4` |
| `rgba16_unorm` | `R16G16B16A16_UNORM` | `R16G16B16A16_UNORM` | `float4` |
| `rgba16_snorm` | `R16G16B16A16_SNORM` | `R16G16B16A16_SNORM` | `float4` |
| `r32_float` | `R32_SFLOAT` | `R32_FLOAT` | `float` |
| `r32_uint` | `R32_UINT` | `R32_UINT` | `uint` |
| `rg32_float` | `R32G32_SFLOAT` | `R32G32_FLOAT` | `float2` |
| `rgba32_float` | `R32G32B32A32_SFLOAT` | `R32G32B32A32_FLOAT` | `float4` |
| `rgb10a2_unorm` | `A2B10G10R10_UNORM_PACK32` | `R10G10B10A2_UNORM` | `float4` |

On D3D12, if a kernel reads a `rwtexture2d` or `rwtexture3d`, some formats require device support for `TypedUAVLoadAdditionalFormats`.

## Dispatches

### Order

```text
first stage                            # per_bounce: false
repeat bounces times:
    all stages with per_bounce: true    # in the order listed in stages
last stage                             # per_bounce: false
```

**Stages without work.** If a stage has `rounds`, you may leave it out of every bounce whose number, counted from 0, is `rounds` or more, together
with the barrier after it. This only saves time. If your host does not know the field and runs every stage, the result is the same, because the shader
then changes nothing. `yiri::plan_kernel` and both reference runtimes leave these stages out. In most kernels with `sort: "material"`, `queue_reset` has
`rounds: 1`, and `sort_count` and `sort_offsets` have `rounds: 0`, so a bounce takes four dispatches instead of seven. Kernels with a very large ray
state use all seven and have no `rounds`.

For a megakernel, you dispatch its single stage once, and that is all.

The stages do not test the condition of the bounce loop again. The host decides how many times to repeat them, and `bounces` is the number that is
written in the kernel. Run at least one bounce, because the code before the loop can be part of the first one. If you run fewer than `bounces`, the
paths are cut off that much earlier, and the result differs from that of the megakernel. You do not have to check whether all rays have ended early.
The threads of finished rays return at once, and if the queue is empty, the group count of the indirect dispatches is 0.

### Group count

| `dispatch` | x | y | z |
|---|---|---|---|
| `rays` | `ceil(ray count / numthreads[0])` | 1 | 1 |
| `extent` | `ceil(width / numthreads[0])` | `ceil(height / numthreads[1])` | 1 |
| `single` | 1 | 1 | 1 |
| `queue` | Read from the buffer whose `domain` is `indirect` | | |

`extent` occurs only for a megakernel whose `numthreads` has a y or z greater than 1. The dispatches of a wavefront kernel are one-dimensional, and
the y and z of its `numthreads` are 1. All other megakernels use `rays`.

If the ray count is not a multiple of `numthreads[0]`, the last group has extra threads. Wavefront stages filter them out with the length of a buffer
with ray state. In a megakernel, the kernel has to do this itself. If the kernel has no test like `if i >= dst.len() { return; }`, make the ray count
a multiple, or allocate the buffers with the rounded-up size. The same applies to the width and the height for `extent`.

The group count of a dispatch is limited. On D3D12, the limit is 65,535 for each dimension. On Vulkan, it is the `maxComputeWorkGroupCount` of the
device, which is at least 65,535. With `@numthreads(64, 1, 1)`, one dispatch can have up to 4,194,240 rays. To run 3840×2160 (8,294,400 rays) in one
dispatch, the `@numthreads` in the kernel has to be `(128, 1, 1)` or more.

### Indirect dispatch

Only the GPU knows the group count of the `queue` stages. In every bounce, the `prepare_dispatch` stage computes the group count from the length of
the queue and writes it as three `uint` (x, y, z) into the first 12 bytes of the buffer whose `domain` is `indirect`. The host does not read these
values.

- On Vulkan, call `vkCmdDispatchIndirect` with offset 0.
- On D3D12, create a command signature with one `D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH` argument and a `ByteStride` of 12, and call `ExecuteIndirect`
  with a maximum count of 1 and offset 0.

### Running a frame in parts

If the ray state and the queue are larger than the last-level cache of the GPU, every stage has to fetch them from memory again. In that case it can
be faster to run a wavefront frame in parts: the whole order, from the first stage to the last, once for each part of the rays, with a barrier between
the parts as between two stages. Neither the shaders nor the manifest change.

The result is the same, unless a ray reads what another ray writes in the same frame. A kernel that reads such an element before the bounce loop can
give another result, because the first part has finished before the next one starts. The megakernel does not define that order either.

Every part adds dispatches, so a frame that fits into the cache gets slower: `path_trace` with 262,144 rays took 25% longer in two parts (AMD Radeon
RX 9070 XT). Measure both.

**Planning.** Set `HostRequest::part_rays` to the number of rays in a part. It is rounded up to whole thread groups. The `sequence` of the plan then
contains all parts one after the other. Each `rays` dispatch has its first group in `base_x` and the group count of its part in `groups_x`. The other
dispatches do not change. The buffers with `domain: "queue"` are only as large as one part, unless the kernel has a `capacity`. All parts together may
have at most 1,048,576 dispatches. With 0, the default, the frame runs in one piece. Do not set `part_rays` for a host that cannot start a dispatch at
`base_x`: without `base_x`, every part would run the first rays again.

`yiri::part_rays_for_cache(kernel, ray_count, cache_bytes)` suggests a size. It returns 0 if the frame should run in one piece: for a megakernel, for
a frame that is less than twice as large as the cache, and for a cache that does not hold 65,536 rays. Neither Vulkan nor D3D12 tells you the size of
the cache. The RX 9070 XT has 64 MB.

**Vulkan.** Create the pipelines of the `rays` stages with `VK_PIPELINE_CREATE_DISPATCH_BASE_BIT`, and record these stages with
`vkCmdDispatchBase(cmd, base_x, 0, 0, groups_x, 1, 1)`. The device's limit for the group count applies to `base_x + groups_x`, so parts do not raise
the number of rays that a frame can have. The reference runtime does all this if you set `HostResources::part_rays`.

**D3D12.** A dispatch always starts at group 0. Give the kernel the number of the first ray as a push constant instead. This also works on Vulkan.

```yiri
// ...
struct Part {
    first: uint,
}

resource part: push<Part>;
// ...
    let idx = id.x + part.first;
    if idx >= origins.len() { return; }
// ...
```

Build the kernel for the ray count of one part. Then append `frame_sequence(set, push)` once for each part, each time with another `first`, and record
the result as one sequence. The `return` is for the last part, which can be shorter than the others. All generated buffers are then only as large as
one part.

## Barriers

The manifest does not say which buffers a stage reads and writes. Insert the barriers as if every stage read and wrote all buffers.

### Between stages

Insert one barrier between every two consecutive dispatches, including the place where one bounce ends and the next one begins.

- Vulkan: one memory barrier. The source is `SHADER_WRITE` in the `COMPUTE_SHADER` pipeline stage, and the destination is `SHADER_READ`,
  `SHADER_WRITE` and `INDIRECT_COMMAND_READ` in the `COMPUTE_SHADER` and `DRAW_INDIRECT` pipeline stages. If you leave out `DRAW_INDIRECT`, the
  indirect dispatch reads a stale group count.
- D3D12: one UAV barrier that names no resource. In addition, transition the buffer with the indirect arguments from `UNORDERED_ACCESS` to
  `INDIRECT_ARGUMENT` directly before `ExecuteIndirect`, and back again directly after it. Barriers that stand at the same place cost less time if you
  pass them to one call of `ResourceBarrier`.

### Before and after the frame

Before the first stage, there must be a barrier for the work that produced what the kernel reads, such as an uploaded buffer, a texture that an
earlier pass has written, or a newly built TLAS. On Vulkan, the barrier for the TLAS goes between the write of the acceleration structure build and
`ACCELERATION_STRUCTURE_READ` in the `COMPUTE_SHADER` pipeline stage.

After the last stage, insert a barrier for the work that reads the result. If another frame or another kernel that uses the same generated buffers
follows, insert the same barrier as between stages before it.

If one kernel uses a texture as `texture2d` and another one uses it as `rwtexture2d`, the engine changes the layout or the state in between. On
Vulkan, you can also keep the texture in the `GENERAL` layout for both. On D3D12, you need a transition between `UNORDERED_ACCESS` and
`NON_PIXEL_SHADER_RESOURCE`.

## Constants set per dispatch

The `push<T>` resource of a kernel holds a few constants that you can change with every dispatch. In the manifest, it is one binding with
`kind: "push"`.

```json
{ "slot": 0, "name": "params", "kind": "push", "stride": 48, "generated": false }
```

`stride` is the size of the block in bytes. It is a multiple of 4 and not larger than 128. The fields are laid out by the std430 rules in
[Element layout and `stride`](#element-layout-and-stride). The block takes a slot number, but it is not a descriptor.

- Vulkan: add one push constant range with offset 0, size `stride` and `VK_SHADER_STAGE_COMPUTE_BIT` to the pipeline layout, and set the constants
  with `vkCmdPushConstants`.
- D3D12: add one `32BIT_CONSTANTS` parameter to the root signature (`ShaderRegister` is `slot`, `Num32BitValues` is `stride / 4`), and set the
  constants with `SetComputeRoot32BitConstants`.

For a wavefront kernel, set the same bytes for all stages of a frame, because the places where the kernel reads the constants end up in several
stages. If you give each [part of a frame](#running-a-frame-in-parts) its own constants, set the same bytes for all stages of that part. In the same
way, the content of a `constant` buffer must not change between the first stage and the last. On D3D12, if you change to another root signature, the
root arguments that you have set before are no longer valid, so set the constants again as well.

## Dispatching again with different resources

A pipeline is not tied to resources. For a ping-pong, where one pass reads A and writes B and the next pass reads B and writes A, compile the kernel
once, create two descriptor sets (descriptor tables on D3D12) and bind them in turn. Between the sets, change only the resources with
`generated: false`, and bind the same generated buffers in both. Between the two passes, insert the same barrier as between stages.

## `yiri::plan_kernel`

`yiri::plan_kernel` takes a kernel of the manifest and the ray count, and returns the allocation sizes and the list of dispatches. It only does the
calculation. The engine does the allocation and the recording.

### CMake package

The library package from the [releases page](https://github.com/quartzne/yiric/releases) (`yiri-lib-v<N>-…`, where `<N>` is the number of
the version) contains the CMake package `yiri` with the headers, the static libraries and all targets of its system. Unpack it wherever you like.

| Library package | Built with |
|---|---|
| Windows, x64 | Visual Studio 2022, with the runtime libraries `/MD` (Release) and `/MDd` (Debug) |
| Linux, x64 | GCC 11 on Ubuntu 22.04, as position-independent code, so the libraries can also go into a shared library |

If you use another compiler or other runtime libraries, build yiri from source. You get the same CMake package:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
cmake --install build --config Release --prefix "$PWD/inst"
```

In the project that uses it, set `CMAKE_PREFIX_PATH` to the folder where you have unpacked or installed it, and link like this:

```cmake
cmake_minimum_required(VERSION 3.20)
project(print_plan LANGUAGES CXX)

find_package(yiri CONFIG REQUIRED)

add_executable(print_plan print_plan.cpp)
target_link_libraries(print_plan PRIVATE yiri::manifest)
```

The headers need C++20, but you do not have to set it: `yiri::manifest` and the runtimes export the compile feature `cxx_std_20`, so CMake sets it for
every target that links to them.

| Target | Header | When it is included |
|---|---|---|
| `yiri::manifest` | `yiri/manifest.hpp` | Always |
| `yiri::runtime_vk` | `yiri/runtime_vk.hpp` | When yiri was built with `YIRI_BUILD_RUNTIME=ON` (default) on a machine with the Vulkan SDK |
| `yiri::runtime_dx12` | `yiri/runtime_dx12.hpp` | When yiri was built with `YIRI_BUILD_RUNTIME=ON` on Windows |

- All libraries are static. With Visual Studio, yiri and the engine must be built in the same configuration (Release, Debug), or they do not link.
  The library package for Windows has both, and CMake chooses the right one. If you build from source, you can install both into the same folder.
- Only `yiri::runtime_vk` needs Vulkan. If Vulkan is not found, the package is still found and you can use `yiri::manifest`.
- If your project needs a certain target, ask for it, as in `find_package(yiri CONFIG REQUIRED COMPONENTS runtime_vk)`. The names are `manifest`,
  `runtime_vk` and `runtime_dx12`. If the target is missing, `find_package` fails and gives the reason.
- If you give a version, as in `find_package(yiri 1 …)`, CMake accepts a package of that version and of every later one.

Two projects use this package: [`samples/render`](../../samples/render/README.md), which runs a kernel and writes a picture, and
[`samples/host-plan`](../../samples/host-plan), which only reads a manifest.

### Program

This program prints the plan for a 1920×1080 image, for every kernel in the manifest.

```cpp
#include <yiri/manifest.hpp>

#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  std::ifstream file(argv[1], std::ios::binary);
  std::ostringstream text;
  text << file.rdbuf();

  yiri::Manifest manifest;
  std::string err;
  if (!yiri::Manifest::from_json(text.str(), manifest, err)) {
    std::cerr << argv[1] << ": " << err << "\n";
    return 1;
  }

  yiri::HostRequest request;
  request.ray_count = 1920 * 1080;
  request.width = 1920;
  request.height = 1080;

  for (const yiri::KernelManifest& kernel : manifest.kernels) {
    yiri::HostPlan plan;
    if (!yiri::plan_kernel(kernel, request, plan, err)) {
      std::cerr << kernel.name << ": " << err << "\n";
      return 1;
    }
    for (const yiri::PlannedBuffer& b : plan.buffers) {
      if (!b.generated) continue;
      std::cout << "allocate slot " << b.slot << " " << b.name << ": " << b.count << " * "
                << *b.stride << " = " << b.bytes << " bytes\n";
    }
    for (const yiri::PlannedDispatch& d : plan.sequence) {
      std::cout << "dispatch " << d.entry;
      if (d.indirect) std::cout << " indirect\n";
      else std::cout << " " << d.groups_x << " " << d.groups_y << " " << d.groups_z << "\n";
    }
  }
}
```

### Input and output

The engine fills in `HostRequest`.

| Field | Meaning |
|---|---|
| `ray_count` | Ray count. Used for `rays` and `queue` stages |
| `width`, `height` | Image size. Used for an `extent` stage |
| `bounces` | Number of bounces to run. If it is 0, `bounces` of the manifest is used. If the plan has more than 1,048,576 dispatches, it fails |
| `part_rays` | Number of rays in a part, if a wavefront frame should [run in parts](#running-a-frame-in-parts). With 0, it runs in one piece. A megakernel ignores it |

`HostPlan` is the result.

| Field | Meaning |
|---|---|
| `kernel`, `schedule`, `numthreads` | The values from the manifest |
| `required` | The names that the engine fills in. These are all bindings with `generated: false`, including `push` |
| `buffers` | All bindings. For generated buffers, `count` and `bytes` are filled in. For `push`, `count` is 1 and `bytes` is the size of the block. For the other bindings, both are 0 |
| `sequence` | The stages in dispatch order. If `indirect` is `true`, the dispatch is indirect. Otherwise, use `groups_x`, `groups_y`, `groups_z`. `base_x` is the first group. It is not 0 only if the frame runs in parts |

If `plan_kernel` fails, it returns `false` and writes the reason to `err`. This happens when a rule that `from_json` checks is broken, when a kernel
has a queue and its `capacity` is smaller than the ray count (of a part, if the frame runs in parts), or when there is an `extent` stage and the width
or the height is 0. It also happens when the size of a generated buffer exceeds 64 bits, when a group count exceeds 32 bits, or when there are more
than 1,048,576 dispatches. It does not look at the device's limit for the group count, so the engine has to check this.

In the same header, `yiri::part_rays_for_cache` suggests the size of a part, `yiri::find_push(kernel)` finds the `push` binding,
`yiri::image_kind_dims(kind)` gives the dimension of an image (2, 3, or 0 if it is not an image), and `yiri::image_kind_storage(kind)` tells you
whether it is a storage image. To see only the plan, without building a program, use `yiri plan out/k.yiri.json --rays 2073600`.

## Example: one frame of a wavefront kernel with sorting

This example runs [`examples/wavefront-sort.yiri`](../../examples/wavefront-sort.yiri) at 1920×1080 with one ray per pixel.

```bash
yiric examples/wavefront-sort.yiri -o out/wf
```

This is `out/wf.yiri.json`:

```json
{
  "schema": 1,
  "kernels": [
    {
      "name": "path_trace",
      "schedule": "wavefront",
      "numthreads": [64, 1, 1],
      "queue": "hits",
      "sort": "material",
      "bounces": 4,
      "sort_buckets": 8,
      "stages": [
        { "entry": "path_trace_init", "dispatch": "rays", "per_bounce": false },
        { "entry": "path_trace_queue_reset", "dispatch": "single", "per_bounce": true, "rounds": 1 },
        { "entry": "path_trace_generate", "dispatch": "rays", "per_bounce": true },
        { "entry": "path_trace_prepare_dispatch", "dispatch": "single", "per_bounce": true },
        { "entry": "path_trace_sort_count", "dispatch": "queue", "per_bounce": true, "rounds": 0 },
        { "entry": "path_trace_sort_offsets", "dispatch": "single", "per_bounce": true, "rounds": 0 },
        { "entry": "path_trace_sort_scatter", "dispatch": "queue", "per_bounce": true },
        { "entry": "path_trace_shade", "dispatch": "queue", "per_bounce": true },
        { "entry": "path_trace_resolve", "dispatch": "rays", "per_bounce": false }
      ],
      "bindings": [
        { "slot": 0, "name": "scene", "kind": "accel", "generated": false },
        { "slot": 1, "name": "origins", "kind": "buffer", "stride": 16, "generated": false },
        { "slot": 2, "name": "radiance", "kind": "buffer", "stride": 16, "generated": false },
        { "slot": 3, "name": "material_ids", "kind": "buffer", "stride": 4, "generated": false },
        { "slot": 4, "name": "yiri_path_trace_header", "kind": "buffer", "generated": true, "stride": 72, "domain": "single" },
        { "slot": 5, "name": "yiri_path_trace_items", "kind": "buffer", "generated": true, "stride": 12, "domain": "queue" },
        { "slot": 6, "name": "yiri_path_trace_sorted", "kind": "buffer", "generated": true, "stride": 12, "domain": "queue" },
        { "slot": 7, "name": "yiri_path_trace_state", "kind": "buffer", "generated": true, "stride": 36, "domain": "rays" },
        { "slot": 8, "name": "yiri_path_trace_dispatch", "kind": "buffer", "generated": true, "stride": 4, "domain": "indirect" },
        { "slot": 9, "name": "yiri_path_trace_state1", "kind": "buffer", "generated": true, "stride": 12, "domain": "rays" },
        { "slot": 10, "name": "yiri_path_trace_alive", "kind": "buffer", "generated": true, "stride": 4, "domain": "rays" }
      ]
    }
  ]
}
```

There are 2,073,600 rays. There is no `capacity`, so the element count of the queues is the same. The ray state is in three buffers, in slots 7, 9
and 10. The program above prints these allocations:

```text
allocate slot 4 yiri_path_trace_header: 1 * 72 = 72 bytes
allocate slot 5 yiri_path_trace_items: 2073600 * 12 = 24883200 bytes
allocate slot 6 yiri_path_trace_sorted: 2073600 * 12 = 24883200 bytes
allocate slot 7 yiri_path_trace_state: 2073600 * 36 = 74649600 bytes
allocate slot 8 yiri_path_trace_dispatch: 3 * 4 = 12 bytes
allocate slot 9 yiri_path_trace_state1: 2073600 * 12 = 24883200 bytes
allocate slot 10 yiri_path_trace_alive: 2073600 * 4 = 8294400 bytes
```

The engine fills in `scene` (the TLAS), `origins` and `radiance` (16 bytes per ray, 33,177,600 bytes each), and `material_ids` (4 bytes per triangle).

There are 19 dispatches: `init` and `queue_reset` once, four stages for each of the four bounces (16), and `resolve` once. `sort_count` and
`sort_offsets` have `rounds: 0`, so they do not appear. This is the list up to the end of the first bounce. After that, `generate` to `shade` are
repeated three more times, and `path_trace_resolve 32400 1 1` ends the list. 32,400 is 2,073,600 divided by 64.

```text
dispatch path_trace_init 32400 1 1
dispatch path_trace_queue_reset 1 1 1
dispatch path_trace_generate 32400 1 1
dispatch path_trace_prepare_dispatch 1 1 1
dispatch path_trace_sort_scatter indirect
dispatch path_trace_shade indirect
```

### Recording with Vulkan

`layout` is the pipeline layout with slots 0 to 10, `set` is the descriptor set in which the resources are bound to these slots, `pipelines` finds a
pipeline by the name of its entry point, and `indirect_args` is the buffer in slot 8.

```cpp
#include <vulkan/vulkan.h>
#include <yiri/manifest.hpp>

#include <string>
#include <unordered_map>

void record(VkCommandBuffer cmd, const yiri::HostPlan& plan, VkPipelineLayout layout,
            VkDescriptorSet set, const std::unordered_map<std::string, VkPipeline>& pipelines,
            VkBuffer indirect_args) {
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
  for (size_t i = 0; i < plan.sequence.size(); ++i) {
    const yiri::PlannedDispatch& d = plan.sequence[i];
    if (i > 0) {
      VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
      barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
      barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                              VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
      vkCmdPipelineBarrier(
          cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0,
          1, &barrier, 0, nullptr, 0, nullptr);
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines.at(d.entry));
    if (d.indirect) {
      vkCmdDispatchIndirect(cmd, indirect_args, 0);
    } else {
      vkCmdDispatch(cmd, d.groups_x, d.groups_y, d.groups_z);
    }
  }
}
```

### Recording with D3D12

`root` is a root signature that holds `t0` and `u1` to `u10` in one descriptor table. The engine binds the descriptor heap that contains `table`
beforehand. `indirect_args` is in the `UNORDERED_ACCESS` state when the function is called, and again when it returns.

```cpp
#include <d3d12.h>
#include <yiri/manifest.hpp>

#include <string>
#include <unordered_map>

void record(ID3D12GraphicsCommandList* cmd, const yiri::HostPlan& plan, ID3D12RootSignature* root,
            D3D12_GPU_DESCRIPTOR_HANDLE table,
            const std::unordered_map<std::string, ID3D12PipelineState*>& pipelines,
            ID3D12Resource* indirect_args, ID3D12CommandSignature* dispatch_signature) {
  auto transition = [&](D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = indirect_args;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    cmd->ResourceBarrier(1, &b);
  };
  cmd->SetComputeRootSignature(root);
  cmd->SetComputeRootDescriptorTable(0, table);
  for (size_t i = 0; i < plan.sequence.size(); ++i) {
    const yiri::PlannedDispatch& d = plan.sequence[i];
    if (i > 0) {
      D3D12_RESOURCE_BARRIER uav{};
      uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
      cmd->ResourceBarrier(1, &uav);
    }
    cmd->SetPipelineState(pipelines.at(d.entry));
    if (d.indirect) {
      transition(D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
      cmd->ExecuteIndirect(dispatch_signature, 1, indirect_args, 0, nullptr, 0);
      transition(D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    } else {
      cmd->Dispatch(d.groups_x, d.groups_y, d.groups_z);
    }
  }
}
```

## Reference runtimes

These libraries do all of the work above. They can use your engine's device and command buffer. If you move the work to your engine's RHI, they also
serve as a reference to compare with.

```cpp
#include <yiri/runtime_vk.hpp>

#include <stdexcept>
#include <utility>

template <class T>
T take(yiri::vk::Result<T> r) {
  if (!r.ok()) throw std::runtime_error(r.error);
  return std::move(r.value);
}

yiri::vk::Gpu wrap_engine_device(VkInstance instance, VkPhysicalDevice physical, VkDevice device,
                                 VkQueue queue, uint32_t queue_family) {
  yiri::vk::ExternalDevice ext;
  ext.instance = instance;
  ext.physical = physical;
  ext.device = device;
  ext.queue = queue;
  ext.queue_family = queue_family;
  ext.buffer_device_address = true;
  return take(yiri::vk::Gpu::from_external(ext));
}

yiri::vk::StagedKernel load(const yiri::vk::Gpu& gpu, const yiri::vk::HostResources& host) {
  return take(yiri::vk::StagedKernel::build(gpu, "out/wf.yiri.json", "out", "wf", host));
}

void record_frame(const yiri::vk::Gpu& gpu, const yiri::vk::StagedKernel& kernel,
                  VkCommandBuffer cmd) {
  yiri::vk::record_sequence(gpu, cmd, take(kernel.frame_sequence()));
}
```

| Task | Vulkan, `yiri::vk` | D3D12, `yiri::dx12` |
|---|---|---|
| Create a device | `Gpu::create` | `Device::create` |
| Use the engine's device | `Gpu::from_external(ExternalDevice)` | `Device::from_external(ID3D12Device5*)` |
| Create pipelines, generated buffers and descriptors | `StagedKernel::build` | `StagedKernel::build` |
| Get the steps of a frame | `StagedKernel::frame_sequence` | `StagedKernel::frame_sequence` |
| Record into the engine's command buffer | `record_sequence(gpu, cmd, steps)` | `record_sequence(cmd, steps)` |
| Submit and measure the GPU time, in milliseconds. `run_sequence_timed` gives one number for each step | `run_sequence`, `run_sequence_timed` | `Queue::run_sequence_gpu`, `Queue::run_sequence_timed` |
| Add a set in which only the resources differ | `StagedKernel::add_binding_set` | `StagedKernel::add_binding_set` |

You put the resources into `HostResources` under their `resource` names in the kernel. `named` is bound to `buffer` and `constant`, `images` to
textures and `samplers` to samplers. `ray_count` and `extent` also go here, and on Vulkan `part_rays`. If a name is missing, `build` fails and tells
you the name and the place where it belongs.

`tlas` is bound to `accel`. On Vulkan it is a `VkAccelerationStructureKHR`, on D3D12 the GPU address of the TLAS. If you forget it, there is neither
an error nor a message: you get an empty scene in which no ray hits anything. On Vulkan, this works only if `nullDescriptor` is enabled. Without it,
`build` fails on a device that the runtime has created, but on your engine's device it does not check this.

To pass resources that the engine has created, fill in the following fields in the structs of the runtime:

| Struct | Vulkan | D3D12 |
|---|---|---|
| `Buffer` | `buffer`, `size`. The whole buffer is bound, so the size of the `VkBuffer` must be `element count × stride` | `resource`, `gpu_va`, `size` (`element count × stride`), `stride` (the value from the manifest) |
| `Image` | `view`, `layout`, `format`. For 3D, set `view_type` to `VK_IMAGE_VIEW_TYPE_3D` | `resource`, `format`. For 3D, also give `depth`, and set `dimension` to `D3D12_RESOURCE_DIMENSION_TEXTURE3D` |
| `Sampler` | `sampler` | `desc` |

- The runtimes run only the first kernel of a manifest. Use a separate source file for each kernel.
- The device must support ray queries. This applies even if the kernel traces no rays, and also if you pass in the engine's device. `create` and
  `from_external` fail if `VK_KHR_ray_query` or `VK_KHR_acceleration_structure` is missing on Vulkan, or raytracing tier 1.1 on D3D12.
- The Vulkan runtime creates the pipelines with the `entry` names in the manifest. You cannot use modules that are compiled with `--spirv-entry-main`.
- `Gpu::create` enables the features that kernels may need (`half`, 16-bit storage, storage formats of textures, `nullDescriptor`), as far as the
  device supports them.
- If the device lacks a feature that the shader requires, or does not support the format of a bound image for this use, `build` refuses the kernel,
  and the error names the kernel and the feature. For a Vulkan device that the engine has passed in, it checks only what the hardware supports. It
  cannot know whether the engine has enabled the feature.
- To create a buffer without elements, call `create_buffer` with size 0. On a Vulkan device that the engine has passed in, the `len()` of this buffer
  is 0 only if you enable `nullDescriptor` and set `null_descriptor`, described below, to `true`.
- On D3D12, the buffers that `create_host_buffer` and `create_constant_buffer` create can be bound only to a `constant<T>`. If you bind one to a
  `buffer<T>`, `build` refuses.
- The ray count and the image size are fixed by `build`. If the size changes, call `build` again.
- The resource objects that you pass and the `StagedKernel` must stay alive until the GPU has finished using them. The steps point into the
  `StagedKernel`.
- For a kernel with `push`, pass the bytes with `frame_sequence(set, push)`. `frame_sequence()` without the bytes is an error.
- `add_binding_set` returns a number. If you pass this number to `frame_sequence(set, push)`, that set is bound. Names that you leave out of the set
  are inherited from set 0. All sets share the TLAS and the generated buffers.
- `record_sequence` inserts only the barriers between the steps. The engine inserts the ones before and after the frame.
- If you record the steps yourself on Vulkan and the frame runs in parts, use `Pipeline::record_from` with `Step::base_x`. `run_sequence` and
  `record_sequence` do that themselves.
- A runtime does not destroy a device that you have passed to it. It cleans up only what it has created itself.
- In `buffer_device_address`, `buffer_marker`, `device_fault`, `storage_image_extended_formats` and `null_descriptor` of `ExternalDevice`, state what
  the engine actually enabled when it created the device. Vulkan has no way to find this out. What you do not state counts as disabled. For example,
  if you do not set `storage_image_extended_formats`, `build` refuses a kernel that uses a storage texture with a format that needs this feature, such
  as `r8_unorm`.
- On D3D12, `record_sequence` binds its own heap with `SetDescriptorHeaps` at every step. If the engine uses one heap for the whole frame, it has to
  bind that heap again afterward.
- On D3D12, the buffer with the indirect arguments is in the `COMMON` state before the sequence and after it.
- The D3D12 runtime has only been run in the programs in this repository. Whether it runs inside the frame of another engine has not been checked.

If the GPU hangs or the device is lost, see [When the GPU hangs or the device is lost](gpu-tracking.md).

## Schedules and results

The megakernel and the wavefront schedule do the same computation for each ray. However, the places where the driver fuses a multiplication and an
addition into an FMA can differ from shader to shader. The last digit can therefore differ, and in path tracing this one digit sometimes decides
whether a ray hits a triangle. To compare the two results, compile both with `--fp-contract off`. This can be slower, because nothing is fused. The
results of the kernels that `yiri_bench` measures were then equal bit for bit on Vulkan with an AMD Radeon RX 9070 XT. In a large kernel, such as a
global illumination tracer, the last digits can still differ. The other differences are listed in the language reference, in [Differences between the
two schedules](language.md#differences-between-the-two-schedules).

## Godot

In Godot, the name of the SPIR-V entry point is fixed to `main`, so compile with `--spirv-entry-main`. With its default settings, Godot 4.8 (checked
with a development version) re-optimizes the SPIR-V. This breaks wavefront stages that contain a loop, and the device is lost. If you start Godot with
the argument `--generate-spirv-debug-info`, it uses the SPIR-V without changing it.
