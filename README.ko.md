<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/yiri-dark.svg">
  <img src="docs/assets/yiri.svg" alt="yiri 아이콘: 눈을 감은 늑대의 옆얼굴" width="120" height="120">
</picture>

[English](README.md) | 한국어 | [日本語](README.ja.md)

# yiri

**실시간 레이 트레이싱 커널을 작성하는 언어**

> [!WARNING]
> **실험적인 프로젝트입니다.** 실제 제품에 쓰인 적이 아직 없고, GPU는 AMD Radeon RX 9070 XT 한 장에서만 시험했습니다. 쓰기 전에 직접 확인해 보세요.

문법은 C 계열이고, 컴파일러 이름은 `yiric`입니다. 커널에는 광선 하나가 무엇을 하는지만 쓰면 됩니다. 셰이더 하나로 실행할지 여러 스테이지로 나눠
실행할지는 어노테이션으로 고르고, 실제로 나누는 일은 컴파일러가 맡습니다. 컴파일하면 Vulkan용 SPIR-V나 D3D12용 DXIL이 나오고, 엔진이 무엇을 바인딩하고
어떤 순서로 디스패치할지를 담은 JSON 매니페스트도 함께 나옵니다. 자기 엔진이나 렌더러에서 컴퓨트 셰이더의 ray query로 광선을 쏘는 그래픽스 프로그래머를
위한 언어입니다.

![갈색 능선이 뻗은 밝은 얼음 평원에 기울어진 얼음판들이 청록색으로 빛나고, 검은 하늘에는 절반 조금 넘게 빛을 받은 목성이 지평선 위에, 그 왼쪽에는 작은 위성 이오가 떠 있는 그림](docs/assets/europa.png)

목성의 위성 유로파의 얼음 벌판입니다. yiri로 쓴 경로 추적기 [`europa.yiri`](samples/render/europa.yiri)가 그렸습니다. 빛은 실제 얼음에서처럼 덩어리
속으로 들어가 흩어지다가 청록색이 되어 나옵니다.

![타일을 붙인 수영장에 유리 구, 금색 구, 주황색 구가 반쯤 물에 잠겨 있고, 가장자리에는 흰 구와 물이 담긴 유리잔이 있는 그림](docs/assets/render.png)

구와 유리가 있는 수영장이며, [`pool.yiri`](samples/render/pool.yiri)가 그렸습니다. 두 그림을 직접 그려 보는 방법과 원리는
[`samples/render`](samples/render/README.ko.md)의 안내에 있습니다.

## 커널 하나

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

[`examples/wavefront-sort.yiri`](examples/wavefront-sort.yiri)에 있는 커널입니다. `// ...`로 줄인 선언은 그 파일에서 볼 수 있습니다. 본문은 광선
하나의 경로를 처음부터 끝까지 따라갑니다. 실행 방식은 `@wavefront` 한 줄과, 정렬할 값을 표시한 `@sort_key`만으로 정해집니다.

| 스케줄 | 소스에 쓰는 것 | 컴파일 결과 |
|---|---|---|
| megakernel | `@wavefront`를 쓰지 않습니다. 써 두었더라도 `--schedule megakernel`을 주면 무시합니다 | 셰이더 1개. 스레드 하나가 바운스 루프를 끝까지 실행합니다 |
| 정렬하는 wavefront | `@wavefront(sort: "material")`와 `@sort_key` | 스테이지 9개. 바운스마다 광선을 쏘아 맞은 것을 큐에 넣고, 키로 정렬한 뒤 셰이딩합니다 |
| 정렬하지 않는 wavefront | `@wavefront(sort: "none")`. `@sort_key`는 뺍니다 | 스테이지 3개. 큐 없이 바운스마다 디스패치를 나눕니다 |

세 방식은 모두 같은 계산을 합니다. 큐와 정렬, 스테이지 사이에 넘기는 광선 상태, 간접 디스패치는 컴파일러가 만들고, 버퍼의 크기와 디스패치 순서는
매니페스트에 기록합니다. 어느 방식이 빠른지는 커널과 장면에 달려 있습니다. yiri에서는 커널을 다시 쓰지 않고도 스케줄을 바꿔 가며 측정해 볼 수 있습니다.

## 측정 결과

Vulkan에서 yiri로 쓴 커널 3개는 같은 계산을 손으로 쓴 HLSL보다 1%~6.5% 빨랐습니다. HLSL에는 없는 광선 플래그를 컴파일러가 더하기 때문입니다. 어느
스케줄이 빠른지는 셰이딩 비용에 따라 달랐습니다. 셰이딩이 가벼운 커널에서는 megakernel이, 무거운 커널에서는 정렬하는 wavefront가 빨랐습니다.

모든 값은 AMD Radeon RX 9070 XT 한 장에서 드라이버 32.0.32031.5009로 측정했습니다. 따로 적지 않으면 광선은 1,048,576개입니다. 시간은 모두 GPU
타임스탬프로 측정했으며, 따로 적지 않으면 Vulkan에서 `yiri_bench`로 얻은 값입니다. `yiri_bench`는 커널을 미리 실행해 GPU의 클록을 올린 뒤 200번
측정해서 최솟값을 출력합니다.

**손으로 쓴 HLSL과 비교.** 커널 3개(`visibility`, `reflect_gi`, `path_trace_wavefront`)를 megakernel로 컴파일했습니다. 같은 계산을 손으로 쓴
[HLSL](bench/kernels/control)은 `dxc`로 컴파일해, 둘을 Vulkan에서 번갈아 실행했습니다. 출력은 비트 단위로 같았습니다. 아래 표의 값은 HLSL의 시간을
yiri의 시간으로 나눈 것으로, 여섯 번 실행한 결과의 최솟값과 최댓값입니다.

| 커널 | HLSL의 시간 / yiri의 시간 |
|---|---:|
| `visibility` | 101.0%~101.6% |
| `reflect_gi` | 102.8%~104.3% |
| `path_trace_wavefront` | 106.1%~106.5% |

이 차이는 모두 광선 플래그에서 나옵니다. 손으로 쓴 HLSL은 플래그를 쓰지 않습니다. 컴파일러는 이 커널들이 모든 삼각형을 히트로 받아들인다는 것을
알아내고, 그 사실을 플래그로 드라이버에 알려 줍니다. HLSL에도 같은 플래그를 직접 써 넣으면 Vulkan에서는 차이가 사라지고, D3D12에서는 손으로 쓴 경로
추적기가 yiri로 쓴 것보다 장면에 따라 최대 10% 빠릅니다.

**스케줄 비교.** `path_trace_heavy`는 재질마다 셰이딩 비용이 다른 경로 추적기입니다. 재질 번호가 `m`(0~7)이면 셰이딩 루프가 `m × 비용 + 8`번
반복됩니다. 바운스는 두 번이고 장면은 삼각형 16,384개이며, 첫 바운스에서 광선의 절반이 맞습니다. 같은 소스를 megakernel과 정렬하는 wavefront로
컴파일해, 비용을 올려 가며 측정했습니다.

| 비용 | megakernel (ms) | wavefront (ms) | 배율, Vulkan | 배율, D3D12 |
|---:|---:|---:|---:|---:|
| 24 | 0.2549 | 0.4024 | 0.63x | 0.62x |
| 60 | 0.5985 | 0.4467 | 1.34x | 1.40x |
| 120 | 1.1644 | 0.5713 | 2.04x | 2.13x |
| 240 | 2.2494 | 0.8434 | 2.68x | 2.77x |
| 480 | 4.4260 | 1.4090 | 3.14x | 3.21x |
| 960 | 8.8077 | 2.5780 | 3.42x | 3.51x |

배율은 megakernel의 시간을 wavefront의 시간으로 나눈 값입니다. 1보다 크면 wavefront가 빠릅니다. 표의 두 시간은 Vulkan에서 측정했습니다. Vulkan의
수치는 배율까지 모두 `yiri_bench`를 여섯 번 실행한 중앙값이고, D3D12의 배율은 세 번 측정한 중앙값입니다. D3D12의 배율은 한 번에 제출하는 작업이 25
ms쯤 되도록 프레임을 반복해서 측정했습니다. 그래야 두 스케줄에서 그래픽 카드의 클록이 같습니다. 저장소에 있는 `yiri_dx12_wave_smoke` 프로그램은 짧은
작업을 제출하므로, 비용이 24와 60일 때 배율이 0.71x와 1.57x까지 나옵니다.

- Vulkan에서는 비용이 41쯤일 때 두 스케줄의 속도가 같습니다. 셰이딩이 거의 없는 커널에서는 megakernel이 훨씬 빠릅니다. 배율은 `path_trace`(정렬)가
  0.20x, `path_trace_nosort`(정렬 없음)가 0.32x였습니다. 이 두 커널은 그래픽 카드가 최고 클록에 이르도록 긴 부하를 주고 측정했습니다.
  `yiri_bench`에서는 두 배율이 더 높게 나옵니다. megakernel이 너무 짧아서 그래픽 카드가 더 낮은 클록으로 동작하기 때문입니다.
- 삼각형이 4,194,304개인 장면에서는 재질 수와 정렬 버킷 수를 각각 8, 64, 256으로 바꿔 보았고, 9가지 경우 모두 wavefront가 빨랐습니다(Vulkan,
  1.36x~2.23x).
- 광선 상태가 큰 전역 조명 추적기는 megakernel로 0.97 ms, wavefront로 4.5 ms가 걸렸습니다(1280×800, Vulkan, 세 번 측정한 평균). 광선 131,072개씩
  [프레임을 구간으로 나눠 실행](docs/ko/host-contract.md#프레임을-구간으로-나눠-실행하기)하자 wavefront의 시간이 2.9 ms로 줄었습니다. 이 커널은
  저장소에 없습니다.
- 벤치마크의 커널 가운데 난수를 쓰지 않는 것은 두 스케줄의 출력이 비트 단위로 같았습니다. 난수로 방향을 고르는 커널은 평균 1.85e-11만큼 달랐습니다.
  드라이버가 곱셈과 덧셈을 합치는 위치가 셰이더마다 다르기 때문이며, `--fp-contract off`로 컴파일하면 이 커널의 출력도 같았습니다. 모든 커널이 그런
  것은 아닙니다. 전역 조명 추적기처럼 큰 커널에서는 이 옵션을 써도 마지막 자리가 다를 수 있습니다.

**측정하지 않은 것.** 이 컴파일러로 NVIDIA나 Intel GPU에서 측정한 수치는 없습니다. 위의 커널은 전역 조명 추적기만 빼고 모두 벤치마크용으로 만든
것입니다. 렌더러의 한 프레임이나 실제 재질 그래프를 측정한 값은 아닙니다.

Vulkan의 수치는 아래 명령으로 다시 측정할 수 있습니다. 다만 광선 플래그를 써 넣은 HLSL, 전역 조명 추적기, 긴 부하를 주고 측정한 두 배율은 이 명령으로
측정할 수 없습니다. Vulkan SDK와 `dxc`가 있어야 하고([빌드와 설치](#빌드와-설치)), GPU가 Vulkan 1.3과 `VK_KHR_ray_query`를 지원해야 합니다. 표에 있는
D3D12의 배율은 저장소에 없는 별도의 프로그램으로 측정했습니다.

```bash
cmake --build build --config Release --target yiric yiri_bench
./build/yiri_bench
```

## 빌드와 설치

yiri를 직접 빌드하지 않아도 됩니다. [릴리스 페이지](https://github.com/quartzne/yiric/releases)에서 다음 파일을 받을 수 있습니다. `<N>`은 버전
번호입니다.

| 파일 | 용도 |
|---|---|
| `yiri-cli-v<N>-windows-x64-setup.exe` | Windows에서 명령줄로 쓸 때. 설치 프로그램이 `yiric`과 `yiri`를 사용자 폴더에 복사하고 `PATH`에 추가합니다. 관리자 권한은 필요 없습니다 |
| `yiri-cli-v<N>-linux-x64.tar.gz` | Linux에서 명령줄로 쓸 때. 압축을 풀고 그 폴더에서 `./yiri install`을 실행합니다 |
| `yiri-lib-v<N>-windows-x64.zip` | Windows에서 엔진에 넣을 때. 헤더, Release와 Debug용 정적 라이브러리, CMake 패키지, 문서, 샘플이 들어 있습니다 |
| `yiri-lib-v<N>-linux-x64.tar.gz` | Linux에서 엔진에 넣을 때. 들어 있는 것은 Windows용과 같습니다 |

설치 프로그램에는 서명이 없어서 처음 실행할 때 Windows가 경고를 표시하며, 파일의 체크섬은 같은 페이지의 `SHA256SUMS`에 있습니다. 라이브러리 패키지를 쓰는
방법은 [호스트 계약](docs/ko/host-contract.md#cmake-패키지)에서 설명합니다. macOS에서는 소스에서 빌드하세요.

소스에서 빌드하려면 C++20 컴파일러와 CMake 3.20 이상이 필요합니다. 나머지 도구는 있을 때만 쓰이고, 없으면 그 도구가 필요한 부분만 빠집니다.

| 있으면 | 할 수 있는 것 |
|---|---|
| Vulkan SDK | Vulkan 참조 런타임과 GPU 테스트를 빌드하고 `yiri_bench`로 측정합니다. `spirv-val`로 출력을 검증하는 테스트도 추가됩니다 |
| `dxc` | `--target dxil`로 컴파일합니다. `YIRI_DXC`, `PATH`, `VULKAN_SDK` 순서로 찾습니다. Windows용 Vulkan SDK에 들어 있습니다 |
| Windows SDK | D3D12 참조 런타임과 뷰어를 빌드합니다 |
| Python 3, Node.js | 저장소를 검사하는 테스트 몇 개가 추가됩니다 |

```bash
git clone https://github.com/quartzne/yiric
cd yiric
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release -LE runtime --output-on-failure
```

- 이 저장소는 SHA-256 형식을 씁니다. 내려받으려면 Git 2.30 이상이 필요하고, SHA-1을 쓰는 저장소에는 서브모듈로 넣을 수 없습니다.
- Windows에서는 PowerShell에서 실행하세요. 전체 빌드와 테스트는 각각 몇 분씩 걸립니다. `ctest`에 `-j 8`을 주면 테스트를 여덟 개씩 함께 실행합니다.
- 컴파일러만 필요하면 `cmake --build build --config Release --target yiri`로 `yiric`과 `yiri`만 빌드하세요.
- `yiric`, `yiri`, `yiri_bench`는 `build/` 바로 아래에 생깁니다.
- `-LE runtime`은 GPU가 필요한 테스트를 뺍니다. ray query를 지원하는 GPU가 있으면 이 옵션 없이 실행하세요.
- Visual Studio에서는 `--config Release`와 `-C Release`를 빼면 안 됩니다. `-C`가 없으면 `ctest`가 테스트를 실행하지 못합니다. Visual Studio를 쓰면
  CMake가 `CMAKE_BUILD_TYPE`을 쓰지 않는다고 경고하는데, 그대로 두면 됩니다.
- 필요 없는 부분은 구성할 때 뺄 수 있습니다. `-DYIRI_BUILD_RUNTIME=OFF`는 참조 런타임을, `-DYIRI_BUILD_BENCH=OFF`는 벤치마크를,
  `-DYIRI_BUILD_VIEW=OFF`는 Windows용 뷰어와 D3D12 시험 프로그램(`yiri_dx12_smoke`, `yiri_dx12_wave_smoke`)을 뺍니다.

빌드한 yiri를 명령줄에서 쓰려면 `yiri install`로, 엔진에서 쓰려면 `cmake --install`로 설치하세요.

```bash
./build/yiri install
cmake --install build --config Release --prefix "$PWD/inst"
```

`yiri install`은 `yiri`와 `yiric`을 사용자 폴더에 복사합니다. Windows에서는 `PATH`에도 추가하므로 새 터미널을 열기만 하면 됩니다. Linux와 macOS에서는
설치가 끝날 때 출력되는 한 줄(`. "$HOME/.yiri/env"`)을 셸의 시작 파일에 직접 넣으세요. `cmake --install`은 두 프로그램과 함께 헤더, 정적 라이브러리,
CMake 패키지를 설치합니다. 두 프로그램에는 C++ 런타임이 들어 있어서 Visual C++ 재배포 패키지가 없는 컴퓨터에서도 실행됩니다.

`yiri doctor`는 이 컴퓨터에서 SPIR-V 컴파일, DXIL 컴파일, GPU 실행이 되는지 알려 줍니다. 안 되는 것이 있으면 이유와 설치해야 할 것도 함께 출력합니다.

## 첫 커널

```bash
yiri init hello                                 # hello/kernel.yiri
yiric hello/kernel.yiri -o out/hello            # out/hello.trace_visibility.spv, out/hello.yiri.json
yiri plan out/hello.yiri.json --rays 1048576    # 엔진이 준비할 것과 디스패치 순서

yiric examples/wavefront-sort.yiri -o out/wf    # 스테이지 9개
yiric examples/wavefront-sort.yiri --schedule megakernel -o out/wf_mega    # 같은 소스, 셰이더 1개
yiri list out/wf.yiri.json                      # 스케줄과 스테이지
```

설치하지 않았다면 `./build/yiri`와 `./build/yiric`으로 실행하세요. [시작하기](docs/ko/getting-started.md)에서 이 과정을 하나씩 설명하고, 커널을
wavefront로 바꾸는 방법까지 보여 줍니다.

## 엔진에서 쓰기

게임에는 컴파일된 셰이더와 매니페스트를 넣습니다. 컴파일러는 넣지 않아도 됩니다([게임에 넣을 파일](docs/ko/host-contract.md#게임에-넣을-파일)).

매니페스트에는 커널마다 디스패치할 스테이지와 바인딩할 리소스가 적혀 있습니다. 다음은 `out/wf.yiri.json`의 `stages`와 `bindings`에서 한 줄씩 옮긴
것입니다.

```text
{ "entry": "path_trace_shade", "dispatch": "queue", "per_bounce": true }
{ "slot": 7, "name": "yiri_path_trace_state", "kind": "buffer", "generated": true, "stride": 36, "domain": "rays" }
```

첫째 줄은 바운스마다 간접 디스패치로 실행되는 셰이딩 스테이지입니다. 둘째 줄은 광선마다 36바이트를 쓰는 버퍼를 만들어 7번 슬롯에 바인딩하라는
뜻입니다. 스테이지를 나누려고 컴파일러가 만든 버퍼에는 이렇게 `"generated": true`가 붙고, 할당은 호스트가 합니다. 이 커널에는 그런 버퍼가 7개 있으며,
안에 무엇이 들어 있는지는 몰라도 됩니다. 나머지는 소스에 `resource`로 선언한 것이며 엔진이 이름을 보고 채웁니다. 슬롯은 Vulkan에서는
디스크립터 세트 0의 binding 번호, D3D12에서는 레지스터 번호가 됩니다.

JSON을 직접 읽어도 되고, C++ 라이브러리 `yiri::manifest`를 써도 됩니다. 이 라이브러리는 GPU API를 호출하지 않습니다. 할당할 바이트 수와 디스패치
목록을 계산해 주면 엔진이 자기 RHI로 실행합니다. 아래 예에서 `allocate`, `dispatch`, `dispatch_indirect`는 엔진의 함수입니다.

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

Vulkan과 D3D12의 참조 런타임(`yiri::runtime_vk`, `yiri::runtime_dx12`)은 할당부터 디스패치와 배리어까지 직접 하는 라이브러리입니다. 엔진의 장치와
커맨드 버퍼를 넘겨받아 쓸 수 있습니다. 엔진이 지켜야 하는 모든 규칙은 [호스트 계약](docs/ko/host-contract.md)에 있습니다.
[`samples/render`](samples/render/README.ko.md)는 커널을 Vulkan에서 실행해 그림을 저장하는 완전한 예이고,
[`samples/host-plan`](samples/host-plan)은 매니페스트만 읽는 작은 예입니다.

## 문서

| 문서 | 내용 |
|---|---|
| [시작하기](docs/ko/getting-started.md) | 빌드부터 wavefront 커널까지 따라 하기 |
| [언어 명세](docs/ko/language.md) | 문법, 타입, 내장 함수, 스케줄의 규칙 |
| [예제](examples/README.ko.md) | 기능을 하나씩 보여 주는 작은 커널 |
| [명령줄 도구](docs/ko/cli.md) | `yiric`과 `yiri`의 옵션, 환경 변수, 기계가 읽는 진단 |
| [호스트 계약](docs/ko/host-contract.md) | 매니페스트를 읽어 엔진에서 커널을 실행하는 방법 |
| [행동 강령](docs/ko/code-of-conduct.md) | 기여할 때 지킬 규칙. 코딩 에이전트를 쓸 때의 규칙도 있습니다 |
| [문서 목록](docs/ko/README.md) | 나머지 문서 전부. 컴파일러의 구조, 호환, XML, GPU가 멈췄을 때 |

## 상태

- **버전.** 패키지 v1, 언어 v1, 매니페스트 schema 1, XML 교환 형식 1입니다. 릴리스는 차례로 세며, 무엇을 바꾸든 번호가 1씩 오릅니다. 지금 컴파일되는
  소스는 이후의 모든 버전에서 같은 뜻으로 계속 컴파일되고, 명령줄, 매니페스트, XML, 설치되는 헤더와 CMake 패키지의 호환도 깨지 않습니다. 자세한 내용은
  [버전과 호환](docs/ko/compatibility.md)에 있습니다.
- **운영체제.** Windows에서 개발합니다. CI는 Windows의 MSVC, Ubuntu의 GCC와 Clang으로 빌드하고 테스트합니다. CI의 컴퓨터에는 GPU가 없습니다. 그래서
  Linux에서는 Vulkan 런타임을 빌드만 했고 커널을 실행해 본 적은 없습니다. macOS에서는 가끔만 테스트합니다. 마지막으로 테스트한 것은 v1 직전의
  개발 버전이며, Apple 실리콘에서 Clang으로 빌드해 모든 테스트를 통과했습니다. macOS에서는 런타임을 빌드하지 않습니다. D3D12 런타임과 뷰어는
  Windows에서만 빌드합니다.
- **GPU.** 광선을 쏘는 커널에는 Vulkan의 `VK_KHR_ray_query`나 D3D12의 레이 트레이싱 티어 1.1이 필요합니다. 출력하는 SPIR-V가 1.6이므로 Vulkan은 1.3
  이상이어야 합니다. 이 컴파일러의 출력을 측정하고 테스트한 GPU는 AMD Radeon RX 9070 XT뿐입니다.
- **Godot.** Godot 4.8에서 wavefront 커널을 실행하려면 Godot를 `--generate-spirv-debug-info`로 시작해야 합니다. 기본 설정의 Godot는 SPIR-V를 다시
  최적화하다가 스테이지의 루프를 망가뜨리고, 그 결과 장치를 잃습니다. 커널은 `--spirv-entry-main`으로 컴파일하세요.
- **범위.** 컴퓨트 셰이더의 ray query만 다룹니다. 레이 트레이싱 파이프라인(raygen, closest hit 셰이더), 창, 카메라, 장면 관리는 없습니다. D3D12 참조
  런타임을 다른 엔진의 프레임 안에서 실행해 본 적은 없습니다.

## 라이선스

[BSD 3-Clause](LICENSE). Copyright (c) 2026, quartzne.

yiri로 컴파일한 셰이더와 매니페스트는 만든 사람의 것이고, yiri의 라이선스 표기가 필요 없습니다. 정렬이나 큐처럼 컴파일러가 셰이더에 더한 코드도
마찬가지입니다. 디노이저는 예외입니다. [`lib/yiri-Denoiser`](lib/yiri-Denoiser/README.ko.md)의 커널을 컴파일한 셰이더를 배포할 때는
[`LICENSE`](LICENSE)의 내용을 함께 넣으세요.
