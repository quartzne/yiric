# はじめに

yiriのインストールから始めて、カーネルを1つコンパイルし、一緒に出力されたマニフェストを読み、バウンスのあるカーネルをwavefrontスケジュールに変えるところまで進みます。HLSLやGLSLでray queryを使ったことがある人向けのドキュメントです。コンパイルしかしないので、GPUはなくてもかまいません。

## 1. インストールする

インストールするのは、コンパイラ`yiric`とツール`yiri`の2つのプログラムです。SPIR-Vは`yiric`が直接書き出すので、ほかのシェーダーコンパイラは必要ありません。

**Windows**: [リリースページ](https://github.com/quartzne/yiric/releases)から`yiri-cli-v1-windows-x64-setup.exe`をダウンロードし、起動します。インストーラーには署名がないので、初めて起動するときにWindowsが警告を表示します。「詳細情報」、「実行」の順に選んでください。インストールが終わったら、新しいターミナルを開きます。

**Linux**: 同じページから`yiri-cli-v1-linux-x64.tar.gz`をダウンロードして展開し、そのフォルダーでインストールします。Ubuntu 22.04と、glibcのバージョンがそれ以上(2.35以降)のディストリビューションで実行できます。

```bash
tar -xzf yiri-cli-v1-linux-x64.tar.gz
cd yiri-cli-v1-linux-x64
./yiri install
```

インストールの最後に、`yiri install`が`. "$HOME/.yiri/env"`の1行を表示します。この行をシェルの起動ファイル(`~/.bashrc`または`~/.zshrc`)に追加し、新しいターミナルを開いてください。

**ソースからビルドする場合**: macOS(このバージョンはテストしていません)で使うときや、yiriを自分でビルドするときは、C++20のコンパイラとCMake 3.20以降が必要です。

```bash
git clone https://github.com/quartzne/yiric
cd yiric
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --target yiri
./build/yiri install
```

Windowsでは、PowerShellで実行してください。`--target yiri`は、`yiric`と`yiri`だけをビルドし、数分かかります。`yiri install`は、この2つをユーザーフォルダーにコピーします。Windowsでは`PATH`にも追加するので、新しいターミナルを開くだけで使えます。macOSとLinuxでは、起動ファイルに追加する行を表示します。インストールせずに進める場合は、以下の`yiric`と`yiri`を`./build/yiric`と`./build/yiri`に読み替えてください。

正しく動くかどうかを確認します。

```text
$ yiric --version
yiric v1 (language v1)
```

## 2. 最初のカーネル

インストールした場合は、好きな作業ディレクトリに移動して始めてもかまいません。

```bash
yiri init hello
```

`hello/kernel.yiri`ができます。

```yiri
resource scene: accel;
resource origins: buffer<float4>;
resource visibility: buffer<uint>;

@kernel
@numthreads(64, 1, 1)
fn trace_visibility(@dispatch_id dtid: uint3) {
    let idx = dtid.x;
    let o = origins[idx];
    let r = ray_make(o.xyz, 0.001, float3(0.0, 1.0, 0.0), 1000.0);
    let q = ray_query();
    q.trace(scene, flags: 0u, mask: 0xFFu, r);
    while q.proceed() {
        if q.candidate_is_nonopaque_triangle() {
            q.commit_candidate();
        }
    }
    visibility[idx] = q.committed() ? 0u : 1u;
}
```

レイごとに、`origins`から始点を読み取り、上に向けてレイを飛ばします。何かにヒットすれば0を、ヒットしなければ1を書き込みます。

- `resource`は、エンジンがバインドするリソースです。宣言した順にバインディング番号が付きます。`scene`が0番、`origins`が1番、`visibility`が2番です。
- `@kernel`を付けた関数がエントリポイントです。`@numthreads`はスレッドグループのサイズで、`@dispatch_id`はHLSLの`SV_DispatchThreadID`と同じです。
- `let`で宣言した変数は、後で値を変えられます。型を書かなければ、初期値の型になります。
- `ray_query()`から`while`ループまでは、ray queryの決まった書き方です。不透明な三角形は、GPUが自動で受け入れます。不透明でない三角形を受け入れるかどうかは、ループの本体で決めます。このカーネルは、すべて受け入れます。

## 3. 検査してコンパイルする

```bash
yiric hello/kernel.yiri --check
```

問題がなければ、何も表示しません。最後の文の`visibility`を`visibilty`と書き間違えると、次のように表示されます。

```text
hello/kernel.yiri:18:5: error: undefined name `visibilty`
yiric: 1 error(s), 0 warning(s)
```

次に、コンパイルします。`-o`には、出力ファイル名の先頭の部分を指定します。`out`ディレクトリがなければ作ります。

```bash
yiric hello/kernel.yiri -o out/hello
```

| ファイル | 内容 |
|---|---|
| `out/hello.trace_visibility.spv` | エントリポイント`trace_visibility`のSPIR-V |
| `out/hello.yiri.json` | マニフェスト |

D3D12で使うDXILは、`--target dxil`を加えると出力されます。この場合は`dxc`が必要です。`yiri doctor`は、DXILまでコンパイルできるかどうかを実際に試し、できなければ、何をインストールすればよいかを示します。

## 4. マニフェストを読む

マニフェストは、エンジンがこのカーネルを実行するのに必要な情報を記述したJSONです。

```json
{
  "schema": 1,
  "kernels": [
    {
      "name": "trace_visibility",
      "schedule": "megakernel",
      "numthreads": [64, 1, 1],
      "stages": [
        { "entry": "trace_visibility", "dispatch": "rays", "per_bounce": false }
      ],
      "bindings": [
        { "slot": 0, "name": "scene", "kind": "accel", "generated": false },
        { "slot": 1, "name": "origins", "kind": "buffer", "stride": 16, "generated": false },
        { "slot": 2, "name": "visibility", "kind": "buffer", "stride": 4, "generated": false }
      ]
    }
  ]
}
```

- `bindings`は、バインドするリソースです。`slot`は、Vulkanではディスクリプタセット0のbinding番号です。`stride`は要素1つのバイト数なので、レイがN本なら、`origins`には16 × Nバイト、`visibility`には4 × Nバイトを割り当てます。
- `stages`は、ディスパッチするエントリポイントです。`dispatch`が`rays`なら、グループ数は、レイ数を`numthreads`の最初の値で割って切り上げた数です。レイが1,048,576本なら、16,384グループです。

`yiri plan`は、この計算を代わりに行います。

```text
$ yiri plan out/hello.yiri.json --rays 1048576
kernel trace_visibility schedule megakernel
required scene origins visibility
sequence trace_visibility
```

`required`はエンジンが用意するリソースの名前で、`sequence`はディスパッチの順序です。ステージが1つしかないので、まだ見るところは多くありません。

## 5. バウンスのあるカーネル

次のソースを`path.yiri`という名前で保存します。1本の経路を、最大4回バウンスさせながら追います。

```yiri
resource scene: accel;
resource origins: buffer<float4>;
resource material_ids: buffer<uint>;
resource albedo: buffer<float4>;
resource radiance: buffer<float4>;

const MAX_BOUNCE = 4;

fn sky(dir: float3) -> float3 {
    let t = saturate(dir.y * 0.5 + 0.5);
    return lerp(float3(1.0, 1.0, 1.0), float3(0.5, 0.7, 1.0), t);
}

@kernel
@numthreads(64, 1, 1)
fn path_trace(@dispatch_id dtid: uint3) {
    let pos = origins[dtid.x].xyz;
    let dir = float3(0.0, 1.0, 0.0);
    let throughput = float3(1.0, 1.0, 1.0);
    let light = float3(0.0, 0.0, 0.0);

    for (let bounce = 0; bounce < MAX_BOUNCE; bounce += 1) {
        let q = ray_query();
        q.trace(scene, flags: 0u, mask: 0xFFu, ray_make(pos, 0.001, dir, 1000.0));
        while q.proceed() {
            if q.candidate_is_nonopaque_triangle() {
                q.commit_candidate();
            }
        }

        if !q.committed() {
            light = throughput * sky(dir);
            break;
        } else {
            let h = q.committed_hit();
            let mat = material_ids[h.primitive];
            throughput *= albedo[mat].xyz;
            pos += dir * h.t;
            dir = normalize(dir + float3(0.01, 0.02, 0.03));
        }
    }

    radiance[dtid.x] = float4(light, 1.0);
}
```

`dir`を変える行は、例を短くするために置いた仮の式です。実際のカーネルなら、法線と乱数で次の方向を選びます。

```text
$ yiric path.yiri -o out/path
yiric: wrote out/path.path_trace.spv
```

シェーダーが1つ出力されました。このように、1つのスレッドがバウンスループを最後まで実行するカーネルを、megakernelと呼びます。GPUは、複数のスレッドをまとめて同じ命令を実行します。そのため、まとめられたレイが違うマテリアルにヒットしたり、違うタイミングで終わったりすると、最も時間のかかるレイが終わるまで、残りのレイは待つことになります。

## 6. バウンスごとに分割する

`@numthreads`の下に1行追加します。本体は変えません。

```yiri
// ...
@kernel
@numthreads(64, 1, 1)
@wavefront(sort: "none")
fn path_trace(@dispatch_id dtid: uint3) {
    // ...
}
```

```text
$ yiric path.yiri -o out/path
yiric: wrote out/path.path_trace_init.spv
yiric: wrote out/path.path_trace_bounce.spv
yiric: wrote out/path.path_trace_resolve.spv
$ yiri plan out/path.yiri.json --rays 1048576
kernel path_trace schedule wavefront
required scene origins material_ids albedo radiance
generated yiri_path_trace_state slot 5 bytes 37748736
generated yiri_path_trace_state1 slot 6 bytes 12582912
generated yiri_path_trace_alive slot 7 bytes 4194304
sequence path_trace_init path_trace_bounce path_trace_bounce path_trace_bounce path_trace_bounce path_trace_resolve
```

コンパイラが、カーネルを3つのステージに分割しました。`init`はループの前、`bounce`はループの1周、`resolve`はループの後です。マニフェストの`bounces`が4なので、`bounce`を4回ディスパッチします。

`pos`、`dir`、`throughput`、`light`のように後のステージで使われる値は、メモリに保存して受け渡します。コンパイラは、そのためのバッファを3つ作りました。ステージが一緒に使う値は、同じバッファに入っています。マニフェストでは、これらのバッファに`"generated": true`と書かれています。ホストは、書かれているサイズでそれぞれを作り、そのスロット(ここでは5、6、7番)にバインドするだけです。中に何が入っているかを知る必要はありません。また、これらのバッファの名前や数に依存しないでください。別のカーネルや別のバージョンでは、違うことがあります。

回数はマニフェストに書き込まれるので、バウンスループは、回数を数えられる形でなければなりません。`for (let i = 0; i < N; i += 1)`のように書き、`N`は数値かモジュールレベルの`const`にします。実行時に決まる値だと、エラーになります。もっと早く終えるには、本体で`break`を使います。

## 7. マテリアルでソートする

今度は、2か所を変えます。`sort`を`"material"`にし、ヒットした場所のマテリアル番号に`@sort_key`を付けます。

```yiri
// ...
@kernel
@numthreads(64, 1, 1)
@wavefront(sort: "material")
fn path_trace(@dispatch_id dtid: uint3) {
    // ...
            let h = q.committed_hit();
            @sort_key let mat = material_ids[h.primitive];
    // ...
}
```

コンパイルし直すと、ステージが9つになります。名前は`yiri list out/path.yiri.json`で分かります。最初に、`init`と、キューを空にする`queue_reset`が1回ずつ実行され、最後に`resolve`が1回実行されます。その間のバウンスごとに行うことは、次のとおりです。

1. `generate`がレイを飛ばし、ヒットをキューに入れ、`@sort_key`の値ごとに数えます。
2. `prepare_dispatch`が、キューに入った数から、次の2つのステージのグループ数を決めます。
3. `sort_scatter`が、キューを`@sort_key`の値でソートします。
4. `shade`が、ソートした順にシェーディングします。そのため、まとめられたスレッドは、たいてい同じマテリアルを処理します。

残りの2つのステージ`sort_count`と`sort_offsets`は、このカーネルではすることがありません。マニフェストに`"rounds": 0`と書かれているので、`yiri plan`はこれらを省きます。レイごとに保存する値が多いカーネルでは、この2つがソートの一部を行います。

`yiri plan`の`sequence`で`(indirect)`が付いているステージは、上の手順2で決めたグループ数で実行される間接ディスパッチです。キュー、ソートの結果、間接引数のバッファも、すべて`generated`の行にサイズとともに表示されます。

ソートには、キーをバケット数で割った剰余を使います。バケットは、既定では8個です。マテリアルがもっと多ければ、`@wavefront(sort: "material", sort_buckets: 64)`のように、バケット数をマテリアル数に合わせます。1024個まで、`--target dxil`では255個まで使えます。

## 8. どのスケジュールを使うか

どれが速いかはカーネルとシーンによって変わるので、測定して選びます。`@wavefront`のあるソースも、オプション1つでmegakernelになります。

```bash
yiric path.yiri -o out/path
yiric path.yiri --schedule megakernel -o out/path_mega
```

`out/path_mega`のシェーダーは、`@wavefront`を書く前のソースをコンパイルしたものと同じです。最初に選ぶときは、次のことを参考にしてください。

- ヒットした後の処理が少ないカーネルでは、megakernelのほうが高速です。ステージに分割すると、状態を保存して読み取るコストがかかります。
- マテリアルごとにシェーディングのコストが大きく違い、そのコストが高ければ、`sort: "material"`のほうが高速になります。どのコストから速くなったかは、READMEの[測定結果](../../README.ja.md#測定結果)にあります。
- `sort: "none"`は、キューもソートも使わず、分割だけを行います。このリポジトリで測定したのは、シェーディングのコストが低いカーネル1つだけで、そのカーネルではmegakernelより低速でした。

## 次に読むもの

- [サンプル](../../examples/README.ja.md): 機能を1つずつ示す小さなカーネル
- [言語リファレンス](language.md): 文法、型、組み込み関数、スケジュールの規則
- [ホスト契約](host-contract.md): マニフェストを読み込み、VulkanまたはD3D12で実行する方法
- [コマンドラインツール](cli.md): `yiric`と`yiri`のすべてのオプション
- [VS Code拡張機能](../../tools/vscode-yiri/README.ja.md): シンタックスハイライトと、保存したときに表示される診断メッセージ
