# GPUが止まるとき、デバイスを失うとき

ディスパッチが終わらないときや、デバイスロストが起きたときに、どのステージが原因かを見つける方法を説明します。前半の節は、リファレンスランタイム(`yiri::runtime_vk`、`yiri::runtime_dx12`)を使うプログラム向けです。`yiri_bench`とビューアーも、このランタイムを使っています。自分のRHIでディスパッチするエンジンでは、[原因を絞り込む手順](#原因を絞り込む手順)から読んでもかまいません。ディスパッチとバリアの規則は[ホスト契約](host-contract.md)にあります。

## 環境変数

| 変数 | ランタイム | 動作 |
|---|---|---|
| `YIRI_GPU_TRACE=1` | Vulkan | GPUが通過した跡(トレイル)をステージごとに記録し、失敗すると、エラーメッセージに付けます |
| `YIRI_GPU_TIMEOUT_MS=5000` | Vulkan | サブミットした処理が終わるのを待つ時間(ミリ秒)です。既定値は60000で、0にすると、終わるまで待ち続けます |
| `YIRI_D3D12_DEBUG=1` | D3D12 | デバッグレイヤーとGPUベースの検証を有効にします |

```bash
YIRI_GPU_TRACE=1 YIRI_GPU_TIMEOUT_MS=5000 ./build/yiri_bench
```

PowerShellでは、`$env:YIRI_GPU_TRACE = "1"`のように先に設定してから、プログラムを実行します。

## Vulkan

### エラーメッセージ

失敗の表示は2種類あります。時間内に終わらなければ、次のように表示します。

```text
submit 'run_sequence' did not finish in time (VK_TIMEOUT). The device is still busy or hung.
  set YIRI_GPU_TIMEOUT_MS to wait longer, or 0 to wait forever
  set YIRI_GPU_TRACE=1 to record how far the work got
```

デバイスロストが起きた場合は、最初の行が違います。

```text
the device was lost during 'run_sequence'
  set YIRI_GPU_TRACE=1 to record how far the work got
```

引用符の中の名前で、どのサブミットかが分かります。Windowsは、GPUが応答しないと(既定では2秒)ドライバーを再起動します。そのため、止まったディスパッチも、たいてい2番目のメッセージになります。このとき、画面が一瞬消えてから戻り、GPUを使っていたほかのプログラムにも影響が出ることがあります。

タイムアウトすると、ランタイムは、そのサブミットのために作ったコマンドバッファ、フェンス、クエリプールを解放せずに残します。GPUがまだ使っているかもしれないからです。カーネルにバインドしたバッファとテクスチャも、同じ理由で解放してはいけません。どちらのメッセージが出た場合も、そのデバイスを使い続けず、プログラムを終了してください。

### トレイルの読み方

`YIRI_GPU_TRACE=1`にすると、メッセージの後にトレイルが付きます。バウンスが4回の`sort: "none"`カーネルが2回目のバウンスで止まると、次のようになります。

```text
  how far it got:
  passed  -> path_trace_init
  passed  ok path_trace_init
  passed  -> path_trace_bounce
  passed  ok path_trace_bounce
  passed  -> path_trace_bounce
  MISSING ok path_trace_bounce
  MISSING -> path_trace_bounce
  MISSING ok path_trace_bounce
  MISSING -> path_trace_bounce
  MISSING ok path_trace_bounce
  MISSING -> path_trace_resolve
  MISSING ok path_trace_resolve
  reached 5 of 12 marks
```

ステージごとに2行あり、ディスパッチした順に並びます。`ok`は、そのステージまでがすべて終わったことを表します。したがって、`ok`が`MISSING`になっている最初のステージが、止まった場所です。`->`は、GPUがそのステージのコマンドを読み始めたことを表すだけです。前のステージが終わっていないのに、次の`->`が`passed`になることもあります。同じ名前のステージが複数ある場合は、順番を数えて、何回目のバウンスかを調べます。[パートに分けて実行する](host-contract.md#フレームをパートに分けて実行する)フレームでは、パートごとに一覧全体が繰り返されます。

最後の行に`host-coherent memory, not device-coherent`が付いている場合は、実際には通過していても、末尾の数行が`MISSING`になっていることがあります。通常のメモリにトレイルを記録した場合の表示です。デバイスが`VK_AMD_device_coherent_memory`に対応していないときや、エンジンが作ったデバイスを使うときに、こうなります。

トレイルの記録に使えるのは、`VK_AMD_buffer_marker`拡張だけです。デバイスがこの拡張に対応していないか、エンジンが作ったデバイスで有効にしていなければ、トレイルの代わりに理由を表示します。

```text
  YIRI_GPU_TRACE=1 is set, but there is no record of how far the work got: VK_AMD_buffer_marker is not enabled on this device
```

デバイスが対応しているかどうかは、1つのテストで確認できます。

```bash
ctest --test-dir build -C Release -R "^gpu_trace$" -V
```

### ドライバーからの情報

デバイスロストが起き、デバイスが`VK_EXT_device_fault`に対応していれば、ドライバーから得た情報をトレイルの前に表示します。

```text
  driver says: <description>
  fault address 0x<address> (precision 0x<bytes>), type <n>
  vendor: <description> (code <n>, data <n>)
```

`type`は、1が不正な読み取り、2が不正な書き込み、3が不正な実行で、4から6までは命令ポインタに関するものです(`VkDeviceFaultAddressTypeEXT`)。読み取りか書き込みなら、まず、解放したリソースや範囲外へのアクセスを疑います。無限ループでは、アドレスが表示されないことがあります。

デバイスがこの拡張に対応していないか、エンジンが作ったデバイスで有効にしていなければ、ドライバーに問い合わせなかったことを示す1行が、この位置に出ます。

## D3D12

D3D12ランタイムには、トレイルもタイムアウトもありません。デバイスが削除されると、理由を示すコードとその名前だけを表示します。

```text
device removed: 0x887A0006 (DXGI_ERROR_DEVICE_HUNG)
```

| コード | 名前 | 意味 |
|---|---|---|
| `0x887A0005` | `DXGI_ERROR_DEVICE_REMOVED` | デバイスが取り外されたか、ドライバーが更新されました |
| `0x887A0006` | `DXGI_ERROR_DEVICE_HUNG` | 送ったコマンドが不正だったか、終わらなかったため、デバイスが止まりました |
| `0x887A0007` | `DXGI_ERROR_DEVICE_RESET` | 不正なコマンドのため、デバイスがリセットされました |
| `0x887A0020` | `DXGI_ERROR_DRIVER_INTERNAL_ERROR` | ドライバー内部のエラーです |

同じカーネルがVulkanでも止まるなら、Vulkanでトレイルを記録してステージを見つけるほうが早く済みます。D3D12でのみ止まるなら、デバッグレイヤーを有効にします。`YIRI_D3D12_DEBUG=1`にすると、`Device::create`が、デバイスを作る前にデバッグレイヤーとGPUベースの検証を有効にします。このリポジトリのD3D12プログラム(`yiri_dx12_smoke`、`yiri_dx12_wave_smoke`、`yiri_dx12_view`)と`yiri_bench`は、終了するときにメッセージを数えます。

```text
yiri: D3D12 debug layer and GPU-based validation on (YIRI_D3D12_DEBUG=1)
yiri_dx12_smoke: D3D12 debug layer: 0 messages (0 corruption, 0 error, 0 warning, 0 dropped over the queue limit; 0 info not counted)
```

メッセージが1つでもあれば、そのプログラムは失敗として終了します。Windowsのオプション機能「グラフィックス ツール」がなければ、レイヤーを有効にできず、`Device::create`が失敗します。GPUベースの検証は、シェーダーのアクセスを1つずつ検査するので、実行がかなり遅くなります。レイ数を減らして実行してください。エンジンが作ったデバイスには手を加えないので、エンジン側で有効にします。

## 原因を絞り込む手順

1. **スケジュールを変えてみます**。同じソースを`--schedule megakernel`でコンパイルして実行します。どちらも止まるなら、カーネル本体の問題です。wavefrontだけが止まるなら、ホストの割り当て、バリア、間接ディスパッチを調べます。
2. **処理を減らします**。レイ数を1グループ分(たとえば64)に減らします。これで終わるなら、無限ループではありません。一度に送った処理が多すぎるか、一部のレイでのみ起きる問題です。その後、範囲を半分ずつ狭めながらレイ数を増やし、止まり始めるところを探します。
3. **ステージを減らします**。ディスパッチの一覧の先頭の部分だけを記録し、1つずつ増やします。原因は、止まり始めたステージか、その前のステージが書き込んだ値です。
4. **検証レイヤーを有効にします**。Vulkanでは`VK_LOADER_LAYERS_ENABLE=VK_LAYER_KHRONOS_validation`で有効にします。メッセージは標準出力に出ます。レイヤーは報告するだけで、実行を止めません。そのため、メッセージが出た後、そのままGPUが止まることがあります。
5. **シェーダーを検査します**。`spirv-val --target-env vulkan1.3 out/k.<entry>.spv`は、何も表示せずに終わるのが正常です。`yiric`が出力したモジュールがここでエラーになるなら、コンパイラの不具合です。
6. **最適化を無効にします**。`--opt 0`でコンパイルすると、コンパイラは最適化していないコードを出力します。結果が変わるなら、コンパイラの不具合かもしれません。ソースと`yiric --version`の出力を添えて、issueで報告してください。

## よくある原因

| 症状 | 原因 |
|---|---|
| 最初の`queue`ステージで止まります | `prepare_dispatch`と間接ディスパッチの間にバリアがなく、古いグループ数でディスパッチしました。バリアの後側に、パイプラインステージ`DRAW_INDIRECT`があるかどうかを確認します |
| 複数のフレームが重なるときだけ、止まったり画像が乱れたりします | 2つのフレームが、同じ生成バッファを共有しています |
| 解像度を変えた後に止まります | 生成バッファや出力バッファ、またはディスクリプタの範囲が、変える前のサイズのままです |
| シーンを変えた後に止まります | TLASを解放したか、ビルドが終わる前に読み取りました |
| レイ数が多いときだけ失敗します | 1つの次元のグループ数がデバイスの上限を超えたか、一度に送った処理がWindowsの制限時間より長くかかっています |
| 一部のシーンでのみ止まります | カーネルのループが終わりません |
| Godotで、wavefrontカーネルだけがデバイスロストを起こします | GodotがSPIR-Vを最適化し直すときに、ループを壊しています。引数`--generate-spirv-debug-info`を付けてGodotを起動します |

無限ループは、たいてい、条件に浮動小数点数を使ったときに起きます。値がNaNになると比較が偽になり、ループを抜ける条件がいつまでも成り立ちません。回数の上限を決めた`for`で書けば、GPUが止まることはありません。

```yiri
fn march(start: float, limit: float, step: float) -> float {
    let t = start;
    for (let i = 0; i < 256; i++) {
        if !(t < limit) { break; }
        t += step;
    }
    return t;
}
```

バッファの添字は、実行時に検査されません。`buf[i]`が範囲を外れると、デバイスによって、0が読み取られることも、デバイスロストになることもあります。先に、`i < buf.len()`であることを確認してください。固定長配列とベクトルの添字は、コンパイラが最後の要素にクランプするので、ここには当てはまりません。

## サブミット前に拒否するもの

範囲外のコピーや大きすぎるディスパッチは、検証レイヤーでは報告されるだけです。ドライバーまで届くと、GPU全体がリセットされることがあります。そのため、ランタイムは、明らかに誤った要求を、サブミットする前にエラーとして返します。この検査は無効にできません。

```text
in 'path_trace_init': refusing to dispatch 129600 groups on x; this device allows 65535.
```

| 拒否するもの | Vulkan | D3D12 |
|---|---|---|
| 上限を超えるグループ数 | `run_sequence`、`run_sequence_timed`、`Pipeline::dispatch_timed` | `Queue::run_sequence`、`run_sequence_gpu`、`run_sequence_timed` |
| パイプラインのないステップ | `run_sequence`、`run_sequence_timed` | `Queue::run_sequence`、`run_sequence_gpu`、`run_sequence_timed` |
| 存在しないバインディングセットを指すステップ | `run_sequence`、`run_sequence_timed` | |
| 0以外のグループから始まるステップで、パイプラインがそのために作られていないもの | `run_sequence`、`run_sequence_timed` | |
| グループ数が0のディスパッチ | `run_sequence_timed`、`Pipeline::dispatch_timed` | |
| プッシュ定数のバイト数がパイプラインと違うステップ | `run_sequence_timed` | |
| バッファの範囲外の読み取りやコピー | `Gpu::read_back_bytes`、`read_back_staged_bytes`、`read_buffer_float4` | `read_buffer`、`copy_buffer` |
| バッファの範囲外への書き込み | `Gpu::write_u32` | |
| イメージの範囲外の読み取り | `Gpu::read_image_float4` | |
| サイズが0のイメージや、上限を超えるイメージ | `Gpu`のイメージ作成関数 | `Device::create_texture_3d` |
| デバイスがその用途に対応していないフォーマットのイメージ | `Gpu`のイメージ作成関数、`StagedKernel::build`、`add_binding_set` | `Device::create_texture_2d`、`create_texture_3d`、`StagedKernel::build`、`add_binding_set` |
| デバイスにない機能を使うシェーダー | `Pipeline::create`、`StagedKernel::build` | `Pipeline::create`、`StagedKernel::build` |

`record_sequence`は記録するだけなので、何も拒否しません。エンジンがこの関数で記録し、自分でサブミットするなら、グループ数はエンジンで確認します。間接ディスパッチのグループ数はGPUが書き込む値なので、ランタイムもエンジンも確認できません。

## エンジンでトレイルを記録する

`run_sequence`は、トレイルを自動で記録します。エンジンが`record_sequence`で記録し、自分でサブミットする場合は、`Breadcrumbs`を渡します。

```cpp
#include <yiri/runtime_vk.hpp>

#include <stdexcept>

void record_traced(const yiri::vk::Gpu& gpu, const std::vector<yiri::vk::Step>& steps,
                   VkCommandBuffer cmd, yiri::vk::Breadcrumbs& crumbs) {
  if (auto st = crumbs.begin(gpu, static_cast<uint32_t>(steps.size()) * 2); !st.ok()) {
    throw std::runtime_error(st.error);
  }
  yiri::vk::record_sequence(gpu, cmd, steps, crumbs);
}
```

- エンジンがデバイスを作るときに、`VK_AMD_buffer_marker`を有効にし、`ExternalDevice::buffer_marker`を`true`にします。ドライバーからの情報も受け取るには、`VK_EXT_device_fault`も有効にし、`device_fault`を`true`にします。有効にしていないものを`true`にしてはいけません。
- `YIRI_GPU_TRACE=1`でなければ、`begin`は何も行わず、記録されるコマンドも、トレイルがないときと同じです。
- `Breadcrumbs`は、GPUがそのコマンドバッファの実行を終えるまで、破棄しないでください。
- フェンスがシグナル状態にならないか、デバイスロストが起きたら、`crumbs.trail()`を表示します。トレイルがない場合は、その理由が表示されます。
- `yiri::vk::device_fault_report(gpu, true)`は、ドライバーからの情報を返します。第2引数は、Vulkanが`VK_ERROR_DEVICE_LOST`を返したときにのみ`true`にします。正常なデバイスに問い合わせることは、Vulkanの仕様に違反します。

## 分からないこと

- トレイルで分かるのは、ステージまでです。その中のどのグループか、どのレイかは分かりません。カーネルから途中の値をバッファに書き込んで調べます。
- トレイルは、プログラムのメモリにあります。プログラムがアクセス違反のような別の理由で異常終了すると、一緒に失われます。
- トレイルとドライバーからの情報は、AMD Radeon RX 9070 XTでのみ確認しました。ほかのメーカーのデバイスでどう表示されるかは、確認していません。
