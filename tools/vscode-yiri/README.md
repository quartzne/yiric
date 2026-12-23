# VS Code extension for yiri

This extension adds syntax highlighting for `.yiri` files. When you open or save a file, it runs `yiric --check` and shows the errors and warnings in
the editor. There is no auto-completion and no "go to definition". The extension is not on the VS Code Marketplace, so you package it from the
repository and install it yourself.

## Install

You need VS Code 1.85 or later and its `code` command, `npx` from Node.js, and `yiric`. If you have run `yiri install`, the extension finds `yiric`
automatically.

On Windows, run this script from the root of the repository.

```powershell
.\tools\vscode-yiri\scripts\install.ps1
```

On Linux and macOS, run the commands for the same steps yourself.

```bash
cd tools/vscode-yiri
mkdir -p out
npx --yes @vscode/vsce package --no-dependencies --allow-missing-repository --skip-license -o out/yiri-local.vsix
code --install-extension out/yiri-local.vsix --force
```

`npx` downloads the packaging tool `@vscode/vsce` and creates a `.vsix` file in `out/`, and `code` installs that file. When this is done, run
`Developer: Reload Window` from the Command Palette.

## What it does

**Syntax highlighting.** Keywords, types, annotations, built-in functions and texture storage formats are shown in different colors. Bracket matching,
comment toggling and indentation work as well. `.yiri` files get the yiri icon. Depending on your file icon theme, an icon from the theme can appear
instead.

**Diagnostics.** When you open or save a `.yiri` file, the extension runs `yiric --check --diag-json <file>` in the directory of the file and shows
the results as underlines and in the Problems panel. You can also start this yourself with `yiri: Check File (yiric --check)` in the Command Palette.

- Errors in an imported file are shown in that file. Files that are not open also appear in the Problems panel. The `import` line of the checked file
  gets a summary such as ``imported module `x` has 2 error(s)``.
- If you save or open a library that an already checked kernel imports, that kernel is checked again. If there is no such kernel, the library itself
  is checked.
- Errors without a position are shown on the first line of the file.
- When you close a file, the diagnostics that came from checking this file are removed.

In a file with a kernel, you see all the errors that compiling to SPIR-V would give. The extension does not show errors that occur only with
`--target dxil` and `hlsl`. To find these, run `yiric <file> --check --target dxil` in a terminal. Errors from `dxc` appear only when you compile. In
a library without `@kernel`, only names and types are checked. Code-generation errors in the library appear when a kernel that imports it is checked.

## Settings

| Setting | Default | Meaning |
|---|---|---|
| `yiri.yiricPath` | `yiric` | The `yiric` to run. If you give only a name, the extension looks for it in `PATH`. With the default value, if `PATH` does not have it, the extension also looks where `yiri install` puts it. In a path, you can use `${workspaceFolder}` and `~`, and relative paths start from the workspace folder |
| `yiri.libPaths` | `["${fileDirname}", "${workspaceFolder}/lib"]` | The directories to search for imports. The extension passes them to `yiric` in `YIRI_LIB`, in the order given. You can use `${workspaceFolder}`, `${fileDirname}` (the directory of the file that is checked), `${userHome}` and `${env:NAME}`. Directories that were already in the environment variable `YIRI_LIB` are added after them |
| `yiri.checkOnSave` | `true` | Check when a file is saved |
| `yiri.checkOnOpen` | `true` | Check when a file is opened |

## If no diagnostics appear

Open the `yiri` channel in the Output panel. It contains the command that was run, its `YIRI_LIB`, the exit code and the unchanged output of `yiric`.

- If you see `yiri: cannot find yiric …`, enter the path of `yiric` in `yiri.yiricPath`.
- If you see `cannot find module …`, add the directory that contains the module to `yiri.libPaths`.
- `yiric did not finish within 30s` means that the check took more than 30 seconds and was stopped.

## Uninstall

```bash
code --uninstall-extension local.yiri-local
```

`scripts/uninstall.ps1` does the same.

## Changing the extension

| File | Contents |
|---|---|
| `syntaxes/yiri.tmLanguage.json` | The grammar. Its lists of keywords and built-in functions follow `lexer.yiri`, `types.yiri` and `sema.yiri` of the compiler |
| `extension.js` | The part that connects to VS Code. It runs `yiric` and shows the diagnostics |
| `diag.js` | The part that reads the output of `--diag-json`. The format is described in `docs/en/cli.md` of the repository |
| `icons/` | The file icons and the icon of the extension |

There are no npm dependencies. In the root of the repository, check your changes with the following commands, and then run the installation script
again. If there is a `yiric` in `build/`, the second command also tests against its output.

```bash
node tools/vscode-yiri/test/check-grammar.mjs
node tools/vscode-yiri/test/check-diag.mjs
```
