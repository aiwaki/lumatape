param(
    [Parameter(Mandatory=$true)][string]$Csv,
    [Parameter(Mandatory=$true)][int]$SceneId,
    [Parameter(Mandatory=$true)][long]$BeginQpc,
    [Parameter(Mandatory=$true)][long]$EndQpc
)
# PresentMon 2.x --qpc_time --exclude_dropped. Only count the interval in
# which the caller observed fresh direct presentation acknowledgements.
$ErrorActionPreference = 'Stop'
if ($BeginQpc -le 0 -or $EndQpc -le $BeginQpc -or $SceneId -lt 1) { throw 'Invalid sample interval' }
$frames = @(Import-Csv -LiteralPath $Csv | Where-Object {
    [int]$_.ProcessID -eq $SceneId -and [long]$_.CPUStartQPC -ge $BeginQpc -and
    [long]$_.CPUStartQPC -le $EndQpc
})
if ($frames.Count -lt 20) { throw 'Too few displayed frames in the selected interval' }
$chains = @($frames | Group-Object SwapChainAddress)
if ($chains.Count -ne 1 -or !$chains[0].Name) { throw 'Missing or ambiguous swap chain' }
$samples = @($frames | Group-Object CPUStartQPC)
if ($samples.Count -lt 20) { throw 'Insufficient distinct frame times' }
$exclusive = @('Hardware: Legacy Flip','Hardware: Legacy Copy to front buffer')
foreach ($group in ($frames | Group-Object PresentMode)) {
    Write-Host "$($group.Name) frames=$($group.Count)"
    if ($group.Name -notin $exclusive) { throw 'The scene did not continuously own the display' }
}
Write-Host "PASS display ownership in sampled interval, PID $SceneId"
