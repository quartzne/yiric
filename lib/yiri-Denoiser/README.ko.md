[English](README.md) | 한국어 | [日本語](README.ja.md)

# yiri-Denoiser

픽셀마다 광선 경로를 하나만 추적한 거친 그림을, 카메라가 움직이는 동안에도 볼 수 있는 그림으로 바꾸는 커널 모음입니다. 프레임마다 패스 9개를
실행합니다. Vulkan과 D3D12에서 모두 쓸 수 있고, 전부 yiri의 커널 프로파일로 작성했습니다.

`lib/`는 설치되지 않으며, 안에 든 것은 [호환 약속](../../docs/ko/compatibility.md)의 대상이 아닙니다. 라이브러리 패키지에는 이 안내서만 있고 커널은 없습니다.
디노이저를 쓰려면 [저장소](https://github.com/quartzne/yiric)의 `lib/yiri-Denoiser` 폴더를 프로젝트에 복사하세요.

## 필요한 것

- **움직이지 않는 장면.** 모션 벡터를 쓰지 않고, 픽셀의 월드 좌표를 이전 프레임의 카메라로 투영합니다. 카메라는 자유롭게 움직여도 되지만 물체는
  움직이면 안 됩니다.
- **픽셀마다 표본 하나.** 알베도가 곱해진 값이어야 합니다. 이웃 픽셀이나 이전 프레임의 표본을 미리 섞은 추정값도 됩니다.
- **픽셀마다 첫 히트의 정보.** 위치, 법선, 거칠기, 금속성, 알베도입니다.

값은 AMD Radeon RX 9070 XT에서 640×400 크기의 코넬 박스 장면 하나로 맞췄습니다. 이 조건에서 패스 9개는 한 프레임에 약 0.7 ms가 걸립니다. 시간은
픽셀 수에 따라 늘어나고, 필터의 간격은 그림의 높이에 비례해 커집니다.

## 실행하기

커널은 한 번씩만 컴파일하면 됩니다. 프레임마다 아래 순서로 실행하고, 패스가 끝날 때마다 배리어를 넣습니다.

| # | 커널 | `tuning2` | 하는 일 |
|---|---|---|---|
| 1 | `dn_temporal` | | 알베도를 나눠 내고 너무 밝은 표본을 제한한 뒤, 이전 프레임에서 같은 지점을 찾아 누적합니다 |
| 2 | `dn_variance` | | 픽셀마다 노이즈의 크기를 추정하고, 히스토리가 짧은 픽셀을 보정합니다 |
| 3 | `dn_atrous_b` | 1, 1 | 가장자리를 넘지 않으면서 면을 따라 흐립니다. 출력은 다음 프레임의 색 히스토리가 됩니다 |
| 4 | `dn_atrous_a` | 2 | 같은 필터를 더 넓은 간격으로 적용합니다 |
| 5 | `dn_atrous_b` | 4 | |
| 6 | `dn_atrous_a` | 8 | |
| 7 | `dn_atrous_b` | 16 | |
| 8 | `dn_resolve` | | 알베도를 다시 곱하고, 유한하지 않은 값을 바꿔 넣습니다 |
| 9 | `dn_stabilize` | | 완성된 그림을 한 번 더 누적해 물체 가장자리의 깜빡임을 줄입니다 |

[`chain.txt`](chain.txt)에는 호스트가 읽을 수 있도록 같은 목록이 한 줄에 패스 하나씩 들어 있습니다. 한 줄은 커널 이름과 최대 4개의 숫자입니다. 호스트는
이 숫자를 그 패스의 `camera.tuning2`에 넣고, 빠진 숫자는 0으로 채웁니다. 필터에서 첫 숫자는 높이가 400일 때의 픽셀 간격이고, 둘째 숫자가 1이면 그
출력이 색 히스토리가 됩니다.

`dn_atrous_a`와 `dn_atrous_b`는 읽고 쓰는 버퍼만 서로 바꾼 같은 필터이므로, 고칠 때는 두 파일을 함께 고치세요. `dn_resolve`가 `dn_atrous_b`의 출력
버퍼를 읽기 때문에 필터 패스의 수는 홀수여야 합니다.

## 호스트가 바인딩하는 것

버퍼에는 모두 픽셀마다 `float4` 하나가 들어가고, 첨자는 `y * width + x`입니다.

| 이름 | 내용 |
|---|---|
| `camera` | 이번 프레임과 이전 프레임의 카메라를 담은 상수 버퍼. 구조체는 [`dnlib.yiri`](dnlib.yiri)의 `CameraParams` |
| `in_radiance`, `in_position`, `in_normal`, `in_surface`, `in_albedo` | 표본과 첫 히트의 정보 |
| `hist_<name>_read`, `hist_<name>_write` | 프레임 사이에 유지하는 데이터. 프레임이 끝날 때마다 두 버퍼를 맞바꿉니다. 첫 프레임 전과 카메라가 순간 이동할 때는 0으로 채웁니다 |
| `tmp_<name>` | 한 프레임 안에서만 쓰는 버퍼 |
| `out_radiance` | 완성된 그림. 톤 매핑 전의 선형 값 |

입력의 성분 하나하나와 지터가 있는 광선의 규칙은 [denoiser-contract.md](../../docs/agents/denoiser-contract.md)에 있습니다(영어). 커널을 고치는 에이전트를
위한 문서이지만, 2~4절은 호스트를 만드는 데도 필요합니다. [`tests/denoiser-plumbing`](../../tests/denoiser-plumbing)의 작은 커널 2개를 실행하면 호스트가
모든 것을 제대로 바인딩했는지 색으로 확인할 수 있습니다.

## 안을 들여다보기

`chain.txt`에서 `dn_resolve`와 `dn_stabilize` 뒤에 모두 1을 쓰면 화면이 네 부분으로 나뉩니다. 각각 결과, 필터를 거치기 전의 누적, 표준편차 × 8,
히스토리 길이 ÷ 64입니다.

상수는 커널마다 파일 맨 위에 있습니다. 상수 말고 다른 것을 고치려면 먼저 [denoiser-brief.md](../../docs/agents/denoiser-brief.md)를 읽으세요(영어). 어떤
소스를 읽어도 되는지가 적혀 있습니다.

## 알려진 한계

- 화면에 처음 나타나는 부분에는 표본이 한두 개뿐이라, 몇 프레임 동안 얼룩이 보입니다.
- 히스토리는 조명이 바뀐 것을 모르므로, 바뀐 조명을 천천히 따라갑니다.
- 곡면 거울에 비친 것은 모두 멀리 있다고 보고 근사적으로 따라갑니다. 평면 거울로는 시험하지 않았습니다.
- 물체 윤곽의 픽셀은 두 면이 히스토리 하나를 함께 씁니다. 그래서 카메라가 멈춰야 안정됩니다.

## 라이선스

디노이저의 라이선스는 [BSD 3-Clause](../../LICENSE)이고, 디노이저를 컴파일한 셰이더도 마찬가지입니다. 배포할 때는 `LICENSE`의 내용을 함께 넣으세요.
직접 쓴 커널을 컴파일한 셰이더에는 표기가 필요 없습니다.

## 참고한 논문

- Schied 외 2017, *Spatiotemporal Variance-Guided Filtering*: 전체 구조
- Dammertz 외 2010, *Edge-Avoiding À-Trous Wavelet Transform for Fast Global Illumination Filtering*: 필터
- Karis 2014, *High Quality Temporal Supersampling*: `dn_stabilize`의 클램프
- Cigolle 외 2014, *A Survey of Efficient Representations for Independent Unit Vectors*: 법선 부호화
- Buades, Coll, Morel 2005, *A Non-Local Algorithm for Image Denoising*과 Rousselle, Knaus, Zwicker 2012, *Adaptive Rendering with Non-Local
  Means Filtering*: 거울에 쓰는 필터
- Catmull, Rom 1974, *A Class of Local Interpolating Splines*와 Jimenez 외 2016, *Filmic SMAA*: 거울의 히스토리를 읽는 방법
