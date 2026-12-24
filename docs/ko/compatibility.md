# 버전과 호환

yiri를 새 버전으로 바꿀 때 무엇이 그대로이고 무엇이 달라질 수 있는지 설명합니다. 커널을 쓰는 사람, `yiric`을 빌드에 넣은 사람, 매니페스트를 읽는
엔진을 만드는 사람을 위한 문서입니다.

## 버전 넷

버전은 4가지이고 번호를 각각 따로 매깁니다. 패키지 버전은 릴리스마다 오릅니다. 나머지는 가리키는 것이 바뀔 때만 오릅니다.

| 버전 | 지금 | 적혀 있는 곳 | 가리키는 것 |
|---|---|---|---|
| 패키지 | v1 | `yiric --version`, `VERSION`, CMake 패키지 | 프로그램, 라이브러리, 헤더를 묶은 릴리스 |
| 언어 | v1 | `yiric --version`의 괄호 안 | `.yiri`의 문법과 뜻. [언어 명세](language.md) |
| 매니페스트 | schema 1 | `*.yiri.json`의 `schema` | 매니페스트의 필드와 뜻. [호스트 계약](host-contract.md) |
| XML | 1 | `<yiri>` 요소의 `version` | `--emit-xml`과 `--from-xml`의 형식. [XML 교환 형식](xml-interchange.md) |

패키지 버전은 v1, v2, v3처럼 차례로 세기만 합니다. 릴리스에서 무엇을 바꾸든 번호는 1씩 오르므로, 번호만 보고 얼마나 바뀌었는지 알 수는 없습니다. 언어
버전은 문법이나 기능을 더할 때 하나 오릅니다. 번호가 오른 뒤에도 앞 버전의 소스는 그대로 컴파일됩니다.

## 약속하는 것

다음은 이후의 모든 버전에서 지킵니다. v1에서 되던 것은 v2, v3과 그 뒤의 버전에서도 계속 됩니다. 새 기능은 더하기만 합니다.

**언어.** 컴파일되던 소스는 다음 버전에서도 같은 뜻으로 컴파일됩니다. 나중 버전이 내장 함수나 내장 타입을 더해도, 이름이 같은 사용자의 함수나 구조체는 뜻이 바뀌지 않습니다. 예를 들어 `struct half2 { … }`가 있는 프로그램에서는 `half2`라는
타입이 더해진 뒤에도 `half2`가 그 구조체입니다. 지금 오류인 소스를 나중에 받아들이는 것은 호환을 깨는 것이 아닙니다. 컴파일러가 언어 명세와 다르게 동작하던 것을 명세대로 고치는 것은 버그 수정으로 봅니다. 그 때문에 결과가 달라지는 커널이 있으면
[CHANGELOG](../../CHANGELOG.ko.md)에 적습니다.

약속하는 것은 소스의 뜻이지 출력의 바이트가 아닙니다. 생성된 SPIR-V, DXIL, HLSL은 버전마다 다를 수 있고, 생성 버퍼도 마찬가지입니다. 셰이더와
매니페스트는 항상 같은 컴파일에서 나온 것을 함께 쓰세요.

**명령줄.** `yiric`과 `yiri`의 옵션과 명령([아래](#약속하지-않는-것)에 적은 것은 제외), 종료 코드, 출력 파일의 이름 규칙, 진단의 위치 형식(`<file>:<line>:<col>`), `--diag-json`의 필드를 없애거나
뜻을 바꾸지 않습니다. 다음 환경 변수도 마찬가지입니다.

- `YIRI_HOME`, `YIRI_YIRIC`, `YIRI_LIB`, `YIRI_DXC`, `YIRI_D3D12_DEBUG`
- `YIRI_OPT`, `YIRI_FP_CONTRACT`, `YIRI_WAVE_QUEUE`, `YIRI_WAVE_STATE`

**매니페스트.** schema 1의 필드와 값의 뜻을 바꾸지 않습니다. 무엇이 바뀌면 호환이 깨지는지는 [아래](#매니페스트-schema-1)에 있습니다.

**XML.** 지금 읽을 수 있는 문서는 이후의 모든 버전에서도 읽을 수 있습니다.

**헤더와 CMake 패키지.** `yiri/manifest.hpp`, `yiri/runtime.hpp`, `yiri/runtime_vk.hpp`, `yiri/runtime_dx12.hpp`를 쓰는 소스가 계속 컴파일되고, CMake
패키지와 타깃의 이름도 그대로입니다. 라이브러리는 정적이므로 패키지를 바꾸면 엔진도 다시 빌드하세요.

호환을 깨는 변경을 피할 수 없게 되면, 그 전에 적어도 한 버전 동안 표준 오류로 경고합니다. 호환이 깨지는 버전의 [CHANGELOG](../../CHANGELOG.ko.md)는
맨 앞에서 그 사실과 함께 무엇을 고쳐야 하는지 알려 줍니다.

## 약속하지 않는 것

다음은 어느 버전에서든 경고 없이 바뀔 수 있습니다.

- 진단의 문구. 프로그램에서 읽을 때는 `--diag-json`의 위치와 `severity`를 기준으로 삼으세요.
- 새 경고. 이후의 어느 버전에서든 경고가 추가될 수 있으므로, `--deny-warnings`를 쓰는 빌드는 `yiric`을 새 버전으로 바꿀 때 멈출 수 있습니다.
- `--emit-spvasm`, `--emit-hlsl`, `--emit-tir`, `--emit-tir-wave`, `--dump-types`가 출력하는 텍스트.
- 생성 버퍼의 이름, 개수, 슬롯, `stride`, 내용과 한 바운스의 디스패치 수. 커널마다 매니페스트에 적혀 있습니다. 버퍼
  `yiri_<kernel>_header`의 맨 앞에 있는 항목 수만 예외이며, [호스트 계약](host-contract.md#컴파일러가-만든-버퍼)에서 설명합니다.
- 커널이 실행되는 속도와, `yiri::part_rays_for_cache`가 제안하는 구간의 크기.
- 컴파일러 자체를 개발할 때 쓰는 옵션: `--dump-types`, `--emit-tir`, `--emit-tir-wave`, `--tir-verify-each`, `--spv-selftest`, `--tir-selftest`,
  `--tir-spv-selftest`, `--tir-hlsl-selftest`. 없어질 수도 있습니다.
- 컴파일러 개발용 환경 변수: `YIRI_TIR_VERIFY_*`, `YIRI_WAVE_SORT_*`, `YIRI_OPT_SKIP`.
- GPU가 멈춘 곳을 찾는 환경 변수: `YIRI_GPU_TRACE`, `YIRI_GPU_TIMEOUT_MS`.
- 벤치마크 `yiri_bench`의 내용과 기준값, 뷰어(`yiri_view`, `yiri_dx12_view`), 이 프로그램들이 읽는 환경 변수(`YIRI_BENCH_*`, `YIRI_VIEW_*`),
  `scripts/`.
- `lib/`의 커널과 함수. 이것들은 설치되지 않습니다. 쓰려면 프로젝트로 복사해 두는 것이 안전합니다.
- 설치되지 않는 헤더: `yiri_host_rt.hpp`와 `yiri/` 아래의 `ast.hpp`, `bench.hpp`, `compile.hpp`, `ty.hpp`, `vm.hpp`.

## 매니페스트 schema 1

다음 가운데 하나라도 바뀌면 이미 만들어 둔 호스트가 매니페스트를 잘못 읽습니다. 그래서 위의 약속에 따라 그런 변경은 하지
않습니다. 피할 수 없게 되면 `schema`를 2로 올립니다.

- 필수 필드를 더하거나 없애거나 이름을 바꾸는 것
- `schedule`, `sort`, `dispatch`, `domain`, `kind`에 이미 있는 값의 뜻
- 생성 버퍼의 크기를 `domain`과 `stride`로 계산하는 방법
- 큐 헤더의 `stride`와 `sort_buckets`의 관계. `stride`는 `8 + sort_buckets * 8` 이상입니다
- `capacity`가 있을 때와 없을 때 호스트가 할 일
- `rounds`의 뜻. 호스트는 그 횟수를 채운 뒤의 바운스에서 스테이지를 빼도 되고, 모든 바운스에서 실행해도 결과가 같습니다

무시해도 되는 선택 필드는 schema 1에서도 더할 수 있습니다. 그래서 매니페스트를 직접 읽는 호스트는 모르는 필드를 무시하게 만드세요. `yiri::manifest`와
[`schema/yiri-manifest-v1.schema.json`](../../schema/yiri-manifest-v1.schema.json)도 모르는 필드는 값이 무엇이든 받고, 아는 필드의 값은 엄격하게
검사합니다.

`kind`, `format`, `dispatch`에는 schema 1에서도 새 값을 더할 수 있습니다. 새 값은 그 버전에서 더한 언어 기능을 쓰는 커널에만 나오고, 전부터 컴파일되던
커널의 매니페스트에는 나오지 않습니다. 호스트가 모르는 값을 만나면 오류로 멈추게 하세요. `yiri::manifest`도 그렇게 합니다.

## 설치되는 것

`cmake --install`이 설치하는 것이 패키지의 공개된 부분입니다. 저장소의 나머지는 내부 구현입니다.

| 설치되는 것 | 위치 |
|---|---|
| `yiric`, `yiri` | `bin/` |
| `yiri/manifest.hpp`, `yiri/runtime.hpp` | `include/` |
| `yiri/image_formats.inc`. 텍스처 저장 형식의 이름과 Vulkan, DXGI 형식의 표 | `include/` |
| `yiri/runtime_vk.hpp`. Vulkan 런타임을 빌드했을 때 | `include/` |
| `yiri/runtime_dx12.hpp`. D3D12 런타임을 빌드했을 때 | `include/` |
| 정적 라이브러리 `yiri_manifest`, `yiri_runtime_vk`, `yiri_runtime_dx12`. Windows에서 Debug 라이브러리의 이름은 `d`로 끝납니다 | `lib/` |
| CMake 패키지 `yiri` | `lib/cmake/yiri/` |
| 매니페스트의 JSON 스키마 | `share/yiri/schema/` |
| 문서, 예제, 라이선스 | `share/doc/yiri/` |

CMake 타깃은 `yiri::manifest`이고, 빌드한 런타임이 있으면 `yiri::runtime_vk`와 `yiri::runtime_dx12`가 더 있습니다. 필요한 버전은 `find_package`에
지정합니다. CMake는 그 버전과 이후의 모든 버전을 받아들입니다.

```cmake
find_package(yiri 1 CONFIG REQUIRED)
target_link_libraries(engine PRIVATE yiri::manifest)
```
