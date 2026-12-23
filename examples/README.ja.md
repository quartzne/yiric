# サンプル

小さなカーネルが12個あります。前のカーネルで学んだことを後のカーネルで使うので、下の順に読んでください。文法を調べるときは[言語リファレンス](../docs/ja/language.md)を、コンパイル結果をエンジンに組み込むときは[ホスト契約](../docs/ja/host-contract.md)を参照してください。

## コンパイル

リポジトリをビルドすると、`yiric`は`build/`の直下にできます。PowerShellでも、同じコマンドをそのまま使えます。

```bash
./build/yiric examples/visibility.yiri -o out/visibility
```

`out/visibility.trace_visibility.spv`と`out/visibility.yiri.json`ができます。前者はカーネル`trace_visibility`のSPIR-V、後者はホストが読み込むマニフェストです。`out/`がなければ作ります。12個のカーネルはすべて、`--target spirv`でも`--target dxil`でも、警告なしにコンパイルできます。`--target dxil`にはdxcが必要です。

同じカーネルを、別の形で見ることもできます。

```bash
./build/yiric examples/visibility.yiri --check
./build/yiric examples/visibility.yiri --emit-spvasm -o out/visibility
./build/yiric examples/visibility.yiri --target hlsl --emit-hlsl -o out/visibility
```

`--check`は、検査だけを行い、ファイルを書き出しません。`--emit-spvasm`はSPIR-Vアセンブリを、`--emit-hlsl`はHLSLを、標準出力にも表示します。

## 読む順序

| | ファイル | 学べること |
|---:|---|---|
| 1 | [visibility.yiri](visibility.yiri) | カーネルの形、リソース、1本のレイ |
| 2 | [closest-hit.yiri](closest-hit.yiri) | ヒットから読み取れる値 |
| 3 | [hitscan.yiri](hitscan.yiri) | ホストが渡す始点と方向 |
| 4 | [structs.yiri](structs.yiri) | 構造体と関数 |
| 5 | [view-primary.yiri](view-primary.yiri) | カメラの定数、出力テクスチャ、画面サイズのディスパッチ |
| 6 | [megakernel-path.yiri](megakernel-path.yiri) | バウンスループ |
| 7 | [wavefront-fused.yiri](wavefront-fused.yiri) | スケジュールを変える1行 |
| 8 | [wavefront-sort.yiri](wavefront-sort.yiri) | レイのソートとソートキー |
| 9 | [sample-texture.yiri](sample-texture.yiri) | テクスチャ、サンプラー、レイを使わないカーネル |
| 10 | [arrays.yiri](arrays.yiri) | 固定長配列と定数テーブル |
| 11 | [uniform.yiri](uniform.yiri) | `@uniform`の検査 |
| 12 | [wave.yiri](wave.yiri) | ウェーブ関数 |

## レイを飛ばす

### visibility.yiri

点ごとに、上に向けてシャドウレイを1本飛ばし、遮られれば0を、遮られなければ1を書き込みます。ファイルの先頭にある3つの`resource`が、カーネルが受け取るもののすべてです。宣言した順にバインディング番号が付くので、`scene`が0番、`origins`が1番、`visibility`が2番です。`@kernel`を付けた関数がエントリポイントで、`@numthreads(64, 1, 1)`がスレッドグループのサイズ、`@dispatch_id`がスレッドの番号です。

レイを飛ばすサンプルでは、この部分はすべて同じ形です。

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

`q.trace`でレイを設定し、`q.proceed`で加速構造をたどります。不透明な三角形は、デバイスが自動でヒットとして受け入れます。`q.proceed`が`true`を返すのは、カーネルが判断しなければならない候補が見つかったときです。このループは、不透明でない三角形もすべてヒットとして受け入れます。ループが終わると、最も近いヒットがあるかどうかが`q.committed()`で分かります。

[visibility.yiri.json](visibility.yiri.json)は、このカーネルをコンパイルすると出力されるマニフェストです。

### closest-hit.yiri

`q.committed_hit()`が返す値を、バッファに書き込みます。フィールドは、距離`t`、三角形の番号`primitive`、インスタンスの番号`instance`、重心座標`bary`です。整数を`float4`に入れるために、`float(h.primitive)`で変換します。ミスしたレイでは、`t`の位置に-1を書き込みます。

### hitscan.yiri

始点だけでなく、方向もバッファで受け取ります。ゲームのコードが作ったレイの束を、GPUでまとめて判定するときの形です。結果は、距離、インスタンスの番号、三角形の番号です。

### structs.yiri

シェーディングを関数に切り出します。`struct Surface`を宣言し、`Surface(tint, 0.25)`のように、フィールドの順に値を渡して作ります。`surface_for`は構造体を返し、`schlick`はスカラーを受け取って返します。`let`で作った変数には再び代入できるので、`color`はミスしたときの色から始まり、ヒットしたときだけ変わります。

## 画面に描画する

### view-primary.yiri

カメラからピクセルごとにレイを飛ばし、ヒットした位置から、太陽に向けてシャドウレイをもう1本飛ばします。

- カメラは`constant<CameraParams>`で受け取ります。`params`には、幅、高さ、垂直視野角の半分のタンジェントが入っています。マニフェストの`stride`は、このブロックのサイズである80バイトです。
- 結果は、`rwtexture2d<float4>`に`radiance[pix] = …`で書き込みます。`pix`は`uint2`です。
- `@numthreads(8, 8, 1)`なので、マニフェストの`dispatch`が`extent`になります。ホストは、レイ数ではなく、幅と高さからグループ数を決めます。画面サイズが8の倍数でなければ、画面の外側のスレッドができます。そのため、カーネルは最初に`dtid`をサイズと比べ、外側なら処理をせずに戻ります。

Vulkanとray queryに対応したデバイスがあれば、このカーネルでSponzaを描画できます。Vulkan SDKのある環境で`yiri_bench`をビルドしてから、`scripts/view-sponza.sh`(Windowsでは`scripts/view-sponza.ps1`)を実行すると、`build/bench/view_primary.bmp`が出力されます。最初に実行するときは、`curl`でシーンのファイルをダウンロードします。

## 同じアルゴリズム、違うスケジュール

6番から8番までは、本体が同じパストレーサーです。カーネルの本体には、1本のレイが行う処理だけを書きます。GPUでどのように分けて実行するかは、アノテーションが決めます。

### megakernel-path.yiri

バウンスループが、レイを最大4回飛ばします。ミスすると、空の色を足して`break`で終わります。ヒットすると、`throughput`に表面の色を掛け、次のレイの始点と方向を決めます。アノテーションがないので、ループ全体が1つのシェーダーになります。

### wavefront-fused.yiri

カーネルに1行追加します。

```yiri
// ...
@wavefront(queue: "hits", sort: "none")
```

コンパイラは、カーネルを`init`、`bounce`、`resolve`の3つのステージに分割します。`bounce`は1回のバウンスのレイとシェーディングを担当し、ホストはこれを4回ディスパッチします。次のステージで使われる値は、コンパイラが作ったバッファに入れて渡されます。

### wavefront-sort.yiri

ソートを有効にし、何でソートするかを書きます。

```yiri
// ...
@wavefront(queue: "hits", sort: "material")
// ...
let h = q.committed_hit();
@sort_key let mat = material_ids[h.primitive];
```

ステージは9つに増えます。バウンスごとに、レイを飛ばしてヒットだけをキューに入れ、`mat`でソートしてから、シェーディングします。同じマテリアルのヒットが隣り合うので、1つのウェーブ(Vulkanではサブグループ)のスレッドは、たいてい同じコードを実行します。`@sort_key`は、`committed_hit()`の直後の`let`に付けます。型は`uint`でなければなりません。

ソートバケットは、既定では8個です。キーをバケット数で割った剰余でバケットを選びます。マテリアルがもっと多ければ、`sort_buckets: 32`のように数を書きます。上限は1024で、`--target dxil`では255です。

| | megakernel-path | wavefront-fused | wavefront-sort |
|---|---|---|---|
| ステージ | 1 | 3 | 9 |
| 1フレームのディスパッチ | 1 | 6 | 19 |
| コンパイラが作ったバッファ | なし | レイの状態 | レイの状態、2つのキュー、キューヘッダー、間接引数 |

wavefront-sortでは、1回のバウンスのディスパッチは4回です。バウンスの残り3つのステージは、このカーネルでは、することがほとんど、またはまったくありません。いつ省けばよいかは、マニフェストがホストに伝えます。

どれが速いかは、シェーディングのコストとシーンによって決まります。測定したデバイス(AMD RX 9070 XT)では、シェーディングがこのサンプルのように軽ければmegakernelが、マテリアルごとにコストが大きく違えばソートするほうが高速でした。測定値は[README](../README.ja.md)にあります。ソースを変えずに2つのスケジュールを比較するには、`@wavefront`を無視する`--schedule megakernel`を使います。

```bash
./build/yiric examples/wavefront-sort.yiri -o out/wf
./build/yiric examples/wavefront-sort.yiri --schedule megakernel -o out/wf_mega
./build/yiri list out/wf.yiri.json
./build/yiri plan out/wf.yiri.json --rays 2073600
```

`list`はステージを、`plan`は割り当てるバイト数とディスパッチの順序を表示します。この節の3つのカーネルを`--schedule megakernel`でコンパイルすると、バイト単位で同じSPIR-Vが出力されます。

## そのほかの言語機能

### sample-texture.yiri

レイも加速構造も使わないコンピュートカーネルです。`texture2d<float4>`を`sampler`で読み取り、8×8の`rwtexture2d<float4>`に書き込みます。本体を1回だけ実行する`for`と、その中の`continue`は、文法を示すために入れたものです。

### arrays.yiri

横方向の5タップのぼかしフィルターです。重みはモジュール定数`B3`にテーブルとして置き、読み取ったタップはローカル配列`taps`に入れます。配列とベクトルの添字には変数を使えます。範囲を超えた添字は、最後の要素を指します。定数の添字が範囲を超えると、コンパイルエラーになります。

テクスチャ座標は、自動ではクランプされません。そのため、`src.size()`でイメージのサイズを調べ、座標を`clamp`でクランプします。左端と右端では、最も端のテクセルを繰り返し読み取ります。イメージの外側のスレッドは、カーネルの最初で戻ります。

### uniform.yiri

`@uniform`は、その値がすべてのスレッドで同じであることを示す印です。同じでなければ、コンパイラが警告します。サンプルの`64u`を`dtid.y + 64u`に変えると、``warning: `@uniform` binding has a varying initializer``と表示されます。

### wave.yiri

`wave_lane()`はウェーブの中での番号、`wave_active_sum(1u)`は、同じウェーブで現在一緒に実行されているスレッドの数です。ウェーブのサイズはデバイスが決めるので、結果もデバイスごとに違います。

## ベンチマークのカーネル

`bench/kernels/`には、`yiri_bench`が測定するカーネルがあります。`path_trace_wavefront.yiri`は`wavefront-sort.yiri`と、`path_trace_nosort.yiri`は`wavefront-fused.yiri`と同じ計算です。`path_trace_heavy.yiri`は、マテリアルごとにシェーディングのコストが違います。そのコストは、ホストがバッファで調節します。
