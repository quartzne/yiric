<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/assets/yiri-dark.svg">
  <img src="docs/assets/yiri.svg" alt="yiriのアイコン: 目を閉じたオオカミの横顔" width="120" height="120">
</picture>

[English](README.md) | [한국어](README.ko.md) | 日本語

# yiri

**リアルタイムレイトレーシングのカーネルを書くための言語**

> [!WARNING]
> **実験的なプロジェクトです。** 実際の製品で使われたことはまだなく、GPUではAMD Radeon RX 9070 XTの1枚でしかテストしていません。利用する前に、お使いの環境で確認してください。

構文はC系で、コンパイラの名前は`yiric`です。カーネルには、1本のレイが行う処理だけを書きます。その処理を1つのシェーダーで実行するか、複数のステージに分けて実行するかはアノテーションで選び、分割はコンパイラが行います。コンパイルすると、Vulkan用のSPIR-VまたはD3D12用のDXILと一緒に、エンジンが何をバインドし、どの順序でディスパッチするかを記述したJSONのマニフェストが出力されます。自分のエンジンやレンダラーで、コンピュートシェーダーのray queryを使ってレイを飛ばすグラフィックスプログラマーのための言語です。

![茶色い尾根が走る明るい氷の平原で、傾いた氷の板が青緑色に光り、黒い空には、半分より少し多く照らされた木星が地平線の上に、その左に小さな衛星イオが浮かんでいる画像](docs/assets/europa.png)

木星の衛星エウロパの氷原です。yiriで書いたパストレーサー[`europa.yiri`](samples/render/europa.yiri)が描きました。光は本物の氷と同じように塊の中に入って散乱し、青緑色になって出てきます。

![タイル張りのプールに、ガラスの球、金色の球、オレンジ色の球が半分水に浸かっていて、縁には白い球と水の入ったグラスが置かれている画像](docs/assets/render.png)

球とガラスのあるプールで、[`pool.yiri`](samples/render/pool.yiri)が描きました。2つの画像を自分で描く方法と仕組みは、[`samples/render`](samples/render/README.ja.md)のガイドにあります。

## カーネルの例

```yiri
resource scene: accel;
resource origins: buffer<float4>;
resource radiance: buffer<float4>;
resource material_ids: buffer<uint>;

// ... TMIN, TMAX, MAX_BOUNCE, struct PathState, fn sky, fn albedo

@kernel
@numthreads(64, 1, 1)
@wavefront(queue: "hits", sort: "material")
fn path_trace(@dispatch_id dtid: uint3) {
    let idx = dtid.x;
    let o = origins[idx];
    let state = PathState(float3(1.0, 1.0, 1.0), float3(0.0, 0.0, 0.0));
    let pos = o.xyz;
    let dir = normalize(float3(0.0, 1.0, 0.0));

    for (let bounce = 0; bounce < MAX_BOUNCE; bounce += 1) {
        let r = ray_make(pos, TMIN, dir, TMAX);
        let q = ray_query();
        q.trace(scene, flags: 0u, mask: 0xFFu, r);
        while q.proceed() {
            if q.candidate_is_nonopaque_triangle() {
                q.commit_candidate();
            }
        }

        if !q.committed() {
            state.accum += state.throughput * sky(dir);
            break;
        } else {
            let h = q.committed_hit();
            @sort_key let mat = material_ids[h.primitive];
            state.throughput = state.throughput * albedo(mat);
            pos = pos + dir * h.t;
            dir = normalize(dir + float3(0.01, 0.02, 0.03));
        }
    }

    radiance[idx] = float4(state.accum.x, state.accum.y, state.accum.z, 1.0);
}
```

[`examples/wavefront-sort.yiri`](examples/wavefront-sort.yiri)のカーネルです。`// ...`で省いた宣言は、元のファイルにあります。本体は、1本のレイの経路を最初から最後まで追います。実行方式を決めるのは、`@wavefront`の1行と、ソートに使う値を示す`@sort_key`だけです。

| スケジュール | ソースに書くこと | コンパイル結果 |
|---|---|---|
| megakernel | `@wavefront`を書きません。書いてあっても、`--schedule megakernel`を指定すると無視されます | シェーダー1つ。1つのスレッドが、バウンスループを最後まで実行します |
| ソートするwavefront | `@wavefront(sort: "material")`と`@sort_key` | ステージ9つ。バウンスごとに、レイを飛ばしてヒットをキューに入れ、キーでソートしてからシェーディングします |
| ソートしないwavefront | `@wavefront(sort: "none")`。`@sort_key`は書きません | ステージ3つ。キューを使わず、バウンスごとにディスパッチを分けます |

3つの方式は同じ計算を行います。キュー、ソート、ステージの間で渡すレイの状態、間接ディスパッチはコンパイラが作り、バッファのサイズとディスパッチの順序はマニフェストに書き込みます。どれが速いかは、カーネルとシーンによって変わります。yiriでは、カーネルを書き直さずに方式を切り替えて測定できます。

## 測定結果

Vulkanでは、yiriで書いた3つのカーネルが、同じ計算を手書きしたHLSLより1%～6.5%高速でした。手書きのHLSLが使っていないレイフラグを、コンパイラが付けるからです。どのスケジュールが速いかは、シェーディングのコストによって違いました。シェーディングのコストが低いカーネルではmegakernelが、高いカーネルではソートするwavefrontが高速でした。

すべて、ドライバー32.0.32031.5009を使い、1枚のAMD Radeon RX 9070 XTで測定しました。特に書いていなければ、レイは1,048,576本です。時間はすべてGPUタイムスタンプによるもので、特に書いていなければ、Vulkanで`yiri_bench`を使って測定しました。`yiri_bench`は、事前に実行してGPUのクロックを上げてから200回測定し、その最小値を出します。

**手書きのHLSLとの比較**: 3つのカーネル(`visibility`、`reflect_gi`、`path_trace_wavefront`)をmegakernelとしてコンパイルし、同じ計算を手書きして`dxc`でコンパイルした[HLSL](bench/kernels/control)と、Vulkanで交互に実行しました。出力はビット単位で一致しました。次の表は、HLSLの時間をyiriの時間で割った値で、6回の測定の最小値と最大値を示します。

| カーネル | HLSLの時間 / yiriの時間 |
|---|---:|
| `visibility` | 101.0%～101.6% |
| `reflect_gi` | 102.8%～104.3% |
| `path_trace_wavefront` | 106.1%～106.5% |

この差を生むのは、レイフラグだけです。手書きのHLSLは、フラグを1つも使っていません。コンパイラは、これらのカーネルがすべての三角形をヒットとして受け入れることを見つけ、それをフラグでドライバーに伝えます。同じフラグを手書きのHLSLに書き加えると、Vulkanでは差がなくなり、D3D12では、手書きのパストレーサーのほうが、yiriで書いたものより、シーンによっては最大10%高速です。

**スケジュールの比較**: `path_trace_heavy`は、シェーディングのコストがマテリアルごとに違うパストレーサーです。マテリアル番号が`m`(0～7)なら、シェーディングのループを`m × コスト + 8`回繰り返します。バウンスは2回、シーンの三角形は16,384個で、最初のバウンスではレイの半分がヒットします。同じソースをmegakernelとソートするwavefrontにコンパイルし、コストを上げながら測定しました。

| コスト | megakernel (ms) | wavefront (ms) | 倍率(Vulkan) | 倍率(D3D12) |
|---:|---:|---:|---:|---:|
| 24 | 0.2549 | 0.4024 | 0.63x | 0.62x |
| 60 | 0.5985 | 0.4467 | 1.34x | 1.40x |
| 120 | 1.1644 | 0.5713 | 2.04x | 2.13x |
| 240 | 2.2494 | 0.8434 | 2.68x | 2.77x |
| 480 | 4.4260 | 1.4090 | 3.14x | 3.21x |
| 960 | 8.8077 | 2.5780 | 3.42x | 3.51x |

倍率は、megakernelの時間をwavefrontの時間で割った値です。1より大きければ、wavefrontのほうが高速です。2つの時間は、Vulkanで測定しました。Vulkanの数値は、倍率も含めて、`yiri_bench`を6回実行したときの中央値で、D3D12の倍率は、3回測定したときの中央値です。D3D12の倍率は、1回のサブミットの中でフレームを約25 msになるまで繰り返して測定しました。2つのスケジュールで、カードのクロックを同じにするためです。リポジトリにあるプログラム`yiri_dx12_wave_smoke`は、サブミットが短いので、コスト24と60では、倍率が0.71xと1.57xまで上がることがあります。

- Vulkanでは、コストが約41のとき、2つのスケジュールの速度が等しくなります。シェーディングがほとんどないカーネルでは、megakernelのほうがはるかに高速です。倍率は、`path_trace`(ソートあり)が0.20x、`path_trace_nosort`(ソートなし)が0.32xでした。この2つは、カードのクロックが上がりきるように、長い負荷をかけて測定しました。`yiri_bench`では、この2つの倍率はもっと高くなります。megakernelが非常に短く、カードが低いクロックで動くからです。
- 三角形が4,194,304個のシーンで、マテリアル数とソートバケット数をそれぞれ8、64、256に変えた9通りでは、すべてwavefrontのほうが高速でした(Vulkan、1.36x～2.23x)。
- レイの状態が大きいグローバルイルミネーションのトレーサーでは、megakernelが0.97 ms、wavefrontが4.5 msかかりました(1280×800、Vulkan、3回の測定の平均)。[フレームをパートに分けて実行し](docs/ja/host-contract.md#フレームをパートに分けて実行する)、1つのパートを131,072本のレイにすると、wavefrontは2.9 msになりました。このカーネルは、リポジトリには入っていません。
- ベンチマークのカーネルのうち、乱数を使わないものでは、2つのスケジュールの出力がビット単位で一致しました。乱数で方向を選ぶカーネルでは、平均1.85e-11の差がありました。ドライバーが乗算と加算を1つにまとめる場所がシェーダーごとに違うためです。`--fp-contract off`でコンパイルすると、このカーネルの出力も一致しました。ただし、すべてのカーネルで一致するわけではありません。グローバルイルミネーションのトレーサーのような大きいカーネルでは、このオプションを付けても、最後の桁が違うことがあります。

**測定していないもの**: このコンパイラを使ってNVIDIAやIntelのGPUで測定した数値はありません。上のカーネルは、グローバルイルミネーションのトレーサーを除いて、すべてベンチマーク用に作ったものです。レンダラーの1フレームや、実際のマテリアルグラフを測定したものではありません。

Vulkanの数値は、レイフラグを書き加えたHLSLと、グローバルイルミネーションのトレーサーと、長い負荷をかけて測定した2つの倍率を除いて、次のコマンドで測定し直せます。Vulkan SDKと`dxc`([ビルドとインストール](#ビルドとインストール))、それにVulkan 1.3と`VK_KHR_ray_query`に対応したGPUが必要です。表のD3D12の倍率は、リポジトリに入っていない別のプログラムで測定しました。

```bash
cmake --build build --config Release --target yiric yiri_bench
./build/yiri_bench
```

## ビルドとインストール

yiriを自分でビルドする必要はありません。[リリースページ](https://github.com/quartzne/yiric/releases)に、次のファイルがあります。`<N>`はバージョンの番号です。

| ファイル | 用途 |
|---|---|
| `yiri-cli-v<N>-windows-x64-setup.exe` | Windowsのコマンドラインで使う場合。インストーラーが`yiric`と`yiri`をユーザーフォルダーにコピーし、`PATH`に追加します。管理者権限は必要ありません |
| `yiri-cli-v<N>-linux-x64.tar.gz` | Linuxのコマンドラインで使う場合。展開して、そのフォルダーで`./yiri install`を実行します |
| `yiri-lib-v<N>-windows-x64.zip` | Windowsのエンジンで使う場合。ヘッダー、ReleaseとDebugの静的ライブラリ、CMakeパッケージ、ドキュメント、サンプルが入っています |
| `yiri-lib-v<N>-linux-x64.tar.gz` | Linuxのエンジンで使う場合。内容はWindows用と同じです |

インストーラーには署名がないので、初めて起動するときにWindowsが警告を表示します。ファイルのチェックサムは、同じページの`SHA256SUMS`にあります。ライブラリパッケージの使い方は、[ホスト契約](docs/ja/host-contract.md#cmakeパッケージ)で説明しています。macOSでは、ソースからビルドしてください。

ソースからビルドするには、C++20のコンパイラとCMake 3.20以降が必要です。ほかのツールは、あるときだけ使われます。なければ、そのツールを必要とする部分だけが省かれます。

| あるもの | できること |
|---|---|
| Vulkan SDK | VulkanのリファレンスランタイムとGPUテストをビルドし、`yiri_bench`で測定できます。`spirv-val`で出力を検証するテストが加わります |
| `dxc` | `--target dxil`でコンパイルできます。`YIRI_DXC`、`PATH`、`VULKAN_SDK`の順に探します。Windows用のVulkan SDKに入っています |
| Windows SDK | D3D12のリファレンスランタイムとビューアーをビルドできます |
| Python 3、Node.js | リポジトリを検査するテストがいくつか加わります |

```bash
git clone https://github.com/quartzne/yiric
cd yiric
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release -LE runtime --output-on-failure
```

- このリポジトリはSHA-256のオブジェクト形式を使っています。クローンにはGit 2.30以降が必要で、SHA-1を使うリポジトリのサブモジュールにはできません。
- Windowsでは、PowerShellで実行してください。ビルド全体とテストには、それぞれ数分かかります。`ctest`に`-j 8`を付けると、テストを8つずつ並行して実行します。
- コンパイラだけを使う場合は、`cmake --build build --config Release --target yiri`で`yiric`と`yiri`だけをビルドします。
- `yiric`、`yiri`、`yiri_bench`は、`build/`の直下にできます。
- `-LE runtime`は、GPUが必要なテストを除外します。ray queryに対応したGPUがあれば、このオプションを付けずに実行します。
- Visual Studioでは、`--config Release`と`-C Release`を省略しないでください。`-C`がないと、`ctest`はテストを実行できません。このとき、CMakeが`CMAKE_BUILD_TYPE`は使われないと警告しますが、そのままでかまいません。
- 必要のない部分は、CMakeの構成時に外します。`-DYIRI_BUILD_RUNTIME=OFF`はリファレンスランタイムを、`-DYIRI_BUILD_BENCH=OFF`はベンチマークを、`-DYIRI_BUILD_VIEW=OFF`はWindows用のビューアーと、D3D12での動作を試すプログラム(`yiri_dx12_smoke`、`yiri_dx12_wave_smoke`)を外します。

ビルドしたyiriは、コマンドラインで使うには`yiri install`で、エンジンで使うには`cmake --install`でインストールします。

```bash
./build/yiri install
cmake --install build --config Release --prefix "$PWD/inst"
```

`yiri install`は、`yiri`と`yiric`をユーザーフォルダーにコピーします。Windowsでは`PATH`にも追加するので、新しいターミナルを開けば使えます。LinuxとmacOSでは、インストールの最後に表示される1行(`. "$HOME/.yiri/env"`)を、シェルの起動ファイルに自分で追加します。`cmake --install`は、2つのプログラムと一緒に、ヘッダー、静的ライブラリ、CMakeパッケージをインストールします。2つのプログラムにはC++ランタイムが組み込まれているので、Visual C++再頒布可能パッケージのないコンピューターでも実行できます。

`yiri doctor`は、使用中のコンピューターでSPIR-Vへのコンパイル、DXILへのコンパイル、GPUでの実行ができるかどうかを表示します。できない場合は、その理由と、インストールすべきものも示します。

## 最初のカーネル

```bash
yiri init hello                                 # hello/kernel.yiri
yiric hello/kernel.yiri -o out/hello            # out/hello.trace_visibility.spv, out/hello.yiri.json
yiri plan out/hello.yiri.json --rays 1048576    # エンジンが用意するものとディスパッチの順序

yiric examples/wavefront-sort.yiri -o out/wf    # ステージ9つ
yiric examples/wavefront-sort.yiri --schedule megakernel -o out/wf_mega    # 同じソース、シェーダー1つ
yiri list out/wf.yiri.json                      # スケジュールとステージ
```

インストールしていない場合は、代わりに`./build/yiri`と`./build/yiric`を実行します。[はじめに](docs/ja/getting-started.md)では、この手順を1つずつ説明し、カーネルをwavefrontに変えるところまで扱います。

## エンジンで使う

ゲームには、コンパイル済みのシェーダーとマニフェストを含めます。コンパイラを含める必要はありません([ゲームに含めるファイル](docs/ja/host-contract.md#ゲームに含めるファイル))。

マニフェストには、ディスパッチするステージとバインドするリソースが、カーネルごとに書かれています。次は、`out/wf.yiri.json`の`stages`と`bindings`から1行ずつ抜き出したものです。

```text
{ "entry": "path_trace_shade", "dispatch": "queue", "per_bounce": true }
{ "slot": 7, "name": "yiri_path_trace_state", "kind": "buffer", "generated": true, "stride": 36, "domain": "rays" }
```

1行目は、バウンスごとに間接ディスパッチで実行されるシェーディングのステージです。2行目は、レイ1本につき36バイトのバッファを作り、7番のスロットにバインドすることを表します。コンパイラがステージを分けるために作ったバッファには、このように`"generated": true`が付き、ホストが割り当てます。このカーネルには、このようなバッファが7つあり、中に何が入っているかを知る必要はありません。残りはソースの`resource`で、エンジンが名前をもとにリソースを設定します。スロットは、Vulkanではディスクリプタセット0のbinding番号、D3D12ではレジスタ番号になります。

JSONを直接読み取ることも、C++ライブラリの`yiri::manifest`を使うこともできます。このライブラリは、GPU APIを呼び出しません。割り当てるバイト数とディスパッチの一覧を計算するので、エンジンはその結果を自分のRHIの呼び出しに置き換えます。`allocate`、`dispatch`、`dispatch_indirect`は、エンジンの関数です。

```cpp
#include <yiri/manifest.hpp>
// ...
yiri::Manifest manifest;
std::string err;
if (!yiri::Manifest::from_json(json_text, manifest, err)) return false;

yiri::HostRequest request;
request.ray_count = 1920 * 1080;

yiri::HostPlan plan;
if (!yiri::plan_kernel(manifest.kernels[0], request, plan, err)) return false;

for (const yiri::PlannedBuffer& b : plan.buffers) {
  if (b.generated) allocate(b.slot, b.bytes);
}
for (const yiri::PlannedDispatch& d : plan.sequence) {
  if (d.indirect) dispatch_indirect(d.entry);
  else dispatch(d.entry, d.groups_x, d.groups_y, d.groups_z);
}
```

```cmake
find_package(yiri 1 CONFIG REQUIRED)
target_link_libraries(engine PRIVATE yiri::manifest)
```

VulkanとD3D12のリファレンスランタイム(`yiri::runtime_vk`、`yiri::runtime_dx12`)は、割り当てからディスパッチ、バリアまでを直接行うライブラリです。エンジンのデバイスとコマンドバッファを受け取って使うこともできます。エンジンが守るべき規則は、すべて[ホスト契約](docs/ja/host-contract.md)にあります。[`samples/render`](samples/render/README.ja.md)はカーネルをVulkanで実行して画像を保存する完全な例で、[`samples/host-plan`](samples/host-plan)はマニフェストを読み込むだけの小さな例です。

## ドキュメント

| ドキュメント | 内容 |
|---|---|
| [はじめに](docs/ja/getting-started.md) | ビルドからwavefrontカーネルまでのチュートリアル |
| [言語リファレンス](docs/ja/language.md) | 文法、型、組み込み関数、スケジュールの規則 |
| [サンプル](examples/README.ja.md) | 機能を1つずつ示す小さなカーネル |
| [コマンドラインツール](docs/ja/cli.md) | `yiric`と`yiri`のオプション、環境変数、機械可読の診断メッセージ |
| [ホスト契約](docs/ja/host-contract.md) | マニフェストを読み込んでエンジンで実行する方法 |
| [行動規範](docs/ja/code-of-conduct.md) | 貢献するときの規則。コーディングエージェントを使うときの規則も含みます |
| [ドキュメント一覧](docs/ja/README.md) | そのほかのすべてのドキュメント。コンパイラのアーキテクチャ、互換性、XML、GPUが止まったとき |

## 現在の状況

- **バージョン**: パッケージはv1、言語はv1、マニフェストはschema 1、XML交換フォーマットは1です。リリースは順に数え、何を変えても番号が1つ上がります。以降のすべてのバージョンで、現在コンパイルできるソースを引き続き同じ意味でコンパイルでき、コマンドライン、マニフェスト、XML、インストールされるヘッダー、CMakeパッケージの互換性も損ないません。詳しくは[バージョンと互換性](docs/ja/compatibility.md)を参照してください。
- **OS**: Windowsで開発しています。CIでは、WindowsのMSVCと、UbuntuのGCCとClangを使ってビルドし、テストしています。CIのマシンにはGPUがありません。そのため、LinuxではVulkanランタイムをビルドしただけで、カーネルを実行したことはありません。macOSでは、ときどきテストするだけです。最後にテストしたのはv1直前の開発バージョンで、Appleシリコン上のClangでビルドし、すべてのテストに合格しました。macOSではランタイムをビルドしません。D3D12ランタイムとビューアーは、Windowsでのみビルドします。
- **GPU**: レイを飛ばすカーネルには、Vulkanの`VK_KHR_ray_query`か、D3D12のレイトレーシングティア1.1が必要です。出力するSPIR-Vは1.6なので、Vulkanは1.3以降が必要です。このコンパイラの出力を測定し、テストしたGPUは、AMD Radeon RX 9070 XTだけです。
- **Godot**: Godot 4.8でwavefrontカーネルを実行するには、`--generate-spirv-debug-info`を付けてGodotを起動する必要があります。既定の設定では、GodotがSPIR-Vを最適化し直すときにステージのループを壊し、デバイスロストを起こします。カーネルは`--spirv-entry-main`を付けてコンパイルします。
- **対象範囲**: コンピュートシェーダーのray queryだけを扱います。レイトレーシングパイプライン(raygen、closest hitシェーダー)、ウィンドウ、カメラ、シーン管理の機能はありません。D3D12のリファレンスランタイムを、ほかのエンジンのフレームの中で実行したことはありません。

## ライセンス

ライセンスは[BSD 3-Clause](LICENSE)です。Copyright (c) 2026, quartzne.

yiriでコンパイルしたシェーダーとマニフェストは作った人のもので、yiriのライセンス表記は必要ありません。ソートやキューのように、コンパイラがシェーダーに加えたコードも同じです。デノイザーは例外です。[`lib/yiri-Denoiser`](lib/yiri-Denoiser/README.ja.md)のカーネルをコンパイルしたシェーダーを配布するときは、[`LICENSE`](LICENSE)の内容も一緒に含めてください。
