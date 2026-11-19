param(
    [string]$Dotnet = 'dotnet',
    [string]$Output = (Join-Path $PSScriptRoot 'Artifacts/Package'),
    [string]$Zip = (Join-Path $PSScriptRoot 'Artifacts/Vexora-Windows-x64.zip'),
    [string]$Obfuscator,
    [string]$FrameworkDirectory
)
$ErrorActionPreference = 'Stop'
$project = Join-Path $PSScriptRoot 'VexoraApp.csproj'
$protection = @()
if ($Obfuscator -or $FrameworkDirectory) {
    if (!$Obfuscator -or !$FrameworkDirectory) { throw 'Both Obfuscator and FrameworkDirectory are required.' }
    $protection += "-p:VexoraObfuscator=$((Get-Item -LiteralPath $Obfuscator).FullName)"
    $protection += "-p:VexoraFrameworkDirectory=$((Get-Item -LiteralPath $FrameworkDirectory).FullName)"
}
& $Dotnet publish $project -c Release -r win-x64 --self-contained true -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true -o $Output --nologo @protection
if ($LASTEXITCODE) { throw 'Desktop publish failed.' }
$files = @(
    'VexoraApp.exe'
    'Native/VexoraHost.exe'
    'Native/VexoraRuntime.dll'
    'Native/Luau-LICENSE.txt'
    'Licenses/dotnet-runtime-license.txt'
    'Licenses/dotnet-third-party-notices.txt'
    'Licenses/windowsdesktop-license.txt'
)
$publishDirectory = (Get-Item -LiteralPath $Output).FullName
$actual = @(Get-ChildItem -LiteralPath $publishDirectory -Recurse -Force -File | ForEach-Object {
    [IO.Path]::GetRelativePath($publishDirectory, $_.FullName).Replace('\', '/')
})
if (Compare-Object $files $actual) { throw 'Unexpected publish file inventory; use a clean staging directory.' }
Compress-Archive -Path (Join-Path $publishDirectory '*') -DestinationPath $Zip -Force
