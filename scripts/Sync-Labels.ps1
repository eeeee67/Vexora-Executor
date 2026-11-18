param([Parameter(Mandatory)][string]$Repository, [string]$Gh = 'gh')
$ErrorActionPreference = 'Stop'
$labels = Import-PowerShellDataFile (Join-Path (Split-Path $PSScriptRoot) '.github/labels.psd1')
foreach ($label in $labels.GetEnumerator()) {
    & $Gh label create $label.Key --color $label.Value --repo $Repository --force
    if ($LASTEXITCODE) { throw "Could not set label $($label.Key)." }
}
