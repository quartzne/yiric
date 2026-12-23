# 명령줄 도구

yiri의 명령줄 프로그램은 2개입니다.

- `yiric`은 컴파일러입니다. 소스 파일 하나를 받아 셰이더와 매니페스트를 만듭니다.
- `yiri`는 `yiric`을 설치하고 찾아서 실행합니다. 매니페스트의 내용과 할당 계획을 보는 명령도 여기에 있습니다.

`yiri install`을 하지 않았다면 이 문서의 `yiric`과 `yiri`를 `./build/yiric`과 `./build/yiri`로 바꿔 읽으세요.

## `yiric`

```text
yiric <input.yiri> [options]
```

입력 파일은 하나이고, 옵션은 그 앞뒤 어디에 와도 됩니다. 값이 있는 옵션은 `--opt 0`처럼 값을 다음 인자로 줍니다. `--opt=0` 형식은 받지 않습니다.

```bash
yiric kernel.yiri -o out/k                          # out/k.<entry>.spv, out/k.yiri.json
yiric kernel.yiri --target dxil -o out/k            # out/k.<entry>.dxil, out/k.yiri.json
yiric kernel.yiri --schedule megakernel -o out/k    # @wavefront를 무시하고 셰이더 하나로
yiric kernel.yiri --check --deny-warnings           # 검사만 하고 파일을 쓰지 않는다
yiric kernel.yiri --emit-spvasm -o out/k            # SPIR-V 어셈블리를 표준 출력에도 출력한다
```

### 옵션

출력을 정하는 옵션입니다.

| 옵션 | 뜻 |
|---|---|
| `-o`, `--output <path>` | 출력 파일의 접두사. 없으면 입력 파일 옆에 입력과 같은 이름으로 씁니다. `--target cpp`의 출력만 현재 디렉터리에 씁니다. 규칙은 [출력 파일](#출력-파일)에 있습니다 |
| `-t`, `--target <name>` | `spirv`(기본), `dxil`, `hlsl`, `cpp`. [타깃](#타깃)에서 설명합니다 |
| `--schedule <name>` | `auto`(기본)는 커널의 `@wavefront`를 따릅니다. `megakernel`은 그것을 무시하고 커널마다 엔트리 하나로 컴파일합니다 |
| `--spirv-entry-main` | SPIR-V 모듈 안의 엔트리 이름을 모두 `main`으로 씁니다. 파일 이름과 매니페스트는 그대로입니다. 엔트리 이름을 `main`으로 고정해 둔 엔진(Godot 등)에 씁니다. 다른 타깃에는 효과가 없습니다 |

검사와 진단에 쓰는 옵션입니다.

| 옵션 | 뜻 |
|---|---|
| `--check` | 컴파일할 때와 같은 오류와 경고를 찾고 끝냅니다. 파일을 쓰지 않습니다. [검사하지 않는 것](#--check가-보지-않는-것)도 있습니다 |
| `--deny-warnings` | 경고가 하나라도 있으면 종료 코드 1로 실패합니다. 경고의 종류는 [경고](#경고)에 있습니다 |
| `--diag-json` | 진단마다 같은 내용의 JSON 객체 한 줄을 더 출력합니다. 형식은 [기계가 읽는 진단](#기계가-읽는-진단)에 있습니다 |

중간 결과를 보거나 다른 도구와 주고받을 때 쓰는 옵션입니다. 이 옵션을 주어도 셰이더와 매니페스트는 그대로 씁니다.

| 옵션 | 뜻 |
|---|---|
| `--emit-spvasm` | `--target spirv`에서 엔트리마다 SPIR-V 어셈블리를 표준 출력에 출력합니다. 엔트리 이름 순서이고, 각각 `; entry <name>` 줄로 시작합니다 |
| `--emit-hlsl` | `--target hlsl`과 `dxil`에서 생성한 HLSL을 표준 출력에 출력합니다 |
| `--emit-xml <path>` | 임포트를 합친 AST를 XML로 씁니다. 형식은 [XML 교환 형식](xml-interchange.md)에 있습니다 |
| `--from-xml` | 입력 파일을 소스가 아니라 XML로 읽습니다 |

생성되는 코드를 바꾸는 옵션입니다. 보통은 기본값을 그대로 쓰고, 문제의 원인을 찾거나 결과를 비교할 때 바꿉니다.

| 옵션 | 뜻 |
|---|---|
| `--opt 0\|1` | 컴파일러의 최적화. 기본은 1이고, 0이면 최적화하지 않은 코드를 출력합니다 |
| `--fp-contract on\|off` | 곱셈과 덧셈을 FMA 하나로 합쳐도 되는지 정합니다. 기본은 `on`입니다. `off`면 SPIR-V의 부동소수점 덧셈, 뺄셈, 곱셈에 `NoContraction`을 붙이고 HLSL에서는 `precise`로 선언합니다. [두 스케줄](host-contract.md#스케줄과-결과)의 결과를 비교할 때 씁니다 |
| `--wave-queue wave\|parity` | `sort: "material"` 커널의 큐와 정렬. `wave`(기본)는 원자 연산을 웨이브(Vulkan의 서브그룹)마다 합치고, 셰이딩이 읽는 값만 큐에 넣습니다. `parity`는 히트마다 원자 연산을 하고 히트의 값을 모두 넣습니다. 이때는 컴파일러가 셰이더에 웨이브 연산을 넣지 않습니다 |
| `--wave-state live\|parity` | wavefront 스테이지 사이에 저장하는 광선 상태. `live`(기본)는 스테이지를 넘어 쓰이는 값만 저장하고, 여러 버퍼에 나눠 두어 스테이지마다 필요한 필드만 읽고 쓰게 합니다. `parity`는 상태 전체를 버퍼 하나에 두고, 그렇게 줄이지 않습니다 |

`--wave-queue`와 `--wave-state`를 바꾸면 매니페스트에 있는 생성 버퍼가 `stride`뿐 아니라 개수까지 달라질 수 있고, `rounds` 필드도 달라질 수 있습니다.
셰이더와 매니페스트는 항상 같은 컴파일에서 나온 것을 함께 쓰세요.

컴파일러 자체를 고칠 때 쓰는 옵션입니다. `--dump-types`, `--emit-tir`, `--emit-tir-wave`를 주면 셰이더와 매니페스트를 쓰지 않습니다.

| 옵션 | 뜻 |
|---|---|
| `--dump-types` | 식마다 `번호 시작 끝 타입`을 한 줄로 출력합니다. 시작과 끝은 소스 파일의 바이트 위치입니다 |
| `--emit-tir` | 컴파일러의 중간 표현(TIR)을 출력합니다. `@wavefront`는 무시합니다. `--opt`의 기본이 0이 되고, `--wave-queue`나 `--wave-state`와 함께 쓸 수 없습니다 |
| `--emit-tir-wave` | 마찬가지로 TIR을 출력하되, `@wavefront` 커널을 스테이지로 나눈 뒤의 것입니다. `--opt`의 기본이 0이 됩니다 |
| `--tir-verify-each` | 최적화 패스마다 TIR을 검증합니다. 어긋나면 그 패스의 이름을 알려 주고 멈춥니다 |
| `--spv-selftest <file>`, `--tir-selftest`, `--tir-spv-selftest <dir>`, `--tir-hlsl-selftest <dir>` | 컴파일러의 자체 테스트. 입력 파일 없이 실행됩니다 |

그 밖에 `-h`와 `--help`는 도움말을, `-V`와 `--version`은 `yiric v1 (language v1)` 형식의 버전을 출력하고 끝납니다.

`--target`과 `--schedule`은 두 번 쓰면 오류입니다. 다른 옵션은 마지막에 쓴 값을 따릅니다.

### 타깃

| 타깃 | 나오는 것 | 외부 도구 |
|---|---|---|
| `spirv` | 엔트리마다 SPIR-V 1.6 모듈 하나. Vulkan 1.3 이상에서 씁니다 | 필요 없습니다. `yiric`이 직접 출력합니다 |
| `dxil` | 엔트리마다 DXIL 파일 하나. 셰이더 모델 6.5 | `dxc` |
| `hlsl` | 모든 엔트리가 들어 있는 HLSL 파일 하나. `dxc -T cs_6_5 -HV 2021 -E <entry>`로 컴파일합니다. 커널이 `half`를 쓰면 `-enable-16bit-types`를 더합니다 | 필요 없습니다 |
| `cpp` | C++ 소스 하나. [호스트 프로파일](#호스트-프로파일) 파일에만 씁니다 | 필요 없습니다 |

`--target dxil`은 `dxc`를 환경 변수 `YIRI_DXC`, `PATH`, `VULKAN_SDK` 아래의 `Bin`(또는 `bin`) 순서로 찾습니다. 무엇을 찾았는지, 그것으로
컴파일되는지는 `yiri doctor`로 확인할 수 있습니다. Windows용 Vulkan SDK에 `dxc`가 들어 있습니다.

`yiric`은 여러 엔트리의 `dxc`를 동시에 실행합니다. `dxc`의 메시지는 하나씩 실행했을 때와 똑같이 엔트리 순서대로 출력합니다. 엔트리 하나라도 `dxc`가
실패하면 이 엔트리들의 `.dxil` 파일은 하나도 남지 않으며, 지난번에 컴파일한 것도 남지 않습니다. `dxc`가 실행되는 동안 `yiric`을 멈추면 매니페스트는
남지 않고, 출력 옆에 임시 `.hlsl` 파일이 남을 수 있습니다. 이 파일은 지워도 됩니다.

`--target hlsl`과 `--target dxil`은 D3D12에서 쓸 수 없는 커널을 거부하고, 그 위치와 이름을 알려 줍니다. 커널이 쓰지 않는 선언과 호출하지 않는 함수는
보지 않습니다. 다음은 거부합니다.

- HLSL이 매니페스트와 다르게 배치하는 리소스. `buffer<float3>`가 한 예입니다. 전체 규칙은 [호스트 계약](host-contract.md#원소의-배치와-stride)에
  있습니다.
- 스레드가 1024개를 넘거나 z가 64를 넘는 `@numthreads`.
- 255를 넘는 `sort_buckets`.
- 원소 하나가 2048바이트를 넘는 `buffer<T>`.
- 정수 텍스처의 `.sample`.
- 끝나지 않는 커널. 어느 길로 가도, 조건이 항상 참이고 `break`도 `return`도 없는 루프에 이르는 커널입니다.
- HLSL에서 블록이 256단계보다 깊이 중첩되는 커널. 호출하는 함수의 블록과 `else if`도 한 단계씩 셉니다.

리소스, 구조체, 필드, 함수의 이름이 HLSL 예약어(`sample`, `pass` 등)이면 HLSL 안에서만 이름을 바꾸고 경고합니다. HLSL의 타입이나 내장 함수와 겹치는
이름은 경고 없이 바꿉니다. 매니페스트의 이름은 그대로입니다.

커널의 이름은 HLSL의 엔트리 이름이라 `--target hlsl`이 바꿀 수 없습니다. 그래서 커널의 이름이 예약어이거나, 커널이 자기 이름과 같은 HLSL 내장 함수를
쓰면(`normalize`라는 커널이 `normalize(v)`를 호출하는 경우) `--target hlsl`은 오류로 끝납니다. `--target dxil`은 `dxc`에 넘기는 HLSL 안에서만 이름을
바꿔 컴파일합니다. 이때도 파일과 매니페스트의 이름은 그대로입니다.

### 출력 파일

| 타깃 | 파일 |
|---|---|
| `spirv` | `<prefix>.<entry>.spv`, `<prefix>.yiri.json` |
| `dxil` | `<prefix>.<entry>.dxil`, `<prefix>.yiri.json` |
| `hlsl` | `<prefix>.hlsl`, `<prefix>.yiri.json` |
| `cpp` | `-o`의 값에 `.cpp`를 붙인 파일. 이미 `.cpp`로 끝나면 그대로 씁니다. `-o`가 없으면 현재 디렉터리의 `<입력 이름>.cpp`입니다 |

`<entry>`는 매니페스트의 `stages[].entry`이고 스케줄에 따라 정해집니다. 소스에 커널이 여럿이면 커널마다 엔트리가 나오고, 매니페스트 하나에 모두
들어갑니다.

| 스케줄 | 엔트리 |
|---|---|
| megakernel | `<kernel>` |
| `sort: "none"` | `<kernel>_init`, `<kernel>_bounce`, `<kernel>_resolve` |
| `sort: "material"` | `<kernel>` 뒤에 `_init`, `_queue_reset`, `_generate`, `_prepare_dispatch`, `_sort_count`, `_sort_offsets`, `_sort_scatter`, `_shade`, `_resolve`를 붙인 9개 |

`<prefix>`는 `-o`의 값에서 파일 이름의 마지막 `.`부터 끝까지를 뗀 것입니다. `-o`에는 디렉터리가 아니라 파일 이름의 앞부분을 줍니다.

| `-o`의 값 | 접두사 | 나오는 매니페스트 |
|---|---|---|
| `out/k` | `out/k` | `out/k.yiri.json` |
| `out/k.spv` | `out/k` | `out/k.yiri.json` |
| `out/v1.2` | `out/v1` | `out/v1.yiri.json`. 뗀 부분이 `spv`, `dxil`, `hlsl`, `json`, `yiri`, `xml`이 아니므로 경고합니다 |
| `out/` | `out/` | `out/.yiri.json`. 디렉터리만 쓰면 점으로 시작하는 파일이 되고, 경고합니다 |

- 출력 디렉터리가 없으면 중간 디렉터리까지 만듭니다. 만들 수 없으면 `yiric: cannot create directory …`를 출력하고 1로 끝납니다.
- 파일을 쓸 수 없으면 `yiric: cannot write <path>`를 출력하고 1로 끝납니다. 디스크가 차서 쓰다 만 파일은 지웁니다.
- 셰이더, 매니페스트, XML의 순서로 씁니다. 하나라도 쓰지 못하거나 `dxc`가 셰이더를 거부하면, 그 실행이 쓴 셰이더와 매니페스트를 지우고 1로 끝납니다.
  그래서 매니페스트가 있으면 거기 적힌 셰이더도 있습니다.
- 모두 쓴 뒤에 셰이더, HLSL, XML, C++ 파일마다 `yiric: wrote <path>`를 출력합니다. 매니페스트는 출력하지 않습니다.
- 출력은 소스를 덮지 않습니다. 출력의 이름이 소스나 임포트한 파일과 같거나 `--emit-xml`이 같은 실행의 다른 출력을 가리키면 2로 끝납니다.
  `--from-xml k.xml --emit-xml k.xml`은 그 파일을 고쳐 씁니다.
- `--emit-spvasm`처럼 표준 출력으로 내보내는 내용을 끝까지 쓰지 못하면 1로 끝납니다. 셰이더와 매니페스트는 그때 이미 쓴 뒤입니다.
- 컴파일이 실패하면 같은 접두사로 된 이전 매니페스트를 지웁니다. 명령줄이 잘못되어 2로 끝난 실행과 입력 파일이 없는 실행은 아무것도 지우지 않습니다.
- 이전 셰이더 파일은 지우지 않습니다. 스케줄을 바꿔 같은 접두사로 다시 컴파일하면 앞 스케줄의 엔트리 파일이 남습니다. 호스트는 매니페스트에 있는
  엔트리만 읽습니다.

`--emit-spvasm`, `--emit-hlsl`, `--dump-types`, `--emit-tir`, `--emit-tir-wave`, 자체 테스트, 도움말, 버전의 내용만 표준 출력으로 나갑니다. 진단과
`wrote` 줄은 표준 오류로 나갑니다.

### 임포트를 찾는 곳

`import name;`은 `name.yiri`를 먼저 임포트하는 파일과 같은 디렉터리에서 찾고, 그다음 `YIRI_LIB`에 지정한 디렉터리에서 순서대로 찾습니다.

```bash
YIRI_LIB=/path/to/lib yiric kernel.yiri -o out/k
```

PowerShell에서는 환경 변수를 먼저 설정합니다. 이 값은 그 창을 닫을 때까지 남습니다.

```powershell
$env:YIRI_LIB = "C:\path\to\lib"
yiric kernel.yiri -o out/k
```

디렉터리가 여럿이면 `;`나 `:`로 구분합니다. 한 글자 뒤의 `:`는 드라이브로 읽으므로(`C:/lib`), 이름이 한 글자인 상대 디렉터리 뒤에는 `;`를 씁니다. 찾지
못하면 찾아본 디렉터리를 순서대로 알려 줍니다.

```text
kernel.yiri:1:8: error: cannot find module `tone`: no tone.yiri in the directories searched
  searched . (the importing file's directory)
  searched /path/to/lib (YIRI_LIB)
  YIRI_LIB adds directories to search after the importing file's own, separated by `;` or `:`
yiric: 1 error(s), 0 warning(s)
```

### 진단

진단 하나는 `<file>:<line>:<col>: error: <message>`나 `<file>:<line>:<col>: warning: <message>` 형식의 한 줄이고 표준 오류로 나갑니다. 소스의 오류로
끝나면 마지막에 개수를 출력합니다.

```text
kernel.yiri:18:5: error: undefined name `visibilty`
yiric: 1 error(s), 0 warning(s)
```

- 줄과 칸은 1부터 셉니다. 칸은 UTF-8 바이트로 세므로 한글 한 글자가 3칸입니다.
- 임포트한 파일 안의 문제는 그 파일의 경로와 위치로 나옵니다. `--from-xml`이면 XML 파일의 줄과 칸입니다.
- 특정한 위치를 가리킬 수 없는 문제는 위치 없이 나옵니다. `yiric: cannot read kernel.yiri`나 `yiric: no @kernel entry point to compile in lib.yiri`가
  그런 예입니다.
- 이름과 타입의 검사를 마친 뒤 코드를 만드는 단계의 오류(코드 생성 오류)도 같은 형식으로 위치와 함께 나옵니다. 벡터끼리 `==`로 비교하면 이런 오류가
  납니다.
- 한 식에 이어 쓸 수 있는 연산자는 49,999개까지입니다. 모듈 상수가 다른 상수를 쓰는 사슬은 길이에 한도가 없지만, 상수가 직접 만든 함수를 호출하거나 `&&`, `||`의 오른쪽을 건너뛰면 다른 상수 399개를 거치는 것까지입니다. 한도는 모두 [언어
  명세](language.md#한도)에 있습니다.
- `--target dxil`에서 `dxc`가 셰이더를 거부하면 `dxc`의 메시지가 그대로 나옵니다. 어떤 입력에서만 끝나지 않는 루프나, 정수를 0으로 나눈 값을 저장하는
  문장이 그런 예입니다. `yiric`은 원인일 수 있는 부분마다 소스의 위치를 적은 경고를 덧붙입니다. `dxc`의 메시지에 나오는 위치는 `yiric`이 잠깐 쓰고
  지우는 HLSL 파일 `<prefix>.<entry>.hlsl`을 가리킵니다. `--emit-hlsl`을 더하면 그 HLSL을 볼 수 있습니다.
- `internal compiler error`라는 말이 들어 있는 오류는 소스가 아니라 컴파일러의 잘못입니다. 그 소스를 붙여 이슈를 올려 주세요.

### 경고

경고는 종료 코드를 바꾸지 않습니다. `--deny-warnings`를 주면 경고가 하나라도 있을 때 1로 끝나고, 셰이더와 매니페스트를 쓰지 않습니다. 컴파일할 때도,
`--check`나 `--dump-types`, `--emit-tir`, `--emit-tir-wave`를 쓸 때도 같습니다. 경고에는 두 가지 형식이 있고 둘 다 셉니다.

| 형식 | 알리는 것 |
|---|---|
| `<file>:<line>:<col>: warning: …` | 소스의 문제. 닫히지 않은 주석이나 모르는 이스케이프, 이름과 타입과 커널 규칙, 셀 수 없는 바운스 수, XML에 있는 너무 크거나 무한이거나 수가 아닌 값, `dxc`가 셰이더를 거부한 원인일 수 있는 부분 |
| `yiric: warning: …` | 명령줄과 이름에 대한 알림. `-o`의 값에서 뗀 부분, 디렉터리만 쓴 `-o`, 효과가 없는 `--emit-xml`, 호스트 프로파일 파일에 준 `--emit-spvasm`, `--emit-hlsl`, `--spirv-entry-main`, HLSL 예약어와 같은 이름 |

wavefront 커널의 바운스 수를 셀 수 없다는 경고(``the number of rounds of `…`'s bounce loop cannot be counted``)는 그냥 넘기면 안 됩니다. 매니페스트의
`bounces`가 커널의 루프 횟수와 달라서 megakernel과 결과가 다를 수 있다는 뜻입니다. 자동 빌드에서는 `--deny-warnings`로 막으세요.

### `--check`가 보지 않는 것

커널이 들어 있는 파일이면 `--check`는 `--target spirv`로 컴파일할 때와 같은 오류와 경고를 소스에서 찾습니다. 0으로 끝난 파일은 같은 옵션으로
SPIR-V까지 컴파일됩니다. 다음은 컴파일해야 드러납니다.

- `dxc`의 오류. `--target hlsl`이나 `--target dxil`을 함께 주면 그 타깃에서만 나는 오류와 경고까지 찾지만, `dxc`는 실행하지 않습니다.
- SPIR-V의 id가 4194303개를 넘을 만큼 큰 커널.
- 파일에 `@kernel`이 없는 것. 그래서 임포트해서 쓰는 라이브러리 파일도 `--check`로 검사할 수 있습니다. 라이브러리는 이름과 타입까지만 검사하고, 그
  안의 코드 생성 오류는 라이브러리를 임포트하는 커널을 검사할 때 나옵니다.

임포트하는 파일이 선언한 리소스를 이름으로 쓰는 라이브러리는 혼자 검사하면 `undefined name` 오류가 납니다. 그런 라이브러리는 임포트하는 커널로
검사하세요.

### 종료 코드

| 코드 | 뜻 |
|---:|---|
| 0 | 성공. 경고만 있을 때도 0입니다 |
| 1 | 소스나 환경의 문제. 문법, 임포트, 타입, 코드 생성 오류, `--deny-warnings`에 걸린 경고, `@kernel`이 없는 파일, `--target dxil`이나 `hlsl`의 거부, `dxc`가 없거나 실패함, 읽거나 쓸 수 없는 파일 |
| 2 | 명령줄의 문제. 모르는 옵션이나 값, 빠지거나 비어 있는 값(`-o ""`), 입력 파일을 지정하지 않음, 소스나 다른 출력을 덮는 출력, 타깃에 맞지 않는 `--emit-spvasm`이나 `--emit-hlsl`, 커널에 준 `--target cpp`, 호스트 프로파일 파일에 준 다른 타깃 |

### 호스트 프로파일

yiri로는 GPU 커널 말고 CPU에서 실행되는 프로그램도 쓸 수 있습니다. 이것을 호스트 프로파일이라고 하며, `yiric` 자신도 호스트 프로파일로 쓰여 있습니다.
커널을 쓰는 데에는 필요 없습니다.

파일이 커널인지 호스트 프로파일인지는 내용으로 정합니다. `module` 줄이 있으면 호스트 프로파일입니다. 없으면 `@kernel`이 하나라도 있을 때 커널이고, 그것도 없으면 `enum`이나 `@host`가 있을 때 호스트 프로파일입니다. 넷 다 없는 파일은 커널이
임포트하는 라이브러리로 봅니다. `module` 줄과 `@kernel`이 함께 있는 파일은 셰이더로 컴파일할 때도 `--check`에서도 2로 끝납니다. `--target cpp`를 주면 호스트 파일로 처리하고, `@kernel`이 아무 일도 하지 않는다는 경고가
나옵니다.

```bash
yiric tool.yiri --check
yiric tool.yiri --target cpp -o out/tool      # out/tool.cpp
```

`--target cpp`는 `add(a: 1, b: 2)`처럼 이름을 붙인 인자가 맞는지만 보고, 그 밖의 이름과 타입은 검사하지 않습니다. 그래서 `--check`를 먼저 실행하세요.
나온 C++ 파일은 C++20이고, 저장소의 `cpp/include/yiri_host_rt.hpp`를 포함하며 `cpp/src/host_rt.cpp`와 함께 컴파일합니다. 파일은 UTF-8이므로 MSVC에는
`/utf-8`을 주세요.

## 기계가 읽는 진단

`--diag-json`을 주면 위치가 있는 진단마다, 텍스트 줄 바로 뒤에 같은 내용의 JSON 객체 한 줄이 표준 오류로 나옵니다. 텍스트 줄과 종료 코드는
그대로입니다. `--check`와 보통 컴파일에서 모두 쓸 수 있습니다.

`apply.yiri`가 `shade.yiri`를 임포트하고, `shade.yiri`가 선언되지 않은 이름 `exposure`를 쓰는 경우를 예로 듭니다.

```text
$ yiric apply.yiri --check --diag-json
shade.yiri:2:16: error: undefined name `exposure`
{"file":"shade.yiri","line":2,"col":16,"severity":"error","message":"undefined name `exposure`","import_chain":["apply.yiri","shade.yiri"]}
yiric: 1 error(s), 0 warning(s)
```

텍스트 줄은 `{`로 시작하지 않습니다. 읽는 쪽은 `{`로 시작하는 줄만 JSON으로 읽으면 됩니다.

| 필드 | 뜻 |
|---|---|
| `file` | 텍스트 줄에 표시된 경로 |
| `line`, `col` | 시작 위치. 1부터 세고 `col`은 UTF-8 바이트입니다 |
| `end_line`, `end_col` | 끝 위치. 이 위치는 포함하지 않습니다. 끝을 아는 진단에만 있습니다. 문법 오류의 대부분, 글자나 XML을 읽는 단계의 오류와 경고, 찾지 못한 임포트가 여기에 해당합니다. 이름과 타입 검사와 그 뒤 단계의 진단에는 없습니다. 없으면 시작 위치의 토큰을 표시하세요 |
| `severity` | `"error"` 또는 `"warning"` |
| `message` | 진단 문구 |
| `import_chain` | 임포트한 파일에서 난 진단에만 있습니다. 입력 파일에서 그 파일까지 임포트를 따라간 경로들이고 양 끝을 포함합니다 |
| `notes` | 덧붙인 줄이 있을 때만 있습니다. 텍스트에서는 2칸 들여 표시됩니다. 임포트를 찾아본 디렉터리와, 잘못된 상수를 쓰는 위치가 여기에 옵니다 |

- 문자열은 올바른 UTF-8입니다. UTF-8이 아닌 바이트는 U+FFFD로 바뀝니다.
- 필드는 더해질 수 있습니다. 모르는 필드는 무시하세요.
- 위치가 없는 메시지, `dxc`의 메시지, 끝의 개수 줄은 텍스트로만 나옵니다. 종료 코드가 0이 아닌데 `"error"`인 객체가 없으면 텍스트 줄을 보여 주세요.

[VS Code 확장](../../tools/vscode-yiri/README.ko.md)이 이 출력을 읽습니다.

## `yiri`

### 설치

```bash
./build/yiri install
```

`yiri`와 `yiric`을 설치 루트 아래의 `bin`에 복사합니다. 이미 있으면 덮어쓰므로 새 버전으로 바꿀 때도 같은 명령을 씁니다. 두 프로그램에는 C++ 런타임이
들어 있어서 Windows에서 Visual C++ 재배포 패키지가 필요 없습니다. 설치 루트는 환경 변수 `YIRI_HOME`으로 정하고, 없으면 다음과 같습니다.

| OS | 설치 루트 |
|---|---|
| Windows | `%LOCALAPPDATA%\yiri` |
| 그 밖 | `~/.yiri` |

`YIRI_HOME`이 `%USERPROFILE%`, `%LOCALAPPDATA%`, `$HOME` 자체이면 설치를 거부합니다. 그 아래의 폴더를 지정하세요. 설치 루트에 `env`라는 폴더나, `yiri install`이 쓰지 않은 `env` 파일이 이미 있으면
`yiri install`은 아무것도 복사하지 않고 1로 끝납니다.

**패키지.** Windows에서는 [릴리스 페이지](https://github.com/quartzne/yiric/releases)의 설치 프로그램이 `yiri install`을 대신 실행하고, 실패하면 그 메시지를 보여 줍니다.
`/VERYSILENT /SUPPRESSMSGBOXES`를 주면 설치 프로그램이 창을 열지 않으며, 설치에 성공했을 때만 종료 코드가 0입니다. 설치 프로그램은 Windows 설정의 설치된
앱 목록에도 yiri를 추가하고, 그 항목이 쓸 `yiri.exe`를 `%LOCALAPPDATA%\Programs\yiri`에 하나 더 둡니다. Linux에서는 압축을 푼 폴더에서
`./yiri install`을 실행하세요.

**Windows.** 사용자 `PATH`의 맨 앞에 `bin`을 넣습니다. 새로 연 터미널부터 `yiri`를 쓸 수 있습니다. 탐색기의 `.yiri` 파일에는 yiri 아이콘을 붙입니다.
현재 사용자의 레지스트리에 그림의 경로만 쓰므로(`HKCU\Software\Classes\.yiri\DefaultIcon`) 관리자 권한이 필요 없고, 파일을 여는 프로그램은 바뀌지
않습니다. 다른 프로그램이 이미 `.yiri`를 맡고 있으면 건드리지 않고 알려 줍니다.

**Linux와 macOS.** `PATH`를 바꾸지 않습니다. 설치 루트에 `env` 파일을 써 두고, 셸의 시작 파일에 넣을 줄을 출력합니다. 그 줄은 직접 추가하세요. 한 번만
하면 됩니다.

```bash
echo '. "$HOME/.yiri/env"' >> ~/.bashrc    # zsh이면 ~/.zshrc
```

`YIRI_HOME`을 바꿔 설치했다면 그 아래의 `env`를 읽으세요. `yiri install`이 출력하는 줄에 그 경로가 들어 있습니다.

| 옵션 | 뜻 |
|---|---|
| `--no-path` | 두 프로그램을 복사하기만 합니다. `PATH`와 파일 아이콘은 그대로 둡니다 |
| `--no-icon` | 파일 아이콘을 붙이지 않습니다 |

`dxc`는 설치하지 않습니다. 찾지 못하면 설치 끝에 그 사실을 알려 줍니다.

### 제거

```bash
yiri uninstall
```

설치한 파일을 지웁니다. 설치 루트에 있던 다른 것은 건드리지 않습니다. Windows에서는 사용자 `PATH`의 항목과 파일 아이콘 등록도 지우며, `--keep-path`를 주면 `PATH`는 그대로 둡니다. Linux와 macOS에서는 셸의 시작 파일에 넣은 줄을
직접 지우세요.

Windows에서 설치 프로그램으로 설치했다면 Windows 설정의 설치된 앱 목록에서 yiri를 제거하세요. 그 항목이 `yiri uninstall`을 실행한 다음 자신도 목록에서
지웁니다. `yiri uninstall`만 실행하면 목록의 항목은 거기서 제거할 때까지 남아 있습니다. 어느 쪽이든 `YIRI_HOME`이 설치할 때와 같아야 합니다.

Windows에서는 실행 중인 프로그램의 파일을 지울 수 없습니다. 그래서 설치된 `yiri`로 제거하면 그 `yiri.exe`를 임시 디렉터리로 옮기고 어디로 옮겼는지
알려 줍니다. 옮긴 파일은 나중에 지워도 됩니다. 옮길 수도 없으면(예를 들어 임시 디렉터리가 다른 드라이브에 있을 때) 남은 파일의 경로를 출력하고 1로
끝납니다.

### 어느 `yiric`을 쓰나

`yiri`는 다음 순서로 `yiric`을 찾아 실행합니다.

1. 설치된 것(`<설치 루트>/bin`)
2. 환경 변수 `YIRI_YIRIC`이 가리키는 것
3. 실행한 `yiri`와 같은 디렉터리
4. 그 위 디렉터리

그래서 새로 빌드한 `./build/yiri`도 설치된 `yiric`이 있으면 그것을 씁니다. 새 컴파일러를 쓰려면 `./build/yiric`을 직접 실행하거나
`./build/yiri install`을 다시 하세요. 지금 어느 것이 쓰이는지는 `yiri which`로 알 수 있습니다. `yiri install`은 2번부터 찾습니다.

### 명령

| 명령 | 하는 일 |
|---|---|
| `yiri install [--no-path] [--no-icon]` | [설치](#설치) |
| `yiri uninstall [--keep-path]` | [제거](#제거) |
| `yiri init [dir]` | `dir`(없으면 현재 디렉터리)에 작은 커널 `kernel.yiri`를 씁니다. 이미 있으면 1로 끝납니다 |
| `yiri check <file.yiri…> [options]` | 파일마다 `yiric <file> --check`를 실행합니다. `.yiri`로 끝나지 않는 인자는 `yiric`의 옵션으로 넘깁니다. 종료 코드는 마지막으로 실패한 파일의 것입니다. 디렉터리는 받지 않습니다. 디렉터리에는 `yiri compile <dir> --check`를 쓰세요 |
| `yiri compile <dir> [-o <outdir>] [options]` | [디렉터리를 컴파일합니다](#yiri-compile-dir) |
| `yiri list <file>` | 커널의 이름과 스케줄, 스테이지를 출력합니다 |
| `yiri plan <file> [options]` | [할당 계획을 출력합니다](#yiri-plan) |
| `yiri validate <file…>` | 매니페스트가 schema 1에 맞는지 검사합니다. 맞으면 아무것도 출력하지 않고 0으로, 틀리면 이유를 출력하고 1로 끝납니다 |
| `yiri doctor` | 버전, 설치 위치, `PATH`, 쓸 `yiric`과 `dxc`, `spirv-val`을 출력하고, SPIR-V 컴파일, DXIL 컴파일, GPU 실행이 되는지를 한 줄씩 알려 줍니다. 종료 코드는 항상 0입니다 |
| `yiri which` | 실행할 `yiric`의 경로를 출력합니다. 없으면 1로 끝납니다 |
| `yiri home`, `yiri env` | `yiri home`은 설치 루트를, `yiri env`는 그 아래의 `bin` 경로를 출력합니다 |
| `yiri version`, `-V`, `--version` | `yiri`의 버전과 쓸 `yiric`의 경로를 출력합니다 |
| `yiri help`, `-h`, `--help` | 도움말. 인자 없이 실행해도 같습니다 |
| `yiri help <command>`, `yiri <command> --help` | 그 명령의 사용법. 출력만 하고 명령을 실행하지 않습니다 |
| `yiri <file.yiri> [options]`, `yiri compile <file.yiri> [options]` | 인자를 그대로 `yiric`에 넘깁니다 |

첫 인자가 이 명령 가운데 하나가 아니면 인자를 모두 `yiric`에 넘깁니다. 다만 `-`로 시작하지 않고, 있는 파일도 아니고, `.`, `/`, `\`, `:`도 들어 있지
않은 말은 잘못 쓴 명령으로 봅니다. 그때는 ``yiri: unknown command `…` ``를 출력하고 2로 끝납니다.

`install`, `uninstall`, `doctor`, `which`, `home`, `env`, `version`은 모르는 인자를 무시하고, 무시한 것마다 `yiri: warning: ignoring …`을 출력합니다.

`yiri doctor`는 작은 커널을 임시 디렉터리에 실제로 컴파일해 보고, 안 되면 이유와 설치해야 할 것을 같은 줄에 표시합니다. GPU는 쓰지 않습니다. 설치된
Vulkan 드라이버의 버전만 보므로, 장치가 ray query를 지원하는지는 알려 주지 못합니다.

`list`, `plan`, `validate`의 `<file>`은 매니페스트이거나 소스 파일입니다. 이름이 `.json`으로 끝나지 않으면 소스로 보고, 임시 디렉터리에 컴파일해
매니페스트를 얻은 뒤 지웁니다. 이때 `yiric`의 진단은 표준 오류로 그대로 나옵니다. 소스의 `@wavefront`를 따르므로, megakernel로 컴파일한 결과를 보려면
`yiric --schedule megakernel`로 만든 매니페스트를 주세요.

### `yiri plan`

엔진이 이 커널을 실행하려면 무엇을 준비하고 어떤 순서로 디스패치해야 하는지 출력합니다. `yiri::plan_kernel`의 결과입니다.

```text
$ yiri plan out/path.yiri.json --rays 1048576
kernel path_trace schedule wavefront
required scene origins material_ids albedo radiance
generated yiri_path_trace_state slot 5 bytes 37748736
generated yiri_path_trace_state1 slot 6 bytes 12582912
generated yiri_path_trace_alive slot 7 bytes 4194304
sequence path_trace_init path_trace_bounce path_trace_bounce path_trace_bounce path_trace_bounce path_trace_resolve
```

`required`는 엔진이 채울 이름, `generated`는 호스트가 만들어 줄 버퍼와 그 크기입니다. 여기처럼 광선 상태를 담는 버퍼가 여럿일 수 있습니다.
`sequence`는 디스패치 순서입니다. 간접 디스패치에는 `(indirect)`가 붙습니다. 그 바운스에 할 일이 없는 스테이지는 매니페스트의
[`rounds`](host-contract.md#stages) 필드에 따라 순서에서 빠집니다.

| 옵션 | 뜻 |
|---|---|
| `--rays N` | 광선 수. 기본은 1024입니다 |
| `--width W`, `--height H` | 화면 크기. `dispatch`가 `extent`인 커널에는 둘 다 필요합니다 |
| `--bounces N` | 반복할 바운스 수. 주지 않으면 매니페스트의 `bounces`를 씁니다. 계획은 디스패치 1,048,576개까지입니다 |

매니페스트에 커널이 여럿이면 첫 커널만 계산합니다. 값이 수가 아니거나 범위를 벗어나면 2로 끝납니다. 광선 수가 `capacity`보다 크거나, 디스패치 하나의 그룹 수가 2^32-1을 넘거나, 디스패치가 너무 많은 것처럼 계획을 세울 수 없으면 1로 끝납니다.

### `yiri compile <dir>`

디렉터리에 바로 들어 있는 `*.yiri`를 이름 순서로 하나씩 컴파일합니다. 하위 디렉터리는 보지 않습니다.

- `-o`는 접두사가 아니라 출력 디렉터리입니다. 파일마다 출력의 접두사는 `<outdir>/<.yiri를 뺀 파일 이름>`입니다. 그래서 `tone.v1.yiri`는
  `<outdir>/tone.v1.*`에 씁니다. `-o`가 없으면 소스 옆에 쓰고, 호스트 프로파일 파일의 `.cpp`만 현재 디렉터리에 씁니다.
- 다른 옵션은 파일마다 `yiric`에 넘깁니다. 호스트 프로파일 파일에는 `--target cpp`를 대신 넘깁니다. `--emit-xml`은 파일 하나의 이름이므로 XML로 쓸
  소스가 하나일 때만 줄 수 있습니다.
- 같은 디렉터리의 다른 파일이 임포트하는 라이브러리는 건너뛰고 `yiri: skipping <file>: a library imported by <file>`을 출력합니다. 임포트하는 파일을
  컴파일할 때 함께 들어가기 때문입니다. `--check`에서도 같으므로 답이 컴파일과 같고, 라이브러리의 오류는 임포트하는 파일을 검사할 때 나옵니다.
  `--dump-types`, `--emit-tir`, `--emit-xml`처럼 라이브러리만으로도 되는 옵션을 주면 건너뛰지 않습니다.
- 디렉터리의 어느 파일도 임포트하지 않는 라이브러리는 따로 처리합니다. `--check`는 통과하지만, `@kernel`이 없으므로 컴파일은 실패합니다.
- 실패한 파일이 있어도 나머지를 계속 컴파일하고, 마지막으로 실패한 파일의 종료 코드로 끝납니다. 마지막 줄 `yiri: 1 of 3 files failed: …`에는 실패한
  파일의 이름이 나옵니다. 파일을 여럿 준 `yiri check`도 같습니다. `.yiri` 파일이 없으면 2로 끝납니다.

### 종료 코드

0은 성공, 1은 실패, 2는 명령줄의 문제입니다. `check`, `compile`과 소스를 바로 넘기는 명령은 `yiric`의 종료 코드를 그대로 돌려줍니다.

## 환경 변수

| 변수 | 읽는 것 | 뜻 |
|---|---|---|
| `YIRI_HOME` | `yiri`, VS Code 확장 | 설치 루트 |
| `YIRI_YIRIC` | `yiri`, `yiri_bench` | 쓸 `yiric`의 경로. `yiri`는 설치된 `yiric`이 있으면 그것을 먼저 씁니다 |
| `YIRI_LIB` | `yiric`, VS Code 확장 | 임포트를 찾을 디렉터리들. [임포트를 찾는 곳](#임포트를-찾는-곳)에 있습니다 |
| `YIRI_DXC` | `yiric`, `yiri`, `yiri_bench` | `dxc`의 경로 |
| `YIRI_D3D12_DEBUG` | D3D12 참조 런타임 | `1`이면 런타임이 장치를 만들 때 디버그 레이어와 GPU 기반 검증을 켭니다. Windows의 선택적 기능 "그래픽 도구"가 있어야 합니다. 저장소의 D3D12 프로그램은 경고나 오류 메시지가 하나라도 있으면 실패로 끝납니다 |
| `YIRI_GPU_TRACE`, `YIRI_GPU_TIMEOUT_MS` | Vulkan 참조 런타임 | GPU가 멈춘 스테이지를 찾는 데 씁니다. [GPU가 멈추거나 장치를 잃을 때](gpu-tracking.md)에 있습니다 |

다음은 `yiric`의 옵션과 같은 일을 합니다. 벤치마크처럼 `yiric`을 대신 실행하는 프로그램에 옵션을 전할 때 씁니다.

| 변수 | 값 | 같은 옵션 |
|---|---|---|
| `YIRI_OPT` | `0`, `1` | `--opt` |
| `YIRI_FP_CONTRACT` | `on`, `off` | `--fp-contract` |
| `YIRI_WAVE_QUEUE` | `wave`, `parity` | `--wave-queue` |
| `YIRI_WAVE_STATE` | `live`, `parity` | `--wave-state` |

옵션을 함께 주면 옵션을 따릅니다. 변수를 썼으면 `yiric: opt 0 (YIRI_OPT)`처럼 한 줄을 출력하고, 값이 틀리면 `yiric: ignoring …`을 출력하고 무시합니다.
이 변수들은 컴파일할 때 읽습니다. `--check`도 컴파일할 때와 같은 답을 내려고 읽지만 그 줄을 출력하지 않습니다. `--emit-tir-wave`는 뒤의 2개만 읽고,
`--emit-tir`은 읽지 않습니다.

나머지는 컴파일러를 개발할 때 씁니다. 뜻이 바뀌거나 없어질 수 있습니다.

| 변수 | 값 | 뜻 |
|---|---|---|
| `YIRI_TIR_VERIFY_EACH` | `1` | `--tir-verify-each`와 같습니다 |
| `YIRI_TIR_VERIFY_DUMP` | `1` | 그 검증이 멈출 때 TIR도 출력합니다 |
| `YIRI_OPT_SKIP` | `flatten`, `ray-flags`, `flatten,ray-flags` | 이름을 적은 [최적화 패스](architecture.md#최적화)를 끕니다. 그 패스의 효과를 측정할 때 씁니다 |
| `YIRI_WAVE_SORT_ROUNDS` | `0`~`64` | `0`이면 `--wave-queue wave`의 정렬이 항목마다 원자 연산을 합니다. 다른 값이면 웨이브에서 키가 같은 스레드를 묶으며, 이것이 기본입니다 |
| `YIRI_WAVE_SORT_RUNS` | `0`~`64` | 정렬할 때 큐를 이웃한 항목의 구간 몇 개로 나누는지 정합니다. `0`과 `1`은 나누지 않습니다. 변수가 없으면 광선 상태가 240바이트 이상인 커널은 최대 64개로 나누고, 나머지 커널은 나누지 않습니다. 한 구간의 항목은 적어도 4,096 × `sort_buckets`개이므로, 작은 프레임은 나누지 않고 한 번에 정렬합니다 |

## Windows의 한글 경로

MSVC나 MSVC ABI의 Clang으로 빌드한 프로그램은 인자, 환경 변수, 임시 디렉터리의 경로를 UTF-8로 읽습니다. 시스템의 코드 페이지와 상관없이 한글이 들어
있는 경로를 쓸 수 있고, `yiric`이 `dxc`를 실행할 때도 마찬가지입니다. Windows 10 1903 이상이 필요합니다. MinGW로 빌드한 것은 시스템의 코드 페이지를
따릅니다.

진단에 표시되는 경로도 UTF-8입니다. 코드 페이지가 949인 콘솔에서 한글이 깨져 보이면 `chcp 65001`로 바꾸세요.

같은 프로그램은 260글자가 넘는 경로도 쓸 수 있습니다. Windows의 긴 경로 설정(`LongPathsEnabled`)이 켜져 있어야 합니다. `dxc`는 긴 경로를 열지 못하므로
`--target dxil`의 `-o`에는 짧은 경로를 주세요.

한글 경로와 긴 경로는 실행 파일에 들어 있는 설정으로 켜집니다. 참조 런타임을 링크한 엔진은 자기 실행 파일의 설정을 따릅니다. 그러므로 런타임에 그런
경로를 넘기려면 `cmake/yiri-utf8.manifest`를 엔진의 실행 파일에 넣으세요.
