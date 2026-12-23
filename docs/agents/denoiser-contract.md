# Real-time denoiser for global illumination: the contract

This is **everything** that the implementer of `lib/yiri-Denoiser/` is given. Files of this repository that section 7 does not allow are not read. The
document says only **what comes in, what has to come out, and what is accepted**. It contains no mechanism, no formula and no constant. The
implementer takes those from papers and from measurements of their own.

Three roles: the **implementer** writes the denoiser. The **judge** looks at the picture. The **coordinator** hands out the task and keeps the two
apart. If you write or change this contract, you may not put a hint about a method into it.

## 1. The problem

A path tracer shoots **one sample** per pixel (1 spp). That picture is so noisy that nobody can look at it. A person moves the camera with mouse and
keyboard, **in real time**. Every frame the denoiser gets the samples and data about the geometry, and delivers a picture that a person can look at.

On rough pixels that are not metallic, the tracer does not hand over its one sample as it is. It first **mixes it with samples of neighbours and of
earlier frames into an estimate** (`in_radiance` in section 2). The expected value is the same and there is less noise, but pixels and frames are
correlated. For mirrors and smooth pixels (roughness ≤ 0.5) it hands over the mean of several independent samples.

The scene is static, except that lights can be switched. The resolution is 640×400. The device is an AMD Radeon RX 9070 XT.

## 2. Input

The host binds these names in every frame. Each is one `float4` per pixel, with the index `y * width + x`. Treat them as read-only.

| name | content |
|---|---|
| `in_radiance` | `xyz` = the radiance estimate of this frame, **with** the albedo multiplied in and with direct light. See below. `w` = luminance of the **first single sample**, before any mixing. On mixed pixels it differs from `luminance(xyz)` |
| `in_position` | `xyz` = world position of the first hit. `w` = a mark for the material: **always 2 or more** where something was hit, the ceiling light too; 0 only where nothing was hit. Odd means a mirror material |
| `in_normal` | `xyz` = shading normal, unit length |
| `in_surface` | `x` = roughness of the first surface, 0 to 1. `z` = metallic, 0 to 1. Both are properties of the material and stable. **Do not use `y`**: it says whether the lobe drawn in this frame was specular. It is a random draw that flips from pixel to pixel and from frame to frame, not a property of the material |
| `in_albedo` | `xyz` = diffuse albedo. By convention it is close to 0 for metals, but **the mirror sphere is close to white**. Do not tell metals by this value; there is `in_surface.z` |
| `in_view` | `xyz` = direction of the ray from the camera through this pixel, unit length |

What `in_radiance.xyz` holds depends on the pixel:

| pixel | value |
|---|---|
| roughness > 0.5 and metallic < 0.5 | an estimate from the pixel's own sample, **samples of neighbours within about 24 pixels** (at a height of 400, in proportion to the height) and samples of up to 5 earlier frames. Same expected value as a sample, lower variance, but **correlated** with neighbouring pixels and consecutive frames |
| roughness ≤ 0.5 (mirrors and smooth surfaces) | the mean of 4 **independent** samples |
| roughness > 0.5 and metallic | one plain sample |

These are the defaults of the tracer. The mixing and the additional samples can each be switched off, which leaves one plain sample. Samples that the
tracer traces again to check itself are never mixed into any pixel.

The constant buffer `camera` has the type `CameraParams` from `lib/camlib.yiri`:

```text
eye.xyz, forward.xyz, rightv.xyz, up.xyz     camera of this frame
params.xyz                                   width, height, tan(fov/2)
params.w                                     number of the frame
prev_eye.xyz, prev_forward.xyz, prev_rightv.xyz, prev_up.xyz, prev_params.xyz     the same for the previous frame
```

Every other `w` belongs to the host, which keeps values of its own there. Do not read them. `prev_params.w` is **not** the number of the previous
frame.

From these you can compute the ray of a pixel and the pixel of a world position, both ways and for both frames. The host gives **no motion vectors**:
the scene is static, so projecting the position with the previous camera yields them.

**The tracer jitters its primary rays inside the pixel, only while the camera stands still.** While it moves, the jitter is 0. So the ray goes through
another point in every frame, and for a denoiser that works over time this is the most important line of the document. The jitter of this frame is in
`camera.tuning.zw` (an offset in pixels, -0.5 to 0.5). The jitter of the previous frame is not given. Do not trust screen coordinates as they are: if
you project the same world position (`in_position`) with both cameras, the jitter cancels out.

If a pass needs values of its own, the four numbers in `chain.txt` arrive as `camera.tuning2` (section 4). `camera.tuning` is **not empty**: the host
fills it for purposes of its own. Do not read anything in it but `tuning.zw`.

## 3. Output

| name | content |
|---|---|
| `out_radiance` | `xyz` = the colour for the screen. One `float4` per pixel |

What you write here is the picture. The host does tone mapping and gamma.

## 4. Rules between host and kernels

- The language is the **kernel profile** of yiri. [docs/en/language.md](../en/language.md) has the whole grammar and all built-in functions. A name
  that is not in it does not exist.
- You may define any number of kernels. One `@kernel` per file, `@numthreads(64, 1, 1)`, and the index of the pixel comes from `@dispatch_id`. The
  dispatch covers all pixels and is rounded up to whole groups, so return if the index is `width * height` or more.
- **What you give the host**: the kernel files, and `chain.txt` with the **order in which they run in every frame**.
- **History**: declare a pair `hist_<name>_read` and `hist_<name>_write`. The host swaps them in every frame: what you write in this frame is what you
  read in the next. Any number of pairs.
- **Buffers inside a frame**: a resource called `tmp_<name>` lives only within the frame. Passes hand data to each other through it.
- History and `tmp_` buffers hold one `float4` per pixel.
- These are all the names there are: `camera`, the six `in_*`, `out_radiance`, `hist_<name>_read`, `hist_<name>_write`, `tmp_<name>`. The host refuses
  a kernel that declares another resource.
- Resources are bound in the order of their declaration ([docs/en/host-contract.md](../en/host-contract.md)).
- In the first frame and at a camera cut the host sets all history to 0. Design it so that 0 means "no history". Right after a cut, one or two noisy
  frames are normal. Old colours that stay are not.

`chain.txt` has one pass per line:

```text
<kernel>   [tuning2.x  tuning2.y  tuning2.z  tuning2.w]
```

`<kernel>` is the name of a file `<kernel>.yiri` in the same directory and of the `@kernel` in it. The four numbers are put into `camera.tuning2` for
this pass; missing ones are 0. The same kernel may stand in several lines with different numbers. `#` starts a comment, empty lines are skipped.

**The host.** This repository contains no host that runs such a chain. Whoever hands out the task provides one that keeps the rules above. For
judging, it also has to switch between the reference and the new chain at once, in the same frame and with the same camera; cut the camera at the
press of a key, which is the way to see ghosts; save single pictures; and measure the time of the denoiser on the GPU (section 5).
`tests/denoiser-plumbing/` checks that a host binds everything as this section says.

## 5. Budget

Measured with a chain in use, on the same card at 640×400, GPU time:

| part | per frame |
|---|---|
| tracing 1 spp and accumulation over time | 0.71 to 0.81 ms |
| everything, tracing and the whole denoiser | 1.38 to 1.48 ms |

So the share of the denoiser is **about 0.7 ms**. Up to twice that can be discussed. Ten times that is a failure. When the resolution rises to 1080p,
the time has to grow about in proportion to the number of pixels.

To measure a chain alone, the host submits its passes separately, times them with GPU timestamps and prints the mean of every 240 frames. That adds
one submission, so it is off by default. Differences of wall-clock time do not show the difference between two rounds; this does: repeated
measurements differ by about 0.02 ms.

## 6. Acceptance

**A person judges by eye, in the live window**, switching between the reference chain and yours in the same frame with the same camera. These are the
symptoms that eyes have **rejected** so far. All of them are observations, none is a prescription:

1. **Crawling**: while the camera turns, blotches creep over the surfaces, different in every frame. It is worst in the strip that **newly enters** at
   the edge of the screen, where the history is short.
2. **Blotches**: cloudy patches of 20 to 60 pixels. A low-frequency error that is not in the true picture.
3. **Smearing**: while the camera moves, contact shadows and edges between light and dark are washed out.
4. **Ghosts**: old colours stay where something was hidden and appears. A reflection in a mirror that is dragged along the surface belongs here too.
5. **Boiling**: the camera stands still and the picture trembles slightly. A converged picture has to **stand still**.

Objective conditions, checked by programs:

- Left alone, the picture converges, and does not drift afterwards.
- No pixel ever becomes NaN or infinite.
- No history remains after a camera cut.
- It works at other resolutions. If you tied a distance to a number of pixels, make it proportional to the height.

## 7. Sources

**You may read**

- this document, [denoiser-brief.md](denoiser-brief.md) and [AGENTS.md](../../AGENTS.md)
- [docs/en/language.md](../en/language.md), [docs/en/cli.md](../en/cli.md), [docs/en/host-contract.md](../en/host-contract.md),
  [docs/en/architecture.md](../en/architecture.md), and [writing-yiri.md](writing-yiri.md)
- `lib/camlib.yiri`, `lib/gilib.yiri`, `examples/`
- what is already in `lib/yiri-Denoiser/`. It was written under these rules
- published papers, for example:
  - Schied et al. 2017, *Spatiotemporal Variance-Guided Filtering*: https://research.nvidia.com/labs/rtr/publication/schied2017spatiotemporal/
  - Schied et al. 2018, *Gradient Estimation for Real-Time Adaptive Temporal Filtering*:
    https://momentsingraphics.de/Media/HPG2018/Schied2018-AdaptiveTemporalFiltering.pdf
- other published papers and textbooks. Name each source in `lib/yiri-Denoiser/README.md`, with the kernel that uses it.
- **open-source code** under a permissive licence (MIT, Apache, BSD), for example AMD FidelityFX. You may read it and port it. The head of a ported
  kernel names the original repository, path, commit, licence and copyright holder. The coordinator adds the notice to `NOTICE.md`.

**You may not read.** If you open any of it, your work is thrown away. It is what is not open source, the NVIDIA NRD SDK, and everything derived from
it:

- the NVIDIA NRD SDK, all of it, in any version and from any place
- ports, translations and descriptions of it, whoever wrote them
- every other denoiser that was written for this project, and notes about it
- the source of the path tracer that makes the input. Its text can name the methods of other denoisers. What it delivers is in section 2, completely
- `docs/licensing/`, if the directory exists

Such denoisers and the path tracer are not in this repository. If you come across them somewhere else (another checkout, an archive, an old revision),
leave them closed. Taking a file out of a git history is opening it.

## 8. What to deliver

```text
lib/yiri-Denoiser/
  <name>.yiri        the kernels
  chain.txt          the order of the passes
  README.md          order of the passes, what each one does, the papers used, the constants chosen and the reason for each
```

"The constants chosen and the reason for each" matters. This document answers whoever asks later where the implementation comes from.

## 9. What comes back

The judge returns **symptoms only**: "the left strip crawls when I turn", "it boils when I stand still". "Fix it like this" never comes. If it does,
the judge has become an implementer and the two are no longer separate. The implementer decides how to fix it.
