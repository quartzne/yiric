# 시작하기

yiri를 설치하고 커널 하나를 컴파일한 뒤, 함께 나온 매니페스트를 읽어 봅니다. 마지막에는 바운스가 있는 커널을 wavefront 스케줄로 바꿔 봅니다. HLSL이나
GLSL에서 ray query를 써 본 사람을 위한 문서입니다. 컴파일만 하므로 GPU는 없어도 됩니다.

## 1. 설치하기

설치할 프로그램은 컴파일러 `yiric`과 도구 `yiri`입니다. SPIR-V는 `yiric`이 직접 출력하므로 다른 셰이더 컴파일러가 필요 없습니다.

**Windows.** [릴리스 페이지](https://github.com/quartzne/yiric/releases)에서 `yiri-cli-v1-windows-x64-setup.exe`를 받아 실행하세요. 설치
프로그램에 서명이 없어서 처음 실행할 때 Windows가 경고를 표시합니다. "추가 정보"를 누른 다음 "실행"을 누르면 됩니다. 설치가 끝나면 새 터미널을 여세요.

**Linux.** 같은 페이지에서 `yiri-cli-v1-linux-x64.tar.gz`를 받아 압축을 풀고, 그 폴더에서 설치하세요. Ubuntu 22.04와, glibc 버전이 그와 같거나 더
높은(2.35 이상) 배포판에서 실행됩니다.

```bash
tar -xzf yiri-cli-v1-linux-x64.tar.gz
cd yiri-cli-v1-linux-x64
./yiri install
```

설치가 끝날 때 `yiri install`이 `. "$HOME/.yiri/env"` 한 줄을 출력합니다. 이 줄을 셸의 시작 파일(`~/.bashrc`나 `~/.zshrc`)에 넣고 새 터미널을 여세요.

**소스에서 빌드하기.** macOS(이 버전은 테스트하지 않았습니다)를 쓰거나 yiri를 직접 빌드하고 싶다면 C++20 컴파일러와 CMake 3.20 이상이 필요합니다.

```bash
git clone https://github.com/quartzne/yiric
cd yiric
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --target yiri
./build/yiri install
```

Windows에서는 PowerShell에서 실행하세요. `--target yiri`는 `yiric`과 `yiri`만 빌드하며, 몇 분이 걸립니다. `yiri install`은 둘을 사용자 폴더에 복사합니다.
Windows에서는 `PATH`에도 추가하므로 새 터미널을 열기만 하면 되고, macOS와 Linux에서는 시작 파일에 넣을 줄을 출력합니다. 설치하지 않고 따라 하려면
아래의 `yiric`과 `yiri`를 `./build/yiric`과 `./build/yiri`로 바꿔 쓰세요.

준비가 잘 되었는지 확인합니다.

```text
$ yiric --version
yiric v1 (language v1)
```

## 2. 첫 커널

설치했다면 아무 작업 디렉터리로 옮겨서 시작해도 됩니다.

```bash
yiri init hello
```

`hello/kernel.yiri`가 생깁니다.

```yiri
resource scene: accel;
resource origins: buffer<float4>;
resource visibility: buffer<uint>;

@kernel
@numthreads(64, 1, 1)
fn trace_visibility(@dispatch_id dtid: uint3) {
    let idx = dtid.x;
    let o = origins[idx];
    let r = ray_make(o.xyz, 0.001, float3(0.0, 1.0, 0.0), 1000.0);
    let q = ray_query();
    q.trace(scene, flags: 0u, mask: 0xFFu, r);
    while q.proceed() {
        if q.candidate_is_nonopaque_triangle() {
            q.commit_candidate();
        }
    }
    visibility[idx] = q.committed() ? 0u : 1u;
}
```

이 커널은 광선마다 `origins`에서 출발점을 읽어 위로 쏘고, 무언가에 맞으면 0을, 맞지 않으면 1을 씁니다.

- `resource`는 엔진이 바인딩해 줄 리소스입니다. 선언한 순서가 바인딩 번호가 되므로 `scene`이 0, `origins`가 1, `visibility`가 2입니다.
- `@kernel`이 붙은 함수가 엔트리입니다. `@numthreads`는 스레드 그룹의 크기이고, `@dispatch_id`는 HLSL의 `SV_DispatchThreadID`와 같습니다.
- `let`으로 선언한 변수는 나중에 값을 바꿀 수 있습니다. 타입을 쓰지 않으면 초깃값의 타입이 됩니다.
- `ray_query()`부터 `while` 루프까지는 ray query를 쓸 때 정해진 형식입니다. 불투명한 삼각형은 GPU가 알아서 받아들이고, 불투명하지 않은 삼각형을
  받아들일지는 루프의 본문이 정합니다. 이 커널은 모두 받아들입니다.

## 3. 검사하고 컴파일하기

```bash
yiric hello/kernel.yiri --check
```

문제가 없으면 아무것도 출력하지 않습니다. 마지막 문장의 `visibility`를 `visibilty`로 잘못 썼다면 이렇게 나옵니다.

```text
hello/kernel.yiri:18:5: error: undefined name `visibilty`
yiric: 1 error(s), 0 warning(s)
```

이제 컴파일합니다. `-o`에는 출력 파일 이름의 앞부분을 줍니다. `out` 디렉터리는 없으면 만듭니다.

```bash
yiric hello/kernel.yiri -o out/hello
```

| 파일 | 내용 |
|---|---|
| `out/hello.trace_visibility.spv` | 엔트리 `trace_visibility`의 SPIR-V |
| `out/hello.yiri.json` | 매니페스트 |

D3D12에서 쓸 DXIL은 `--target dxil`을 더하면 나옵니다. 이때는 `dxc`가 있어야 합니다. `yiri doctor`는 DXIL까지 컴파일되는지 실제로 해 보고, 안 되면
무엇을 설치해야 하는지 알려 줍니다.

## 4. 매니페스트 읽기

매니페스트는 엔진이 이 커널을 실행하는 데 필요한 것을 담은 JSON입니다.

```json
{
  "schema": 1,
  "kernels": [
    {
      "name": "trace_visibility",
      "schedule": "megakernel",
      "numthreads": [64, 1, 1],
      "stages": [
        { "entry": "trace_visibility", "dispatch": "rays", "per_bounce": false }
      ],
      "bindings": [
        { "slot": 0, "name": "scene", "kind": "accel", "generated": false },
        { "slot": 1, "name": "origins", "kind": "buffer", "stride": 16, "generated": false },
        { "slot": 2, "name": "visibility", "kind": "buffer", "stride": 4, "generated": false }
      ]
    }
  ]
}
```

- `bindings`는 바인딩할 리소스입니다. `slot`은 Vulkan에서 디스크립터 세트 0의 binding 번호입니다. `stride`는 원소 하나의 바이트 수이므로, 광선이
  N개이면 `origins`는 16 × N바이트, `visibility`는 4 × N바이트를 할당합니다.
- `stages`는 디스패치할 엔트리입니다. `dispatch`가 `rays`이면 그룹 수는 광선 수를 `numthreads`의 첫 값으로 나누어 올린 것입니다. 광선이
  1,048,576개이면 16,384그룹입니다.

`yiri plan`은 이 계산을 대신해 줍니다.

```text
$ yiri plan out/hello.yiri.json --rays 1048576
kernel trace_visibility schedule megakernel
required scene origins visibility
sequence trace_visibility
```

`required`는 엔진이 채울 이름이고 `sequence`는 디스패치 순서입니다. 스테이지가 하나뿐이라 아직은 볼 것이 적습니다.

## 5. 바운스가 있는 커널

다음을 `path.yiri`로 저장합니다. 경로 하나를 최대 네 번 튕기며 따라가는 커널입니다.

```yiri
resource scene: accel;
resource origins: buffer<float4>;
resource material_ids: buffer<uint>;
resource albedo: buffer<float4>;
resource radiance: buffer<float4>;

const MAX_BOUNCE = 4;

fn sky(dir: float3) -> float3 {
    let t = saturate(dir.y * 0.5 + 0.5);
    return lerp(float3(1.0, 1.0, 1.0), float3(0.5, 0.7, 1.0), t);
}

@kernel
@numthreads(64, 1, 1)
fn path_trace(@dispatch_id dtid: uint3) {
    let pos = origins[dtid.x].xyz;
    let dir = float3(0.0, 1.0, 0.0);
    let throughput = float3(1.0, 1.0, 1.0);
    let light = float3(0.0, 0.0, 0.0);

    for (let bounce = 0; bounce < MAX_BOUNCE; bounce += 1) {
        let q = ray_query();
        q.trace(scene, flags: 0u, mask: 0xFFu, ray_make(pos, 0.001, dir, 1000.0));
        while q.proceed() {
            if q.candidate_is_nonopaque_triangle() {
                q.commit_candidate();
            }
        }

        if !q.committed() {
            light = throughput * sky(dir);
            break;
        } else {
            let h = q.committed_hit();
            let mat = material_ids[h.primitive];
            throughput *= albedo[mat].xyz;
            pos += dir * h.t;
            dir = normalize(dir + float3(0.01, 0.02, 0.03));
        }
    }

    radiance[dtid.x] = float4(light, 1.0);
}
```

`dir`을 바꾸는 줄에는 예제를 짧게 하려고 아무 식이나 써 두었습니다. 실제 커널이라면 법선과 난수로 다음 방향을 고릅니다.

```text
$ yiric path.yiri -o out/path
yiric: wrote out/path.path_trace.spv
```

셰이더가 하나 나왔습니다. 스레드 하나가 바운스 루프를 끝까지 실행하는 이런 커널을 megakernel이라고 합니다. GPU는 여러 스레드를 묶어 같은 명령을
실행합니다. 그래서 함께 묶인 광선들이 서로 다른 재질에 맞거나 각각 다른 때에 끝나면, 가장 오래 걸리는 광선을 나머지가 기다립니다.

## 6. 바운스마다 나누기

`@numthreads` 아래에 한 줄을 더합니다. 본문은 그대로입니다.

```yiri
// ...
@kernel
@numthreads(64, 1, 1)
@wavefront(sort: "none")
fn path_trace(@dispatch_id dtid: uint3) {
    // ...
}
```

```text
$ yiric path.yiri -o out/path
yiric: wrote out/path.path_trace_init.spv
yiric: wrote out/path.path_trace_bounce.spv
yiric: wrote out/path.path_trace_resolve.spv
$ yiri plan out/path.yiri.json --rays 1048576
kernel path_trace schedule wavefront
required scene origins material_ids albedo radiance
generated yiri_path_trace_state slot 5 bytes 37748736
generated yiri_path_trace_state1 slot 6 bytes 12582912
generated yiri_path_trace_alive slot 7 bytes 4194304
sequence path_trace_init path_trace_bounce path_trace_bounce path_trace_bounce path_trace_bounce path_trace_resolve
```

컴파일러가 커널을 스테이지 3개로 나누었습니다. `init`은 루프의 앞, `bounce`는 루프의 한 번 반복, `resolve`는 루프의 뒤입니다. 매니페스트의 `bounces`가
4이므로 `bounce`를 네 번 디스패치합니다.

`pos`, `dir`, `throughput`, `light`처럼 뒤의 스테이지에서 쓰이는 값은 메모리에 저장되어 넘어갑니다. 컴파일러는 이 값을 담을 버퍼를 3개 만들었습니다.
스테이지에서 함께 쓰이는 값은 같은 버퍼에 있습니다. 매니페스트에는 이런 버퍼에 `"generated": true`가 붙습니다. 호스트는 적힌 크기로 버퍼를 만들어
각각의 슬롯에, 여기서는 5, 6, 7번에 바인딩하기만 하면 됩니다. 안에 무엇이 들어 있는지는 몰라도 됩니다. 버퍼의 이름이나 개수에 의존하지도 마세요.
커널이나 버전에 따라 다를 수 있습니다.

횟수가 매니페스트에 들어가므로 바운스 루프는 몇 번 반복되는지 셀 수 있어야 합니다. `for (let i = 0; i < N; i += 1)`처럼 쓰고, `N`은 숫자나 모듈
`const`로 둡니다. 실행할 때 정해지는 값이면 오류입니다. 더 일찍 끝내려면 본문에서 `break`를 쓰세요.

## 7. 재질로 정렬하기

이번에는 두 군데를 바꿉니다. `sort`를 `"material"`로 하고, 맞은 곳의 재질 번호에 `@sort_key`를 붙입니다.

```yiri
// ...
@kernel
@numthreads(64, 1, 1)
@wavefront(sort: "material")
fn path_trace(@dispatch_id dtid: uint3) {
    // ...
            let h = q.committed_hit();
            @sort_key let mat = material_ids[h.primitive];
    // ...
}
```

다시 컴파일하면 스테이지가 9개가 됩니다. 이름은 `yiri list out/path.yiri.json`으로 볼 수 있습니다. `init`은 처음에 한 번 실행되고, 큐를 비우는
`queue_reset`도 이때 함께 실행됩니다. `resolve`는 끝에 한 번 실행됩니다. 그 사이에 바운스마다 하는 일은 이렇습니다.

1. `generate`가 광선을 쏘아 맞은 것을 큐에 넣고, `@sort_key`의 값마다 개수를 셉니다.
2. `prepare_dispatch`가 큐에 들어 있는 개수로 다음 두 스테이지의 그룹 수를 정합니다.
3. `sort_scatter`가 큐를 `@sort_key`의 값으로 정렬합니다.
4. `shade`가 정렬된 순서로 셰이딩합니다. 그래서 함께 묶인 스레드가 대체로 같은 재질을 처리합니다.

나머지 두 스테이지 `sort_count`와 `sort_offsets`는 이 커널에서 할 일이 없습니다. 매니페스트에 `"rounds": 0`으로 적혀 있어서 `yiri plan`의 순서에도
나오지 않습니다. 광선마다 저장하는 값이 많은 커널에서는 이 두 스테이지가 정렬의 일부를 맡습니다.

`yiri plan`의 `sequence`에서 `(indirect)`가 붙은 스테이지는 2번이 정한 그룹 수로 실행되는 간접 디스패치입니다. 큐, 정렬 결과, 간접 인자 버퍼도 모두
`generated` 줄에 크기와 함께 나옵니다.

정렬에는 키를 버킷 수로 나눈 나머지를 씁니다. 버킷은 기본으로 8개입니다. 재질이 더 많으면 `@wavefront(sort: "material", sort_buckets: 64)`처럼 재질 수에 맞추세요. 1024개까지, `--target dxil`에서는 255개까지
쓸 수 있습니다.

## 8. 어느 스케줄을 쓸까

어느 쪽이 빠른지는 커널과 장면에 달려 있으므로 측정해 보고 고르세요. `@wavefront`가 있는 소스도 옵션 하나로 megakernel이 됩니다.

```bash
yiric path.yiri -o out/path
yiric path.yiri --schedule megakernel -o out/path_mega
```

`out/path_mega`의 셰이더는 `@wavefront`를 쓰기 전의 소스를 컴파일한 것과 같습니다. 처음 고를 때는 다음을 참고하세요.

- 광선이 맞은 뒤에 할 일이 적은 커널은 megakernel이 빠릅니다. 스테이지를 나누면 상태를 저장하고 읽는 비용이 듭니다.
- 재질마다 셰이딩 비용이 크게 다르고 그 비용이 높으면 `sort: "material"`이 빨라집니다. 어디서부터 빨라졌는지는 README의 [측정 결과](../../README.ko.md#측정-결과)에 있습니다.
- `sort: "none"`은 큐와 정렬 없이 나누기만 합니다. 이 저장소에서는 셰이딩이 가벼운 커널 하나로만 측정했고, 거기서는 megakernel보다 느렸습니다.

## 다음에 읽을 것

- [예제](../../examples/README.ko.md): 기능을 하나씩 보여 주는 작은 커널들
- [언어 명세](language.md): 문법, 타입, 내장 함수, 스케줄의 규칙
- [호스트 계약](host-contract.md): 매니페스트를 읽어 Vulkan이나 D3D12로 실행하는 방법
- [명령줄 도구](cli.md): `yiric`과 `yiri`의 모든 옵션
- [VS Code 확장](../../tools/vscode-yiri/README.ko.md): 문법 강조와, 저장할 때 나오는 진단
