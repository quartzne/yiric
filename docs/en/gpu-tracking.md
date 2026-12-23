# When the GPU hangs or the device is lost

This document describes how to find the stage that causes the problem when a dispatch does not finish or the device is lost. The first sections apply
to programs that use the reference runtimes (`yiri::runtime_vk`, `yiri::runtime_dx12`). `yiri_bench` and the viewers use these runtimes too. If your
engine dispatches with its own RHI, you can start at [Narrow down the cause step by step](#narrow-down-the-cause-step-by-step). The rules for
dispatches and barriers are in [Host contract](host-contract.md).

## Environment variables

| Variable | Runtime | What it does |
|---|---|---|
| `YIRI_GPU_TRACE=1` | Vulkan | Records a trail that shows, stage by stage, how far the GPU got, and appends it to the error message after a failure |
| `YIRI_GPU_TIMEOUT_MS=5000` | Vulkan | How long to wait for submitted work to finish, in milliseconds. The default is 60000. With 0, the program waits forever |
| `YIRI_D3D12_DEBUG=1` | D3D12 | Turns on the debug layer and GPU-based validation |

```bash
YIRI_GPU_TRACE=1 YIRI_GPU_TIMEOUT_MS=5000 ./build/yiri_bench
```

In PowerShell, set the variables first, as in `$env:YIRI_GPU_TRACE = "1"`, and then run the program.

## Vulkan

### Error messages

A failure shows up in one of two ways. If the work does not finish in time, the message is:

```text
submit 'run_sequence' did not finish in time (VK_TIMEOUT). The device is still busy or hung.
  set YIRI_GPU_TIMEOUT_MS to wait longer, or 0 to wait forever
  set YIRI_GPU_TRACE=1 to record how far the work got
```

If the device is lost, the first line is different:

```text
the device was lost during 'run_sequence'
  set YIRI_GPU_TRACE=1 to record how far the work got
```

The name in quotes tells you which submission it was. Windows restarts the driver if the GPU does not respond (for 2 seconds by default), so a hung
dispatch usually ends with the second message as well. The screen then goes black for a moment, and other programs that were using the GPU can be
affected.

After a timeout, the runtime does not free the command buffer, fence and query pool that it created for the submission, because the GPU may still be
using them. For the same reason, you must not free the buffers and textures that are bound to the kernel. After either message, do not continue with
this device. End the program.

### Reading the trail

With `YIRI_GPU_TRACE=1`, the trail follows the message. If a `sort: "none"` kernel with four bounces hangs in the second bounce, it looks like this:

```text
  how far it got:
  passed  -> path_trace_init
  passed  ok path_trace_init
  passed  -> path_trace_bounce
  passed  ok path_trace_bounce
  passed  -> path_trace_bounce
  MISSING ok path_trace_bounce
  MISSING -> path_trace_bounce
  MISSING ok path_trace_bounce
  MISSING -> path_trace_bounce
  MISSING ok path_trace_bounce
  MISSING -> path_trace_resolve
  MISSING ok path_trace_resolve
  reached 5 of 12 marks
```

There are two lines for each stage, in dispatch order. `ok` means that everything up to and including this stage has finished. The first stage whose
`ok` is `MISSING` is therefore the one that hung. `->` only means that the GPU has started to read the commands of the stage. The next `->` can be
`passed` even though the stage before it has not finished. If several stages have the same name, count them in order to see which bounce it is. In a
frame that [runs in parts](host-contract.md#running-a-frame-in-parts), the whole list repeats for each part.

If `host-coherent memory, not device-coherent` is added to the last line, some lines at the end can say `MISSING` although the GPU did get that far.
In this case the trail was written to ordinary memory. This happens if the device does not support `VK_AMD_device_coherent_memory`, or if the engine
created the device.

The trail can only be recorded with the extension `VK_AMD_buffer_marker`. If the device does not support this extension, or if the engine created the
device and did not enable it, the reason appears instead of the trail:

```text
  YIRI_GPU_TRACE=1 is set, but there is no record of how far the work got: VK_AMD_buffer_marker is not enabled on this device
```

One test tells you whether the device supports it:

```bash
ctest --test-dir build -C Release -R "^gpu_trace$" -V
```

### The driver's report

If the device was lost and it supports `VK_EXT_device_fault`, the information that the driver gives appears before the trail:

```text
  driver says: <description>
  fault address 0x<address> (precision 0x<bytes>), type <n>
  vendor: <description> (code <n>, data <n>)
```

`type` is 1 for an invalid read, 2 for an invalid write and 3 for an invalid execution. The values 4 to 6 concern the instruction pointer
(`VkDeviceFaultAddressTypeEXT`). If it is a read or a write, first suspect a resource that was already freed or an out-of-range access. For an
infinite loop, there may be no address.

If the device does not support this extension, or if the engine created the device and did not enable it, one line in this place says that the driver
was not asked.

## D3D12

The D3D12 runtime has neither a trail nor a time limit. If the device is removed, you only get the code for the reason and its name:

```text
device removed: 0x887A0006 (DXGI_ERROR_DEVICE_HUNG)
```

| Code | Name | Meaning |
|---|---|---|
| `0x887A0005` | `DXGI_ERROR_DEVICE_REMOVED` | The device was physically removed, or the driver was updated |
| `0x887A0006` | `DXGI_ERROR_DEVICE_HUNG` | The device hung because the commands sent to it were invalid or did not finish |
| `0x887A0007` | `DXGI_ERROR_DEVICE_RESET` | The device was reset because of an invalid command |
| `0x887A0020` | `DXGI_ERROR_DRIVER_INTERNAL_ERROR` | An error inside the driver |

If the same kernel also hangs on Vulkan, it is faster to record a trail there and find the stage that way. If it hangs only on D3D12, turn on the
debug layer. With `YIRI_D3D12_DEBUG=1`, `Device::create` turns on the debug layer and GPU-based validation before it creates the device. The D3D12
programs in this repository (`yiri_dx12_smoke`, `yiri_dx12_wave_smoke`, `yiri_dx12_view`) and `yiri_bench` count the messages when they end:

```text
yiri: D3D12 debug layer and GPU-based validation on (YIRI_D3D12_DEBUG=1)
yiri_dx12_smoke: D3D12 debug layer: 0 messages (0 corruption, 0 error, 0 warning, 0 dropped over the queue limit; 0 info not counted)
```

If there is any message, the program fails. Without the optional Windows feature "Graphics Tools", the layer cannot be turned on, and `Device::create`
fails. GPU-based validation checks every single access that a shader makes, which makes the program much slower. Run it with a lower ray count. The
runtime does not touch a device that the engine created, so the engine has to turn the layer on itself.

## Narrow down the cause step by step

1. **Try the other schedule.** Compile the same source with `--schedule megakernel` and run it. If both hang, the problem is in the body of the
   kernel. If only the wavefront version hangs, look at the host: its allocations, barriers and indirect dispatches.
2. **Reduce the work.** Reduce the ray count to a single group (for example 64). If this finishes, the cause is not an infinite loop: either too much
   work was sent at once, or the problem occurs only for some of the rays. Then raise the count again, halving the remaining range each time, until
   you find the point where it hangs.
3. **Reduce the stages.** Record only the first part of the dispatch list, and add one dispatch at a time. The cause is the stage at which it starts
   to hang, or the values written by the stages before it.
4. **Turn on the validation layer.** On Vulkan, turn it on with `VK_LOADER_LAYERS_ENABLE=VK_LAYER_KHRONOS_validation`. The messages go to standard
   output. The layer only reports and does not prevent anything, so the GPU can still hang after a message.
5. **Check the shader.** `spirv-val --target-env vulkan1.3 out/k.<entry>.spv` has to finish without output. If it rejects a module that `yiric` has
   written, that is a bug in the compiler.
6. **Turn off the optimizations.** If you compile with `--opt 0`, the compiler writes unoptimized code. If the result changes, this can be a bug in
   the compiler. Open an issue and attach the source and the output of `yiric --version`.

## Common causes

| Symptom | Cause |
|---|---|
| It hangs in the first `queue` stage | The barrier between `prepare_dispatch` and the indirect dispatch is missing, so the dispatch used a stale group count. Check that the destination of the barrier includes the `DRAW_INDIRECT` pipeline stage |
| It hangs or the image is corrupted, but only when several frames overlap | Two frames use the same generated buffers |
| It hangs after the resolution was changed | A generated buffer, an output buffer or a descriptor range still has the size from before the change |
| It hangs after the scene was changed | The TLAS was freed, or it was read before its build had finished |
| It fails only with a high ray count | The group count in one dimension exceeds the device's limit, or the work sent at once takes longer than the Windows time limit |
| It hangs only in some scenes | A loop in the kernel does not end |
| In Godot, the device is lost only with wavefront kernels | Godot re-optimizes the SPIR-V and breaks the loops. Start Godot with the argument `--generate-spirv-debug-info` |

Most loops that do not end have a floating-point number in their condition. If the value is NaN, the comparison is false, and the condition for
leaving the loop is never met. A `for` with a limited number of iterations does not hang.

```yiri
fn march(start: float, limit: float, step: float) -> float {
    let t = start;
    for (let i = 0; i < 256; i++) {
        if !(t < limit) { break; }
        t += step;
    }
    return t;
}
```

Buffer indices are not checked at run time. If `buf[i]` is out of range, the result depends on the device: it can read 0, or the device can be lost.
Check `i < buf.len()` first. Indices of fixed-size arrays and vectors are not affected, because the compiler clamps them to the last element.

## What is refused before submission

The validation layer only reports a copy that is out of range or a dispatch that is too large. If such a request reaches the driver, the whole GPU can
be reset. The runtimes therefore return an error for requests that are clearly wrong, before they submit them. These checks cannot be turned off.

```text
in 'path_trace_init': refusing to dispatch 129600 groups on x; this device allows 65535.
```

| What is refused | Vulkan | D3D12 |
|---|---|---|
| A group count above the limit | `run_sequence`, `run_sequence_timed`, `Pipeline::dispatch_timed` | `Queue::run_sequence`, `run_sequence_gpu`, `run_sequence_timed` |
| A step without a pipeline | `run_sequence`, `run_sequence_timed` | `Queue::run_sequence`, `run_sequence_gpu`, `run_sequence_timed` |
| A step that refers to a binding set that does not exist | `run_sequence`, `run_sequence_timed` | |
| A step that starts at a group other than 0, with a pipeline that was not created for that | `run_sequence`, `run_sequence_timed` | |
| A dispatch with a group count of 0 | `run_sequence_timed`, `Pipeline::dispatch_timed` | |
| A step whose push constants have a different number of bytes than the pipeline | `run_sequence_timed` | |
| Reading or copying outside a buffer | `Gpu::read_back_bytes`, `read_back_staged_bytes`, `read_buffer_float4` | `read_buffer`, `copy_buffer` |
| Writing outside a buffer | `Gpu::write_u32` | |
| Reading outside an image | `Gpu::read_image_float4` | |
| An image whose size is 0 or above the limit | The image creation functions of `Gpu` | `Device::create_texture_3d` |
| An image in a format that the device does not support for this use | The image creation functions of `Gpu`, `StagedKernel::build`, `add_binding_set` | `Device::create_texture_2d`, `create_texture_3d`, `StagedKernel::build`, `add_binding_set` |
| A shader that uses a feature the device does not have | `Pipeline::create`, `StagedKernel::build` | `Pipeline::create`, `StagedKernel::build` |

`record_sequence` only records, so it refuses nothing. If your engine records with this function and submits the work itself, the engine has to check
the group counts. The group counts of indirect dispatches are written by the GPU, so neither the runtime nor the engine can see them.

## Record a trail in an engine

`run_sequence` records a trail by itself. If your engine records with `record_sequence` and submits the work itself, pass a `Breadcrumbs` object.

```cpp
#include <yiri/runtime_vk.hpp>

#include <stdexcept>

void record_traced(const yiri::vk::Gpu& gpu, const std::vector<yiri::vk::Step>& steps,
                   VkCommandBuffer cmd, yiri::vk::Breadcrumbs& crumbs) {
  if (auto st = crumbs.begin(gpu, static_cast<uint32_t>(steps.size()) * 2); !st.ok()) {
    throw std::runtime_error(st.error);
  }
  yiri::vk::record_sequence(gpu, cmd, steps, crumbs);
}
```

- When your engine creates the device, enable `VK_AMD_buffer_marker` and set `ExternalDevice::buffer_marker` to `true`. To get the driver's report as
  well, also enable `VK_EXT_device_fault` and set `device_fault` to `true`. Do not set a field to `true` if you have not enabled the extension.
- Without `YIRI_GPU_TRACE=1`, `begin` does nothing, and the recorded commands are the same as without a trail.
- The `Breadcrumbs` object has to live until the GPU has finished the command buffer.
- If the fence does not signal or the device is lost, print `crumbs.trail()`. If there is no trail, it says why.
- `yiri::vk::device_fault_report(gpu, true)` returns the driver's report. Pass `true` as the second argument only if Vulkan has returned
  `VK_ERROR_DEVICE_LOST`. Querying a device that is not lost violates the Vulkan specification.

## What remains unknown

- The trail only tells you the stage. It cannot tell you which group or which ray in that stage. To find out, have the kernel write intermediate
  values to a buffer.
- The trail is in the program's memory. If the program crashes for another reason, such as an access violation, the trail is lost too.
- The trail and the driver's report have been checked only on an AMD Radeon RX 9070 XT. What they look like on devices from other vendors has not been
  checked.
