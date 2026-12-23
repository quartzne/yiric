# Plumbing test for a host that runs denoiser chains

Two kernels that do not denoise anything. They check whether a **host** binds buffers and constants as section 4 of
[docs/agents/denoiser-contract.md](../../docs/agents/denoiser-contract.md) says, and answer with a colour.

CTest does not run this test. It needs a host that implements that section and a GPU, and this repository contains no such host. If you write one, run
this before you put a real denoiser into it.

This directory belongs to the side of the judge, not to the implementer of `lib/yiri-Denoiser/`.

## Running it

Point the host at this directory instead of `lib/yiri-Denoiser/`. It compiles both kernels and runs the two passes of `chain.txt` in every frame:

```text
plumb_a   1 0 0 0
plumb_b   2 7 0 0
```

The kernels alone can be checked without a host:

```sh
yiric tests/denoiser-plumbing/plumb_a.yiri -o build/scratch/plumb_a --deny-warnings
yiric tests/denoiser-plumbing/plumb_b.yiri -o build/scratch/plumb_b --deny-warnings
```

**It passes if the noisy input picture appears unchanged.** If the screen has one colour, the colour says what is wrong:

| colour | what is wrong |
|---|---|
| red | the pair `hist_one_read`, `hist_one_write` is not swapped in every frame |
| green | the pair `hist_two_read`, `hist_two_write` is not swapped, or not independently of the first pair |
| blue | the first pass does not get its numbers from `chain.txt` in `camera.tuning2` |
| magenta | the second pass does not get its own numbers: all passes share one constant buffer. Red and blue together look the same |

Red and green add up to yellow, green and blue to cyan, all three to white.

## What the host has to provide for it

- `camera.params.xy` is the size of the picture, `camera.params.w` the number of the frame. It starts at 0 and grows by 1 with every frame.
- All history is 0 before the first frame.
- After the host has cleared the history (at a camera cut), the picture is yellow for exactly one frame, because the frame number goes on. That is
  right.

## Check the test itself

The first pass hands its result to the second one in `tmp_stage`. If that buffer does not reach the second pass, or if the passes run in the wrong
order, the result is lost and **the picture looks right although it is not**. So make it fail once: change the line of `plumb_a` in `chain.txt` to
`plumb_a   5 0 0 0`. The screen must turn blue. If it does not, look at `tmp_stage` and at the order of the passes.

Not covered: a chain that runs the same kernel several times with different numbers.
