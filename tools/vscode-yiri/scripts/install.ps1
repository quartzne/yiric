$ErrorActionPreference = 'Stop'
$ext = Split-Path -Parent $PSScriptRoot
$out = Join-Path $ext 'out'
$ver = (Get-Content -Raw (Join-Path $ext 'package.json') | ConvertFrom-Json).version
$vsix = Join-Path $out "yiri-local-$ver.vsix"
New-Item -ItemType Directory -Force $out | Out-Null
Remove-Item -Force -ErrorAction SilentlyContinue $vsix

Push-Location $ext
try {
    npx --yes '@vscode/vsce' package --no-dependencies --allow-missing-repository --skip-license -o $vsix
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path $vsix)) { throw "vsce could not make the package (exit $LASTEXITCODE)" }
} finally { Pop-Location }

if (-not (Get-Command code -ErrorAction SilentlyContinue)) {
    throw ("there is no code command in PATH. Run 'Shell Command: Install code command in PATH' in VS Code and start this script again, or install it yourself: code --install-extension '" + $vsix + "' --force")
}
code --install-extension $vsix --force
if ($LASTEXITCODE -ne 0) { throw "code --install-extension failed (exit $LASTEXITCODE)" }
Write-Host "installed: local.yiri-local $ver  (reload the VS Code window to get highlighting and diagnostics on save for .yiri)"
