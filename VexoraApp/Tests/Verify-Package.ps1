param(
    [Parameter(Mandatory)][string]$ReadObj,
    [string]$Zip = (Join-Path (Split-Path $PSScriptRoot) 'Artifacts/Vexora-Windows-x64.zip'),
    [string]$Reports = (Join-Path (Split-Path $PSScriptRoot) 'Artifacts')
)
$ErrorActionPreference = 'Stop'
$ReadObj = (Get-Command $ReadObj).Source
$stage = Join-Path $env:TEMP ('vexora-verified-' + [guid]::NewGuid().ToString('N'))
Expand-Archive $Zip $stage
$environment = @{
    PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    DOTNET_ROOT = (Join-Path $stage 'empty-dotnet')
    DOTNET_ROOT_X64 = (Join-Path $stage 'empty-dotnet')
    DOTNET_BUNDLE_EXTRACT_BASE_DIR = (Join-Path $stage 'runtime-cache')
}
$exe = Join-Path $stage 'VexoraApp.exe'
$log = Join-Path $Reports 'Package-Launch.txt'
$stdout = Join-Path $stage 'stdout.txt'
$stderr = Join-Path $stage 'stderr.txt'
"Extracted package: $stage" | Set-Content $log
function Invoke-HealthCheck {
    Start-Process -FilePath $exe -ArgumentList '--verify-runtime' -WorkingDirectory "$env:SystemRoot" -Environment $environment -RedirectStandardOutput $stdout -RedirectStandardError $stderr -PassThru -Wait
}
$verify = Invoke-HealthCheck
$result = (Get-Content $stdout -Raw).Trim()
if ($verify.ExitCode -ne 0 -or $result -ne "VEXORA_RUNTIME_OK`t42") {
    Get-Content $stderr
    throw "Packaged runtime verification failed with exit code $($verify.ExitCode)."
}
"PASS extracted desktop started the host, the host loaded the DLL, and named-pipe Luau output was $result" | Tee-Object $log -Append
"PASS package resolved native files with an unrelated working directory, Windows-only PATH, and an empty DOTNET_ROOT" | Tee-Object $log -Append
foreach ($dependency in 'VexoraHost.exe','VexoraRuntime.dll') {
    $nativeFile = Join-Path $stage "Native/$dependency"
    $absent = "$nativeFile.test-disabled"
    Move-Item -LiteralPath $nativeFile -Destination $absent
    try {
        $verify = Invoke-HealthCheck
        $diagnostic = Get-Content $stderr -Raw
        if ($verify.ExitCode -ne 1 -or !$diagnostic.Contains($nativeFile)) {
            throw "Missing dependency $dependency was not reported correctly."
        }
        "PASS missing $dependency reported the exact path and exited with status 1" | Tee-Object $log -Append
    } finally { Move-Item -LiteralPath $absent -Destination $nativeFile }
}
$app = Start-Process -FilePath $exe -WorkingDirectory "$env:SystemRoot" -Environment $environment -PassThru
$timer = [Diagnostics.Stopwatch]::StartNew()
do { Start-Sleep -Milliseconds 100; $app.Refresh() }
until ($app.HasExited -or $app.MainWindowHandle -ne 0 -or $timer.Elapsed.TotalSeconds -ge 15)
if ($app.HasExited -or $app.MainWindowHandle -eq 0) { throw 'Packaged Vexora did not show a window.' }
"PASS extracted Release showed a window (PID $($app.Id), $($timer.ElapsedMilliseconds) ms to observation)" | Tee-Object $log -Append
if (!$app.CloseMainWindow() -or !$app.WaitForExit(5000) -or $app.ExitCode -ne 0) {
    throw 'Packaged Vexora did not close normally.'
}
'PASS extracted Release closed normally with exit code 0' | Tee-Object $log -Append
$integrity = Join-Path $Reports 'Package-Integrity.txt'
"ZIP SHA256 $((Get-FileHash $Zip).Hash)" | Set-Content $integrity
foreach ($file in 'VexoraApp.exe','Native/VexoraHost.exe','Native/VexoraRuntime.dll','Native/VexoraInjector.exe') {
    $full = Join-Path $stage $file
    "$file SHA256 $((Get-FileHash $full).Hash) Authenticode $((Get-AuthenticodeSignature $full).Status)" | Tee-Object $integrity -Append
    & $ReadObj --file-headers --coff-imports $full |
        Select-String 'Machine:|^  Name:' | ForEach-Object Line | Add-Content $integrity
    if ($LASTEXITCODE) { throw "PE inspection failed for $file." }
}
"Bundled .NET desktop runtime. The PE lists above are direct imports." | Add-Content $integrity
