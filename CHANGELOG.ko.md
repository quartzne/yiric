# CHANGELOG

## v1

첫 공개 릴리스입니다. 언어 v1, 매니페스트 schema 1, XML 교환 형식 1을 담고 있습니다. 이후의 모든 버전에 무엇을 약속하는지는
[버전과 호환](docs/ko/compatibility.md)에 있습니다.

명령줄 도구는 Windows용 설치 프로그램과 Linux용 압축 파일로, 엔진에 넣을 라이브러리는 두 OS의 라이브러리 패키지로 배포합니다. Windows용 라이브러리 패키지에는
Visual Studio 2022용 Release와 Debug 라이브러리가 들어 있습니다.

### 언어

- 스칼라 `bool`, `int`, `uint`, `float`, `half`, `float`·`int`·`uint`의 2~4성분 벡터, 행렬 `float3x3`과 `float4x4`, `struct`, 고정 크기 배열 `T[N]`,
  모듈 수준의 `const` 상수 표.
- 리소스 `accel`, `buffer<T>`, `constant<T>`, `push<T>`, `sampler`, `texture2d<T>`, `rwtexture2d<T>`, `texture3d<T>`, `rwtexture3d<T>`. 텍스처에는
  저장 형식을 지정할 수 있습니다. 슬롯은 선언한 순서입니다.
- `if`, `for`, `while`, `do`/`while`, fallthrough가 없는 `switch`, 복합 대입, 삼항 연산자, `inout` 매개변수가 있는 함수, 이름을 붙일 수 있는 인자.
- 컴퓨트 셰이더의 ray query, 수학 내장 함수, 텍스처 `.sample`과 `.load`, `atomic_min`과 `atomic_add`, `wave_lane`과 `wave_active_sum`.
- 스케줄 어노테이션 `@wavefront`(`queue`, `sort`, `sort_buckets`, `capacity`)와 `@sort_key`. 값이 스레드마다 달라지는지 확인하는 `@uniform`.
- `import`로 함수, 구조체, 상수를 여러 커널에서 함께 씁니다.
- 규칙은 [언어 명세](docs/ko/language.md)에 있습니다.

### 컴파일러 `yiric`

- SPIR-V 1.6을 외부 도구 없이 출력합니다. DXIL은 HLSL을 만들어 `dxc`로 컴파일하며, 여러 엔트리를 동시에 처리합니다. HLSL만 받을 수도 있습니다.
- `@wavefront` 커널을 스테이지 3개(`sort: "none"`)나 9개(`sort: "material"`)로 나눕니다. `--schedule megakernel`이면 같은 소스를 셰이더 하나로
  컴파일합니다.
- 커널을 최적화합니다. 순회 루프와 그 뒤에서 읽는 값을 보고 가능한 곳에 광선 플래그를 더하고, 이웃한 원소를 읽는 작은 루프를 분기 없는 블록 하나로
  바꿉니다.
- wavefront 커널에서는 뒤의 스테이지에 필요한 값만 저장하고 여러 버퍼에 나눠 두어, 스테이지마다 건드리는 메모리가 적습니다. 정렬하는 커널은 대부분 한
  바운스에 디스패치가 4번입니다.
- SPIR-V와 DXIL에서 버퍼 원소의 배치가 매니페스트의 `stride`와 같습니다. 같게 만들 수 없는 리소스와 D3D12가 받지 않는 다른 커널은 `--target hlsl`과
  `--target dxil`이 소스의 위치를 알려 주며 거부합니다.
- 소스의 오류는 임포트한 파일 안의 것까지 `file:line:col`로 나오고, `--diag-json`을 주면 JSON으로도 나옵니다.
- `--check`는 파일을 쓰지 않고, 커널을 SPIR-V로 컴파일할 때와 같은 오류를 찾습니다. `--target hlsl`이나 `--target dxil`을 함께 주면 그 타깃이 거부하는
  것도 찾습니다.
- 컴파일이 실패하면 그 실행의 셰이더, 매니페스트, XML을 남기지 않습니다.
- AST를 XML로 쓰고 다시 읽습니다. 소스 코드로는 쓸 수 없는 내용이 XML에 있으면 그 위치를 알려 주며 오류로 처리합니다.
- 컴파일러는 yiri로 쓰여 있습니다. 빌드할 때 C++로 된 작은 컴파일러가 이것을 컴파일하고, 그 결과가 자기 자신을 같은 C++로 다시 컴파일하는지
  확인합니다.

### 매니페스트와 호스트 라이브러리

- `yiri::manifest`: 매니페스트를 읽고 검증합니다. `yiri::plan_kernel`이 할당할 바이트와 디스패치 목록을 계산합니다. 매니페스트의 `rounds` 필드를 보고,
  그 바운스에 할 일이 없는 스테이지는 목록에서 뺍니다. GPU API를 호출하지 않습니다.
- `yiri::runtime_vk`, `yiri::runtime_dx12`: Vulkan과 D3D12의 참조 런타임. 자기 장치를 만들거나 엔진의 장치를 받고, 엔진의 커맨드 버퍼에 기록합니다.
  디스패치마다 넣는 상수, 리소스만 바꾼 바인딩 세트, 3D 텍스처, 스테이지별 GPU 시간을 지원합니다.
- 두 런타임은 범위를 벗어난 복사와 디스패치를 제출하기 전에 막습니다. 장치에 없는 기능을 쓰는 셰이더는 거부하고, 그 기능의 이름을 알려 줍니다.
- wavefront 프레임을 구간으로 나눠 실행해, 한 구간의 광선 상태가 GPU의 캐시에 들어가게 할 수 있습니다. 구간은 `yiri::plan_kernel`이 계획하고 Vulkan
  런타임이 실행합니다.
- Vulkan 런타임은 `VK_AMD_buffer_marker`가 있는 장치에서 `YIRI_GPU_TRACE=1`을 주면 GPU가 멈춘 스테이지를 알려 줍니다.
- CMake 패키지 `yiri`와 매니페스트의 JSON 스키마를 설치합니다.

### 명령줄 도구 `yiri`

- `yiric`을 사용자 폴더에 설치하고 찾아 실행합니다. Windows에서는 `PATH`에 넣고 `.yiri` 파일에 아이콘을 붙입니다.
- `yiri init`, `check`, `compile`, `list`, `plan`, `validate`, `doctor`. `doctor`는 이 컴퓨터에서 SPIR-V 컴파일, DXIL 컴파일, GPU 실행이 되는지 알려
  줍니다. 명령마다 `--help`로 사용법을 볼 수 있습니다.
- `yiri`와 `yiric`에는 C++ 런타임이 들어 있어서 Visual C++ 재배포 패키지가 필요 없습니다.

### 편집기

- VS Code 확장: 문법 강조, 열거나 저장할 때 나오는 진단, 파일 아이콘. 저장소에서 직접 패키지로 만들어 설치합니다.

### 커널

- `examples/`: 기능을 하나씩 보여 주는 커널 12개.
- `lib/`: 카메라와 GI에 쓰는 함수(`camlib`, `gilib`)와, 픽셀마다 샘플 하나(1 spp)로 그린 그림의 잡음을 줄이는 커널(`yiri-Denoiser`). 디노이저는 커널
  소스만 들어 있고 실행하는 프로그램은 없습니다.
- `samples/`: 유로파의 얼음 벌판이나 수영장을 그려 PNG 파일로 저장하는 경로 추적기 `render`(Vulkan 호스트 포함)와, 매니페스트를 읽어 계획을 출력하는
  작은 프로그램 `host-plan`.

### 벤치마크와 테스트

- `yiri_bench`: 손으로 쓴 HLSL과의 비교, 두 스케줄의 시간과 출력 비교. `--view`를 주면 Sponza 장면을 내려받아 그리고 BMP로 씁니다.
- 테스트는 출력의 SPIR-V, 매니페스트, XML을 저장된 결과와 바이트로 비교하고, 진단과 명령줄을 확인합니다. 도구가 있으면 저장소의 모든 커널을
  `spirv-val`과 `dxc`로 검증합니다. CI는 Ubuntu(GCC, Clang)와 Windows(MSVC)에서 실행됩니다. v1 직전의
  개발 버전은 macOS(Clang)에서도 테스트를 통과했습니다.

### 알려진 제한

- 측정과 GPU 테스트는 AMD Radeon RX 9070 XT 한 장에서 했습니다. NVIDIA와 Intel GPU, Linux의 Vulkan 런타임은 확인하지 않았습니다. macOS에서는
  런타임을 빌드하지 않습니다.
- wavefront의 바운스 루프는 횟수를 컴파일할 때 알 수 있어야 합니다. 시작과 조건과 증가가 상수로 정해진 `for` 루프를 셉니다. 셀 수 없으면 경고하거나
  컴파일을 거부합니다.
- Godot 4.8에서 wavefront 커널을 실행하려면 Godot를 `--generate-spirv-debug-info`로 시작해야 합니다.
- 드라이버 32.0.32031.5009를 쓰는 AMD Radeon RX 9070 XT에서, 바운스 루프가 수를 줄여 가며 세고 `% 3`으로 일부 반복을 건너뛰는 D3D12 megakernel이 틀린
  값을 계산했습니다. Vulkan과 wavefront 스케줄에서는 값이 맞았습니다.
- 레이 트레이싱 파이프라인(raygen, closest hit 셰이더)은 다루지 않습니다.
