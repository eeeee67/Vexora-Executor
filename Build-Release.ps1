param(
    [string]$Dotnet = 'dotnet',
    [string]$Clang = 'clang++',
    [string]$Output = (Join-Path $PSScriptRoot 'Artifacts/Release')
)
$ErrorActionPreference = 'Stop'
$project = Join-Path $PSScriptRoot 'VexoraApp'
$native = Join-Path $project 'Native'
$luau = Join-Path $native 'Dependencies/luau'
if (!(Test-Path (Join-Path $luau 'VM/include/lua.h'))) {
    throw 'Clone https://github.com/luau-lang/luau.git at tag 0.747 into VexoraApp/Native/Dependencies/luau.'
}
$nativeOutput = New-Item (Join-Path $native 'bin/Release') -ItemType Directory -Force
$parts = 'Common','Ast','Bytecode','Compiler','VM'
$includes = $parts | ForEach-Object { "-I$luau/$_/include" }
$sources = $parts | ForEach-Object {
    Get-ChildItem "$luau/$_/src" -Filter *.cpp | ForEach-Object FullName
}
& $Clang -std=c++17 -shared -O2 -static -DVEXORA_RUNTIME_EXPORTS @includes @sources "$native/VexoraRuntime.cpp" -o "$($nativeOutput.FullName)/VexoraRuntime.dll"
if ($LASTEXITCODE) { throw 'Runtime build failed.' }
& $Clang -std=c++17 -O2 -static -municode "$native/VexoraHost.cpp" -o "$($nativeOutput.FullName)/VexoraHost.exe"
if ($LASTEXITCODE) { throw 'Host build failed.' }
Copy-Item "$luau/LICENSE.txt" "$($nativeOutput.FullName)/Luau-LICENSE.txt"
& $Dotnet build "$project/VexoraApp.csproj" -c Release --nologo
if ($LASTEXITCODE) { throw 'Default desktop Release build failed.' }
& $Dotnet build "$project/VexoraApp.csproj" -c Release -o $Output --nologo
if ($LASTEXITCODE) { throw 'Desktop build failed.' }
