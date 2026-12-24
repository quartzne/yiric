# ホスト契約

`yiric`が出力したシェーダーとマニフェスト(`*.yiri.json`)を、エンジンで実行するために必要なことを説明します。バッファをどれだけ確保するか、何をどのスロットにバインドするか、どの順序でディスパッチするか、バリアをどこに入れるかです。VulkanまたはD3D12を知っているエンジンプログラマー向けのドキュメントです。カーネルの書き方は[言語リファレンス](language.md)に、コンパイルの方法は[コマンドラインツール](cli.md)にあります。

エンジンが選べる方法は3つで、規則はどれも同じです。

- JSONを直接読み取り、このドキュメントのとおりにコマンドを記録します。
- C++ライブラリ`yiri::manifest`で読み込み、`yiri::plan_kernel`が計算した割り当てとディスパッチを、エンジンのRHIに置き換えます。このライブラリはGPU APIを呼び出しません。
- リファレンスランタイムの`yiri::runtime_vk`(Vulkan)または`yiri::runtime_dx12`(D3D12)をリンクします。

## 受け取るファイル

```text
yiric kernel.yiri -o out/k                  # out/k.yiri.json, out/k.<entry>.spv
yiric kernel.yiri --target dxil -o out/k    # out/k.yiri.json, out/k.<entry>.dxil
```

シェーダーファイルはステージごとに1つで、`<entry>`はマニフェストの`stages[].entry`です。どちらのターゲットでも、出力されるマニフェストは同じです。SPIR-Vモジュールのエントリポイントの名前も`<entry>`です。`--spirv-entry-main`を指定すると、モジュールの中の名前だけがすべて`main`になり、ファイル名とマニフェストは変わりません。

### ゲームに含めるファイル

カーネルはゲームをビルドするときにコンパイルし、ゲームにはその結果だけを含めてください。コンパイラを含める必要はありません。

| ファイル | ゲームに含めるか |
|---|---|
| マニフェストと、そこに書かれたシェーダー(`.spv`または`.dxil`) | 含めます |
| `yiri::manifest`、`yiri::runtime_vk`、`yiri::runtime_dx12` | スタティックライブラリです。リンクすると実行ファイルに入るので、追加するDLLはありません |
| `yiric`と`dxc` | 含めません |

例外は、ゲーム自身がカーネルをコンパイルする場合です。MODに対応する機能や、ゲームを起動したままシェーダーを読み直す機能がその例です。その場合は、`yiric`も含めてください。1つのファイルだけで、インストールは不要です。`dxc`が必要なのは、`--target dxil`を使うときだけです。

シェーダーとマニフェストにライセンス表記は必要ありませんが、デノイザー([`lib/yiri-Denoiser`](../../lib/yiri-Denoiser/README.ja.md))をコンパイルしたシェーダーは例外です。プログラムにそのようなシェーダーや、これらのライブラリ、`yiric`が入っている場合は、[`LICENSE`](../../LICENSE)の内容も一緒に含めてください。`yiric`を含める場合は、[`NOTICE.md`](../../NOTICE.md)の内容も含めてください。

## 必要な作業

カーネルを読み込むときに、次の作業を1回行います。

1. マニフェストを読み込み、[読み込むときに確認すること](#読み込むときに確認すること)の項目を確認します。
2. `bindings`から、VulkanのパイプラインレイアウトまたはD3D12のルートシグネチャを作ります。1つのカーネルのステージは、すべて同じものを使います。
3. ステージごとに、シェーダーファイルからコンピュートパイプラインを作ります。
4. `"generated": true`のバッファを割り当てます。サイズはレイ数で決まります。

フレームごとに、次の作業を行います。

1. カーネルの`resource`の名前でエンジンのリソースを探し、スロットにバインドします。
2. ステージを[決まった順序](#順序)でディスパッチし、ステージとステージの間には必ずバリアを入れます。
3. 結果を読み取る処理の前にバリアを入れます。

## デバイスに必要な機能

デバイスにない機能を使うシェーダーをドライバーに渡すと、原因の分かりにくいエラーで失敗するか、プログラムがクラッシュします。自分でディスパッチするエンジンは、次のことを先に確認します。リファレンスランタイムは自動で確認し、足りない機能の名前を示して拒否します。Vulkanランタイムは、スレッドグループがデバイスの`maxComputeWorkGroupSize`や`maxComputeWorkGroupInvocations`を超えるときも拒否します。

### Vulkan

モジュールは常にSPIR-V 1.6です。そのため、Vulkan 1.3のデバイスと、1.3以上の`apiVersion`が必要です。ほかの機能は、カーネルが使うものだけを有効にすれば十分です。何が必要かは、モジュールの`OpCapability`で分かります。

| カーネルが使うもの | `OpCapability` | 必要なもの |
|---|---|---|
| ray query | `RayQueryKHR`。多くのカーネルでは`RayTraversalPrimitiveCullingKHR`も付きますが、これも`rayQuery`機能に含まれます | `VK_KHR_ray_query`の`rayQuery`、`VK_KHR_acceleration_structure`の`accelerationStructure` |
| `@wavefront(sort: "material")` | `GroupNonUniform`、`GroupNonUniformBallot`。`--wave-queue parity`でコンパイルすると付きません | コンピュートシェーダーでのサブグループ演算(basic、ballot) |
| `wave_lane`、`wave_active_sum` | `GroupNonUniform`、`GroupNonUniformArithmetic` | サブグループ演算(basic、arithmetic) |
| `half` | `Float16`。バッファに置くと、`StorageBuffer16BitAccess`か`UniformAndStorageBuffer16BitAccess`も | `shaderFloat16`と、同じ名前の16ビットストレージ機能 |
| 格納フォーマットを書いたテクスチャ | `StorageImageExtendedFormats`。`r32_float`、`r32_uint`、`rgba32_float`、`rgba16_float`、`rgba8_unorm`、`rgba8_snorm`には付きません | `shaderStorageImageExtendedFormats` |
| 格納フォーマットを書いていない`rwtexture2d`、`rwtexture3d` | 読み取ると`StorageImageReadWithoutFormat`、書き込むと`StorageImageWriteWithoutFormat`。1つの成分だけに代入すると、両方とも付きます | `shaderStorageImageReadWithoutFormat`、`shaderStorageImageWriteWithoutFormat`。Vulkan 1.3では、この機能がなくても、バインドするイメージのフォーマットが`VK_FORMAT_FEATURE_2_STORAGE_READ_WITHOUT_FORMAT_BIT`と`VK_FORMAT_FEATURE_2_STORAGE_WRITE_WITHOUT_FORMAT_BIT`に対応していれば使えます |

ソートするカーネルには、自分で宣言したバッファのほかに、[コンパイラが作ったバッファ](#コンパイラが作ったバッファ)が最大13個必要で、これもすべてストレージバッファです。どのパイプラインレイアウトにもカーネルのバインディングがすべて入るので、ストレージバッファの数を`maxPerStageDescriptorStorageBuffers`と比べてください。コンパイラはこれを検査しません。

### D3D12

DXILは`cs_6_5`プロファイルです。ray queryを使うならレイトレーシングティア1.1、`sort: "material"`または`wave_*`を使うなら`WaveOps`、`half`を使うなら`Native16BitShaderOpsSupported`が必要です。`sort: "material"`は、`--wave-queue parity`でコンパイルすれば`WaveOps`がなくても動きます。DXILにはルートシグネチャが含まれていないので、ホストが作ります。

## マニフェストのフィールド

機械可読のスキーマは[`schema/yiri-manifest-v1.schema.json`](../../schema/yiri-manifest-v1.schema.json)です。以降のバージョンでも、フィールドの意味は変わりませんが、フィールドが追加されることはあります。未知のフィールドは無視してください。スキーマファイルも未知のフィールドを許容するので、エンジンのローダーがこのファイルで検査しても、後で追加されたフィールドで失敗することはありません。

### ルート

| フィールド | 値 | 意味 |
|---|---|---|
| `schema` | `1` | マニフェストのバージョン。1でなければ、読み込まないでください |
| `kernels` | 配列 | ソースファイルで宣言した順のカーネル |

### `kernels[]`

| フィールド | 値 | ある場合 | 意味 |
|---|---|---|---|
| `name` | 文字列 | 常に | カーネル関数の名前 |
| `schedule` | `"megakernel"`、`"wavefront"` | 常に | コンパイルされたスケジュール |
| `numthreads` | 3つの整数 | 常に | カーネルの`@numthreads`。グループ数の計算に使います |
| `stages` | 配列 | 常に | ディスパッチするステージ |
| `bindings` | 配列 | 常に | このカーネルが使うリソースと、コンパイラが作ったバッファ |
| `bounces` | 1以上の整数 | wavefront | `per_bounce`のステージを繰り返す回数 |
| `sort` | `"material"`、`"none"` | wavefront | ヒットをソートするかどうか |
| `fused` | `true` | `sort`が`"none"`のとき | レイを飛ばす処理とシェーディングを、1つのステージで行います |
| `sort_buckets` | 1～1024。`--target hlsl`と`dxil`では255まで | `sort`が`"material"`のとき | ソートバケットの数。バッファのサイズは`stride`にすでに反映されているので、別に計算する必要はありません |
| `capacity` | 1以上の整数 | カーネルに`@wavefront(capacity: …)`を書いたとき | キューバッファの要素数 |
| `queue` | 文字列 | wavefront | キューの名前。ディスパッチには使いません |

### `stages[]`

| フィールド | 値 | 意味 |
|---|---|---|
| `entry` | 文字列 | シェーダーファイル名の中央の部分。SPIR-Vのエントリポイントの名前でもあります |
| `dispatch` | `"rays"`、`"extent"`、`"queue"`、`"single"` | グループ数の決め方。[グループ数](#グループ数)で説明します |
| `per_bounce` | ブール値 | `true`なら、バウンスごとにディスパッチします |
| `rounds` | 0以上の整数。省略可能で、`per_bounce`のステージにのみあります | このステージに処理があるのは、最初から数えてこの数のバウンスだけです。それより後のバウンスでは、省いてかまいません。0なら、処理はまったくありません。フィールドがなければ、すべてのバウンスで処理があります。[順序](#順序)で説明します |

### `bindings[]`

| フィールド | 値 | ある場合 | 意味 |
|---|---|---|---|
| `slot` | 整数 | 常に | Vulkanではbinding番号、D3D12ではレジスタ番号 |
| `name` | 文字列 | 常に | カーネルの`resource`の名前。コンパイラが作ったバッファは`yiri_`で始まります |
| `kind` | 下の表 | 常に | リソースの種類 |
| `generated` | ブール値 | 常に | `true`ならホストが割り当てるバッファ、`false`ならエンジンが名前をもとに設定するリソース |
| `stride` | 整数(バイト) | `buffer`、`constant`、`push`のとき。要素に`half`または`ray`があると、書かれません | `buffer`では要素のストライド、`constant`と`push`ではブロック全体のサイズ |
| `domain` | `"rays"`、`"queue"`、`"single"`、`"indirect"` | `generated`が`true`のとき | 要素数の決め方。[コンパイラが作ったバッファ](#コンパイラが作ったバッファ)で説明します |
| `format` | フォーマットの名前 | カーネルがテクスチャの格納フォーマットを書いたとき | バインドするイメージは、このフォーマットでなければなりません |

### 読み込むときに確認すること

`yiri::Manifest::from_json`と`yiri validate`は、次の規則に反するマニフェストを拒否します。JSONを直接読み取るエンジンも、同じことを確認してください。

- `schema`は1、`numthreads`は1以上の3つの整数です。`capacity`は1以上、`sort_buckets`は1～1024です。
- megakernelのステージは1つです。`sort: "none"`は`fused: true`で、ステージが3つです。`sort: "material"`はステージが9つで、`domain: "indirect"`のバインディングがあります。
- 1つのカーネルの中で、`slot`は重複しません。番号が空いているのは正常です。
- `generated: true`のバインディングには、1以上の`stride`と、`domain`があります。
- `rounds`があれば、0以上の整数です。
- `kind: "push"`は多くても1つで、`stride`は4～128の範囲の4の倍数です。
- `schedule`、`sort`、`dispatch`、`kind`、`domain`、`format`の未知の値は、エラーとして扱います。

## バインディング

### スロット

スロットは、ソースファイルで`resource`を宣言した順序で、0から数えます。カーネルが使わないリソースは、そのカーネルの`bindings`に現れませんが、番号は詰めません。そのため、`1, 3, 6`のように番号が空くことがあります。`bindings`の中での位置ではなく、`slot`を使ってください。コンパイラが作ったバッファには、ファイルのすべてのリソースに続く番号が付きます。

どのステージも同じ番号を使います。ステージのシェーダーは、その中で自分が使うものだけを宣言するので、`bindings`全体から作った1つのレイアウトを、すべてのパイプラインに使えます。

バッファの同じ範囲を2つのスロットにバインドし、そのどちらかで書き込むと、結果は未定義です。シェーダーは、スロットごとに別のバッファだと宣言し、ドライバーはそれを前提に読み書きの順序を入れ替えます。どちらのスロットでも読み取るだけなら、同じ範囲をバインドしてかまいません。

### Vulkan

すべてディスクリプタセット0にあり、binding番号が`slot`です。個数は1、ステージフラグは`VK_SHADER_STAGE_COMPUTE_BIT`です。

| `kind` | ディスクリプタの種類 | エンジンが渡すもの |
|---|---|---|
| `accel` | `ACCELERATION_STRUCTURE_KHR` | TLAS |
| `buffer` | `STORAGE_BUFFER` | `VK_BUFFER_USAGE_STORAGE_BUFFER_BIT`で作ったバッファ |
| `constant` | `UNIFORM_BUFFER` | `VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT`で作ったバッファ |
| `texture2d`、`texture3d` | `SAMPLED_IMAGE` | ビューと、ディスパッチするときのイメージのレイアウト |
| `rwtexture2d`、`rwtexture3d` | `STORAGE_IMAGE` | ビュー。レイアウトは`GENERAL` |
| `sampler` | `SAMPLER` | サンプラー |
| `push` | なし | プッシュ定数。セット0に、この番号のバインディングは作りません |

### D3D12

レジスタ番号が`slot`で、spaceは0です。文字は種類で決まります。番号は文字に関係なく続くので、`t0`、`b1`、`u2`のようになります。

| `kind` | レジスタ | ビュー |
|---|---|---|
| `accel` | `t` | SRV、`RAYTRACING_ACCELERATION_STRUCTURE`。`Location`はTLASのGPUアドレス |
| `texture2d`、`texture3d` | `t` | SRV、`TEXTURE2D`または`TEXTURE3D` |
| `buffer` | `u` | 構造化バッファのUAV。`StructureByteStride`はマニフェストの`stride`、`NumElements`は要素数 |
| `rwtexture2d`、`rwtexture3d` | `u` | UAV、`TEXTURE2D`または`TEXTURE3D` |
| `constant` | `b` | CBV。サイズは`stride`を256の倍数に切り上げた値 |
| `push` | `b` | ルート定数(`32BIT_CONSTANTS`)、`stride / 4`個 |
| `sampler` | `s` | サンプラー |

`buffer<T>`は、カーネルが読み取るだけでもUAVです。バッファは`D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS`で作り、`UNORDERED_ACCESS`状態にしておきます。アップロードヒープのバッファは`GENERIC_READ`状態から変えられないので、`buffer<T>`にバインドできません。

## バッファのサイズ

### 要素の配置と`stride`

`buffer<T>`の要素はstd430で配置され、`stride`はその配列のストライドです。エンジンは`要素数 × stride`バイトを確保し、C++の構造体のフィールドを、下の規則で決まる位置に置きます。2つのターゲットの配置は同じです。

| 型 | サイズ | アラインメント |
|---|---:|---:|
| `bool`、`int`、`uint`、`float` | 4 | 4 |
| 2成分ベクトル | 8 | 8 |
| 3成分ベクトル | 12 | 16 |
| 4成分ベクトル | 16 | 16 |
| `float3x3` | 48 | 16 |
| `float4x4` | 64 | 16 |
| `hit` | 24 | 8 |
| `T[N]` | `T`のストライド × `N` | `T`のアラインメント |
| 構造体 | フィールドをアラインメントに合わせて順に置き、末尾を構造体のアラインメントに切り上げた値 | フィールドのアラインメントのうち最大の値 |

ストライドは、サイズをアラインメントに切り上げた値です。そのため、`buffer<float3>`の`stride`は12ではなく16です。`bool`は、0または1を入れた4バイトの整数です。

```yiri
struct Light {
    pos: float3,
    power: float,
    color: float3,
}
```

この構造体の`stride`は32で、C++側は次のように書きます。

```cpp
struct Light {
  float pos[3];
  float power;
  float color[3];
  float pad;
};
static_assert(sizeof(Light) == 32);
```

`T`に`half`または`ray`が含まれていると、マニフェストに`stride`は書かれません。その場合は、上の規則で、`half`はサイズとアラインメントをどちらも2、`ray`はサイズを32、アラインメントを16として計算します。`buffer<half>`のストライドは2です。

`constant<T>`はstd140で、`stride`はブロック全体のバイト数です。上の規則と違うのは、入れ子の構造体と`hit`のサイズとアラインメントを16の倍数に切り上げる点と、ブロックの末尾を16の倍数に切り上げる点です。そのため、ブロックの中の`hit`は32バイトを、`float`が1つだけの構造体は16バイトを占めます。定数バッファの中には、配列を置けません。

HLSLがマニフェストと違う位置に置くリソースをカーネルが使うと、`--target hlsl`と`--target dxil`が拒否します。位置は、フィールドごとに比較します。

- `buffer<T>`: `T`が3成分ベクトルの場合(HLSLでのストライドは12バイトです)と、`T`に`float3x3`が含まれる場合(HLSLは列を12バイトごとに置きます)。構造体の隙間はコンパイラが埋めるので、気にする必要はありません。
- `constant<T>`: フィールドの位置が変わる場合。HLSLは、フィールドを前のフィールドに続けて置き、16バイトの境界をまたぐ場合と、構造体や行列の場合にのみ、次の16バイトに移します。`uint`の直後の`float3`や、最後の16バイトを埋めきらない構造体の後の`float`がその例です。フィールドを足して隙間を埋めるか、大きいフィールドを前に置いてください。

### コンパイラが作ったバッファ

`"generated": true`のバッファは、コンパイラが宣言し、ホストが割り当てます。サイズは`要素数 × stride`で、要素数は`domain`で決まります。

| `domain` | 要素数 | 内容 |
|---|---|---|
| `rays` | レイ数 | ステージの間で渡すレイの状態。たいてい、複数のバッファに分かれています |
| `queue` | `capacity`、なければレイ数。[フレームをパートに分けて実行する](#フレームをパートに分けて実行する)なら、1つのパートのレイ数で十分です | ヒットのワークアイテムと、それをソートした結果 |
| `single` | 1 | キューの長さと、ソートのカウンター |
| `indirect` | 3 | 間接ディスパッチのグループ数`x`、`y`、`z` |

- これらのバッファの名前、数、`stride`は、カーネルによってもバージョンによっても違います。コンパイラは、レイの状態を、一緒に使う値ごとのバッファに分けるので、`domain: "rays"`のバッファは複数になることがあります。いくつあるかを知る必要はありません。`bindings`を順に調べ、生成バッファをそれぞれ割り当てて、その`slot`にバインドします。
- メモリはGPU専用でかまいません。ホストが読み書きする必要はなく、内容はコンパイラが決めます。ただし、例外が1つあります。バッファ`yiri_<カーネル>_header`の最初の`uint`は、`prepare_dispatch`が終わった後は、現在のバウンスのキューに入っているワークアイテムの数です。これを読み取ると、バウンスごとのヒットの数が分かります。
- `domain`が`indirect`のバッファには、Vulkanでは`VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT`も必要です。
- `capacity`がレイ数より小さければ、ディスパッチしないでください。フレームをパートに分けて実行するなら、1つのパートのレイ数と比べます。シェーダーは、キューがあふれるかどうかを検査しません。`domain`が`queue`のバッファがないカーネルでは、`capacity`は何の効果もなく、`yiri::plan_kernel`も参照しません。

### バインドする範囲

ディスクリプタの範囲(Vulkanの`range`、D3D12の`NumElements`)は、`要素数 × stride`に正確に合わせます。大きなバッファの一部を切り出して使う場合や、余裕を持って確保したバッファをバインドする場合も同じです。カーネルの`buf.len()`は、バインドされたバイト数を`stride`で割った値で、wavefrontのステージは、レイの状態のバッファの長さからレイ数を求めます。`rays`のバッファの範囲がレイ数より大きいと、最後のグループの余分なスレッドまでレイとして実行されます。小さいと、後ろのほうのレイが、エラーも出ずに抜け落ちます。

ライトのないシーンのライト一覧のように、要素のないバッファの`len()`は、0になる必要があります。しかし、長さが0の範囲は、どちらのAPIでもバインドできません。D3D12では、リソースなしで作ったUAV(ヌルUAV)をバインドします。Vulkanでは、`VK_EXT_robustness2`の`nullDescriptor`を有効にして、`VK_NULL_HANDLE`をバインドします。この機能が使えない場合は、要素数を定数として別に渡します。

Vulkanでは、ドライバーがバインドされた範囲を4バイト単位に切り上げて数えることもあります。AMD Radeon RX 9070 XTでは、要素が1つの`buffer<half>`の`len()`は、1ではなく2です。`buffer<half>`の要素数が奇数になる可能性があれば、その数も定数として渡します。

### 生成バッファの寿命

生成バッファの内容が使われるのは、最初のステージから最後のステージまでの間だけです。前のフレームの内容は結果に影響しないので、0で埋めておく必要はありません。最後のステージが終われば、同じメモリをほかの用途に使えます。

同じ生成バッファを使う2つのフレームが、GPU上で重なってはいけません。1つのキューに順に記録し、間にバリアを入れるなら、バッファは1組で十分です。別々のキューで重ねて実行するなら、キューごとに1組ずつ用意します。

## テクスチャとサンプラー

次元は`kind`で分かります。`texture2d`と`rwtexture2d`には2Dビューを、`texture3d`と`rwtexture3d`には3Dビューをバインドします。カーネルはミップ0だけを読み取ります。`.sample`は、サンプラーを使ってLOD 0でフィルタリングします。`.load`は、ミップ0のテクセルをそのまま読み取ります。

`format`があれば、イメージのフォーマットは、それと正確に一致しなければなりません。なければ、カーネルが読み書きする型と同じ種類(浮動小数点数、`int`、`uint`)のフォーマットを、エンジンが選びます。

| `format` | Vulkan (`VK_FORMAT_`) | DXGI (`DXGI_FORMAT_`) | カーネルの型 |
|---|---|---|---|
| `r8_unorm` | `R8_UNORM` | `R8_UNORM` | `float` |
| `r8_uint` | `R8_UINT` | `R8_UINT` | `uint` |
| `rg8_unorm` | `R8G8_UNORM` | `R8G8_UNORM` | `float2` |
| `rgba8_unorm` | `R8G8B8A8_UNORM` | `R8G8B8A8_UNORM` | `float4` |
| `rgba8_snorm` | `R8G8B8A8_SNORM` | `R8G8B8A8_SNORM` | `float4` |
| `r16_float` | `R16_SFLOAT` | `R16_FLOAT` | `float` |
| `r16_unorm` | `R16_UNORM` | `R16_UNORM` | `float` |
| `r16_uint` | `R16_UINT` | `R16_UINT` | `uint` |
| `rg16_float` | `R16G16_SFLOAT` | `R16G16_FLOAT` | `float2` |
| `rgba16_float` | `R16G16B16A16_SFLOAT` | `R16G16B16A16_FLOAT` | `float4` |
| `rgba16_unorm` | `R16G16B16A16_UNORM` | `R16G16B16A16_UNORM` | `float4` |
| `rgba16_snorm` | `R16G16B16A16_SNORM` | `R16G16B16A16_SNORM` | `float4` |
| `r32_float` | `R32_SFLOAT` | `R32_FLOAT` | `float` |
| `r32_uint` | `R32_UINT` | `R32_UINT` | `uint` |
| `rg32_float` | `R32G32_SFLOAT` | `R32G32_FLOAT` | `float2` |
| `rgba32_float` | `R32G32B32A32_SFLOAT` | `R32G32B32A32_FLOAT` | `float4` |
| `rgb10a2_unorm` | `A2B10G10R10_UNORM_PACK32` | `R10G10B10A2_UNORM` | `float4` |

D3D12でカーネルが`rwtexture2d`または`rwtexture3d`を読み取る場合、フォーマットによっては、デバイスが`TypedUAVLoadAdditionalFormats`に対応している必要があります。

## ディスパッチ

### 順序

```text
最初のステージ                          # per_bounce: false
bounces回繰り返す:
    per_bounce: trueのすべてのステージ  # stagesに書かれた順
最後のステージ                          # per_bounce: false
```

**処理のないステージ**: ステージに`rounds`があれば、0から数えた番号が`rounds`以上のバウンスでは、そのステージを、直後のバリアと一緒に省いてかまいません。これは、時間を節約するためだけのものです。ホストがこのフィールドを知らずにすべてのステージを実行しても、その場合はシェーダーが何も変えないので、結果は同じです。`yiri::plan_kernel`と、2つのリファレンスランタイムは、これらのステージを省きます。`sort: "material"`のカーネルのほとんどでは、`queue_reset`が`rounds: 1`、`sort_count`と`sort_offsets`が`rounds: 0`なので、1回のバウンスのディスパッチは、7回ではなく4回になります。レイの状態が非常に大きいカーネルは、7つすべてを使い、`rounds`がありません。

megakernelは、1つのステージを1回ディスパッチして終わりです。

ステージは、バウンスループの条件を改めて検査しません。繰り返す回数はホストが決め、カーネルに書かれた回数が`bounces`です。ループの前のコードが最初のバウンスに含まれていることがあるので、少なくとも1回は実行してください。`bounces`より少なく実行すると、その分だけ経路が早く打ち切られ、megakernelと結果が変わります。すべてのレイが早く終わったかどうかを調べる必要はありません。終わったレイのスレッドはすぐに戻り、キューが空なら、間接ディスパッチのグループ数が0になります。

### グループ数

| `dispatch` | x | y | z |
|---|---|---|---|
| `rays` | `ceil(レイ数 / numthreads[0])` | 1 | 1 |
| `extent` | `ceil(幅 / numthreads[0])` | `ceil(高さ / numthreads[1])` | 1 |
| `single` | 1 | 1 | 1 |
| `queue` | `domain`が`indirect`のバッファから読み取ります | | |

`extent`は、`numthreads`のyまたはzが1より大きいmegakernelにのみ現れます。wavefrontのディスパッチは1次元で、`numthreads`のyとzは1です。ほかのmegakernelは`rays`です。

レイ数が`numthreads[0]`の倍数でなければ、最後のグループに余分なスレッドが生じます。wavefrontのステージは、レイの状態のバッファの長さを使ってこれを除外します。megakernelでは、カーネルが自分で除外する必要があります。カーネルが`if i >= dst.len() { return; }`のように除外しないなら、レイ数を倍数に合わせるか、切り上げたサイズでバッファを確保します。`extent`の幅と高さも同じです。

1回のディスパッチのグループ数には上限があります。D3D12では次元ごとに65,535、Vulkanではデバイスの`maxComputeWorkGroupCount`で、少なくとも65,535です。`@numthreads(64, 1, 1)`なら、1回に4,194,240本のレイまでです。3840×2160(8,294,400本のレイ)を1回で実行するには、カーネルの`@numthreads`を`(128, 1, 1)`以上にします。

### 間接ディスパッチ

`queue`ステージのグループ数を知っているのはGPUです。バウンスごとに、`prepare_dispatch`ステージがキューの長さからグループ数を計算し、`domain`が`indirect`のバッファの先頭12バイトに、3つの`uint`(x、y、z)として書き込みます。ホストはこの値を読み取りません。

- Vulkanでは、オフセット0で`vkCmdDispatchIndirect`を呼び出します。
- D3D12では、引数が`D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH`1つで、`ByteStride`が12のコマンドシグネチャを作り、最大個数1とオフセット0で`ExecuteIndirect`を呼び出します。

### フレームをパートに分けて実行する

レイの状態とキューがGPUのラストレベルキャッシュより大きいと、どのステージも、それらをメモリから読み取り直すことになります。その場合は、wavefrontのフレームをパートに分けて実行すると、速くなることがあります。レイをいくつかのパートに分け、パートごとに、最初のステージから最後のステージまでの順序全体を1回ずつ実行し、パートの間には、ステージの間と同じバリアを入れます。シェーダーもマニフェストも変わりません。

同じフレームの中で、あるレイが書き込んだものを別のレイが読み取るのでなければ、結果は同じです。そのような要素をバウンスループの前に読み取るカーネルでは、結果が変わることがあります。次のパートが始まる前に、最初のパートが終わっているからです。この順序は、megakernelでも決まっていません。

パートを増やすとディスパッチも増えるので、キャッシュに収まるフレームは遅くなります。レイが262,144本の`path_trace`を2つのパートに分けると、かかる時間が25%長くなりました(AMD Radeon RX 9070 XT)。両方を測定してください。

**計画**: `HostRequest::part_rays`に、1つのパートのレイ数を設定します。この値は、スレッドグループ単位に切り上げられます。すると、計画の`sequence`に、すべてのパートが順に入ります。`rays`のディスパッチでは、`base_x`が最初のグループ、`groups_x`がそのパートのグループ数です。ほかのディスパッチは変わりません。カーネルに`capacity`がなければ、`domain: "queue"`のバッファは、1つのパートの分のサイズで済みます。ディスパッチは、すべてのパートを合わせて1,048,576個までです。既定値の0では、フレームを分けずに実行します。ディスパッチを`base_x`から始められないホストでは、`part_rays`を設定しないでください。`base_x`がないと、どのパートも最初のレイをもう一度実行することになります。

`yiri::part_rays_for_cache(kernel, ray_count, cache_bytes)`は、パートのサイズを提案します。フレームを分けずに実行するほうがよい場合は、0を返します。megakernelの場合、フレームがキャッシュの2倍より小さい場合、キャッシュに65,536本のレイが入らない場合です。キャッシュのサイズは、VulkanからもD3D12からも分かりません。RX 9070 XTでは64 MBです。

**Vulkan**: `rays`のステージのパイプラインを`VK_PIPELINE_CREATE_DISPATCH_BASE_BIT`で作り、これらのステージを`vkCmdDispatchBase(cmd, base_x, 0, 0, groups_x, 1, 1)`で記録します。デバイスのグループ数の上限は`base_x + groups_x`に適用されるので、パートに分けても、1つのフレームで使えるレイ数は増えません。`HostResources::part_rays`を設定すると、リファレンスランタイムがこれをすべて行います。

**D3D12**: ディスパッチは、常にグループ0から始まります。代わりに、最初のレイの番号を、プッシュ定数としてカーネルに渡します。この方法は、Vulkanでも使えます。

```yiri
// ...
struct Part {
    first: uint,
}

resource part: push<Part>;
// ...
    let idx = id.x + part.first;
    if idx >= origins.len() { return; }
// ...
```

カーネルは、1つのパートのレイ数で`build`します。次に、`frame_sequence(set, push)`の結果を、パートごとに`first`を変えて1回ずつつなげ、全体を1つの列として記録します。`return`は、ほかのパートより短くなることのある、最後のパートのためのものです。この方法では、生成バッファのサイズは、どれも1つのパートの分で済みます。

## バリア

マニフェストには、ステージがどのバッファを読み書きするかは書かれていません。すべてのステージがすべてのバッファを読み書きするとみなして、バリアを入れます。

### ステージの間

次のバウンスに移るところも含めて、連続する2つのディスパッチの間に、必ず1つ入れます。

- Vulkan: メモリバリア1つ。前側はパイプラインステージ`COMPUTE_SHADER`の`SHADER_WRITE`、後側はパイプラインステージ`COMPUTE_SHADER`と`DRAW_INDIRECT`の`SHADER_READ`、`SHADER_WRITE`、`INDIRECT_COMMAND_READ`です。`DRAW_INDIRECT`を入れ忘れると、間接ディスパッチが古いグループ数を読み取ります。
- D3D12: リソースを指定しないUAVバリア1つ。さらに、`ExecuteIndirect`の直前に、間接引数バッファを`UNORDERED_ACCESS`から`INDIRECT_ARGUMENT`に遷移させ、直後に戻します。同じ場所に入れるバリアは、1回の`ResourceBarrier`の呼び出しにまとめて渡すと、かかる時間が短くなります。

### フレームの前と後

最初のステージの前には、カーネルが読み取るものを作った処理のためのバリアが必要です。アップロードしたバッファ、前のパスが書き込んだテクスチャ、作ったばかりのTLASがこれに当たります。TLASのバリアは、Vulkanでは、加速構造のビルドの書き込みと、パイプラインステージ`COMPUTE_SHADER`の`ACCELERATION_STRUCTURE_READ`の間に置きます。

最後のステージの後には、結果を読み取る処理のためのバリアを入れます。同じ生成バッファを使う次のフレームや次のカーネルが続く場合は、その前に、ステージの間と同じバリアを入れます。

あるカーネルが`texture2d`として、別のカーネルが`rwtexture2d`として使うテクスチャは、その間でエンジンがレイアウトまたは状態を変えます。Vulkanでは、両方とも`GENERAL`レイアウトのままでもかまいません。D3D12では、`UNORDERED_ACCESS`と`NON_PIXEL_SHADER_RESOURCE`の間の遷移が必要です。

## ディスパッチごとに渡す定数

カーネルの`push<T>`リソースは、ディスパッチごとに変えられる小さな定数です。マニフェストには、`kind: "push"`のバインディング1つとして現れます。

```json
{ "slot": 0, "name": "params", "kind": "push", "stride": 48, "generated": false }
```

`stride`はブロックのバイト数です。4の倍数で、128を超えません。フィールドは、[要素の配置と`stride`](#要素の配置とstride)のstd430の規則で配置されます。スロット番号を1つ占めますが、ディスクリプタではありません。

- Vulkan: パイプラインレイアウトに、オフセット0、サイズ`stride`、`VK_SHADER_STAGE_COMPUTE_BIT`のプッシュ定数の範囲を1つ置き、`vkCmdPushConstants`で値を設定します。
- D3D12: ルートシグネチャに`32BIT_CONSTANTS`のルートパラメーターを1つ(`ShaderRegister`は`slot`、`Num32BitValues`は`stride / 4`)置き、`SetComputeRoot32BitConstants`で値を設定します。

wavefrontカーネルでは、1つのフレームのすべてのステージに同じバイト列を設定します。カーネルで定数を読み取る場所が、複数のステージに分かれるからです。[フレームのパート](#フレームをパートに分けて実行する)ごとに違う定数を渡すなら、1つのパートのすべてのステージに同じバイト列を設定します。同じように、`constant`バッファの内容も、最初のステージから最後のステージまでの間に変えてはいけません。D3D12で別のルートシグネチャに切り替えると、前に設定したルート引数は使えなくなるので、定数も設定し直します。

## リソースだけを変えて再びディスパッチする

パイプラインは、リソースに結び付いていません。あるパスがAを読み取ってBに書き込み、次のパスがBを読み取ってAに書き込むピンポン処理では、カーネルを1回だけコンパイルし、ディスクリプタセット(D3D12ではディスクリプタテーブル)を2つ作って、交互にバインドします。セットごとに変えるのは`generated: false`のリソースだけで、コンパイラが作ったバッファは同じものをバインドします。2つのパスの間には、ステージの間と同じバリアを入れます。

## `yiri::plan_kernel`

`yiri::plan_kernel`は、マニフェストのカーネルとレイ数を受け取り、割り当てるバイト数とディスパッチの一覧を返します。計算だけをする関数です。割り当てと記録は、エンジンが行います。

### CMakeパッケージ

[リリースページ](https://github.com/quartzne/yiric/releases)のライブラリパッケージ(`yiri-lib-v<N>-…`、`<N>`はバージョンの番号)には、CMakeパッケージ`yiri`が、ヘッダー、静的ライブラリと一緒に入っています。そのOSで使えるターゲットがすべてそろっています。好きな場所に展開してください。

| ライブラリパッケージ | ビルド環境 |
|---|---|
| Windows、x64 | Visual Studio 2022。ランタイムライブラリは`/MD`(Release)と`/MDd`(Debug) |
| Linux、x64 | Ubuntu 22.04のGCC 11。位置独立コードなので、共有ライブラリにも組み込めます |

ほかのコンパイラやほかのランタイムライブラリを使う場合は、yiriをソースからビルドします。同じCMakeパッケージができます。

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
cmake --install build --config Release --prefix "$PWD/inst"
```

使う側では、`CMAKE_PREFIX_PATH`に、展開またはインストールしたフォルダーを指定し、次のようにリンクします。

```cmake
cmake_minimum_required(VERSION 3.20)
project(print_plan LANGUAGES CXX)

find_package(yiri CONFIG REQUIRED)

add_executable(print_plan print_plan.cpp)
target_link_libraries(print_plan PRIVATE yiri::manifest)
```

ヘッダーにはC++20が必要ですが、自分で設定する必要はありません。`yiri::manifest`とランタイムがコンパイル機能`cxx_std_20`をエクスポートするので、これらにリンクするターゲットには、CMakeが自動で設定します。

| ターゲット | ヘッダー | パッケージに含まれる条件 |
|---|---|---|
| `yiri::manifest` | `yiri/manifest.hpp` | 常に |
| `yiri::runtime_vk` | `yiri/runtime_vk.hpp` | Vulkan SDKのある環境で、`YIRI_BUILD_RUNTIME=ON`(既定)でビルドしたとき |
| `yiri::runtime_dx12` | `yiri/runtime_dx12.hpp` | Windowsで、`YIRI_BUILD_RUNTIME=ON`でビルドしたとき |

- ライブラリはすべて静的です。Visual Studioでは、yiriとエンジンの構成(Release、Debug)が同じでなければリンクできません。Windows用のライブラリパッケージには両方が入っていて、CMakeが適切なほうを選びます。ソースからビルドするときも、両方の構成を同じフォルダーにインストールできます。
- Vulkanが必要なのは`yiri::runtime_vk`だけです。Vulkanが見つからなくてもパッケージは見つかり、`yiri::manifest`を使えます。
- 特定のターゲットが必要な場合は、`find_package(yiri CONFIG REQUIRED COMPONENTS runtime_vk)`のように書きます。名前は`manifest`、`runtime_vk`、`runtime_dx12`です。ない場合は、`find_package`が理由を示して失敗します。
- `find_package(yiri 1 …)`のようにバージョンを書くと、CMakeは、そのバージョンと、以降のすべてのバージョンのパッケージを受け付けます。

このパッケージを使うプロジェクトが2つあります。[`samples/render`](../../samples/render/README.ja.md)はカーネルを実行して画像を保存し、[`samples/host-plan`](../../samples/host-plan)はマニフェストを読み込むだけです。

### プログラム

マニフェストに含まれるカーネルごとに、1920×1080の画面の計画を表示します。

```cpp
#include <yiri/manifest.hpp>

#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  std::ifstream file(argv[1], std::ios::binary);
  std::ostringstream text;
  text << file.rdbuf();

  yiri::Manifest manifest;
  std::string err;
  if (!yiri::Manifest::from_json(text.str(), manifest, err)) {
    std::cerr << argv[1] << ": " << err << "\n";
    return 1;
  }

  yiri::HostRequest request;
  request.ray_count = 1920 * 1080;
  request.width = 1920;
  request.height = 1080;

  for (const yiri::KernelManifest& kernel : manifest.kernels) {
    yiri::HostPlan plan;
    if (!yiri::plan_kernel(kernel, request, plan, err)) {
      std::cerr << kernel.name << ": " << err << "\n";
      return 1;
    }
    for (const yiri::PlannedBuffer& b : plan.buffers) {
      if (!b.generated) continue;
      std::cout << "allocate slot " << b.slot << " " << b.name << ": " << b.count << " * "
                << *b.stride << " = " << b.bytes << " bytes\n";
    }
    for (const yiri::PlannedDispatch& d : plan.sequence) {
      std::cout << "dispatch " << d.entry;
      if (d.indirect) std::cout << " indirect\n";
      else std::cout << " " << d.groups_x << " " << d.groups_y << " " << d.groups_z << "\n";
    }
  }
}
```

### 入力と出力

`HostRequest`には、エンジンが値を入れます。

| フィールド | 意味 |
|---|---|
| `ray_count` | レイ数。`rays`と`queue`のステージがあるときに使います |
| `width`、`height` | 画面サイズ。`extent`のステージがあるときに使います |
| `bounces` | 繰り返すバウンス数。0なら、マニフェストの`bounces`を使います。ディスパッチが全部で1,048,576個を超えると、計画は失敗します |
| `part_rays` | wavefrontの[フレームをパートに分けて実行する](#フレームをパートに分けて実行する)ときの、1つのパートのレイ数。0なら、分けずに実行します。megakernelでは無視します |

`HostPlan`が結果です。

| フィールド | 意味 |
|---|---|
| `kernel`、`schedule`、`numthreads` | マニフェストの値 |
| `required` | エンジンが用意するリソースの名前。`generated: false`のバインディングすべてで、`push`も含みます |
| `buffers` | すべてのバインディング。生成バッファでは、`count`と`bytes`に値が入ります。`push`では、`count`が1で、`bytes`がブロックのサイズです。ほかのバインディングでは、どちらも0です |
| `sequence` | ディスパッチする順に並んだステージ。`indirect`が`true`なら間接ディスパッチで、そうでなければ`groups_x`、`groups_y`、`groups_z`を使います。`base_x`は最初のグループの番号です。0以外になるのは、フレームをパートに分けて実行するときだけです |

失敗すると`false`を返し、`err`に理由を書きます。失敗するのは、`from_json`が調べる規則に反するとき、キューのあるカーネルの`capacity`がレイ数(パートに分けて実行するなら、1つのパートのレイ数)より小さいとき、`extent`ステージがあるのに幅または高さが0のとき、生成バッファのサイズが64ビットを超えるとき、グループ数が32ビットを超えるとき、ディスパッチが1,048,576個を超えるときです。デバイスのグループ数の上限は調べないので、エンジンが確認します。

同じヘッダーの`yiri::part_rays_for_cache`はパートのサイズを提案し、`yiri::find_push(kernel)`は`push`のバインディングを探して返し、`yiri::image_kind_dims(kind)`はイメージの次元(2、3、イメージでなければ0)を、`yiri::image_kind_storage(kind)`はストレージイメージかどうかを返します。コンパイルせずに計画だけを見るには、`yiri plan out/k.yiri.json --rays 2073600`を使います。

## 例: ソートするwavefrontの1フレーム

[`examples/wavefront-sort.yiri`](../../examples/wavefront-sort.yiri)を、1920×1080、1ピクセルにつき1本のレイで実行します。

```bash
yiric examples/wavefront-sort.yiri -o out/wf
```

`out/wf.yiri.json`は次のとおりです。

```json
{
  "schema": 1,
  "kernels": [
    {
      "name": "path_trace",
      "schedule": "wavefront",
      "numthreads": [64, 1, 1],
      "queue": "hits",
      "sort": "material",
      "bounces": 4,
      "sort_buckets": 8,
      "stages": [
        { "entry": "path_trace_init", "dispatch": "rays", "per_bounce": false },
        { "entry": "path_trace_queue_reset", "dispatch": "single", "per_bounce": true, "rounds": 1 },
        { "entry": "path_trace_generate", "dispatch": "rays", "per_bounce": true },
        { "entry": "path_trace_prepare_dispatch", "dispatch": "single", "per_bounce": true },
        { "entry": "path_trace_sort_count", "dispatch": "queue", "per_bounce": true, "rounds": 0 },
        { "entry": "path_trace_sort_offsets", "dispatch": "single", "per_bounce": true, "rounds": 0 },
        { "entry": "path_trace_sort_scatter", "dispatch": "queue", "per_bounce": true },
        { "entry": "path_trace_shade", "dispatch": "queue", "per_bounce": true },
        { "entry": "path_trace_resolve", "dispatch": "rays", "per_bounce": false }
      ],
      "bindings": [
        { "slot": 0, "name": "scene", "kind": "accel", "generated": false },
        { "slot": 1, "name": "origins", "kind": "buffer", "stride": 16, "generated": false },
        { "slot": 2, "name": "radiance", "kind": "buffer", "stride": 16, "generated": false },
        { "slot": 3, "name": "material_ids", "kind": "buffer", "stride": 4, "generated": false },
        { "slot": 4, "name": "yiri_path_trace_header", "kind": "buffer", "generated": true, "stride": 72, "domain": "single" },
        { "slot": 5, "name": "yiri_path_trace_items", "kind": "buffer", "generated": true, "stride": 12, "domain": "queue" },
        { "slot": 6, "name": "yiri_path_trace_sorted", "kind": "buffer", "generated": true, "stride": 12, "domain": "queue" },
        { "slot": 7, "name": "yiri_path_trace_state", "kind": "buffer", "generated": true, "stride": 36, "domain": "rays" },
        { "slot": 8, "name": "yiri_path_trace_dispatch", "kind": "buffer", "generated": true, "stride": 4, "domain": "indirect" },
        { "slot": 9, "name": "yiri_path_trace_state1", "kind": "buffer", "generated": true, "stride": 12, "domain": "rays" },
        { "slot": 10, "name": "yiri_path_trace_alive", "kind": "buffer", "generated": true, "stride": 4, "domain": "rays" }
      ]
    }
  ]
}
```

レイは2,073,600本です。`capacity`がないので、キューの要素数も同じです。レイの状態は、スロット7、9、10の3つのバッファに分かれています。上のプログラムが表示する割り当ては、次のとおりです。

```text
allocate slot 4 yiri_path_trace_header: 1 * 72 = 72 bytes
allocate slot 5 yiri_path_trace_items: 2073600 * 12 = 24883200 bytes
allocate slot 6 yiri_path_trace_sorted: 2073600 * 12 = 24883200 bytes
allocate slot 7 yiri_path_trace_state: 2073600 * 36 = 74649600 bytes
allocate slot 8 yiri_path_trace_dispatch: 3 * 4 = 12 bytes
allocate slot 9 yiri_path_trace_state1: 2073600 * 12 = 24883200 bytes
allocate slot 10 yiri_path_trace_alive: 2073600 * 4 = 8294400 bytes
```

エンジンが用意するのは、TLASの`scene`、レイごとに16バイトの`origins`と`radiance`(それぞれ33,177,600バイト)、三角形ごとに4バイトの`material_ids`です。

ディスパッチは19回です。`init`と`queue_reset`が1回ずつ、4つのステージが4回のバウンスで16回、`resolve`が1回です。`sort_count`と`sort_offsets`は`rounds: 0`なので、現れません。最初のバウンスまでは次のとおりです。その後、`generate`から`shade`までがさらに3回繰り返され、`path_trace_resolve 32400 1 1`で終わります。32,400は2,073,600 / 64です。

```text
dispatch path_trace_init 32400 1 1
dispatch path_trace_queue_reset 1 1 1
dispatch path_trace_generate 32400 1 1
dispatch path_trace_prepare_dispatch 1 1 1
dispatch path_trace_sort_scatter indirect
dispatch path_trace_shade indirect
```

### Vulkanで記録する

`layout`はスロット0～10を含むパイプラインレイアウト、`set`はそこにリソースをバインドしたディスクリプタセット、`pipelines`はエントリポイントの名前をキーにしたパイプライン、`indirect_args`はスロット8のバッファです。

```cpp
#include <vulkan/vulkan.h>
#include <yiri/manifest.hpp>

#include <string>
#include <unordered_map>

void record(VkCommandBuffer cmd, const yiri::HostPlan& plan, VkPipelineLayout layout,
            VkDescriptorSet set, const std::unordered_map<std::string, VkPipeline>& pipelines,
            VkBuffer indirect_args) {
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
  for (size_t i = 0; i < plan.sequence.size(); ++i) {
    const yiri::PlannedDispatch& d = plan.sequence[i];
    if (i > 0) {
      VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
      barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
      barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                              VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
      vkCmdPipelineBarrier(
          cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
          VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, 0,
          1, &barrier, 0, nullptr, 0, nullptr);
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines.at(d.entry));
    if (d.indirect) {
      vkCmdDispatchIndirect(cmd, indirect_args, 0);
    } else {
      vkCmdDispatch(cmd, d.groups_x, d.groups_y, d.groups_z);
    }
  }
}
```

### D3D12で記録する

`root`は、`t0`と`u1`～`u10`を1つのディスクリプタテーブルに入れたルートシグネチャです。`table`のあるディスクリプタヒープは、エンジンが先にバインドしておきます。`indirect_args`は`UNORDERED_ACCESS`状態で渡され、同じ状態で返ります。

```cpp
#include <d3d12.h>
#include <yiri/manifest.hpp>

#include <string>
#include <unordered_map>

void record(ID3D12GraphicsCommandList* cmd, const yiri::HostPlan& plan, ID3D12RootSignature* root,
            D3D12_GPU_DESCRIPTOR_HANDLE table,
            const std::unordered_map<std::string, ID3D12PipelineState*>& pipelines,
            ID3D12Resource* indirect_args, ID3D12CommandSignature* dispatch_signature) {
  auto transition = [&](D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = indirect_args;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    cmd->ResourceBarrier(1, &b);
  };
  cmd->SetComputeRootSignature(root);
  cmd->SetComputeRootDescriptorTable(0, table);
  for (size_t i = 0; i < plan.sequence.size(); ++i) {
    const yiri::PlannedDispatch& d = plan.sequence[i];
    if (i > 0) {
      D3D12_RESOURCE_BARRIER uav{};
      uav.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
      cmd->ResourceBarrier(1, &uav);
    }
    cmd->SetPipelineState(pipelines.at(d.entry));
    if (d.indirect) {
      transition(D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
      cmd->ExecuteIndirect(dispatch_signature, 1, indirect_args, 0, nullptr, 0);
      transition(D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    } else {
      cmd->Dispatch(d.groups_x, d.groups_y, d.groups_z);
    }
  }
}
```

## リファレンスランタイム

ここまでの処理をすべて行うライブラリです。エンジンのデバイスとコマンドバッファを受け取って使えます。エンジンが自分のRHIに置き換えるときに、比較の基準としても使えます。

```cpp
#include <yiri/runtime_vk.hpp>

#include <stdexcept>
#include <utility>

template <class T>
T take(yiri::vk::Result<T> r) {
  if (!r.ok()) throw std::runtime_error(r.error);
  return std::move(r.value);
}

yiri::vk::Gpu wrap_engine_device(VkInstance instance, VkPhysicalDevice physical, VkDevice device,
                                 VkQueue queue, uint32_t queue_family) {
  yiri::vk::ExternalDevice ext;
  ext.instance = instance;
  ext.physical = physical;
  ext.device = device;
  ext.queue = queue;
  ext.queue_family = queue_family;
  ext.buffer_device_address = true;
  return take(yiri::vk::Gpu::from_external(ext));
}

yiri::vk::StagedKernel load(const yiri::vk::Gpu& gpu, const yiri::vk::HostResources& host) {
  return take(yiri::vk::StagedKernel::build(gpu, "out/wf.yiri.json", "out", "wf", host));
}

void record_frame(const yiri::vk::Gpu& gpu, const yiri::vk::StagedKernel& kernel,
                  VkCommandBuffer cmd) {
  yiri::vk::record_sequence(gpu, cmd, take(kernel.frame_sequence()));
}
```

| 処理 | Vulkan、`yiri::vk` | D3D12、`yiri::dx12` |
|---|---|---|
| デバイスの作成 | `Gpu::create` | `Device::create` |
| エンジンのデバイスの受け取り | `Gpu::from_external(ExternalDevice)` | `Device::from_external(ID3D12Device5*)` |
| パイプライン、生成バッファ、ディスクリプタの作成 | `StagedKernel::build` | `StagedKernel::build` |
| 1フレーム分のステップの取得 | `StagedKernel::frame_sequence` | `StagedKernel::frame_sequence` |
| エンジンのコマンドバッファへの記録 | `record_sequence(gpu, cmd, steps)` | `record_sequence(cmd, steps)` |
| サブミットとGPU時間の測定(ミリ秒単位)。`run_sequence_timed`は、ステップごとに値を1つずつ返します | `run_sequence`、`run_sequence_timed` | `Queue::run_sequence_gpu`、`Queue::run_sequence_timed` |
| リソースだけを変えたセットの追加 | `StagedKernel::add_binding_set` | `StagedKernel::add_binding_set` |

`HostResources`には、カーネルの`resource`の名前でリソースを入れます。`named`は`buffer`と`constant`に、`images`はテクスチャに、`samplers`はサンプラーにバインドされます。`ray_count`と`extent`もここに書きます。Vulkanでは`part_rays`も書けます。足りない名前があると、`build`は、その名前と入れる場所を示して失敗します。

`accel`には`tlas`がバインドされます。Vulkanでは`VkAccelerationStructureKHR`、D3D12ではTLASのGPUアドレスです。指定し忘れても、エラーもメッセージも出ず、レイが何にもヒットしない空のシーンになります。Vulkanで空のままにするには、`nullDescriptor`が有効になっている必要があります。無効なら、ランタイムが作ったデバイスでは`build`が失敗しますが、エンジンが渡したデバイスでは検査しません。

エンジンが作ったリソースを渡すときは、ランタイムの構造体の次のフィールドに値を入れます。

| 構造体 | Vulkan | D3D12 |
|---|---|---|
| `Buffer` | `buffer`、`size`。バッファ全体をバインドするので、`VkBuffer`のサイズは`要素数 × stride`でなければなりません | `resource`、`gpu_va`、`size`(`要素数 × stride`)、`stride`(マニフェストの値) |
| `Image` | `view`、`layout`、`format`。3Dなら、`view_type`を`VK_IMAGE_VIEW_TYPE_3D`にします | `resource`、`format`。3Dなら、`depth`も書き、`dimension`を`D3D12_RESOURCE_DIMENSION_TEXTURE3D`にします |
| `Sampler` | `sampler` | `desc` |

- マニフェストの最初のカーネルだけを実行します。カーネルごとにソースファイルを分けてください。
- デバイスがray queryに対応している必要があります。カーネルがレイを飛ばさない場合も、エンジンのデバイスを渡す場合も同じです。Vulkanで`VK_KHR_ray_query`か`VK_KHR_acceleration_structure`がない場合と、D3D12でレイトレーシングティア1.1がない場合、`create`と`from_external`は失敗します。
- Vulkanランタイムは、マニフェストの`entry`でパイプラインを作ります。`--spirv-entry-main`でコンパイルしたモジュールは使えません。
- `Gpu::create`は、カーネルによって必要になる機能(`half`、16ビットストレージ、テクスチャの格納フォーマット、`nullDescriptor`)を、デバイスが対応している範囲で有効にします。
- シェーダーが要求する機能がデバイスにない場合や、バインドするイメージのフォーマットにデバイスがその用途で対応していない場合、`build`は、カーネルと機能の名前を示して拒否します。エンジンが渡したVulkanデバイスでは、ハードウェアが対応しているかどうかまでしか調べません。エンジンがその機能を有効にしたかどうかは分かりません。
- 要素のないバッファは、サイズ0で`create_buffer`を呼び出して作ります。エンジンが渡したVulkanデバイスで、そのバッファの`len()`を0にするには、`nullDescriptor`を有効にし、下の`null_descriptor`を`true`にする必要があります。
- D3D12の`create_host_buffer`と`create_constant_buffer`が作ったバッファは、`constant<T>`にのみバインドします。`buffer<T>`にバインドすると、`build`が拒否します。
- レイ数と画面サイズは、`build`のときに決まります。サイズが変わったら、もう一度`build`します。
- 渡したリソースのオブジェクトと`StagedKernel`は、GPUが使い終わるまで破棄しないでください。ステップは`StagedKernel`の中を指しています。
- `push`を使うカーネルには、`frame_sequence(set, push)`でバイト列を渡します。バイト列のない`frame_sequence()`はエラーです。
- `add_binding_set`が返した番号を`frame_sequence(set, push)`に渡すと、そのセットをバインドします。指定しなかった名前は、セット0から引き継ぎます。TLASと、コンパイラが作ったバッファは、すべてのセットが共用します。
- `record_sequence`は、ステップの間のバリアだけを入れます。フレームの前と後のバリアは、エンジンが入れます。
- Vulkanで、パートに分けたフレームのステップを自分で記録するなら、`Pipeline::record_from`に`Step::base_x`を渡します。`run_sequence`と`record_sequence`は、これを自分で行います。
- 受け取ったデバイスは破棄しません。破棄するのは、ランタイムが作ったものだけです。
- `ExternalDevice`の`buffer_device_address`、`buffer_marker`、`device_fault`、`storage_image_extended_formats`、`null_descriptor`には、エンジンがデバイスを作るときに実際に有効にしたかどうかを書きます。Vulkanには、これを調べる方法がありません。書いていないものは、無効とみなします。たとえば、`storage_image_extended_formats`を書かなければ、`r8_unorm`のようにその機能が必要なフォーマットのストレージテクスチャを使うカーネルを、`build`が拒否します。
- D3D12の`record_sequence`は、ステップごとに`SetDescriptorHeaps`で自分のヒープをバインドします。エンジンがフレーム全体で1つのヒープを使っているなら、終わった後にもう一度バインドする必要があります。
- D3D12の間接引数バッファは、`COMMON`で受け取り、`COMMON`で返します。
- D3D12ランタイムは、このリポジトリのプログラムでしか動かしていません。ほかのエンジンのフレームの中で動くかどうかは確認していません。

実行が止まったときや、デバイスを失ったときは、[GPUが止まるとき、デバイスを失うとき](gpu-tracking.md)を参照してください。

## スケジュールと結果

megakernelとwavefrontは、レイごとに同じ計算をします。しかし、ドライバーが乗算と加算をFMAにまとめる箇所はシェーダーごとに違うことがあり、最後の桁が変わる場合があります。パストレーシングでは、その1桁の違いで、レイが三角形にヒットするかどうかが変わることもあります。2つの結果を比較するには、両方とも`--fp-contract off`でコンパイルします。まとめない分、遅くなることがあります。こうすると、`yiri_bench`が測定するカーネルの結果は、AMD Radeon RX 9070 XTのVulkanでビット単位で一致しました。グローバルイルミネーションのトレーサーのような大きいカーネルでは、それでも最後の桁が違うことがあります。ほかの違いは、言語リファレンスの[2つのスケジュールの違い](language.md#2つのスケジュールの違い)にあります。

## Godot

Godotは、SPIR-Vのエントリポイントの名前を`main`に固定しているので、`--spirv-entry-main`でコンパイルします。Godot 4.8(開発版で確認しました)は、既定の設定ではSPIR-Vをもう一度最適化します。この処理がループのあるwavefrontステージを壊し、デバイスロストを引き起こします。引数`--generate-spirv-debug-info`を付けてGodotを起動すると、SPIR-Vを変更せずに使います。
