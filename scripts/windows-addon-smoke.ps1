param(
    [Parameter(Mandatory=$true)][string]$Bundle,
    [Parameter(Mandatory=$true)][string]$D3D9Scene,
    [Parameter(Mandatory=$true)][string]$D3D11Scene,
    [string]$FullscreenPresentMon
)
# Preconfigure ReShade only for copies of the bundled graphics test card.
# This test never installs a runtime, modifies games or enables Windows capture.
$ErrorActionPreference = 'Stop'
if (![Environment]::UserInteractive -or ![Environment]::Is64BitProcess -or
    [Diagnostics.Process]::GetCurrentProcess().SessionId -eq 0) { throw 'Use an interactive x64 desktop' }
if ($FullscreenPresentMon) {
    Add-Type -AssemblyName System.Windows.Forms
    if ([Windows.Forms.SystemInformation]::TerminalServerSession) {
        Write-Host 'UNAVAILABLE physical fullscreen cannot be verified remotely'
        exit 77
    }
    $FullscreenPresentMon = (Resolve-Path -LiteralPath $FullscreenPresentMon).ProviderPath
    $proof = Join-Path $PSScriptRoot 'windows-check-output.ps1'
    if (!(Test-Path -LiteralPath $proof -PathType Leaf)) { throw 'Missing output check' }
}
if (Get-Process -Name lumatape,lumatape-engine,lumatape_api_testcard -ErrorAction SilentlyContinue) {
    throw 'Close your running LumaTape and test scenes first'
}
$root = (Resolve-Path -LiteralPath $Bundle).ProviderPath
$build = Get-Content -LiteralPath "$root\BUILD-STATUS.json" -Raw -Encoding UTF8 | ConvertFrom-Json
if ($build.update_channel -ne 'unconfigured' -or !$build.reshade_addon -or !$build.api_testcard) {
    throw 'Use an offline preview ZIP with the add-on and API test card'
}
$tray = Join-Path $PSScriptRoot 'windows-tray-menu-smoke.ps1'
if (!(Test-Path -LiteralPath $tray -PathType Leaf)) { throw 'Missing tray test' }
$card = 'lumatape_api_testcard.exe'
$addon = 'LumaTape.addon64'
foreach ($dir in @($D3D9Scene,$D3D11Scene)) {
    if ((Get-FileHash -LiteralPath "$dir\$card").Hash -ne (Get-FileHash -LiteralPath "$root\tools\$card").Hash -or
        (Get-FileHash -LiteralPath "$dir\$addon").Hash -ne (Get-FileHash -LiteralPath "$root\add-ons\$addon").Hash) {
        throw 'Test scene or add-on differs from ZIP'
    }
}
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class LumaAddonCheck {
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr w, out uint pid);
    [DllImport("user32.dll",CharSet=CharSet.Unicode,ExactSpelling=true)]
    static extern IntPtr GetPropW(IntPtr w, string key);
    public static bool Match(IntPtr w, uint pid, string api, int status) {
        uint owner;
        if (w == IntPtr.Zero || GetForegroundWindow()!=w ||
            GetWindowThreadProcessId(w,out owner)==0 || owner!=pid) return false;
        string key="LumaTape."+api.ToUpperInvariant()+".";
        long host=GetPropW(w,key+"Host.v2").ToInt64();
        long result=GetPropW(w,key+"Result.v2").ToInt64();
        if (status==0) return host==0 && result==0;
        return (uint)(host>>32)==pid && (result&255)==status && (result&0x7fffff00)!=0 &&
               (uint)(Environment.TickCount-(int)(result>>32))<600;
    }
}
'@
$work = Join-Path ([IO.Path]::GetTempPath()) ('LumaTape-addon-' + [Guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($work)
Write-Host "Evidence $work"
$log = Join-Path $work 'LumaTape\lumatape.log'
function Start-Info($path) {
    $info = [Diagnostics.ProcessStartInfo]::new($path)
    $info.WorkingDirectory = Split-Path -Parent $path
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.EnvironmentVariables['APPDATA'] = $work
    $info.EnvironmentVariables['LOCALAPPDATA'] = $work
    $info.EnvironmentVariables['WEBVIEW2_USER_DATA_FOLDER'] = Join-Path $work 'WebView'
    return $info
}
function Test-Scene($dir, $api, $status, $mode) {
    $scenePath = (Resolve-Path -LiteralPath "$dir\$card").ProviderPath
    $run = Start-Info $scenePath
    $run.Arguments = "--api $api --probe --seconds 6"
    if ($mode -eq 'borderless') { $run.Arguments += ' --borderless' }
    if ($mode -eq 'fullscreen') { $run.Arguments = "--api $api --fullscreen --seconds 14" }
    $run.RedirectStandardOutput = $true
    $run.RedirectStandardError = $true
    $game = [Diagnostics.Process]::Start($run)
    $output = $game.StandardOutput.ReadToEndAsync()
    $errors = $game.StandardError.ReadToEndAsync()
    $last = 0
    $count = 0
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $recorder = $null
    try {
        while (!$game.WaitForExit(90)) {
            if ($app.HasExited -or $engine.HasExited -or $timer.Elapsed.TotalSeconds -gt 30) { throw 'Controller lost or timeout' }
            $game.Refresh()
            # The process can finish between WaitForExit and the handle query.
            # Check its exit code and probes below even when the HWND is gone.
            $hwnd = $game.MainWindowHandle
            if ($null -eq $hwnd) {
                if ($game.HasExited) { break }
                throw 'Cannot query the test window'
            }
            $now = [Diagnostics.Stopwatch]::GetTimestamp()
            if (![LumaAddonCheck]::Match($hwnd,$game.Id,$api,$status)) {
                if ($recorder -and !$recorder.HasExited) { throw 'Lost direct fullscreen during recording' }
                continue
            }
            if ($count -eq 0) {
                if ($game.Path -ne $scenePath) { throw 'Unexpected scene' }
                $loaded = @($game.Modules | Where-Object { $_.FileName -eq (Join-Path $run.WorkingDirectory $addon) })
                if ($loaded.Count -ne [int]($status -ne 0)) { throw 'Unexpected add-on modules' }
                if (!($game.Modules | Where-Object { $_.FileName -eq (Join-Path ([Environment]::SystemDirectory) "$api.dll") })) {
                    throw "Missing system $api"
                }
                if ($mode -eq 'fullscreen') {
                    $csv = Join-Path $work "$api.csv"
                    $session = 'LumaTape-' + [Guid]::NewGuid().ToString('N')
                    $info = Start-Info $FullscreenPresentMon
                    $info.WorkingDirectory = $work
                    $info.Arguments = "--process_id $($game.Id) --qpc_time --exclude_dropped --timed 3 --terminate_after_timed --no_track_input --no_console_stats --session_name $session --output_file $api.csv"
                    $begin = $now
                    $recorder = [Diagnostics.Process]::Start($info)
                }
            }
            if ($recorder -and !$recorder.HasExited -and $last -gt 0 -and
                    $now-$last -gt [Diagnostics.Stopwatch]::Frequency*0.6) { throw 'Gap in fullscreen evidence' }
            ++$count
            $last = $now
        }
        $output.Result | Set-Content -LiteralPath "$work\$api-$mode.log" -Encoding UTF8
        if ($game.ExitCode -ne 0 -or $count -lt 12 -or $output.Result -notmatch 'PASS presentation') {
            throw "$api $mode failed ($($game.ExitCode), $count samples) $($errors.Result) $($output.Result)"
        }
        if ($mode -eq 'fullscreen') {
            if (!$recorder -or !$recorder.HasExited -or $recorder.ExitCode -ne 0) { throw 'PresentMon failed' }
            & $proof -Csv $csv -SceneId $game.Id -BeginQpc $begin -EndQpc $last
        } else {
            $grains = [regex]::Matches($output.Result,'status=valid grain=([0-9.]+)') | ForEach-Object {
                [double]::Parse($_.Groups[1].Value,[Globalization.CultureInfo]::InvariantCulture)
            }
            if (@($grains).Count -lt 3 -or ($status -eq 0 -and ($grains | Measure-Object -Maximum).Maximum -ne 0) -or
                ($status -and @($grains | Where-Object { $_ -gt 1 }).Count -lt 3)) {
                throw "Unexpected pixel probes $api $mode $grains"
            }
            Write-Host "grain $grains"
        }
        $engine.Refresh()
        if ($engine.Modules.ModuleName -contains 'lumatape_capture.dll') { throw 'Capture DLL loaded' }
        Write-Host "PASS $api $mode status=$status samples=$count"
    } finally {
        if (!$game.HasExited) { [void]$game.CloseMainWindow(); [void]$game.WaitForExit(16000) }
        if ($recorder -and !$recorder.HasExited) { [void]$recorder.WaitForExit(5000) }
    }
}
$app = $null
$engine = $null
try {
    $start = Start-Info "$root\lumatape.exe"
    # Keep the native Quit command deterministic on non-English hosts.
    $start.EnvironmentVariables['LUMATAPE_NATIVE_UI_TEST'] = '1'
    $start.EnvironmentVariables['LUMATAPE_TEST_LANGUAGE'] = 'en'
    $app = [Diagnostics.Process]::Start($start)
    $deadline = [DateTime]::UtcNow.AddSeconds(15)
    while (!(Test-Path -LiteralPath $log) -or !(Select-String -LiteralPath $log -SimpleMatch '"event":"startup"' -Quiet)) {
        if ($app.HasExited -or [DateTime]::UtcNow -gt $deadline) { throw 'No fresh controller' }
        Start-Sleep -Milliseconds 150
    }
    $children = @(Get-CimInstance Win32_Process -Filter "Name='lumatape-engine.exe' AND ParentProcessId=$($app.Id)")
    if ($children.Count -ne 1 -or $children[0].ExecutablePath -ne "$root\engine\lumatape-engine.exe") { throw 'Wrong engine' }
    $engine = Get-Process -Id $children[0].ProcessId
    $null = $engine.Handle
    Test-Scene "$root\tools" d3d11 0 plain
    Test-Scene $D3D9Scene d3d9 9 windowed
    Test-Scene $D3D11Scene d3d11 1 borderless
    if ($FullscreenPresentMon) {
        Test-Scene $D3D9Scene d3d9 10 fullscreen
        Test-Scene $D3D11Scene d3d11 2 fullscreen
    }
    Test-Scene "$root\tools" d3d9 0 plain
    $events = @(Get-Content -LiteralPath $log -Encoding UTF8 | ForEach-Object { $_ | ConvertFrom-Json })
    $boots = @($events | Where-Object { $_.event -eq 'startup' })
    if ($boots.Count -ne 1 -or $boots[0].data.capture_transfer -ne 'direct' -or
        ($events | Where-Object { $_.event -in @('capture_opened','gpu_prerequisites','frame_metrics','direct_host_rejected') })) {
        throw 'Unexpected processing mode, restart, or rejected host'
    }
} finally {
    if ($app -and !$app.HasExited) {
        & $tray -Bundle $root -HostProcessId $app.Id -MenuPath @('Quit') -Output (Join-Path $work 'quit.json') | Out-Null
        if (!$app.WaitForExit(14000) -or $app.ExitCode -ne 0 -or ($engine -and !$engine.WaitForExit(5000))) { throw 'Tray shutdown failed' }
        Write-Host 'PASS desktop shutdown'
    }
}
