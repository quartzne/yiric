[English](README.md) | [한국어](README.ko.md) | 日本語

# yiri-Denoiser

1ピクセルにつき1サンプルでパストレースした粗い画像を、カメラが動いている間も見られる画像に変えるカーネル群です。フレームごとに9つのパスを実行します。VulkanとD3D12の両方で使え、すべてyiriのカーネルプロファイルで書かれています。

`lib/`はインストールされず、その中身は[互換性の約束](../../docs/ja/compatibility.md)の対象ではありません。ライブラリパッケージに入っているのはこのガイドだけで、カーネルは入っていません。デノイザーを使うときは、[リポジトリ](https://github.com/quartzne/yiric)の`lib/yiri-Denoiser`フォルダーを自分のプロジェクトにコピーしてください。

## 必要なもの

- **動かないシーン。** モーションベクトルは使わず、ピクセルのワールド座標を前のフレームのカメラで投影します。カメラは自由に動かせますが、物体は動かせません。
- **1ピクセルにつき1サンプル。** アルベドを掛けた値が必要です。隣のピクセルや前のフレームのサンプルをあらかじめ混ぜた推定値でもかまいません。
- **ピクセルごとの最初のヒットの情報。** 位置、法線、粗さ、金属度、アルベドです。

値は、AMD Radeon RX 9070 XTで、640×400のコーネルボックスのシーン1つを使って調整しました。この条件では、9つのパスに1フレームあたり約0.7 msかかります。時間はピクセル数に応じて増え、フィルターの間隔は画像の高さに比例して広がります。

## 実行する

カーネルは、それぞれ1回だけコンパイルします。フレームごとに次の順序で実行し、パスが終わるたびにバリアを入れます。

| # | カーネル | `tuning2` | 処理 |
|---|---|---|---|
| 1 | `dn_temporal` | | アルベドを割り戻し、明るすぎるサンプルを制限してから、前のフレームで同じ点を探して蓄積します |
| 2 | `dn_variance` | | ピクセルごとにノイズの大きさを推定し、履歴の短いピクセルを補います |
| 3 | `dn_atrous_b` | 1, 1 | エッジを越えずに、面に沿ってぼかします。出力は次のフレームの色の履歴になります |
| 4 | `dn_atrous_a` | 2 | 同じフィルターを、より広い間隔で適用します |
| 5 | `dn_atrous_b` | 4 | |
| 6 | `dn_atrous_a` | 8 | |
| 7 | `dn_atrous_b` | 16 | |
| 8 | `dn_resolve` | | アルベドを掛け直し、有限でない値を置き換えます |
| 9 | `dn_stabilize` | | 完成した画像をもう一度蓄積し、物体のエッジのちらつきを抑えます |

[`chain.txt`](chain.txt)には、ホストが読み込めるように、同じ一覧が1行に1パスずつ書かれています。1行は、カーネルの名前と最大4つの数値です。ホストは、その数値をそのパスの`camera.tuning2`に入れ、足りない数値は0にします。フィルターでは、1つ目の数値が高さ400のときのピクセル間隔で、2つ目の数値が1なら、その出力が色の履歴になります。

`dn_atrous_a`と`dn_atrous_b`は、読み書きするバッファを入れ替えただけの同じフィルターです。変更するときは、両方のファイルを一緒に変更してください。`dn_resolve`は`dn_atrous_b`が書き込むバッファを読み取るため、フィルターのパスの数は奇数でなければなりません。

## ホストがバインドするもの

どのバッファにも、1ピクセルにつき1つの`float4`が入ります。添字は`y * width + x`です。

| 名前 | 内容 |
|---|---|
| `camera` | 現在のフレームと前のフレームのカメラが入った定数バッファ。構造体は[`dnlib.yiri`](dnlib.yiri)の`CameraParams`です |
| `in_radiance`、`in_position`、`in_normal`、`in_surface`、`in_albedo` | サンプルと、最初のヒットの情報 |
| `hist_<name>_read`、`hist_<name>_write` | フレームをまたいで保持するデータ。フレームが終わるたびに、2つのバッファを入れ替えます。最初のフレームの前と、カメラが別の場所へ飛んだときは、0で埋めます |
| `tmp_<name>` | 1フレームの中だけで使うバッファ |
| `out_radiance` | 完成した画像。トーンマッピング前のリニアな値です |

入力の各成分と、ジッターのあるレイの規則は、[denoiser-contract.md](../../docs/agents/denoiser-contract.md)(英語)にあります。カーネルを変更するエージェントのための文書ですが、2節から4節は、ホストを作るときにも必要です。[`tests/denoiser-plumbing`](../../tests/denoiser-plumbing)の小さな2つのカーネルを実行すると、ホストがすべてを正しくバインドしているかを色で確認できます。

## 中をのぞく

`chain.txt`で、`dn_resolve`と`dn_stabilize`の後ろの両方に1を書くと、画面が4つに分かれます。それぞれ、結果、フィルターをかける前の蓄積、標準偏差 × 8、履歴の長さ ÷ 64です。

定数は、各カーネルのファイルの先頭にあります。定数以外を変更する場合は、先に[denoiser-brief.md](../../docs/agents/denoiser-brief.md)(英語)を読んでください。どのソースを読んでよいかが書かれています。

## 既知の制限

- 画面に初めて現れる部分にはサンプルが1つか2つしかないため、数フレームの間、むらが見えます。
- 履歴には照明の変化が分からないため、変化した照明にはゆっくり追従します。
- 曲面の鏡に映るものは、すべて遠くにあるとみなして近似的に追従します。平面の鏡では試していません。
- 物体の輪郭のピクセルでは、2つの面が1つの履歴を共有します。そのため、カメラが止まるまで安定しません。

## ライセンス

デノイザーのライセンスは[BSD 3-Clause](../../LICENSE)で、デノイザーをコンパイルしたシェーダーも同じです。配布するときは、`LICENSE`の内容も一緒に含めてください。自分で書いたカーネルをコンパイルしたシェーダーに、表記は必要ありません。

## 参考にした論文

- Schiedら 2017、*Spatiotemporal Variance-Guided Filtering*: 全体の構造
- Dammertzら 2010、*Edge-Avoiding À-Trous Wavelet Transform for Fast Global Illumination Filtering*: フィルター
- Karis 2014、*High Quality Temporal Supersampling*: `dn_stabilize`のクランプ
- Cigolleら 2014、*A Survey of Efficient Representations for Independent Unit Vectors*: 法線の符号化
- Buades、Coll、Morel 2005、*A Non-Local Algorithm for Image Denoising*と、Rousselle、Knaus、Zwicker 2012、*Adaptive Rendering with Non-Local Means Filtering*: 鏡に使うフィルター
- Catmull、Rom 1974、*A Class of Local Interpolating Splines*と、Jimenezら 2016、*Filmic SMAA*: 鏡の履歴を読み取る方法
