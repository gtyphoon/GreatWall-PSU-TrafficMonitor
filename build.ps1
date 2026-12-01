# Build the TrafficMonitor plugin with MSVC (Visual Studio 2022, C++ workload).
#
#   pwsh -File build.ps1
#   pwsh -File build.ps1 -Deploy -PluginsDir "D:\Tools\TrafficMonitor\plugins"
#
# 注意：源码是 UTF-8（无 BOM），必须带 /utf-8，否则中文全角字符会被按 GBK 解析，
# 报 C4819 / C3872 / 花括号错乱一类的假错误。

param(
    [string]$Root = $PSScriptRoot,
    [string]$PluginsDir = '',      # -Deploy 必填
    [switch]$Deploy
)

$ErrorActionPreference = 'Stop'

$vsRoots = @(
    "$env:ProgramFiles\Microsoft Visual Studio\2022",
    "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022",
    "$env:ProgramFiles\Microsoft Visual Studio\2019",
    "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2019"
)
$vcvars = $vsRoots | ForEach-Object {
    @(
        (Join-Path $_ 'Community\VC\Auxiliary\Build\vcvars64.bat'),
        (Join-Path $_ 'Professional\VC\Auxiliary\Build\vcvars64.bat'),
        (Join-Path $_ 'Enterprise\VC\Auxiliary\Build\vcvars64.bat'),
        (Join-Path $_ 'BuildTools\VC\Auxiliary\Build\vcvars64.bat')
    )
} | Where-Object { Test-Path $_ } | Select-Object -First 1

if (-not $vcvars) { throw 'vcvars64.bat not found (需要 Visual Studio 的 C++ 生成工具)' }
"using: $vcvars"

$dll = Join-Path $Root 'GwPsuTrafficMonitor.dll'
$cmd = "call `"$vcvars`" >nul && cd /d `"$Root\src`" && cl /nologo /utf-8 /LD /EHsc /MT /O2 /DUNICODE /D_UNICODE GwPsuPlugin.cpp /Fe:`"$dll`""
cmd /c $cmd
if ($LASTEXITCODE -ne 0) { throw "plugin build failed ($LASTEXITCODE)" }
"build ok: $dll ($((Get-Item $dll).Length) bytes)"

if ($Deploy) {
    if (-not $PluginsDir) { throw '-Deploy 需要同时给 -PluginsDir "<TrafficMonitor 的 plugins 目录>"' }
    if (-not (Test-Path $PluginsDir)) { throw "plugins dir not found: $PluginsDir" }
    try {
        Copy-Item $dll (Join-Path $PluginsDir 'GwPsuTrafficMonitor.dll') -Force
    } catch {
        throw "拷贝失败：TrafficMonitor 可能正在运行并占用了 DLL，先退出宿主再重试。($($_.Exception.Message))"
    }
    "deployed to: $PluginsDir"
}
