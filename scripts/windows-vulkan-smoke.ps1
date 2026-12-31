param([Parameter(Mandatory=$true)][string]$Bundle,
      [ValidateSet('d3d9','d3d11')][string]$DxvkApi,
      [string]$DxvkX64,
      [string]$FullscreenPresentMon)
# Exercise only our own extracted preview, its native dialog and bundled card.
# No keystrokes. Only -FullscreenPresentMon requests fullscreen on a local monitor.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $Bundle).ProviderPath
$shell = Join-Path $root 'lumatape.exe'
$card = Join-Path $root 'tools\lumatape_vulkan_testcard.exe'
$probe = Join-Path $PSScriptRoot 'windows-tray-menu-smoke.ps1'
$build = Get-Content -LiteralPath (Join-Path $root 'BUILD-STATUS.json') -Raw -Encoding UTF8 | ConvertFrom-Json
if ($build.update_channel -ne 'unconfigured' -or !$build.vulkan_layer -or !$build.vulkan_testcard) {
    throw 'Use an offline preview ZIP with the Vulkan layer and test scene'
}
if (![Environment]::UserInteractive -or [Diagnostics.Process]::GetCurrentProcess().SessionId -eq 0) {
    throw 'An interactive Windows desktop is required'
}
if ($FullscreenPresentMon) {
    if (!$DxvkApi) { throw 'Fullscreen test requires -DxvkApi and -DxvkX64' }
    Add-Type -AssemblyName System.Windows.Forms
    if ([Windows.Forms.SystemInformation]::TerminalServerSession) {
        Write-Host 'UNAVAILABLE physical fullscreen cannot be verified remotely'
        exit 77
    }
    $FullscreenPresentMon = (Resolve-Path -LiteralPath $FullscreenPresentMon).ProviderPath
    $proof = Join-Path $PSScriptRoot 'windows-check-output.ps1'
    if (!(Test-Path -LiteralPath $proof -PathType Leaf)) { throw 'Missing ownership check' }
}
if (Get-Process -Name lumatape,lumatape-engine,lumatape_vulkan_testcard,lumatape_api_d3d9,lumatape_api_d3d11 -ErrorAction SilentlyContinue) {
    throw 'Close your running LumaTape before this test'
}
foreach ($file in @($shell,$card,$probe)) {
    if (!(Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing $file" }
}
Add-Type -AssemblyName UIAutomationClient,UIAutomationTypes
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class LumaVkCheck {
    [DllImport("user32.dll",CharSet=CharSet.Unicode)]
    static extern IntPtr GetPropW(IntPtr hwnd,string key);
    [DllImport("user32.dll")]
    static extern uint GetWindowThreadProcessId(IntPtr hwnd,out uint pid);
    [DllImport("user32.dll")] static extern IntPtr GetAncestor(IntPtr h, uint which);
    [DllImport("user32.dll")] static extern int GetDlgCtrlID(IntPtr h);
    [DllImport("user32.dll")] static extern bool PostMessageW(IntPtr hwnd,uint msg,UIntPtr wp,IntPtr lp);
    public static bool LaunchSelectedCard(int dlg, int button, uint pid) {
        uint owner;
        IntPtr b = new IntPtr(button), w = new IntPtr(dlg);
        return GetWindowThreadProcessId(b,out owner)!=0 && owner==pid && GetDlgCtrlID(b)==1 &&
            GetAncestor(b,2)==w && GetWindowThreadProcessId(w,out owner)!=0 && owner==pid &&
            PostMessageW(w,0x111,new UIntPtr(1),b);
    }
    public static bool Active(IntPtr hwnd,uint pid) {
        uint owner;
        if(GetWindowThreadProcessId(hwnd,out owner)==0 || owner!=pid) return false;
        long host=GetPropW(hwnd,"LumaTape.Vulkan.Host.v2").ToInt64();
        long result=GetPropW(hwnd,"LumaTape.Vulkan.Result.v2").ToInt64();
        return (uint)(host>>32)==pid && (result&255)==5 && (result&0x7fffff00)!=0 &&
            (uint)(Environment.TickCount-(int)(result>>32))<600;
    }
}
'@
$dir = Join-Path ([IO.Path]::GetTempPath()) ('LumaTape-vk-' + [Guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($dir)
$sceneName = 'lumatape_vulkan_testcard'
if ($DxvkApi) {
    # Only for our own synthetic scenes. No game paths, arbitrary EXEs or
    # system locations are accepted as destinations.
    if (!$DxvkX64 -or !$build.api_testcard) { throw 'Supply the DXVK 3.2.1 x64 directory and an API card bundle' }
    $src = Join-Path $root 'tools\lumatape_api_testcard.exe'
    $api = $DxvkApi.ToLowerInvariant()
    $sceneName = "lumatape_api_$api"
    if ($FullscreenPresentMon) { $sceneName += '_fullscreen' }
    $card = Join-Path $dir "$sceneName.exe"
    [IO.File]::Copy($src,$card)
    $expected = @{
        'd3d9.dll'='4dfa75535232d7197e20d03a04e4929883d0c8090338cd3d6a9d611d9bedb3db'
        'd3d11.dll'='6ddc278ea2cab3bc86ccbc82d3d71f38a8c9acc5f5068e3cce8b5ec0f7db761a'
        'dxgi.dll'='eeada6e931a810333c8888dc7eea7195c7ed735ec8f7cebbbbb9ff6eac26e401'
    }
    $libs = @("$api.dll")
    if ($api -eq 'd3d11') { $libs += 'dxgi.dll' }
    foreach ($lib in $libs) {
        $dest = Join-Path $dir $lib
        [IO.File]::Copy((Join-Path $DxvkX64 $lib),$dest)
        if ((Get-FileHash -LiteralPath $dest).Hash -ne $expected[$lib]) { throw 'Unexpected DXVK build' }
    }
}
$start = [Diagnostics.ProcessStartInfo]::new($shell)
$start.UseShellExecute = $false
$start.WorkingDirectory = $root
$start.EnvironmentVariables['APPDATA'] = $dir
$start.EnvironmentVariables['LOCALAPPDATA'] = $dir
$start.EnvironmentVariables['WEBVIEW2_USER_DATA_FOLDER'] = Join-Path $dir 'WebView'
$start.EnvironmentVariables['LUMATAPE_NATIVE_UI_TEST'] = '1'
$start.EnvironmentVariables['LUMATAPE_TEST_LANGUAGE'] = 'en'
if ($DxvkApi) {
    foreach ($key in @('DXVK_CONFIG','DXVK_CONFIG_FILE','DXVK_LOG_PATH')) {
        $start.EnvironmentVariables.Remove($key)
    }
    $start.EnvironmentVariables['DXVK_LOG_LEVEL'] = 'info'
}
$app = [Diagnostics.Process]::Start($start)
$null = $app.Handle
$game = $null
function Menu([string[]]$label, [string]$log) {
    if ($app.HasExited -or $app.Path -ne $shell) { throw 'Preview closed or changed' }
    & $probe -Bundle $root -HostProcessId $app.Id -MenuPath @($label) -Output (Join-Path $dir $log) | Out-Null
}
function Dialog {
    $id = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::ProcessIdProperty,$app.Id)
    $windows = [Windows.Automation.AutomationElement]::RootElement.FindAll([Windows.Automation.TreeScope]::Children,$id)
    foreach ($w in $windows) {
        if ($w.Current.ClassName -eq '#32770' -and $w.Current.Name -like 'Choose a trusted offline game*') { return $w }
    }
}
try {
    Start-Sleep -Milliseconds 2000
    Menu @('Tools',('Launch with Vulkan'+[char]0x2026)) 'launch.json'
    for ($i=0; $i -lt 35; ++$i) {
        Start-Sleep -Milliseconds 160
        $picker = Dialog
        if ($picker) { break }
    }
    if (!$picker) { throw 'Native game picker did not open' }
    $scope = [Windows.Automation.TreeScope]::Descendants
    $edit = $null
    $button = $null
    for ($i=0; $i -lt 12; ++$i) {
        $controls = $picker.FindAll($scope,[Windows.Automation.Condition]::TrueCondition)
        foreach ($c in $controls) {
            if ($c.Current.ClassName -eq 'Edit' -and $c.Current.AutomationId -eq '1148') { $edit = $c }
            if ($c.Current.ClassName -eq 'Button' -and $c.Current.AutomationId -eq '1') { $button = $c }
        }
        if ($edit -and $button) { break }
        Start-Sleep -Milliseconds 180
    }
    if (!$edit -or !$button -or ($button.Current.Name -replace '&','') -ne 'Launch') { throw 'Unexpected picker controls' }
    $value = $edit.GetCurrentPattern([Windows.Automation.ValuePattern]::Pattern)
    $value.SetValue($card)
    if ($app.HasExited -or $value.Current.Value -ne $card -or $button.Current.ProcessId -ne $app.Id) { throw 'Wrong game or dialog' }
    if (![LumaVkCheck]::LaunchSelectedCard($picker.Current.NativeWindowHandle,$button.Current.NativeWindowHandle,$app.Id)) {
        throw 'The preview picker changed'
    }
    $count = 0
    $recorder = $null
    $ticks = [Diagnostics.Stopwatch]::Frequency
    $last = 0
    for ($i=0; $i -lt 55; ++$i) {
        Start-Sleep -Milliseconds 150
        if (!$game) {
            $game = Get-Process -Name $sceneName -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $card -and $_.SessionId -eq $app.SessionId }
            if (!$game) { continue }
            $null = $game.Handle
            Write-Host "Selected bundled scene PID $($game.Id)"
        }
        $game.Refresh()
        if ([LumaVkCheck]::Active($game.MainWindowHandle,$game.Id)) {
            ++$count
            if ($FullscreenPresentMon -and $count -eq 1) {
                $csv = Join-Path $dir 'presentation.csv'
                $session = 'LumaTape-' + [Guid]::NewGuid().ToString('N')
                $rec = [Diagnostics.ProcessStartInfo]::new($FullscreenPresentMon)
                $rec.UseShellExecute = $false
                $rec.CreateNoWindow = $true
                $rec.WorkingDirectory = $dir
                $rec.Arguments = "--process_id $($game.Id) --qpc_time --exclude_dropped --timed 3 --terminate_after_timed --no_track_input --no_console_stats --session_name $session --output_file presentation.csv"
                $begin = [Diagnostics.Stopwatch]::GetTimestamp()
                $recorder = [Diagnostics.Process]::Start($rec)
            }
            $now = [Diagnostics.Stopwatch]::GetTimestamp()
            if ($FullscreenPresentMon -and $last -gt 0 -and $now-$last -gt $ticks*0.6) {
                throw 'Gap in presentation observations'
            }
            $last = $now
        } elseif ($FullscreenPresentMon -and $count) { throw 'Lost direct presentation' }
        if ($count -ge 5 -and (!$FullscreenPresentMon -or $recorder.HasExited)) { break }
    }
    if ($count -lt 5) { throw 'No confirmed Vulkan presentation from the selected game' }
    Write-Host "Verified $count live samples"
    if ($FullscreenPresentMon) {
        if (!$recorder.HasExited -or $recorder.ExitCode -ne 0) { throw 'PresentMon did not finish normally' }
        & $proof -Csv $csv -SceneId $game.Id -BeginQpc $begin -EndQpc $last
        # A true fullscreen window must retain focus throughout its test.
        if (!$game.WaitForExit(16000) -or $game.ExitCode -ne 0) { throw 'Scene did not restore windowed mode' }
    }
    Menu 'Quit' 'quit.json'
    if (!$app.WaitForExit(6000) -or $app.ExitCode -ne 0) { throw 'Tray failed to exit' }
    Start-Sleep -Milliseconds 800
    $game.Refresh()
    if (!$FullscreenPresentMon -and ($game.HasExited -or [LumaVkCheck]::Active($game.MainWindowHandle,$game.Id))) { throw 'Unexpected game exit or live effect after quit' }
    if (!$game.WaitForExit(16000) -or $game.ExitCode -ne 0) { throw 'Game failed to exit normally' }
    if ($DxvkApi) {
        # DXGI initializes the Vulkan instance for D3D11 and logs the
        # settings before the D3D11 device is created.
        $logger = if ($api -eq 'd3d11') { 'dxgi' } else { 'd3d9' }
        $log = Get-Content -LiteralPath (Join-Path $dir ("${sceneName}_${logger}.log")) -Raw
        if ($log -notmatch 'DXVK: 3\.2\.1' -or $log -notmatch 'dxvk\.allowFse\s*=\s*True') {
            throw 'DXVK did not acknowledge the launch options'
        }
        Write-Host "PASS $api via DXVK 3.2.1 with allowFse. Fullscreen test: $([bool]$FullscreenPresentMon)"
    }
    Write-Host 'PASS native Vulkan launcher and playback'
} finally {
    if ($FullscreenPresentMon -and $game -and !$game.HasExited) {
        # Do not bring up a menu over a game still trying to restore its display.
        [void]$game.WaitForExit(16000)
    }
    if (!$app.HasExited) {
        $dialog = Dialog
        if ($dialog) { $dialog.GetCurrentPattern([Windows.Automation.WindowPattern]::Pattern).Close() }
        Menu 'Quit' 'cleanup.json'
        [void]$app.WaitForExit(10000)
    }
}
