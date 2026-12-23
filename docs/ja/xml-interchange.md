# XML交換フォーマット

ノードグラフエディターやDCCツールのように、ソーステキストを直接扱わないプログラムが、カーネルを作成したり変更したりするときに使うフォーマットです。カーネルの構文木(AST)をXMLで書いたもので、1つの式、1つの文が1つの要素になります。`yiric`は、ソースとXMLを同じ入力として扱います。このドキュメントでは、フォーマットのバージョン1.0を説明します。各要素が表す構文は、[言語リファレンス](language.md)で説明しています。

## 使い方

```bash
yiric kernel.yiri --emit-xml kernel.xml -o out/kernel
yiric kernel.xml --from-xml -o out/kernel
```

`--emit-xml`は、コンパイルしながらXMLも書き出します。XMLは、コンパイルが最後まで成功したときにシェーダーと一緒に出力されるので、エラーがあれば出力されません。`@kernel`のないライブラリファイルでは、XMLだけを書き出し、終了コード0で終了します。`--check`のようにファイルを書き出さないオプションと一緒に指定するか、[ホストプロファイル](cli.md#ホストプロファイル)のファイルに指定すると、警告だけを出し、XMLは書き出しません。

`--from-xml`は、入力がXMLであることを表します。ほかのオプションは、ソースを渡すときと同じように使えます。型の検査とスケジュールの規則の検査も、同じように行います。

## ラウンドトリップ

`fill.yiri`をXMLに書き出し、もう一度読み込んでみます。

```yiri
resource dst: buffer<uint>;

@kernel
@numthreads(64, 1, 1)
fn fill(@dispatch_id d: uint3) {
    let i = d.x;
    if i >= dst.len() { return; }
    dst[i] = i * 2u;
}
```

```bash
yiric fill.yiri --emit-xml fill.xml -o out/a
yiric fill.xml --from-xml --emit-xml again.xml -o out/b
cmp fill.xml again.xml
cmp out/a.fill.spv out/b.fill.spv
cmp out/a.yiri.json out/b.yiri.json
```

`fill.xml`は次のとおりです。

```xml
<yiri version="1.0">
  <resource name="dst">
    <type name="buffer">
      <type name="uint" />
    </type>
  </resource>
  <fn name="fill">
    <annotation name="kernel" />
    <annotation name="numthreads">
      <arg kind="int" value="64" />
      <arg kind="int" value="1" />
      <arg kind="int" value="1" />
    </annotation>
    <param name="d" inout="false">
      <annotation name="dispatch_id" />
      <type name="uint3" />
    </param>
    <body>
      <let name="i">
        <member name="x">
          <ident name="d" />
        </member>
      </let>
      <if>
        <cond>
          <binary op="ge">
            <ident name="i" />
            <method name="len">
              <recv>
                <ident name="dst" />
              </recv>
            </method>
          </binary>
        </cond>
        <then>
          <return />
        </then>
      </if>
      <assign op="assign">
        <target>
          <index>
            <ident name="dst" />
            <ident name="i" />
          </index>
        </target>
        <value>
          <binary op="mul">
            <ident name="i" />
            <lit kind="uint" value="2" />
          </binary>
        </value>
      </assign>
    </body>
  </fn>
</yiri>
```

3つの`cmp`は、どれも何も表示せずに終わります。次の2つは、常に成り立ちます。

- `yiric`が書き出したXMLを読み込み、もう一度書き出すと、バイト単位で同じになります。
- ソースからコンパイルしたシェーダーとマニフェストは、そのソースのXMLからコンパイルしたものと、バイト単位で同じです。

構文木にないものは、XMLにも残りません。

- コメント、空行、括弧と、ソースの位置。XMLから読み込んだカーネルの診断メッセージは、XMLファイルの中で、その要素がある行と列を指します。
- 表記の違い。`i++`は`i += 1`、`0xFFu`は`255`、`1.0f`は`1.0`と書かれます。`else if`は、`<else>`の中の`<if>`になります。
- `import`。取り込んだファイルの項目は、メインファイルの項目の前に統合されて出力されます。

XMLを`.yiri`のソースに戻す機能はありません。

## 文書の規則

- エンコーディングはUTF-8です。先頭の`<?xml … ?>`は、あってもなくてもかまいません。`yiric`は書き出しません。
- ルートは`<yiri>`で、`version`は`1.0`です。読み込むときは、`version`を検査しません。
- 属性値は、二重引用符または一重引用符で囲みます。`=`の前後に空白があってもかまいません。
- 属性値の中では、`&amp;`、`&lt;`、`&gt;`、`&quot;`、`&apos;`と、`&#10;`、`&#x0A;`のような文字参照を展開します。DOCTYPEで定義した名前など、ほかの参照は、そのままの文字列として残ります。
- コメント(`<!-- -->`)、CDATA、DOCTYPE、要素の間の空白は無視します。改行とインデントは自由です。要素の間に空白以外のテキストがあると、エラーです。
- 下の表にない属性は無視します。名前に`:`を含む要素(`<ed:pos x="3" />`)も、その中の要素も含めて無視します。表にないほかの要素はエラーです。そのため、ツールはノードの位置などを書いておけます。`yiric`が改めて書き出したXMLには、このような属性と要素は、コメントと同じく残りません。

Pythonの`xml.etree.ElementTree`が書き出す文書は、この規則に合っています。

## トップレベル要素

以下の表では、`?`は省略できるもの、`*`は複数回書けるものを表します。子要素は、書かれている順に並べます。

| 要素 | 属性 | 子要素 | ソース |
|---|---|---|---|
| `<yiri>` | `version` | 複数の`<resource>`、`<const>`、`<struct>`、`<fn>`。順序はソースと同じです | ファイル |
| `<resource>` | `name` | `<type>` | `resource dst: buffer<uint>;` |
| `<const>` | `name` | `<type>`?、式 | `const SCALE: float = 2;` |
| `<struct>` | `name` | `<field>`\* | `struct Tap { … }` |
| `<field>` | `name` | `<type>` | `pos: float2` |
| `<fn>` | `name` | `<annotation>`\*、`<param>`\*、`<returns>`?、`<body>` | `fn bump(inout x: float) -> float { … }` |
| `<param>` | `name`、`inout`? | `<annotation>`?、`<type>` | `inout x: float`、`@dispatch_id d: uint3` |
| `<returns>` | | `<type>` | `-> float` |
| `<body>` | | 文\* | `{ … }` |

`inout`は`true`または`false`で、なければ`false`です。`name`、`callee`、`key`は、ソースにも書ける名前でなければなりません。`<resource>`の順序がマニフェストのスロット番号を決めるので、順序を変えるとバインディングも変わります。

## 型

型は`<type name="…">`で、山括弧の中の引数は子の`<type>`です。テクスチャの格納フォーマットも、子の1つとして書きます。配列は、ソースに書くテキストのまま、1つの名前にします。長さは1以上2147483647以下の10進数です。それ以外はエラーです。

```xml
<type name="rwtexture2d">
  <type name="float" />
  <type name="r8_unorm" />
</type>
```

```xml
<type name="float[4]" />
```

前者は`rwtexture2d<float, r8_unorm>`、後者は`float[4]`です。

## アノテーション

アノテーションは`<annotation name="…">`です。名前の前に`@`は付けません。未知の名前は、ソースと同じくエラーです。引数は`<arg>`で、`kind`と`value`にリテラルを書きます。名前付きの引数には`key`があります。

```xml
<annotation name="wavefront">
  <arg key="queue" kind="str" value="hits" />
  <arg key="sort" kind="str" value="material" />
</annotation>
```

| 付ける場所 | 名前 | 引数 |
|---|---|---|
| `<fn>` | `kernel`、`numthreads`、`wavefront` | `numthreads`は3つの整数、`wavefront`は名前付きの引数 |
| `<param>` | `dispatch_id`、`group_id`、`group_thread_id`、`group_index` | なし |
| `<let>` | `sort_key`、`uniform` | なし |

## 文

| 要素 | 属性 | 子要素 | ソース |
|---|---|---|---|
| `<let>` | `name` | `<annotation>`\*、`<type>`?、式? | `let x: float = e;` |
| `<const>` | `name` | `<type>`?、式 | `const HALF = 0.5;` |
| `<assign>` | `op` | `<target>`、`<value>` | `x += e;` |
| `<if>` | | `<cond>`、`<then>`、`<else>`? | `if c { … } else { … }` |
| `<while>` | | `<cond>`、`<body>` | `while c { … }` |
| `<do>` | | `<body>`、`<cond>` | `do { … } while c;` |
| `<for>` | | `<init>`、`<cond>`、`<step>`、`<body>` | `for (let i = 0; i < n; i++) { … }` |
| `<switch>` | | `<selector>`、`<case>`\* | `switch s { … }` |
| `<case>` | | `<label>`\*、`<default />`?、`<body>` | `case 0u: case 1u: …` |
| `<return>` | | 式? | `return e;` |
| `<break />` | | | `break;` |
| `<continue />` | | | `continue;` |
| `<exprstmt>` | | 式 | `f(x);` |

- `<target>`、`<value>`、`<cond>`、`<selector>`、`<label>`には、式を1つ入れます。
- `<then>`、`<else>`、`<body>`には、文を入れます。`<init>`と`<step>`には、文を1つ入れるか、何も入れません。これらの要素はどれも空にできますが、省略できるのは`<else>`だけです。
- `<step>`は、常に`<cond>`に戻る必要があります。その中に`<return>`や、その`<for>`の`<break>`、`<continue>`があると、エラーです。この3つは、`<init>`の文にもできません。
- `<let>`には、`<type>`か式が必要です。`<case>`には、`<label>`か`<default />`が必要です。
- 続けて書いたラベルは、1つの`<case>`の中の複数の`<label>`です。`default`も続いていれば、`<default />`も入れます。

```xml
<switch>
  <selector>
    <ident name="kind" />
  </selector>
  <case>
    <label>
      <lit kind="uint" value="0" />
    </label>
    <label>
      <lit kind="uint" value="1" />
    </label>
    <body>
      <break />
    </body>
  </case>
  <case>
    <default />
    <body>
      <return />
    </body>
  </case>
</switch>
```

## 式

| 要素 | 属性 | 子要素 | ソース |
|---|---|---|---|
| `<lit />` | `kind`、`value` | | `1`、`2u`、`0.5`、`true` |
| `<ident />` | `name` | | `x` |
| `<binary>` | `op` | 左側の式、右側の式 | `a + b` |
| `<unary>` | `op` | 式 | `-a` |
| `<ternary>` | | 条件、真のときの式、偽のときの式 | `c ? a : b` |
| `<call>` | `callee` | `<arg>`\* | `bump(x)`、`float3(x, y, z)` |
| `<method>` | `name` | `<recv>`、`<arg>`\* | `q.trace(scene, flags: 0u, mask: 0xFFu, r)` |
| `<member>` | `name` | 元になる式 | `h.t`、`v.xyz` |
| `<index>` | | 元になる式、添字 | `dst[i]` |
| `<array>` | `type` | 要素ごとに1つの式 | `float[2](0.25, 0.75)` |

- 式の中の`<arg>`は、アノテーションの`<arg>`と違い、子要素として式を1つ入れます。`flags: 0u`のように名前を付けた実引数には`key`があります。ソースと同じく、その位置の名前でなければエラーです。
- `<recv>`は、メソッドを呼び出す対象で、式を1つ入れます。
- 型変換と構造体の作成も`<call>`です。`callee`が型の名前になります。
- 優先順位は、構文木の形で決まります。括弧を表す要素はありません。

```xml
<method name="trace">
  <recv>
    <ident name="q" />
  </recv>
  <arg>
    <ident name="scene" />
  </arg>
  <arg key="flags">
    <lit kind="uint" value="0" />
  </arg>
  <arg key="mask">
    <lit kind="uint" value="255" />
  </arg>
  <arg>
    <ident name="r" />
  </arg>
</method>
```

## 属性値の一覧

| 場所 | 値 |
|---|---|
| `<binary op>` | `add` `sub` `mul` `div` `mod` `eq` `ne` `lt` `le` `gt` `ge` `and` `or` `bitand` `bitor` `bitxor` `shl` `shr` |
| `<unary op>` | `neg` `not` `bitnot` |
| `<assign op>` | `assign` `add` `sub` `mul` `div` `mod` `band` `bor` `bxor` `shl` `shr` |
| `<lit kind>`、アノテーションの`<arg kind>` | `int` `uint` `float` `bool` `str` |

ビット演算の名前は、`<binary>`では`bitand`、`<assign>`では`band`のように違います。`not`は`!`、`bitnot`は`~`です。

`value`は、`kind`に合わせて書きます。

| `kind` | `value` |
|---|---|
| `int`、`uint` | 10進数、または`0x`で始まる16進数。先頭の`-`と`+`、末尾の`u`は、あってもなくてもかまいません |
| `float` | `0.5`、`5`、`1e-3`のような数と、`inf`、`nan`。数の末尾の`f`は、あってもなくてもかまいません。`inf`と`nan`には警告が出ます |
| `bool` | `true`、`false` |
| `str` | 文字列。アノテーションの引数にのみ使います |

`yiric`は、整数を10進数で書き出し、浮動小数点数には常に小数点か指数を付けます。サフィックスは付けません。

## 読み込むときのエラーと警告

XMLで書けるのはソースで書けることだけで、それ以外はエラーです。正しいXMLであること、要素ごとに表の属性と子要素があること、表にない要素がないことが必要です。エラーは、ソースのエラーと同じ形で、XMLファイルの行と列を付けて一度にすべて表示し、終了コードは1です。タグが対応していないときだけ、その位置で読み込みをやめます。`--diag-json`を指定すると、JSONでも出力します。

```text
fill.xml:47:23: error: unknown <binary> op "pow": write one of add, sub, mul, div, mod, eq, ne, lt, le, gt, ge, and, or, bitand, bitor, bitxor, shl, shr
```

表のメッセージでは、先頭の位置を省きました。

| 入力 | メッセージ |
|---|---|
| 子要素が足りません | `<for> has no <step>: add one, empty if nothing stands there`、`<cond> holds no expression: put one expression element in it`、`<binary> needs 2 operand(s), has 1: add the missing expression element(s)` |
| 子要素が1つ多くあります | `<step> holds one statement; this one is too many` |
| 表にない要素があります | `<note> has no place in <fn>, which holds <annotation>, <param>, <returns>, <body>`、`unknown statement element <leave>: write one of let, const, assign, …` |
| 文の場所に式があります | `<ident> is an expression, not a statement: put it inside <exprstmt>` |
| 要素の間にテキストがあります | `text between the elements means nothing here: write a value as an element, as in <lit kind="int" value="1" />` |
| 属性が足りません | `<resource> has no name: write name="..."` |
| ソースに書けない名前です | ``"a b" is not a name: write letters, digits and `_`, …`` |
| `op`または`kind`が一覧にありません | `unknown <binary> op "pow": write one of add, sub, …` |
| 値が、`kind`に合った書き方になっていません | `<lit> value "1.5" is not an integer: write digits, as in 16 or 0x10`、`<lit> value "1" is neither true nor false: write one of the two` |
| 数が64ビットに収まりません | `<lit> value "1e400" is out of range for a 64-bit float` |
| 配列の長さが、1以上2147483647以下の10進数ではありません | ``array length must be a positive integer literal: write `T[N]` with N >= 1, not `float[0]` ``、`array length 2147483648 is too large: …` |
| `<step>`の中の文がループを抜けます | `<return> cannot stand in the <step> of a <for>, which always goes on to the <cond>; leave the loop in the <body> or with the <cond>` |
| 入れ子が500段より深くなっています。最初のオペランドがまた`<binary>`であるものは、段に数えません | `this expression nests more than 500 levels deep, …`、`this statement stands more than 500 levels deep, …` |
| 閉じタグの名前が違うか、閉じタグがありません | `</else> closes <then>: write </then>, …`、`not closed at the end of the input: <yiri>` |
| ルートの`<yiri>`がありません | `missing <yiri> root element: put the items between <yiri version="1.0"> and </yiri>` |

読み込むときに、エラーではなく警告になるものは3つあります。64ビットを超える16進数、`inf`と`nan`、何の働きもしないアノテーションです。

文書にエラーがなければ、次の段階で、ソースと同じように名前と型を検査し、問題を通常の診断メッセージとして報告します。位置はその要素を指します。

## ツールで変更する例

ソートバケットの数だけを変えるスクリプト`edit.py`です。ソースを構文解析し直さずに、アノテーションに引数を1つ追加します。

```python
import xml.etree.ElementTree as ET

tree = ET.parse("wf.xml")
for fn in tree.getroot().findall("fn"):
    for annotation in fn.findall("annotation"):
        if annotation.get("name") == "wavefront":
            ET.SubElement(annotation, "arg", key="sort_buckets", kind="int", value="32")
tree.write("wf32.xml", encoding="unicode")
```

```bash
yiric examples/wavefront-sort.yiri --emit-xml wf.xml -o out/wf
python edit.py
yiric wf32.xml --from-xml -o out/wf32
```

`out/wf32.yiri.json`の`sort_buckets`が8から32に、ソートバケットを入れるバッファの`stride`が72から264に変わります。

## バージョン

フォーマットのバージョンは、言語やパッケージのバージョンとは別に上がります。パッケージ1.xでは、読み込めていた文書を引き続き読み込み、要素と属性の意味を変えません。約束の範囲は、[バージョンと互換性](compatibility.md)にあります。
