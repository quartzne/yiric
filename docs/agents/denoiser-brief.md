# Brief for the implementer of the clean-room denoiser

This text is meant to be **given to a new session as it is**. The session that receives it must know nothing of earlier conversations about denoisers
in this project. The work depends on that and on nothing else.

---

## Your task

In this repository (yiri), write kernels **in the yiri language** that denoise the output of a path tracer with one sample per pixel, in real time.
The result goes into `lib/yiri-Denoiser/`.

**Read [denoiser-contract.md](denoiser-contract.md) first.** Input, output, the rules between host and kernels, the budget and the conditions of
acceptance are all there. This brief only points to it.

## What you may read

- [denoiser-contract.md](denoiser-contract.md), first. Then [AGENTS.md](../../AGENTS.md) for building and committing
- [docs/en/language.md](../en/language.md), the reference of the language (**a name that is not in it does not exist**),
  [docs/en/cli.md](../en/cli.md), [docs/en/host-contract.md](../en/host-contract.md), [docs/en/architecture.md](../en/architecture.md),
  [writing-yiri.md](writing-yiri.md)
- `lib/camlib.yiri`, `lib/gilib.yiri`, `examples/`
- the pass-through kernel at the end of this brief. It shows how the resources are declared and **contains no design of a denoiser**
- `lib/yiri-Denoiser/`: the kernels that are there were written under these rules. `chain.txt` in it holds the order of the passes
- published papers (URLs in section 7 of the contract). Published techniques that you know are fine too. Name your sources in
  `lib/yiri-Denoiser/README.md`.
- open-source code under a permissive licence, for example AMD FidelityFX. You may read and port it. Then the head of the kernel names the original
  repository, path, commit, licence and copyright holder (section 7 of the contract).

## What you must never open

What is not open source, the NVIDIA NRD SDK, and everything derived from it:

- the NVIDIA NRD SDK, all of it
- ports, translations and descriptions of it
- every other denoiser that was written for this project, and notes about it
- the source of the path tracer that makes the input. Its text can name the methods of other denoisers. Section 2 of the contract says completely what
  it delivers
- `docs/licensing/`, if the directory exists

If you open any of this, nobody can say any more that your work is independent, and **it is thrown away**. Such denoisers and the path tracer are not
in this repository; if you come across them somewhere else, leave them closed. Taking a file out of a git history, with `git show` or in any other
way, is opening it. Do not open them out of curiosity either. Everything you need is in the contract.

## How to run your work

You need a host that keeps section 4 of the contract. This repository has none; whoever gives you this task tells you which one to use and how to
start it. Such a host

- runs the kernels of `chain.txt` in the written order in every frame, and reports compile errors and breaches of the contract at once,
- opens a window where you move the camera and switch between **your denoiser** and a **reference for comparison** (you may look at its picture, not
  at its code),
- cuts the camera at the press of a key: it empties the history and moves the camera to its starting place,
- saves a single picture after a given number of frames,
- measures your chain alone with GPU timestamps, as the mean of every 240 frames. Repeated measurements differ by about 0.02 ms.

If the host is new to you, run `tests/denoiser-plumbing/` with it first.

Without a host you can still check that everything compiles:

```sh
yiric lib/yiri-Denoiser/<name>.yiri -o build/scratch/<name> --deny-warnings
```

A kernel that imports a module of `lib/` needs `YIRI_LIB` set to that directory.

**Only one GPU job at a time.** If an earlier window is still open, close it first. Give every long command a time limit.

## What comes back to you

The judge returns **symptoms only**: "the left strip crawls when I turn", "it boils when I stand still". "Fix it like this" never comes: the design is
yours alone. You decide how to fix it.

## When you are done

Write it down in `lib/yiri-Denoiser/README.md`: the order of the passes, what each pass does, the papers used, **the constants you chose and the
reason for each**. The last point is the most important one. This document answers whoever asks later where the implementation comes from.

Commit only inside `lib/yiri-Denoiser/`.

---

## A pass-through kernel

It does no denoising. It sends the sample of this frame to the screen and checks one pair of history buffers: the picture turns magenta if the host
does not swap them. Delete it and start with your own kernels. With it, `chain.txt` has the single line `example_passthrough`.

`example_passthrough.yiri`:

```yiri
struct CameraParams {
    eye: float4,
    forward: float4,
    rightv: float4,
    up: float4,
    params: float4,
    prev_eye: float4,
    prev_forward: float4,
    prev_rightv: float4,
    prev_up: float4,
    prev_params: float4,
    tuning: float4,
    tuning2: float4,
}

resource camera: constant<CameraParams>;
resource in_radiance: buffer<float4>;
resource out_radiance: buffer<float4>;
resource hist_probe_read: buffer<float4>;
resource hist_probe_write: buffer<float4>;

@kernel
@numthreads(64, 1, 1)
fn example_passthrough(@dispatch_id dtid: uint3) {
    let pixels = uint(camera.params.x) * uint(camera.params.y);
    let i = dtid.x;
    if i >= pixels {
        return;
    }

    let frame = camera.params.w;
    let seen = hist_probe_read[i].x;
    hist_probe_write[i] = float4(frame, 0.0, 0.0, 0.0);

    if frame > 0.5 && abs(seen - (frame - 1.0)) > 0.5 {
        out_radiance[i] = float4(1.0, 0.0, 1.0, 0.0);
        return;
    }
    out_radiance[i] = float4(in_radiance[i].xyz, 0.0);
}
```

The other inputs are declared in the same way: `resource in_position: buffer<float4>;`. A buffer for data between passes is
`resource tmp_<name>: buffer<float4>;`.
