# yiri VS Code拡張機能

`.yiri`ファイルをシンタックスハイライトし、ファイルを開いたときと保存したときに`yiric --check`を実行して、エラーと警告をエディターに表示します。入力補完や定義への移動の機能はありません。VS Code Marketplaceには公開していないので、リポジトリから自分でパッケージ化してインストールします。

## インストール

必要なものは、VS Code 1.85以降と`code`コマンド、Node.jsの`npx`、そして`yiric`です。`yiri install`を実行していれば、`yiric`は自動で見つかります。

Windowsでは、リポジトリのルートでスクリプトを実行します。

```powershell
.\tools\vscode-yiri\scripts\install.ps1
```

LinuxとmacOSでは、同じ働きをするコマンドを自分で実行します。

```bash
cd tools/vscode-yiri
mkdir -p out
npx --yes @vscode/vsce package --no-dependencies --allow-missing-repository --skip-license -o out/yiri-local.vsix
code --install-extension out/yiri-local.vsix --force
```

`npx`が、パッケージを作るツール`@vscode/vsce`をダウンロードして`out/`に`.vsix`ファイルを作り、`code`がそのファイルをインストールします。終わったら、コマンドパレットで`Developer: Reload Window`を実行します。

## 機能

**シンタックスハイライト**: キーワード、型、アノテーション、組み込み関数、テクスチャの格納フォーマットを区別して色を付けます。括弧のペアの認識、コメントの切り替え、インデントにも対応しています。`.yiri`ファイルには、yiriのアイコンが付きます。ファイルアイコンのテーマによっては、代わりにテーマの画像が表示されることがあります。

**診断メッセージ**: `.yiri`ファイルを開くか保存すると、そのファイルのディレクトリで`yiric --check --diag-json <file>`を実行し、結果を下線と「問題」パネルに表示します。コマンドパレットの`yiri: Check File (yiric --check)`から手動で実行することもできます。

- インポートしたファイルの中のエラーは、そのファイルに表示します。開いていないファイルのエラーも「問題」パネルに出ます。検査したファイルの`import`の行には、``imported module `x` has 2 error(s)``のような要約が付きます。
- すでに検査したカーネルがインポートするライブラリを保存するか開くと、そのカーネルを検査し直します。そのようなカーネルがなければ、ライブラリ自体を検査します。
- 位置のないエラーは、ファイルの最初の行に表示します。
- ファイルを閉じると、そのファイルを検査して得た診断メッセージを消します。

カーネルを含むファイルでは、SPIR-Vにコンパイルするときに出るエラーがすべて表示されます。`--target dxil`と`hlsl`でのみ出るエラーは、この拡張機能では表示されません。このようなエラーは、ターミナルで`yiric <file> --check --target dxil`を実行して見つけてください。`dxc`のエラーは、コンパイルして初めて分かります。`@kernel`のないライブラリでは、名前と型までしか検査しません。ライブラリの中のコード生成エラーは、そのライブラリをインポートするカーネルを検査したときに出ます。

## 設定

| 設定 | 既定値 | 意味 |
|---|---|---|
| `yiri.yiricPath` | `yiric` | 実行する`yiric`です。名前だけを書くと、`PATH`で探します。既定値のままで`PATH`に見つからない場合は、`yiri install`がインストールする場所も調べます。パスを書くときは`${workspaceFolder}`と`~`を使えます。相対パスは、ワークスペースフォルダーを基準にします |
| `yiri.libPaths` | `["${fileDirname}", "${workspaceFolder}/lib"]` | インポートを探すディレクトリです。書いた順に`YIRI_LIB`に入れて、`yiric`に渡します。`${workspaceFolder}`、`${fileDirname}`(検査するファイルのディレクトリ)、`${userHome}`、`${env:NAME}`を使えます。環境変数`YIRI_LIB`にあったディレクトリは、その後ろに続きます |
| `yiri.checkOnSave` | `true` | 保存したときに検査します |
| `yiri.checkOnOpen` | `true` | 開いたときに検査します |

## 診断メッセージが出ないとき

「出力」パネルの`yiri`チャンネルを開きます。実行したコマンド、そのときの`YIRI_LIB`、終了コード、`yiric`の出力が、そのまま残っています。

- `yiri: cannot find yiric …`と出たら、`yiri.yiricPath`に`yiric`のパスを書きます。
- `cannot find module …`と出たら、そのモジュールのあるディレクトリを`yiri.libPaths`に追加します。
- `yiric did not finish within 30s`は、検査が30秒以内に終わらなかったので中止した、という意味です。

## アンインストール

```bash
code --uninstall-extension local.yiri-local
```

`scripts/uninstall.ps1`も同じ働きをします。

## 拡張機能を変更するとき

| ファイル | 内容 |
|---|---|
| `syntaxes/yiri.tmLanguage.json` | 文法です。キーワードと組み込み関数の一覧は、コンパイラの`lexer.yiri`、`types.yiri`、`sema.yiri`に合わせています |
| `extension.js` | VS Codeと連携する部分です。`yiric`を実行し、診断メッセージを表示します |
| `diag.js` | `--diag-json`の出力を読み取る部分です。形式は、リポジトリの`docs/ja/cli.md`にあります |
| `icons/` | ファイルアイコンと拡張機能のアイコン |

npmの依存パッケージはありません。リポジトリのルートで次のコマンドを実行して確認し、インストールスクリプトをもう一度実行します。2番目のコマンドは、`build/`に`yiric`があれば、その出力も使ってテストします。

```bash
node tools/vscode-yiri/test/check-grammar.mjs
node tools/vscode-yiri/test/check-diag.mjs
```
