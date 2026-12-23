[English](README.md) | 한국어 | [日本語](README.ja.md)

# yiri로 그린 수영장

![타일을 붙인 수영장에 유리 구, 금색 구, 주황색 구가 반쯤 물에 잠겨 있고, 가장자리에는 흰 구와 물이 담긴 유리잔이 있는 그림](../../docs/assets/render.png)

`yiri_render`는 작은 경로 추적기입니다. 커널은 [`pool.yiri`](pool.yiri)이고, 이를 감싼 C++ 프로그램이 장면과 가속 구조를 만든 뒤 Vulkan에서 커널을
실행해 PNG 파일을 저장합니다. 설치한 `yiri::runtime_vk` 라이브러리를 쓰는 호스트의 예제이기도 합니다. 장면은 프로그램이 직접 만들기 때문에 내려받을
파일이 없습니다.

Vulkan 1.3과 `VK_KHR_ray_query`를 지원하는 GPU와 드라이버가 필요합니다. 빌드하려면 C++20 컴파일러, CMake 3.20 이상, Vulkan SDK가 있어야 합니다.

## 빌드와 실행

이 저장소에서는 이렇게 합니다.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --target yiri_render
./build/yiri_render --samples 4096 -o pool.png
```

설치한 패키지로 별도의 프로젝트처럼 빌드할 수도 있습니다. 처음 세 명령은 yiri를 빌드하고 설치합니다.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
cmake --install build --config Release --prefix "$PWD/inst"
cmake -S samples/render -B build-render -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$PWD/inst"
cmake --build build-render --config Release
```

프로그램은 Visual Studio에서는 `build-render/Release`에, 그 밖에는 `build-render`에 만들어집니다. 컴파일한 커널을 빌드 디렉터리에서 읽으므로 그
디렉터리를 지우지 마세요.

| 옵션 | 의미 |
|---|---|
| `--size WxH` | 그림의 크기. 기본값은 `1280x720`입니다 |
| `--samples N` | 픽셀마다 추적하는 경로의 수. 기본값은 256입니다 |
| `--schedule NAME` | `megakernel`(기본값), `wavefront`, `both` 중 하나. `both`는 그림을 두 번 그려 결과가 비트 단위로 같은지 비교합니다 |
| `--furnace` | 검사용으로, 온통 하얀 세계에서 같은 형태를 그립니다. 유리 속 경로가 바운스 한도에 걸리는 곳을 빼면 그림 전체가 고른 회색이고, `light` 줄의 두 수를 더하면 1이 되어야 합니다 |
| `-o FILE` | PNG 파일의 이름. 기본값은 `render.png`입니다 |

위 그림은 `--samples 65536`으로 그렸고, AMD Radeon RX 9070 XT에서 2분쯤 걸렸습니다. 샘플을 네 배로 늘릴 때마다 노이즈가 절반으로
줄어듭니다.

![그림의 같은 부분을 픽셀마다 샘플 1, 16, 256, 4096개로 그린 결과](../../docs/assets/render-samples.png)

## 두 스케줄

CMake는 `pool.yiri`를 두 번 컴파일합니다. 한 번은 `--schedule megakernel`로, 한 번은 `@wavefront` 어노테이션대로 컴파일합니다. 아래는 드라이버
32.0.32031.5009를 쓰는 AMD Radeon RX 9070 XT에서 측정한 샘플당 GPU 시간의 중앙값입니다.

| 크기 | megakernel (ms) | wavefront (ms) |
|---|---:|---:|
| 1280×720 | 1.47 | 5.21 |
| 1920×1080 | 3.17 | 12.66 |

여기서는 megakernel이 3.5~4배 빠릅니다. 이 장면은 셰이딩이 가벼운데, wavefront 스케줄은 모든 광선의 상태를 저장하고, 24번의 바운스 하나하나에
디스패치를 7번씩 실행해야 하기 때문입니다. wavefront는 셰이딩이 훨씬 무거울 때 이득이 됩니다.

두 커널은 모두 `--fp-contract off`로 컴파일합니다. 그래야 두 그림이 비트 단위로 같아집니다. 이 옵션이 없으면 마지막 자릿수가 달라지고, 그에 따라
경로도 달라집니다. 이 그래픽 카드에서는 옵션을 써도 megakernel이 느려지지 않았습니다.

## 파일

| 파일 | 내용 |
|---|---|
| `pool.yiri` | 커널: 카메라, 바운스 루프, 재질, 직접 조명 |
| `optics.yiri` | 커널이 import하는 모듈: 난수, 방향, 프레넬 |
| `layout.yiri` | 커널이 import하는 모듈: 호스트가 채우는 구조체 |
| `main.cpp` | 옵션, 출력, 두 스케줄의 비교 |
| `scene.cpp`, `mesh.cpp` | 장면과 재질, 카메라, 조명, 그리고 형태 |
| `renderer.cpp` | 장면을 업로드하고, 리소스를 이름으로 바인딩하고, 샘플마다 한 프레임을 기록하고, 결과를 읽어 옵니다 |
| `accel.cpp` | 가속 구조를 만듭니다 |
| `image.cpp` | 노출, 톤 곡선, sRGB, PNG |

## 동작 방식

- **빛.** 하늘과, 반지름이 4도인 넓은 태양이 장면을 비춥니다. 공기 중의 무광 표면은 태양으로 그림자 광선을 쏘고, 다음 바운스가 우연히 태양에 맞기도
  합니다. 둘에 가중치를 두어(다중 중요도 샘플링) 같은 빛을 두 번 더하지 않습니다. 유리나 물 너머의 태양은 우연히 맞아야만 찾을 수 있습니다. 수영장
  바닥의 빛 무늬가 더 빨리 수렴하도록, 물속 바운스의 절반은 물결이 없을 때 태양이 보일 방향으로 보내고 그만큼 가중치를 조정합니다.
- **물과 유리.** 경로마다 물속인지, 유리 속인지, 둘 다인지를 기억하며, 유리가 물을 밀어냅니다. 그래서 수면이 유리 구를 지나가거나 잔에 담긴 물이
  유리벽과 겹쳐도 됩니다. 유리 속에서는 수면을 무시합니다.
- **금속.** 보이는 법선의 GGX 분포를 씁니다. 이 모델이 미세면 사이에서 잃는 빛은 버리지 않습니다.
- **톤 곡선.** Krzysztof Narkowicz가 ACES 곡선을 근사한 식입니다. 샘플의 값을 잘라 내지 않으므로, 밝은 점이 보이면 샘플이 부족하다는 뜻입니다.

## 장면 바꾸기

`scene.cpp`를 고치고 다시 빌드하세요. `add_things`는 구와 유리잔을 놓고, `pool_materials`에는 색이 있으며, `pool_scene`은 카메라, 태양, 하늘, 노출을
정합니다. 태양이 작을수록 빛 무늬가 선명해지지만 샘플이 훨씬 많이 필요합니다. 커널은 물(0)과 유리(1)의 재질 번호를 알고 있습니다. 재질을 8개보다 많이
쓰면 `sort_buckets`도 늘리세요.

## 한계

- 경로는 24번 바운스하면 끝납니다. 프로그램은 그 때문에 잃은 경로 가중치의 비율을 출력하며, 이 그림에서는 0.1%보다 작습니다.
- 그림의 크기는 최대 8192×8192입니다. 디스패치마다 스레드 그룹을 65,535개까지만 허용하는 그래픽 카드에서는 8,388,480픽셀이 한도이며, 3840×2160은 그릴 수
  있습니다.
- 유리와 물의 그림자에는 우연히만 찾을 수 있는 빛 무늬가 있습니다. 그림에서 가장 늦게 깨끗해지는 부분입니다.
- Windows에서 AMD Radeon RX 9070 XT로만 실행해 보았습니다.

호스트가 커널을 실행하는 방법은 [호스트 계약](../../docs/ko/host-contract.md)에서, 언어는 [언어 명세](../../docs/ko/language.md)에서 설명합니다.
