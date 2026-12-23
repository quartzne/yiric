# アーキテクチャ

`yiric`がソースをSPIR-VとDXILに変換する過程、コンパイラをビルドする順序、ランタイムとテストの役割、そして、そのコードがリポジトリのどこにあるかを説明します。コンパイラの動作を知りたい人や、コンパイラを変更する人向けのドキュメントです。カーネルを書くときや、エンジンに組み込むときには必要ありません。

コンパイラを変更するときに守る規則と、テストを追加する方法は、[docs/agents/compiler.md](../agents/compiler.md)(英語)にあります。

## 全体の流れ

```text
kernel.yiri ----> lexer, parser --+
kernel.xml -----> xml ------------+----> AST
                                          |
                                     import, sema
                                          |
                                      tir_build
                                          |
                                         TIR
                                          |
                                      tir_wave ---------> kernel.yiri.json
                                          |
                                       tir_opt
                                          |
                         +----------------+----------------+
                         |                                 |
                   tir_spv, spv                      tir_hlsl, dxc
                         |                                 |
                kernel.<entry>.spv                kernel.<entry>.dxil
```

1. ソースを読み込んで構文木(AST)を作り、インポートしたファイルを取り込み、名前、型、カーネルの規則を検査します。
2. ASTをTIRに変換します。TIRは、すべての値に型があるSSA形式の中間表現です。これより後の段階は、どれもTIRを読み取って変更します。
3. `@wavefront`カーネルをステージに分割し、マニフェストを作ります。
4. ステージごとに最適化します。
5. TIRをSPIR-VまたはHLSLに変換します。DXILは、そのHLSLを`dxc`でコンパイルしたものです。

SPIR-Vを作るときは、外部ツールを使いません。2つのターゲットの処理は、手順4まで同じです。マニフェストは手順3で作られるので、ターゲットに関係なく同じになります。

## リポジトリの構成

| ディレクトリ | 内容 |
|---|---|
| `selfhost/compiler/` | コンパイラ`yiric`。yiriで書かれています |
| `selfhost/probes/` | [ホストプロファイル](language.md#ホストプロファイル)をテストする小さなプログラム |
| `cpp/src/` | コンパイラを最初にコンパイルする[シードコンパイラ](#ブートストラップ)と、コンパイラが実行時に使う`host_rt.cpp` |
| `cpp/vm/` | ホストプロファイルのプログラムを直接実行する`yiri_jit` |
| `cpp/cli/` | コマンドラインプログラム`yiri` |
| `cpp/manifest/` | マニフェストを読み込み、ディスパッチを計画するライブラリ`yiri::manifest` |
| `cpp/runtime/vk/`、`cpp/runtime/dx12/` | リファレンスランタイム`yiri::runtime_vk`、`yiri::runtime_dx12` |
| `cpp/bench/`、`cpp/viewer/` | ベンチマークと、Windows用のビューアー |
| `cpp/include/` | C++ヘッダー。このうち[インストールされるのは一部だけ](compatibility.md#インストールされるもの)です |
| `schema/` | マニフェストのJSONスキーマ |
| `examples/`、`samples/` | サンプルのカーネルと、2つのC++のサンプル。1つは画像を描き、もう1つはマニフェストを読み込むだけです |
| `lib/` | インポートして使うカーネルライブラリと、デノイザー |
| `bench/kernels/` | ベンチマークのカーネル。`control/`には、比較対象の手書きのHLSLがあります |
| `tests/`、`cpp/tests/` | テストの入力とゴールデンファイル、C++のテスト |
| `cmake/` | ブートストラップ、テストの登録、インストール |
| `scripts/`、`tools/` | 開発用のスクリプトと、[VS Code拡張機能](../../tools/vscode-yiri/README.ja.md) |

以下で、ディレクトリを付けずに書いた`.yiri`ファイルは、すべて`selfhost/compiler/`にあります。

## コンパイルの段階

コマンドラインを読み取り、各段階を順に呼び出すのは`main.yiri`です。段階ごとに、中間結果を表示するオプションがあります。すべてのオプションは[コマンドラインツール](cli.md#オプション)にあります。

### 読み込み

`lexer.yiri`がソースをトークンに、`parser.yiri`がトークンをASTに変換します。`--from-xml`では、`xml.yiri`が[XML文書](xml-interchange.md)から同じASTを作ります。その後の段階は、入力がどちらだったかを区別しません。

ホストプロファイルのファイルでは、インポートを取り込んだ後、`hostcpp.yiri`がASTから直接C++のソースを書き出して終わります。TIR以降の段階は、カーネルだけが対象です。

### インポートと検査

`main.yiri`は、インポートしたファイルを探して読み込みます。インポートした宣言を前に、入力ファイルの宣言を後に置いて、1つにまとめます。`reach.yiri`は、インポートした関数のうち、入力ファイルから呼び出しをたどっても到達しないものを見つけます。そのような関数が宣言されていない名前を使っていても、エラーとはみなさず、出力から除きます。

`sema.yiri`は、名前、型、カーネルと`@wavefront`の規則を検査します。3つ以上の関数が循環して呼び出し合う再帰は、`const_rec.yiri`が見つけます。そのような呼び出しは最適化で削除されることもあるので、最適化まで終えたTIRを試しに作り、そこに残った呼び出しで判定します。診断メッセージの行と列、JSONは、`diagnostics.yiri`が作ります。

エラーがなければ、`sema.yiri`が、式ごとに型を書いた表を作ります。次の段階は、型を推論し直さずに、この表を読み取ります。`--dump-types`は、この表を表示します。

### TIR

`tir_build.yiri`が文を、`tir_build_expr.yiri`が式をTIRに変換します。小さなカーネルでは次のようになります。

```yiri
resource src: buffer<float>;
resource dst: buffer<float>;

@kernel
@numthreads(64, 1, 1)
fn twice(@dispatch_id d: uint3) {
    let i = d.x;
    if i < dst.len() {
        dst[i] = src[i] * 2.0;
    }
}
```

次は、上のカーネルを`double.yiri`という名前で保存し、`yiric double.yiri --emit-tir`を実行したときの出力です。このオプションは、最適化する前のTIRを表示します。

```text
global @src: ptr<storage_buffer, buffer<f32>> set(0) binding(0)
global @dst: ptr<storage_buffer, buffer<f32>> set(0) binding(1)
global @dispatch_id: ptr<input, u32x3> builtin(global_invocation_id)

fn twice() -> void kernel(64, 1, 1) {
^0:
    %d.0 = var ptr<function, u32x3>
    %i.1 = var ptr<function, u32>  ; src 127
    %2 = load u32x3 @dispatch_id
    store %d.0, %2
    %3 = access ptr<function, u32> %d.0, i32 0  ; src 135
    %4 = load u32 %3  ; src 135
    store %i.1, %4  ; src 127
    %5 = load u32 %i.1  ; src 147
    %6 = buf_len u32 @dst  ; src 151
    %7 = lt bool %5, %6  ; src 147
    selection_merge ^2
    br_cond %7, ^1, ^2  ; src 144
^1:
    %8 = load u32 %i.1  ; src 184
    %9 = res_elem ptr<storage_buffer, f32> @src, %8  ; src 180
    %10 = load f32 %9  ; src 180
    %11 = mul f32 %10, f32 2.0  ; src 180
    %12 = load u32 %i.1  ; src 175
    %13 = res_elem ptr<storage_buffer, f32> @dst, %12  ; src 171
    store %13, %11  ; src 171
    br ^2  ; src 144
^2:
    ret
}
```

- リソースはグローバルで、宣言した順に`binding`の番号が付きます。アノテーションの付いたカーネルの引数は、`builtin`入力になります。
- ローカル変数はすべて`var`で、`load`と`store`で読み書きします。これを値に変えるのは、最適化の役割です。
- 命令ごとに、結果の型が書かれています。自動で行われる変換はありません。`float`の変数と`int`の変数を足す式のように、ソースで省略された変換は、`convert`命令として現れます。
- 制御フローは、SPIR-Vと同じように構造化されています。分岐するブロックは、`selection_merge`または`loop_merge`で、合流するブロックを示します。
- `; src 180`は、その命令の元になった場所を、ソースのバイト位置で書いたものです。

データ構造とそれを作る関数は`tir.yiri`に、テキストとして表示するコードは`tir_dump.yiri`にあります。`tir_verify.yiri`は、TIRが規則に合っているかどうかを検査します。ブロックが分岐または`ret`で終わるか、値が使われる前に決まっているか、制御フローが構造化されているか、オペランドの型が合っているかを調べます。コンパイラは、TIRを作った後、ステージに分割した後、最適化した後に、この検査を行います。ここで見つかるのは、カーネルではなくコンパイラの誤りです。その場合は、シェーダーを書き出さずに止まります。

カーネルの誤りの一部は、TIRを作るときや、ステージに分割するときに見つかります。ベクトルどうしを`==`で比較する式や、分割できないバウンスループがこれに当たります。このようなエラーも、ソースの行と列を付けて表示します(`low_diag.yiri`)。`--check`も、コンパイルするときとまったく同じように、ステージに分割するところまで進みます。どちらも`lower.yiri`の同じ関数を呼び出すので、同じエラーを出します。`--target hlsl`か`--target dxil`を一緒に指定すると、`--check`は、ファイルを書き出す直前まで進みます。

### 最適化

`tir_opt.yiri`が、次の順序でパスを実行します。`--opt 0`では実行しません。

1. 到達しないブロックを削除します。
2. 関数呼び出しを、すべてその場所に展開します(インライン化)。カーネルでは再帰ができないので、残る呼び出しはありません。どのカーネルからも到達しない関数は捨てます。
3. ローカル変数をSSAの値に変えます(mem2reg)。構造体はフィールドごとに分け、ベクトルは全体を1つとして扱います。
4. 次の処理を、変化がなくなるまで、最大12回繰り返します。
   - 定数を計算し、式を簡単にします。
   - 空の`if`と`switch`を削除し、1回しか実行されないループからはループの構造を取り除き、一列に続くブロックをつなげます。
   - 手順3をもう一度行います。
   - 同じ計算を1つにまとめます。
   - 1つのブロックの中で、すでに読み取ったか書き込んだメモリを、もう一度読み取らないようにします。
   - 結果が使われない命令を削除します。

上のカーネルは、`--opt 1`では次のようになります。グローバルは変わらないので省きました。

```text
// ...
fn twice() -> void kernel(64, 1, 1) {
^0:
    %0 = load u32x3 @dispatch_id
    %1 = extract u32 %0, 0  ; src 135
    %2 = buf_len u32 @dst  ; src 151
    %3 = lt bool %1, %2  ; src 147
    selection_merge ^2
    br_cond %3, ^1, ^2  ; src 144
^1:
    %4 = res_elem ptr<storage_buffer, f32> @src, %1  ; src 180
    %5 = load f32 %4  ; src 180
    %6 = mul f32 %5, f32 2.0  ; src 180
    %7 = res_elem ptr<storage_buffer, f32> @dst, %1  ; src 171
    store %7, %6  ; src 171
    br ^2  ; src 144
^2:
    ret
}
```

GPUで計算した値と違う結果になる可能性のある変形は行いません。`x * 1.0`を`x`に変えることも、浮動小数点数の除算や、`sin`のような関数を先に計算しておくこともありません。バッファに書き込む命令は削除せず、命令を別の分岐やループの外に移さず、ループを展開しません。

`--fp-contract off`では、最適化した後、浮動小数点数の加算、減算、乗算に印を付けます。この印は、SPIR-Vでは`NoContraction`、HLSLでは`precise`になります。HLSLでは、除算と、`dxc`が複数の演算に展開する組み込み関数(`dot`、`normalize`、`lerp`など)にも`precise`を付けます。

`--tir-verify-each`を指定すると、パスごとにTIRを検査し、規則に合わなければ、そのパスの名前を表示して止まります。どのパスが誤っているかを調べるときに使います。

| ファイル | パス |
|---|---|
| `tir_opt.yiri` | 順序、`--fp-contract off`の印 |
| `tir_opt_inline.yiri` | インライン化、使われない関数の削除 |
| `tir_opt_mem.yiri` | mem2reg、メモリの再読み取りの除去 |
| `tir_opt_fold.yiri` | 定数の計算と式の単純化 |
| `tir_opt_cfg.yiri` | ブロックの整理、同じ計算の統合、使われない命令の削除 |
| `tir_opt_core.yiri` | パスが共通で使うデータと補助関数 |

### SPIR-Vの書き出し

`tir_spv.yiri`が命令とモジュールを、`tir_spv_ty.yiri`が型とメモリ配置を担当します。エントリポイントごとにSPIR-V 1.6のモジュールを1つ書き出し、そのエントリポイントから到達するグローバルだけを入れます。capabilityは、実際に使った命令と型から集めます。

`buffer<T>`はstd430、`constant<T>`はstd140の配置です。そのため、同じ構造体でも、バッファ、定数バッファ、ローカル変数にあるものは、SPIR-Vでは互いに違う型になります。構造体全体を読み書きすると、2つの型の間のコピー(`OpCopyLogical`)も一緒に出力されます。

`int`の`%`は`x - x / y * y`として書き出します。Vulkanでは、SPIR-Vの剰余命令に負数を渡すと、結果の値が定まらないからです。SPIR-Vでは、ループの`step`が置かれる区間のブロックは、すべてループの先頭につながっていなければなりません。そうでないブロックは、`tir_spv_cont.yiri`が直します。

`spv.yiri`は、TIRに依存しないSPIR-Vライターです。命令をSPIR-Vが定めた順に集め、バイナリとして書き出すか、アセンブリとして表示します。命令の番号と名前は`spv_ops.yiri`にあります。`scripts/gen-spv-ops.py`がKhronosの文法ファイルから生成したものなので、手で変更しないでください。

### HLSLとDXIL

`tir_hlsl.yiri`がTIRをHLSLに変換します。ブロックから`if`、ループ、`switch`を復元し、1回しか使わない値は式の中に直接書きます。HLSLの予約語、型、組み込み関数と重複する名前は変えます。上の`twice`は次のようになります。

```hlsl
// ...
    if (_1 < _2)
    {
        dst[_1] = (src[_1] * 2.0f);
    }
```

HLSLの構造体の配置は、std430とは違います。`tir_hlsl_lay.yiri`は、必要な場所にパディングフィールド`yiri_pad<n>`を入れて、オフセットと`stride`をマニフェストに合わせます。合わせられないリソースは、`--target hlsl`と`--target dxil`のときに`hlsl_new.yiri`が拒否します。どのリソースがそうなるかは、[ホスト契約](host-contract.md#要素の配置とstride)で説明しています。スレッドグループが大きすぎるカーネルや終わらないカーネルのように、D3D12が受け付けないほかのカーネルも、ここで拒否します。

`hlsl_new.yiri`がファイルを書き出します。`--target hlsl`では、すべてのエントリポイントを1つのファイルに書き出します。`--target dxil`では、エントリポイントごとにHLSLを一時的に書き出し、`dxc -T cs_6_5 -E <entry> -HV 2021`でコンパイルしてから削除します。カーネルが`half`を使うなら、`-enable-16bit-types`を加えます。

HLSLのエントリポイントの名前は、カーネルの名前です。`linear`のように、`dxc`がエントリポイントとして受け付けない名前の場合、`--target dxil`は一時的なHLSLと`-E`でのみ別の名前を使い、`--target hlsl`はエラーとして拒否します。

### マニフェスト

`tir_wave_man.yiri`が[マニフェスト](host-contract.md#マニフェストのフィールド)を作ります。最適化する前のTIRを調べるので、カーネルが名前を使ったリソースは、最適化がそのアクセスをすべて削除しても、`bindings[]`に残ります。

マニフェストファイルは、シェーダーの後に書き出します。書き出せないファイルがあれば、その実行で書き出したシェーダーとマニフェストを削除します。コンパイルに失敗すると、同じプレフィックスのマニフェストを、前回のコンパイルのものも含めて削除します。そのため、マニフェストがあれば、そこに書かれたシェーダーもすべてあり、前のコンパイルが残したシェーダーを、合わないマニフェストと一緒に使ってしまうことはありません。

### そのほかのファイル

| ファイル | 内容 |
|---|---|
| `types.yiri` | 型の名前を読み取る関数と、メモリ配置のサイズ |
| `lower.yiri`、`low_diag.yiri` | コンパイルと`--check`が共通で通る段階と、その段階の診断メッセージ |
| `kernel.yiri` | カーネルから作られるエントリポイントとステージの名前、HLSLの予約語の一覧 |
| `util.yiri` | 文字列とファイルを扱う補助関数 |
| `tir_selftest.yiri`、`tir_spv_selftest.yiri`、`tir_hlsl_selftest.yiri` | `yiric`に組み込まれた自己テスト |

## wavefrontカーネルを分割する方法

1つのmegakernelを複数のステージに変える処理は、TIRで行います。`tir_wave_cut.yiri`が、分割する位置と、ステージの間で渡す値を決め、`tir_wave.yiri`がステージを作ります。最適化する前なので、ローカル変数はすべて`var`として残っています。そのため、あるステージから次のステージに渡る値は、必ず`var`を通ります。

どのステージがどの順序で実行されるかは、言語リファレンスの[コンパイラが作るステージ](language.md#コンパイラが作るステージ)で説明しています。ここでは、それがカーネルからどのように作られるかを説明します。例に使うカーネルは`examples/wavefront-sort.yiri`で、分割した結果は次のコマンドで見られます。

```bash
yiric examples/wavefront-sort.yiri --emit-tir-wave --opt 1
```

### 分割する位置

カーネルの本体の最も外側にあって、`trace`を含む最後のループが、バウンスループです。コンパイラは、このループの反復回数を数え、マニフェストの`bounces`に書きます。ステージはループの条件を検査せず、ホストが`bounces`の回数だけ繰り返します。そのため、回数はコンパイル時に分かる必要があります。どのようなループを数えられるかは、言語リファレンスの[バウンス数](language.md#バウンス数)で説明しています。

| カーネルの部分 | ステージ |
|---|---|
| バウンスループの前 | `init` |
| バウンスループの本体の最初からソートキーまでと、ミス側 | `generate` |
| ソートキーの次から本体の終わりまで | `shade` |
| バウンスループの後 | `resolve` |

`sort: "none"`では、本体を分割せず、1つの`bounce`にします。

ステージは、元のカーネルから、表の部分に当たるブロックを複製した関数です。先頭には、レイの番号を求め、レイの状態を読み取るコードが付きます。その部分から外に出る分岐は、状態を書き込んで終わるコードに変わります。

| カーネルでは | ステージでは |
|---|---|
| 本体の終わり、`continue` | ループの`step`を実行し、変わった状態を書き込んで終わります。`step`を入れるのは、後で読み取る値を変えるときか、バッファやイメージに書き込むときだけです |
| バウンスループの`break` | 状態を書き込み、経路が終わったという印を付けます。このレイは`resolve`だけを実行します |
| `return` | レイが終わったという印を付けます。このレイは`resolve`も実行しません |
| ソートキーの次 | 状態を書き込み、ヒットをキューに入れます |

印は、状態の`yiri_alive`フィールドに残ります。1は経路が続いているレイ、0は`break`で経路が終わったレイ、2は`return`で終わったレイです。`generate`と`bounce`は、このフィールドを最初に読み取り、経路が続いていないレイなら、残りの状態を読み取らずに終わります。

ray queryは、1回のシェーダーの実行の中にしか存在しないので、ステージの間では渡せません。あるステージでトレースしたray queryを別のステージで読み取るカーネルは、`tir_wave_rq.yiri`が見つけてエラーとして報告します。トレースせずに読み取る実行経路が一部だけなら、警告します。

### レイの状態

分割する位置ごとに、それより後で再び読み取られる可能性のある変数を見つけ、レイの状態のフィールドにします。構造体の変数は、フィールドごとに別々に扱います。例のカーネルの状態は次のとおりで、64バイトです。

```text
struct YiriRayState_path_trace { state_throughput: f32x3, yiri_alive: u32, state_accum: f32x3, pos: f32x3, dir: f32x3 }
```

- 変数`idx`はありません。ループの前で1回だけ決まり、`@dispatch_id`から8個以下の命令で求め直せる値は、ステージごとに計算し直します。浮動小数点演算を含む値は、計算し直さずに状態に入れます。別々にコンパイルしたシェーダーでは、ドライバーが乗算と加算を違う形でまとめることがあり、megakernelと最後のビットが違ってしまう可能性があるからです。
- ループ変数`bounce`もありません。本体とループの後で読み取らないからです。
- フィールドの順序はソースと違います。std430の配置で、隙間が少なくなる順に置きます。ここでは、`yiri_alive`が`float3`の後の4バイトを埋めています。

ステージは、必要なフィールドだけを読み取り、変わる可能性のあるフィールドだけを書き込みます。状態全体を書き込むのは`init`だけです。次は`resolve`です。ソースの位置は省きました。状態から読み取るのは`state_accum`だけです。

```text
fn path_trace_resolve() -> void kernel(64, 1, 1) {
^0:
    %0 = load u32x3 @dispatch_id
    %1 = extract u32 %0, 0
    %2 = buf_len u32 @yiri_path_trace_state
    %3 = ge bool %1, %2
    selection_merge ^2
    br_cond %3, ^1, ^2
^1:
    ret
^2:
    %4 = res_elem ptr<storage_buffer, YiriRayState_path_trace> @yiri_path_trace_state, %1
    %5 = access ptr<storage_buffer, f32x3> %4, i32 2
    %6 = load f32x3 %5
    %7 = extract f32 %6, 0
    %8 = extract f32 %6, 1
    %9 = extract f32 %6, 2
    %10 = construct f32x4 %7, %8, %9, f32 1.0
    %11 = res_elem ptr<storage_buffer, f32x4> @radiance, %1
    store %11, %10
    ret
}
```

先頭の比較は、レイ数を超えるスレッドを除外するものです。レイ数は、バインドされた状態バッファのサイズから求めます。

### キューとソート

`generate`は、ヒットごとに1つのワークアイテムをキューに入れます。ワークアイテムに入るのは、レイの番号、ソートキー、そして、ヒットの値のうち`shade`が読み取るものだけです。例のカーネルで、ソートキーの後に読み取るのは`h.t`だけです。

```text
struct YiriWorkItem_path_trace { ray_index: u32, sort_key: u32, hit_t: f32 }
```

ソートは計数ソートです。`sort_count`がバケットごとにワークアイテムを数え、`sort_offsets`がバケットの開始位置を求め、`sort_scatter`がワークアイテムをバケットの順に移します。バケットは`sort_key % sort_buckets`です。バケットの中の順序は決まっていませんが、ワークアイテムごとにレイの番号があるので、結果は同じです。

キューの中の位置は、アトミック加算で確保します。同じウェーブ(Vulkanではサブグループ)のレーンは、それぞれが加算するのではなく、レーンの数を一度に加算してから位置を分け合います。ソートでは、キーが同じレーンどうしが、このようにまとめて加算します。まとめるレーンが1つしかないキーが現れると、残りのレーンはそれぞれが加算します。`--wave-queue parity`では、最初からそれぞれが加算し、ウェーブ演算を使いません。

2つのスケジュールは、レイごとに同じ演算を同じ順序で行うので、結果は同じです。例外は、言語リファレンスの[2つのスケジュールの違い](language.md#2つのスケジュールの違い)にあります。

## ブートストラップ

`yiric`はyiriで書かれているので、それを最初にコンパイルするコンパイラが別に必要です。この役割だけを担う小さなコンパイラがC++で書かれており、`cpp/src/`にあります。これをシードコンパイラと呼びます。そのため、ビルドに必要なのは、CMakeとC++20のコンパイラだけです。

```text
cpp/src/                     --(C++ compiler)--> yiric_seed
selfhost/compiler/main.yiri  --(yiric_seed)----> stage1.cpp  --(C++ compiler)--> yiric_stage1
selfhost/compiler/main.yiri  --(yiric_stage1)--> stage2.cpp  --(C++ compiler)--> yiric
```

1. C++で書かれたシード`yiric_seed`をビルドします。
2. シードが、コンパイラのソースをC++ファイル`stage1.cpp`に変換します。これをビルドしたものが`yiric_stage1`です。
3. `yiric_stage1`が、同じソースを`stage2.cpp`に変換します。2つのファイルが1バイトでも違うと、ビルドは失敗します。
4. `stage2.cpp`をビルドしたものが`yiric`です。

手順3の比較では、yiriで書かれたコンパイラが、自分のソースをシードとまったく同じように変換することを確認します。中間ファイルは、ビルドフォルダーの`bootstrap/`に残ります。順序は`cmake/YiriBootstrap.cmake`にあります。

この構造のため、コンパイラのソースには制約があります。

- シードが対応している構文だけを使います。シードは、ホストプロファイルの`--target cpp`だけを行い、`switch`、`do … while`、配列`T[N]`、`++`、`%=`には対応していません。これらをコンパイルするコードはコンパイラに入れられますが、そのコード自体をこれらの構文で書くことはできません。
- C++を書き出すコードが2つあります。シードのものは`cpp/src/host_emit.cpp`、コンパイラのものは`hostcpp.yiri`です。一方を変更したら、もう一方も同じ結果を出すように変更します。

出力されたC++は、`cpp/include/yiri_host_rt.hpp`と`cpp/src/host_rt.cpp`を使います。文字列、`vec`、`map`、ファイルの読み書き、ほかのプログラムの実行は、ここにあります。

### `yiri_jit`

ホストプロファイルのプログラムを、C++に変換せずに直接実行するインタープリターです。実験的なツールで、CMakeに`-DYIRI_BUILD_JIT=ON`を指定したときだけビルドされます。コンパイラのソースを変更した後、ビルドし直さずに試せます。最初の引数が実行するプログラムで、残りはそのプログラムの引数です。

```bash
./build/yiri_jit selfhost/compiler/main.yiri examples/visibility.yiri -o out/vis
```

コードは`cpp/vm/`にあります。ソースの読み込みにはシードのパーサーを使うので、シードが対応していない構文はここでも使えません。

## ランタイムとプログラム

`yiri::manifest`(`cpp/manifest/`)は、マニフェストを読み込み、矛盾がないかどうかを検査し、入力のサイズからバッファのサイズとディスパッチの一覧を計算します。GPU APIを使わないので、どのエンジンにも組み込めます。使い方は[ホスト契約](host-contract.md#yiriplan_kernel)にあります。

リファレンスランタイムは、その計画を実際に実行します。テスト、ベンチマーク、ビューアーは、これを使って動きます。独自のレンダラーがあるエンジンでは、使わなくてもかまいません。

| 処理 | `cpp/runtime/vk/` | `cpp/runtime/dx12/` |
|---|---|---|
| デバイス、バッファ、テクスチャ、サンプラー | `gpu.cpp` | `device.cpp` |
| パイプライン、バインディング、ディスパッチの記録 | `compute.cpp` | `pipeline.cpp` |
| マニフェストからのステージと生成バッファの作成 | `staged.cpp` | `staged.cpp` |
| サブミットと待機、データのアップロードと読み取り | `gpu.cpp` | `submit.cpp` |
| シェーダーが要求する機能とデバイスの照合 | `features.hpp` | `features.hpp` |
| サブミットする前の検査 | `guard.cpp` | `submit.cpp` |
| 止まったステージの特定、ドライバーのエラー情報 | `trace.cpp` | |
| デバッグレイヤー | | `debug.cpp` |

最後の3行は、[GPUが止まるとき、デバイスを失うとき](gpu-tracking.md)で説明しています。D3D12ランタイムは、Windowsでのみビルドされます。

デバイスにない機能を使うシェーダーは、ドライバーに渡しません。ステージを作るときに、その機能の名前を示して失敗します。

| プログラム | 役割 |
|---|---|
| `yiri` | `yiric`をインストールして実行します。マニフェストを検査し、内容を表示します。使用中のコンピューターでコンパイルと実行ができるかどうかを表示します |
| `yiri_bench` | yiriが作ったシェーダーを手書きのHLSLと比較します。また、同じカーネルを2つのスケジュールで実行し、時間と結果を比較します |
| `yiri_dx12_smoke` | 1つのカーネルをD3D12で試しに実行します。Windowsでのみビルドされます |
| `yiri_dx12_wave_smoke` | 同じカーネルの2つのスケジュールをD3D12で実行し、時間と結果を比較します。Windowsでのみビルドされます |
| `yiri_view`、`yiri_dx12_view` | シーンをウィンドウに描画します。Windowsでのみビルドされます |

`yiric`と`yiri`は、C++ランタイムを組み込んだ形でビルドします(`cmake/YiriStaticRuntime.cmake`)。そのため、Visual C++再頒布可能パッケージのないコンピューターでも実行できます。

## テスト

CTestで実行します。

```bash
ctest --test-dir build -C Release -LE runtime -j 4            # GPUが不要なすべてのテスト
ctest --test-dir build -C Release -L conformance -j 4         # ラベル1つ
ctest --test-dir build -C Release -R reg.kernel.loop-bound    # 名前で選択
```

テストにはラベルが付いています。1つのテストに複数のラベルが付くこともあります。

| ラベル | 確認すること |
|---|---|
| `conformance` | サンプルとベンチマークのカーネルの出力が、ゴールデンファイルと同じかどうか。誤ったソースから、決められた診断メッセージが出るかどうか。`tests/conformance/` |
| `regression` | 機能を1つずつ扱う小さなカーネル、診断メッセージ、コマンドラインオプション、スケジュール。`tests/regression/` |
| `corpus`、`diagnostics`、`schedule` | 上の2つを内容で分けたもの。順に、ゴールデンファイルと比較するカーネル、診断メッセージ、wavefrontカーネルのマニフェストとステージです |
| `stage1` | 上のものを`yiric_stage1`でもう一度実行したもの |
| `spirv` | リポジトリのカーネルをすべてコンパイルし、`spirv-val`で検査します |
| `dxil` | リポジトリのカーネルをすべて`dxc`でコンパイルし、DXILの`stride`をマニフェストと比較します |
| `runtime` | リファレンスランタイムを使ってGPUで実行し、結果を確認します |
| `cli` | コマンドラインプログラム`yiric`と`yiri` |
| `jit` | `yiri_jit`が`yiric`と同じ出力と診断メッセージを出すかどうか |

ゴールデンファイルは、保存しておいた出力です。カーネルごとに、SPIR-Vアセンブリ(`.spvasm`)、マニフェスト(`.yiri.json`)、AST(`.xml`)があります。テストは、現在の出力がゴールデンファイルと1文字も違わないことを確認し、XMLを`--from-xml`でコンパイルし直した結果も同じであることを確認します。ゴールデンファイルで分かるのは、出力が変わったということだけです。新しい出力が正しいかどうかは、`spirv-val`と`dxc`での検査と、GPUでの実行によって確認します。

ゴールデンファイルと比較せずに、規則を直接確認するテストもあります。

- `wave_state_selfcheck`は、分割したステージを読み取り、それより前に書き込まれていない状態フィールドを読み取るステージがないかを調べます。コンパイラの解析は使わず、別に書いたPythonプログラム`scripts/tir-wave-selfcheck.py`が行います。
- `bootstrap_fixed_point`は、`stage1.cpp`と`stage2.cpp`を比較します。
- `reg.cli.check_compiler_itself`は、コンパイラのソースを`yiric --check`で検査します。シードは型を検査しないからです。
- `program_imports`は、`yiric`と`yiri`が、別にインストールする必要のあるC++ランタイムを呼び出していないことを確認します。

`tests/gate-count.txt`には、登録されるべきテストの数が書かれています。登録された数がこれより少ないと、CMakeの構成に失敗します。合格率だけを見ても、なくなったテストには気付けないからです。`spirv-val`、`dxc`、Python、Node.js、Vulkan SDKがなければ、それを必要とするテストは登録されず、構成するときにその名前が表示されます。

CI(`.github/workflows/ci.yml`)は、UbuntuのGCCとClang、WindowsのMSVC、macOSのClangでビルドしてテストし、LinuxではAddressSanitizerとUndefinedBehaviorSanitizerを有効にしたビルドもテストします。UbuntuのGCCとClang、WindowsのMSVCのジョブは、Vulkan SDKをインストールするので、Vulkanランタイムをビルドし、`spirv`と`dxil`のテストも実行します。これらのマシンにはGPUがないため、`runtime`のテストは、GPUのあるマシンで別に実行する必要があります。GPUのテストとベンチマークは、AMD Radeon RX 9070 XTでしか実行していません。

## 変更する場所を探す

| 変えるもの | ファイル |
|---|---|
| 構文 | `lexer.yiri`、`parser.yiri`、`xml.yiri`、`tools/vscode-yiri/syntaxes/` |
| 名前と型の規則、診断メッセージ | `sema.yiri`、`types.yiri`、`const_rec.yiri`(再帰) |
| 組み込み関数 | `sema.yiri`(型)、`tir_build_expr.yiri`、`tir_verify.yiri`、`tir_opt_fold.yiri`(定数の計算)、`tir_spv.yiri`、`tir_hlsl.yiri` |
| 最適化 | `tir_opt.yiri`と`tir_opt_*.yiri` |
| SPIR-Vの出力 | `tir_spv.yiri`、`tir_spv_ty.yiri`、`tir_spv_cont.yiri`、`spv.yiri` |
| HLSLとDXILの出力 | `tir_hlsl.yiri`、`tir_hlsl_lay.yiri`、`hlsl_new.yiri` |
| ステージに分割する規則、レイの状態 | `tir_wave_cut.yiri`、`tir_wave_rq.yiri`(ray query) |
| ステージのコード、キューとソート | `tir_wave.yiri` |
| マニフェストのフィールド | `tir_wave_man.yiri`、`schema/`、`cpp/include/yiri/manifest.hpp`、`cpp/manifest/` |
| バッファのサイズとディスパッチ計画 | `cpp/manifest/manifest.cpp` |
| `yiric`のオプション | `main.yiri` |
| `yiri`のコマンド | `cpp/cli/main.cpp` |
| ホストプロファイル | `cpp/src/`、`hostcpp.yiri`、`cpp/include/yiri_host_rt.hpp`、`cpp/vm/` |
