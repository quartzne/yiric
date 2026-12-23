# 구조

`yiric`이 소스를 SPIR-V와 DXIL로 바꾸는 과정, 컴파일러를 빌드하는 순서, 런타임과 테스트가 하는 일, 그리고 그 코드가 저장소의 어디에 있는지 설명합니다.
컴파일러의 동작이 궁금하거나 컴파일러를 고치려는 사람을 위한 문서입니다. 커널을 쓰거나 엔진에 넣는 데에는 필요 없습니다.

컴파일러를 고칠 때 지킬 규칙과 테스트를 더하는 방법은 [docs/agents/compiler.md](../agents/compiler.md)(영어)에 있습니다.

## 전체 흐름

```text
kernel.yiri ----> lexer, parser --+
kernel.xml -----> xml ------------+----> AST
                                          |
                                     import, sema
                                          |
                                      tir_build
                                          |
                                         TIR
                                          |
                                      tir_wave ---------> kernel.yiri.json
                                          |
                                       tir_opt
                                          |
                         +----------------+----------------+
                         |                                 |
                   tir_spv, spv                      tir_hlsl, dxc
                         |                                 |
                kernel.<entry>.spv                kernel.<entry>.dxil
```

1. 소스를 읽어 구문 트리(AST)를 만들고, 임포트한 파일을 합치고, 이름과 타입과 커널의 규칙을 검사합니다.
2. AST를 TIR로 바꿉니다. TIR은 값마다 타입이 있는 SSA 형태의 중간 표현입니다. 이 뒤의 단계는 모두 TIR을 읽고 고칩니다.
3. `@wavefront` 커널을 스테이지로 나누고 매니페스트를 만듭니다.
4. 스테이지마다 최적화합니다.
5. TIR을 SPIR-V나 HLSL로 바꿉니다. DXIL은 그 HLSL을 `dxc`로 컴파일한 것입니다.

SPIR-V를 만들 때는 외부 도구를 쓰지 않습니다. 두 타깃은 4단계까지 같고, 매니페스트는 3단계에서 나오므로 타깃과 상관없이 같습니다.

## 저장소에서 찾기

| 디렉터리 | 내용 |
|---|---|
| `selfhost/compiler/` | 컴파일러 `yiric`. yiri로 쓰여 있습니다 |
| `selfhost/probes/` | [호스트 프로파일](language.md#호스트-프로파일)을 테스트하는 작은 프로그램 |
| `cpp/src/` | 컴파일러를 처음 컴파일하는 [시드 컴파일러](#부트스트랩)와, 컴파일러가 실행될 때 쓰는 `host_rt.cpp`와 `pool_alloc.cpp` |
| `cpp/vm/` | 호스트 프로파일 프로그램을 바로 실행하는 `yiri_jit` |
| `cpp/cli/` | 명령줄 프로그램 `yiri` |
| `cpp/manifest/` | 매니페스트를 읽고 디스패치를 계획하는 라이브러리 `yiri::manifest` |
| `cpp/runtime/vk/`, `cpp/runtime/dx12/` | 참조 런타임 `yiri::runtime_vk`, `yiri::runtime_dx12` |
| `cpp/bench/`, `cpp/viewer/` | 벤치마크와 Windows용 뷰어 |
| `cpp/include/` | C++ 헤더. 이 가운데 [일부만 설치됩니다](compatibility.md#설치되는-것) |
| `schema/` | 매니페스트의 JSON 스키마 |
| `examples/`, `samples/` | 예제 커널과 C++ 예제 둘. 하나는 그림을 그리고, 하나는 매니페스트만 읽습니다 |
| `lib/` | 임포트해서 쓰는 커널 라이브러리와 디노이저 |
| `bench/kernels/` | 벤치마크 커널. `control/`에는 비교 대상인 손으로 쓴 HLSL이 있습니다 |
| `tests/`, `cpp/tests/` | 테스트의 입력과 골든, C++ 테스트 |
| `cmake/` | 부트스트랩, 테스트 등록, 설치 |
| `scripts/`, `tools/` | 개발용 스크립트와 [VS Code 확장](../../tools/vscode-yiri/README.ko.md) |

아래에서 디렉터리 없이 쓴 `.yiri` 파일은 모두 `selfhost/compiler/`에 있습니다.

## 컴파일 단계

`main.yiri`가 명령줄을 읽고 각 단계를 순서대로 호출합니다. 단계마다 중간 결과를 출력하는 옵션이 있습니다. 전체 목록은 [명령줄 도구](cli.md#옵션)에
있습니다.

### 읽기

`lexer.yiri`가 소스를 토큰으로, `parser.yiri`가 토큰을 AST로 바꿉니다. `--from-xml`이면 `xml.yiri`가 [XML 문서](xml-interchange.md)에서 같은 AST를
만듭니다. 그 뒤의 단계는 입력이 어느 쪽이었는지 모릅니다.

호스트 프로파일 파일은 임포트를 합친 뒤 `hostcpp.yiri`가 AST에서 C++ 소스를 바로 쓰고 끝납니다. TIR부터의 단계는 커널에만 해당합니다.

### 임포트와 검사

`main.yiri`가 임포트한 파일을 찾아 읽고, 임포트한 선언을 앞에, 입력 파일의 선언을 뒤에 놓아 하나로 합칩니다. `reach.yiri`는 임포트한 함수 가운데 입력
파일에서 호출을 따라가도 닿지 않는 것을 찾습니다. 그런 함수가 선언되지 않은 이름을 쓰면 오류로 보지 않고 출력에서 뺍니다.

`sema.yiri`가 이름, 타입, 커널과 `@wavefront`의 규칙을 검사합니다. 함수 3개 이상이 돌아가며 호출하는 재귀는 `const_rec.yiri`가 찾습니다. 그런 호출은
최적화가 지울 수도 있으므로, 최적화까지 마친 TIR을 만들어 보고 거기 남은 호출로 판정합니다. 진단의 줄과 칸, JSON은 `diagnostics.yiri`가 만듭니다.

오류가 없으면 `sema.yiri`가 식마다 타입을 기록한 표를 만듭니다. 다음 단계는 타입을 다시 추론하지 않고 이 표를 읽습니다. 표의 내용은 `--dump-types`로
출력할 수 있습니다.

### TIR

`tir_build.yiri`가 문장을, `tir_build_expr.yiri`가 식을 TIR로 바꿉니다. 작은 커널로 보면 이렇습니다.

```yiri
resource src: buffer<float>;
resource dst: buffer<float>;

@kernel
@numthreads(64, 1, 1)
fn twice(@dispatch_id d: uint3) {
    let i = d.x;
    if i < dst.len() {
        dst[i] = src[i] * 2.0;
    }
}
```

위의 커널을 `double.yiri`로 저장하고 `yiric double.yiri --emit-tir`을 실행한 결과입니다. 이 옵션은 최적화하기 전의 TIR을 출력합니다.

```text
global @src: ptr<storage_buffer, buffer<f32>> set(0) binding(0)
global @dst: ptr<storage_buffer, buffer<f32>> set(0) binding(1)
global @dispatch_id: ptr<input, u32x3> builtin(global_invocation_id)

fn twice() -> void kernel(64, 1, 1) {
^0:
    %d.0 = var ptr<function, u32x3>
    %i.1 = var ptr<function, u32>  ; src 127
    %2 = load u32x3 @dispatch_id
    store %d.0, %2
    %3 = access ptr<function, u32> %d.0, i32 0  ; src 135
    %4 = load u32 %3  ; src 135
    store %i.1, %4  ; src 127
    %5 = load u32 %i.1  ; src 147
    %6 = buf_len u32 @dst  ; src 151
    %7 = lt bool %5, %6  ; src 147
    selection_merge ^2
    br_cond %7, ^1, ^2  ; src 144
^1:
    %8 = load u32 %i.1  ; src 184
    %9 = res_elem ptr<storage_buffer, f32> @src, %8  ; src 180
    %10 = load f32 %9  ; src 180
    %11 = mul f32 %10, f32 2.0  ; src 180
    %12 = load u32 %i.1  ; src 175
    %13 = res_elem ptr<storage_buffer, f32> @dst, %12  ; src 171
    store %13, %11  ; src 171
    br ^2  ; src 144
^2:
    ret
}
```

- 리소스는 전역이고, 선언한 순서대로 `binding`을 받습니다. 어노테이션이 붙은 커널 매개변수는 `builtin` 입력이 됩니다.
- 지역 변수는 모두 `var`이고 `load`와 `store`로 읽고 씁니다. 이것을 값으로 바꾸는 일은 최적화가 합니다.
- 명령마다 결과의 타입이 적혀 있습니다. 암시적 변환은 없습니다. `float`와 `int` 변수를 더하는 식처럼 소스에서 생략한 변환은 `convert` 명령으로 나타납니다.
- 제어 흐름은 SPIR-V처럼 구조가 있습니다. 갈라지는 블록은 `selection_merge`나 `loop_merge`로 다시 만나는 블록을 밝힙니다.
- `; src 180`은 그 명령이 나온 위치를 소스의 바이트 위치로 표시한 것입니다.

자료 구조와 그것을 만드는 함수는 `tir.yiri`에, 텍스트로 출력하는 코드는 `tir_dump.yiri`에 있습니다. `tir_verify.yiri`는 TIR이 규칙에 맞는지
검사합니다. 블록이 분기나 `ret`으로 끝나는지, 값이 쓰이기 전에 정해지는지, 구조가 있는 제어 흐름인지, 피연산자의 타입이 맞는지를 봅니다. 컴파일러는
TIR을 만든 뒤, 스테이지로 나눈 뒤, 최적화한 뒤에 이 검사를 합니다. 여기서 걸리면 커널이 아니라 컴파일러의 잘못이며, 이때는 셰이더를 쓰지 않고
멈춥니다.

커널의 잘못 가운데 일부는 TIR을 만들거나 스테이지로 나눌 때 드러납니다. 벡터끼리 `==`로 비교하는 식이나 나눌 수 없는 바운스 루프가 그런 예입니다. 이런
오류도 소스의 줄과 칸과 함께 표시합니다(`low_diag.yiri`). `--check`는 컴파일과 똑같이 스테이지로 나누는 데까지 갑니다. 둘이 `lower.yiri`의 같은 함수를
호출하므로 같은 오류가 나옵니다. `--target hlsl`이나 `--target dxil`을 함께 주면 `--check`는 파일을 쓰기 직전까지 갑니다.

### 최적화

`tir_opt.yiri`가 다음 순서로 패스를 실행합니다. `--opt 0`이면 하지 않습니다.

1. 닿지 않는 블록을 지웁니다.
2. 함수 호출을 모두 호출한 곳에 펼칩니다(인라인). 커널에서는 재귀를 할 수 없으므로 남는 호출이 없습니다. 어느 커널에서도 닿지 않는 함수는 버립니다.
3. 지역 변수를 SSA 값으로 바꿉니다(mem2reg). 구조체는 필드마다 나누고 벡터는 통째로 다룹니다.
4. 다음을 더 바뀌는 것이 없을 때까지, 최대 12번 반복합니다.
   - 상수를 계산하고 식을 단순하게 합니다.
   - 비어 있는 `if`와 `switch`를 지우고, 본문이 한 번만 실행되는 루프를 풀고, 한 줄로 이어진 블록을 붙입니다.
   - 3을 다시 합니다.
   - 같은 계산을 하나로 합칩니다.
   - 한 블록 안에서 이미 읽거나 쓴 메모리를 다시 읽지 않습니다.
   - 결과가 쓰이지 않는 명령을 지웁니다.
5. 필터처럼 버퍼의 이웃한 원소를 읽는 작은 루프의 본문을 분기 없는 블록 하나로 바꿉니다(`flatten`). 그런 다음 4를 한 번 더 합니다.
6. 언어 명세의 [ray query](language.md#ray-query)에서 설명한 대로 ray query에 플래그를 더합니다(`ray-flags`). 플래그 때문에 결과가 바뀔 수 있는 단 한
   가지 경우도 거기에 있습니다.

위의 커널은 `--opt 1`에서 이렇게 됩니다. 전역은 그대로라서 뺐습니다.

```text
// ...
fn twice() -> void kernel(64, 1, 1) {
^0:
    %0 = load u32x3 @dispatch_id
    %1 = extract u32 %0, 0  ; src 135
    %2 = buf_len u32 @dst  ; src 151
    %3 = lt bool %1, %2  ; src 147
    selection_merge ^2
    br_cond %3, ^1, ^2  ; src 144
^1:
    %4 = res_elem ptr<storage_buffer, f32> @src, %1  ; src 180
    %5 = load f32 %4  ; src 180
    %6 = mul f32 %5, f32 2.0  ; src 180
    %7 = res_elem ptr<storage_buffer, f32> @dst, %1  ; src 171
    store %7, %6  ; src 171
    br ^2  ; src 144
^2:
    ret
}
```

GPU에서 계산한 값과 달라질 수 있는 변형은 하지 않습니다. `x * 1.0`을 `x`로 바꾸지 않고, 실수 나눗셈이나 `sin` 같은 함수를 미리 계산하지 않습니다.
버퍼에 쓰는 명령을 지우지 않고, 명령을 루프 밖으로 옮기지 않으며, 루프를 펼치지 않습니다.

5단계만 명령을 다른 분기로 옮깁니다. 픽셀의 이웃을 하나씩 읽는 루프는 흔히 그중 일부를 `continue`로 건너뜁니다. 그러면 분기마다 GPU는 그 앞에서 읽은
메모리를 기다려야 합니다. 5단계를 거치면 모든 이웃에 대해 본문 전체가 실행되고, 소스에서 건너뛰었을 결과는 버려집니다. 그래서 GPU가 여러 반복의 원소를
한꺼번에 가져올 수 있습니다. 소스가 읽기를 건너뛰었을 곳에서는 이미 읽었거나 쓴 원소를 읽으므로 버퍼 밖을 읽는 일은 없습니다. 컴파일러는 반복 횟수가
작은 상수이고, 다른 스레드가 볼 수 있는 효과가 본문에 없을 때만 이렇게 합니다. 루프는 대개 빨라지지만, 이웃을 거의 다 건너뛰는 루프는 느려질 수
있습니다. `YIRI_OPT_SKIP=flatten`으로 [이 단계를 끄고](cli.md#환경-변수) 비교해 볼 수 있습니다.

`--fp-contract off`이면 최적화한 뒤 실수의 덧셈, 뺄셈, 곱셈에 표시를 남깁니다. 이 표시가 SPIR-V에서는 `NoContraction`, HLSL에서는 `precise`가 됩니다.
HLSL에서는 나눗셈과, `dxc`가 여러 연산으로 푸는 내장 함수(`dot`, `normalize`, `lerp` 등)에도 `precise`를 붙입니다.

`--tir-verify-each`를 주면 패스마다 TIR을 검사하고, 어긋나면 그 패스의 이름을 출력하고 멈춥니다. 어느 패스가 잘못했는지 찾을 때 씁니다.

| 파일 | 패스 |
|---|---|
| `tir_opt.yiri` | 순서, `--fp-contract off`의 표시 |
| `tir_opt_inline.yiri` | 인라인, 쓰이지 않는 함수 버리기 |
| `tir_opt_mem.yiri` | mem2reg, 메모리를 다시 읽지 않기 |
| `tir_opt_fold.yiri` | 상수 계산과 단순화 |
| `tir_opt_cfg.yiri` | 블록 정리, 같은 계산 합치기, 쓰이지 않는 명령 지우기 |
| `tir_opt_flat.yiri` | 이웃한 원소를 읽는 루프(5단계) |
| `tir_opt_ray.yiri` | 광선 플래그(6단계) |
| `tir_opt_core.yiri` | 패스들이 함께 쓰는 자료와 도우미 |

### SPIR-V 쓰기

`tir_spv.yiri`가 명령과 모듈을, `tir_spv_ty.yiri`가 타입과 메모리 배치를 맡습니다. 엔트리마다 SPIR-V 1.6 모듈을 하나 쓰고, 그 엔트리가 닿는 전역만
넣습니다. capability는 실제로 쓴 명령과 타입에서 모읍니다.

`buffer<T>`는 std430, `constant<T>`는 std140 배치입니다. 그래서 같은 구조체라도 버퍼, 상수 버퍼, 지역 변수에 있는 것이 SPIR-V에서는 서로 다른 타입이
됩니다. 구조체를 통째로 읽거나 쓰면 두 타입 사이의 복사(`OpCopyLogical`)가 함께 나옵니다.

`int`의 `%`는 `x - x / y * y`로 씁니다. Vulkan에서는 SPIR-V의 나머지 명령에 음수를 주면 값이 정해지지 않기 때문입니다. SPIR-V에서는 루프의 `step`이
놓이는 구간의 블록이 모두 루프의 처음으로 이어져야 합니다. 그렇지 않은 블록은 `tir_spv_cont.yiri`가 고칩니다.

`spv.yiri`는 TIR을 모르는 SPIR-V 작성기입니다. 명령을 SPIR-V가 정한 순서로 모아 바이너리로 쓰거나 어셈블리로 출력합니다. 명령의 번호와 이름은
`spv_ops.yiri`에 있습니다. 이 파일은 `scripts/gen-spv-ops.py`가 Khronos의 문법 파일에서 만든 것이므로 손으로 고치지 않습니다.

### HLSL과 DXIL

`tir_hlsl.yiri`가 TIR을 HLSL로 바꿉니다. 블록에서 `if`, 루프, `switch`를 되살리고, 한 번만 쓰이는 값은 식 안에 바로 씁니다. HLSL의 예약어, 타입, 내장
함수와 겹치는 이름은 바꿉니다. 위의 `twice`는 이렇게 나옵니다.

```hlsl
// ...
    if (_1 < _2)
    {
        dst[_1] = (src[_1] * 2.0f);
    }
```

HLSL의 구조체 배치는 std430과 다릅니다. `tir_hlsl_lay.yiri`는 필요한 곳에 채움 필드 `yiri_pad<n>`을 넣어 오프셋과 `stride`를 매니페스트에 맞춥니다.
맞출 수 없는 리소스는 `hlsl_new.yiri`가 `--target hlsl`과 `--target dxil`에서 거부합니다. 어떤 리소스가 그런지는 [호스트
계약](host-contract.md#원소의-배치와-stride)에 있습니다. 스레드 그룹이 너무 크거나 끝나지 않는 커널처럼 D3D12가 받지 않는 다른 커널도 여기서
거부합니다.

`hlsl_new.yiri`가 파일을 씁니다. `--target hlsl`이면 엔트리를 모두 한 파일에 씁니다. `--target dxil`이면 엔트리마다 HLSL을 임시로 쓰고
`dxc -T cs_6_5 -E <entry> -HV 2021`로 컴파일한 뒤 지웁니다. 커널이 `half`를 쓰면 `-enable-16bit-types`를 더합니다. `dxc`는 여러 엔트리에 대해 동시에
실행하고, 메시지는 모아 두었다가 엔트리 순서대로 출력합니다.

HLSL의 엔트리 이름은 커널의 이름입니다. `linear`처럼 `dxc`가 엔트리로 받지 않는 이름이면 `--target dxil`은 임시 HLSL과 `-E`에서만 다른 이름을 쓰고,
`--target hlsl`은 오류로 거부합니다.

### 매니페스트

`tir_wave_man.yiri`가 [매니페스트](host-contract.md#매니페스트의-필드)를 만듭니다. 최적화하기 전의 TIR을 보므로, 커널이 이름을 쓴 리소스는 최적화가 그
접근을 모두 지웠더라도 `bindings[]`에 남습니다.

매니페스트 파일은 셰이더 다음에 씁니다. 쓸 수 없는 파일이 있으면 그 실행이 쓴 셰이더와 매니페스트를 지웁니다. 컴파일이 실패하면 같은 접두사의
매니페스트를, 지난번에 컴파일한 것까지 지웁니다. 그래서 매니페스트가 있으면 거기 적힌 셰이더도 모두 있고, 이전 컴파일이 남긴 셰이더를 맞지 않는
매니페스트와 함께 쓰는 일이 없습니다.

### 그 밖의 파일

| 파일 | 내용 |
|---|---|
| `types.yiri` | 타입의 이름을 읽는 함수와 배치의 크기 |
| `lower.yiri`, `low_diag.yiri` | 컴파일과 `--check`가 함께 거치는 단계, 그 단계의 진단 |
| `kernel.yiri` | 커널에서 나오는 엔트리와 스테이지의 이름, HLSL 예약어의 목록 |
| `util.yiri` | 문자열과 파일을 다루는 도우미 |
| `tir_selftest.yiri`, `tir_spv_selftest.yiri`, `tir_hlsl_selftest.yiri` | `yiric`에 들어 있는 자체 테스트 |

## wavefront 커널을 나누는 방법

megakernel 하나를 여러 스테이지로 바꾸는 일은 TIR에서 합니다. `tir_wave_cut.yiri`가 자를 위치와 스테이지 사이에 넘길 값을 정하고,
`tir_wave_plan.yiri`가 값마다 어느 버퍼에 저장하고 스테이지의 어디에서 읽고 쓸지 정하며, `tir_wave.yiri`가 스테이지를 만듭니다. 최적화하기 전이라 지역
변수가 모두 `var`로 남아 있으므로, 한 스테이지에서 다음 스테이지로 넘어가는 값은 반드시 `var`를 거칩니다.

어떤 스테이지가 어떤 순서로 실행되는지는 언어 명세의 [컴파일러가 만드는 스테이지](language.md#컴파일러가-만드는-스테이지)에 있습니다. 여기서는 그것이
커널에서 어떻게 나오는지 설명합니다. 예로 드는 커널은 `examples/wavefront-sort.yiri`이고, 나눈 결과는 다음 명령으로 볼 수 있습니다.

```bash
yiric examples/wavefront-sort.yiri --emit-tir-wave --opt 1
```

### 자르는 자리

커널 본문의 맨 바깥에서 `trace`가 들어 있는 마지막 루프가 바운스 루프입니다. 컴파일러는 이 루프의 반복 횟수를 세어 매니페스트의 `bounces`에
기록합니다. 스테이지는 루프의 조건을 검사하지 않고, 호스트가 `bounces`만큼 반복합니다. 그래서 횟수를 컴파일할 때 알 수 있어야 합니다. 어떤 루프를 셀
수 있는지는 언어 명세의 [바운스 수](language.md#바운스-수)에 있습니다.

| 커널의 부분 | 스테이지 |
|---|---|
| 바운스 루프 앞 | `init`, 또는 첫 바운스의 `generate`([광선 상태](#광선-상태)에서 설명합니다) |
| 바운스 루프 본문의 처음부터 정렬 키까지, 그리고 미스 쪽 | `generate` |
| 정렬 키 다음부터 본문의 끝까지 | `shade` |
| 바운스 루프 뒤 | `resolve` |

`sort: "none"`이면 본문을 자르지 않고 `bounce` 하나로 둡니다. 이 스테이지가 `generate`를 대신합니다.

스테이지는 원래 커널에서 그 부분의 블록을 복제한 함수입니다. 앞에는 광선 번호를 구하고 광선 상태를 읽는 코드가 붙습니다. 그 부분을 벗어나는 분기는
상태를 쓰고 끝나는 코드로 바뀝니다.

| 커널에서 | 스테이지에서 |
|---|---|
| 본문의 끝, `continue` | 루프의 `step`을 실행하고, 바뀐 상태를 쓰고 끝납니다. `step`은 뒤에서 읽을 값을 바꾸거나 버퍼나 이미지에 쓸 때만 넣습니다 |
| 바운스 루프의 `break` | 상태를 쓰고, 경로가 끝났다고 표시합니다. 이 광선은 `resolve`만 실행합니다 |
| `return` | 광선이 끝났다고 표시합니다. 이 광선은 `resolve`도 실행하지 않습니다 |
| 정렬 키 다음 | 상태를 쓰고, 히트를 큐에 넣습니다 |

표시는 상태의 `yiri_alive` 필드에 남습니다. 1은 살아 있는 광선, 0은 `break`로 경로가 끝난 광선, 2는 `return`으로 끝난 광선, 3은 새 광선입니다.
`generate`와 `bounce`는 이 필드를 먼저 읽고, 끝난 광선이면 나머지 상태를 읽지 않고 끝납니다.

ray query는 셰이더 한 번의 실행 안에만 있으므로 스테이지 사이에 넘길 수 없습니다. 한 스테이지에서 추적한 ray query를 다른 스테이지에서 읽는 커널은
`tir_wave_rq.yiri`가 찾아 오류로 알립니다. 추적하지 않은 채 읽는 경로가 일부뿐이면 경고합니다.

### 광선 상태

자르는 위치마다 그 뒤에서 다시 읽힐 수 있는 변수를 찾아 광선 상태의 필드로 만듭니다. 구조체 변수는 필드마다 따로 보고, 벡터는 성분으로 나눕니다.

광선 상태는 여러 버퍼에 나눠 두어, 스테이지가 필요한 메모리만 건드리게 합니다. 스테이지들이 같은 곳에서 읽고 쓰는 필드는 한 버퍼에 모읍니다.
`yiri_alive`는 버퍼를 따로 씁니다. 끝난 광선에서는 스테이지가 이 필드만 읽기 때문입니다. 예로 든 커널의 상태는 다음과 같고, 버퍼 3개에 52바이트입니다.

```text
struct YiriRayState_path_trace { state_throughput_x: f32, state_throughput_y: f32, state_throughput_z: f32, pos_x: f32, pos_y: f32, pos_z: f32, dir_x: f32, dir_y: f32, dir_z: f32 }
struct YiriRayState1_path_trace { state_accum_x: f32, state_accum_y: f32, state_accum_z: f32 }
struct YiriRayAlive_path_trace { yiri_alive: u32 }
```

- `state_accum`은 버퍼를 따로 씁니다. 미스한 광선만 여기에 값을 더하고, `resolve`가 읽습니다. 다른 필드는 바운스마다 함께 읽고 씁니다.
- 변수 `idx`는 없습니다. 루프 앞에서 한 번만 정하고, `@dispatch_id`에서 명령 8개 이하로 다시 구할 수 있는 값은 스테이지마다 다시 계산합니다. 프레임
  동안 바뀔 수 없는 값, 곧 `constant`나 `push` 리소스의 필드, 버퍼의 길이, 텍스처의 크기도 마찬가지입니다. 실수 연산이 들어 있는 값은 다시 계산하지
  않고 상태에 담습니다. 따로 컴파일한 셰이더에서는 드라이버가 곱셈과 덧셈을 다르게 합칠 수 있어, megakernel과 마지막 비트가 달라질 수 있기 때문입니다.
- 루프 변수 `bounce`도 없습니다. 본문과 루프 뒤에서 읽지 않기 때문입니다.

스테이지는 필드마다 처음 필요한 곳에서 읽고, 값을 바꾼 경로에서만 씁니다. 예로 든 커널에서 무언가에 맞은 광선은 `state_accum`을 읽지 않습니다.

**첫 바운스.** 바운스 루프 앞의 코드가 읽고 계산하기만 하면 `init`은 그 코드를 실행하지 않고 `yiri_alive`에 3만 씁니다. `generate`(또는 `bounce`)가
3을 보면 그 코드를 직접 실행하고, 상태를 쓰고, 이어서 루프의 본문을 실행합니다. 그러면 상태 전체를 메모리에 한 번 썼다가 다시 읽는 일이 줄어듭니다. 그
코드가 버퍼나 이미지에 쓰거나, 광선을 쏘거나, 웨이브 함수를 쓰거나, `generate`나 `bounce`가 쓰는 버퍼나 이미지를 읽으면 `init`이 그대로 실행합니다.

다음은 소스 위치를 뺀 `resolve`이며, 상태에서 읽는 것은 `state_accum` 하나입니다.

```text
fn path_trace_resolve() -> void kernel(64, 1, 1) {
^0:
    %0 = load u32x3 @dispatch_id
    %1 = extract u32 %0, 0
    %2 = buf_len u32 @yiri_path_trace_state
    %3 = ge bool %1, %2
    selection_merge ^2
    br_cond %3, ^1, ^2
^1:
    ret
^2:
    %4 = res_elem ptr<storage_buffer, YiriRayState1_path_trace> @yiri_path_trace_state1, %1
    %5 = access ptr<storage_buffer, f32> %4, i32 1
    %6 = load f32 %5
    %7 = access ptr<storage_buffer, f32> %4, i32 0
    %8 = load f32 %7
    %9 = access ptr<storage_buffer, f32> %4, i32 2
    %10 = load f32 %9
    %11 = construct f32x4 %8, %6, %10, f32 1.0
    %12 = res_elem ptr<storage_buffer, f32x4> @radiance, %1
    store %12, %11
    ret
}
```

앞의 비교는 광선 수를 넘는 스레드를 거르는 것입니다. 광선 수는 버퍼 `yiri_path_trace_state`의 크기에서 구합니다.

### 큐와 정렬

`generate`는 히트마다 작업 항목 하나를 큐에 넣습니다. 항목에는 광선 번호, 정렬 키, 그리고 히트의 값 가운데 `shade`가 읽는 것만 들어갑니다. 예로 든
커널에서 정렬 키 다음에 읽는 것은 `h.t`뿐입니다.

```text
struct YiriWorkItem_path_trace { ray_index: u32, sort_key: u32, hit_t: f32 }
```

정렬은 계수 정렬입니다. 버킷마다 항목을 세고, 버킷이 시작하는 위치를 구하고, 항목을 버킷 순서로 옮깁니다. 버킷은 `sort_key % sort_buckets`입니다. 버킷
안의 순서는 정해져 있지 않지만, 항목마다 광선 번호가 있으므로 결과는 같습니다.

대부분의 커널에서는 `generate`가 항목을 큐에 넣으면서 세고, `prepare_dispatch`가 버킷이 시작하는 위치를 구한 뒤 다음 바운스를 위해 카운터를 0으로
되돌립니다. 그러면 따로 디스패치할 것은 `sort_scatter`만 남습니다. `sort_count`와 `sort_offsets`는 빈 셰이더이고, `queue_reset`은 첫 바운스에만 할
일이 있습니다. 매니페스트에는 이것이 `rounds`로 나오므로, 한 바운스의 디스패치는 7번이 아니라 4번입니다.

광선 상태가 크면 정렬한 순서에도 비용이 따릅니다. `shade`가 키마다 모든 광선의 상태를 한 번씩 훑으면서, 그때마다 메모리에서 다시 가져오기 때문입니다.
그래서 상태가 240바이트 이상이면 큐를 이웃한 항목의 구간으로 최대 64개까지 나누고, 구간마다 따로 정렬합니다. 그러면 한 구간에 속한 광선의 상태가
캐시에 남아 있습니다. 이 정렬의 카운터는 버퍼 `yiri_<kernel>_runs`에 있고, 스테이지 7개가 모두 바운스마다 할 일이 있습니다.

큐에서 쓸 위치는 원자 덧셈으로 받습니다. 같은 웨이브(Vulkan의 서브그룹)의 레인들은 각각 더하지 않고, 레인의 수를 한 번에 더한 뒤 위치를 나눠 갖습니다.
정렬에서는 키가 같은 레인들이 이렇게 합니다. 메모리를 건드리지 않는 루프로 묶음을 찾은 다음, 원자 명령 하나로 모든 묶음의 크기를 더합니다.
`--wave-queue parity`에서는 레인마다 각각 더하고 웨이브 연산을 쓰지 않습니다.

두 스케줄은 광선마다 같은 연산을 같은 순서로 하므로 결과가 같습니다. 예외는 언어 명세의 [두 스케줄의 차이](language.md#두-스케줄의-차이)에 있습니다.

## 부트스트랩

`yiric`은 yiri로 쓰여 있으므로, 그것을 처음 컴파일해 줄 컴파일러가 따로 있어야 합니다. 이 일만 하는 작은 컴파일러가 C++로 쓰여 `cpp/src/`에 있고, 시드
컴파일러라고 부릅니다. 그래서 빌드에는 CMake와 C++20 컴파일러만 있으면 됩니다.

```text
cpp/src/                     --(C++ compiler)--> yiric_seed
selfhost/compiler/main.yiri  --(yiric_seed)----> stage1.cpp  --(C++ compiler)--> yiric_stage1
selfhost/compiler/main.yiri  --(yiric_stage1)--> stage2.cpp  --(C++ compiler)--> yiric
```

1. C++로 쓴 시드 `yiric_seed`를 빌드합니다.
2. 시드가 컴파일러의 소스를 C++ 파일 `stage1.cpp`로 바꿉니다. 이것을 빌드한 것이 `yiric_stage1`입니다.
3. `yiric_stage1`이 같은 소스를 `stage2.cpp`로 바꿉니다. 두 파일이 한 바이트라도 다르면 빌드가 실패합니다.
4. `stage2.cpp`를 빌드한 것이 `yiric`입니다.

3단계의 비교는 yiri로 쓴 컴파일러가 자기 소스를 시드와 똑같이 옮기는지 확인합니다. 중간 파일은 빌드 폴더의 `bootstrap/`에 남습니다. 순서는
`cmake/YiriBootstrap.cmake`에 있습니다.

이 구조 때문에 컴파일러의 소스에는 제약이 있습니다.

- 시드가 아는 문법만 씁니다. 시드는 호스트 프로파일의 `--target cpp`만 지원하고, `switch`, `do … while`, 배열 `T[N]`, `++`, `%=`을 모릅니다. 이런 문법을 컴파일하는 코드는 컴파일러에 넣을 수 있지만, 그 코드 자체를
  이런 문법으로 쓸 수는 없습니다.
- C++를 출력하는 코드가 두 곳에 있습니다. 시드의 것은 `cpp/src/host_emit.cpp`, 컴파일러의 것은 `hostcpp.yiri`입니다. 하나를 고치면 다른 하나도 같은
  결과를 내도록 고칩니다.

나온 C++는 `cpp/include/yiri_host_rt.hpp`와 `cpp/src/host_rt.cpp`를 씁니다. 문자열, `vec`, `map`, 파일 읽기와 쓰기, 다른 프로그램의 실행이 여기에
있습니다.

### `yiri_jit`

호스트 프로파일 프로그램을 C++로 바꾸지 않고 바로 실행하는 인터프리터입니다. 실험적인 도구이고, CMake에 `-DYIRI_BUILD_JIT=ON`을 주어야 빌드됩니다.
컴파일러의 소스를 고친 뒤 다시 빌드하지 않고 실행해 볼 수 있습니다. 첫 인자가 실행할 프로그램이고, 나머지는 그 프로그램의 인자입니다.

```bash
./build/yiri_jit selfhost/compiler/main.yiri examples/visibility.yiri -o out/vis
```

코드는 `cpp/vm/`에 있습니다. 소스를 읽는 데에는 시드의 파서를 쓰므로 시드가 모르는 문법은 여기서도 쓸 수 없습니다.

## 런타임과 프로그램

`yiri::manifest`(`cpp/manifest/`)는 매니페스트를 읽고, 모순이 없는지 검사하고, 입력의 크기에서 버퍼의 크기와 디스패치 목록을 계산합니다. GPU API를
쓰지 않으므로 어느 엔진에도 넣을 수 있습니다. 쓰는 방법은 [호스트 계약](host-contract.md#yiriplan_kernel)에 있습니다.

참조 런타임은 그 계획을 실제로 실행합니다. 테스트, 벤치마크, 뷰어가 이 런타임을 씁니다. 자기 렌더러가 있는 엔진은 쓰지 않아도 됩니다.

| 하는 일 | `cpp/runtime/vk/` | `cpp/runtime/dx12/` |
|---|---|---|
| 장치, 버퍼, 텍스처, 샘플러 | `gpu.cpp` | `device.cpp` |
| 파이프라인, 바인딩, 디스패치 기록 | `compute.cpp` | `pipeline.cpp` |
| 매니페스트에서 스테이지와 생성 버퍼 만들기 | `staged.cpp` | `staged.cpp` |
| 제출하고 기다리기, 데이터 올리고 읽기 | `gpu.cpp` | `submit.cpp` |
| 셰이더가 요구하는 기능을 장치와 비교하기 | `features.hpp` | `features.hpp` |
| 제출하기 전의 검사 | `guard.cpp` | `submit.cpp` |
| 멈춘 스테이지 찾기, 드라이버의 오류 정보 | `trace.cpp` | |
| 디버그 레이어 | | `debug.cpp` |

마지막 세 줄은 [GPU가 멈추거나 장치를 잃을 때](gpu-tracking.md)에서 설명합니다. D3D12 런타임은 Windows에서만 빌드됩니다.

장치에 없는 기능을 쓰는 셰이더는 드라이버에 넘기지 않습니다. 스테이지를 만들 때 실패하고, 그 기능의 이름을 알려 줍니다.

| 프로그램 | 하는 일 |
|---|---|
| `yiri` | `yiric`을 설치하고 실행합니다. 매니페스트를 검사하고 보여 줍니다. 이 컴퓨터에서 컴파일과 실행이 되는지 알려 줍니다 |
| `yiri_bench` | yiri가 만든 셰이더를 손으로 쓴 HLSL과 비교하고, 같은 커널을 두 스케줄로 실행해 시간과 결과를 비교합니다 |
| `yiri_shader_lab` | 컴파일된 셰이더를 매니페스트 없이 측정합니다. 드라이버가 셰이더를 어떻게 컴파일했는지, 번갈아 실행한 두 버전의 시간과 출력이 어떤지 보여 줍니다. CMake에 `-DYIRI_BUILD_SHADER_LAB=ON`을 주지 않으면 Windows에서만 빌드됩니다 |
| `yiri_dx12_smoke` | 커널 하나를 D3D12에서 실행해 봅니다. Windows에서만 빌드됩니다 |
| `yiri_dx12_wave_smoke` | 같은 커널의 두 스케줄을 D3D12에서 실행해 시간과 결과를 비교합니다. Windows에서만 빌드됩니다 |
| `yiri_view`, `yiri_dx12_view` | 장면을 창에 그립니다. Windows에서만 빌드됩니다 |

`yiric`과 `yiri`는 C++ 런타임이 프로그램 안에 들어가도록 빌드합니다(`cmake/YiriStaticRuntime.cmake`). 그래서 Visual C++ 재배포 패키지가 없는
컴퓨터에서도 실행됩니다.

## 테스트

CTest로 실행합니다.

```bash
ctest --test-dir build -C Release -LE runtime -j 4            # GPU가 필요 없는 테스트 전부
ctest --test-dir build -C Release -L conformance -j 4         # 라벨 하나
ctest --test-dir build -C Release -R reg.kernel.loop-bound    # 이름으로 고르기
```

테스트에는 라벨이 붙어 있습니다. 하나에 여럿이 붙기도 합니다.

| 라벨 | 보는 것 |
|---|---|
| `conformance` | 예제와 벤치마크 커널의 출력이 골든과 같은지, 틀린 소스에서 정해 둔 진단이 나오는지. `tests/conformance/` |
| `regression` | 기능 하나씩을 다루는 작은 커널, 진단, 명령줄 옵션, 스케줄. `tests/regression/` |
| `corpus`, `diagnostics`, `schedule` | 위의 둘을 내용으로 나눈 것. 순서대로 골든과 비교하는 커널, 진단, wavefront 커널의 매니페스트와 스테이지 |
| `stage1` | 위의 테스트를 `yiric_stage1`로 한 번 더 실행한 것 |
| `spirv` | 저장소의 커널을 모두 컴파일해 `spirv-val`로 검사합니다 |
| `dxil` | 저장소의 커널을 모두 `dxc`로 컴파일하고, DXIL의 `stride`를 매니페스트와 비교합니다 |
| `runtime` | 참조 런타임으로 GPU에서 실행하고 결과를 확인합니다 |
| `cli` | 명령줄 프로그램 `yiric`과 `yiri` |
| `jit` | `yiri_jit`의 출력과 진단이 `yiric`과 같은지 |

골든은 저장해 둔 출력입니다. 커널마다 SPIR-V 어셈블리(`.spvasm`), 매니페스트(`.yiri.json`), AST(`.xml`)가 있습니다. 테스트는 지금의 출력이 골든과 한
글자도 다르지 않은지 보고, XML을 `--from-xml`로 다시 컴파일한 결과도 같은지 봅니다. 골든은 출력이 달라졌다는 것만 알려 줍니다. 새 출력이 옳은지는
`spirv-val`과 `dxc`로, 그리고 GPU에서 실행해서 확인합니다.

골든과 비교하지 않고 규칙을 직접 확인하는 테스트도 있습니다.

- `wave_state_selfcheck`는 나눈 스테이지를 읽고, 앞에서 쓰지 않은 상태 필드를 읽는 스테이지가 있는지 찾습니다. 컴파일러의 분석을 쓰지 않고, 따로 만든
  Python 프로그램 `scripts/tir-wave-selfcheck.py`로 검사합니다.
- `bootstrap_fixed_point`는 `stage1.cpp`와 `stage2.cpp`를 비교합니다.
- `dxc_side_by_side`는 `dxc` 자리에 작은 테스트 프로그램을 넣고, 메시지의 순서와 오류가 난 뒤에 남는 파일을 확인합니다.
- `reg.cli.check_compiler_itself`는 컴파일러의 소스를 `yiric --check`로 검사합니다. 시드는 타입을 검사하지 않기 때문입니다.
- `program_imports`는 `yiric`과 `yiri`가 따로 설치해야 하는 C++ 런타임에 의존하지 않는지 확인합니다.

`tests/gate-count.txt`에는 등록되어야 할 테스트의 수가 있습니다. 그보다 적게 등록되면 CMake의 구성 단계가 실패합니다. 통과율만 보면 사라진 테스트를 알
수 없기 때문입니다. `spirv-val`, `dxc`, Python, Node.js, Vulkan SDK가 없으면 그것이 필요한 테스트는 등록되지 않고, 구성할 때 그 이름이 표시됩니다.

CI(`.github/workflows/ci.yml`)는 Ubuntu의 GCC와 Clang, Windows의 MSVC로 빌드하고 테스트하며, Linux에서 AddressSanitizer와 UndefinedBehaviorSanitizer를
켠 빌드도 테스트합니다. GCC, Clang, MSVC 작업은 Vulkan SDK를 설치하므로, Vulkan 런타임을 빌드하고 `spirv`와 `dxil` 테스트도 실행합니다. macOS의
Clang으로 빌드하는 작업(같은 폴더의 `macos.yml`)은 직접 시작할 때만 실행됩니다. 이 컴퓨터들에는 GPU가 없어서 `runtime` 테스트는 GPU가 있는 컴퓨터에서 따로 실행해야 합니다. GPU 테스트와
벤치마크는 AMD Radeon RX 9070 XT에서만 실행해 보았습니다.

## 고칠 곳 찾기

| 바꾸려는 것 | 파일 |
|---|---|
| 문법 | `lexer.yiri`, `parser.yiri`, `xml.yiri`, `tools/vscode-yiri/syntaxes/` |
| 이름과 타입의 규칙, 진단 | `sema.yiri`, `types.yiri`, `const_rec.yiri`(재귀) |
| 내장 함수 | `sema.yiri`(타입), `tir_build_expr.yiri`, `tir_verify.yiri`, `tir_opt_fold.yiri`(상수 계산), `tir_spv.yiri`, `tir_hlsl.yiri` |
| 최적화, 광선 플래그 | `tir_opt.yiri`와 `tir_opt_*.yiri` |
| SPIR-V 출력 | `tir_spv.yiri`, `tir_spv_ty.yiri`, `tir_spv_cont.yiri`, `spv.yiri` |
| HLSL과 DXIL 출력 | `tir_hlsl.yiri`, `tir_hlsl_lay.yiri`, `hlsl_new.yiri` |
| 스테이지로 나누는 규칙, 저장할 값 | `tir_wave_cut.yiri`, `tir_wave_rq.yiri`(ray query) |
| 광선 상태를 나눠 담을 버퍼, 상태를 읽고 쓰는 위치 | `tir_wave_plan.yiri` |
| 스테이지의 코드, 큐와 정렬 | `tir_wave.yiri` |
| 매니페스트의 필드 | `tir_wave_man.yiri`, `schema/`, `cpp/include/yiri/manifest.hpp`, `cpp/manifest/` |
| 버퍼의 크기와 디스패치 계획 | `cpp/manifest/manifest.cpp` |
| `yiric`의 옵션 | `main.yiri` |
| `yiri`의 명령 | `cpp/cli/main.cpp` |
| 호스트 프로파일 | `cpp/src/`, `hostcpp.yiri`, `cpp/include/yiri_host_rt.hpp`, `cpp/vm/` |
