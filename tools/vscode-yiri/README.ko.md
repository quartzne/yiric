# yiri VS Code 확장

`.yiri` 파일에 문법 강조를 넣고, 파일을 열거나 저장할 때 `yiric --check`를 실행해 오류와 경고를 편집기에 표시합니다. 자동 완성이나 정의로 이동은
없습니다. VS Code 마켓플레이스에는 올리지 않았으므로 저장소에서 직접 패키지로 만들어 설치합니다.

## 설치

VS Code 1.85 이상과 `code` 명령, Node.js의 `npx`, 그리고 `yiric`이 필요합니다. `yiri install`을 했다면 `yiric`은 자동으로 찾습니다.

Windows에서는 저장소의 루트에서 스크립트를 실행합니다.

```powershell
.\tools\vscode-yiri\scripts\install.ps1
```

Linux와 macOS에서는 같은 일을 하는 명령을 직접 실행합니다.

```bash
cd tools/vscode-yiri
mkdir -p out
npx --yes @vscode/vsce package --no-dependencies --allow-missing-repository --skip-license -o out/yiri-local.vsix
code --install-extension out/yiri-local.vsix --force
```

`npx`가 패키징 도구 `@vscode/vsce`를 내려받아 `out/`에 `.vsix` 파일을 만들고, `code`가 그것을 설치합니다. 끝나면 명령 팔레트에서 `Developer: Reload Window`를 실행합니다.

## 하는 일

**문법 강조.** 키워드, 타입, 어노테이션, 내장 함수, 텍스처 저장 형식을 구분해 색을 입힙니다. 괄호 짝, 주석 전환, 들여쓰기도 됩니다. `.yiri` 파일에는
yiri 아이콘이 붙습니다. 파일 아이콘 테마에 따라 테마의 그림이 대신 나올 수 있습니다.

**진단.** `.yiri` 파일을 열거나 저장하면 그 파일의 디렉터리에서 `yiric --check --diag-json <file>`을 실행하고, 결과를 밑줄과 문제 패널에 보여 줍니다.
명령 팔레트의 `yiri: Check File (yiric --check)`로 직접 실행할 수도 있습니다.

- 임포트한 파일 안의 오류는 그 파일에 표시합니다. 열려 있지 않은 파일도 문제 패널에 나옵니다. 검사한 파일의 `import` 줄에는
  ``imported module `x` has 2 error(s)`` 같은 요약이 붙습니다.
- 이미 검사한 커널이 임포트하는 라이브러리를 저장하거나 열면 그 커널을 다시 검사합니다. 그런 커널이 없으면 라이브러리 자신을 검사합니다.
- 위치가 없는 오류는 파일의 첫 줄에 표시합니다.
- 파일을 닫으면 그 파일을 검사해 얻은 진단을 지웁니다.

커널이 들어 있는 파일에서는 SPIR-V로 컴파일할 때 나올 오류가 모두 보입니다. `--target dxil`과 `hlsl`에서만 나는 오류는 확장이 표시하지 않습니다. 이런
오류는 터미널에서 `yiric <file> --check --target dxil`을 실행해 찾으세요. `dxc`의 오류는 컴파일해야 드러납니다. `@kernel`이 없는 라이브러리는 이름과
타입까지만 검사합니다. 그 안의 코드 생성 오류는 라이브러리를 임포트하는 커널을 검사할 때 나옵니다.

## 설정

| 설정 | 기본값 | 뜻 |
|---|---|---|
| `yiri.yiricPath` | `yiric` | 실행할 `yiric`. 이름만 쓰면 `PATH`에서 찾습니다. 기본값 그대로이면 `PATH`에 없을 때 `yiri install`이 설치하는 위치도 봅니다. 경로를 쓸 때는 `${workspaceFolder}`와 `~`를 쓸 수 있고, 상대 경로는 작업 폴더를 기준으로 합니다 |
| `yiri.libPaths` | `["${fileDirname}", "${workspaceFolder}/lib"]` | 임포트를 찾을 디렉터리. 지정한 순서대로 `YIRI_LIB`에 넣어 `yiric`에 넘깁니다. `${workspaceFolder}`, `${fileDirname}`(검사하는 파일의 디렉터리), `${userHome}`, `${env:NAME}`을 쓸 수 있습니다. 환경 변수 `YIRI_LIB`에 있던 디렉터리는 그 뒤에 붙습니다 |
| `yiri.checkOnSave` | `true` | 저장할 때 검사합니다 |
| `yiri.checkOnOpen` | `true` | 열 때 검사합니다 |

## 진단이 나오지 않을 때

출력 패널의 `yiri` 채널을 여세요. 실행한 명령, 그때의 `YIRI_LIB`, 종료 코드, `yiric`의 출력이 그대로 남아 있습니다.

- `yiri: cannot find yiric …`이 나오면 `yiri.yiricPath`에 `yiric`의 경로를 지정하세요.
- `cannot find module …`이 나오면 그 모듈이 있는 디렉터리를 `yiri.libPaths`에 더하세요.
- `yiric did not finish within 30s`는 검사가 30초 안에 끝나지 않아 멈췄다는 뜻입니다.

## 제거

```bash
code --uninstall-extension local.yiri-local
```

`scripts/uninstall.ps1`도 같은 일을 합니다.

## 확장을 고칠 때

| 파일 | 내용 |
|---|---|
| `syntaxes/yiri.tmLanguage.json` | 문법. 키워드와 내장 함수의 목록은 컴파일러의 `lexer.yiri`, `types.yiri`, `sema.yiri`를 따릅니다 |
| `extension.js` | VS Code와 이어지는 부분. `yiric`을 실행하고 진단을 보여 줍니다 |
| `diag.js` | `--diag-json`의 출력을 읽는 부분. 형식은 저장소의 `docs/ko/cli.md`에 있습니다 |
| `icons/` | 파일 아이콘과 확장 아이콘 |

npm 의존성은 없습니다. 저장소의 루트에서 다음 명령으로 확인하고, 설치 스크립트를 다시 실행합니다. 둘째 명령은 `build/`에 `yiric`이 있으면 그
출력으로도 테스트합니다.

```bash
node tools/vscode-yiri/test/check-grammar.mjs
node tools/vscode-yiri/test/check-diag.mjs
```
