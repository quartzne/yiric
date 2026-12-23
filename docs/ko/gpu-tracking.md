# GPU가 멈추거나 장치를 잃을 때

디스패치가 끝나지 않거나 장치를 잃었을 때 어느 스테이지가 원인인지 찾는 방법을 설명합니다. 앞의 절들은 참조 런타임(`yiri::runtime_vk`,
`yiri::runtime_dx12`)을 쓰는 프로그램에 해당합니다. `yiri_bench`와 뷰어도 이 런타임을 씁니다. 자기 RHI로 디스패치하는 엔진이라면
[원인을 좁히는 순서](#원인을-좁히는-순서)부터 읽어도 됩니다. 디스패치와 배리어의 규칙은 [호스트 계약](host-contract.md)에 있습니다.

## 환경 변수

| 변수 | 런타임 | 하는 일 |
|---|---|---|
| `YIRI_GPU_TRACE=1` | Vulkan | 스테이지마다 GPU가 지나간 자취를 남기고, 실패하면 오류 메시지에 붙입니다 |
| `YIRI_GPU_TIMEOUT_MS=5000` | Vulkan | 제출한 일이 끝나기를 기다리는 시간(밀리초). 기본은 60000이고, 0이면 끝없이 기다립니다 |
| `YIRI_D3D12_DEBUG=1` | D3D12 | 디버그 레이어와 GPU 기반 검증을 켭니다 |

```bash
YIRI_GPU_TRACE=1 YIRI_GPU_TIMEOUT_MS=5000 ./build/yiri_bench
```

PowerShell에서는 `$env:YIRI_GPU_TRACE = "1"`처럼 변수를 먼저 설정하고 프로그램을 실행하세요.

## Vulkan

### 오류 메시지

실패는 두 가지로 나타납니다. 시간 안에 끝나지 않으면 이런 메시지가 나옵니다.

```text
submit 'run_sequence' did not finish in time (VK_TIMEOUT). The device is still busy or hung.
  set YIRI_GPU_TIMEOUT_MS to wait longer, or 0 to wait forever
  set YIRI_GPU_TRACE=1 to record how far the work got
```

장치를 잃으면 첫 줄이 다릅니다.

```text
the device was lost during 'run_sequence'
  set YIRI_GPU_TRACE=1 to record how far the work got
```

따옴표 안의 이름은 어느 제출인지 알려 줍니다. Windows는 GPU가 응답하지 않으면(기본 2초) 드라이버를 다시 시작하므로, 멈춘 디스패치도 대개 두 번째
메시지로 나옵니다. 이때 화면이 잠깐 꺼졌다 켜지고 GPU를 쓰던 다른 프로그램도 영향을 받을 수 있습니다.

시간이 초과되면 런타임은 그 제출을 위해 만든 커맨드 버퍼, 펜스, 쿼리 풀을 해제하지 않고 남겨 둡니다. GPU가 아직 쓰고 있을 수 있기 때문입니다. 커널에
바인딩한 버퍼와 텍스처도 같은 이유로 해제하면 안 됩니다. 어느 메시지가 나오든 그 장치로 계속하지 말고 프로그램을 끝내세요.

### 자취 읽기

`YIRI_GPU_TRACE=1`이면 메시지 뒤에 자취가 붙습니다. 바운스가 4번인 `sort: "none"` 커널이 두 번째 바운스에서 멈추면 이런 모양이 됩니다.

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

스테이지마다 두 줄이고 디스패치한 순서대로 나옵니다. `ok`는 그 스테이지까지 모두 끝났다는 뜻입니다. 그래서 `ok`가 `MISSING`인 첫 스테이지가 멈춘
곳입니다. `->`는 GPU가 그 스테이지의 명령을 읽기 시작했다는 뜻일 뿐이라, 앞의 스테이지가 끝나지 않았는데 다음 `->`가 `passed`일 수도 있습니다. 이름이
같은 스테이지가 여럿이면 순서로 몇 번째 바운스인지 셉니다. 프레임을 [구간으로 나눠 실행](host-contract.md#프레임을-구간으로-나눠-실행하기)하면
구간마다 이 목록 전체가 반복됩니다.

마지막 줄에 `host-coherent memory, not device-coherent`가 붙으면 끝의 몇 줄은 실제로 지나갔는데도 `MISSING`일 수 있습니다. 보통 메모리에 자취를 남긴
경우입니다. 장치가 `VK_AMD_device_coherent_memory`를 지원하지 않거나, 엔진이 만든 장치를 쓸 때 그렇습니다.

자취는 `VK_AMD_buffer_marker` 확장으로만 남깁니다. 장치가 이 확장을 지원하지 않거나 엔진이 만든 장치에서 켜지 않았으면, 자취 대신 이유가 나옵니다.

```text
  YIRI_GPU_TRACE=1 is set, but there is no record of how far the work got: VK_AMD_buffer_marker is not enabled on this device
```

장치가 지원하는지는 테스트 하나로 확인할 수 있습니다.

```bash
ctest --test-dir build -C Release -R "^gpu_trace$" -V
```

### 드라이버의 설명

장치를 잃었고 장치가 `VK_EXT_device_fault`를 지원하면 드라이버가 준 정보가 자취 앞에 나옵니다.

```text
  driver says: <description>
  fault address 0x<address> (precision 0x<bytes>), type <n>
  vendor: <description> (code <n>, data <n>)
```

`type`은 1이 잘못된 읽기, 2가 잘못된 쓰기, 3이 잘못된 실행이고, 4부터 6까지는 명령 포인터에 관한 것입니다(`VkDeviceFaultAddressTypeEXT`). 읽기나
쓰기면 해제한 리소스나 범위를 벗어난 접근을 먼저 의심하세요. 무한 루프에서는 주소가 나오지 않을 수 있습니다.

장치가 이 확장을 지원하지 않거나 엔진이 만든 장치에서 켜지 않았으면, 이 위치에 드라이버에 묻지 않았다는 한 줄이 나옵니다.

## D3D12

D3D12 런타임에는 자취도 시간 제한도 없습니다. 장치가 제거되면 이유를 나타내는 코드와 그 이름만 나옵니다.

```text
device removed: 0x887A0006 (DXGI_ERROR_DEVICE_HUNG)
```

| 코드 | 이름 | 뜻 |
|---|---|---|
| `0x887A0005` | `DXGI_ERROR_DEVICE_REMOVED` | 장치가 빠졌거나 드라이버가 갱신되었습니다 |
| `0x887A0006` | `DXGI_ERROR_DEVICE_HUNG` | 보낸 명령이 잘못되었거나 끝나지 않아 장치가 멈췄습니다 |
| `0x887A0007` | `DXGI_ERROR_DEVICE_RESET` | 잘못된 명령 때문에 장치를 리셋했습니다 |
| `0x887A0020` | `DXGI_ERROR_DRIVER_INTERNAL_ERROR` | 드라이버 안의 오류 |

같은 커널이 Vulkan에서도 멈추면 Vulkan 쪽에서 자취를 남겨 스테이지를 찾는 것이 빠릅니다. D3D12에서만 멈추면 디버그 레이어를 켜세요.
`YIRI_D3D12_DEBUG=1`이면 `Device::create`가 장치를 만들기 전에 디버그 레이어와 GPU 기반 검증을 켭니다. 이 저장소의 D3D12 프로그램(`yiri_dx12_smoke`,
`yiri_dx12_wave_smoke`, `yiri_dx12_view`)과 `yiri_bench`는 끝날 때 메시지를 셉니다.

```text
yiri: D3D12 debug layer and GPU-based validation on (YIRI_D3D12_DEBUG=1)
yiri_dx12_smoke: D3D12 debug layer: 0 messages (0 corruption, 0 error, 0 warning, 0 dropped over the queue limit; 0 info not counted)
```

메시지가 하나라도 있으면 그 프로그램은 실패로 끝납니다. Windows의 선택적 기능 "그래픽 도구"가 없으면 레이어를 켤 수 없고 `Device::create`가
실패합니다. GPU 기반 검증은 셰이더의 접근을 하나씩 검사하므로 많이 느려집니다. 광선 수를 줄여서 실행하세요. 엔진이 만든 장치는 런타임이 건드리지
않으므로 엔진이 직접 켜야 합니다.

## 원인을 좁히는 순서

1. **스케줄을 바꿔 봅니다.** 같은 소스를 `--schedule megakernel`로 컴파일해 실행합니다. 둘 다 멈추면 커널 본문의 문제입니다. wavefront만 멈추면
   호스트의 할당, 배리어, 간접 디스패치를 봅니다.
2. **일을 줄입니다.** 광선 수를 그룹 하나(예를 들어 64)로 줄입니다. 끝난다면 무한 루프가 아니라 한 번에 보낸 일이 너무 많거나, 일부 광선에서만 생기는
   문제입니다. 광선 수를 다시 늘리되, 끝나는 수와 멈추는 수의 사이를 절반씩 좁혀 가며 멈추기 시작하는 수를 찾습니다.
3. **스테이지를 줄입니다.** 디스패치 목록의 앞부분만 기록하고 하나씩 늘립니다. 멈추기 시작한 스테이지가 원인이거나, 그 앞 스테이지가 쓴 값이
   원인입니다.
4. **검증 레이어를 켭니다.** Vulkan은 `VK_LOADER_LAYERS_ENABLE=VK_LAYER_KHRONOS_validation`으로 켜고, 메시지는 표준 출력에 나옵니다. 레이어는 보고할
   뿐 막지 않으므로 메시지가 나온 뒤에 그대로 멈출 수 있습니다.
5. **셰이더를 검사합니다.** `spirv-val --target-env vulkan1.3 out/k.<entry>.spv`가 메시지 없이 끝나야 합니다. `yiric`이 만든 모듈이 여기서 걸리면
   컴파일러의 결함입니다.
6. **최적화를 끕니다.** `--opt 0`으로 컴파일하면 컴파일러가 최적화하지 않은 코드를 출력합니다. 결과가 달라지면 컴파일러의 결함일 수 있으니, 소스와
   `yiric --version`의 출력을 붙여 이슈를 올립니다.

## 자주 있는 원인

| 증상 | 원인 |
|---|---|
| 첫 `queue` 스테이지에서 멈춥니다 | `prepare_dispatch`와 간접 디스패치 사이의 배리어가 없어서 갱신되기 전의 그룹 수로 디스패치했습니다. 배리어의 뒤쪽에 `DRAW_INDIRECT` 단계가 있는지 확인하세요 |
| 여러 프레임이 겹칠 때만 멈추거나 그림이 깨집니다 | 두 프레임이 같은 생성 버퍼를 함께 씁니다 |
| 해상도를 바꾼 뒤 멈춥니다 | 생성 버퍼나 출력 버퍼, 또는 디스크립터의 범위가 바꾸기 전의 크기입니다 |
| 장면을 바꾼 뒤 멈춥니다 | TLAS를 해제했거나, 빌드가 끝나기 전에 읽었습니다 |
| 광선 수가 많을 때만 실패합니다 | 한 차원의 그룹 수가 장치의 한도를 넘었거나, 한 번에 보낸 일이 Windows의 제한 시간보다 깁니다 |
| 일부 장면에서만 멈춥니다 | 커널의 루프가 끝나지 않습니다 |
| Godot에서 wavefront 커널만 장치를 잃습니다 | Godot가 SPIR-V를 다시 최적화하면서 루프를 망가뜨립니다. Godot를 `--generate-spirv-debug-info` 인자로 실행하세요 |

끝나지 않는 루프는 대개 조건이 실수일 때 나옵니다. 값이 NaN이면 비교가 거짓이 되어 빠져나가는 조건이 영영 충족되지 않습니다. 횟수의 한도를 정한
`for`로 쓰면 멈추지 않습니다.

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

버퍼의 첨자는 실행할 때 검사되지 않습니다. `buf[i]`가 범위를 벗어나면 장치에 따라 0이 읽히기도 하고 장치를 잃기도 합니다. `i < buf.len()`인지 먼저
확인하세요. 고정 크기 배열과 벡터의 첨자는 컴파일러가 마지막 원소로 고정하므로 여기에 해당하지 않습니다.

## 제출하기 전에 거르는 것

범위를 벗어난 복사나 너무 큰 디스패치는 검증 레이어가 보고만 하고, 드라이버까지 가면 GPU 전체가 리셋될 수 있습니다. 그래서 런타임은 틀린 것이 분명한
요청을 제출하기 전에 오류로 돌려줍니다. 이 검사는 끌 수 없습니다.

```text
in 'path_trace_init': refusing to dispatch 129600 groups on x; this device allows 65535.
```

| 거르는 것 | Vulkan | D3D12 |
|---|---|---|
| 한도를 넘는 그룹 수 | `run_sequence`, `run_sequence_timed`, `Pipeline::dispatch_timed` | `Queue::run_sequence`, `run_sequence_gpu`, `run_sequence_timed` |
| 파이프라인이 없는 스텝 | `run_sequence`, `run_sequence_timed` | `Queue::run_sequence`, `run_sequence_gpu`, `run_sequence_timed` |
| 없는 바인딩 세트를 가리키는 스텝 | `run_sequence`, `run_sequence_timed` | |
| 0이 아닌 그룹에서 시작하는데 파이프라인을 그 용도로 만들지 않은 스텝 | `run_sequence`, `run_sequence_timed` | |
| 그룹 수가 0인 디스패치 | `run_sequence_timed`, `Pipeline::dispatch_timed` | |
| push 상수의 바이트 수가 파이프라인과 다른 스텝 | `run_sequence_timed` | |
| 버퍼 밖을 읽거나 복사하기 | `Gpu::read_back_bytes`, `read_back_staged_bytes`, `read_buffer_float4` | `read_buffer`, `copy_buffer` |
| 버퍼 밖에 쓰기 | `Gpu::write_u32` | |
| 이미지 밖을 읽기 | `Gpu::read_image_float4` | |
| 크기가 0이거나 한도를 넘는 이미지 | `Gpu`의 이미지 생성 함수 | `Device::create_texture_3d` |
| 장치가 그 용도로 지원하지 않는 형식의 이미지 | `Gpu`의 이미지 생성 함수, `StagedKernel::build`, `add_binding_set` | `Device::create_texture_2d`, `create_texture_3d`, `StagedKernel::build`, `add_binding_set` |
| 장치에 없는 기능을 쓰는 셰이더 | `Pipeline::create`, `StagedKernel::build` | `Pipeline::create`, `StagedKernel::build` |

`record_sequence`는 기록만 하므로 아무것도 거르지 않습니다. 엔진이 이 함수로 기록해 직접 제출하면 그룹 수는 엔진이 확인해야 합니다. 간접 디스패치의
그룹 수는 GPU가 쓰는 값이라 어느 쪽도 볼 수 없습니다.

## 엔진에서 자취 남기기

`run_sequence`는 스스로 자취를 남깁니다. 엔진이 `record_sequence`로 기록해 직접 제출한다면 `Breadcrumbs`를 넘기세요.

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

- 엔진이 장치를 만들 때 `VK_AMD_buffer_marker`를 켜고 `ExternalDevice::buffer_marker`를 `true`로 설정합니다. 드라이버의 설명까지 받으려면
  `VK_EXT_device_fault`도 켜고 `device_fault`를 `true`로 설정합니다. 켜지 않은 것을 켰다고 표시하면 안 됩니다.
- `YIRI_GPU_TRACE=1`이 아니면 `begin`은 아무것도 하지 않고, 기록되는 명령도 자취가 없을 때와 같습니다.
- `Breadcrumbs`는 GPU가 그 커맨드 버퍼를 끝낼 때까지 살아 있어야 합니다.
- 펜스가 신호하지 않거나 장치를 잃으면 `crumbs.trail()`을 출력합니다. 자취가 없으면 그 이유가 나옵니다.
- `yiri::vk::device_fault_report(gpu, true)`가 드라이버의 설명을 돌려줍니다. 둘째 인자는 Vulkan이 `VK_ERROR_DEVICE_LOST`를 돌려주었을 때만 `true`로
  줍니다. 멀쩡한 장치에 묻는 것은 Vulkan 명세 위반입니다.

## 알 수 없는 것

- 자취로는 어느 스테이지인지까지만 알 수 있습니다. 그 안의 어느 그룹이나 어느 광선인지는 알 수 없습니다. 커널이 버퍼에 중간값을 쓰게 해서 찾으세요.
- 자취는 프로그램의 메모리에 있습니다. 프로그램이 접근 위반 같은 다른 이유로 비정상 종료되면 함께 사라집니다.
- 자취와 드라이버의 설명은 AMD Radeon RX 9070 XT에서만 확인했습니다. 다른 제조사의 장치에서 어떻게 나오는지는 확인하지 않았습니다.
