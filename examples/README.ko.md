# 예제

작은 커널 12개입니다. 뒤의 예제는 앞에서 배운 것을 쓰므로 아래 순서대로 읽으면 됩니다. 문법을 찾아볼 때는 [언어 명세](../docs/ko/language.md)를,
컴파일한 결과를 엔진에 넣을 때는 [호스트 계약](../docs/ko/host-contract.md)을 보세요.

## 컴파일

저장소를 빌드했다면 `yiric`은 `build/` 바로 아래에 있습니다. PowerShell에서도 같은 명령을 그대로 쓸 수 있습니다.

```bash
./build/yiric examples/visibility.yiri -o out/visibility
```

`out/visibility.trace_visibility.spv`와 `out/visibility.yiri.json`이 생깁니다. 앞의 것은 커널 `trace_visibility`의 SPIR-V이고, 뒤의 것은 호스트가 읽을
매니페스트입니다. `out/`이 없으면 만듭니다. 예제 12개는 모두 경고 없이 `--target spirv`와 `--target dxil`로 컴파일됩니다. `--target dxil`에는 dxc가
필요합니다.

같은 커널을 다른 형태로 볼 수도 있습니다.

```bash
./build/yiric examples/visibility.yiri --check
./build/yiric examples/visibility.yiri --emit-spvasm -o out/visibility
./build/yiric examples/visibility.yiri --target hlsl --emit-hlsl -o out/visibility
```

`--check`는 검사만 하고 파일을 쓰지 않습니다. `--emit-spvasm`은 SPIR-V 어셈블리를, `--emit-hlsl`은 HLSL을 표준 출력에도 출력합니다.

## 읽는 순서

| | 파일 | 배우는 것 |
|---:|---|---|
| 1 | [visibility.yiri](visibility.yiri) | 커널의 모양, 리소스, 광선 하나 |
| 2 | [closest-hit.yiri](closest-hit.yiri) | 히트에서 읽을 수 있는 값 |
| 3 | [hitscan.yiri](hitscan.yiri) | 호스트가 주는 원점과 방향 |
| 4 | [structs.yiri](structs.yiri) | 구조체와 함수 |
| 5 | [view-primary.yiri](view-primary.yiri) | 카메라 상수, 출력 텍스처, 화면 크기 디스패치 |
| 6 | [megakernel-path.yiri](megakernel-path.yiri) | 바운스 루프 |
| 7 | [wavefront-fused.yiri](wavefront-fused.yiri) | 스케줄을 바꾸는 한 줄 |
| 8 | [wavefront-sort.yiri](wavefront-sort.yiri) | 광선 정렬과 정렬 키 |
| 9 | [sample-texture.yiri](sample-texture.yiri) | 텍스처, 샘플러, 광선 없는 커널 |
| 10 | [arrays.yiri](arrays.yiri) | 고정 크기 배열과 상수 표 |
| 11 | [uniform.yiri](uniform.yiri) | `@uniform` 검사 |
| 12 | [wave.yiri](wave.yiri) | 웨이브 함수 |

## 광선 쏘기

### visibility.yiri

점마다 위쪽으로 그림자 광선을 하나 쏘아, 막히면 0을, 아니면 1을 씁니다. 커널이 받는 것은 파일의 위쪽에 있는 `resource` 3개가 전부입니다. 선언한 순서가
바인딩 번호가 되므로 `scene`이 0, `origins`가 1, `visibility`가 2입니다. `@kernel`이 붙은 함수가 엔트리이고, `@numthreads(64, 1, 1)`은 스레드 그룹의
크기, `@dispatch_id`는 스레드의 번호입니다.

광선을 쏘는 예제에서는 이 부분이 모두 같은 모양입니다.

```yiri
// ...
let q = ray_query();
q.trace(scene, flags: 0u, mask: 0xFFu, r);
while q.proceed() {
    if q.candidate_is_nonopaque_triangle() {
        q.commit_candidate();
    }
}
```

`q.trace`가 광선을 정하고 `q.proceed`가 가속 구조를 따라갑니다. 불투명한 삼각형은 장치가 알아서 히트로 삼습니다. 커널이 정해야 하는 후보가 나왔을 때만
`q.proceed`가 `true`를 돌려주며, 이 루프는 불투명하지 않은 삼각형도 모두 히트로 삼습니다. 루프가 끝나면 `q.committed()`가 가장 가까운 히트가 있는지
알려 줍니다.

[visibility.yiri.json](visibility.yiri.json)은 이 커널을 컴파일하면 나오는 매니페스트입니다.

### closest-hit.yiri

`q.committed_hit()`이 돌려주는 값을 버퍼에 씁니다. 필드는 거리 `t`, 삼각형 번호 `primitive`, 인스턴스 번호 `instance`, 무게중심 좌표 `bary`입니다.
정수를 `float4`에 담으려고 `float(h.primitive)`로 바꿉니다. 빗나간 광선은 `t` 위치에 -1을 씁니다.

### hitscan.yiri

원점뿐 아니라 방향도 버퍼로 받습니다. 게임 코드가 만든 광선 묶음을 GPU에서 한꺼번에 판정하는 형태입니다. 결과는 거리, 인스턴스 번호, 삼각형
번호입니다.

### structs.yiri

셰이딩을 함수로 뺍니다. `struct Surface`를 선언하고 `Surface(tint, 0.25)`처럼 필드 순서대로 값을 주어 만듭니다. `surface_for`는 구조체를 돌려주고
`schlick`은 스칼라를 받아 돌려줍니다. `let`으로 만든 변수는 다시 대입할 수 있어서, `color`는 빗나갔을 때의 색으로 시작하고 맞았을 때만 바뀝니다.

## 화면에 그리기

### view-primary.yiri

카메라에서 픽셀마다 광선을 쏘고, 맞은 곳에서 해를 향해 그림자 광선을 한 번 더 쏩니다.

- 카메라는 `constant<CameraParams>`로 받습니다. `params`에는 너비, 높이, 세로 시야각 절반의 탄젠트가 들어 있습니다. 매니페스트의 `stride`는 이 블록의
  크기인 80바이트입니다.
- 결과는 `rwtexture2d<float4>`에 `radiance[pix] = …`로 씁니다. `pix`는 `uint2`입니다.
- `@numthreads(8, 8, 1)`이므로 매니페스트의 `dispatch`가 `extent`가 됩니다. 호스트는 광선 수 대신 너비와 높이로 그룹 수를 정합니다. 화면이 8의 배수가
  아니면 바깥쪽 스레드가 생기므로, 커널은 맨 앞에서 `dtid`를 크기와 비교해 바깥이면 바로 반환합니다.

Vulkan과 ray query를 지원하는 장치가 있으면 이 커널로 Sponza를 그려 볼 수 있습니다. Vulkan SDK가 있는 곳에서 `yiri_bench`를 빌드한 뒤
`scripts/view-sponza.sh`(Windows는 `scripts/view-sponza.ps1`)를 실행하면 `build/bench/view_primary.bmp`가 나옵니다. 처음 실행할 때 `curl`로 장면
파일을 내려받습니다.

## 같은 알고리즘, 다른 스케줄

6번부터 8번까지는 본문이 같은 경로 추적기입니다. 커널 본문에는 광선 하나가 하는 일만 쓰고, GPU에서 어떻게 나누어 실행할지는 어노테이션이 정합니다.

### megakernel-path.yiri

바운스 루프가 광선을 최대 네 번 쏩니다. 빗나가면 하늘색을 더하고 `break`로 끝냅니다. 맞으면 `throughput`에 표면의 색을 곱하고 다음 광선의 원점과
방향을 정합니다. 어노테이션이 없으므로 루프 전체가 셰이더 하나입니다.

### wavefront-fused.yiri

커널에 한 줄을 더합니다.

```yiri
// ...
@wavefront(queue: "hits", sort: "none")
```

컴파일러가 커널을 `init`, `bounce`, `resolve` 스테이지 3개로 나눕니다. `bounce`가 한 바운스의 광선과 셰이딩을 맡고, 호스트가 이것을 네 번
디스패치합니다. 다음 스테이지에서 쓰이는 값은 컴파일러가 만든 버퍼에 담겨 넘어갑니다.

### wavefront-sort.yiri

정렬을 켜고 무엇으로 정렬할지 지정합니다.

```yiri
// ...
@wavefront(queue: "hits", sort: "material")
// ...
let h = q.committed_hit();
@sort_key let mat = material_ids[h.primitive];
```

스테이지가 9개로 늘어납니다. 바운스마다 광선을 쏘아 맞은 것만 큐에 넣고, `mat`으로 정렬한 다음 셰이딩합니다. 같은 재질의 히트가 붙어 있게 되어 한
웨이브(Vulkan의 서브그룹)의 스레드들이 대체로 같은 코드를 실행합니다. `@sort_key`는 `committed_hit()` 바로 다음 `let`에 붙이고, 그 값은 `uint`여야
합니다.

정렬 버킷은 기본 8개이고 키를 버킷 수로 나눈 나머지로 고릅니다. 재질이 더 많으면 `sort_buckets: 32`처럼 수를 지정하세요. 한도는 1024이고, `--target dxil`에서는 255입니다.

| | megakernel-path | wavefront-fused | wavefront-sort |
|---|---|---|---|
| 스테이지 | 1 | 3 | 9 |
| 한 프레임의 디스패치 | 1 | 6 | 19 |
| 컴파일러가 만든 버퍼 | 없음 | 광선 상태 | 광선 상태, 큐 2개, 큐 헤더, 간접 인자 |

wavefront-sort는 한 바운스에 디스패치를 4번 합니다. 바운스에 속한 나머지 스테이지 3개는 이 커널에서 할 일이 거의 없거나 전혀 없으며, 언제 빼도
되는지는 매니페스트가 호스트에 알려 줍니다.

어느 쪽이 빠른지는 셰이딩의 비용과 장면에 달려 있습니다. 측정한 장치(AMD RX 9070 XT)에서는 셰이딩이 이 예제처럼 가벼우면 megakernel이 빨랐고, 재질마다
비용이 크게 다르면 정렬한 쪽이 빨랐습니다. 측정값은 [README](../README.ko.md)에 있습니다. 소스를 고치지 않고 두 스케줄을 비교하려면 `@wavefront`를
무시하는 `--schedule megakernel`을 쓰세요.

```bash
./build/yiric examples/wavefront-sort.yiri -o out/wf
./build/yiric examples/wavefront-sort.yiri --schedule megakernel -o out/wf_mega
./build/yiri list out/wf.yiri.json
./build/yiri plan out/wf.yiri.json --rays 2073600
```

`list`는 스테이지를, `plan`은 할당할 바이트와 디스패치 순서를 출력합니다. 이 절의 세 커널을 `--schedule megakernel`로 컴파일하면 바이트까지 같은
SPIR-V가 나옵니다.

## 그 밖의 언어 기능

### sample-texture.yiri

광선도 가속 구조도 없는 컴퓨트 커널입니다. `texture2d<float4>`를 `sampler`로 읽어 8×8 `rwtexture2d<float4>`에 씁니다. 본문이 한 번만 실행되는 `for`와 그 안의 `continue`는 문법을 보여 주려고 넣은 것입니다.

### arrays.yiri

가로 5탭 흐림 필터입니다. 가중치는 모듈 상수 `B3`에 표로 두고, 읽은 탭은 지역 배열 `taps`에 담습니다. 배열과 벡터의 첨자에 변수를 쓸 수 있고, 범위를
넘은 첨자는 마지막 원소를 가리킵니다. 상수 첨자가 범위를 넘으면 컴파일 오류입니다.

텍스처 좌표는 자동으로 잘리지 않습니다. 그래서 `src.size()`로 이미지의 크기를 얻고 좌표를 `clamp`로 자릅니다. 왼쪽과 오른쪽 끝에서는 맨 끝 텍셀을 반복해 읽습니다. 이미지 밖의 스레드는 커널의 맨 앞에서 반환합니다.

### uniform.yiri

`@uniform`은 그 값이 모든 스레드에서 같다고 밝히는 표시입니다. 다르면 컴파일러가 경고합니다. 예제의 `64u`를 `dtid.y + 64u`로 바꾸면
``warning: `@uniform` binding has a varying initializer``가 나옵니다.

### wave.yiri

`wave_lane()`은 웨이브 안에서의 번호, `wave_active_sum(1u)`은 같은 웨이브에서 지금 함께 실행되는 스레드의 수입니다. 웨이브의 크기는 장치가 정하므로
결과도 장치마다 다릅니다.

## 벤치마크 커널

`bench/kernels/`에는 `yiri_bench`가 측정하는 커널이 있습니다. `path_trace_wavefront.yiri`는 `wavefront-sort.yiri`와, `path_trace_nosort.yiri`는
`wavefront-fused.yiri`와 같은 계산을 합니다. `path_trace_heavy.yiri`는 재질마다 셰이딩 비용이 다르고, 그 비용을 호스트가 버퍼로 조절합니다.
