param(
    [string]$Yiric = "",
    [string]$SpirvVal = "",
    [string]$Out = "",
    [string]$Csv = ""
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
if ($SpirvVal -eq "") {
    $cmd = Get-Command spirv-val -ErrorAction SilentlyContinue
    if ($cmd) { $SpirvVal = $cmd.Source }
    elseif ($env:VULKAN_SDK -and (Test-Path (Join-Path $env:VULKAN_SDK "Bin/spirv-val.exe"))) { $SpirvVal = Join-Path $env:VULKAN_SDK "Bin/spirv-val.exe" }
}
if ($Out -eq "") { $Out = Join-Path ([IO.Path]::GetTempPath()) "yiri-tir-opt-size" }
if (Test-Path $Out) { Remove-Item -Recurse -Force $Out }
New-Item -ItemType Directory -Force $Out | Out-Null

$env:YIRI_LIB = Join-Path $root "lib"
$dirs = @(
    "tests/conformance",
    "tests/regression/kernels",
    "examples",
    "bench/kernels",
    "lib/yiri-Denoiser"
)

function Count-Tir([string[]]$lines) {
    return @($lines | Where-Object { $_ -match '^    ' -and $_ -notmatch '^    (selection_merge|loop_merge) ' }).Count
}

function Spv-Words([string]$dir) {
    $n = 0
    foreach ($s in Get-ChildItem -File -Filter *.spv $dir) { $n += [int]($s.Length / 4) }
    return $n
}

$files = @()
foreach ($d in $dirs) {
    $full = Join-Path $root $d
    if (Test-Path $full) { $files += @(Get-ChildItem -Recurse -File -Filter *.yiri $full) }
}
$files = $files | Sort-Object FullName

$rows = @()
$fails = @()
$k = 0
foreach ($f in $files) {
    $rel = [IO.Path]::GetRelativePath($root, $f.FullName).Replace('\', '/')
    $text = Get-Content -Raw $f.FullName
    if ($text -match '(^|\n)[ \t]*module[ \t]+[A-Za-z_0-9]+[ \t]*;') { continue }
    & $Yiric $f.FullName --check --schedule megakernel *> $null
    if ($LASTEXITCODE -ne 0) { continue }
    $k++
    $stem = [IO.Path]::GetFileNameWithoutExtension($f.Name)
    $d0 = Join-Path $Out "$k-o0"; $d1 = Join-Path $Out "$k-o1"
    New-Item -ItemType Directory -Force $d0, $d1 | Out-Null
    $o0 = @(& $Yiric $f.FullName --target spirv --schedule megakernel --opt 0 -o "$d0/$stem" 2>&1 | ForEach-Object { "$_" })
    if ($LASTEXITCODE -ne 0) {
        if (($o0 -join "`n") -match 'no @kernel entry point') { continue }
        $fails += "${rel}: --opt 0 exited $LASTEXITCODE`n$($o0 -join "`n")"
        continue
    }
    if (@(Get-ChildItem -File -Filter *.spv $d0).Count -eq 0) {
        $fails += "${rel}: --opt 0 exited 0 but wrote no .spv"
        continue
    }
    $o1 = @(& $Yiric $f.FullName --target spirv --schedule megakernel --opt 1 --tir-verify-each -o "$d1/$stem" 2>&1 | ForEach-Object { "$_" })
    if ($LASTEXITCODE -ne 0) {
        $fails += "${rel}: --opt 1 --tir-verify-each exited $LASTEXITCODE`n$(($o1 | Select-Object -First 30) -join "`n")"
        continue
    }
    if (@(Get-ChildItem -File -Filter *.spv $d1).Count -eq 0) {
        $fails += "${rel}: --opt 1 exited 0 but wrote no .spv"
        continue
    }
    $t0 = @(& $Yiric $f.FullName --emit-tir --opt 0 2>&1 | ForEach-Object { "$_" })
    $t1 = @(& $Yiric $f.FullName --emit-tir --opt 1 --tir-verify-each 2>&1 | ForEach-Object { "$_" })
    $val = "skipped"
    if ($SpirvVal -ne "") {
        $val = "ok"
        foreach ($s in Get-ChildItem -File -Filter *.spv $d1) {
            $vo = & $SpirvVal --target-env vulkan1.3 $s.FullName 2>&1
            if ($LASTEXITCODE -ne 0) {
                $val = "FAIL"
                $fails += "${rel}: spirv-val rejected $($s.Name) (--opt 1)`n$($vo -join "`n")"
            }
        }
    }
    $nspv = @(Get-ChildItem -File -Filter *.spv $d1).Count
    $i0 = Count-Tir $t0; $i1 = Count-Tir $t1
    $w0 = Spv-Words $d0; $w1 = Spv-Words $d1
    $rows += [pscustomobject]@{
        File = $rel; Spv = $nspv
        Tir0 = $i0; Tir1 = $i1; TirPct = if ($i0 -gt 0) { [math]::Round(100.0 * $i1 / $i0, 1) } else { 0 }
        Words0 = $w0; Words1 = $w1; WordPct = if ($w0 -gt 0) { [math]::Round(100.0 * $w1 / $w0, 1) } else { 0 }
        Val = $val
    }
}

$rows | Format-Table -AutoSize | Out-String -Width 220 | Write-Output
$s0 = ($rows | Measure-Object Tir0 -Sum).Sum; $s1 = ($rows | Measure-Object Tir1 -Sum).Sum
$w0 = ($rows | Measure-Object Words0 -Sum).Sum; $w1 = ($rows | Measure-Object Words1 -Sum).Sum
$nspv = ($rows | Measure-Object Spv -Sum).Sum
$nval = @($rows | Where-Object { $_.Val -eq "ok" }).Count
Write-Output ("tir-opt-size: {0} files ({1} .spv), {2} failure(s); spirv-val ok on {3} files" -f $rows.Count, $nspv, $fails.Count, $nval)
Write-Output ("  TIR instructions  --opt 0: {0}  --opt 1: {1}  ({2:N1}%)" -f $s0, $s1, (100.0 * $s1 / [math]::Max($s0, 1)))
Write-Output ("  SPIR-V words      --opt 0: {0}  --opt 1: {1}  ({2:N1}%)" -f $w0, $w1, (100.0 * $w1 / [math]::Max($w0, 1)))
if ($Csv -ne "") { $rows | Export-Csv -NoTypeInformation -Path $Csv }
foreach ($e in $fails) { Write-Output "FAIL $e" }
if ($fails.Count -gt 0) { exit 1 }
exit 0
