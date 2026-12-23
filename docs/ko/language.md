# yiri 언어 명세

yiri는 실시간 레이 트레이싱 커널을 쓰는 언어입니다. 커널은 스레드 하나가 할 일을 적은 컴퓨트 셰이더이고, 광선은 그 안에서 ray query로 쏩니다. 커널을 하나로 실행할지 여러 스테이지로 나눠
실행할지는 본문을 고치지 않고 어노테이션으로 정합니다.

이 문서에는 언어 v1의 규칙이 모두 있습니다. HLSL이나 GLSL로 컴퓨트 셰이더를 써 본 사람을 위해 썼습니다. yiri가 처음이라면 [시작하기](getting-started.md)를 먼저 따라 하는 편이 쉽습니다. 명령줄은
[cli.md](cli.md), 컴파일 결과를 엔진에서 쓰는 방법은 [host-contract.md](host-contract.md), 예제 커널은 [examples](../../examples/README.ko.md)에 있습니다.

- [읽는 법](#읽는-법)
- [첫 커널](#첫-커널)
- [어휘](#어휘): 주석, 이름, 키워드, 리터럴
- [타입](#타입): 스칼라, 벡터, 행렬, 배열, 타입 변환, 메모리 배치
- [선언](#선언): 리소스, 구조체, 상수, 함수, 커널
- [문장](#문장): `let`, 대입, `if`, 루프, `switch`, `return`
- [식과 연산자](#식과-연산자): 우선순위, 산술의 타입, 정수 규칙, 비교와 논리
- [내장 함수](#내장-함수)
- [광선과 ray query](#광선과-ray-query)
- [텍스처](#텍스처)
- [원자 연산](#원자-연산)
- [divergence와 웨이브 함수](#divergence와-웨이브-함수)
- [스케줄](#스케줄): `@wavefront`, 정렬 키, 컴파일러가 만드는 스테이지
- [모듈과 임포트](#모듈과-임포트)
- [호스트 프로파일](#호스트-프로파일)
- [한도](#한도)
- [정의되지 않는 것](#정의되지-않는-것)
- [경고](#경고)
- [언어에 없는 것](#언어에-없는-것)
- [문법 요약](#문법-요약)

## 읽는 법

규칙을 어기면 다음 세 가지 중 하나가 일어납니다.

| 말 | 뜻 |
|---|---|
| 오류 | 컴파일이 멈추고 셰이더가 나오지 않습니다 |
| 경고 | stderr에 알리고 컴파일을 계속합니다 |
| 정의되지 않음 | 컴파일러가 막지 않습니다. 결과는 GPU와 드라이버에 따라 달라집니다 |

소스에 잘못이 있으면 `파일:줄:칸: error: …`나 `파일:줄:칸: warning: …` 형식으로 위치와 함께 알려 줍니다. 임포트한 파일에 잘못이 있으면 그 파일의 위치를 알려 줍니다.

오류는 두 단계에서 나옵니다. 첫 단계는 문법과 타입을 검사하고, 둘째 단계는 코드를 만듭니다. 이 문서에서 **코드 생성 오류**라고 적은 것이 둘째 단계의 오류입니다. 첫 단계에서 오류가 나면 둘째
단계는 실행하지 않으므로, 코드 생성 오류는 첫 단계의 오류를 모두 고친 뒤에 보입니다.

`yiric --check`는 두 단계를 모두 실행하고 파일은 쓰지 않습니다. 종료 코드가 0이면 그 커널은 같은 옵션으로 SPIR-V까지 컴파일됩니다. 커널이 없는 라이브러리 파일은 첫 단계만 검사합니다. 라이브러리
안의 코드 생성 오류는 그 라이브러리를 임포트하는 커널을 검사하거나 컴파일할 때 나옵니다.

코드 블록에 `// ...` 줄이 있으면 앞뒤를 생략한 일부입니다. 이 줄이 없으면 완전한 파일입니다.

## 첫 커널

점마다 위로 광선을 쏘아, 무엇에 막히면 0을 쓰고 막히지 않으면 1을 쓰는 커널입니다.

```yiri
resource scene: accel;
resource origins: buffer<float4>;
resource visibility: buffer<uint>;

const TMIN = 0.001;
const TMAX = 1000.0;

@kernel
@numthreads(64, 1, 1)
fn trace_visibility(@dispatch_id id: uint3) {
    let origin = origins[id.x].xyz;
    let r = ray_make(origin, TMIN, float3(0.0, 1.0, 0.0), TMAX);

    let q = ray_query();
    q.trace(scene, flags: 0u, mask: 0xFFu, r);
    while q.proceed() {
        if q.candidate_is_nonopaque_triangle() {
            q.commit_candidate();
        }
    }

    visibility[id.x] = q.committed() ? 0u : 1u;
}
```

- `resource`는 엔진이 넘겨주는 것입니다. 선언한 순서가 바인딩 번호가 되므로 `scene`이 0번, `origins`가 1번, `visibility`가 2번입니다.
- `@kernel`이 붙은 함수가 셰이더의 시작점이고, `@numthreads`가 스레드 그룹의 크기입니다. `@dispatch_id`는 이 스레드의 번호로, HLSL의 `SV_DispatchThreadID`와 같습니다.
- `ray_make`로 광선을 만들어 `trace`에 넘기고, `proceed`가 거짓을 돌려줄 때까지 루프를 반복합니다. 불투명하지 않은 삼각형은 후보로 나오고, `commit_candidate`를 호출해야 히트가 됩니다. 루프가
  끝나면 `committed`로 광선이 맞은 것이 있는지 확인합니다.
- 변수는 `let`으로 만듭니다. 타입을 적지 않으면 초기화식의 타입이 됩니다.

이 파일을 `visibility.yiri`로 저장하고 컴파일합니다.

```bash
yiric visibility.yiri -o out/visibility
```

셰이더 `out/visibility.trace_visibility.spv`와, 바인딩과 디스패치 방법을 적은 매니페스트 `out/visibility.yiri.json`이 나옵니다.

HLSL을 쓰던 사람이 먼저 부딪히는 차이는 다음과 같습니다.

- 삼항 연산자는 항상 양쪽을 모두 계산합니다. 범위 검사에는 `if`를 쓰세요([삼항 연산자](#삼항-연산자)).
- 타입이 섞이면 결과가 왼쪽이나 첫 인자의 타입이 됩니다. `min(0, x)`는 정수입니다([산술의 타입](#산술의-타입), [인자의 타입을 섞을 때](#인자의-타입을-섞을-때)).
- `float`가 필요한 곳에 `1`은 쓸 수 있지만 `-1`은 쓸 수 없습니다([타입 변환](#타입-변환)).
- 행렬 곱이 없고, 행렬의 `*`는 성분별 곱입니다([행렬](#행렬)).
- 벡터끼리 비교할 수 없습니다([비교와 논리](#비교와-논리)).
- 배열의 첨자는 범위 안으로 고정되지만 버퍼의 첨자는 고정되지 않습니다([배열](#배열), [리소스](#리소스)).

## 어휘

### 주석

`//`는 줄 끝까지, `/* … */`는 닫힐 때까지 주석입니다. `/* */`는 중첩할 수 없습니다. `*/`로 닫지 않으면 파일의 나머지가 모두 주석이 되고 경고가 나옵니다.

주석과 문자열 밖에는 ASCII 문자만 씁니다. 다른 문자를 쓰면 `unexpected character` 오류입니다. 파일 맨 앞의 BOM도 오류입니다. 공백과 줄 바꿈은 토큰을 나눌 뿐 다른 뜻이 없습니다.

### 이름

이름은 영문자나 `_`로 시작하고 그 뒤에 영문자, 숫자, `_`가 이어집니다. 대문자와 소문자를 구별합니다.

- `t` 뒤에 숫자만 오는 이름(`t0`, `t12`)은 변수, 함수, 구조체, 텍스처 어디에도 쓸 수 없습니다(오류). 컴파일러가 임시 값에 붙이는 이름이기 때문입니다. 구조체의 필드 이름으로는 쓸 수 있습니다.
- `yiri_`로 시작하는 이름은 쓰지 마세요. 컴파일러가 만드는 버퍼의 이름이 `yiri_<커널>_state` 형식입니다. `@wavefront` 커널에서 컴파일러가 만드는 이름과 겹치면 오류입니다. 리소스는
  [생성 버퍼](#컴파일러가-만드는-스테이지)와, 다른 커널은 스테이지(`<커널>_init` …)와 이름이 같을 수 없습니다. 구조체에는 `YiriRayState_<커널>`, `YiriQueueHeader`, `YiriWorkItem_<커널>`이라는
  이름을 쓰지 마세요.
- 타입 이름과 내장 함수 이름(`buffer`, `ray`, `hit`, `min` …)은 키워드가 아니라서 변수 이름으로 쓸 수 있습니다.
- 내장 함수와 같은 이름의 **함수**를 선언하면 내장 함수 대신 그 함수가 호출됩니다. 임포트한 파일에 있는 선언과 호출도 마찬가지입니다. 인자의 수가 내장 함수에만 맞으면 내장 함수가 호출됩니다.
  생성자가 있는 타입(`float` `int` `uint` `bool`, 벡터, `ray_query`)의 이름은 항상 생성자입니다. 그 이름의 함수를 선언하면 호출되지 않고 경고가 나옵니다. 커널의 이름은 내장 함수를 가리지
  않습니다.
- 커널 이름이 HLSL의 예약어나 타입(`linear`, `sample`, `pass` …)이거나, 커널이 자기 이름과 같은 HLSL 내장 함수를 쓰면 `--target hlsl`은 오류를 표시합니다. 그 파일에서는 엔트리 이름을 바꿀 수 없기
  때문입니다. `--target dxil`은 그런 커널도 그대로 컴파일합니다. 그 밖의 선언은 HLSL 안에서만 이름이 바뀌고(예약어면 경고가 나옵니다), 매니페스트에는 원래 이름이 남습니다.

### 키워드

```text
break  case  const  continue  default  do  else  enum  false  fn  for
if  import  inout  let  module  resource  return  struct  switch  true  while
```

`module`과 `enum`은 [호스트 프로파일](#호스트-프로파일)에서 씁니다.

### 리터럴

| 형식 | 타입 | 예 |
|---|---|---|
| 10진 정수, 16진 정수 | `int` | `42` `0xFF` |
| 정수에 `u` | `uint` | `42u` `0xFFu` |
| 소수점, 지수, `f` 가운데 하나라도 있는 수 | `float` | `1.0` `1e-3` `1.0f` `2f` |
| `true` `false` | `bool` | |
| `"…"` | 문자열. 어노테이션의 인자와 호스트 프로파일에만 씁니다 | `"material"` |

- 접미사는 소문자 `u`와 `f`뿐입니다. `42U`, `1.0F`, `1.0h`는 오류입니다.
- 소수점 앞뒤에 숫자가 있어야 합니다. `1.`과 `.5`는 오류입니다. 2진 표기와 자릿수 구분 기호는 없고, `010`은 10입니다.
- 음수 리터럴은 없습니다. `-1`은 리터럴 `1`에 단항 `-`를 붙인 식입니다. 이 차이는 [타입 변환](#타입-변환)에서 드러납니다.
- 정수 리터럴은 32비트로 잘리고 범위를 넘으면 경고가 나옵니다. `4294967296`은 0이고, `3000000000`은 음수 `int`가 됩니다. 큰 값에는 `u`를 붙이세요. 64비트에도 들어가지 않는 10진수는 오류입니다.
- 16진수는 비트를 그대로 적은 것으로 보아 32비트까지는 경고하지 않습니다. `0xFFFFFFFF`는 `int`로 -1입니다. 32비트를 넘으면 경고가 나오고 하위 32비트만 남습니다.
- `float`의 범위를 넘는 실수(`1.0e39`)는 무한대가 되고 경고가 나옵니다. `half`가 필요한 곳에 적은 65520 이상의 정수도 마찬가지입니다. 64비트 실수의 범위까지 넘으면 오류입니다.
- 문자열 안에서는 `\n` `\t` `\"` `\\`를 씁니다. 다른 이스케이프를 쓰거나 줄이 끝날 때까지 문자열을 닫지 않으면 경고가 나옵니다.

## 타입

### 스칼라

| 타입 | 뜻 |
|---|---|
| `bool` | 참과 거짓. 버퍼 안에서는 4바이트이고 0이 거짓, 나머지가 참입니다 |
| `int` `uint` | 부호 있는 32비트 정수, 부호 없는 32비트 정수 |
| `float` | 32비트 실수 |
| `half` | 16비트 실수 |

`half`는 쓸 수 있는 곳이 적습니다. 벡터가 없고, `half(x)`라는 생성자도 없습니다. 실수 리터럴은 `float`라서 `let h: half = 0.5;`는 오류입니다. `half` 값은 다음 방법으로 얻습니다.

- `buffer<half>`나 `half` 필드가 있는 구조체에서 읽습니다.
- 정수 리터럴로 초기화합니다: `let h: half = 1;`
- `half` 매개변수를 받는 함수나 `half` 필드가 있는 구조체의 생성자에 수를 넘깁니다.
- `const h: half = 0.5;`처럼 타입을 적은 상수로 둡니다. 값이 바뀐다는 경고가 나옵니다.

`half`가 들어 있는 버퍼는 매니페스트에 `stride`가 적히지 않고, [wavefront](#스케줄)의 광선 상태에는 `half`를 넣을 수 없습니다.

### 벡터

`float2` `float3` `float4`, `int2` `int3` `int4`, `uint2` `uint3` `uint4`가 있습니다. `bool`과 `half`의 벡터는 없습니다.

성분은 `x y z w`나 `r g b a`로 고르며 두 묶음을 섞을 수 없습니다. 한 글자면 스칼라, 두 글자에서 네 글자면 벡터가 됩니다(스위즐). 읽을 때는 순서를 바꾸고 같은 글자를 반복해도 됩니다.

```yiri
// ...
let v = float4(1.0, 2.0, 3.0, 4.0);
let a = v.xyz;            // 1, 2, 3
let b = v.wwx;            // 4, 4, 1
v.x = 5.0;
v.yz = float2(6.0, 7.0);
v.a *= 2.0;
```

없는 성분이나 섞인 글자(`v.xg`)는 `invalid swizzle` 오류입니다. 쓰는 쪽에서 같은 글자를 반복하면(`v.xx = …`) 뒤의 값이 남습니다.

성분을 번호로 고를 때는 `v[i]`로 씁니다. 규칙은 [배열](#배열)의 첨자와 같습니다.

### 행렬

`float3x3`와 `float4x4`가 있지만 할 수 있는 일이 적습니다. 변수, 구조체의 필드, 매개변수, 반환값으로 쓰고, 버퍼에서 읽고 쓰고, 같은 타입끼리 성분별로 `+ - * /`를 할 수 있습니다. **`*`는 행렬 곱이
아니라 성분별 곱입니다.**

생성자, 원소 읽기(`m[0]`), 행렬과 벡터의 곱, 스칼라 곱, 나머지 `%`, 부호를 바꾸는 `-m`, 비교는 없습니다. 변환이 필요하면 행을 `float4`로 저장하고 `dot`으로 곱하세요.

```yiri
struct Transform {
    row0: float4,
    row1: float4,
    row2: float4,
}

struct Point {
    pos: float3,
    id: uint,
}

resource world: constant<Transform>;
resource points: buffer<Point>;

fn transform_point(p: float3) -> float3 {
    let h = float4(p, 1.0);
    return float3(dot(world.row0, h), dot(world.row1, h), dot(world.row2, h));
}

@kernel
@numthreads(64, 1, 1)
fn move_points(@dispatch_id id: uint3) {
    if id.x >= points.len() { return; }
    points[id.x].pos = transform_point(points[id.x].pos);
}
```

### 배열

`T[N]`은 원소 `N`개의 배열입니다. `T`는 스칼라, 벡터, 행렬, 구조체, `ray`, `hit`입니다. `N`은 1 이상 2147483647 이하의 정수 **리터럴**입니다. 상수의 이름이나 식은 쓸 수 없습니다.

```yiri
// 상수 표
const B3 = float[5](0.0625, 0.25, 0.375, 0.25, 0.0625);

resource src: texture2d<float4>;
resource dst: rwtexture2d<float4>;

@kernel
@numthreads(8, 8, 1)
fn blur_x(@dispatch_id id: uint3) {
    let size = src.size();
    if id.x >= size.x || id.y >= size.y { return; }

    let sum = float4(0.0);
    let taps: float4[5];                      // 0으로 채운다
    for (let k = 0; k < 5; k++) {
        let x = clamp(int(id.x) + k - 2, 0, int(size.x) - 1);
        taps[k] = src.load(int2(x, int(id.y)));
        sum += taps[k] * B3[k];
    }
    dst[id.xy] = sum;
}
```

- **만들기.** `T[N](a, b, …)`로 만듭니다. 원소는 정확히 `N`개여야 합니다. `let a: T[N];`은 0으로 채웁니다.
- **복사.** 배열은 값입니다. 대입하거나 함수에 넘기면 통째로 복사합니다. 길이가 다르면 오류입니다.
- **첨자.** `int`나 `uint` 스칼라입니다. 실수 첨자는 오류입니다.
  - 상수 첨자가 범위 밖이면 오류입니다. 상수 첨자는 정수 리터럴이나 그런 값을 담은 모듈 상수의 이름이고, 앞에 `-`를 붙여도 됩니다.
  - 그 밖의 첨자는 `min(uint(i), N - 1)`로 고정합니다. 범위를 벗어난 첨자는 음수든 큰 수든 마지막 원소를 가리킵니다. `a[2 + 2]`처럼 식으로 쓴 첨자도 이렇게 고정됩니다.
- 배열끼리의 산술과 비교는 오류입니다. 원소마다 따로 쓰세요.

다음 위치에는 배열을 둘 수 없습니다. 모두 오류입니다.

| 위치 | 대신 |
|---|---|
| 배열의 배열 `T[N][M]` | `T[N*M]`으로 폅니다 |
| 함수의 반환형 | 배열 필드가 있는 구조체를 돌려주거나 `inout` 매개변수를 채웁니다 |
| 리소스의 원소 `buffer<float[4]>` | 구조체로 감쌉니다 |
| `constant<T>`와 `push<T>`의 구조체 안 | 모듈 상수나 `buffer`에 둡니다 |
| 리소스의 배열, `ray_query`의 배열 | 하나씩 선언합니다 |

버퍼에 두는 구조체 안의 배열은 원소가 스칼라, 2성분이나 4성분 벡터, 구조체여야 합니다. `float3[N]`은 SPIR-V와 DXIL에서 간격이 서로 달라 오류입니다.

### 광선 타입

`ray`, `hit`, `ray_query`는 [광선과 ray query](#광선과-ray-query)에서 설명합니다. `ray`와 `hit`는 필드가 정해진 구조체처럼 씁니다.

### 타입 변환

타입은 대부분 암시적으로 변환되지 않습니다. 변환할 때는 타입 이름을 함수처럼 호출합니다(생성자).

| 식 | 결과 |
|---|---|
| `float(x)` `int(x)` `uint(x)` `bool(x)` | 스칼라 하나로 바꿉니다. 벡터를 주면 첫 성분을 씁니다 |
| `float3(s)` | 스칼라를 모든 성분에 넣습니다 |
| `float3(v3)` | 성분마다 바꿉니다(`int3`에서 `float3`로) |
| `float3(v4)` | 앞의 성분만 씁니다 |
| `float4(v3, s)`, `float4(v2, v2)`, `float4(a, b, c, d)` | 스칼라와 벡터를 이어 붙입니다. 성분 수의 합이 맞지 않으면 오류입니다 |

좁은 벡터를 넓히는 `float3(v2)`는 코드 생성 오류입니다.

- 실수를 정수로 바꾸면 소수점 아래를 버립니다. `int(-2.9)`는 -2입니다. 정수 범위를 벗어난 값과 NaN은 결과가 정의되지 않습니다.
- `int`와 `uint` 사이의 변환은 비트를 그대로 둡니다. `uint(-1)`은 4294967295입니다.
- `bool(x)`는 `x != 0`이고, `bool`을 수로 바꾸면 0이나 1입니다.

암시적으로 변환되는 위치와 범위는 다음과 같습니다.

| 위치 | 받는 것 | 받지 않으면 |
|---|---|---|
| `let x: T = e;`, `x = e;`, 배열 생성자의 원소 | 같은 타입, `int`와 `uint` 사이, `float`·`half` 자리의 정수 리터럴 | 오류 |
| `return e;` | 같은 타입, `int`와 `uint` 사이. 정수 리터럴도 바뀌지 않아서 `float` 함수의 `return 1;`은 오류입니다 | 오류 |
| `x += e;` 같은 복합 대입 | `x + e`의 타입을 `x`에 대입할 수 있을 때, 그리고 `e`가 정수 리터럴일 때 | 오류 |
| 함수의 인자 | 같은 타입, 수 스칼라끼리 모두(`int` `uint` `float` `half`). `inout`이면 돌려받을 때도 바꿉니다 | 오류 |
| 구조체 생성자와 `ray_make`의 인자 | 스칼라끼리, 스칼라에서 벡터로, 폭이 같은 벡터끼리 | 코드 생성 오류 |
| 타입을 적은 `const` | 수 스칼라끼리, 스칼라에서 벡터로, 폭이 같은 벡터끼리. 대입에서 안 되는 변환에는 경고가 나옵니다 | [상수](#상수) 참고 |
| `if`, `while`, `for`, `do`의 조건 | `bool`, 그리고 수 스칼라(0이 아니면 참) | 코드 생성 오류 |
| 버퍼의 첨자 | 스칼라. `int`와 `uint`가 아니면 `uint`로 바꿉니다 | 코드 생성 오류 |

조심할 곳이 세 가지 있습니다.

- **정수 리터럴만 암시적으로 실수가 됩니다.** `let a: float = 1;`은 되지만 `let a: float = -1;`은 오류입니다. `-1`은 리터럴이 아니라 식이기 때문입니다. `-1.0`으로 쓰세요. `const N = 3;`의 `N`도
  리터럴이 아닙니다.
- **함수 인자와 구조체 생성자는 정수가 필요한 곳에 온 실수를 진단 없이 자릅니다.** `int` 매개변수에 2.7을 넘기면 2입니다.
- 벡터의 원소 타입은 대입에서 바뀌지 않습니다. `let p: int2 = id.xy;`는 오류이므로 `int2(id.xy)`로 쓰세요.

### 메모리 배치

버퍼의 원소와 `push<T>`는 std430 규칙으로 배치됩니다.

| 타입 | 크기 | 정렬 | 버퍼에서 원소의 간격 |
|---|---:|---:|---:|
| `bool` `int` `uint` `float` | 4 | 4 | 4 |
| 2성분 벡터 | 8 | 8 | 8 |
| 3성분 벡터 | 12 | 16 | 16 |
| 4성분 벡터 | 16 | 16 | 16 |
| `float3x3` | 48 | 16 | 48 |
| `float4x4` | 64 | 16 | 64 |
| `hit` | 24 | 8 | 24 |
| `half` | 2 | 2 | 2 |
| `ray` | 32 | 16 | 32 |
| `T[N]` | `T`의 간격 × `N` | `T`의 정렬 | |
| 구조체 | 필드를 순서대로 각각의 정렬에 맞춰 놓고, 끝을 구조체의 정렬로 올린 값 | 필드의 정렬 가운데 가장 큰 값 | 크기와 같습니다 |

3성분 벡터 뒤의 4바이트에는 스칼라가 들어갑니다. `{ pos: float3, id: uint }`는 16바이트이고, 순서를 바꾼 `{ id: uint, pos: float3 }`는 32바이트입니다. 간격은 매니페스트의 `stride`에 적히므로
호스트는 그 값을 씁니다. 원소에 `half`나 `ray`가 있으면 `stride`가 적히지 않습니다.

`constant<T>`는 std140입니다. 위와 같지만, 안에 들어 있는 구조체와 `hit`, 그리고 블록 전체의 크기와 정렬을 16의 배수로 올립니다. 그래서 `hit`는 32바이트를 차지합니다.

D3D12로도 내보낼 커널이면 제한이 더 있습니다. DXIL의 배치가 위의 표와 달라지는 선언은 `--target dxil`이 거부합니다.

- `buffer<T>`: `T`가 3성분 벡터나 행렬일 때, `T`가 구조체이고 그 안에 행렬, `half`, `ray`가 있을 때.
- `constant<T>`: 필드 사이나 끝에 빈틈이 생길 때, 행렬, `half`, 구조체, `hit`, `ray`가 필드일 때. `float3` 다음에는 스칼라 하나를 두고, 끝은 가장 큰 정렬에 맞게 필드를 더해 채웁니다. 모든 필드를
  `float4`로 쓰면 거부되지 않습니다.

## 선언

파일에는 선언을 나열합니다. 리소스, 구조체, 상수, 함수의 이름은 한곳에 모이므로 서로 겹치면 오류입니다. 뒤에서 선언한 것을 앞에서 써도 됩니다. 순서에 뜻이 있는 것은 리소스뿐입니다.

지역 변수와 매개변수는 모듈 수준의 이름을 가릴 수 있고, 안쪽 블록의 변수는 바깥 블록의 변수를 가릴 수 있습니다. 같은 블록에서 한 이름을 두 번 선언하면 오류입니다. 매개변수의 이름은 함수 본문에서
다시 선언할 수 있습니다. 바깥의 `x`를 가리는 `let x = x + 1;`에서 오른쪽 `x`는 바깥에서 선언한 것입니다.

### 리소스

```yiri
struct Camera {
    eye: float3,
    fov: float,
}

struct FrameParams {
    index: uint,
    seed: uint,
}

resource scene: accel;
resource camera: constant<Camera>;
resource params: push<FrameParams>;
resource samples: buffer<float4>;
resource albedo: texture2d<float4>;
resource linear_clamp: sampler;
resource radiance: rwtexture2d<float4, rgba16_float>;

@kernel
@numthreads(8, 8, 1)
fn accumulate(@dispatch_id id: uint3) {
    let i = (id.x + id.y * radiance.size().x + params.seed) % samples.len();
    let base = albedo.sample(linear_clamp, float2(0.5, 0.5));
    radiance[id.xy] += samples[i] * base * camera.fov / float(params.index + 1u);
}
```

| 타입 | 설명 | 쓰는 법 |
|---|---|---|
| `accel` | 가속 구조 | `q.trace(scene, …)`의 첫 인자 |
| `buffer<T>` | 읽고 쓰는 버퍼. `T`는 스칼라, 벡터, 행렬, 구조체, `ray`, `hit` | `buf[i]`, `buf[i].field = x;`, `buf.len()` |
| `constant<T>` | 상수 버퍼. `T`는 구조체 | `camera.eye`. 읽기만 합니다 |
| `push<T>` | 디스패치마다 바꾸는 push 상수. `T`는 구조체 | `params.index`. 읽기만 합니다 |
| `texture2d<T>` `texture2d<T, F>` | 읽기 전용 텍스처 | `.load`, `.sample`, `.size` |
| `rwtexture2d<T>` `rwtexture2d<T, F>` | 읽고 쓰는 텍스처 | `img[p]`, `.size` |
| `texture3d<T>` `texture3d<T, F>` | 읽기 전용 3D 텍스처 | `.load`, `.sample`, `.size` |
| `rwtexture3d<T>` `rwtexture3d<T, F>` | 읽고 쓰는 3D 텍스처 | `img[p]`, `.size` |
| `sampler` | 샘플러 | `.sample`의 첫 인자 |

**번호.** 리소스는 선언한 순서대로 0부터 슬롯 번호를 받습니다. Vulkan에서는 디스크립터 세트 0의 바인딩 번호입니다. D3D12에서는 레지스터 번호이고, 종류에 따라 `t`(`accel`, `texture2d`,
`texture3d`), `u`(`buffer`, `rwtexture2d`, `rwtexture3d`), `b`(`constant`, `push`), `s`(`sampler`)를 씁니다. 종류가 달라도 번호는 겹치지 않습니다. 커널이 쓰지 않는 리소스는 그 커널의
매니페스트에서 빠지고, 나머지의 번호는 바뀌지 않습니다.

**리소스는 값이 아닙니다.** 변수에 담거나 함수에 넘길 수 없습니다(코드 생성 오류). 함수 안에서 이름으로 바로 씁니다.

**버퍼.** 읽기만 하는 버퍼 타입은 따로 없습니다. 버퍼의 첨자는 배열과 달리 범위 안으로 고정하지 않습니다. 음수인 상수 첨자(`buf[-1]`)는 오류지만, 그 밖에는 범위 밖을 읽거나 쓰면 결과가 정의되지
않으므로 `buf.len()`으로 먼저 확인하세요. `buf.len()`은 바인딩된 버퍼에 들어가는 원소의 수이고 타입은 `uint`입니다. 원소가 구조체면 필드 하나만 읽고 쓸 수 있습니다.

**`constant<T>`와 `push<T>`.** 필드로만 읽습니다. `let c = camera;`처럼 통째로 쓰거나 필드에 대입하면 코드 생성 오류입니다. `constant<T>`의 필드가 구조체면 그 필드는 통째로 읽을 수 있습니다.

`constant<T>`는 버퍼라서 한 번에 제출한 디스패치들이 같은 값을 봅니다. `push<T>`는 호스트가 디스패치마다 커맨드에 넣는 바이트(Vulkan의 push constant, D3D12의 루트 상수)라서, 같은 커널을 값만 바꿔
여러 번 실행할 때 씁니다. 커널을 한 번 실행하는 동안에는 모든 스레드와 모든 스테이지가 같은 값을 봅니다. `push<T>`는 다음을 어기면 오류입니다.

- 파일에 하나만 둡니다.
- 필드는 `bool` `int` `uint` `float`와 2~4성분 벡터만 됩니다.
- 크기는 128바이트까지입니다.

`push<T>`도 슬롯 번호를 하나 차지하지만 디스크립터는 아닙니다. Vulkan에는 그 번호의 바인딩이 없습니다.

텍스처의 원소 타입 `T`와 저장 형식 `F`는 [텍스처](#텍스처)에서 설명합니다.

### 구조체

```yiri
struct Surface {
    albedo: float3,
    roughness: float,
}

resource surfaces: buffer<Surface>;

@kernel
@numthreads(1, 1, 1)
fn write_one(@dispatch_id id: uint3) {
    let s = Surface(float3(0.8, 0.7, 0.6), 0.25);
    s.roughness = 0.5;
    surfaces[id.x] = s;
}
```

필드는 쉼표로 나누고 마지막 쉼표는 있어도 없어도 됩니다. 구조체 이름을 함수처럼 호출하면 값을 만듭니다. 이때 모든 필드의 값을 선언한 순서대로 줍니다. 개수가 다르면 코드 생성 오류입니다.
`let s: Surface;`는 모든 필드를 0으로 채웁니다.

`Surface(albedo: c, roughness: 0.25)`처럼 값에 필드의 이름을 붙일 수 있습니다. **이름은 순서를 바꾸지 않습니다.** 그 위치에 있는 필드의 이름이 아니면 오류입니다. [함수](#함수)의 인자에 붙이는
이름도 규칙이 같습니다.

필드로는 스칼라, 벡터, 행렬, 배열, 다른 구조체, `ray`, `hit`를 둡니다. `ray_query`와 리소스를 필드로 두면 오류입니다. 구조체는 자기 자신도 필드로 둘 수 없습니다. 다른 구조체나 배열을 거쳐 자기
자신을 포함해도 그 필드에서 오류가 나옵니다. 같은 타입의 다른 값을 가리키려면 값을 버퍼에 두고 번호로 가리키세요. 필드의 이름은 서로 달라야 합니다. 메서드와 기본값은 없고, 구조체끼리는 비교할 수
없습니다(오류).

`ray`나 `hit`라는 이름의 구조체를 선언하면 내장 타입 대신 그 구조체가 쓰입니다. 필드가 다르면 틀린 코드가 나오므로 경고가 나옵니다.

### 상수

```yiri
// ...
const MAX_BOUNCE = 4;
const BIAS = -0.5;
const TILE: uint = 64;
const HALF_PI = PI / 2.0;
const PI = 3.14159265;
const OFFSETS = int2[4](int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1));
```

모듈 수준의 `const`에는 초기화식이 있어야 합니다. 타입을 적지 않으면 초기화식의 타입이 됩니다. `1.0 / 2.0`은 `float`, `4u * 2u`는 `uint`, `1 / 2`는 `int` 0입니다. 초기화식에는 앞이나 뒤에서
선언한 상수를 모두 쓸 수 있고, 함수와 생성자도 호출할 수 있습니다. 초기화식 안의 이름은 모듈 수준의 이름입니다. 상수를 쓰는 곳에 같은 이름의 지역 변수가 있어도 값이 바뀌지 않습니다.

상수의 이름은 쓰는 곳마다 초기화식으로 바뀝니다. 그래서 초기화식에서 리소스를 읽으면 상수를 쓸 때마다 리소스를 다시 읽습니다.

타입을 적은 상수의 초기화식이 다른 타입이면 다음과 같이 처리합니다.

| 초기화식 | 모듈 `const` | 함수 안 `const` |
|---|---|---|
| 대입에서도 되는 변환: `const W: float = 2;` | 바꿉니다 | 바꿉니다 |
| 바꿀 수 있는 수: `const N: int = 2.5;`, `const V: float3 = 1.0;` | 경고하고 바꿉니다 | 경고하고 바꿉니다 |
| 수와 `bool` 사이: `const B: bool = 1;` | 경고하고 바꿉니다 | 경고하고 초기화식의 타입을 씁니다 |
| 바꿀 수 없는 것: `const X: float = float3(1.0);` | 경고합니다. 쓰면 코드 생성 오류입니다 | 경고하고 초기화식의 타입을 씁니다 |

모듈 `const`의 초기화식에 있는 잘못은 대개 경고로만 나옵니다. 모르는 이름과 범위 밖의 첨자가 그런 예입니다. 모르는 이름이 들어 있는 상수를 쓰면 컴파일되지 않습니다. 초기화식이 자기 자신을
가리키는 상수를 쓰면 오류입니다. 다른 상수를 거쳐 자기 자신으로 돌아오는 경우도 마찬가지입니다.

`half` 상수의 값은 가장 가까운 `half`입니다. `const H: half = 50001;`의 `float(H)`는 50016입니다.

함수 안에서 쓰는 `const`는 다시 대입할 수 없는 지역 변수입니다. 실행할 때 정해지는 값으로도 초기화할 수 있습니다.

### 함수

```yiri
resource scores: buffer<float>;

fn schlick(cosine: float, f0: float) -> float {
    return f0 + (1.0 - f0) * pow(1.0 - cosine, 5.0);
}

fn next_random(inout state: uint) -> float {
    state = state * 747796405u + 2891336453u;
    let word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return float((word >> 22u) ^ word) / 4294967296.0;
}

@kernel
@numthreads(64, 1, 1)
fn test(@dispatch_id id: uint3) {
    let state = id.x;
    let a = next_random(state);
    scores[id.x] = schlick(a, 0.04) + next_random(state);
}
```

- 반환형은 `-> 타입`으로 적습니다. 값을 돌려주지 않으면 적지 않습니다(`-> void`도 받습니다). 그런 함수의 호출은 문장으로만 씁니다.
- 매개변수는 값으로 받습니다. 함수 안에서 고쳐도 호출한 쪽은 바뀌지 않습니다. 매개변수의 이름은 서로 달라야 합니다.
- 호출할 때 인자에 이름을 붙일 수 있습니다: `schlick(cosine: a, f0: 0.04)`. 이름은 그 위치에 있는 매개변수의 이름이어야 하고(아니면 오류), 순서를 바꾸지 않습니다. 일부 인자에만 붙여도 됩니다.
  내장 함수와 메서드에는 [내장 함수](#내장-함수)의 표에 적힌 이름을 붙입니다. 벡터와 배열의 생성자에 넣는 값과 원자 연산의 첫 인자에는 이름이 없습니다(붙이면 오류).
- `inout` 매개변수는 고친 값을 호출한 쪽에 돌려줍니다. 인자는 대입할 수 있는 것이어야 합니다(아니면 오류). 변수, 필드, 배열 원소, 스위즐, 버퍼 원소, 읽고 쓰는 텍스처의 텍셀을 넘길 수 있습니다.
  버퍼 원소는 호출하기 전에 읽고 호출이 끝난 뒤에 씁니다. 한 변수를 `inout` 인자 두 개에 넘기지 마세요.
- 선언한 순서와 상관없이 호출할 수 있습니다. 본문 대신 `;`로 끝나는 선언(`fn f(x: uint) -> uint;`)을 미리 적어도 되지만 필요하지 않습니다. 정의가 없으면 호출하는 곳에서 오류가 나옵니다.
- 이름이 같은 함수를 두 개 선언하면 오류입니다. 매개변수의 타입으로 골라 호출하는 오버로드가 없습니다.
- 호출하지 않는 함수도 검사합니다.
- 재귀는 할 수 없습니다. 함수가 자기 자신을 호출하거나 두 함수가 서로 호출하면 오류입니다. 세 개 이상의 함수가 돌아가며 호출하는 경우는 커널에서 그 함수들에 닿으면 오류이고, 닿지 않으면
  경고입니다. 함수가 쓰는 모듈 상수의 초기화식이 그 함수를 다시 호출하는 것도 재귀입니다.
- 값을 돌려주는 함수가 `return` 없이 끝에 닿으면 결과가 정의되지 않습니다. 그럴 수 있는 함수에는 경고가 나옵니다.

### 커널

```yiri
resource ids: buffer<uint4>;

@kernel
@numthreads(8, 8, 1)
fn show_ids(
    @dispatch_id id: uint3,
    @group_id group: uint3,
    @group_thread_id local: uint3,
    @group_index index: uint,
) {
    ids[index] = uint4(id.xy, group.x, local.x);
}
```

`@kernel`이 붙은 함수가 셰이더의 엔트리입니다. 커널에는 다음 규칙이 있고, 어기면 오류입니다.

- `@numthreads(x, y, z)`가 있어야 합니다. 세 값은 1 이상의 정수 리터럴이고, 세 값의 곱이 32비트에 들어가야 합니다. 장치의 한도를 넘는지는 검사하지 않습니다. 다만 D3D12의 한도를 넘는 커널은
  `--target dxil`이 거부합니다([한도](#한도)).
- 반환형을 적지 않습니다.
- 매개변수마다 시스템 값 어노테이션이 있어야 합니다. 매개변수가 없어도 됩니다.

| 어노테이션 | 타입 | HLSL | GLSL |
|---|---|---|---|
| `@dispatch_id` | `uint3` | `SV_DispatchThreadID` | `gl_GlobalInvocationID` |
| `@group_id` | `uint3` | `SV_GroupID` | `gl_WorkGroupID` |
| `@group_thread_id` | `uint3` | `SV_GroupThreadID` | `gl_LocalInvocationID` |
| `@group_index` | `uint` | `SV_GroupIndex` | `gl_LocalInvocationIndex` |

한 파일에 커널을 여러 개 둘 수 있습니다. 리소스 선언은 함께 쓰고, 매니페스트 항목은 커널마다 하나씩 나옵니다. 엔트리는 커널마다 하나이고, `@wavefront` 커널은
[스테이지](#컴파일러가-만드는-스테이지)마다 하나입니다. 매개변수가 있는 커널을 다른 함수에서 호출하면 코드 생성 오류입니다.

호스트는 매니페스트의 `dispatch`를 보고 디스패치합니다. `@numthreads`의 `y`나 `z`가 1보다 크면 `"extent"`(화면 크기), 아니면 `"rays"`(광선 수)입니다. 그룹 수는 올림으로 정해지므로, 크기가 그룹의
배수가 아니면 남는 스레드가 생깁니다. 그 스레드도 본문을 실행하기 때문에 커널이 직접 걸러야 합니다: `if id.x >= origins.len() { return; }`

컴파일러가 모르는 어노테이션은 어디에 붙어도 오류입니다. `@wavefrnt(…)`라고 적으면 컴파일되지 않습니다. 아는 어노테이션이라도 아무 일도 하지 않는 곳에 있으면(커널이 아닌 함수의 `@numthreads`)
경고가 나옵니다. 한 곳에 같은 어노테이션이 두 개이거나 한 매개변수에 시스템 값이 두 개이면, 앞의 것이 쓰이고 경고가 나옵니다.

## 문장

문장은 `;`로 끝납니다. 중괄호로 감싼 블록은 함수, `if`, 루프의 본문으로만 씁니다. 블록만 따로 쓰거나 빈 문장 `;`을 쓰면 오류입니다. 식도 문장이 되고, 값은 버려집니다: `q.proceed();`

### `let`과 `const`

```yiri
// ...
let a = 1.0;              // 타입은 float
let b: float3;            // 0으로 채운다
let c: uint = 1;
const d = b.x + a;        // 다시 대입할 수 없다
```

`let`에는 타입이나 초기화식 가운데 하나가 있어야 합니다. 초기화식이 없으면 0으로 채우고, 루프 안이면 반복할 때마다 다시 채웁니다. `let` 변수는 모두 다시 대입할 수 있습니다. 한 문장에 하나씩
선언합니다.

`const`는 다시 대입하면 오류입니다. 지역 `const`의 필드나 성분에는 대입하지 마세요(`d.x = 1.0;`). 경고만 나오고 값이 바뀝니다.

`let` 앞에는 `@uniform`([divergence](#divergence와-웨이브-함수))과 `@sort_key`([스케줄](#정렬-키))만 붙일 수 있습니다. 다른 어노테이션을 붙이거나 다른 문장에 어노테이션을 붙이면 오류입니다.

### 대입

`=`와 복합 대입 `+=` `-=` `*=` `/=` `%=` `&=` `|=` `^=` `<<=` `>>=`가 있습니다. 왼쪽에는 변수, 필드, 스위즐, 배열과 벡터의 원소, 버퍼 원소, 읽고 쓰는 텍스처의 텍셀이 옵니다.

`i++;` `++i;` `i--;` `--i;`는 `i += 1;`과 `i -= 1;`을 줄인 것입니다. 실수와 벡터에도 쓸 수 있습니다.

대입과 `++`는 문장이고 식이 아닙니다. `a = b = 1;`, `if (a = 1)`, `x = i++;`는 오류입니다. 버퍼 원소의 `+=`는 읽고, 더하고, 쓰는 세 동작이라서 여러 스레드가 같은 원소에 하면 일부가 사라집니다.
그때는 [원자 연산](#원자-연산)을 쓰세요.

### `if`

```yiri
// ...
if x > 1.0 {
    y = 1.0;
} else if x > 0.5 {
    y = 0.5;
} else {
    y = 0.0;
}
```

조건의 괄호는 없어도 되고, 중괄호는 있어야 합니다.

### 루프

```yiri
// ...
for (let i = 0; i < 4; i++) {
    sum += float(i);
}

while sum > 1.0 {
    sum *= 0.5;
}

do {
    sum += 0.25;
} while sum < 2.0;
```

- `for`의 괄호 안에는 `let` 하나, 조건, 대입이나 `++`·`--` 하나를 모두 적습니다. 비우거나 쉼표로 늘릴 수 없습니다. 변수는 루프 안에서만 보입니다. 타입을 적었는데 초기화식이 다른 타입의 수면, 다른
  `let`과 달리 경고만 나오고 값을 바꿉니다.
- `do`는 본문을 한 번 실행한 뒤 조건을 봅니다. 끝에 `;`가 있어야 합니다. 본문에서 선언한 변수는 조건에서 보이지 않습니다.
- `break;`는 가장 안쪽 루프나 `switch`를 나갑니다. `continue;`는 가장 안쪽 루프의 다음 반복으로 갑니다. 이때 `for`는 증분을, `do`는 조건을 거칩니다. 나갈 루프나 `switch`가 없는 `break`와 루프
  밖의 `continue`는 오류입니다.

### `switch`

```yiri
// ...
switch kind {
    case 0:
        color = float3(1.0, 0.0, 0.0);
        break;
    case 1:
    case 2:                         // 1과 2가 같은 분기로 간다
        color = float3(0.0, 1.0, 0.0);
        break;
    case MAT_GLASS:                 // 정수를 든 모듈 상수
        if thin { break; }          // switch를 나간다
        color = float3(0.0, 0.0, 1.0);
        break;
    default:
        return;
}
```

- 고르는 값은 `int`나 `uint` 스칼라이고 한 번만 계산합니다. 다른 타입은 오류입니다.
- `case`에는 정수 리터럴, 정수 리터럴에 `-`를 하나 붙인 것, 그런 값을 담은 모듈 `const`의 이름만 씁니다. 이름 앞에도 `-`를 하나 붙일 수 있습니다. 산술과 지역 상수는 오류입니다.
- 라벨의 값은 고르는 값의 타입에 들어가야 합니다. `uint`에 `case -1:`은 오류입니다.
- 라벨의 값이 겹치거나, `default`가 두 개이거나, `case`도 `default`도 없는 `switch`는 오류입니다. `default`는 없어도 되고 어디에 두어도 됩니다. `default`가 없고 맞는 라벨도 없으면 아무 분기도
  실행하지 않습니다.
- **다음 분기로 흘러가지 않습니다.** 분기의 마지막 문장은 `break;`, `continue;`, `return`이거나, 양쪽이 모두 그렇게 끝나는 `if … else …`여야 합니다. 아니면 `` `switch` case falls through ``
  오류입니다. 마지막 분기도 마찬가지입니다.
- 분기마다 스코프가 따로 있습니다. 분기의 문장을 중괄호로 감싸지 않습니다.
- 분기 안의 `break`는 `switch`만 나갑니다. 바깥 루프를 끝내려면 변수에 표시해 두고 `switch` 뒤에서 `break` 하세요.

### `return`

함수를 끝냅니다. 값을 돌려주는 함수에서는 `return 식;`, 아니면 `return;`으로 씁니다. 커널에서는 그 스레드의 일을 끝냅니다.

## 식과 연산자

### 우선순위

표에서 위에 있을수록 먼저 계산합니다. 순서는 C, HLSL과 같습니다.

| 연산자 | 뜻 | 같은 줄끼리 |
|---|---|---|
| `f(…)` `x.y` `x.f(…)` `x[i]` | 호출, 멤버, 메서드, 첨자 | 왼쪽부터 |
| `-x` `!x` `~x` | 부호 바꾸기, 논리 부정, 비트 뒤집기 | 오른쪽부터 |
| `*` `/` `%` | 곱셈, 나눗셈, 나머지 | 왼쪽부터 |
| `+` `-` | 덧셈, 뺄셈 | 왼쪽부터 |
| `<<` `>>` | 시프트 | 왼쪽부터 |
| `<` `<=` `>` `>=` | 비교 | 왼쪽부터 |
| `==` `!=` | 같음, 다름 | 왼쪽부터 |
| `&` | 비트 and | 왼쪽부터 |
| `^` | 비트 xor | 왼쪽부터 |
| `\|` | 비트 or | 왼쪽부터 |
| `&&` | 논리 and | 왼쪽부터 |
| `\|\|` | 논리 or | 왼쪽부터 |
| `c ? a : b` | 삼항 연산자 | 오른쪽부터 |

비트 연산은 비교보다 나중에 계산하므로 괄호를 치세요. `flags & 1u == 0u`는 `flags & (1u == 0u)`로 읽혀 오류이므로 `(flags & 1u) == 0u`로 씁니다. 단항 `+`는 없습니다. `a--b`는 `a -- b`로 읽혀
오류이므로 `a - -b`로 띄어 씁니다.

### 산술의 타입

| 두 피연산자 | 결과의 타입 |
|---|---|
| 같은 타입 | 그 타입 |
| 벡터와 스칼라 | 벡터의 타입 |
| 폭이 같고 원소가 다른 벡터 | **왼쪽** 벡터의 타입 |
| 스칼라이고 한쪽이 `float` | `float` |
| 그 밖의 스칼라(`int`, `uint`, `half`가 섞임) | **왼쪽** 피연산자의 타입 |

계산은 두 원소 타입 가운데 넓은 쪽(`int` < `uint` < `half` < `float`)으로 하고, 결과를 표의 타입으로 바꿉니다. 폭이 다른 벡터끼리는 코드 생성 오류입니다. `bool`에는 산술을 할 수 없습니다(오류).
행렬은 같은 타입끼리만 `+ - * /`를 성분별로 계산합니다.

벡터와 스칼라의 줄, 그리고 굵은 글씨가 있는 줄은 C나 HLSL과 다릅니다. 타입을 섞어 쓰면 다음과 같은 결과가 나옵니다.

| 식 | 타입 | 값 |
|---|---|---|
| `1 + 2u` | `int` | 3 |
| `2u + 1` | `uint` | 3 |
| `0.5 * int3(1, 2, 3)` | `int3` | 0, 1, 1 |
| `int3(1, 2, 3) + float3(0.5)` | `int3` | 1, 2, 3 |
| `float3(0.5) + int3(1, 2, 3)` | `float3` | 1.5, 2.5, 3.5 |
| `(0 - 1 + 0u) / 2` | `int` | 0. C와 HLSL에서는 2147483647 |

원소 타입이 다르면 `0.5 * float3(v)`처럼 먼저 바꾼 뒤 계산하세요.

### 정수 규칙

- 32비트를 넘는 결과는 하위 32비트만 남습니다. `2147483647 + 1`은 -2147483648이고 `0u - 1u`는 4294967295입니다.
- `/`는 소수점 아래를 버리고 `%`는 왼쪽의 부호를 따릅니다. `-7 / 2`는 -3, `-7 % 3`은 -1, `7 % -3`은 1입니다. 실수의 `%`도 왼쪽의 부호를 따릅니다.
- 0으로 나누거나 0으로 나눈 나머지를 구하면 결과가 정의되지 않습니다. `-2147483648 / -1`과 `-2147483648 % -1`도 마찬가지입니다.
- `int`와 `uint`를 비교하면 둘 다 `uint`로 바꿔 비교합니다. `-1 < 1u`는 거짓입니다.
- 시프트의 두 피연산자는 정수여야 하고, 결과는 왼쪽의 타입입니다. 옮길 양은 하위 5비트만 씁니다. `1 << 33`은 2입니다. `>>`는 `int`에서 부호를 유지하고 `uint`에서 0을 채웁니다.
- `& | ^ ~`는 정수에만 씁니다. `bool`에 쓰면 오류이므로 대신 `&&`, `||`, `!=`를 쓰세요.

### 비교와 논리

비교의 결과는 `bool`입니다. 벡터끼리는 비교할 수 없으므로(코드 생성 오류) 성분마다 비교하세요: `a.x == b.x && a.y == b.y`. 구조체와 배열의 비교는 오류입니다. `bool`에는 `==`와 `!=`만 쓸 수
있습니다. 실수를 비교할 때 NaN이 끼면 `!=`만 참이고 나머지는 거짓입니다.

`!`, `&&`, `||`는 `bool`만 받습니다. `n`이 정수면 `!n`은 오류이므로 `n == 0u`처럼 쓰세요.

`&&`와 `||`는 오른쪽에 사용자 함수의 호출, 메서드, 원자 연산, 리소스 읽기가 있으면, 왼쪽만으로 답이 정해질 때 오른쪽을 계산하지 않습니다. 그래서 `i < buf.len() && buf[i] > 0.0`은 안전합니다.
오른쪽에 그런 것이 없으면 양쪽을 다 계산하고, 결과는 같습니다. 오른쪽에 [웨이브 함수](#웨이브-함수)만 있을 때도 양쪽을 다 계산합니다. `c && wave_active_sum(x) > 1.0`은 `c`와 상관없이 모든 레인이 더합니다.

### 삼항 연산자

`c ? a : b`는 **항상 `a`와 `b`를 모두 계산한 뒤** 하나를 고릅니다. 함수 호출이면 둘 다 호출하고, 버퍼 읽기면 둘 다 읽습니다. 범위를 지키려고 `i < n ? buf[i] : 0.0`이라고 써도 범위 밖을 읽습니다.
한쪽만 계산해야 하면 `if`를 쓰세요.

결과의 타입은 `a`의 타입입니다. `c ? 1 : 2.5`는 `int`이고, `b`를 고르면 2가 됩니다. `a`가 `int`나 `uint`이고 `b`가 `float`나 `half`면 경고가 나옵니다. `a`가 스칼라인데 `b`가 벡터면 코드 생성
오류입니다.

조건은 `bool`이나 수 스칼라입니다. 조건이 정수나 실수의 벡터이고 `a`와 `b`가 폭이 같은 벡터면 성분마다 고릅니다. 이때 조건이 0이 아닌 성분에서 `a`를 씁니다.

### 계산 순서

- 피연산자와 인자는 왼쪽부터 계산합니다.
- 대입은 오른쪽을 먼저 계산하고 왼쪽의 첨자를 계산합니다. 복합 대입은 왼쪽의 첨자를 한 번만 계산합니다.
- 실수의 곱셈과 덧셈은 드라이버가 하나로 합칠 수 있어서(FMA) 마지막 자리가 달라질 수 있습니다. 이를 막으려면 `--fp-contract off`를 쓰세요([cli.md](cli.md)).

## 내장 함수

내장 함수는 여기 있는 것이 전부입니다. 표의 `F`와 `N`은 타입의 모음이고, 한 줄에서 같은 글자는 같은 타입입니다. 예를 들어 `abs(x: N) -> N`은 `abs(x: float) -> float`, `abs(x: int3) -> int3`처럼
`N`에 들어 있는 타입마다 하나씩 있습니다. 벡터를 받으면 성분마다 계산합니다.

- `F`: `float` `half` `float2` `float3` `float4`
- `N`: `F`와 `int` `uint` `int2` `int3` `int4` `uint2` `uint3` `uint4`

### 산술 함수

| 시그니처 | 값 | 조심할 것 |
|---|---|---|
| `abs(x: N) -> N` | 절댓값 | |
| `sign(x: N) -> N` | -1, 0, 1 | |
| `min(a: N, b: N) -> N` | 작은 쪽 | 한쪽이 NaN이면 어느 쪽이 나올지 정해지지 않습니다 |
| `max(a: N, b: N) -> N` | 큰 쪽 | 위와 같습니다 |
| `clamp(x: N, lo: N, hi: N) -> N` | `min(max(x, lo), hi)` | `lo > hi`면 정의되지 않습니다 |
| `saturate(x: F) -> F` | `clamp(x, 0, 1)` | |
| `lerp(a: F, b: F, t: F) -> F` | `a * (1 - t) + b * t` | |
| `floor(x: F) -> F` | `x`를 넘지 않는 가장 큰 정수 | |
| `ceil(x: F) -> F` | `x`보다 작지 않은 가장 작은 정수 | |
| `frac(x: F) -> F` | `x - floor(x)` | `frac(-0.25)`는 0.75입니다 |

### 거듭제곱과 삼각 함수

| 시그니처 | 값 | 정의되지 않는 인자 |
|---|---|---|
| `sqrt(x: F) -> F` | 제곱근 | `x < 0` |
| `rsqrt(x: F) -> F` | `1 / sqrt(x)` | `x <= 0` |
| `pow(x: F, y: F) -> F` | `x`의 `y`제곱 | `x < 0`, 그리고 `x == 0`이고 `y <= 0` |
| `exp(x: F) -> F` | e의 `x`제곱 | |
| `exp2(x: F) -> F` | 2의 `x`제곱 | |
| `log(x: F) -> F` | 자연로그 | `x <= 0` |
| `log2(x: F) -> F` | 밑이 2인 로그 | `x <= 0` |
| `sin(x: F) -> F` `cos(x: F) -> F` `tan(x: F) -> F` | 삼각 함수. 단위는 라디안입니다 | |
| `asin(x: F) -> F` `acos(x: F) -> F` | 역삼각 함수 | `abs(x) > 1` |
| `atan(x: F) -> F` | 결과는 -π/2에서 π/2 | |
| `atan2(y: F, x: F) -> F` | 점 (x, y)의 각. 결과는 -π에서 π | 둘 다 0 |

### 벡터 함수

| 시그니처 | 값 | 조심할 것 |
|---|---|---|
| `dot(a: float2, b: float2) -> float` `dot(a: float3, b: float3) -> float` `dot(a: float4, b: float4) -> float` | 내적 | 스칼라끼리는 코드 생성 오류입니다 |
| `length(v: F) -> float` | 길이 | |
| `normalize(v: F) -> F` | `v / length(v)` | 길이가 0이면 정의되지 않습니다 |
| `cross(a: float3, b: float3) -> float3` | 외적 | 폭이 3이 아닌 벡터는 오류입니다 |
| `reflect(i: F, n: F) -> F` | `i - 2 * dot(n, i) * n` | `n`은 길이가 1이어야 합니다 |

### 판정 함수

| 시그니처 | 값 |
|---|---|
| `isnan(x: float) -> bool` `isnan(x: half) -> bool` | NaN인지 여부 |
| `isinf(x: float) -> bool` `isinf(x: half) -> bool` | 무한대인지 여부 |

벡터나 정수를 넘기면 오류입니다.

### 인자의 타입을 섞을 때

- **결과의 타입은 첫 인자의 타입입니다**(`length`와 `dot`은 항상 `float`입니다).
- 첫 인자가 벡터면 뒤에는 폭이 같은 벡터나 스칼라가 옵니다. 스칼라는 모든 성분에 쓰입니다: `max(v, 0.0)`, `lerp(a, b, 0.5)`. 첫 인자가 스칼라인데 뒤에 벡터가 오면 코드 생성 오류입니다. `dot`은
  어느 쪽이 스칼라여도 됩니다.
- 계산은 인자들 가운데 가장 넓은 타입으로 하고, 결과를 첫 인자의 타입으로 바꿉니다. 그래서 **정수 리터럴을 앞에 두면 결과가 정수로 잘립니다.** `clamp(5, 0, 2.5)`는 2이고, `min(0, x)`는 `x`가
  실수여도 `int`입니다. `min(0.0, x)`로 쓰세요.
- `F`를 받는 함수에 정수를 넣으면 `float`로 계산한 뒤 정수로 되돌립니다. `sqrt(2)`는 1이고 `sin(1)`은 0입니다. 이때 진단은 나오지 않습니다.
- `min`, `max`, `clamp`에 `int`와 `uint`를 섞으면 `uint`로 비교합니다. `min(-1, 1u)`는 1입니다.

### 생성자와 그 밖의 함수

| 시그니처 | 설명 |
|---|---|
| `bool(x)` `int(x)` `uint(x)` `float(x)` | [타입 변환](#타입-변환) |
| `float2(…)` `float3(…)` `float4(…)` `int2(…)` `int3(…)` `int4(…)` `uint2(…)` `uint3(…)` `uint4(…)` | [타입 변환](#타입-변환) |
| `ray_make(origin: float3, tmin: float, dir: float3, tmax: float) -> ray` | [광선과 히트](#광선과-히트) |
| `ray_query() -> ray_query` | [ray query](#ray-query) |
| `atomic_add(buf[i], v: uint) -> uint` `atomic_min(buf[i], v: uint) -> uint` | [원자 연산](#원자-연산) |
| `wave_lane() -> uint` `wave_active_sum(x: N) -> N` | [웨이브 함수](#웨이브-함수) |

값 뒤에 점을 찍어 호출하는 메서드는 다음이 전부입니다.

| 받는 것 | 메서드 | 설명 |
|---|---|---|
| `buffer<T>` | `len() -> uint` | [리소스](#리소스) |
| `texture2d<T>` `rwtexture2d<T>` | `size() -> uint2` | [텍스처](#텍스처) |
| `texture3d<T>` `rwtexture3d<T>` | `size() -> uint3` | [텍스처](#텍스처) |
| `texture2d<T>` | `load(p: int2) -> T` `load(p: uint2) -> T` `sample(s: sampler, uv: float2) -> T` | [텍스처](#텍스처) |
| `texture3d<T>` | `load(p: int3) -> T` `load(p: uint3) -> T` `sample(s: sampler, uvw: float3) -> T` | [텍스처](#텍스처) |
| `ray_query` | `trace` `proceed` `candidate_is_nonopaque_triangle` `commit_candidate` `committed` `committed_hit` | [ray query](#ray-query) |

## 광선과 ray query

### 광선과 히트

| 타입 | 필드 |
|---|---|
| `ray` | `origin: float3`, `tmin: float`, `dir: float3`, `tmax: float` |
| `hit` | `t: float`, `primitive: uint`, `instance: uint`, `bary: float2` |

광선은 `ray_make(origin, tmin, dir, tmax)`로 만듭니다. `let r: ray;`로 0을 채운 뒤 필드에 대입해도 됩니다. `ray(…)`와 `hit(…)`라는 생성자는 없습니다.

`hit`의 필드는 다음과 같습니다.

- `t`: 광선을 따라간 거리. 맞은 점은 `r.origin + r.dir * h.t`입니다. `dir`의 길이가 1이 아니면 `t`는 그 길이를 단위로 한 값입니다.
- `primitive`: 지오메트리 안에서 삼각형의 번호. 지오메트리의 번호를 읽는 필드는 없으므로, 하위 가속 구조(BLAS) 하나에 지오메트리를 여러 개 두면 어느 것에 맞았는지 알 수 없습니다.
- `instance`: 상위 가속 구조(TLAS) 안에서 인스턴스의 순번. 엔진이 인스턴스에 붙인 값이 아닙니다.
- `bary`: 둘째와 셋째 꼭짓점의 가중치. 꼭짓점의 값은 `a * (1.0 - h.bary.x - h.bary.y) + b * h.bary.x + c * h.bary.y`로 보간합니다.

히트에는 법선과 재질이 없습니다. `primitive`와 `instance`로 버퍼에서 찾으세요.

### ray query

```yiri
resource scene: accel;
resource points: buffer<float4>;
resource lit: buffer<float>;

// 그림자 광선. 무엇이든 하나 맞으면 끝난다.
fn occluded(p: float3, dir: float3, tmax: float) -> bool {
    let q = ray_query();
    q.trace(scene, flags: 0x4u, mask: 0xFFu, ray_make(p, 0.001, dir, tmax));
    while q.proceed() {
        if q.candidate_is_nonopaque_triangle() {
            q.commit_candidate();
        }
    }
    return q.committed();
}

@kernel
@numthreads(64, 1, 1)
fn shadow(@dispatch_id id: uint3) {
    let sun = normalize(float3(0.3, 0.9, 0.2));
    lit[id.x] = occluded(points[id.x].xyz, sun, 1000.0) ? 0.0 : 1.0;
}
```

ray query는 `let q = ray_query();`로 만듭니다. `let q: ray_query;`도 같습니다. ray query는 지역 변수로만 둡니다. 복사하거나, 대입하거나, 함수에 값으로 넘기거나, 구조체와 배열에 넣을 수 없습니다.
광선을 쏘는 일을 함수로 분리하려면 위의 `occluded`처럼 함수 안에서 ray query를 만들고 결과만 돌려주세요.

| 메서드 | 하는 일 |
|---|---|
| `q.trace(scene, flags, mask, r)` | 광선을 준비합니다. `scene`은 `accel` 리소스, `flags`와 `mask`는 정수, `r`은 `ray`입니다 |
| `q.proceed() -> bool` | 다음 후보까지 나아갑니다. 더 볼 것이 없으면 거짓입니다 |
| `q.candidate_is_nonopaque_triangle() -> bool` | 지금 후보가 불투명하지 않은 삼각형인지 여부 |
| `q.commit_candidate()` | 지금 후보를 히트로 받아들입니다. 위의 메서드가 참일 때만 호출하세요 |
| `q.committed() -> bool` | 받아들인 삼각형 히트가 있는지 여부. `proceed`가 거짓을 돌려준 뒤에 호출하세요 |
| `q.committed_hit() -> hit` | 가장 가까운 히트. `committed()`가 거짓이면 값이 정의되지 않습니다 |

- `trace`보다 먼저 다른 메서드를 호출하면 오류입니다. `trace`를 다시 호출하면 새 광선으로 처음부터 시작합니다.
- `trace`의 인자는 순서로 정해집니다. 이름은 `scene`, `flags`, `mask`, `r`이고(`r` 대신 `ray`도 됩니다) 붙이지 않아도 됩니다. 위치와 맞지 않는 이름은 오류이므로 `flags:`와 `mask:`를 바꿔 적으면
  컴파일되지 않습니다.
- 나머지 메서드는 인자를 받지 않습니다.
- 불투명한 삼각형은 후보로 나오지 않고 바로 히트가 됩니다. 장면이 모두 불투명하면 `while q.proceed() { }`로 충분합니다.
- 후보의 거리나 삼각형 번호를 읽는 메서드는 없습니다. 그래서 불투명하지 않은 삼각형은 모두 받아들이거나 모두 버릴 수만 있습니다. 알파 테스트처럼 하나씩 판단할 수 없습니다.
- `mask`는 하위 8비트를 씁니다. 인스턴스의 마스크와 겹치는 비트가 없으면 그 인스턴스를 건너뜁니다.

`flags`의 비트는 Vulkan과 DXR에서 값이 같습니다. 여러 비트는 `|`로 합쳐 씁니다.

| 값 | 뜻 |
|---|---|
| `0x1` | 모든 삼각형을 불투명한 것으로 봅니다 |
| `0x2` | 모든 삼각형을 불투명하지 않은 것으로 봅니다 |
| `0x4` | 처음 맞은 것에서 끝냅니다. 그림자 광선에 씁니다 |
| `0x10` `0x20` | 뒷면 삼각형 / 앞면 삼각형을 건너뜁니다 |
| `0x40` `0x80` | 불투명한 것 / 불투명하지 않은 것을 건너뜁니다 |

## 텍스처

```yiri
resource src: texture2d<float4>;
resource smp: sampler;
resource dst: rwtexture2d<float4, rgba16_float>;
resource volume: texture3d<float, r32_float>;

@kernel
@numthreads(8, 8, 1)
fn resolve(@dispatch_id id: uint3) {
    let size = dst.size();
    if id.x >= size.x || id.y >= size.y { return; }

    let uv = (float2(id.xy) + 0.5) / float2(size);
    let filtered = src.sample(smp, uv);
    let exact = src.load(id.xy);
    let fog = volume.sample(smp, float3(uv, 0.5));
    dst[id.xy] = lerp(exact, filtered, fog);
}
```

| | `texture2d` | `rwtexture2d` | `texture3d` | `rwtexture3d` |
|---|---|---|---|---|
| 샘플링 `.sample(s, uv)` | `float2` | 없음 | `float3` | 없음 |
| 텍셀 읽기 `.load(p)` | `int2`, `uint2` | 없음 | `int3`, `uint3` | 없음 |
| 읽고 쓰기 `t[p]` | 없음 | `int2`, `uint2` | 없음 | `int3`, `uint3` |
| 크기 `.size()` | `uint2` | `uint2` | `uint3` | `uint3` |

- **`.sample`**: 0에서 1까지의 좌표로 필터링한 값을 읽습니다. 필터와 가장자리 처리는 호스트가 만든 샘플러가 정합니다. 컴퓨트 셰이더에는 미분이 없어서 항상 밉 0을 읽습니다. 정수 텍스처는 필터링할
  수 없으므로 `.load`를 쓰세요. 정수 텍스처에 `.sample`을 쓰면 3D에서는 오류이고, 2D에서는 경고가 나오며 `--target dxil`이 거부합니다.
- **`.load`**: 정수 좌표의 텍셀을 밉 0에서 필터링 없이 읽습니다.
- **`t[p]`**: 읽고 쓰는 텍스처의 텍셀입니다. 대입, 복합 대입, 성분 하나의 대입(`img[p].x = 1.0;`)을 할 수 있습니다. 복합 대입과 성분 대입은 텍셀을 읽어 고친 뒤 다시 씁니다. 2D 텍스처에 `uint3`인
  `img[id]`를 쓰면 코드 생성 오류이므로 `img[id.xy]`로 쓰세요.
- **`.size()`**: 밉 0의 크기입니다. 순서는 너비, 높이, 깊이입니다.
- 좌표가 이미지 안에 있는지는 검사하지 않습니다. 이미지 밖을 읽거나 쓰면 결과가 정의되지 않으므로 좌표를 미리 `clamp`로 자르세요.
- `texture2d`를 첨자로 읽거나 `rwtexture2d`에 `.load`를 쓰면 오류입니다. 2D의 `.sample`에 인자의 수나 샘플러를 잘못 주면 경고와 코드 생성 오류가 나옵니다.
- 2D에서는 좌표의 타입이 표와 달라도 진단이 없을 때가 있습니다. `.sample`에 픽셀 번호 `id.xy`를 주거나 `t[p]`에 실수를 주면 컴파일은 되지만 엉뚱한 위치를 가리킵니다. 좌표는 표에 적힌 타입으로
  바꿔서 주세요.

원소 타입 `T`에는 `float`, `int`, `uint`와 그 벡터를 씁니다. 다른 타입(`half`, `bool`, 행렬, 구조체)은 오류입니다. 16비트로 저장하려면 `texture2d<float, r16_float>`처럼 저장 형식을 적으세요.

### 저장 형식

두 번째 타입 인자로 이미지의 형식을 적을 수 있습니다. 형식을 적으면 컴파일러가 원소 타입이 맞는지 검사하고 매니페스트의 `format`에 남깁니다. 호스트는 그 형식의 이미지를 바인딩해야 합니다. 적지
않으면 호스트가 형식을 고릅니다.

| 원소 타입 | 형식 |
|---|---|
| `float` | `r32_float`, `r16_float`\*, `r16_unorm`\*, `r8_unorm`\* |
| `float2` | `rg32_float`\*, `rg16_float`\*, `rg8_unorm`\* |
| `float4` | `rgba32_float`, `rgba16_float`, `rgba8_unorm`, `rgba8_snorm`, `rgba16_unorm`\*, `rgba16_snorm`\*, `rgb10a2_unorm`\* |
| `uint` | `r32_uint`, `r16_uint`\*, `r8_uint`\* |

\* 표시한 형식과 형식을 적지 않은 `rwtexture2d`, `rwtexture3d`에는 장치의 기능이 더 필요합니다([한도](#한도)). 표에 없는 이름과, 원소 타입이 다른 형식은 오류입니다.

## 원자 연산

```yiri
struct Item {
    pos: float3,
    id: uint,
}

resource input: buffer<Item>;
resource kept: buffer<Item>;
resource counter: buffer<uint>;
resource nearest: buffer<uint>;

@kernel
@numthreads(64, 1, 1)
fn compact(@dispatch_id id: uint3) {
    if id.x >= input.len() { return; }
    let it = input[id.x];
    if it.pos.y < 0.0 { return; }

    let slot = atomic_add(counter[0u], 1u);
    if slot < kept.len() {
        kept[slot] = it;
    }
    atomic_min(nearest[it.id % nearest.len()], id.x);
}
```

| 함수 | 하는 일 |
|---|---|
| `atomic_add(buf[i], v: uint) -> uint` | `buf[i]`에 `v`를 더합니다 |
| `atomic_min(buf[i], v: uint) -> uint` | `buf[i]`와 `v` 가운데 작은 쪽을 그 원소에 넣습니다 |

둘 다 바꾸기 **전**의 값을 돌려줍니다. 첫 인자는 `buffer<uint>`의 원소를 호출 안에 직접 적은 것이어야 합니다. 구조체의 필드, 벡터의 성분, `buffer<int>`, 지역 배열, 텍스처는 받지 않습니다. 둘째
인자는 `uint`여야 하므로 `1`이 아니라 `1u`로 씁니다.

다른 원자 연산은 없습니다. 빼기는 `atomic_add(buf[i], 0u - n)`으로 합니다. 최댓값은 비트를 뒤집은 값으로 구합니다. `atomic_min(buf[i], ~v)`로 모으고, 읽을 때 `~buf[i]`로 되돌리세요.

원자 연산은 그 원소 하나만 보호합니다. 다른 메모리에 쓴 값이 언제 보이는지는 정하지 않습니다. 배리어와 그룹 공유 메모리가 없으므로, 한 디스패치 안에서 스레드끼리 값을 주고받는 방법은 원자 연산과
웨이브 함수뿐입니다. 한 스레드가 쓴 원소를 다른 스레드가 읽어야 하면 디스패치를 나누세요. 디스패치 사이의 배리어는 호스트가 넣습니다.

## divergence와 웨이브 함수

GPU는 여러 스레드를 묶어 한꺼번에 실행합니다. 그 묶음이 웨이브(Vulkan의 서브그룹)이고, 그 안의 스레드 하나가 레인입니다. 레인마다 다를 수 있는 값을 varying, 모두 같은 값을 uniform이라고 부릅니다.
varying인 조건에서 레인이 갈라지면 웨이브가 양쪽을 순서대로 실행하므로 느려집니다. 이것이 divergence입니다.

### `@uniform`

`let`에 `@uniform`을 붙이면 컴파일러가 초기화식을 보고, varying이면 경고합니다. 값과 컴파일러가 만드는 코드는 바뀌지 않습니다.

```yiri
resource lights: buffer<float4>;
resource tiles: buffer<uint>;

@kernel
@numthreads(64, 1, 1)
fn count_tiles(@dispatch_id id: uint3) {
    @uniform let n = lights.len();
    @uniform let count = (n + 63u) / 64u;
    tiles[id.x] = count;
}
```

| varying으로 보는 것 | uniform으로 보는 것 |
|---|---|
| 커널의 매개변수 전부(`@group_id`도) | 리터럴과 상수 |
| 리소스에서 읽은 값 전부(`constant<T>`와 `push<T>`의 필드도) | `.len()`과 `.size()` |
| ray query의 결과, `wave_lane()`, `wave_active_sum()` | uniform끼리 계산한 것 |
| varying이 하나라도 들어 있는 식, varying을 넘긴 함수 호출 | 커널이 아닌 함수의 매개변수 |

이것은 얕은 검사라서 `let`의 초기화식만 봅니다. 나중에 대입한 값, 갈라진 흐름 안에서 바뀐 값, 호출한 함수가 안에서 읽은 리소스, 구조체 생성자에 넘긴 인자, 지역 `const`를 거쳐 온 값은 보지
않습니다. 경고가 없다고 해서 uniform이라는 뜻은 아닙니다.

### 웨이브 함수

| 함수 | 값 |
|---|---|
| `wave_lane() -> uint` | 웨이브 안에서 이 레인의 번호 |
| `wave_active_sum(x: N) -> N` | 지금 함께 실행 중인 레인들의 `x`를 더한 값 |

`if` 안에서 호출하면 그 안에 들어온 레인만 더합니다. 웨이브의 폭과 스레드가 묶이는 방식은 GPU가 정하므로, 결과가 여기에 의존하지 않게 쓰세요.

## 스케줄

커널의 본문에는 광선 하나가 할 일만 적습니다. 그 일을 어떤 순서로 나눠 실행할지는 어노테이션이 정합니다.

| 어노테이션 | 스케줄 | 쓸 곳 |
|---|---|---|
| 없음 | megakernel. 커널 하나가 처음부터 끝까지 실행됩니다 | 광선을 한 번만 쏠 때, 셰이딩 비용이 낮을 때 |
| `@wavefront(sort: "none")` | 바운스마다 디스패치를 나눕니다 | 바운스마다 나누고 싶지만 정렬할 기준이 없을 때 |
| `@wavefront(sort: "material")` | 바운스마다 광선을 쏘고, 히트를 정렬 키로 모으고, 셰이딩합니다 | 재질마다 셰이딩 비용이 크게 다를 때 |

wavefront는 스테이지 사이에 광선의 상태를 메모리로 넘기므로 고정 비용이 있습니다. 셰이딩 비용이 낮으면 megakernel이 빠릅니다. 같은 소스를 `yiric --schedule megakernel`로 컴파일하면 `@wavefront`를 무시하므로 두
스케줄을 바로 비교할 수 있습니다.

```yiri
resource scene: accel;
resource origins: buffer<float4>;
resource radiance: buffer<float4>;
resource material_ids: buffer<uint>;

const MAX_BOUNCE = 4;

fn albedo(id: uint) -> float3 {
    let f = float(id % 8u) * 0.125;
    return float3(0.9 - f * 0.4, 0.8 - f * 0.3, 0.7 + f * 0.2);
}

@kernel
@numthreads(64, 1, 1)
@wavefront(sort: "material", sort_buckets: 8)
fn path_trace(@dispatch_id id: uint3) {
    let pos = origins[id.x].xyz;
    let dir = float3(0.0, 1.0, 0.0);
    let throughput = float3(1.0);
    let light = float3(0.0);

    for (let bounce = 0; bounce < MAX_BOUNCE; bounce += 1) {
        let q = ray_query();
        q.trace(scene, flags: 0u, mask: 0xFFu, ray_make(pos, 0.001, dir, 1000.0));
        while q.proceed() {
            if q.candidate_is_nonopaque_triangle() {
                q.commit_candidate();
            }
        }

        if q.committed() {
            let h = q.committed_hit();
            @sort_key let mat = material_ids[h.primitive];
            throughput *= albedo(mat);
            pos += dir * h.t;
            dir = normalize(dir + float3(0.01, 0.02, 0.03));
        } else {
            light += throughput * float3(0.5, 0.7, 1.0);
            break;
        }
    }

    radiance[id.x] = float4(light, 1.0);
}
```

### `@wavefront`의 인자

인자는 모두 이름을 붙여 적습니다. 이름이 없거나, 모르는 이름이거나, 같은 이름을 두 번 쓰거나, 표에 없는 값을 적으면 오류입니다(음수인 `capacity`만 경고가 나오고 무시됩니다). `@wavefront`만 적으면
모두 기본값입니다.

| 인자 | 값 | 기본값 | 뜻 |
|---|---|---|---|
| `sort` | `"none"` 또는 `"material"` | `"none"` | 셰이딩하기 전에 히트를 정렬할지 |
| `sort_buckets` | 1~1024 | 8 | 정렬 버킷의 수. `키 % sort_buckets`가 같은 히트끼리 모입니다. `sort: "none"`에는 쓰이지 않아 경고가 나옵니다 |
| `capacity` | 1 이상의 정수 | 광선 수 | 히트 큐에 들어가는 항목 수. 광선 수보다 작으면 `yiri::plan_kernel`이 거부합니다. `sort: "none"`에는 큐가 없어 경고가 나옵니다 |
| `queue` | 문자열 | `"hits"` | 매니페스트에 적히는 큐의 이름. 정렬과 상관없습니다 |

`sort_buckets`는 서로 다른 키의 수에 맞추세요. 키가 버킷보다 많으면 한 버킷에 여러 재질이 섞여 정렬의 이득이 줄어듭니다. 키가 1024종을 넘으면 1024를 쓰세요.

### 커널의 모양

컴파일러가 커널을 스테이지로 나누려면 본문이 다음 형태여야 합니다. 어기면 오류입니다.

1. `@numthreads`의 `y`와 `z`는 1입니다.
2. 커널 본문의 맨 바깥에 `trace`가 들어 있는 `for`나 `while`이 있습니다. 이것이 **바운스 루프**입니다. 그런 루프가 여러 개면 마지막 것만 스테이지로 나뉘고, 앞의 것은 첫 스테이지에서 통째로
   실행됩니다. `if`나 다른 루프 안에 있는 루프와 `do … while`은 바운스 루프가 될 수 없습니다.
3. 바운스를 시작하는 `trace`는 바운스 루프의 본문 맨 바깥에 하나만 있거나, `else`가 없는 `if` 하나의 안에 있습니다. 그 `if` 뒤에는 문장을 두지 않습니다. 이 `trace`는 커널에 직접 적습니다. 함수
   안에 있는 것은 해당하지 않습니다.
4. 그 `trace` 뒤에 같은 수준에서 처음 나오는 `if`는 `q.committed()`를 확인합니다. 그대로 써도 되고, `!`를 붙이거나, `&&`·`||`로 다른 조건과 합치거나, 변수에 담아 써도 됩니다. 그 앞에 `switch`를
   두지 않습니다. `sort: "none"`이면 `if`가 없어도 됩니다.
5. `sort: "material"`이면 히트 쪽의 첫 문장이 `let h = q.committed_hit();`이고 바로 다음이 `@sort_key let`입니다. `if !q.committed() { break; }`로 나간 다음에 히트 코드를 쓰는 형태는
   `sort: "none"`에서만 됩니다.

나머지는 자유롭습니다. 루프 앞뒤의 문장, 안쪽 루프와 `switch`, `continue`, `return`을 쓸 수 있습니다. 그림자 광선처럼 바운스 안에서 더 쏘는 광선은 함수에 넣거나 히트 쪽 안에 쓰세요.

**ray query는 스테이지를 넘지 못합니다.** 다음 위치에서 `q`를 읽으면 오류입니다. 히트는 `h`에 담아 둔 것을 쓰세요.

- 루프 앞에서 쏜 `q`를 루프 안이나 뒤에서
- 루프 안에서 쏜 `q`를 다음 바운스나 루프 뒤에서
- `sort: "material"`이면 정렬 키 앞에서 쏜 `q`를 `@sort_key` 다음에서

그 스테이지에서 `q`를 다시 쏘지만 쏘지 않고 읽는 경로도 있으면 오류 대신 경고가 나옵니다. `--schedule megakernel`에는 스테이지가 없으므로 같은 소스가 컴파일됩니다.

### 정렬 키

`@sort_key`는 `committed_hit()`를 받은 `let`의 바로 다음 `let`에 붙입니다. 타입은 `uint`여야 합니다. 무엇으로 모을지는 컴파일러가 짐작하지 않습니다. 셰이딩 코드가 갈라지는 기준을 쓰세요. 보통은
재질 번호입니다. `sort: "material"`인데 키가 없거나 `sort: "none"`인데 키가 있으면 오류입니다. `@wavefront`가 없는 커널에서는 아무 일도 하지 않아 경고가 나오지만, 위치와 타입은 똑같이 검사합니다.

### 바운스 수

wavefront의 스테이지는 바운스 루프의 조건을 검사하지 않습니다. 컴파일러가 반복 횟수를 세어 매니페스트의 `bounces`에 적고, 호스트가 그만큼 스테이지를 반복합니다. 그래서 횟수가 컴파일할 때 정해져야
합니다. 보통은 `for (let i = 0; i < N; i += 1)`로 씁니다. 컴파일러는 다음을 지키는 `for`의 횟수를 셀 수 있습니다.

- 시작 값, 조건, 증분에 `i`와 상수만 씁니다. 상수는 정수 리터럴, 모듈 상수, 그것들로 계산한 정수 식입니다. 식에는 연산자(`~`는 제외)와 `?:`, `min`, `max`, `int(…)`, `uint(…)`를 쓸 수 있습니다.
  실수, 다른 함수, 지역 변수는 쓸 수 없습니다.
- 조건에는 `<` `<=` `>` `>=` `!=`를, 증분에는 `i += K`, `i++`, `i -= K`, `i *= K` 같은 대입을 씁니다.
- `i`가 `int`면 `uint`인 수를 섞지 않습니다.
- 본문에서 `i`를 고치지 않습니다.

이때 `bounces`는 megakernel에서 그 루프가 반복되는 횟수와 같습니다. `S`에서 시작하는 `i < N; i += K`면 `(N - S) / K`를 올림한 값입니다.

다른 형태의 루프는 다음과 같이 처리합니다.

- 한계가 위에서 말한 상수가 아니면 오류입니다. 실행할 때 정해지는 `n`의 `i < n`, `while true`, 실행할 때 정해지는 `c`가 들어 있는 `i < 4 && c`가 그런 예입니다. 루프는 상수까지 반복하게 하고, 일찍
  끝내는 조건은 본문의 `break`로 쓰세요.
- 한계 `N`만 상수면 1씩 갈 때의 횟수를 `bounces`에 쓰고 경고합니다. `while i < 4`, 본문에서 `i`를 고치는 `for`, `int`인 `i`를 `uint`인 `4u`와 비교하는 `for`가 그런 예입니다. `i < N`이면 `N`,
  `i <= N`이면 `N + 1`, 내려가는 루프면 상수인 시작 값에서 `N`까지의 거리를 씁니다. megakernel이 반복하는 횟수와 다를 수 있습니다.
- 한 번도 반복되지 않는 루프(`i < 0`)는 wavefront에서도 본문을 실행하지 않습니다. `bounces`에는 1이 적히고 경고가 나옵니다.

### 바운스 루프에서 나가기

| 문장 | 뜻 |
|---|---|
| `break;` | 그 광선의 경로가 끝납니다. 남은 바운스를 건너뛰고 루프 뒤의 문장을 실행합니다 |
| `continue;` | 이번 바운스를 끝내고 다음 바운스로 갑니다 |
| `return;` | 그 광선의 일이 끝납니다. 루프 뒤의 문장도 실행하지 않습니다 |

megakernel에서와 뜻이 같습니다. `break`가 안쪽 루프나 `switch`에 있으면 그 문장만 나갑니다.

### 컴파일러가 만드는 스테이지

커널 `k`에서는 다음 스테이지가 나옵니다. 스테이지마다 엔트리와 셰이더 파일이 하나씩 있습니다. 디스패치 열은 그룹 수를 정하는 방법입니다. `rays`는 광선 수, `queue`는 큐에 들어 있는 히트 수에
맞추고, `single`은 그룹 하나만 실행합니다.

`sort: "none"`이면 스테이지가 3개입니다.

| 엔트리 | 디스패치 | 언제 | 하는 일 |
|---|---|---|---|
| `k_init` | `rays` | 처음 한 번 | 바운스 루프 앞의 문장 |
| `k_bounce` | `rays` | 바운스마다 | 바운스 루프의 본문 |
| `k_resolve` | `rays` | 끝에 한 번 | 바운스 루프 뒤의 문장 |

`sort: "material"`이면 9개이고, 바운스마다 가운데 7개를 순서대로 실행합니다.

| 엔트리 | 디스패치 | 언제 | 하는 일 |
|---|---|---|---|
| `k_init` | `rays` | 처음 한 번 | 바운스 루프 앞의 문장 |
| `k_queue_reset` | `single` | 바운스마다 | 큐를 비웁니다 |
| `k_generate` | `rays` | 바운스마다 | 본문의 처음부터 정렬 키까지. 미스한 광선은 여기서 본문을 끝내고, 히트는 큐에 넣습니다 |
| `k_prepare_dispatch` | `single` | 바운스마다 | 히트 수에 맞춰 간접 디스패치의 인자를 씁니다 |
| `k_sort_count` | `queue` | 바운스마다 | 버킷마다 히트를 셉니다 |
| `k_sort_offsets` | `single` | 바운스마다 | 버킷이 시작하는 위치를 구합니다 |
| `k_sort_scatter` | `queue` | 바운스마다 | 히트를 버킷 순서로 옮깁니다 |
| `k_shade` | `queue` | 바운스마다 | 정렬 키 다음부터 본문의 끝까지 |
| `k_resolve` | `rays` | 끝에 한 번 | 바운스 루프 뒤의 문장 |

스테이지가 쓰는 버퍼도 컴파일러가 선언하고, 실제 버퍼는 호스트가 [할당합니다](host-contract.md#컴파일러가-만든-버퍼). 이런 생성 버퍼는 사용자의 리소스 다음 번호를 받고 매니페스트에
`"generated": true`로 적힙니다. 사용자가 선언한 리소스의 번호는 바뀌지 않습니다.

| 버퍼 | 있는 곳 | 내용 |
|---|---|---|
| `yiri_k_state` | 둘 다 | 광선마다의 상태 |
| `yiri_k_header` | `sort: "material"` | 히트 수, 버킷마다의 개수와 시작 위치 |
| `yiri_k_items` `yiri_k_sorted` | `sort: "material"` | 히트 큐와 정렬한 큐 |
| `yiri_k_dispatch` | `sort: "material"` | 간접 디스패치의 인자 |

호스트가 버퍼를 할당하고 스테이지를 디스패치하는 방법은 [host-contract.md](host-contract.md)에 있습니다.

### 광선 상태를 작게 하기

광선 상태(`yiri_k_state`)에는 스테이지를 넘겨야 하는 값만 들어갑니다. 루프 앞에서 정하고 루프 안이나 뒤에서 읽는 변수, 한 바운스에서 다음 바운스로 이어지는 변수, `sort: "material"`이면 정렬 키
앞에서 정하고 뒤에서 읽는 변수입니다. 구조체는 필드마다 따로 봅니다. 크기는 매니페스트에서 `yiri_k_state`의 `stride`로 확인합니다. 바운스마다 읽고 쓰는 메모리이므로 작을수록 좋습니다.

- 상수와, `let idx = id.x;`처럼 `@dispatch_id`에서 정수 연산 몇 번으로 얻는 값은 상태에 넣지 않고 스테이지마다 다시 계산합니다. 실수 연산의 결과, 버퍼에서 읽은 값, `@dispatch_id`가 아닌 시스템
  값은 상태에 넣습니다.
- `constant<T>`와 `push<T>`의 필드는 루프 앞에서 변수에 담지 말고 쓰는 곳에서 바로 읽으세요. 변수에 담아 두면 광선마다 상태에 들어갑니다.
- `half`는 상태에 넣을 수 없습니다. 구조체의 필드인 `ray`와, 3성분 벡터·행렬·`ray`·`hit`의 배열도 마찬가지입니다. 모두 코드 생성 오류입니다. 변수 하나로 둔 `ray`는 넣을 수 있습니다.

### 두 스케줄의 차이

두 스케줄은 광선마다 같은 계산을 합니다. 다만 다음은 다릅니다.

- 드라이버가 곱셈과 덧셈을 합치는 위치가 달라서 실수의 마지막 자리가 다를 수 있습니다. 이를 막으려면 `--fp-contract off`를 쓰세요.
- 광선들이 실행되는 순서가 다릅니다. `atomic_add`가 돌려주는 값이나 다른 광선이 쓴 버퍼에 의존하는 커널은 결과가 달라집니다.
- 스테이지마다 다른 광선이 한 웨이브에 모이므로 `wave_lane`과 `wave_active_sum`의 값이 다릅니다.
- wavefront에서 `@dispatch_id`의 `y`와 `z`는 0입니다. 광선 수를 넘는 스레드는 컴파일러가 만든 코드가 거릅니다. megakernel에서는 커널이 직접 걸러야 합니다.

## 모듈과 임포트

함수, 구조체, 상수를 다른 파일에 두고 가져올 수 있습니다. 파일 하나가 모듈 하나입니다. 라이브러리를 `lighting.yiri`에 쓰고,

```yiri
// lighting.yiri
const PI = 3.14159265;

fn lambert(normal: float3, to_light: float3) -> float {
    return max(dot(normal, to_light), 0.0) / PI;
}
```

커널 파일에서 임포트합니다.

```yiri
import lighting;

resource normals: buffer<float4>;
resource shade: buffer<float>;

@kernel
@numthreads(64, 1, 1)
fn light_points(@dispatch_id id: uint3) {
    if id.x >= normals.len() { return; }
    shade[id.x] = lambert(normals[id.x].xyz, float3(0.0, 1.0, 0.0));
}
```

`import 이름;`은 `이름.yiri`를 찾습니다. 임포트하는 파일의 디렉터리를 먼저 보고, 다음으로 환경 변수 `YIRI_LIB`에 적은 디렉터리를 순서대로 봅니다. 디렉터리는 `;`나 `:`로 나누고, `C:\lib`처럼
드라이브 문자 뒤에 온 `:`는 구분 기호로 보지 않습니다. 라이브러리가 다시 임포트하는 파일은 그 라이브러리의 디렉터리부터 찾습니다. 경로나 문자열은 쓸 수 없습니다. 파일을 찾지 못하면 오류이고,
찾아본 디렉터리를 함께 알려 줍니다.

- 같은 파일을 여러 번 임포트해도 한 번만 읽습니다. 두 파일이 서로 임포트해도 됩니다.
- 가져온 이름은 모두 한곳에 모입니다. 라이브러리가 임포트한 것도 보입니다. 이름 공간이 없으므로 이름이 겹치면 오류입니다.
- 임포트되는 파일에는 `resource`와 `@kernel`을 둘 수 없습니다(오류). 리소스의 순서가 바인딩 번호를 정하기 때문에 주 파일에만 선언합니다.
- 라이브러리의 함수는 주 파일이 선언한 리소스를 이름으로 쓸 수 있습니다. 주 파일이 그 이름을 선언하지 않았으면 오류입니다. 단, 주 파일의 함수나 모듈 상수의 초기화식에서 호출로 이어지지 않는
  라이브러리 함수는 선언되지 않은 이름을 써도 됩니다. 그런 함수는 출력에서 빠집니다. 문법과 타입의 다른 잘못은 그런 함수에서도 오류입니다.

## 호스트 프로파일

yiri에는 CPU에서 실행되는 프로그램을 쓰는 부분이 따로 있습니다. 컴파일러 `yiric`이 이 부분으로 쓰여 있습니다. 커널을 쓸 때는 필요 없습니다.

```yiri
module hello;

fn fact(n: int) -> int {
    if n <= 1 { return 1; }
    return n * fact(n - 1);
}

fn main() -> int {
    let names: vec<string> = vec_new();
    names.push("yiri");
    let ages: map<int> = map_new();
    ages.set(names[0], fact(3));
    if ages.has("yiri") {
        print(names[0] + " " + int_to_str(ages.get("yiri")) + "\n");
    }
    return 0;
}
```

파일에 `module 이름;` 줄이 있으면 호스트 파일입니다. `@kernel`이 하나도 없고 `@host`가 붙은 함수나 `enum`이 있어도 호스트 파일입니다. **커널 파일에는 `module` 줄을 쓰지 마세요.** 쓰면 호스트
파일로 읽혀, 그 줄을 가리키는 ``the `module` line makes this a host file`` 오류가 나옵니다.

호스트 파일은 `yiric hello.yiri --target cpp -o out/hello`로 C++ 소스 하나가 됩니다. 이때는 타입을 검사하지 않으므로 `yiric hello.yiri --check`를 먼저 실행하세요. C++ 소스를 빌드하는 방법은
[cli.md](cli.md#호스트-프로파일)에 있습니다.

커널과 다른 점은 다음과 같습니다.

- `int`와 `uint`는 64비트 정수, `float`는 64비트 실수입니다. `string`이 있고, `+`로 잇고 `==`로 비교합니다. `s[i]`는 바이트입니다.
- `vec<T>`와 `map<T>`(키는 문자열)가 있습니다. 배열 `T[N]`, 벡터, 행렬, `half`, 리소스, 앞에 나온 내장 함수는 없습니다.
- 초기화식이 없는 `let`이 0으로 채워지지 않습니다. 수와 `bool`에는 초기화식을 적으세요. `string`, `vec`, `map`은 빈 채로 시작합니다.
- 재귀를 할 수 있습니다. 프로그램은 `fn main() -> int`에서 시작합니다.
- `enum`은 선언만 됩니다. 값을 쓰는 식이 없으므로 정수 `const`를 쓰세요.

| 받는 것 | 메서드 |
|---|---|
| `string` | `len()`, `byte(i)`, `slice(a, b)` |
| `vec<T>` | `len()`, `push(x)`, `clear()`, `v[i]` |
| `map<T>` | `has(k)`, `get(k)`, `set(k, x)`, `m[k]` |

| 함수 | 하는 일 |
|---|---|
| `print(s)` `eprint(s)` `fail(s)` | stdout에 씁니다 / stderr에 씁니다 / stderr에 쓰고 종료 코드 1로 끝냅니다 |
| `args() -> vec<string>` `env_get(name) -> string` | 명령줄 인자(0번은 프로그램의 이름), 환경 변수(없으면 빈 문자열) |
| `read_file(path) -> string` `write_file(path, data)` `try_write_file(path, data) -> bool` `file_exists(path) -> bool` `remove_file(path)` `make_dirs(path) -> bool` | 파일과 디렉터리. `read_file`과 `write_file`은 실패하면 프로그램을 끝냅니다. `try_write_file`은 끝내지 않고 거짓을 돌려줍니다 |
| `run_cmd(cmd) -> int` `run_argv(exe, args) -> int` | 다른 프로그램을 실행하고 종료 코드를 받습니다 |
| `int_to_str(v) -> string` `float_to_str(v) -> string` `parse_int(s) -> int` `parse_float(s) -> float` | 수와 문자열 사이의 변환 |
| `str_len(s) -> int` `str_byte(s, i) -> int` `str_slice(s, a, b) -> string` `str_eq(a, b) -> bool` `str_from_byte(c) -> string` `str_push(inout s, x)` | 문자열. `str_push`는 `s`의 끝에 `x`를 붙입니다 |
| `bytes_push_u32(inout b, w)` `bytes_u32_at(b, i) -> int` | 바이트 열로 쓰는 `string`에 32비트 정수를 붙이고 읽습니다 |
| `f32_round(x) -> float` `f32_bits(x) -> int` `f32_from_bits(b) -> float` `i32_wrap(x) -> int` `u32_wrap(x) -> int` | GPU의 32비트 계산을 흉내 냅니다 |
| `vec_new()` `map_new()` | 빈 `vec`와 `map` |

## 한도

| 항목 | 한도 |
|---|---|
| `push<T>` | 128바이트, 파일에 하나 |
| `sort_buckets` | 1024 |
| 배열의 길이 | 2147483647. 실제로는 GPU의 메모리와 드라이버가 먼저 막습니다 |
| `@numthreads` | 세 값의 곱이 32비트를 넘으면 오류입니다. 장치의 한도는 컴파일러가 검사하지 않습니다. Vulkan이 모든 장치에 보장하는 값은 축마다 128, 128, 64이고 곱해서 128입니다. D3D12는 `z`가 64까지, 곱해서 1024까지이고, 넘으면 `--target dxil`이 거부합니다 |
| 디스패치의 그룹 수 | 컴파일러가 검사하지 않습니다. D3D12의 한도와 Vulkan이 보장하는 값은 축마다 65535입니다 |

셰이더는 Vulkan 1.3용 SPIR-V 1.6과 셰이더 모델 6.5의 DXIL로 나옵니다. 다음을 쓰면 장치의 기능이 더 필요합니다.

| 쓰는 것 | Vulkan에서 필요한 것 |
|---|---|
| ray query | `VK_KHR_ray_query`의 `rayQuery` |
| `half` | `shaderFloat16`. `buffer<T>`에 두면 `storageBuffer16BitAccess`, `constant<T>`에 두면 `uniformAndStorageBuffer16BitAccess`도 |
| 형식을 적지 않은 `rwtexture2d`·`rwtexture3d`를 읽기 / 쓰기 | `shaderStorageImageReadWithoutFormat` / `shaderStorageImageWriteWithoutFormat` |
| [저장 형식](#저장-형식)에서 \* 표시한 것 | `shaderStorageImageExtendedFormats` |
| `wave_lane` / `wave_active_sum` | 컴퓨트 스테이지의 서브그룹 연산 basic / arithmetic |
| `@wavefront(sort: "material")` | 컴퓨트 스테이지의 서브그룹 연산 ballot |

D3D12에서 ray query를 쓰려면 레이 트레이싱 티어 1.1이 필요합니다.

## 정의되지 않는 것

다음은 컴파일러가 막지 않으므로 커널이 지켜야 합니다.

- 버퍼의 길이나 텍스처의 크기를 벗어난 읽기와 쓰기
- 여러 스레드가 원자 연산 없이 같은 버퍼 원소나 텍셀에 쓰거나, 한쪽이 쓰는 동안 다른 쪽이 읽는 것
- 정수를 0으로 나누기, 0으로 나눈 나머지, `-2147483648 / -1`, `-2147483648 % -1`
- 정수 범위를 벗어난 실수나 NaN을 정수로 바꾸기
- 내장 함수의 표에 적은 범위 밖의 인자(음수의 `sqrt`, 길이가 0인 벡터의 `normalize` …)
- 값을 돌려주는 함수가 `return` 없이 끝나기
- `committed()`가 거짓일 때 `committed_hit()`의 값
- `trace`를 거치지 않은 경로로 ray query를 읽기. `if` 안에서만 쏜 `q`를 그 뒤에서 읽는 것과, wavefront 커널에서 `may not be traced in the stage of` 경고가 나온 것이 여기에 해당합니다

반면 다음은 정의되어 있습니다. 정수가 넘치면 하위 32비트만 남습니다. 시프트의 양은 하위 5비트만 씁니다. 배열과 벡터의 첨자는 마지막 원소로 고정됩니다. 초기화식이 없는 `let`은 0입니다.

## 경고

컴파일은 되지만 그냥 두지 않는 편이 좋은 것들입니다. 문구는 핵심만 적었습니다.

| 경고 | 뜻과 할 일 |
|---|---|
| `` `@uniform` binding has a varying initializer `` | 레인마다 다를 수 있는 값입니다. `@uniform`을 떼거나 식을 고치세요 |
| `` `?:` has the type of its first arm `` | 실수인 둘째 값이 정수로 잘립니다. 첫째 값을 실수로 쓰세요 |
| `the value is converted to` | 적은 타입과 초기화식의 타입이 달라 값이 바뀝니다. 초기화식을 적은 타입으로 쓰세요 |
| `keeps the type` | 함수 안 `const`에 적은 타입이 무시되었습니다 |
| `type mismatch`, `undefined name`, `unknown type`, `is out of range`, `is negative` | 경고로 나오면 모듈 상수를 잘못 선언한 것입니다. 고치기 전에는 그 상수를 쓰지 마세요 |
| `does not fit`, `is too large for` | 리터럴이 그 타입의 범위를 넘어 다른 값이나 무한대가 됩니다. `u`를 붙이거나 값을 고치세요 |
| `can reach its end without a` | 값을 돌려주는 함수가 `return` 없이 끝날 수 있습니다. 그 결과는 정의되지 않으므로 끝에 `return`을 두세요 |
| ``changes a `const` `` | 상수의 필드나 성분을 바꾸고 있습니다. `let`을 쓰세요 |
| `recursion is not allowed in kernels` | 경고로 나오면 커널이 호출하지 않는 함수들의 재귀이거나, 컴파일러가 지운 호출입니다. 커널에서 닿으면 오류가 되므로 루프로 바꾸세요 |
| `is never called` | 함수의 이름이 타입의 생성자와 같습니다. 이름을 바꾸세요 |
| `has the name of the builtin type` | `ray`나 `hit`라는 구조체가 내장 타입 대신 쓰입니다 |
| `texels cannot be filtered` | 정수 텍스처에 `.sample`을 썼습니다. `.load`로 읽으세요 |
| `a kernel with this call does not compile`, `` write `tex.sample(smp, uv)` ``, ``a `let` cannot hold a resource`` | `.sample`이나 리소스를 잘못 썼습니다. 이어서 컴파일이 실패합니다 |
| ``is used before `trace` `` | 경고로 나오면 안쪽 블록에 있는 같은 이름의 ray query만 `trace` 한 것입니다 |
| `may not be traced in the stage of` | 다른 스테이지에서 쏜 ray query를 읽는 경로가 있습니다 |
| `cannot be counted` | `bounces`가 megakernel이 반복하는 횟수와 다를 수 있습니다 |
| `never runs` | 바운스 루프의 조건이 처음부터 거짓이라 본문이 실행되지 않습니다 |
| `capacity is ignored`, `must be positive`, `sort_buckets is ignored`, `does not choose sorting`, `` `@sort_key` is ignored `` | `@wavefront`의 인자가 뜻한 대로 쓰이지 않습니다 |
| `does nothing`, `is ignored on parameter`, `takes no arguments; the ones given here are ignored`, ``duplicate `@…` `` | 어노테이션이나 그 인자가 아무 일도 하지 않습니다. 문구가 알려 주는 위치로 옮기거나 지우세요 |
| `is an HLSL reserved word` | HLSL에서 다른 이름이 됩니다 |
| `unterminated`, `unknown escape`, `has no digits`, `has more than 64 bits` | 주석, 문자열, 수를 잘못 적었습니다 |

`--deny-warnings`를 주면 경고가 하나라도 있을 때 컴파일이 실패합니다([cli.md](cli.md)).

## 언어에 없는 것

- 레이 트레이싱 파이프라인(raygen, closest hit, miss 셰이더와 셰이더 테이블), 후보의 정보 읽기, 삼각형이 아닌 도형의 교차
- 래스터 파이프라인, 카메라, 창, 장면 같은 엔진의 개념
- 그룹 공유 메모리와 배리어
- 포인터와 참조(`inout` 말고), 재귀, 함수 오버로드, 제네릭, 매크로, 조건부 컴파일, 이름 공간
- 리소스의 배열과 바인드리스, 읽기만 하는 버퍼, 밉 단계 고르기, 큐브맵과 배열 텍스처
- 비트를 그대로 두고 타입만 바꾸기(`asuint`, `asfloat`), 16비트 실수 패킹(`f32tof16`)
- `bool`과 `half`의 벡터, 커널의 64비트 수
- 식 안의 대입과 `++`, 쉼표 연산자, `goto`, 이름 붙은 `break`
- 큐를 여러 개 쓰는 스케줄

HLSL과 GLSL에 있고 yiri에 없는 함수는 다음처럼 쓰세요.

| 없는 것 | 대신 |
|---|---|
| `step(e, x)` | `x >= e ? 1.0 : 0.0` |
| `smoothstep(a, b, x)` | `let t = saturate((x - a) / (b - a));`로 두고 `t * t * (3.0 - 2.0 * t)` |
| `round(x)` | `floor(x + 0.5)`. 정확히 가운데인 값은 올림합니다 |
| `trunc(x)` | `float(int(x))`. `int`의 범위 안에서만 맞습니다 |
| `fmod(x, y)` | `x % y` |
| `distance(a, b)` | `length(a - b)` |
| `mad(a, b, c)` | `a * b + c` |
| `rcp(x)` | `1.0 / x` |
| `any(v)` | `v.x != 0u \|\| v.y != 0u` |
| `all(v)` | `v.x != 0u && v.y != 0u` |
| `mul(m, v)` | 행마다 `dot` ([행렬](#행렬)) |
| `InterlockedMax` | 비트를 뒤집어 `atomic_min` ([원자 연산](#원자-연산)) |

GLSL과 이름이 다른 함수도 있습니다. `mix`는 `lerp`, `fract`는 `frac`, `inversesqrt`는 `rsqrt`, 인자가 두 개인 `atan`은 `atan2`입니다.

## 문법 요약

`{ }`는 0번 이상 반복하는 것, `[ ]`는 있어도 없어도 되는 것, `|`는 여러 개 가운데 하나를 뜻합니다. 따옴표 안은 그대로 적습니다.

```text
파일        = { 선언 }
선언        = "import" 이름 ";"
            | "resource" 이름 ":" 타입 ";"
            | "const" 이름 [ ":" 타입 ] "=" 식 ";"
            | "struct" 이름 "{" [ 필드 { "," 필드 } [ "," ] ] "}"
            | { 어노테이션 } "fn" 이름 "(" [ 매개변수 { "," 매개변수 } [ "," ] ] ")" [ "->" 타입 ] ( 블록 | ";" )
            | "module" 이름 ";"                                     (호스트 프로파일)
            | "enum" 이름 "{" [ 이름 { "," 이름 } [ "," ] ] "}"      (호스트 프로파일)
필드        = 이름 ":" 타입
매개변수    = { 어노테이션 } [ "inout" ] 이름 ":" 타입
어노테이션  = "@" 이름 [ "(" [ 인자값 { "," 인자값 } [ "," ] ] ")" ]
인자값      = [ 이름 ":" ] [ "-" ] 리터럴
타입        = 이름 [ "<" 타입 [ "," 타입 ] ">" ] [ "[" 정수 "]" ]

블록        = "{" { 문장 } "}"
문장        = { 어노테이션 } "let" 이름 [ ":" 타입 ] [ "=" 식 ] ";"
            | "const" 이름 [ ":" 타입 ] "=" 식 ";"
            | "if" 식 블록 [ "else" ( 블록 | if문 ) ]
            | "while" 식 블록
            | "do" 블록 "while" 식 ";"
            | "for" "(" let문 식 ";" 대입 ")" 블록
            | "switch" 식 "{" 분기 { 분기 } "}"
            | "break" ";" | "continue" ";" | "return" [ 식 ] ";"
            | 대입 ";" | 식 ";"
분기        = 라벨 { 라벨 } 문장 { 문장 }
라벨        = "case" 식 ":" | "default" ":"
대입        = 식 대입연산자 식 | 식 "++" | 식 "--" | "++" 식 | "--" 식

식          = 이항식 [ "?" 식 ":" 식 ]
이항식      = 단항식 { 이항연산자 단항식 }                            (우선순위는 위의 표)
단항식      = ( "-" | "!" | "~" ) 단항식 | 후위식
후위식      = 기본식 { "(" 인자들 ")" | "." 이름 [ "(" 인자들 ")" ] | "[" 식 "]" }
기본식      = 리터럴 | 이름 | "(" 식 ")" | 이름 "[" 정수 "]" "(" 인자들 ")"    (끝의 것은 배열 생성자)
인자들      = [ [ 이름 ":" ] 식 { "," [ 이름 ":" ] 식 } [ "," ] ]
```
