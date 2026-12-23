$ErrorActionPreference = "Stop"
$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
Set-Location $Root
$bench = Join-Path $Root "build\yiri_bench.exe"
if (-not (Test-Path $bench)) {
    Write-Error "build yiri_bench first: cmake --build build --config Release --target yiri_bench"
    exit 1
}
$yiric = Join-Path $Root "build\yiric.exe"
if (Test-Path $yiric) { $env:YIRI_YIRIC = $yiric }
& $bench --view @args
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
$bmp = Join-Path $Root "build\bench\view_primary.bmp"
if (-not (Test-Path $bmp)) {
    $bmp = Get-ChildItem (Join-Path $Root "build\bench\*.bmp") -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending |
        Select-Object -First 1 -ExpandProperty FullName
}
if (-not $bmp -or -not (Test-Path $bmp)) {
    Write-Error "expected BMP under build\bench\"
    exit 1
}
Write-Host "wrote $bmp"
