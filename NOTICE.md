# Notices

yiri is distributed under the BSD 3-Clause license in [`LICENSE`](LICENSE).

## SPIR-V grammar

`selfhost/compiler/spv_ops.yiri` holds the numbers and the names of the SPIR-V instructions and enumerants. `scripts/gen-spv-ops.py` generates it from
`spirv.core.grammar.json` and `extinst.glsl.std.450.grammar.json` of [SPIRV-Headers](https://github.com/KhronosGroup/SPIRV-Headers), which are under the
MIT license:

```text
Copyright (c) 2014-2024 The Khronos Group Inc.

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to use,
copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the
Software, and to permit persons to whom the Software is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN
AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

## What is not part of yiri

The compiler can call `dxc`, and the runtimes and viewers use the Vulkan SDK or the Windows SDK. None of them is distributed with yiri.
`yiri_bench --view` downloads the Crytek Sponza scene (Frank Meinl, CC BY 3.0) from <https://github.com/jimmiebergmann/Sponza> when it runs for the
first time. The scene is not part of this repository.
