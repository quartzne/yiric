# XML 교환 형식

노드 그래프 편집기나 DCC 도구처럼 소스 텍스트를 직접 다루지 않는 프로그램이 커널을 만들고 고칠 때 쓰는 형식입니다. 커널의 구문 트리(AST)를 XML로
나타낸 것이라 식 하나, 문장 하나가 요소 하나입니다. `yiric`은 소스와 XML을 같은 입력으로 다룹니다. 이 문서는 형식의 버전 1.0을 설명합니다. 각 요소가
뜻하는 문법은 [언어 명세](language.md)에 있습니다.

## 쓰는 법

```bash
yiric kernel.yiri --emit-xml kernel.xml -o out/kernel
yiric kernel.xml --from-xml -o out/kernel
```

`--emit-xml`을 주면 컴파일하면서 XML도 씁니다. 문법이나 타입의 오류가 있는 소스에서는 XML이 나오지 않습니다. XML은 셰이더보다 먼저 나옵니다. 그래서
`@kernel`이 없는 라이브러리 파일도 XML로 바꿀 수 있지만, 컴파일할 커널이 없으므로 종료 코드는 1입니다. `--check`처럼 파일을 쓰지 않는 옵션과 함께
주거나 [호스트 프로파일](cli.md#호스트-프로파일) 파일에 주면 경고만 하고 XML을 쓰지 않습니다.

`--from-xml`은 입력이 XML이라는 뜻입니다. 다른 옵션은 소스를 줄 때와 똑같이 씁니다. 타입 검사와 스케줄 규칙의 검사도 똑같이 거칩니다.

## 왕복

`fill.yiri`를 XML로 내보내고 다시 읽어 봅니다.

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

`fill.xml`은 이렇습니다.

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

`cmp` 3개가 모두 아무것도 출력하지 않고 끝납니다. 다음 두 가지는 항상 성립합니다.

- `yiric`이 쓴 XML을 읽어 다시 쓰면 바이트까지 같습니다.
- 소스로 컴파일한 셰이더와 매니페스트는 그 소스의 XML로 컴파일한 것과 바이트까지 같습니다.

구문 트리에 없는 것은 XML에도 남지 않습니다.

- 주석, 빈 줄, 괄호와 소스의 위치. XML에서 읽은 커널의 진단은 XML 파일에서 그 요소가 있는 줄과 칸을 가리킵니다.
- 표기의 차이. `i++`는 `i += 1`로, `0xFFu`는 `255`로, `1.0f`는 `1.0`으로 나타납니다. `else if`는 `<else>` 안의 `<if>`가 됩니다.
- `import`. 가져온 파일의 항목은 주 파일의 항목 앞에 합쳐져 나옵니다.

XML을 `.yiri` 소스로 되돌리는 기능은 없습니다.

## 문서의 규칙

- 인코딩은 UTF-8입니다. 맨 앞의 `<?xml … ?>`는 있어도 되고 없어도 됩니다. `yiric`은 쓰지 않습니다.
- 루트는 `<yiri>`이고 `version`은 `1.0`입니다. 읽을 때는 `version`을 검사하지 않습니다.
- 속성값은 큰따옴표나 작은따옴표로 감쌉니다. `=` 양쪽에 공백이 있어도 됩니다.
- 속성값에서 `&amp;`, `&lt;`, `&gt;`, `&quot;`, `&apos;`와 `&#10;`, `&#x0A;` 같은 문자 참조를 풉니다. DOCTYPE에서 정의한 이름 같은 다른 참조는 글자
  그대로 남습니다.
- 주석(`<!-- -->`), CDATA, DOCTYPE, 요소 사이의 공백과 텍스트는 무시합니다. 줄바꿈과 들여쓰기는 마음대로 해도 됩니다.
- 아래 표에 없는 속성은 무시합니다. 그래서 도구가 노드의 위치 같은 것을 적어 둘 수 있지만, `yiric`이 다시 쓴 XML에는 주석과 마찬가지로 남지 않습니다.

Python의 `xml.etree.ElementTree`가 쓰는 문서는 이 규칙에 맞습니다.

## 최상위 요소

아래 표들에서 `?`는 없어도 되는 것, `*`는 여러 번 올 수 있는 것입니다. 자식은 적힌 순서로 씁니다.

| 요소 | 속성 | 자식 | 소스 |
|---|---|---|---|
| `<yiri>` | `version` | `<resource>`, `<const>`, `<struct>`, `<fn>` 여럿. 순서는 소스의 순서 | 파일 |
| `<resource>` | `name` | `<type>` | `resource dst: buffer<uint>;` |
| `<const>` | `name` | `<type>`?, 식 | `const SCALE: float = 2;` |
| `<struct>` | `name` | `<field>`* | `struct Tap { … }` |
| `<field>` | `name` | `<type>` | `pos: float2` |
| `<fn>` | `name` | `<annotation>`\*, `<param>`\*, `<returns>`?, `<body>` | `fn bump(inout x: float) -> float { … }` |
| `<param>` | `name`, `inout` | `<annotation>`?, `<type>` | `inout x: float`, `@dispatch_id d: uint3` |
| `<returns>` | | `<type>` | `-> float` |
| `<body>` | | 문장* | `{ … }` |

`inout`은 `true`나 `false`입니다. `<resource>`의 순서가 매니페스트의 슬롯 번호를 정하므로 순서를 바꾸면 바인딩도 바뀝니다.

## 타입

타입은 `<type name="…">`이고, 꺾쇠 안의 인자는 자식 `<type>`입니다. 텍스처의 저장 형식도 자식 하나로 씁니다. 배열은 소스에 쓰는 그대로 이름 하나로 나타냅니다. 길이는 소스와 같이 1 이상의 10진수입니다.

```xml
<type name="rwtexture2d">
  <type name="float" />
  <type name="r8_unorm" />
</type>
```

```xml
<type name="float[4]" />
```

앞의 것은 `rwtexture2d<float, r8_unorm>`이고 뒤의 것은 `float[4]`입니다.

## 어노테이션

어노테이션은 `<annotation name="…">`입니다. 이름 앞에 `@`를 붙이지 않습니다. 모르는 이름은 소스에서처럼 오류입니다. 인자는 `<arg>`이고 `kind`와
`value`에 리터럴을 씁니다. 이름 붙은 인자에는 `key`가 있습니다.

```xml
<annotation name="wavefront">
  <arg key="queue" kind="str" value="hits" />
  <arg key="sort" kind="str" value="material" />
</annotation>
```

| 붙는 위치 | 이름 | 인자 |
|---|---|---|
| `<fn>` | `kernel`, `numthreads`, `wavefront` | `numthreads`는 정수 3개, `wavefront`는 이름 붙은 인자 |
| `<param>` | `dispatch_id`, `group_id`, `group_thread_id`, `group_index` | 없음 |
| `<let>` | `sort_key`, `uniform` | 없음 |

## 문장

| 요소 | 속성 | 자식 | 소스 |
|---|---|---|---|
| `<let>` | `name` | `<annotation>`*, `<type>`?, 식? | `let x: float = e;` |
| `<const>` | `name` | `<type>`?, 식 | `const HALF = 0.5;` |
| `<assign>` | `op` | `<target>`, `<value>` | `x += e;` |
| `<if>` | | `<cond>`, `<then>`, `<else>`? | `if c { … } else { … }` |
| `<while>` | | `<cond>`, `<body>` | `while c { … }` |
| `<do>` | | `<body>`, `<cond>` | `do { … } while c;` |
| `<for>` | | `<init>`, `<cond>`, `<step>`, `<body>` | `for (let i = 0; i < n; i++) { … }` |
| `<switch>` | | `<selector>`, `<case>`* | `switch s { … }` |
| `<case>` | | `<label>`*, `<default />`?, `<body>` | `case 0u: case 1u: …` |
| `<return>` | | 식? | `return e;` |
| `<break />` | | | `break;` |
| `<continue />` | | | `continue;` |
| `<exprstmt>` | | 식 | `f(x);` |

- `<target>`, `<value>`, `<cond>`, `<selector>`, `<label>`은 식 하나를 담습니다.
- `<then>`, `<else>`, `<body>`는 문장을 담습니다. `<init>`과 `<step>`은 문장 하나를 담습니다. 둘째부터는 무시하고 경고합니다.
- 붙여 쓴 라벨은 한 `<case>` 안에 `<label>`을 여러 개 써서 나타냅니다. `default`가 붙어 있으면 `<default />`도 넣습니다.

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

## 식

| 요소 | 속성 | 자식 | 소스 |
|---|---|---|---|
| `<lit />` | `kind`, `value` | | `1`, `2u`, `0.5`, `true` |
| `<ident />` | `name` | | `x` |
| `<binary>` | `op` | 왼쪽 식, 오른쪽 식 | `a + b` |
| `<unary>` | `op` | 식 | `-a` |
| `<ternary>` | | 조건, 참일 때의 식, 거짓일 때의 식 | `c ? a : b` |
| `<call>` | `callee` | `<arg>`* | `bump(x)`, `float3(x, y, z)` |
| `<method>` | `name` | `<recv>`, `<arg>`* | `q.trace(scene, flags: 0u, mask: 0xFFu, r)` |
| `<member>` | `name` | 바탕이 되는 식 | `h.t`, `v.xyz` |
| `<index>` | | 바탕이 되는 식, 첨자 | `dst[i]` |
| `<array>` | `type` | 원소마다 식 하나 | `float[2](0.25, 0.75)` |

- 식 안의 `<arg>`는 어노테이션의 `<arg>`와 달리 식 하나를 자식으로 담습니다. `flags: 0u`처럼 이름 붙은 인자에는 `key`가 있습니다. 소스에서처럼 그
  위치의 이름이 아니면 오류입니다.
- `<recv>`는 메서드를 호출하는 대상이고 식 하나를 담습니다.
- 형 변환과 구조체의 생성도 `<call>`입니다. `callee`가 타입의 이름입니다.
- 우선순위는 트리의 모양이 정합니다. 괄호를 나타내는 요소는 없습니다.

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

## 속성값의 집합

| 속성 | 값 |
|---|---|
| `<binary op>` | `add` `sub` `mul` `div` `mod` `eq` `ne` `lt` `le` `gt` `ge` `and` `or` `bitand` `bitor` `bitxor` `shl` `shr` |
| `<unary op>` | `neg` `not` `bitnot` |
| `<assign op>` | `assign` `add` `sub` `mul` `div` `mod` `band` `bor` `bxor` `shl` `shr` |
| `<lit kind>`, 어노테이션 `<arg kind>` | `int` `uint` `float` `bool` `str` |

비트 연산의 이름은 `<binary>`에서 `bitand`, `<assign>`에서 `band`로 서로 다릅니다. `not`은 `!`, `bitnot`은 `~`입니다.

`value`는 `kind`에 맞춰 씁니다.

| `kind` | `value` |
|---|---|
| `int`, `uint` | 10진수나 `0x`로 시작하는 16진수. 앞의 `-`와 `+`, 뒤의 `u`는 있어도 되고 없어도 됩니다 |
| `float` | `0.5`, `5`, `1e-3` 같은 수와 `inf`, `nan`. 수 뒤의 `f`는 있어도 되고 없어도 됩니다. `inf`와 `nan`에는 경고가 나옵니다 |
| `bool` | `true`, `false` |
| `str` | 문자열. 어노테이션의 인자에만 씁니다 |

`yiric`은 정수를 10진수로 쓰고, 실수에는 항상 소수점이나 지수를 붙입니다. 접미사는 붙이지 않습니다.

## 읽을 때의 오류와 경고

읽는 쪽은 XML 검증기가 아닙니다. 읽으면서 찾은 문제는 소스의 문제와 같은 형식으로, XML 파일의 줄과 칸을 붙여 나옵니다. `--diag-json`을 주면 JSON으로도
나옵니다.

```text
fill.xml:47:23: warning: unknown <binary> op "pow"; read as "add"
```

다음은 오류이고 종료 코드가 1입니다. 표의 메시지에서는 앞의 위치를 뺐습니다.

| 입력 | 메시지 |
|---|---|
| `<yiri>` 루트가 없거나 닫히지 않았습니다. 안쪽의 닫는 태그 하나가 빠져도 마찬가지입니다 | `missing <yiri> root element: put the items between <yiri version="1.0"> and </yiri>` |
| 식의 자식이 모자랍니다 | `<binary> needs 2 operand(s), has 1: add the missing expression element(s)` |
| 문장이 올 곳에 모르는 요소가 있습니다 | `unknown statement element <leave>: write one of let, const, assign, …` |
| 문장이 올 곳에 식이 있습니다 | `<ident> is an expression, not a statement: put it inside <exprstmt>` |
| 문장에 있어야 하는 식이 없습니다 | `<if> has no <cond>: add one with an expression in it`, `<cond> holds no expression: put one expression element in it` |
| 수를 쓸 곳의 값이 수로 시작하지 않습니다 | `<lit> value "abc" is not an integer: write digits, as in 16 or 0x10` |
| 수가 64비트에 들어가지 않습니다 | `<lit> value "1e400" is out of range for a 64-bit float` |

자식은 `<binary>`와 `<index>`가 2개, `<ternary>`가 3개, `<unary>`와 `<member>`, `<method>`가 1개는 있어야 합니다.

다음은 경고 한 줄을 출력하고 계속 읽습니다. 종료 코드는 바뀌지 않습니다. 도구를 만드는 동안에는 `--deny-warnings`를 주어 경고가 있으면 1로 끝나게
하세요.

| 입력 | 읽는 방법 | 메시지 |
|---|---|---|
| 집합에 없는 `op` | `<binary>`는 `add`, `<unary>`는 `not`, `<assign>`은 `assign`으로 | `unknown <binary> op "pow"; read as "add"` |
| 집합에 없는 `kind` | `int`로 | `unknown literal kind "long"; read as "int"` |
| 수 뒤에 다른 글자가 있습니다 | 앞의 수로 | `<lit> value "1.5" is not an integer; read as 1` |
| `bool`의 값이나 `inout`이 `true`도 `false`도 아닙니다 | `false`로 | `<lit> value "1" is neither true nor false; read as false` |
| `<let>`, `<return>`, `<exprstmt>`에 식 대신 모르는 요소가 있습니다 | 식이 없는 것으로 | `<note> is not an expression; <return> is read without one` |
| 속성값에 따옴표가 없습니다 | 그다음 큰따옴표 안의 텍스트를 값으로 | ``the value of attribute `op` is not in quotes`` |
| 닫는 태그의 이름이 다릅니다 | 가장 안쪽의 열린 요소를 닫습니다 | `</else> closes <then>` |
| 열린 요소가 없는데 닫는 태그가 있습니다 | 버립니다 | `stray </x> ignored` |
| 끝날 때까지 닫히지 않은 요소가 있습니다 | 그 요소를 버립니다. 루트를 버리면 위의 오류가 이어집니다 | `not closed at the end of the input, dropped: <yiri>` |

최상위나 식의 자식 위치에 있는 모르는 요소는 메시지 없이 무시합니다.

이름이나 타입이 틀린 것은 그다음 단계에서 보통의 진단으로 나옵니다. 속성 이름을 잘못 쓰면 값이 빈 것으로 읽혀, `undefined name`처럼 원인과 동떨어진
메시지가 나올 수 있습니다. 위치는 그 요소를 가리킵니다.

## 도구에서 고치는 예

정렬 버킷 수만 바꾸는 스크립트 `edit.py`입니다. 소스를 다시 파싱하지 않고 어노테이션에 인자를 하나 더합니다.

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

`out/wf32.yiri.json`의 `sort_buckets`가 8에서 32로, 정렬 버킷을 담는 버퍼의 `stride`가 72에서 264로 바뀝니다.

## 버전

형식의 버전은 언어나 패키지의 버전과 따로 오릅니다. 패키지 1.x에서는 읽을 수 있던 문서를 계속 읽고, 요소와 속성의 뜻을 바꾸지 않습니다. 약속의 범위는
[버전과 호환](compatibility.md)에 있습니다.
