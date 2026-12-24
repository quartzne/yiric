English | [한국어](README.ko.md) | [日本語](README.ja.md)

# yiri-Denoiser

These kernels turn a path-traced picture with one sample per pixel into one that a person can look at while the camera moves. They run as nine passes
in every frame, on Vulkan and on D3D12, and are written entirely in the kernel profile of yiri.

`lib/` is not installed, and nothing in it is covered by the [compatibility promise](../../docs/en/compatibility.md). The library package holds only
this guide, not the kernels. To use the denoiser, copy the folder `lib/yiri-Denoiser` from the [repository](https://github.com/quartzne/yiric) into
your project.

## What it needs

- **A scene that stands still.** There are no motion vectors: the world position of a pixel is projected with the camera of the previous frame. The
  camera may move freely, objects may not.
- **One sample per pixel**, with the albedo multiplied in, or an estimate that already mixes samples of neighbours and earlier frames.
- **Data about the first hit** of every pixel: position, normal, roughness, metallic and albedo.

It was tuned on one scene, a Cornell box at 640×400, on an AMD Radeon RX 9070 XT. There the nine passes take about 0.7 ms per frame. The time grows
with the number of pixels, and distances in the filters grow with the height of the picture.

## Running it

Compile each kernel once. In every frame, run them in this order with a barrier after each pass:

| # | Kernel | `tuning2` | What it does |
|---|---|---|---|
| 1 | `dn_temporal` | | Divides the albedo out, limits very bright samples, finds the pixel in the previous frame and accumulates |
| 2 | `dn_variance` | | Estimates the noise of each pixel and repairs pixels with little history |
| 3 | `dn_atrous_b` | 1, 1 | Blurs along surfaces and stops at edges. The output becomes the colour history of the next frame |
| 4 | `dn_atrous_a` | 2 | The same filter with a wider step |
| 5 | `dn_atrous_b` | 4 | |
| 6 | `dn_atrous_a` | 8 | |
| 7 | `dn_atrous_b` | 16 | |
| 8 | `dn_resolve` | | Multiplies the albedo back in and replaces values that are not finite |
| 9 | `dn_stabilize` | | Accumulates the finished picture once more, so that the edges of objects stop flickering |

[`chain.txt`](chain.txt) holds the same list for the host, one pass per line: the name of the kernel and up to four numbers. The host puts the numbers
into `camera.tuning2` for that pass; numbers that are missing are 0. For the filter, the first number is the step in pixels at a height of 400, and a 1
as the second number makes the output the colour history.

`dn_atrous_a` and `dn_atrous_b` are the same filter with the two buffers swapped, so change both files together. The number of filter passes has to stay
odd, because `dn_resolve` reads the buffer that `dn_atrous_b` writes.

## What the host binds

Every buffer holds one `float4` per pixel, with the index `y * width + x`.

| Name | Content |
|---|---|
| `camera` | Constant buffer with the camera of this frame and of the previous one, the struct `CameraParams` in [`dnlib.yiri`](dnlib.yiri) |
| `in_radiance`, `in_position`, `in_normal`, `in_surface`, `in_albedo` | The samples and the data about the first hit |
| `hist_<name>_read`, `hist_<name>_write` | Data kept between frames. Swap each pair after every frame. Fill them with 0 before the first frame and when the camera jumps |
| `tmp_<name>` | Buffers that the passes use within a frame |
| `out_radiance` | The finished picture, linear, before tone mapping |

[denoiser-contract.md](../../docs/agents/denoiser-contract.md) describes every input to the last component, and the rule for jittered rays. It is written
for agents that change the kernels, but sections 2 to 4 are what a host needs. The two small kernels in
[`tests/denoiser-plumbing`](../../tests/denoiser-plumbing) show in colours whether a host binds everything correctly.

## Looking inside

Write a 1 behind both `dn_resolve` and `dn_stabilize` in `chain.txt`. The picture then has four quarters: the result, the accumulation before the filter,
the standard deviation times 8, and the length of the history divided by 64.

The constants stand at the top of each kernel. To change more than a constant, read [denoiser-brief.md](../../docs/agents/denoiser-brief.md) first. It says
which sources may be read.

## Known limits

- Where the picture shows something for the first time, there is only a sample or two. Blotches are visible there for a few frames.
- Light that changes is followed slowly, because the history does not know about it.
- Reflections in curved mirrors are followed approximately, as if everything they show were far away. Flat mirrors have not been tried.
- A pixel on the outline of an object has one history for two surfaces. It settles only when the camera stands still.

## License

The denoiser is under the [BSD 3-Clause](../../LICENSE) license, and so are the shaders compiled from it. If you distribute them, include the text of
`LICENSE` with them. Shaders compiled from your own kernels need no notice.

## Papers

- Schied et al. 2017, *Spatiotemporal Variance-Guided Filtering*: the structure of the chain.
- Dammertz et al. 2010, *Edge-Avoiding À-Trous Wavelet Transform for Fast Global Illumination Filtering*: the filter.
- Karis 2014, *High Quality Temporal Supersampling*: the clamp in `dn_stabilize`.
- Cigolle et al. 2014, *A Survey of Efficient Representations for Independent Unit Vectors*: the encoding of the normals.
- Buades, Coll and Morel 2005, *A Non-Local Algorithm for Image Denoising*, and Rousselle, Knaus and Zwicker 2012, *Adaptive Rendering with Non-Local
  Means Filtering*: the filter for mirrors.
- Catmull and Rom 1974, *A Class of Local Interpolating Splines*, and Jimenez et al. 2016, *Filmic SMAA*: how the history of mirrors is read.
