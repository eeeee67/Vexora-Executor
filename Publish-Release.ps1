param(
    [string]$Dotnet = 'dotnet',
    [string]$Output = (Join-Path $PSScriptRoot 'Artifacts/Package'),
    [string]$Zip = (Join-Path $PSScriptRoot 'Artifacts/Vexora-Windows-x64.zip')
)
$ErrorActionPreference = 'Stop'
$project = Join-Path $PSScriptRoot 'VexoraApp/VexoraApp.csproj'
& $Dotnet publish $project -c Release -r win-x64 --self-contained true -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true -o $Output --nologo
if ($LASTEXITCODE) { throw 'Desktop publish failed.' }
$files = 'VexoraApp.exe','Native/VexoraHost.exe','Native/VexoraRuntime.dll','Native/Luau-LICENSE.txt'
foreach ($file in $files) {
    if (!(Test-Path -LiteralPath (Join-Path $Output $file) -PathType Leaf)) { throw "Missing package file: $file" }
}
Compress-Archive -Path (Join-Path $Output '*') -DestinationPath $Zip -Force
