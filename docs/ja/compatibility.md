# バージョンと互換性

yiriを新しいバージョンに変えるとき、何が変わらず、何が変わる可能性があるかを説明します。カーネルを書く人、`yiric`をビルドに組み込んだ人、マニフェストを読み込むエンジンを作る人向けのドキュメントです。

## 4つのバージョン

バージョンは4つあり、それぞれに番号があります。パッケージのバージョンは、リリースのたびに上がります。ほかのバージョンは、それが表すものが変わるときにだけ上がります。

| バージョン | 現在 | 書かれている場所 | 表すもの |
|---|---|---|---|
| パッケージ | v1 | `yiric --version`、`VERSION`、CMakeパッケージ | プログラム、ライブラリ、ヘッダーをまとめたリリース |
| 言語 | v1 | `yiric --version`の括弧の中 | `.yiri`の文法と意味。[言語リファレンス](language.md) |
| マニフェスト | schema 1 | `*.yiri.json`の`schema` | マニフェストのフィールドと意味。[ホスト契約](host-contract.md) |
| XML | 1 | `<yiri>`要素の`version` | `--emit-xml`と`--from-xml`のフォーマット。[XML交換フォーマット](xml-interchange.md) |

パッケージのバージョンは、v1、v2、v3のように順に数えるだけです。リリースで何を変えても番号は1つ上がるので、番号を見ても、どれだけ変わったかは分かりません。言語のバージョンは、文法や機能を追加するときに1つ上がります。番号が上がった後も、前のバージョンのソースはそのままコンパイルできます。

## 約束すること

次のことは、以降のすべてのバージョンで守ります。v1で動くものは、v2、v3、その後のバージョンでも引き続き動きます。新しい機能は、追加する形でのみ導入します。

**言語**: コンパイルできていたソースは、以降のバージョンでも同じ意味でコンパイルできます。以降のバージョンが組み込み関数や組み込み型を追加しても、同じ名前のユーザーの関数や構造体の意味は変わりません。たとえば、`struct half2 { … }`のあるプログラムでは、`half2`という型が追加された後も、`half2`はその構造体です。現在エラーになるソースを後で受け付けるようにすることは、互換性を壊す変更ではありません。コンパイラの動作が言語リファレンスと違っていた場合、リファレンスのとおりに直すことは、バグの修正とみなします。その修正で結果が変わるカーネルがあれば、[CHANGELOG](../../CHANGELOG.ja.md)に書きます。

約束するのはソースの意味であり、出力のバイトではありません。生成されるSPIR-V、DXIL、HLSLも、生成バッファも、バージョンによって違うことがあります。シェーダーとマニフェストは、必ず同じコンパイルで出力されたものを組み合わせて使ってください。

**コマンドライン**: `yiric`と`yiri`のオプションとコマンド([後の節](#約束しないこと)に挙げるものを除く)、終了コード、出力ファイルの名前の規則、診断メッセージの位置の形式(`<file>:<line>:<col>`)、`--diag-json`のフィールドは、削除したり、意味を変えたりしません。次の環境変数も同じです。

- `YIRI_HOME`、`YIRI_YIRIC`、`YIRI_LIB`、`YIRI_DXC`、`YIRI_D3D12_DEBUG`
- `YIRI_OPT`、`YIRI_FP_CONTRACT`、`YIRI_WAVE_QUEUE`、`YIRI_WAVE_STATE`

**マニフェスト**: schema 1のフィールドと値の意味は変えません。何が変わると互換性が壊れるかは、[後の節](#マニフェストschema-1)で説明します。

**XML**: 現在読み込める文書は、以降のすべてのバージョンでも読み込めます。

**ヘッダーとCMakeパッケージ**: `yiri/manifest.hpp`、`yiri/runtime.hpp`、`yiri/runtime_vk.hpp`、`yiri/runtime_dx12.hpp`を使うソースは、引き続きコンパイルできます。CMakeパッケージとターゲットの名前も変わりません。ライブラリは静的なので、パッケージを入れ替えたら、エンジンもビルドし直してください。

互換性を壊す変更が避けられなくなった場合は、その前に、少なくとも1つのバージョンの間、標準エラー出力に警告を出します。互換性が壊れるバージョンの[CHANGELOG](../../CHANGELOG.ja.md)では、冒頭でそのことを知らせ、何を直せばよいかを説明します。

## 約束しないこと

次のものは、どのバージョンでも、警告なしに変わることがあります。

- 診断メッセージの文面。プログラムで読み取るときは、`--diag-json`の位置と`severity`を使ってください。
- 新しい警告。以降のどのバージョンでも警告が増えることがあるので、`--deny-warnings`を使うビルドは、`yiric`を更新したときに止まることがあります。
- `--emit-spvasm`、`--emit-hlsl`、`--emit-tir`、`--emit-tir-wave`、`--dump-types`が出力するテキスト。
- 生成バッファの名前、数、スロット、`stride`、内容と、1回のバウンスのディスパッチの数。カーネルごとの値は、マニフェストに書かれています。例外は、バッファ`yiri_<カーネル>_header`の先頭にあるワークアイテムの数だけで、[ホスト契約](host-contract.md#コンパイラが作ったバッファ)で説明しています。
- カーネルの速度と、`yiri::part_rays_for_cache`が提案するパートのサイズ。
- コンパイラ自体を開発するためのオプション: `--dump-types`、`--emit-tir`、`--emit-tir-wave`、`--tir-verify-each`、`--spv-selftest`、`--tir-selftest`、`--tir-spv-selftest`、`--tir-hlsl-selftest`。なくなることもあります。
- コンパイラ開発用の環境変数: `YIRI_TIR_VERIFY_*`、`YIRI_WAVE_SORT_*`、`YIRI_OPT_SKIP`。
- GPUが停止した箇所を調べるための環境変数: `YIRI_GPU_TRACE`、`YIRI_GPU_TIMEOUT_MS`。
- ベンチマーク`yiri_bench`の内容と基準値、ビューアー(`yiri_view`、`yiri_dx12_view`)、これらのプログラムが読み取る環境変数(`YIRI_BENCH_*`、`YIRI_VIEW_*`)、`scripts/`。
- `lib/`のカーネルと関数。インストールされません。使う場合は、自分のプロジェクトにコピーしておくほうが安全です。
- インストールされないヘッダー: `yiri_host_rt.hpp`と、`yiri/`の下の`ast.hpp`、`bench.hpp`、`compile.hpp`、`ty.hpp`、`vm.hpp`。

## マニフェストschema 1

次のうち1つでも変わると、既存のホストはマニフェストを誤って読み取ります。そのため、上の約束のとおり、このような変更は行いません。避けられなくなった場合は、`schema`を2に上げます。

- 必須フィールドの追加、削除、名前の変更
- `schedule`、`sort`、`dispatch`、`domain`、`kind`にすでにある値の意味
- 生成バッファのサイズを`domain`と`stride`から計算する方法
- キューヘッダーの`stride`と`sort_buckets`の関係。`stride`は`8 + sort_buckets * 8`以上です
- `capacity`があるときとないときに、ホストがすべきこと
- `rounds`の意味。ホストは、その回数を過ぎた後のバウンスではそのステージを省いてもかまわず、すべてのバウンスで実行しても、同じ結果になります

無視してもかまわない省略可能なフィールドは、schema 1のままでも追加できます。そのため、マニフェストを直接読み込むホストでは、未知のフィールドを無視してください。`yiri::manifest`と[`schema/yiri-manifest-v1.schema.json`](../../schema/yiri-manifest-v1.schema.json)も、未知のフィールドは値が何であっても受け付け、既知のフィールドの値は厳密に検査します。

`kind`、`format`、`dispatch`には、schema 1のままでも新しい値を追加できます。新しい値が現れるのは、そのバージョンで追加した言語機能を使うカーネルだけです。以前からコンパイルできていたカーネルのマニフェストには現れません。未知の値を見つけたホストは、エラーにして止めてください。`yiri::manifest`もそうします。

## インストールされるもの

`cmake --install`がインストールするものが、パッケージの公開部分です。リポジトリの残りの部分は、内部の実装です。

| インストールされるもの | 場所 |
|---|---|
| `yiric`、`yiri` | `bin/` |
| `yiri/manifest.hpp`、`yiri/runtime.hpp` | `include/` |
| `yiri/image_formats.inc`(テクスチャの格納フォーマットの名前と、Vulkan、DXGIのフォーマットの対応表) | `include/` |
| `yiri/runtime_vk.hpp`(Vulkanランタイムをビルドした場合) | `include/` |
| `yiri/runtime_dx12.hpp`(D3D12ランタイムをビルドした場合) | `include/` |
| 静的ライブラリ`yiri_manifest`、`yiri_runtime_vk`、`yiri_runtime_dx12`。Windowsでは、Debugのライブラリの名前は`d`で終わります | `lib/` |
| CMakeパッケージ`yiri` | `lib/cmake/yiri/` |
| マニフェストのJSONスキーマ | `share/yiri/schema/` |
| ドキュメント、サンプル、ライセンス | `share/doc/yiri/` |

CMakeのターゲットは`yiri::manifest`です。ビルドしたランタイムがあれば、`yiri::runtime_vk`と`yiri::runtime_dx12`も加わります。必要なバージョンは`find_package`に書きます。CMakeは、そのバージョンと、以降のすべてのバージョンを受け付けます。

```cmake
find_package(yiri 1 CONFIG REQUIRED)
target_link_libraries(engine PRIVATE yiri::manifest)
```
