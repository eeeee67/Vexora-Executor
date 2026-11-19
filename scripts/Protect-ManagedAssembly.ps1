param(
    [Parameter(Mandatory)][string]$Assembly,
    [Parameter(Mandatory)][string]$Output,
    [Parameter(Mandatory)][string]$Obfuscator,
    [Parameter(Mandatory)][string]$FrameworkDirectory
)

$ErrorActionPreference = 'Stop'
$Assembly = (Get-Item -LiteralPath $Assembly).FullName
$FrameworkDirectory = (Get-Item -LiteralPath $FrameworkDirectory).FullName
$Obfuscator = (Get-Item -LiteralPath $Obfuscator).FullName
if ([IO.Path]::GetFileName($Assembly) -ne 'VexoraApp.dll') {
    throw 'Expected the Vexora desktop assembly.'
}
$Output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
if ((Split-Path $Assembly) -eq $Output) {
    throw 'Specify a separate output directory for protected binaries.'
}
$null = New-Item -ItemType Directory -Force $Output
$inputDirectory = [Security.SecurityElement]::Escape((Split-Path $Assembly))
$outputDirectory = [Security.SecurityElement]::Escape($Output)
$framework = [Security.SecurityElement]::Escape($FrameworkDirectory)
$module = [Security.SecurityElement]::Escape($Assembly)
$config = Join-Path $Output 'obfuscar.xml'
@"
<Obfuscator>
  <Var name="InPath" value="$inputDirectory" />
  <Var name="OutPath" value="$outputDirectory" />
  <Var name="KeepPublicApi" value="true" />
  <Var name="HidePrivateApi" value="false" />
  <Var name="HideStrings" value="false" />
  <AssemblySearchPath path="$framework" />
  <Module file="$module">
    <ForceMethod type="VexoraApp.ScriptEditor" rx="^(ApplySyntaxHighlighting|HighlightPattern|UpdateLineNumbers|UpdateTabTitle)$" />
    <ForceMethod type="VexoraApp.ExecutorPanel" rx="^(ApplySyntaxHighlighting|HighlightPattern|UpdateLineNumbers|GetCurrentEditor|CloseTab|SaveFile)$" />
    <ForceMethod type="VexoraApp.LibraryPanel" rx="^(FilterLibrary|MoveMetadata|PopulateLibrary|IsValidScriptName)$" />
  </Module>
</Obfuscator>
"@ | Set-Content -LiteralPath $config -Encoding utf8
& $Obfuscator $config
if ($LASTEXITCODE) { throw "Obfuscar failed ($LASTEXITCODE)." }
$protected = Join-Path $Output 'VexoraApp.dll'
$map = Join-Path $Output 'Mapping.txt'
if (!(Test-Path -LiteralPath $protected -PathType Leaf) -or
    !(Test-Path -LiteralPath $map -PathType Leaf) -or
    !(Select-String -LiteralPath $map -Pattern 'ApplySyntaxHighlighting.*->' -Quiet)) {
    throw 'Expected a protected assembly and a mapping with renamed editor methods.'
}
