# 문서 목록

yiri가 무엇인지는 저장소의 [README](../../README.ko.md)에서 설명합니다. 처음이라면 [시작하기](getting-started.md)를 따라 해 본 다음 필요한 문서를 골라
읽으세요.

## 커널을 쓸 때

| 하려는 일 | 문서 |
|---|---|
| 빌드하고, 커널 하나를 컴파일하고, wavefront로 바꿔 봅니다 | [시작하기](getting-started.md) |
| 문법, 타입, 내장 함수, 스케줄의 규칙을 찾습니다 | [언어 명세](language.md) |
| 기능 하나를 쓰는 짧은 커널을 봅니다 | [예제](../../examples/README.ko.md) |
| `yiric`과 `yiri`의 옵션, 출력 파일, 종료 코드, 환경 변수를 찾습니다 | [명령줄 도구](cli.md) |
| VS Code에서 문법 강조와 진단을 씁니다 | [VS Code 확장](../../tools/vscode-yiri/README.ko.md) |

## 엔진에 넣을 때

| 하려는 일 | 문서 |
|---|---|
| 매니페스트를 읽어 버퍼를 만들고, 바인딩하고, 디스패치합니다 | [호스트 계약](host-contract.md) |
| `yiri::manifest`를 링크한 작은 프로그램을 봅니다 | [`samples/host-plan`](../../samples/host-plan) |
| 커널을 Vulkan에서 실행해 그림을 저장하는 완전한 프로그램을 봅니다 | [`samples/render`](../../samples/render/README.ko.md) |
| 매니페스트를 기계로 검사합니다 | [`schema/yiri-manifest-v1.schema.json`](../../schema/yiri-manifest-v1.schema.json) |
| GPU가 멈추거나 장치를 잃은 원인을 찾습니다 | [GPU가 멈추거나 장치를 잃을 때](gpu-tracking.md) |
| 새 버전으로 바꿔도 되는지 판단합니다 | [버전과 호환](compatibility.md) |
| 이 버전에 무엇이 들어 있는지 봅니다 | [CHANGELOG](../../CHANGELOG.ko.md) |

## 도구나 컴파일러를 만들 때

| 하려는 일 | 문서 |
|---|---|
| 커널을 만들거나 고치는 도구에서 AST를 주고받습니다 | [XML 교환 형식](xml-interchange.md) |
| 편집기나 자동 빌드에서 진단을 읽습니다 | [명령줄 도구의 "기계가 읽는 진단"](cli.md#기계가-읽는-진단) |
| 컴파일러가 어떻게 동작하고 코드가 어디에 있는지 봅니다 | [구조](architecture.md) |

## 코딩 에이전트에게 줄 때

에이전트용 문서는 영어로만 있습니다.

| 하려는 일 | 문서 |
|---|---|
| 이 저장소에서 일하는 규칙을 줍니다 | [AGENTS.md](../../AGENTS.md) |
| yiri 커널을 쓰게 합니다 | [writing-yiri.md](../agents/writing-yiri.md) |
| 컴파일러를 고치게 합니다 | [compiler.md](../agents/compiler.md) |
| `lib/yiri-Denoiser`의 커널을 고치게 합니다 | [denoiser-contract.md](../agents/denoiser-contract.md), [denoiser-brief.md](../agents/denoiser-brief.md) |
