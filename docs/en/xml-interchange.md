# XML interchange format

This format is for programs that create and change kernels without working on the source text, such as node graph editors and DCC tools. It is the
syntax tree (AST) of a kernel written as XML, so each expression and each statement is one element. `yiric` treats source code and XML as equivalent
input. This document describes version 1.0 of the format. The parts of the language that the elements stand for are described in
[Language reference](language.md).

## Usage

```bash
yiric kernel.yiri --emit-xml kernel.xml -o out/kernel
yiric kernel.xml --from-xml -o out/kernel
```

`--emit-xml` compiles the kernel and also writes the XML. If the source has syntax errors or type errors, no XML is written. The XML is written before
the shaders. You can therefore also turn a library file without a `@kernel` into XML, but there is no kernel to compile, so the exit code is 1. If you
combine the option with one that writes no files, such as `--check`, or use it for a [host file](cli.md#host-profile), `yiric` warns and does not
write the XML.

`--from-xml` means that the input is XML. You use the other options exactly as you do with a source file. The types and the schedule rules are checked
in the same way too.

## Round trip

Export `fill.yiri` as XML and read it back.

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

This is `fill.xml`:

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

All three `cmp` commands finish without output. The following two statements are always true:

- When `yiric` reads XML that it has written, and writes it again, the result is the same byte for byte.
- The shaders and the manifest that are compiled from a source file are the same, byte for byte, as those compiled from the XML of that source.

What is not in the syntax tree is not in the XML either:

- Comments, blank lines, parentheses and positions in the source. Diagnostics for a kernel that is read from XML point to the line and column of the
  element in the XML file.
- Differences in notation. `i++` is written as `i += 1`, `0xFFu` as `255`, and `1.0f` as `1.0`. `else if` becomes an `<if>` inside the `<else>`.
- `import`. The items of the imported files are merged in and come before the items of the main file.

There is no way to turn XML back into `.yiri` source.

## Rules for the document

- The encoding is UTF-8. `<?xml … ?>` at the start is optional. `yiric` does not write it.
- The root is `<yiri>`, and its `version` is `1.0`. The `version` is not checked when the document is read.
- Attribute values are enclosed in double or single quotes. There can be spaces on both sides of the `=`.
- In attribute values, `&amp;`, `&lt;`, `&gt;`, `&quot;`, `&apos;` and character references such as `&#10;` and `&#x0A;` are decoded. Other
  references, such as names defined in a DOCTYPE, are kept as they are written.
- Comments (`<!-- -->`), CDATA, DOCTYPE, and spaces and text between elements are ignored. You can break and indent lines as you like.
- Attributes that are not in the tables below are ignored. A tool can use this to store things such as the position of a node. When `yiric` writes the
  XML again, these attributes are gone, and so are the comments.

Documents that `xml.etree.ElementTree` in Python writes follow these rules.

## Top-level elements

In the tables below, `?` marks what is optional, and `*` marks what can occur any number of times. Write the children in the order given.

| Element | Attributes | Children | Source |
|---|---|---|---|
| `<yiri>` | `version` | Any number of `<resource>`, `<const>`, `<struct>`, `<fn>`, in the order of the source | The file |
| `<resource>` | `name` | `<type>` | `resource dst: buffer<uint>;` |
| `<const>` | `name` | `<type>`?, expression | `const SCALE: float = 2;` |
| `<struct>` | `name` | `<field>`\* | `struct Tap { … }` |
| `<field>` | `name` | `<type>` | `pos: float2` |
| `<fn>` | `name` | `<annotation>`\*, `<param>`\*, `<returns>`?, `<body>` | `fn bump(inout x: float) -> float { … }` |
| `<param>` | `name`, `inout` | `<annotation>`?, `<type>` | `inout x: float`, `@dispatch_id d: uint3` |
| `<returns>` | | `<type>` | `-> float` |
| `<body>` | | Statement\* | `{ … }` |

`inout` is `true` or `false`. The order of the `<resource>` elements determines the slot numbers in the manifest, so if you change the order, the
bindings change too.

## Types

A type is `<type name="…">`, and its arguments in angle brackets are child `<type>` elements. The storage format of a texture is also written as a
child. An array is a single name, written exactly as in the source. As in the source, the length is a decimal number of 1 or more.

```xml
<type name="rwtexture2d">
  <type name="float" />
  <type name="r8_unorm" />
</type>
```

```xml
<type name="float[4]" />
```

The first is `rwtexture2d<float, r8_unorm>`, the second is `float[4]`.

## Annotations

An annotation is `<annotation name="…">`. There is no `@` in front of the name. As in the source, an unknown name is an error. The arguments are
`<arg>` elements, with a literal in `kind` and `value`. A named argument has a `key`.

```xml
<annotation name="wavefront">
  <arg key="queue" kind="str" value="hits" />
  <arg key="sort" kind="str" value="material" />
</annotation>
```

| Place | Names | Arguments |
|---|---|---|
| `<fn>` | `kernel`, `numthreads`, `wavefront` | `numthreads` has three integers, `wavefront` has named arguments |
| `<param>` | `dispatch_id`, `group_id`, `group_thread_id`, `group_index` | None |
| `<let>` | `sort_key`, `uniform` | None |

## Statements

| Element | Attributes | Children | Source |
|---|---|---|---|
| `<let>` | `name` | `<annotation>`\*, `<type>`?, expression? | `let x: float = e;` |
| `<const>` | `name` | `<type>`?, expression | `const HALF = 0.5;` |
| `<assign>` | `op` | `<target>`, `<value>` | `x += e;` |
| `<if>` | | `<cond>`, `<then>`, `<else>`? | `if c { … } else { … }` |
| `<while>` | | `<cond>`, `<body>` | `while c { … }` |
| `<do>` | | `<body>`, `<cond>` | `do { … } while c;` |
| `<for>` | | `<init>`, `<cond>`, `<step>`, `<body>` | `for (let i = 0; i < n; i++) { … }` |
| `<switch>` | | `<selector>`, `<case>`\* | `switch s { … }` |
| `<case>` | | `<label>`\*, `<default />`?, `<body>` | `case 0u: case 1u: …` |
| `<return>` | | Expression? | `return e;` |
| `<break />` | | | `break;` |
| `<continue />` | | | `continue;` |
| `<exprstmt>` | | Expression | `f(x);` |

- `<target>`, `<value>`, `<cond>`, `<selector>` and `<label>` each contain one expression.
- `<then>`, `<else>` and `<body>` contain statements. `<init>` and `<step>` contain one statement. Any further statement in them is ignored, with a
  warning.
- Stacked labels are several `<label>` elements in one `<case>`. If `default` is among them, add `<default />` too.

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

## Expressions

| Element | Attributes | Children | Source |
|---|---|---|---|
| `<lit />` | `kind`, `value` | | `1`, `2u`, `0.5`, `true` |
| `<ident />` | `name` | | `x` |
| `<binary>` | `op` | Left expression, right expression | `a + b` |
| `<unary>` | `op` | Expression | `-a` |
| `<ternary>` | | Condition, expression if true, expression if false | `c ? a : b` |
| `<call>` | `callee` | `<arg>`\* | `bump(x)`, `float3(x, y, z)` |
| `<method>` | `name` | `<recv>`, `<arg>`\* | `q.trace(scene, flags: 0u, mask: 0xFFu, r)` |
| `<member>` | `name` | Base expression | `h.t`, `v.xyz` |
| `<index>` | | Base expression, index | `dst[i]` |
| `<array>` | `type` | One expression for each element | `float[2](0.25, 0.75)` |

- Unlike the `<arg>` of an annotation, an `<arg>` in an expression contains one expression as a child. A named argument, such as `flags: 0u`, has a
  `key`. As in the source, it is an error if this is not the name that belongs to that position.
- `<recv>` is what the method is called on. It contains one expression.
- Type conversions and struct constructors are `<call>` elements too. The `callee` is the name of the type.
- The shape of the tree determines the precedence. There is no element for parentheses.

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

## Sets of attribute values

| Place | Values |
|---|---|
| `<binary op>` | `add` `sub` `mul` `div` `mod` `eq` `ne` `lt` `le` `gt` `ge` `and` `or` `bitand` `bitor` `bitxor` `shl` `shr` |
| `<unary op>` | `neg` `not` `bitnot` |
| `<assign op>` | `assign` `add` `sub` `mul` `div` `mod` `band` `bor` `bxor` `shl` `shr` |
| `<lit kind>`, `<arg kind>` of an annotation | `int` `uint` `float` `bool` `str` |

The names of the bitwise operations differ: it is `bitand` in `<binary>`, but `band` in `<assign>`. `not` is `!`, and `bitnot` is `~`.

What you write in `value` depends on `kind`.

| `kind` | `value` |
|---|---|
| `int`, `uint` | A decimal number, or a hexadecimal number that starts with `0x`. A `-` or `+` in front and a `u` at the end are optional |
| `float` | A number such as `0.5`, `5` or `1e-3`, and also `inf` and `nan`. An `f` after the number is optional. `inf` and `nan` cause a warning |
| `bool` | `true`, `false` |
| `str` | A string. Only for the arguments of annotations |

`yiric` writes integers as decimal numbers, and it always writes floating-point numbers with a decimal point or an exponent. It does not write
suffixes.

## Errors and warnings when reading

The reader is not an XML validator. Problems that it finds while reading are reported in the same form as problems in a source file, with the line and
column in the XML file. With `--diag-json`, they also come as JSON.

```text
fill.xml:47:23: warning: unknown <binary> op "pow"; read as "add"
```

The following are errors, and the exit code is 1. The messages in the table are given without the position in front.

| Input | Message |
|---|---|
| The `<yiri>` root is missing or not closed. This also happens if a single closing tag inside it is missing | `missing <yiri> root element: put the items between <yiri version="1.0"> and </yiri>` |
| An expression has too few children | `<binary> needs 2 operand(s), has 1: add the missing expression element(s)` |
| There is an unknown element where a statement is expected | `unknown statement element <leave>: write one of let, const, assign, …` |
| There is an expression where a statement is expected | `<ident> is an expression, not a statement: put it inside <exprstmt>` |
| A statement lacks an expression that it must have | `<if> has no <cond>: add one with an expression in it`, `<cond> holds no expression: put one expression element in it` |
| A number is expected, but the value does not start with one | `<lit> value "abc" is not an integer: write digits, as in 16 or 0x10` |
| A number does not fit in 64 bits | `<lit> value "1e400" is out of range for a 64-bit float` |

`<binary>` and `<index>` need at least two children, `<ternary>` at least three, and `<unary>`, `<member>` and `<method>` at least one.

In the following cases, the reader prints one line with a warning and continues. The exit code does not change. While you develop a tool, use
`--deny-warnings`, so that a run with a warning exits with 1.

| Input | How it is read | Message |
|---|---|---|
| An `op` that is not in the set | As `add` in `<binary>`, `not` in `<unary>`, `assign` in `<assign>` | `unknown <binary> op "pow"; read as "add"` |
| A `kind` that is not in the set | As `int` | `unknown literal kind "long"; read as "int"` |
| There is other text after a number | As the number in front of it | `<lit> value "1.5" is not an integer; read as 1` |
| The value of a `bool` or an `inout` is neither `true` nor `false` | As `false` | `<lit> value "1" is neither true nor false; read as false` |
| There is an unknown element instead of an expression in `<let>`, `<return>` or `<exprstmt>` | As if there were no expression | `<note> is not an expression; <return> is read without one` |
| An attribute value has no quotes | The text in the next double quotes is taken as the value | ``the value of attribute `op` is not in quotes`` |
| A closing tag has a different name | It closes the innermost open element | `</else> closes <then>` |
| There is a closing tag although no element is open | It is dropped | `stray </x> ignored` |
| An element is not closed at the end | It is dropped. If the root is dropped, the error above follows | `not closed at the end of the input, dropped: <yiri>` |

An unknown element at the top level, or among the children of an expression, is ignored without a message.

Wrong names and types are reported by the next step, as ordinary diagnostics. If you misspell the name of an attribute, its value is read as empty,
and the message can say little about the cause, for example `undefined name`. The position points to the element.

## Example: a change made by a tool

The script `edit.py` changes only the number of sort buckets. It adds one argument to the annotation and does not parse the source again.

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

In `out/wf32.yiri.json`, `sort_buckets` changes from 8 to 32, and the `stride` of the buffer that holds the sort buckets changes from 72 to 264.

## Version

The version of the format goes up independently of the versions of the language and the package. Within 1.x of the package, documents that can be read
now can still be read, and the meaning of elements and attributes does not change. [Versions and compatibility](compatibility.md) describes the extent
of this promise.
