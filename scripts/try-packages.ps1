param(
    [Parameter(Mandatory)][string]$Packages,
    [Parameter(Mandatory)][string]$Work,
    [string]$Yiric,
    [switch]$SkipSetup
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true

$Source = Split-Path $PSScriptRoot
$Version = 'v' + (Get-Content (Join-Path $Source 'VERSION') -TotalCount 1).Trim()
$Packages = (Resolve-Path $Packages).Path
if (Test-Path $Work) { throw "$Work exists already; name a new folder" }
$Work = (New-Item -ItemType Directory $Work).FullName
$UninstallKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\{0EEF7057-8D1E-4F2E-8BC2-4029533AB9D9}_is1'
$IconKey = 'HKCU:\Software\Classes\.yiri\DefaultIcon'
$Setup = Join-Path $Packages "yiri-cli-$Version-windows-x64-setup.exe"

function Assert($Condition, [string]$What) {
    if (-not $Condition) { throw "FAILED: $What" }
    Write-Host "ok: $What"
}

function Get-UserPath {
    @(([Environment]::GetEnvironmentVariable('Path', 'User') -split ';') | Where-Object { $_ })
}

function Invoke-Setup([string]$Log) {
    $process = Start-Process $Setup -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=`"$Work\$Log`"" -Wait -PassThru
    $process.ExitCode
}

function Invoke-Uninstaller([string]$Log) {
    $uninstaller = (Get-ItemPropertyValue $UninstallKey 'UninstallString').Trim('"')
    $process = Start-Process $uninstaller -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=`"$Work\$Log`"" -Wait -PassThru
    for ($i = 0; $i -lt 60 -and (Test-Path (Split-Path $uninstaller)); $i++) { Start-Sleep -Milliseconds 500 }
    $process.ExitCode
}

function Invoke-InNewTerminal([string]$Line) {
    $before = $env:Path
    $env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' + [Environment]::GetEnvironmentVariable('Path', 'User')
    try { & "$env:SystemRoot\System32\cmd.exe" /d /c $Line } finally { $env:Path = $before }
}

function Test-Installed([string]$HomeFolder) {
    $found = @(Invoke-InNewTerminal 'where yiric')[0]
    $said = @(Invoke-InNewTerminal 'yiric --version & yiri --version')
    $found, $said | Write-Host
    Assert ($found -eq "$HomeFolder\bin\yiric.exe") 'a new terminal finds the installed yiric'
    Assert ($said[0] -like "yiric $Version (*") 'yiric tells its version'
    Assert ($said[1] -like "yiri $Version (*") 'yiri tells its version'
    Assert (@(Get-UserPath | Where-Object { $_ -eq "$HomeFolder\bin" }).Count -eq 1) 'PATH holds the folder once'
    Assert ((Get-ItemPropertyValue $IconKey '(default)') -eq "$HomeFolder\yiri-file.ico,0") 'the icon of .yiri files is registered'
    Assert (Test-Path "$HomeFolder\yiri-file.ico") 'the picture of the icon is there'
    $entry = Get-ItemProperty $UninstallKey
    Assert ($entry.DisplayVersion -eq $Version -and $entry.Publisher -eq 'quartzne') 'the entry in Apps names the version and the publisher'
    Assert (Test-Path (Join-Path $entry.InstallLocation 'yiri.exe')) 'the entry in Apps has its copy of yiri'
}

function Test-NothingLeft([string]$HomeFolder) {
    Assert (-not (Test-Path $HomeFolder)) "$HomeFolder is gone"
    Assert (-not (Test-Path $UninstallKey)) 'the entry in Apps is gone'
    Assert (-not (Test-Path $AppFolder)) "$AppFolder is gone"
    Assert (-not (Test-Path $IconKey)) 'the icon of .yiri files is gone'
    Assert (((Get-UserPath) -join ';') -eq ($PathBefore -join ';')) 'PATH is as it was before'
}

Expand-Archive (Join-Path $Packages "yiri-lib-$Version-windows-x64.zip") "$Work\library package"
$Library = Join-Path "$Work\library package" "yiri-lib-$Version-windows-x64"
$Documents = Join-Path $Library 'share\doc\yiri'

if (-not $SkipSetup) {
    if ($env:YIRI_HOME) { throw 'YIRI_HOME is set; this script tries the usual folder' }
    $UsualHome = Join-Path $env:LOCALAPPDATA 'yiri'
    $AppFolder = Join-Path $env:LOCALAPPDATA 'Programs\yiri'
    foreach ($place in $UsualHome, $AppFolder, $UninstallKey, $IconKey) {
        if (Test-Path $place) { throw "$place exists: yiri is installed here, and this script would remove it" }
    }
    $PathBefore = Get-UserPath

    $env:YIRI_HOME = $env:LOCALAPPDATA
    $code = Invoke-Setup 'refused.log'
    $env:YIRI_HOME = $null
    Assert ($code -ne 0) "the installer fails if yiri install fails (exit code $code)"
    Assert (Select-String -Path "$Work\refused.log" -Pattern 'refusing to install into' -SimpleMatch -Quiet) 'the installer repeats what yiri install said'
    Test-NothingLeft $UsualHome

    Assert ((Invoke-Setup 'first.log') -eq 0) 'the installer succeeds'
    Test-Installed $UsualHome
    $Yiric = "$UsualHome\bin\yiric.exe"
}

if (-not $Yiric) { throw 'with -SkipSetup, name a yiric.exe with -Yiric' }
$Yiric = (Resolve-Path $Yiric).Path

& $Yiric "$Documents\examples\wavefront-sort.yiri" -o "$Work\compiled\wf"
Assert (@(Get-ChildItem "$Work\compiled" -Filter *.spv).Count -eq 9) 'yiric compiles an example of the library package'

cmake -S "$Documents\samples\host-plan" -B "$Work\host-plan" "-DCMAKE_PREFIX_PATH=$Library"
foreach ($config in 'Debug', 'Release', 'RelWithDebInfo') {
    cmake --build "$Work\host-plan" --config $config
    $said = & "$Work\host-plan\$config\yiri_host_plan.exe" "$Documents\samples\host-plan\fixture.yiri.json" 64
    Assert (($said -join "`n") -match 'sequence trace_visibility') "samples/host-plan runs, built in $config against the library package"
}

New-Item -ItemType Directory "$Work\dx12" | Out-Null
Set-Content "$Work\dx12\CMakeLists.txt" @'
cmake_minimum_required(VERSION 3.20)
project(link_dx12 LANGUAGES CXX)
find_package(yiri 1 CONFIG REQUIRED COMPONENTS manifest runtime_vk runtime_dx12)
add_executable(link_dx12 main.cpp)
target_link_libraries(link_dx12 PRIVATE yiri::runtime_dx12)
target_compile_features(link_dx12 PRIVATE cxx_std_20)
target_link_options(link_dx12 PRIVATE "/WHOLEARCHIVE:$<TARGET_FILE:yiri::runtime_dx12>" /WX)
'@
Set-Content "$Work\dx12\main.cpp" "#include <yiri/runtime_dx12.hpp>`nint main() { return 0; }"
cmake -S "$Work\dx12" -B "$Work\dx12\build" "-DCMAKE_PREFIX_PATH=$Library"

$renderArguments = @()
if ($SkipSetup) { $renderArguments = @("-DYIRIC_EXE=$Yiric") }
else { $env:Path = [Environment]::GetEnvironmentVariable('Path', 'User') + ';' + $env:Path }
cmake -S "$Documents\samples\render" -B "$Work\render" "-DCMAKE_PREFIX_PATH=$Library" @renderArguments
$found = (Select-String -Path "$Work\render\CMakeCache.txt" -Pattern '^YIRIC_EXE:[A-Z]+=(.*)$').Matches[0].Groups[1].Value
Assert ((Resolve-Path $found).Path -eq $Yiric) 'samples/render uses the installed yiric'
foreach ($config in 'Debug', 'Release') {
    cmake --build "$Work\dx12\build" --config $config
    Assert (Test-Path "$Work\dx12\build\$config\link_dx12.exe") "yiri::runtime_dx12 links in $config"
    cmake --build "$Work\render" --config $config --parallel 4
    & "$Work\render\$config\yiri_render.exe" --help | Out-Null
    Assert $true "samples/render builds and starts in $config"
}

if (-not $SkipSetup) {
    Assert ((Invoke-Setup 'second.log') -eq 0) 'the installer succeeds over an older installation'
    Test-Installed $UsualHome
    Assert ((Invoke-Uninstaller 'uninstall.log') -eq 0) 'the uninstaller succeeds'
    Test-NothingLeft $UsualHome

    $env:YIRI_HOME = Join-Path $Work 'own home'
    Assert ((Invoke-Setup 'own-home.log') -eq 0) 'the installer succeeds with YIRI_HOME'
    Test-Installed $env:YIRI_HOME
    Assert ((Invoke-Uninstaller 'own-home-uninstall.log') -eq 0) 'the uninstaller succeeds with YIRI_HOME'
    Test-NothingLeft $env:YIRI_HOME
    $env:YIRI_HOME = $null
}
Write-Host 'all packages work'
