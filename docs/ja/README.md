# ドキュメント一覧

yiriがどのようなものかは、リポジトリの[README](../../README.ja.md)で説明しています。初めての場合は、[はじめに](getting-started.md)の手順を試してから、必要なドキュメントを選んで読んでください。

## カーネルを書くとき

| やりたいこと | ドキュメント |
|---|---|
| ビルドし、カーネルを1つコンパイルして、wavefrontに切り替えてみる | [はじめに](getting-started.md) |
| 文法、型、組み込み関数、スケジュールの規則を調べる | [言語リファレンス](language.md) |
| 1つの機能を使う短いカーネルを見る | [サンプル](../../examples/README.ja.md) |
| `yiric`と`yiri`のオプション、出力ファイル、終了コード、環境変数を調べる | [コマンドラインツール](cli.md) |
| VS Codeでシンタックスハイライトと診断メッセージを使う | [VS Code拡張機能](../../tools/vscode-yiri/README.ja.md) |

## エンジンに組み込むとき

| やりたいこと | ドキュメント |
|---|---|
| マニフェストを読み込み、バッファを作ってバインドし、ディスパッチする | [ホスト契約](host-contract.md) |
| `yiri::manifest`をリンクした小さなプログラムを見る | [`samples/host-plan`](../../samples/host-plan) |
| カーネルをVulkanで実行して画像を保存する完全なプログラムを見る | [`samples/render`](../../samples/render/README.ja.md) |
| マニフェストをプログラムで検査する | [`schema/yiri-manifest-v1.schema.json`](../../schema/yiri-manifest-v1.schema.json) |
| GPUが止まった原因や、デバイスを失った原因を探す | [GPUが止まるとき、デバイスを失うとき](gpu-tracking.md) |
| 新しいバージョンに変えてもよいかどうかを判断する | [バージョンと互換性](compatibility.md) |
| このバージョンに何が入っているかを確認する | [CHANGELOG](../../CHANGELOG.ja.md) |

## ツールやコンパイラを作るとき

| やりたいこと | ドキュメント |
|---|---|
| カーネルを作成または変更するツールとASTをやり取りする | [XML交換フォーマット](xml-interchange.md) |
| エディターや自動ビルドで診断メッセージを読み取る | [コマンドラインツールの「機械可読の診断メッセージ」](cli.md#機械可読の診断メッセージ) |
| コンパイラの動作と、コードの場所を調べる | [アーキテクチャ](architecture.md) |

## コーディングエージェントに渡すとき

エージェント向けのドキュメントは、英語版だけです。

| やりたいこと | ドキュメント |
|---|---|
| このリポジトリで作業するときの規則を渡す | [AGENTS.md](../../AGENTS.md) |
| yiriカーネルを書かせる | [writing-yiri.md](../agents/writing-yiri.md) |
| コンパイラを変更させる | [compiler.md](../agents/compiler.md) |
| `lib/yiri-Denoiser`のカーネルを変更させる | [denoiser-contract.md](../agents/denoiser-contract.md)、[denoiser-brief.md](../agents/denoiser-brief.md) |
