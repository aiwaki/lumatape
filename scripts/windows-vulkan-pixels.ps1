param(
    [Parameter(Mandatory=$true)][string]$Bundle,
    [switch]$Srgb,
    [switch]$Borderless,
    [switch]$ControllerLoss
)
# Explicit layer only. Keep the same entry point and validate the captured
# and direct paths with the same controller, isolated profile and pixel probes.
$ErrorActionPreference = 'Stop'
& (Join-Path $PSScriptRoot 'windows-api-smoke.ps1') -VulkanLayer @PSBoundParameters
