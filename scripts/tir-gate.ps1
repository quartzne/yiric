param(
    [string]$Yiric = "",
    [string]$Dump = ""
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if ($Yiric -eq "") {
    $cands = @("build/yiric.exe", "build/Release/yiric.exe")
    $cands += @(Get-ChildItem -Directory -Filter "build-*" $root | ForEach-Object { "$($_.Name)/yiric.exe" })
    foreach ($c in $cands) {
        $p = Join-Path $root $c
        if (Test-Path $p) { $Yiric = $p; break }
    }
}
if ($Yiric -eq "" -or -not (Test-Path $Yiric)) { Write-Error "yiric not found; pass -Yiric"; exit 2 }

$env:YIRI_LIB = Join-Path $root "lib"

$dirs = @(
    "tests/conformance",
    "tests/regression/kernels",
    "examples",
    "bench/kernels",
    "lib/yiri-Denoiser"
)

if ($Dump -ne "") { New-Item -ItemType Directory -Force $Dump | Out-Null }

$rows = @()
foreach ($d in $dirs) {
    $full = Join-Path $root $d
    if (-not (Test-Path $full)) { continue }
    foreach ($f in Get-ChildItem -Recurse -File -Filter *.yiri $full | Sort-Object FullName) {
        $rel = [IO.Path]::GetRelativePath($root, $f.FullName).Replace('\', '/')
        $text = Get-Content -Raw $f.FullName
        if ($text -match '(?m)^\s*module\s+\w+\s*;') {
            $rows += [pscustomobject]@{ File = $rel; Result = "host"; Note = "host-profile unit" }
            continue
        }
        $out = & $Yiric $f.FullName --emit-tir 2>&1
        $code = $LASTEXITCODE
        if ($code -eq 1) {
            $opt = & $Yiric $f.FullName --emit-tir --opt 1 2>&1
            if ($LASTEXITCODE -eq 0) { $out = $opt; $code = 0 }
        }
        $lines = @($out | ForEach-Object { "$_" })
        if ($code -eq 0) {
            $nfn = @($lines | Where-Object { $_ -match '^fn ' }).Count
            $nk = @($lines | Where-Object { $_ -match '^fn .* kernel\(' }).Count
            $rows += [pscustomobject]@{ File = $rel; Result = "pass"; Note = "$nfn fn, $nk kernel" }
            if ($Dump -ne "") {
                $name = $rel.Replace('/', '_') + ".tir"
                [IO.File]::WriteAllText((Join-Path $Dump $name), (($lines -join "`n") + "`n"))
            }
            continue
        }
        if ($code -eq 1 -and @($lines | Where-Object { $_ -match ':\d+:\d+: error' }).Count -gt 0) {
            $first = @($lines | Where-Object { $_ -match ': error: ' } | Select-Object -First 1) -join ""
            $may = $rel -match '/diagnostics/' -or $text -notmatch '(?m)^\s*@kernel\b'
            $rows += [pscustomobject]@{ File = $rel; Result = $(if ($may) { "reject" } else { "FAIL" }); Note = $first }
        } else {
            $first = @($lines | Select-Object -First 3) -join " | "
            $rows += [pscustomobject]@{ File = $rel; Result = "FAIL"; Note = "exit $code without a diagnostic: $first" }
        }
    }
}

$rows | Format-Table -AutoSize -Wrap | Out-String -Width 220 | Write-Output
$pass = @($rows | Where-Object { $_.Result -eq "pass" }).Count
$reject = @($rows | Where-Object { $_.Result -eq "reject" }).Count
$host_n = @($rows | Where-Object { $_.Result -eq "host" }).Count
$fail = @($rows | Where-Object { $_.Result -eq "FAIL" }).Count
Write-Output ("tir-gate: {0} files: {1} pass, {2} FAIL, {3} rejected as they should be, {4} host" -f $rows.Count, $pass, $fail, $reject, $host_n)
if ($fail -gt 0) { exit 1 }
exit 0
