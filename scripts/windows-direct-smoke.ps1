param(
    [Parameter(Mandatory=$true)][string]$Bundle,
    [ValidateSet('d3d11','d3d12')][string]$Api = 'd3d11',
    [switch]$Exclusive
)
# Exercise the extracted Tauri host, its engine, and a cooperating game in
# both launch orders. No input emulation, saved profile or existing host.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $Bundle).ProviderPath
$shell = Join-Path $root 'lumatape.exe'
$card = Join-Path $root "tools\lumatape_${Api}_testcard.exe"
$probe = Join-Path $PSScriptRoot 'windows-tray-menu-smoke.ps1'
foreach ($file in @($shell,$card,$probe)) {
    if (!(Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing $file" }
}
$build = Get-Content -LiteralPath (Join-Path $root 'BUILD-STATUS.json') -Raw -Encoding UTF8 | ConvertFrom-Json
if ($build.update_channel -ne 'unconfigured') { throw 'Use an offline preview ZIP with no automatic updates' }
if (![Environment]::UserInteractive -or [Diagnostics.Process]::GetCurrentProcess().SessionId -eq 0) {
    throw 'An interactive Windows desktop is required'
}
$work = Join-Path ([IO.Path]::GetTempPath()) ('LumaTape-direct-' + [Guid]::NewGuid().ToString('N'))
Write-Host "Evidence $work"
$unverified = $false
foreach ($order in @('app-first','game-first')) {
    if (Get-Process -Name lumatape,lumatape-engine -ErrorAction SilentlyContinue) { throw 'Close your running LumaTape before this test' }
    $profile = Join-Path $work $order
    [void][IO.Directory]::CreateDirectory($profile)
    $log = Join-Path $profile 'pixels.log'
    $start = [Diagnostics.ProcessStartInfo]::new($shell)
    $start.UseShellExecute = $false
    $start.WorkingDirectory = $root
    $start.CreateNoWindow = $true
    $start.EnvironmentVariables['APPDATA'] = $profile
    $start.EnvironmentVariables['LOCALAPPDATA'] = $profile
    $start.EnvironmentVariables['WEBVIEW2_USER_DATA_FOLDER'] = Join-Path $profile 'WebView'
    $start.EnvironmentVariables['LUMATAPE_NATIVE_UI_TEST'] = '1'
    $start.EnvironmentVariables['LUMATAPE_TEST_LANGUAGE'] = 'en'
    $flags = @('--controlled','--seconds','8')
    if ($Exclusive) { $flags += '--exclusive' }
    if ($order -eq 'game-first') { $flags += '--untitled' }
    $app = $null
    $game = $null
    try {
        $steps = if ($order -eq 'app-first') { @('app','game') } else { @('game','app') }
        foreach ($step in $steps) {
            if ($step -eq 'game') {
                $game = Start-Process -FilePath $card -ArgumentList $flags -PassThru -NoNewWindow -RedirectStandardOutput $log -RedirectStandardError "$log.err"
                $null = $game.Handle
            } else {
                $app = [Diagnostics.Process]::Start($start)
                $null = $app.Handle
            }
            Start-Sleep -Milliseconds 1100
        }
        if (!$game.WaitForExit(20000)) { throw 'Test scene did not exit' }
        $details = Get-Content -LiteralPath $log -Raw
        Write-Host "$order exit=$($game.ExitCode)"
        Write-Host $details
        if ($app.HasExited) { throw 'Tray application closed unexpectedly' }
        if ($game.ExitCode -eq 77) {
            $unverified = $true
            if ($details -notmatch 'Remote DXGI') { Write-Warning 'DXGI test unavailable'; continue }
        } elseif ($game.ExitCode -ne 0) { throw 'Test scene failed' }
        if ($details -notmatch 'pixels enabled=1 channels_changed=[1-9]' -or
            $details -notmatch 'summary processed=[1-9]\d* bypassed=\d+ dxgi_windowed=1') {
            throw 'No processed pixels or no return to windowed mode'
        }
        if ($Exclusive -and $details -notmatch 'presented dxgi_fullscreen=1 controlled=1 .*hr=00000000') {
            throw 'Missing exclusive Present'
        }
        if ($order -eq 'game-first' -and $details -notmatch 'pixels enabled=0 channels_changed=0 ') {
            throw 'The scene was already filtered before launching the desktop application'
        }
        $cfg = Get-Content (Join-Path $profile 'LumaTape\config.json') -Raw -Encoding UTF8 | ConvertFrom-Json
        if (!$cfg.auto_window -or $cfg.target.window_title) { throw 'Automatic profile missing or window title persisted' }
    } finally {
        if ($game -and !$game.HasExited) { [void]$game.WaitForExit(12000) }
        if ($app -and !$app.HasExited) {
            & $probe -Bundle $root -HostProcessId $app.Id -MenuPath @('Quit') -Output (Join-Path $profile 'quit.json') | Out-Null
            if (!$app.WaitForExit(14000) -or $app.ExitCode -ne 0) { throw 'Tray shutdown failed' }
        }
    }
}
if ($unverified) { Write-Warning 'Physical exclusive presentation not verified'; exit 77 }
Write-Host 'PASS'
