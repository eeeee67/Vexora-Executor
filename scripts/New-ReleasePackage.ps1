param(
    [string]$Dotnet = 'dotnet',
    [string]$Obfuscator,
    [string]$FrameworkDirectory
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$app = Join-Path $root 'VexoraApp'
$distribution = New-Item (Join-Path $app 'Artifacts/Distribution') -ItemType Directory -Force
[xml]$settings = Get-Content (Join-Path $root 'Directory.Build.props') -Raw
$version = $settings.Project.PropertyGroup.Version
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw 'Expected a semantic version in Directory.Build.props.' }
$zip = Join-Path $distribution.FullName "Vexora-v$version-windows-x64.zip"
$stage = Join-Path $app ("Artifacts/PackageStage-" + [Guid]::NewGuid().ToString('N'))
& "$app/Publish-Release.ps1" -Dotnet $Dotnet -Output $stage -Zip $zip -Obfuscator $Obfuscator -FrameworkDirectory $FrameworkDirectory
$archive = [IO.Compression.ZipFile]::OpenRead($zip)
try {
    $expected = @('VexoraApp.exe', 'Native/VexoraHost.exe', 'Native/VexoraRuntime.dll', 'Native/Luau-LICENSE.txt',
        'Licenses/dotnet-runtime-license.txt', 'Licenses/dotnet-third-party-notices.txt', 'Licenses/windowsdesktop-license.txt')
    $actual = @($archive.Entries | Where-Object Name | ForEach-Object { $_.FullName.Replace('\', '/') })
    if (Compare-Object ($expected | Sort-Object) ($actual | Sort-Object)) {
        throw 'Unexpected release ZIP file inventory.'
    }
} finally { $archive.Dispose() }
$verify = Join-Path ([IO.Path]::GetTempPath()) ('vexora-release-' + [Guid]::NewGuid())
Expand-Archive -LiteralPath $zip -DestinationPath $verify
$stdout = Join-Path $verify 'health.txt'
$process = Start-Process -FilePath (Join-Path $verify 'VexoraApp.exe') -WorkingDirectory ([IO.Path]::GetTempPath()) -ArgumentList '--verify-runtime' -RedirectStandardOutput $stdout -PassThru -Wait
if ($process.ExitCode -or (Get-Content $stdout -Raw).Trim() -ne "VEXORA_RUNTIME_OK`t42") {
    throw 'Packaged runtime health check failed.'
}
$revision = git -C $root rev-parse HEAD
if ($LASTEXITCODE) { throw 'Unable to read Git revision.' }
$hash = (Get-FileHash $zip).Hash.ToLowerInvariant()
"$hash  $([IO.Path]::GetFileName($zip))" | Set-Content "$zip.sha256"
[ordered]@{
    version = $version
    commit = $revision
    worktreeDirty = [bool](git -C $root status --porcelain)
    target = 'win-x64'
    obfuscated = [bool]$Obfuscator
    sdk = (& $Dotnet --version)
    luauCommit = 'c87565b8b0db5d5d5bfd2b8b00ad6573e5d06d9f'
    sha256 = $hash
    githubRun = $env:GITHUB_RUN_ID
} | ConvertTo-Json | Set-Content "$zip.provenance.json"
"Verified package: $zip"
