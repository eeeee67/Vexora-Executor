param([ValidateSet('Build','Test','Package','Status')][string]$Action = 'Build')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
if ($Action -eq 'Status') {
    git -C $root status --short --branch
    exit $LASTEXITCODE
}
. "$PSScriptRoot/Enter-DevelopmentEnvironment.ps1"
& "$PSScriptRoot/Build-Native.ps1"
$app = Join-Path $root 'VexoraApp'
dotnet build "$app/VexoraApp.csproj" -c Release -o "$app/Artifacts/Release" -p:RunAnalyzers=true
if ($LASTEXITCODE) { exit $LASTEXITCODE }
if ($Action -eq 'Test') {
    dotnet run --project "$app/Tests" -c Release
    exit $LASTEXITCODE
}
if ($Action -eq 'Package') { & "$PSScriptRoot/New-ReleasePackage.ps1" }
