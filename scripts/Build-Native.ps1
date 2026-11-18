param([string]$Output = (Join-Path (Split-Path $PSScriptRoot) 'VexoraApp/Native/bin/Release'))
$ErrorActionPreference = 'Stop'
$native = Join-Path (Split-Path $PSScriptRoot) 'VexoraApp/Native'
$dependency = Join-Path $native 'Dependencies/luau'
$revision = 'c87565b8b0db5d5d5bfd2b8b00ad6573e5d06d9f'
function Invoke-BuildTool([string]$Tool, [string[]]$Options) {
    & $Tool @Options
    if ($LASTEXITCODE) { throw "$Tool failed with exit code $LASTEXITCODE." }
}
if (!(Test-Path $dependency)) {
    Invoke-BuildTool git @('clone','--depth','1','--branch','0.747','https://github.com/luau-lang/luau.git',$dependency)
}
$actual = git -C $dependency rev-parse HEAD
if ($LASTEXITCODE -or $actual -ne $revision) { throw "Expected Luau revision $revision at $dependency." }
git -C $dependency diff --quiet HEAD --
if ($LASTEXITCODE) { throw 'The tracked Luau source has local modifications.' }
. "$PSScriptRoot/Enter-DevelopmentEnvironment.ps1"
$ninja = (Get-Command ninja.exe).Source
$build = Join-Path $native 'obj/cmake-msvc'
Invoke-BuildTool cmake @('-S',$native,'-B',$build,'-G','Ninja','-DCMAKE_BUILD_TYPE=Release',"-DCMAKE_MAKE_PROGRAM=$ninja",'-DCMAKE_CXX_COMPILER=cl.exe')
Invoke-BuildTool cmake @('--build',$build)
Invoke-BuildTool cmake @('--install',$build,'--prefix',$Output)
