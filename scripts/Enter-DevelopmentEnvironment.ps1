# Dot-source to initialize the current PowerShell session for x64 development.
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
if (!(Test-Path $vswhere)) { throw 'Visual Studio installer discovery tool is missing.' }
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'Install the Visual Studio Desktop development with C++ workload.' }
$dev = Join-Path $vs 'Common7/Tools/VsDevCmd.bat'
$info = [Diagnostics.ProcessStartInfo]::new($env:ComSpec)
$info.Arguments = '/d /s /c ""{0}" -no_logo -arch=x64 -host_arch=x64 && set"' -f $dev
$info.UseShellExecute = $false
$info.RedirectStandardOutput = $true
$process = [Diagnostics.Process]::Start($info)
try {
    $environment = $process.StandardOutput.ReadToEnd() -split '\r?\n'
    $process.WaitForExit()
    if ($process.ExitCode) { throw 'VsDevCmd failed.' }
} finally { $process.Dispose() }
foreach ($entry in $environment) {
    if ($entry -match '^([^=]+)=(.*)$') {
        [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process')
    }
}
$dotnet = Join-Path $env:LOCALAPPDATA 'Microsoft/dotnet'
if (Test-Path (Join-Path $dotnet 'dotnet.exe')) {
    $env:DOTNET_ROOT = $dotnet
    $env:DOTNET_ROOT_X64 = $dotnet
}
$cmakeRoot = Join-Path $vs 'Common7/IDE/CommonExtensions/Microsoft/CMake'
$paths = @($dotnet, (Join-Path $cmakeRoot 'CMake/bin'), (Join-Path $cmakeRoot 'Ninja')) |
    Where-Object { (Test-Path $_ -PathType Container) -and $_ -notin ($env:Path -split ';') }
if (@($paths).Count) { $env:Path = (@($paths) + $env:Path) -join ';' }
# Prefer the verified SDK if the machine runtime appears earlier on PATH.
if ((Test-Path (Join-Path $dotnet 'sdk')) -and (Get-Command dotnet -ErrorAction SilentlyContinue).Source -ne (Join-Path $dotnet 'dotnet.exe')) {
    $env:Path = $dotnet + ';' + $env:Path
}
