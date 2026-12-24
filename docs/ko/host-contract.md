# 호스트 계약

이 문서는 `yiric`이 만든 셰이더와 매니페스트(`*.yiri.json`)를 엔진에서 실행하는 데 필요한 것을 설명합니다. 버퍼를 얼마나 할당하는지, 무엇을 어느
슬롯에 바인딩하는지, 어떤 순서로 디스패치하는지, 배리어를 어디에 넣는지를 다룹니다. Vulkan이나 D3D12를 아는 엔진 프로그래머를 위한 문서입니다. 커널을
쓰는 방법은 [언어 명세](language.md)에, 컴파일하는 방법은 [명령줄 도구](cli.md)에 있습니다.

엔진이 고를 수 있는 방법은 세 가지이고 규칙은 모두 같습니다.

- JSON을 직접 읽고 이 문서대로 기록합니다.
- C++ 라이브러리 `yiri::manifest`로 읽고, `yiri::plan_kernel`이 계산한 할당과 디스패치를 엔진의 RHI로 옮깁니다. 이 라이브러리는 GPU API를 호출하지
  않습니다.
- 참조 런타임 `yiri::runtime_vk`(Vulkan)나 `yiri::runtime_dx12`(D3D12)를 링크합니다.

## 받는 파일

```text
yiric kernel.yiri -o out/k                  # out/k.yiri.json, out/k.<entry>.spv
yiric kernel.yiri --target dxil -o out/k    # out/k.yiri.json, out/k.<entry>.dxil
```

셰이더 파일은 스테이지마다 하나이고, `<entry>`는 매니페스트의 `stages[].entry`입니다. 두 타깃이 출력하는 매니페스트는 같습니다. SPIR-V 모듈의 엔트리
이름도 `<entry>`입니다. `--spirv-entry-main`을 주면 모듈 안의 이름만 모두 `main`이 되고, 파일 이름과 매니페스트는 그대로입니다.

### 게임에 넣을 파일

커널은 게임을 빌드할 때 컴파일하고, 게임에는 그 결과만 넣으세요. 컴파일러는 넣지 않아도 됩니다.

| 파일 | 게임에 넣나요? |
|---|---|
| 매니페스트와 거기 적힌 셰이더(`.spv`나 `.dxil`) | 넣습니다 |
| `yiri::manifest`, `yiri::runtime_vk`, `yiri::runtime_dx12` | 정적 라이브러리입니다. 링크하면 실행 파일에 들어가므로 따로 넣을 DLL이 없습니다 |
| `yiric`과 `dxc` | 넣지 않습니다 |

예외는 게임이 직접 커널을 컴파일하는 경우입니다. 모드를 지원하거나 게임을 켜 둔 채 셰이더를 다시 읽는 기능이 그런 예입니다. 그때는 `yiric`도 넣으세요.
파일 하나이고 설치할 필요가 없습니다. `dxc`는 `--target dxil`을 쓸 때만 필요합니다.

셰이더와 매니페스트에는 라이선스 표기가 필요 없지만, 디노이저([`lib/yiri-Denoiser`](../../lib/yiri-Denoiser/README.ko.md))를 컴파일한 셰이더는
예외입니다. 프로그램에 그런 셰이더나 이 라이브러리, `yiric`이 들어 있으면 [`LICENSE`](../../LICENSE)의 내용을 함께 넣으세요. `yiric`을 넣는다면
[`NOTICE.md`](../../NOTICE.md)의 내용도 넣으세요.

## 할 일

커널을 읽을 때 한 번 합니다.

1. 매니페스트를 읽고 [읽을 때 확인할 것](#읽을-때-확인할-것)을 검사합니다.
2. `bindings`로 Vulkan 파이프라인 레이아웃이나 D3D12 루트 시그니처를 만듭니다. 한 커널의 스테이지는 모두 같은 것을 씁니다.
3. 스테이지마다 셰이더 파일로 컴퓨트 파이프라인을 만듭니다.
4. `"generated": true`인 버퍼를 만듭니다. 크기는 광선 수가 정합니다.

프레임마다 합니다.

1. 커널의 `resource` 이름으로 엔진의 리소스를 찾아 슬롯에 바인딩합니다.
2. 스테이지를 [정해진 순서](#순서)로 디스패치하고 스테이지 사이마다 배리어를 넣습니다.
3. 결과를 읽는 작업 앞에 배리어를 넣습니다.

## 장치가 지원해야 하는 것

장치에 없는 기능을 쓰는 셰이더를 드라이버에 넘기면 원인을 알기 어려운 오류로 실패하거나 프로그램이 비정상 종료됩니다. 직접 디스패치하는 엔진은 아래의 것을 먼저 확인해야 합니다. 참조 런타임은 스스로 확인하고 없는 기능이 있으면 그 이름을 알려 주며 거부합니다.
Vulkan 런타임은 스레드 그룹이 장치의 `maxComputeWorkGroupSize`나 `maxComputeWorkGroupInvocations`를 넘을 때도 거부합니다.

### Vulkan

모듈은 항상 SPIR-V 1.6입니다. 그래서 Vulkan 1.3 장치와 1.3 이상의 `apiVersion`이 필요합니다. 그 밖의 기능은 커널이 쓰는 것만 켜면 됩니다. 무엇이
필요한지는 모듈의 `OpCapability`에 나옵니다.

| 커널이 쓰는 것 | `OpCapability` | 필요한 것 |
|---|---|---|
| ray query | `RayQueryKHR`. 많은 커널에는 `RayTraversalPrimitiveCullingKHR`도 붙으며, 이것도 `rayQuery` 기능에 포함됩니다 | `VK_KHR_ray_query`의 `rayQuery`, `VK_KHR_acceleration_structure`의 `accelerationStructure` |
| `@wavefront(sort: "material")` | `GroupNonUniform`, `GroupNonUniformBallot`. `--wave-queue parity`로 컴파일하면 붙지 않습니다 | 컴퓨트 셰이더의 서브그룹 basic, ballot 연산 |
| `wave_lane`, `wave_active_sum` | `GroupNonUniform`, `GroupNonUniformArithmetic` | 서브그룹 basic, arithmetic 연산 |
| `half` | `Float16`. 버퍼에 두면 `StorageBuffer16BitAccess`나 `UniformAndStorageBuffer16BitAccess` | `shaderFloat16`과 같은 이름의 16비트 저장 기능 |
| 저장 형식을 적은 텍스처 | `StorageImageExtendedFormats`. `r32_float`, `r32_uint`, `rgba32_float`, `rgba16_float`, `rgba8_unorm`, `rgba8_snorm`에는 붙지 않습니다 | `shaderStorageImageExtendedFormats` |
| 저장 형식을 적지 않은 `rwtexture2d`, `rwtexture3d` | 읽으면 `StorageImageReadWithoutFormat`, 쓰면 `StorageImageWriteWithoutFormat`. 성분 하나만 대입하면 둘 다 붙습니다 | `shaderStorageImageReadWithoutFormat`, `shaderStorageImageWriteWithoutFormat`. Vulkan 1.3에서는 이 기능이 없어도, 바인딩하는 이미지의 형식이 `VK_FORMAT_FEATURE_2_STORAGE_READ_WITHOUT_FORMAT_BIT`와 `VK_FORMAT_FEATURE_2_STORAGE_WRITE_WITHOUT_FORMAT_BIT`를 지원하면 됩니다 |

정렬하는 커널에는 직접 선언한 버퍼 말고도 [컴파일러가 만든 버퍼](#컴파일러가-만든-버퍼)가 최대 13개 필요하며, 이것도 모두 스토리지 버퍼입니다.
파이프라인 레이아웃마다 커널의 바인딩이 모두 들어가므로, 스토리지 버퍼의 수를 `maxPerStageDescriptorStorageBuffers`와 비교하세요. 컴파일러는 이것을
검사하지 않습니다.

### D3D12

DXIL은 `cs_6_5` 프로파일입니다. ray query를 쓰면 레이 트레이싱 티어 1.1, `sort: "material"`이나 `wave_*`를 쓰면 `WaveOps`, `half`를 쓰면
`Native16BitShaderOpsSupported`가 필요합니다. `sort: "material"`은 `--wave-queue parity`로 컴파일하면 `WaveOps` 없이도 실행됩니다. DXIL에는 루트
시그니처가 들어 있지 않으므로 호스트가 만들어야 합니다.

## 매니페스트의 필드

기계가 읽는 스키마는 [`schema/yiri-manifest-v1.schema.json`](../../schema/yiri-manifest-v1.schema.json)입니다. 이후 버전에서도 필드의 뜻은 바뀌지
않지만 필드가 더해질 수는 있습니다. 모르는 필드는 무시하세요. 스키마 파일도 모르는 필드를 허용하므로, 엔진의 로더가 이 파일로 검사해도 나중에 더해진 필드에서
실패하지 않습니다.

### 루트

| 필드 | 값 | 뜻 |
|---|---|---|
| `schema` | `1` | 매니페스트의 버전. 1이 아니면 읽지 마세요 |
| `kernels` | 배열 | 소스 파일에 선언한 순서의 커널 |

### `kernels[]`

| 필드 | 값 | 있을 때 | 뜻 |
|---|---|---|---|
| `name` | 문자열 | 항상 | 커널 함수의 이름 |
| `schedule` | `"megakernel"`, `"wavefront"` | 항상 | 컴파일된 스케줄 |
| `numthreads` | 정수 3개 | 항상 | 커널의 `@numthreads`. 그룹 수를 계산할 때 씁니다 |
| `stages` | 배열 | 항상 | 디스패치할 스테이지 |
| `bindings` | 배열 | 항상 | 이 커널이 쓰는 리소스와 컴파일러가 만든 버퍼 |
| `bounces` | 1 이상의 정수 | wavefront | `per_bounce` 스테이지를 반복하는 횟수 |
| `sort` | `"material"`, `"none"` | wavefront | 히트를 정렬하는지 여부 |
| `fused` | `true` | `sort`가 `"none"`일 때 | 광선을 쏘는 일과 셰이딩을 한 스테이지에서 합니다 |
| `sort_buckets` | 1~1024. `--target hlsl`과 `dxil`에서는 255까지 | `sort`가 `"material"`일 때 | 정렬 버킷 수. `stride`에 이미 반영되어 있으므로 버퍼 크기를 따로 계산하지 않아도 됩니다 |
| `capacity` | 1 이상의 정수 | 커널이 `@wavefront(capacity: …)`를 적었을 때 | 큐 버퍼의 원소 수 |
| `queue` | 문자열 | wavefront | 큐의 이름. 디스패치에는 쓰지 않습니다 |

### `stages[]`

| 필드 | 값 | 뜻 |
|---|---|---|
| `entry` | 문자열 | 셰이더 파일 이름의 가운데 부분이자 SPIR-V 엔트리 이름 |
| `dispatch` | `"rays"`, `"extent"`, `"queue"`, `"single"` | 그룹 수를 정하는 방법. [그룹 수](#그룹-수)에서 설명합니다 |
| `per_bounce` | 불리언 | `true`면 바운스마다 디스패치합니다 |
| `rounds` | 0 이상의 정수. 선택 필드이고 `per_bounce` 스테이지에만 있습니다 | 첫 바운스부터 세어 이 수만큼의 바운스에만 할 일이 있습니다. 그 뒤의 바운스에서는 스테이지를 빼도 됩니다. 0이면 할 일이 전혀 없습니다. 필드가 없으면 바운스마다 할 일이 있습니다. [순서](#순서)에서 설명합니다 |

### `bindings[]`

| 필드 | 값 | 있을 때 | 뜻 |
|---|---|---|---|
| `slot` | 정수 | 항상 | Vulkan의 binding 번호이자 D3D12의 레지스터 번호 |
| `name` | 문자열 | 항상 | 커널의 `resource` 이름. 컴파일러가 만든 버퍼는 `yiri_`로 시작합니다 |
| `kind` | 아래 표 | 항상 | 리소스의 종류 |
| `generated` | 불리언 | 항상 | `true`면 호스트가 만드는 버퍼, `false`면 엔진이 이름으로 채우는 리소스 |
| `stride` | 정수(바이트) | `buffer`, `constant`, `push`. 원소에 `half`나 `ray`가 있으면 없습니다 | `buffer`는 원소 간격, `constant`와 `push`는 블록 전체의 크기 |
| `domain` | `"rays"`, `"queue"`, `"single"`, `"indirect"` | `generated`가 `true`일 때 | 원소 수를 정하는 방법. [컴파일러가 만든 버퍼](#컴파일러가-만든-버퍼)에서 설명합니다 |
| `format` | 형식 이름 | 커널이 텍스처의 저장 형식을 적었을 때 | 바인딩하는 이미지가 이 형식이어야 합니다 |

### 읽을 때 확인할 것

`yiri::Manifest::from_json`과 `yiri validate`는 다음을 어긴 매니페스트를 거부합니다. JSON을 직접 읽는 엔진도 같은 것을 검사해야 합니다.

- `schema`는 1이고, `numthreads`는 1 이상의 정수 3개입니다. `capacity`는 1 이상, `sort_buckets`는 1~1024입니다.
- megakernel의 스테이지는 1개입니다. `sort: "none"`은 `fused: true`이고 스테이지가 3개입니다. `sort: "material"`은 스테이지가 9개이고
  `domain: "indirect"`인 바인딩이 있습니다.
- 한 커널 안에서 `slot`은 겹치지 않습니다. 비어 있는 번호는 정상입니다.
- `generated: true`인 바인딩에는 1 이상의 `stride`와 `domain`이 있습니다.
- `rounds`가 있으면 0 이상의 정수입니다.
- `kind: "push"`는 많아야 하나이고, `stride`는 4의 배수로 4~128입니다.
- 모르는 `schedule`, `sort`, `dispatch`, `kind`, `domain`, `format` 값은 오류로 다룹니다.

## 바인딩

### 슬롯

슬롯은 소스 파일에서 `resource`를 선언한 순서이고 0부터 셉니다. 커널이 쓰지 않는 리소스는 그 커널의 `bindings`에 나오지 않지만 나머지의 번호는
당겨지지 않습니다. 그래서 `1, 3, 6`처럼 번호가 빌 수 있습니다. `bindings`에서의 위치가 아니라 `slot`을 쓰세요. 컴파일러가 만든 버퍼는 파일의 모든
리소스 뒤 번호를 받습니다.

모든 스테이지가 같은 번호를 씁니다. 스테이지의 셰이더는 그중 자기가 쓰는 것만 선언하므로, `bindings` 전체로 만든 레이아웃 하나를 모든 파이프라인에
써도 됩니다.

버퍼의 같은 영역을 두 슬롯에 바인딩하고 그중 하나로 쓰면 결과가 정의되지 않습니다. 셰이더는 슬롯마다 다른 버퍼라고 선언하고, 드라이버는 그 선언을 믿고
읽기와 쓰기의 순서를 바꾸기 때문입니다. 두 슬롯에서 모두 읽기만 하면 같은 영역을 바인딩해도 됩니다.

### Vulkan

모두 디스크립터 세트 0에 있고 binding 번호가 `slot`입니다. 개수는 1, 스테이지 플래그는 `VK_SHADER_STAGE_COMPUTE_BIT`입니다.

| `kind` | 디스크립터 종류 | 엔진이 주는 것 |
|---|---|---|
| `accel` | `ACCELERATION_STRUCTURE_KHR` | TLAS |
| `buffer` | `STORAGE_BUFFER` | `VK_BUFFER_USAGE_STORAGE_BUFFER_BIT`로 만든 버퍼 |
| `constant` | `UNIFORM_BUFFER` | `VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT`로 만든 버퍼 |
| `texture2d`, `texture3d` | `SAMPLED_IMAGE` | 뷰와, 디스패치할 때 이미지가 놓여 있을 레이아웃 |
| `rwtexture2d`, `rwtexture3d` | `STORAGE_IMAGE` | 뷰. 레이아웃은 `GENERAL` |
| `sampler` | `SAMPLER` | 샘플러 |
| `push` | 없음 | push 상수. 세트 0에 이 번호의 바인딩을 만들지 않습니다 |

### D3D12

레지스터 번호가 `slot`이고 space는 0입니다. 문자는 종류가 정합니다. 번호는 문자가 달라도 이어지므로 `t0`, `b1`, `u2`처럼 나옵니다.

| `kind` | 레지스터 | 뷰 |
|---|---|---|
| `accel` | `t` | SRV, `RAYTRACING_ACCELERATION_STRUCTURE`. `Location`은 TLAS의 GPU 주소 |
| `texture2d`, `texture3d` | `t` | SRV, `TEXTURE2D`나 `TEXTURE3D` |
| `buffer` | `u` | 구조화 버퍼 UAV. `StructureByteStride`는 매니페스트의 `stride`, `NumElements`는 원소 수 |
| `rwtexture2d`, `rwtexture3d` | `u` | UAV, `TEXTURE2D`나 `TEXTURE3D` |
| `constant` | `b` | CBV. 크기는 `stride`를 256의 배수로 올린 값 |
| `push` | `b` | 루트 상수(`32BIT_CONSTANTS`), `stride / 4`개 |
| `sampler` | `s` | 샘플러 |

`buffer<T>`는 커널이 읽기만 해도 UAV입니다. 버퍼를 `D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS`로 만들고 `UNORDERED_ACCESS` 상태로 두세요. 업로드 힙의
버퍼는 `GENERIC_READ` 상태를 벗어날 수 없으므로 `buffer<T>`에 바인딩하지 못합니다.

## 버퍼의 크기

### 원소의 배치와 `stride`

`buffer<T>`의 원소는 std430으로 배치되고 `stride`는 그 배열 간격입니다. 엔진은 `원소 수 × stride` 바이트를 할당하고, C++ 구조체의 필드를 아래 규칙이
정한 위치에 둡니다. 두 타깃의 배치는 같습니다.

| 타입 | 크기 | 정렬 |
|---|---:|---:|
| `bool`, `int`, `uint`, `float` | 4 | 4 |
| 2성분 벡터 | 8 | 8 |
| 3성분 벡터 | 12 | 16 |
| 4성분 벡터 | 16 | 16 |
| `float3x3` | 48 | 16 |
| `float4x4` | 64 | 16 |
| `hit` | 24 | 8 |
| `T[N]` | `T`의 간격 × `N` | `T`의 정렬 |
| 구조체 | 필드를 정렬에 맞춰 이어 놓고 끝을 구조체의 정렬로 올린 값 | 필드 정렬 가운데 가장 큰 값 |

간격은 크기를 정렬로 올린 값입니다. 그래서 `buffer<float3>`의 `stride`는 12가 아니라 16입니다. `bool`은 0이나 1을 담은 4바이트 정수입니다.

```yiri
struct Light {
    pos: float3,
    power: float,
    color: float3,
}
```

이 구조체의 `stride`는 32이고 C++ 쪽은 이렇게 씁니다.

```cpp
struct Light {
  float pos[3];
  float power;
  float color[3];
  float pad;
};
static_assert(sizeof(Light) == 32);
```

`T`에 `half`나 `ray`가 들어 있으면 매니페스트에 `stride`가 적히지 않습니다. 그때는 위 규칙에 `half`의 크기와 정렬 2, `ray`의 크기 32와 정렬 16을 넣어
계산하세요. `buffer<half>`의 간격은 2입니다.

`constant<T>`는 std140이고 `stride`는 블록 전체의 바이트 수입니다. 위 규칙과 다른 점은 두 가지입니다. 중첩된 구조체와 `hit`의 크기와 정렬을 16의
배수로 올리고, 블록의 끝도 16의 배수로 올립니다. 그래서 블록 안의 `hit`는 32바이트를, `float` 하나가 들어 있는 구조체는 16바이트를 차지합니다. 상수
버퍼 안에는 배열을 둘 수 없습니다.

HLSL이 매니페스트와 다른 위치에 놓는 리소스를 커널이 쓰면 `--target hlsl`과 `--target dxil`이 거부합니다. 위치는 필드마다 비교합니다.

- `buffer<T>`: `T`가 3성분 벡터일 때(HLSL의 간격은 12바이트입니다), `T`에 `float3x3`이 들어 있을 때(HLSL은 열을 12바이트마다 놓습니다). 구조체의 빈
  곳은 컴파일러가 채우므로 신경 쓰지 않아도 됩니다.
- `constant<T>`: 필드의 위치가 달라질 때. HLSL은 필드를 앞의 필드에 이어 붙이고, 16바이트 경계를 넘거나 구조체와 행렬일 때만 다음 16바이트로 옮깁니다.
  `uint` 바로 뒤의 `float3`와, 마지막 16바이트를 다 채우지 않는 구조체 뒤의 `float`가 그런 예입니다. 필드를 더해 빈 곳을 채우거나 큰 필드를 앞에
  두세요.

### 컴파일러가 만든 버퍼

`"generated": true`인 버퍼는 컴파일러가 선언하고 호스트가 할당합니다. 크기는 `원소 수 × stride`이고 원소 수는 `domain`이 정합니다.

| `domain` | 원소 수 | 들어 있는 것 |
|---|---|---|
| `rays` | 광선 수 | 스테이지 사이에 넘기는 광선 상태. 보통 여러 버퍼에 나뉘어 있습니다 |
| `queue` | `capacity`, 없으면 광선 수. 프레임을 [구간으로 나눠 실행](#프레임을-구간으로-나눠-실행하기)하면 한 구간의 광선 수로 충분합니다 | 히트의 작업 항목과 그것을 정렬한 결과 |
| `single` | 1 | 큐 길이와 정렬의 카운터 |
| `indirect` | 3 | 간접 디스패치의 그룹 수 `x`, `y`, `z` |

- 이 버퍼들의 이름, 개수, `stride`는 커널마다, 버전마다 다릅니다. 컴파일러가 광선 상태를 함께 쓰이는 값끼리 나눠 담으므로 `domain: "rays"`인 버퍼가
  여럿일 수 있습니다. 몇 개인지는 몰라도 됩니다. `bindings`를 훑으면서 생성 버퍼를 모두 할당하고 각각의 `slot`에 바인딩하세요.
- 메모리는 GPU 전용이면 됩니다. 호스트가 읽거나 쓸 일이 없고 어떤 내용을 담을지는 컴파일러가 정합니다. 예외가 하나 있습니다. 버퍼
  `yiri_<kernel>_header`의 첫 `uint`는 `prepare_dispatch`가 끝난 뒤부터 지금 바운스의 큐에 들어 있는 항목 수입니다. 이 값을 읽으면 한 바운스에 히트가
  몇 개였는지 알 수 있습니다.
- `domain`이 `indirect`인 버퍼는 Vulkan에서 `VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT`가 더 필요합니다.
- `capacity`가 광선 수보다 작으면 디스패치하지 마세요. 프레임을 구간으로 나눠 실행한다면 한 구간의 광선 수와 비교합니다. 셰이더는 큐가 넘치는지
  검사하지 않습니다. `domain`이 `queue`인 버퍼가 없는 커널의 `capacity`는 아무것도 정하지 않으며, `yiri::plan_kernel`도 보지 않습니다.

### 바인딩하는 범위

디스크립터의 범위(Vulkan의 `range`, D3D12의 `NumElements`)는 `원소 수 × stride`에 정확히 맞춰야 합니다. 큰 버퍼의 일부를 빌려 쓰거나 넉넉히 할당한
버퍼를 바인딩할 때도 마찬가지입니다. 커널의 `buf.len()`은 바인딩된 바이트를 `stride`로 나눈 값이고, wavefront의 스테이지는 광선 상태를 담은 버퍼의
길이로 광선 수를 압니다. `rays` 버퍼의 범위가 광선 수보다 크면 마지막 그룹의 남는 스레드까지 광선으로 실행되고, 작으면 뒤쪽 광선이 오류 없이 빠집니다.

광원이 없는 장면의 광원 목록처럼 원소가 없는 버퍼의 `len()`은 0이어야 합니다. 그런데 길이가 0인 범위는 어느 API로도 바인딩할 수 없습니다. D3D12에서는
리소스 없이 만든 UAV(널 UAV)를 바인딩하세요. Vulkan에서는 `VK_EXT_robustness2`의 `nullDescriptor`를 켜고 `VK_NULL_HANDLE`을 바인딩하세요. 이 기능을 쓸
수 없으면 원소 수를 상수로 따로 넘기세요.

Vulkan에서는 드라이버가 바인딩된 범위를 4바이트 단위로 올려 세기도 합니다. AMD Radeon RX 9070 XT에서 원소가 하나인 `buffer<half>`의 `len()`은 1이
아니라 2입니다. `buffer<half>`의 원소 수가 홀수일 수 있으면 그 수도 상수로 넘기세요.

### 생성 버퍼의 수명

생성 버퍼의 내용은 첫 스테이지부터 마지막 스테이지까지만 쓰입니다. 앞 프레임의 내용은 영향을 주지 않으므로 0으로 채워 둘 필요가 없습니다. 마지막
스테이지가 끝나면 같은 메모리를 다른 용도로 써도 됩니다.

같은 생성 버퍼를 쓰는 두 프레임이 GPU에서 겹치면 안 됩니다. 한 큐에 순서대로 기록하고 사이에 배리어를 넣으면 버퍼는 한 세트로 충분합니다. 서로 다른
큐에서 겹쳐 실행하면 큐마다 한 세트씩 두세요.

## 텍스처와 샘플러

차원은 `kind`에 나타나 있습니다. `texture2d`와 `rwtexture2d`에는 2D 뷰를, `texture3d`와 `rwtexture3d`에는 3D 뷰를 바인딩하세요. 커널은 밉 0만
읽습니다. `.sample`은 LOD 0에서 샘플러로 필터링하고 `.load`는 밉 0의 텍셀을 그대로 읽습니다.

`format`이 있으면 이미지의 형식이 정확히 그것이어야 합니다. 없으면 커널이 읽고 쓰는 타입과 같은 부류(실수, `int`, `uint`)의 형식을 엔진이 고릅니다.

| `format` | Vulkan (`VK_FORMAT_`) | DXGI (`DXGI_FORMAT_`) | 커널의 타입 |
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

D3D12에서 커널이 `rwtexture2d`나 `rwtexture3d`를 읽으면 형식에 따라 장치의 `TypedUAVLoadAdditionalFormats` 지원이 필요합니다.

## 디스패치

### 순서

```text
첫 스테이지                            # per_bounce: false
bounces번 반복:
    per_bounce: true인 스테이지 전부    # stages에 적힌 순서대로
마지막 스테이지                        # per_bounce: false
```

**할 일이 없는 스테이지.** 스테이지에 `rounds`가 있으면, 0부터 센 바운스 번호가 `rounds` 이상인 바운스에서는 그 스테이지와 뒤따르는 배리어를 빼도
됩니다. 이렇게 하면 시간만 줄어듭니다. 이 필드를 모르는 호스트가 모든 스테이지를 실행해도 이때는 셰이더가 아무것도 바꾸지 않으므로 결과는 같습니다.
`yiri::plan_kernel`과 두 참조 런타임은 이런 스테이지를 뺍니다. `sort: "material"` 커널은 대부분 `queue_reset`이 `rounds: 1`, `sort_count`와
`sort_offsets`가 `rounds: 0`이어서, 한 바운스의 디스패치가 7번이 아니라 4번입니다. 광선 상태가 매우 큰 커널은 7개를 모두 쓰고 `rounds`가 없습니다.

megakernel은 스테이지 하나를 한 번 디스패치하고 끝납니다.

스테이지는 바운스 루프의 조건을 다시 검사하지 않습니다. 반복하는 횟수는 호스트가 정하고, 커널에 적힌 횟수가 `bounces`입니다. 루프 앞의 코드가 첫
바운스에 들어 있을 수 있으므로 바운스를 적어도 한 번은 실행하세요. `bounces`보다 적게 실행하면 경로가 그만큼 일찍 끊겨 megakernel과 결과가 달라집니다.
광선이 모두 일찍 끝났는지는 확인할 필요가 없습니다. 끝난 광선의 스레드는 바로 반환하고, 큐가 비면 간접 디스패치의 그룹 수가 0이 됩니다.

### 그룹 수

| `dispatch` | x | y | z |
|---|---|---|---|
| `rays` | `ceil(광선 수 / numthreads[0])` | 1 | 1 |
| `extent` | `ceil(너비 / numthreads[0])` | `ceil(높이 / numthreads[1])` | 1 |
| `single` | 1 | 1 | 1 |
| `queue` | `domain`이 `indirect`인 버퍼에서 읽습니다 | | |

`extent`는 `numthreads`의 y나 z가 1보다 큰 megakernel에만 나옵니다. wavefront의 디스패치는 1차원이고 `numthreads`의 y와 z가 1입니다. 그 밖의
megakernel은 `rays`입니다.

광선 수가 `numthreads[0]`의 배수가 아니면 마지막 그룹에 남는 스레드가 생깁니다. wavefront의 스테이지는 광선 상태를 담은 버퍼의 길이로 이 스레드를 걸러
냅니다. megakernel은 커널이 직접 걸러야 합니다. 커널이 `if i >= dst.len() { return; }`처럼 거르지 않는다면 광선 수를 배수로 맞추거나 버퍼를 올림한
크기로 할당하세요. `extent`의 너비와 높이도 마찬가지입니다.

한 디스패치의 그룹 수에는 한도가 있습니다. D3D12는 차원마다 65,535이고, Vulkan은 장치의 `maxComputeWorkGroupCount`이며 적어도 65,535입니다.
`@numthreads(64, 1, 1)`이면 한 번에 광선 4,194,240개까지 실행할 수 있습니다. 3840×2160(광선 8,294,400개)을 한 번에 실행하려면 커널의 `@numthreads`를
`(128, 1, 1)` 이상으로 써야 합니다.

### 간접 디스패치

`queue` 스테이지의 그룹 수는 GPU만 압니다. 매 바운스에 `prepare_dispatch` 스테이지가 큐 길이로 그룹 수를 계산해 `domain`이 `indirect`인 버퍼의 처음
12바이트에 `uint` 3개(x, y, z)로 씁니다. 호스트는 이 값을 읽지 않습니다.

- Vulkan에서는 오프셋 0으로 `vkCmdDispatchIndirect`를 호출합니다.
- D3D12에서는 인자가 `D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH` 하나이고 `ByteStride`가 12인 커맨드 시그니처를 만들어, 최대 개수 1과 오프셋 0으로
  `ExecuteIndirect`를 호출합니다.

### 프레임을 구간으로 나눠 실행하기

광선 상태와 큐가 GPU의 마지막 단계 캐시보다 크면 스테이지마다 그것을 메모리에서 다시 가져와야 합니다. 이럴 때는 wavefront 프레임을 구간으로 나눠
실행하는 편이 빠를 수 있습니다. 광선을 여러 구간으로 나누고, 첫 스테이지부터 마지막 스테이지까지의 순서 전체를 구간마다 한 번씩 실행합니다. 구간
사이에는 스테이지 사이와 같은 배리어를 넣습니다. 셰이더와 매니페스트는 바뀌지 않습니다.

한 광선이 쓴 것을 같은 프레임에서 다른 광선이 읽지 않는 한 결과는 같습니다. 그런 원소를 바운스 루프에 들어가기 전에 읽는 커널은 결과가 달라질 수
있습니다. 다음 구간이 시작하기 전에 첫 구간이 이미 끝나 있기 때문입니다. 이 순서는 megakernel에서도 정해져 있지 않습니다.

구간이 늘 때마다 디스패치도 늘어나므로, 캐시에 들어가는 프레임은 오히려 느려집니다. 광선이 262,144개인 `path_trace`를 두 구간으로 나누자 25% 더 오래
걸렸습니다(AMD Radeon RX 9070 XT). 둘 다 측정해 보세요.

**계획.** `HostRequest::part_rays`에 한 구간의 광선 수를 넣습니다. 이 값은 스레드 그룹 단위로 올림합니다. 그러면 계획의 `sequence`에 모든 구간이
순서대로 이어서 들어갑니다. `rays` 디스패치마다 `base_x`에는 첫 그룹이, `groups_x`에는 그 구간의 그룹 수가 있습니다. 다른 디스패치는 그대로입니다.
커널에 `capacity`가 없으면 `domain: "queue"`인 버퍼의 크기는 한 구간만큼이면 됩니다. 모든 구간을 합친 디스패치는 1,048,576개까지입니다. 기본값 0이면
프레임을 나누지 않고 실행합니다. 호스트가 디스패치를 `base_x`에서 시작할 수 없으면 `part_rays`를 지정하지 마세요. `base_x`가 없으면 구간마다 첫
광선들을 다시 실행하게 됩니다.

`yiri::part_rays_for_cache(kernel, ray_count, cache_bytes)`는 구간의 크기를 제안합니다. 프레임을 나누지 않는 편이 나으면 0을 돌려줍니다. megakernel일
때, 프레임의 크기가 캐시의 두 배보다 작을 때, 캐시에 광선 65,536개가 들어가지 않을 때 그렇습니다. 캐시의 크기는 Vulkan도 D3D12도 알려 주지 않습니다.
RX 9070 XT는 64 MB입니다.

**Vulkan.** `rays` 스테이지의 파이프라인을 `VK_PIPELINE_CREATE_DISPATCH_BASE_BIT`로 만들고, 이 스테이지를
`vkCmdDispatchBase(cmd, base_x, 0, 0, groups_x, 1, 1)`로 기록합니다. 장치의 그룹 수 한도는 `base_x + groups_x`에 적용되므로, 구간으로 나눠도 한
프레임에 쓸 수 있는 광선 수는 늘지 않습니다. 참조 런타임은 `HostResources::part_rays`를 지정하면 이 일을 모두 합니다.

**D3D12.** 디스패치는 항상 그룹 0에서 시작합니다. 대신 첫 광선의 번호를 push 상수로 커널에 넘기세요. 이 방법은 Vulkan에서도 쓸 수 있습니다.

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

커널을 한 구간의 광선 수로 `build`합니다. 그런 다음 구간마다 `first`를 바꿔 `frame_sequence(set, push)`를 한 번씩 이어 붙이고, 그 결과를 시퀀스 하나로
기록합니다. `return`은 다른 구간보다 짧을 수 있는 마지막 구간을 위한 것입니다. 이렇게 하면 모든 생성 버퍼의 크기가 한 구간만큼이면 됩니다.

## 배리어

매니페스트에는 스테이지가 어느 버퍼를 읽고 쓰는지 적혀 있지 않습니다. 모든 스테이지가 모든 버퍼를 읽고 쓴다고 보고 배리어를 넣으세요.

### 스테이지 사이

바운스를 넘어가는 곳까지 포함해, 이어지는 두 디스패치 사이마다 하나를 넣습니다.

- Vulkan: 메모리 배리어 하나. 앞은 `COMPUTE_SHADER` 단계의 `SHADER_WRITE`, 뒤는 `COMPUTE_SHADER`와 `DRAW_INDIRECT` 단계의 `SHADER_READ`,
  `SHADER_WRITE`, `INDIRECT_COMMAND_READ`입니다. `DRAW_INDIRECT`를 빠뜨리면 간접 디스패치가 갱신되기 전의 그룹 수를 읽습니다.
- D3D12: 리소스를 지정하지 않은 UAV 배리어 하나. 그리고 `ExecuteIndirect` 바로 앞에서 간접 인자 버퍼를 `UNORDERED_ACCESS`에서 `INDIRECT_ARGUMENT`로
  전이하고, 바로 뒤에서 되돌립니다. 같은 곳에 놓이는 배리어는 `ResourceBarrier` 호출 하나에 함께 넘기면 시간이 덜 듭니다.

### 프레임의 앞과 뒤

첫 스테이지 앞에는 커널이 읽는 것을 만든 작업에 대한 배리어가 있어야 합니다. 업로드한 버퍼, 앞 패스가 쓴 텍스처, 방금 만든 TLAS가 그런 예입니다.
TLAS의 배리어는 Vulkan에서 가속 구조 빌드의 쓰기와 `COMPUTE_SHADER` 단계의 `ACCELERATION_STRUCTURE_READ` 사이에 둡니다.

마지막 스테이지 뒤에는 결과를 읽는 작업을 위한 배리어를 넣습니다. 같은 생성 버퍼를 쓰는 다음 프레임이나 다음 커널이 이어지면, 스테이지 사이와 같은
배리어를 그 앞에 넣습니다.

텍스처를 어떤 커널은 `texture2d`로, 다른 커널은 `rwtexture2d`로 쓰면 그 사이의 레이아웃이나 상태를 엔진이 바꿉니다. Vulkan에서는 양쪽 모두 `GENERAL` 레이아웃으로 두어도 됩니다. D3D12에서는 `UNORDERED_ACCESS`와
`NON_PIXEL_SHADER_RESOURCE` 사이의 전이가 필요합니다.

## 디스패치마다 넣는 상수

커널의 `push<T>` 리소스는 디스패치마다 바꿀 수 있는 작은 상수입니다. 매니페스트에는 `kind: "push"`인 바인딩 하나로 나옵니다.

```json
{ "slot": 0, "name": "params", "kind": "push", "stride": 48, "generated": false }
```

`stride`는 블록의 바이트 수이고 4의 배수로 128을 넘지 않습니다. 필드는 [원소의 배치와 `stride`](#원소의-배치와-stride)의 std430 규칙으로 배치됩니다.
push 상수는 슬롯 번호를 하나 차지하지만 디스크립터는 아닙니다.

- Vulkan: 파이프라인 레이아웃에 오프셋 0, 크기 `stride`, `VK_SHADER_STAGE_COMPUTE_BIT`인 push 상수 범위 하나를 두고 `vkCmdPushConstants`로 넣습니다.
- D3D12: 루트 시그니처에 `32BIT_CONSTANTS` 매개변수 하나(`ShaderRegister`는 `slot`, `Num32BitValues`는 `stride / 4`)를 두고
  `SetComputeRoot32BitConstants`로 넣습니다.

wavefront 커널에서는 한 프레임의 모든 스테이지에 같은 바이트를 넣습니다. 커널에서 상수를 읽는 곳이 여러 스테이지로 나뉘기 때문입니다. [프레임의
구간](#프레임을-구간으로-나눠-실행하기)마다 상수를 다르게 준다면, 한 구간의 모든 스테이지에 같은 바이트를 넣습니다. 같은 이유로 `constant` 버퍼의
내용도 첫 스테이지와 마지막 스테이지 사이에서 바뀌면 안 됩니다. D3D12에서 다른 루트 시그니처로 바꾸면 앞서 넣은 루트 인자를 쓸 수 없으므로 상수도
다시 넣습니다.

## 리소스만 바꿔 다시 디스패치하기

파이프라인은 특정 리소스에 매여 있지 않습니다. 한 패스가 A를 읽어 B에 쓰고 다음 패스가 B를 읽어 A에 쓰는 핑퐁은, 커널을 한 번 컴파일하고 디스크립터
세트(D3D12는 디스크립터 테이블)를 두 개 만들어 번갈아 바인딩하면 됩니다. 세트마다 `generated: false`인 리소스만 바꾸고 컴파일러가 만든 버퍼는 같은
것을 바인딩합니다. 두 패스 사이에는 스테이지 사이와 같은 배리어를 넣습니다.

## `yiri::plan_kernel`

`yiri::plan_kernel`은 매니페스트의 커널과 광선 수를 받아 할당할 바이트와 디스패치 목록을 돌려줍니다. 이 함수는 계산만 하고 할당과 기록은 엔진이
합니다.

### CMake 패키지

[릴리스 페이지](https://github.com/quartzne/yiric/releases)의 라이브러리 패키지(`yiri-lib-v<N>-…`, `<N>`은 버전 번호)에는 CMake 패키지 `yiri`가
헤더, 정적 라이브러리와 함께 들어 있으며, 그 OS에서 쓸 수 있는 타깃이 모두 있습니다. 원하는 곳에 압축을 풀면 됩니다.

| 라이브러리 패키지 | 빌드한 환경 |
|---|---|
| Windows, x64 | Visual Studio 2022. 런타임 라이브러리는 `/MD`(Release)와 `/MDd`(Debug) |
| Linux, x64 | Ubuntu 22.04의 GCC 11. 위치 독립 코드이므로 공유 라이브러리에도 넣을 수 있습니다 |

다른 컴파일러나 다른 런타임 라이브러리를 쓴다면 yiri를 소스에서 빌드하세요. 같은 CMake 패키지가 생깁니다.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
cmake --install build --config Release --prefix "$PWD/inst"
```

패키지를 쓰는 쪽에서는 `CMAKE_PREFIX_PATH`에 압축을 풀었거나 설치한 폴더를 주고 이렇게 링크합니다.

```cmake
cmake_minimum_required(VERSION 3.20)
project(print_plan LANGUAGES CXX)

find_package(yiri CONFIG REQUIRED)

add_executable(print_plan print_plan.cpp)
target_link_libraries(print_plan PRIVATE yiri::manifest)
```

헤더에는 C++20이 필요하지만 따로 설정할 필요는 없습니다. `yiri::manifest`와 런타임이 컴파일 기능 `cxx_std_20`을 내보내므로, 여기에 링크하는 타깃에는
CMake가 알아서 설정합니다.

| 타깃 | 헤더 | 들어 있는 조건 |
|---|---|---|
| `yiri::manifest` | `yiri/manifest.hpp` | 항상 |
| `yiri::runtime_vk` | `yiri/runtime_vk.hpp` | Vulkan SDK가 있는 곳에서 `YIRI_BUILD_RUNTIME=ON`(기본)으로 빌드했을 때 |
| `yiri::runtime_dx12` | `yiri/runtime_dx12.hpp` | Windows에서 `YIRI_BUILD_RUNTIME=ON`으로 빌드했을 때 |

- 라이브러리는 모두 정적입니다. Visual Studio에서는 yiri와 엔진의 구성(Release, Debug)이 같아야 링크됩니다. Windows용 라이브러리 패키지에는 둘 다 들어
  있고, CMake가 알맞은 쪽을 고릅니다. 소스에서 빌드할 때도 두 구성을 같은 폴더에 설치할 수 있습니다.
- Vulkan은 `yiri::runtime_vk`에만 필요합니다. Vulkan을 찾지 못해도 패키지는 찾을 수 있고 `yiri::manifest`를 쓸 수 있습니다.
- 꼭 있어야 하는 타깃은 `find_package(yiri CONFIG REQUIRED COMPONENTS runtime_vk)`처럼 적습니다. 이름은 `manifest`, `runtime_vk`,
  `runtime_dx12`입니다. 타깃이 없으면 `find_package`가 이유를 알려 주며 실패합니다.
- `find_package(yiri 1 …)`처럼 버전을 적으면, CMake는 그 버전과 이후의 모든 버전의 패키지를 받아들입니다.

이 패키지를 쓰는 프로젝트가 둘 있습니다. [`samples/render`](../../samples/render/README.ko.md)는 커널을 실행해 그림을 저장하고,
[`samples/host-plan`](../../samples/host-plan)은 매니페스트만 읽습니다.

### 프로그램

다음은 매니페스트에 들어 있는 커널마다 1920×1080 화면의 계획을 출력하는 프로그램입니다.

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

### 입력과 출력

`HostRequest`는 엔진이 채웁니다.

| 필드 | 뜻 |
|---|---|
| `ray_count` | 광선 수. `rays`와 `queue` 스테이지가 있을 때 씁니다 |
| `width`, `height` | 화면 크기. `extent` 스테이지가 있을 때 씁니다 |
| `bounces` | 반복할 바운스 수. 0이면 매니페스트의 `bounces`를 씁니다. 디스패치가 모두 1,048,576개를 넘으면 계획이 실패합니다 |
| `part_rays` | wavefront 프레임을 [구간으로 나눠 실행](#프레임을-구간으로-나눠-실행하기)할 때 한 구간의 광선 수. 0이면 나누지 않습니다. megakernel에서는 무시합니다 |

`HostPlan`이 결과입니다.

| 필드 | 뜻 |
|---|---|
| `kernel`, `schedule`, `numthreads` | 매니페스트의 값 |
| `required` | 엔진이 채울 이름. `generated: false`인 바인딩 전부이고 `push`도 들어 있습니다 |
| `buffers` | 모든 바인딩. 생성 버퍼는 `count`와 `bytes`가 채워져 있습니다. `push`는 `count`가 1이고 `bytes`가 블록의 크기입니다. 나머지 바인딩은 둘 다 0입니다 |
| `sequence` | 디스패치 순서대로 나열한 스테이지. `indirect`가 `true`면 간접 디스패치이고, 아니면 `groups_x`, `groups_y`, `groups_z`를 씁니다. `base_x`는 첫 그룹이며, 프레임을 구간으로 나눠 실행할 때만 0이 아닌 값이 됩니다 |

실패하면 `false`를 돌려주고 `err`에 이유를 적습니다. `from_json`이 검사하는 규칙을 어겼을 때, 큐가 있는 커널의 `capacity`가 광선 수(프레임을 구간으로
나눠 실행하면 한 구간의 광선 수)보다 작을 때, `extent` 스테이지가 있는데 너비나 높이가 0일 때, 생성 버퍼의 크기가 64비트를 넘을 때, 그룹 수가 32비트를
넘을 때, 디스패치가 1,048,576개를 넘을 때 실패합니다. 장치의 그룹 수 한도는 검사하지 않으므로 엔진이 확인해야 합니다.

같은 헤더의 `yiri::part_rays_for_cache`는 구간의 크기를 제안하고, `yiri::find_push(kernel)`은 `push` 바인딩을 찾아 주고,
`yiri::image_kind_dims(kind)`는 이미지의 차원(2, 3, 이미지가 아니면 0)을, `yiri::image_kind_storage(kind)`는 저장 이미지인지를 알려 줍니다. 프로그램을
빌드하지 않고 계획만 보려면 `yiri plan out/k.yiri.json --rays 2073600`을 쓰세요.

## 예: 정렬 wavefront 한 프레임

[`examples/wavefront-sort.yiri`](../../examples/wavefront-sort.yiri)를 1920×1080, 픽셀마다 광선 하나로 실행하는 예입니다.

```bash
yiric examples/wavefront-sort.yiri -o out/wf
```

`out/wf.yiri.json`은 다음과 같습니다.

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

광선은 2,073,600개입니다. `capacity`가 없으므로 큐의 원소 수도 같습니다. 광선 상태는 슬롯 7, 9, 10의 버퍼 3개에 있습니다. 위의 프로그램이 출력하는
할당은 다음과 같습니다.

```text
allocate slot 4 yiri_path_trace_header: 1 * 72 = 72 bytes
allocate slot 5 yiri_path_trace_items: 2073600 * 12 = 24883200 bytes
allocate slot 6 yiri_path_trace_sorted: 2073600 * 12 = 24883200 bytes
allocate slot 7 yiri_path_trace_state: 2073600 * 36 = 74649600 bytes
allocate slot 8 yiri_path_trace_dispatch: 3 * 4 = 12 bytes
allocate slot 9 yiri_path_trace_state1: 2073600 * 12 = 24883200 bytes
allocate slot 10 yiri_path_trace_alive: 2073600 * 4 = 8294400 bytes
```

엔진이 채우는 것은 TLAS `scene`, 광선마다 16바이트인 `origins`와 `radiance`(각 33,177,600바이트), 삼각형마다 4바이트인 `material_ids`입니다.

디스패치는 19번입니다. `init`과 `queue_reset`이 1번씩, 스테이지 4개를 바운스 4번만큼 16번, `resolve` 1번입니다. `sort_count`와 `sort_offsets`는
`rounds: 0`이므로 나오지 않습니다. 첫 바운스까지는 다음과 같고, `generate`부터 `shade`까지가 3번 더 반복된 뒤 `path_trace_resolve 32400 1 1`로
끝납니다. 32,400은 2,073,600 / 64입니다.

```text
dispatch path_trace_init 32400 1 1
dispatch path_trace_queue_reset 1 1 1
dispatch path_trace_generate 32400 1 1
dispatch path_trace_prepare_dispatch 1 1 1
dispatch path_trace_sort_scatter indirect
dispatch path_trace_shade indirect
```

### Vulkan으로 기록하기

`layout`은 슬롯 0~10을 담은 파이프라인 레이아웃, `set`은 거기에 리소스를 바인딩한 디스크립터 세트, `pipelines`는 엔트리 이름으로 찾는 파이프라인,
`indirect_args`는 슬롯 8의 버퍼입니다.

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

### D3D12로 기록하기

`root`는 `t0`과 `u1`~`u10`을 디스크립터 테이블 하나에 담은 루트 시그니처이고, `table`이 있는 디스크립터 힙은 엔진이 먼저 바인딩해 둡니다.
`indirect_args`는 `UNORDERED_ACCESS` 상태로 들어와 같은 상태로 나갑니다.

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

## 참조 런타임

참조 런타임은 위의 일을 모두 하는 라이브러리입니다. 엔진의 장치와 커맨드 버퍼를 받아 쓸 수 있고, 엔진이 자기 RHI로 옮길 때 비교할 기준으로도 쓸 수
있습니다.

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

| 하는 일 | Vulkan, `yiri::vk` | D3D12, `yiri::dx12` |
|---|---|---|
| 장치를 만듭니다 | `Gpu::create` | `Device::create` |
| 엔진의 장치를 받습니다 | `Gpu::from_external(ExternalDevice)` | `Device::from_external(ID3D12Device5*)` |
| 파이프라인, 생성 버퍼, 디스크립터를 만듭니다 | `StagedKernel::build` | `StagedKernel::build` |
| 한 프레임의 스텝을 얻습니다 | `StagedKernel::frame_sequence` | `StagedKernel::frame_sequence` |
| 엔진의 커맨드 버퍼에 기록합니다 | `record_sequence(gpu, cmd, steps)` | `record_sequence(cmd, steps)` |
| 제출하고 GPU 시간을 밀리초 단위로 측정합니다. `run_sequence_timed`는 스텝마다 값을 하나씩 돌려줍니다 | `run_sequence`, `run_sequence_timed` | `Queue::run_sequence_gpu`, `Queue::run_sequence_timed` |
| 리소스만 바꾼 세트를 더합니다 | `StagedKernel::add_binding_set` | `StagedKernel::add_binding_set` |

`HostResources`에는 커널의 `resource` 이름으로 리소스를 넣습니다. `named`는 `buffer`와 `constant`에, `images`는 텍스처에, `samplers`는 샘플러에
바인딩됩니다. `ray_count`와 `extent`도 여기에 적고, Vulkan에서는 `part_rays`도 적습니다. 빠진 이름이 있으면 `build`가 그 이름과 넣을 위치를 알려 주며
실패합니다.

`accel`에는 `tlas`가 바인딩됩니다. Vulkan에서는 `VkAccelerationStructureKHR`, D3D12에서는 TLAS의 GPU 주소입니다. 빠뜨려도 오류나 메시지는 나오지 않고,
광선이 아무것에도 맞지 않는 빈 장면이 됩니다. Vulkan에서는 `nullDescriptor`가 켜져 있어야 비워 둘 수 있습니다. 꺼져 있으면 런타임이 만든 장치에서는
`build`가 실패하지만, 엔진이 넘긴 장치에서는 이것을 검사하지 않습니다.

엔진이 만든 리소스를 넘길 때는 런타임의 구조체에 다음 필드를 채웁니다.

| 구조체 | Vulkan | D3D12 |
|---|---|---|
| `Buffer` | `buffer`, `size`. 버퍼 전체를 바인딩하므로 `VkBuffer`의 크기가 `원소 수 × stride`여야 합니다 | `resource`, `gpu_va`, `size`(`원소 수 × stride`), `stride`(매니페스트의 값) |
| `Image` | `view`, `layout`, `format`. 3D이면 `view_type`을 `VK_IMAGE_VIEW_TYPE_3D`로 | `resource`, `format`. 3D이면 `depth`도 적고 `dimension`을 `D3D12_RESOURCE_DIMENSION_TEXTURE3D`로 |
| `Sampler` | `sampler` | `desc` |

- 매니페스트의 첫 커널만 실행합니다. 커널마다 소스 파일을 나누세요.
- 장치가 ray query를 지원해야 합니다. 커널이 광선을 쏘지 않아도, 엔진의 장치를 넘겨도 마찬가지입니다. Vulkan에서 `VK_KHR_ray_query`나
  `VK_KHR_acceleration_structure`가, D3D12에서 레이 트레이싱 티어 1.1이 없으면 `create`와 `from_external`이 실패합니다.
- Vulkan 런타임은 매니페스트의 `entry`로 파이프라인을 만듭니다. `--spirv-entry-main`으로 컴파일한 모듈은 쓸 수 없습니다.
- `Gpu::create`는 커널에 따라 필요한 기능(`half`, 16비트 저장, 텍스처의 저장 형식, `nullDescriptor`)을 장치가 지원하는 만큼 켭니다.
- 셰이더가 요구하는 기능이 장치에 없거나, 바인딩할 이미지의 형식을 장치가 그 용도로 지원하지 않으면 `build`가 커널과 기능의 이름을 알려 주며
  거부합니다. 엔진이 넘긴 Vulkan 장치에서는 하드웨어가 지원하는지까지만 확인합니다. 엔진이 그 기능을 켰는지는 알 수 없습니다.
- 원소가 없는 버퍼는 크기 0으로 `create_buffer`를 호출해 만듭니다. 엔진이 넘긴 Vulkan 장치에서는 `nullDescriptor`를 켜고 아래의 `null_descriptor`를
  `true`로 적어야 그 버퍼의 `len()`이 0이 됩니다.
- D3D12의 `create_host_buffer`와 `create_constant_buffer`가 만든 버퍼는 `constant<T>`에만 바인딩합니다. `buffer<T>`에 바인딩하면 `build`가 거부합니다.
- 광선 수와 화면 크기는 `build`가 정합니다. 크기가 바뀌면 다시 `build`하세요.
- 넘긴 리소스 객체와 `StagedKernel`은 GPU가 그것을 다 쓸 때까지 살아 있어야 합니다. 스텝은 `StagedKernel` 안을 가리킵니다.
- `push` 커널은 `frame_sequence(set, push)`로 바이트를 줍니다. 바이트가 없는 `frame_sequence()`는 오류입니다.
- `add_binding_set`이 돌려준 번호를 `frame_sequence(set, push)`에 주면 그 세트를 바인딩합니다. 적지 않은 이름은 세트 0에서 물려받습니다. TLAS와
  컴파일러가 만든 버퍼는 모든 세트가 함께 씁니다.
- `record_sequence`는 스텝 사이의 배리어만 넣습니다. 프레임의 앞과 뒤에 필요한 배리어는 엔진이 넣습니다.
- Vulkan에서 스텝을 직접 기록하고 프레임을 구간으로 나눠 실행한다면 `Pipeline::record_from`에 `Step::base_x`를 넘기세요. `run_sequence`와
  `record_sequence`는 스스로 그렇게 합니다.
- 런타임은 받은 장치를 없애지 않고, 자기가 만든 것만 정리합니다.
- `ExternalDevice`의 `buffer_device_address`, `buffer_marker`, `device_fault`, `storage_image_extended_formats`, `null_descriptor`에는 엔진이 장치를
  만들 때 실제로 켠 것을 적습니다. Vulkan에는 이것을 알아낼 방법이 없습니다. 적지 않은 것은 꺼진 것으로 봅니다. 예를 들어
  `storage_image_extended_formats`를 적지 않으면 `r8_unorm`처럼 그 기능이 필요한 형식의 저장 텍스처를 쓰는 커널을 `build`가 거부합니다.
- D3D12의 `record_sequence`는 스텝마다 `SetDescriptorHeaps`로 자기 힙을 바인딩합니다. 엔진이 프레임 전체에 힙 하나를 쓴다면 끝난 뒤 다시 바인딩해야
  합니다.
- D3D12의 간접 인자 버퍼는 `COMMON`에서 들어와 `COMMON`으로 나갑니다.
- D3D12 런타임은 이 저장소의 프로그램에서만 실행해 보았습니다. 다른 엔진의 프레임 안에서 실행되는지는 확인하지 않았습니다.

실행이 멈추거나 장치를 잃으면 [GPU가 멈추거나 장치를 잃을 때](gpu-tracking.md)를 보세요.

## 스케줄과 결과

megakernel과 wavefront는 광선마다 같은 계산을 합니다. 그러나 드라이버가 곱셈과 덧셈을 FMA로 합치는 위치는 셰이더마다 다를 수 있어 마지막 자리가 달라질
수 있고, 경로 추적에서는 그 한 자리가 광선이 삼각형을 맞히는지를 바꾸기도 합니다. 두 결과를 비교하려면 둘 다 `--fp-contract off`로 컴파일하세요.
합치지 않는 만큼 느려질 수 있습니다. 이렇게 하면 `yiri_bench`가 측정하는 커널의 결과는 AMD Radeon RX 9070 XT의 Vulkan에서 비트 단위로 같았습니다. 전역
조명 추적기처럼 큰 커널에서는 그래도 마지막 자리가 다를 수 있습니다. 그 밖의 차이는 언어 명세의 [두 스케줄의 차이](language.md#두-스케줄의-차이)에
있습니다.

## Godot

Godot는 SPIR-V 엔트리 이름을 `main`으로 고정하므로 `--spirv-entry-main`으로 컴파일하세요. Godot 4.8(개발 버전에서 확인했습니다)은 기본 설정에서
SPIR-V를 다시 최적화하는데, 그 과정이 루프가 있는 wavefront 스테이지를 망가뜨려 장치를 잃게 합니다. Godot를 `--generate-spirv-debug-info` 인자로
실행하면 SPIR-V를 고치지 않고 씁니다.
