param([string]$Output = (Join-Path (Split-Path $PSScriptRoot) 'VexoraApp/Native/bin/Release'))
$ErrorActionPreference = 'Stop'
$native = Join-Path (Split-Path $PSScriptRoot) 'VexoraApp/Native'
$luau = Join-Path $native 'VexoraLuau'
function Invoke-BuildTool([string]$Tool, [string[]]$Options) {
    & $Tool @Options
    if ($LASTEXITCODE) { throw "$Tool failed with exit code $LASTEXITCODE." }
}
if (!(Test-Path $luau)) { throw "Vendored Roblox-compatible Luau source is missing at $luau." }
. "$PSScriptRoot/Enter-DevelopmentEnvironment.ps1"
$ninja = (Get-Command ninja.exe).Source
$build = Join-Path $native 'obj/cmake-msvc'
Invoke-BuildTool cmake @('-S',$native,'-B',$build,'-G','Ninja','-DCMAKE_BUILD_TYPE=Release',"-DCMAKE_MAKE_PROGRAM=$ninja",'-DCMAKE_CXX_COMPILER=cl.exe')
Invoke-BuildTool cmake @('--build',$build)
Invoke-BuildTool cmake @('--install',$build,'--prefix',$Output)
