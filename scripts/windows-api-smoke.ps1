[CmdletBinding(DefaultParameterSetName='Automatic')]
param(
    [Parameter(Mandatory=$true)][string]$Bundle,
    [Parameter(Mandatory=$true, ParameterSetName='Automatic')]
    [ValidateSet('d3d9', 'd3d11', 'd3d12', 'opengl', 'vulkan')][string]$Api,
    [Parameter(ParameterSetName='Automatic')][string]$Card,
    [Parameter(Mandatory=$true, ParameterSetName='Sequence')][switch]$Sequence,
    [Parameter(Mandatory=$true, ParameterSetName='Desktop')][switch]$Desktop,
    [Parameter(ParameterSetName='Sequence')][switch]$Promote,
    [Parameter(ParameterSetName='Automatic')]
    [Parameter(ParameterSetName='Layer')][switch]$Borderless,
    [Parameter(Mandatory=$true, ParameterSetName='Fallback')][switch]$D3D12Fallback,
    [Parameter(Mandatory=$true, ParameterSetName='Direct')]
    [ValidateSet('d3d11','d3d12')][string]$Direct,
    [Parameter(Mandatory=$true, ParameterSetName='Addon')]
    [ValidateSet('d3d9','d3d11','opengl')][string]$Addon,
    [Parameter(Mandatory=$true, ParameterSetName='Addon')][string]$AddonScene,
    [Parameter(Mandatory=$true, ParameterSetName='Layer')][switch]$VulkanLayer,
    [Parameter(ParameterSetName='Layer')][switch]$Srgb,
    [Parameter(ParameterSetName='Layer')]
    [Parameter(ParameterSetName='Addon')]
    [Parameter(ParameterSetName='Direct')][switch]$ControllerLoss
)
# -Api, -Sequence and -Desktop explicitly opt an isolated test profile into
# Windows capture. The default application profile uses Direct only.
# -D3D12Fallback must wait for the replacement host without ever starting WGC.
# -Sequence keeps one engine alive across three native Direct3D processes.
# -Sequence -Promote also raises only our own borderless D3D11 test window.
# -Desktop runs the same three games with the actual Tauri app. Only the
# final Quit goes through the tray. No controller protocol or manual setup.
# windows-vulkan-pixels.ps1 selects the separate explicit layer test.
# Isolated end-to-end test. ControllerLoss terminates only the fresh
# test controller. Neither the system nor an installed app is reconfigured.
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path -LiteralPath $Bundle).ProviderPath
$work = Join-Path ([IO.Path]::GetTempPath()) ('LumaTape-signal-' + [Guid]::NewGuid().ToString('N'))
if (![Environment]::UserInteractive -or [Diagnostics.Process]::GetCurrentProcess().SessionId -eq 0) {
    throw 'An interactive Windows desktop is required'
}
$busyNames = @('lumatape','lumatape-engine','lumatape_api_testcard','lumatape_vulkan_testcard',
               'lumatape_d3d11_testcard','lumatape_d3d12_testcard')
if (Get-Process -Name $busyNames -ErrorAction SilentlyContinue) {
    throw 'Close your running LumaTape before this test'
}
[void][IO.Directory]::CreateDirectory($work)
Write-Host "Evidence $work"
$exe = Join-Path $root 'engine\lumatape-engine.exe'
$expected = @('full-gpu', 'full-compatibility')
if ($Addon) {
    $Api = $Addon.ToLowerInvariant()
    $expected = @($Api)
    $Card = (Resolve-Path -LiteralPath "$AddonScene\lumatape_api_testcard.exe").ProviderPath
    if ((Get-FileHash -LiteralPath $Card).Hash -ne (Get-FileHash -LiteralPath "$root\tools\lumatape_api_testcard.exe").Hash -or
        (Get-FileHash -LiteralPath "$AddonScene\LumaTape.addon64").Hash -ne (Get-FileHash -LiteralPath "$root\add-ons\LumaTape.addon64").Hash) {
        throw 'Use an isolated copy of the bundled graphics scene and add-on'
    }
} elseif ($Direct) {
    $Direct = $Direct.ToLowerInvariant()
    $expected = @($Direct)
    $Card = Join-Path $root "tools\lumatape_${Direct}_testcard.exe"
} elseif ($D3D12Fallback) {
    $Card = Join-Path $root 'tools\lumatape_d3d12_testcard.exe'
} elseif ($VulkanLayer -or $Api -eq 'vulkan') {
    $Card = Join-Path $root 'tools\lumatape_vulkan_testcard.exe'
} elseif ($Card) {
    $Card = (Resolve-Path -LiteralPath $Card).ProviderPath
} else {
    $Card = Join-Path $root 'tools\lumatape_api_testcard.exe'
}
$required = @($exe, $Card)
if ($Desktop) {
    $probe = Join-Path $PSScriptRoot 'windows-tray-menu-smoke.ps1'
    $required += @("$root\lumatape.exe",$probe)
    $build = Get-Content -LiteralPath "$root\BUILD-STATUS.json" -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($build.update_channel -ne 'unconfigured') { throw 'Use an offline preview ZIP' }
}
if ($VulkanLayer) {
    $expected = @('vulkan')
    $required += @("$root\engine\vulkan\VkLayer_lumatape.json","$root\engine\vulkan\lumatape_vulkan.dll")
}
foreach ($file in $required) {
    if (!(Test-Path -LiteralPath $file -PathType Leaf)) { throw "Missing $file" }
}
$testProfile = Join-Path $work 'LumaTape\config.json'
$useCapture = $PSCmdlet.ParameterSetName -in @('Automatic', 'Sequence', 'Desktop')
if ($useCapture) {
    [void][IO.Directory]::CreateDirectory((Split-Path -Parent $testProfile))
    $preferences = @{
        version = 1; mode = 'full'; enabled = $false; auto_window = $true
        preset = 'VHS Tape'; target = @{kind = 'window'}
        capture = @{transfer = 'auto'; allow_window_capture = $true}
        hotkeys = @{toggle = 'Ctrl+Shift+9'; emergency = 'Ctrl+Shift+0'}
    }
    [IO.File]::WriteAllText($testProfile, ($preferences | ConvertTo-Json -Depth 4), [Text.UTF8Encoding]::new($false))
}
if ($Sequence -or $Desktop) {
    if (![Environment]::Is64BitProcess) { throw 'Use 64-bit PowerShell with the x64 test card' }
    Add-Type @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class LumaSequence {
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern IntPtr GetWindow(IntPtr w, uint cmd);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr w);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr w, out uint pid);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr w, StringBuilder s, int n);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr w, StringBuilder s, int n);
    [DllImport("user32.dll",SetLastError=true)] static extern bool SetWindowPos(IntPtr w,IntPtr after,int x,int y,int width,int height,uint flags);
    static bool Matches(IntPtr window, uint pid, string cls, string name) {
        uint owner;
        if (GetWindowThreadProcessId(window, out owner)==0 || owner!=pid || !IsWindowVisible(window)) return false;
        var s = new StringBuilder(128);
        return GetClassName(window,s,s.Capacity)>0 && s.ToString()==cls &&
               GetWindowText(window,s,s.Capacity)>0 && s.ToString()==name;
    }
    static void CheckScene(IntPtr window, uint pid) {
        if (GetForegroundWindow()!=window || !Matches(window,pid,"GraphicsSceneWindow","Graphics test card"))
            throw new InvalidOperationException("The selected foreground scene changed");
    }
    public static bool Above(IntPtr scene, uint pid, uint engine) {
        CheckScene(scene,pid);
        IntPtr current=scene;
        for (int n=0; n<1024; ++n) {
            current=GetWindow(current,3); // GW_HWNDPREV
            if (current==IntPtr.Zero) return false;
            if (Matches(current,engine,"GLFW30","LumaTape overlay")) return true;
        }
        throw new InvalidOperationException("Unstable Z order");
    }
    public static void Promote(IntPtr scene, uint pid) {
        CheckScene(scene,pid);
        // HWND_TOPMOST, SWP_NOSIZE | SWP_NOMOVE | SWP_NOACTIVATE.
        if (!SetWindowPos(scene,new IntPtr(-1),0,0,0,0,0x13))
            throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
        CheckScene(scene,pid);
    }
}
'@
}

$start=New-Object Diagnostics.ProcessStartInfo
$start.UseShellExecute=$false
$start.CreateNoWindow=$true
$start.EnvironmentVariables['APPDATA']=$work
$start.EnvironmentVariables['LOCALAPPDATA']=$work
$start.EnvironmentVariables['GORACE']='halt_on_error=1'
$game=$null
$app=$null
if ($Desktop) {
    $start.FileName = "$root\lumatape.exe"
    $start.WorkingDirectory = $root
    $start.EnvironmentVariables['WEBVIEW2_USER_DATA_FOLDER'] = Join-Path $work 'WebView'
    $start.EnvironmentVariables['LUMATAPE_NATIVE_UI_TEST'] = '1'
    $start.EnvironmentVariables['LUMATAPE_TEST_LANGUAGE'] = 'en'
    $log = Join-Path $work 'LumaTape\lumatape.log'
} else {
    $start.FileName=$exe
    $start.Arguments="--control-stdio --headless-settings --controller-pid $PID"
    $start.RedirectStandardOutput=$true
    $start.RedirectStandardInput=$true
    $start.RedirectStandardError=$true
    $start.StandardOutputEncoding=[Text.Encoding]::UTF8
    $originalEncoding = [Console]::InputEncoding
    try {
        [Console]::InputEncoding = [Text.UTF8Encoding]::new($false)
        $p=[Diagnostics.Process]::Start($start)
    } finally {
        [Console]::InputEncoding = $originalEncoding
    }
    $err=$p.StandardError.ReadToEndAsync()
    $p.StandardInput.WriteLine("")
}

function Test-BackBuffer {
 # WDA_EXCLUDEFROMCAPTURE keeps the overlay out of screen grabs. Verify
 # the same executable's rendered back buffer in an isolated CLI run.
 $game.Refresh()
 $title = if ($Api -eq 'vulkan') {'LumaTape Vulkan test card'} else {'Graphics test card'}
 if ($game.HasExited -or $game.MainWindowTitle -cne $title) {throw 'Test scene lost'}
 $cfg = $s.config
 if (!$cfg.enabled -or $cfg.preset -ne 'VHS Tape') {throw 'Unexpected auto profile'}
 $cfg.auto_window = $false
 $cfg.target.window_title = $title
 $cfg.mode = 'full'
 [IO.File]::WriteAllText((Join-Path $work 'probe.json'),($cfg | ConvertTo-Json -Depth 20),[Text.UTF8Encoding]::new($false))
 $cmd = [Diagnostics.ProcessStartInfo]::new($exe)
 $cmd.Arguments = '--config probe.json --frames 12 --snapshot-after-frames 4 --snapshot signal.png'
 $cmd.UseShellExecute = $false
 $cmd.WorkingDirectory = $work
 $cmd.EnvironmentVariables['APPDATA'] = $work
 $cmd.EnvironmentVariables['LOCALAPPDATA'] = $work
 $child = [Diagnostics.Process]::Start($cmd)
 try {
    if (!$child.WaitForExit(5500) -or $child.ExitCode -ne 0 -or $game.HasExited) {throw 'No Full back buffer from the scene'}
 } finally {
    if (!$child.HasExited -and $child.Path -eq $exe) {$child.Kill(); [void]$child.WaitForExit(3000)}
 }
 Add-Type -AssemblyName System.Drawing
 $bmp = [Drawing.Bitmap]::new((Join-Path $work 'signal.png'))
 try {
    $cx = [math]::Floor($bmp.Width/2)
    $cy = [math]::Floor($bmp.Height/2)
    $delta = 0
    $count = 0
    $good = 0
    foreach ($offset in @(-80,32)) {
        for ($y=$cy-8; $y -lt $cy+8; $y++) {
            $a = $bmp.GetPixel($cx+$offset,$y)
            for ($x=1; $x -lt 48; $x++) {
                $b = $bmp.GetPixel($cx+$offset+$x,$y)
                if ($offset -lt 0) {
                    if ($b.G -gt $b.R+45 -and $b.B -gt $b.R+45) { $good++ }
                } elseif ($b.R -gt $b.G+35 -and $b.G -gt $b.B+20) { $good++ }
                $delta += [Math]::Abs($a.R-$b.R)+[Math]::Abs($a.G-$b.G)+[Math]::Abs($a.B-$b.B)
                $count++
                $a = $b
            }
        }
    }
    $grain = $delta/($count*3)
    Write-Host "back buffer $($bmp.Width)x$($bmp.Height) grain=$grain color_matches=$good/$count"
    if ($good -lt 0.9*$count -or $grain -lt 1) {throw 'Missing patches or VHS grain'}
 } finally {
    $bmp.Dispose()
 }
}
function Send($kind,$data=@{}){
 $id=([guid]::NewGuid().ToString())
 $msg=(@{v=1;id=$id;type=$kind;payload=$data}|ConvertTo-Json -Compress -Depth 20)
 $bytes=[Text.Encoding]::UTF8.GetBytes($msg+"`n")
 $p.StandardInput.BaseStream.Write($bytes,0,$bytes.Length)
 $p.StandardInput.BaseStream.Flush()
 while(1){
  $read=$p.StandardOutput.ReadLineAsync()
  if(!$read.Wait(10000)){throw "timeout $kind"}
  if(!$read.Result){throw "eof $kind"}
  $m=$read.Result|ConvertFrom-Json
  if($m.event -eq "protocol_error" -or $m.error){Write-Host $m.event $m.error.message $m.id}
  if($m.id -eq $id){
    if(!$m.ok){throw "failed $kind $($m.error.message)"}
    return $m.result
  }
 }
}
function ReadFrame($backend){
 $deadline=[DateTime]::UtcNow.AddSeconds(9)
 do {
  if ($game.HasExited) { throw "Scene exited before a processed frame (code $($game.ExitCode))" }
  $s=Send 'snapshot'
  $r=$s.runtime
  $status="phase=$($r.phase) backend=$($r.backend) auto=$($s.config.auto_window) enabled=$($r.enabled) active=$($r.effect_active) error=$($r.last_error)"
  if($status -ne $prev){Write-Host $status; $prev=$status}
  if($backend -contains $r.backend -and $r.enabled -and $r.effect_active -and $s.config.auto_window -and $s.source.pid -eq $game.Id) { return $s }
  Start-Sleep -Milliseconds 100
 } while([DateTime]::UtcNow -lt $deadline)
 throw "No frame via $backend"
}
function Test-NativeRuntime($apiName) {
    # Check our bundled scene's actual runtime. A translated test cannot
    # establish that normal system Direct3D works.
    $native = $false
    foreach ($m in $game.Modules) {
        if ($m.ModuleName -notin @("$apiName.dll","dxgi.dll")) { continue }
        if ($m.FileName -ne (Join-Path ([Environment]::SystemDirectory) $m.ModuleName)) {
            throw "Unexpected runtime for $apiName ($($m.ModuleName))"
        }
        if ($m.ModuleName -eq "$apiName.dll") { $native = $true }
    }
    if (!$native) { throw "System $apiName.dll not found" }
}
function Test-DesktopPresentation($apiName) {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $visibleSince = $null
    do {
        Start-Sleep -Milliseconds 100
        $game.Refresh()
        if ($app.HasExited -or $p.HasExited -or $game.HasExited) { throw "Process lost during $apiName" }
        $window = $game.MainWindowHandle
        if ($null -eq $visibleSince) {
            if ($timer.ElapsedMilliseconds -gt 5500) { throw "No overlay on $apiName" }
            if (!$window.ToInt64() -or !(Get-Content -LiteralPath $log | Select-Object -Skip $mark |
                    Select-String -Quiet -SimpleMatch '"event":"automatic_window_selected"')) { continue }
            if (![LumaSequence]::Above($window,$game.Id,$p.Id)) { continue }
            if ($game.Path -ne $Card) { throw 'Unexpected scene' }
            Test-NativeRuntime $apiName
            $visibleSince = $timer.ElapsedMilliseconds
        } elseif (!$window.ToInt64() -or ![LumaSequence]::Above($window,$game.Id,$p.Id)) {
            throw "Overlay disappeared on $apiName"
        }
    } while ($null -eq $visibleSince -or $timer.ElapsedMilliseconds-$visibleSince -lt 2400)
    Write-Host "desktop=$($app.Id) engine=$($p.Id) native=$apiName scene=$($game.Id) hwnd=$window above_ms=$visibleSince"
}
function Test-SequencePresentation($first, $apiName, $raise) {
    $game.Refresh()
    $window = $game.MainWindowHandle
    $created = $game.StartTime.ToFileTimeUtc().ToString()
    if ($game.Path -ne $Card -or !$window.ToInt64() -or
        $first.source.hwnd -ne ('0x{0:x}' -f $window.ToInt64()) -or $first.source.process_created -ne $created) {
        throw "Wrong process or window for $apiName"
    }
    Test-NativeRuntime $apiName
    if (![LumaSequence]::Above($window,$game.Id,$p.Id)) { throw "$apiName initially covered the effect" }
    $timer = [Diagnostics.Stopwatch]::StartNew()
    if ($raise) { [LumaSequence]::Promote($window,$game.Id) }
    $stableAt = $null
    $last = $first.runtime.frame_rates.last_fresh_frame_at
    $fresh = 0
    do {
        $above = [LumaSequence]::Above($window,$game.Id,$p.Id)
        if ($null -eq $stableAt) {
            if ($timer.ElapsedMilliseconds -gt 2000) { throw 'Overlay did not recover within two seconds' }
            if ($above) { $stableAt = $timer.ElapsedMilliseconds }
        } elseif (!$above) { throw "Overlay fell behind $apiName again" }
        $sample = Send 'snapshot'
        $r = $sample.runtime
        if ($game.HasExited -or !$sample.config.auto_window -or !$r.enabled -or $sample.source.id -ne $first.source.id -or
            ($above -and (!$r.effect_active -or !$r.surface_visible -or $r.backend -ne $first.runtime.backend))) {
            throw "Lost $apiName or its effect, phase=$($r.phase) backend=$($r.backend) pid=$($sample.source.pid)"
        }
        if (!$above -and ($r.surface_visible -or $r.effect_active) -and ![LumaSequence]::Above($window,$game.Id,$p.Id)) {
            throw 'Runtime reported a visible effect while the game covered it'
        }
        $stamp = $r.frame_rates.last_fresh_frame_at
        if ($above -and $stamp -and $stamp -ne $last) { $fresh++; $last = $stamp }
        Start-Sleep -Milliseconds 75
    } while ($null -eq $stableAt -or $timer.ElapsedMilliseconds-$stableAt -lt 1000)
    if ($fresh -lt 3 -or ![LumaSequence]::Above($window,$game.Id,$p.Id)) {
        throw "$apiName did not sustain visible output, fresh samples=$fresh"
    }
    Write-Host "engine=$($p.Id) native=$apiName scene=$($game.Id) hwnd=$window backend=$($r.backend) promoted=$raise above_ms=$stableAt fresh_samples=$fresh"
}
$geometryWindows = [Collections.Generic.List[object]]::new()
function Measure-Layout($requested,$observed) {
    # Stopwatch and the native test card both use Windows QPC. Count only
    # samples taken while this specific layout was already acknowledged.
    $begin = [Diagnostics.Stopwatch]::GetTimestamp()
    Start-Sleep -Milliseconds 940
    $end = [Diagnostics.Stopwatch]::GetTimestamp()
    $geometryWindows.Add(@{requested=$requested; observed=$observed; begin=$begin; end=$end})
}
function Test-LayoutPixels($output) {
    $probes = [regex]::Matches($output,'geometry qpc=(\d+) observed=(\w+)')
    if ($geometryWindows.Count -ne 6) { throw 'Incomplete geometry sequence' }
    foreach ($interval in $geometryWindows) {
        $seen = @($probes | Where-Object {
            $time = [long]$_.Groups[1].Value
            $time -ge $interval.begin -and $time -le $interval.end
        } | ForEach-Object { $_.Groups[2].Value })
        $matched = @($seen | Where-Object { $_ -eq $interval.observed }).Count
        $detail = "$Api layout=$($interval.requested) expected=$($interval.observed) samples=$($seen -join ',')"
        if ($matched -lt 2 -or $seen[-1] -ne $interval.observed) { throw "Pixel mismatch $detail" }
        Write-Host "PASS pixels $detail"
    }
}
function Test-Geometry {
    foreach ($scale in @('fit','crop','stretch')) {
        $s=Send 'snapshot'
        $draft=($s.config | ConvertTo-Json -Depth 20|ConvertFrom-Json)
        $draft.preset=$s.presets[0].name
        $draft.effects=$s.presets[0].effects
        $draft.screen.shape='flat'
        $draft.input_mode='keyboard-gamepad'
        $draft.aspect.source_dar=4.0 / 3.0
        $draft.aspect.scale=$scale
        $payload=@{config=$draft;source=$s.source;expected_config=$s.config;expected_emergency_sequence=$s.emergency_sequence}
        $null=Send 'apply' $payload
        Start-Sleep -Milliseconds 250
        $s=ReadFrame $expected
        if ($s.config.preset -ne $draft.preset -or $s.config.screen.shape -ne 'flat' -or
            $s.config.capture.transfer -ne 'direct' -or $s.config.capture.allow_window_capture -or
            $s.config.aspect.enabled -or $s.config.aspect.scale -ne $scale -or
            [double]$s.config.aspect.source_dar -ne [double]$draft.aspect.source_dar) { throw "Framing mismatch $scale" }
        # Stretch uses the entire source and the entire swap chain, just like
        # flat with the original proportions in this same-size fixture.
        $visible = if ($scale -eq 'stretch') { 'flat' } else { "${scale}43" }
        Measure-Layout "${scale}43" $visible
    }
}
function Test-Presets {
 foreach ($shape in @('flat','rounded','convex')){
    for($i=0;$i -lt 5;$i++){
        $s=Send 'snapshot'
        $draft=($s.config | ConvertTo-Json -Depth 20|ConvertFrom-Json)
        $draft.preset=$s.presets[$i].name
        $draft.effects=$s.presets[$i].effects
        $draft.screen.shape=$shape
        $payload=@{config=$draft;source=$s.source;expected_config=$s.config;expected_emergency_sequence=$s.emergency_sequence}
        $null=Send 'apply' $payload
        Start-Sleep -Milliseconds 250
        $s=ReadFrame $expected
        if ($s.config.preset -ne $draft.preset -or $s.config.screen.shape -ne $shape) { throw 'preset mismatch' }
        Write-Host "PASS $($draft.preset) $shape"
        if ($Addon -and $i -eq 0) { Measure-Layout $shape $shape }
        else { Start-Sleep -Milliseconds 940 }
    }
 }
}
try {
 if ($Desktop) {
    $app = [Diagnostics.Process]::Start($start)
    $null = $app.Handle
    $deadline = [DateTime]::UtcNow.AddSeconds(12)
    while (!(Test-Path -LiteralPath $log) -or !(Select-String -LiteralPath $log -SimpleMatch '"event":"startup"' -Quiet)) {
        if ($app.HasExited -or [DateTime]::UtcNow -gt $deadline) { throw 'Tauri did not start a fresh engine' }
        Start-Sleep -Milliseconds 150
    }
    $children = @(Get-CimInstance Win32_Process -Filter "Name='lumatape-engine.exe' AND ParentProcessId=$($app.Id)")
    if ($children.Count -ne 1 -or $children[0].ExecutablePath -ne $exe) { throw 'Unexpected desktop engine' }
    $p = Get-Process -Id $children[0].ProcessId
    $null = $p.Handle
 } else {
    $s=Send 'snapshot'
    if(!$s.config.auto_window){throw 'auto off'}
    if ($useCapture -and ($s.config.capture.allow_window_capture -ne $true -or $s.config.capture.transfer -ne 'auto')) {
        throw 'Test profile did not enable Windows capture'
    }
 }
 $launch = [Diagnostics.ProcessStartInfo]::new($Card)
 $launch.UseShellExecute = $false
 $launch.CreateNoWindow = $true
 $launch.RedirectStandardOutput = $true
 $launch.RedirectStandardError = $true
 $launch.WorkingDirectory = Split-Path $Card
 if ($Sequence -or $Desktop) {
    # No settings changes or input until all ordinary processes have exited.
    # Same title each time, so a stale match by name must never pass.
    foreach ($apiName in @('d3d9','d3d11','d3d12')) {
        $mode = if ($apiName -eq 'd3d11') { 'borderless' } else { 'windowed' }
        $launch.Arguments = "--api $apiName --seconds 9 --probe"
        if ($mode -eq 'borderless') { $launch.Arguments += ' --borderless' }
        if ($Desktop) { $mark = @(Get-Content -LiteralPath $log).Count }
        $game = [Diagnostics.Process]::Start($launch)
        $null = $game.Handle
        $pixels = $game.StandardOutput.ReadToEndAsync()
        $errors = $game.StandardError.ReadToEndAsync()
        if ($Desktop) {
            Test-DesktopPresentation $apiName
        } else {
            $first = ReadFrame $expected
            Test-SequencePresentation $first $apiName ($Promote -and $mode -eq 'borderless')
        }
        if (!$game.WaitForExit(12000) -or $game.ExitCode -ne 0) { throw "Failed $apiName scene" }
        Set-Content -LiteralPath (Join-Path $work "$apiName.log") -Value $pixels.Result -Encoding UTF8
        if ($pixels.Result -notmatch "(?m)^api=$apiName mode=$mode\s" -or
            $pixels.Result -notmatch 'summary presented=[1-9]\d* generations=1 valid_probes=[1-9]') {
            throw "Unconfirmed $apiName $mode presentation"
        }
        if ($Desktop) {
            $events = @(Get-Content -LiteralPath $log -Encoding UTF8 | Select-Object -Skip $mark | ForEach-Object { $_ | ConvertFrom-Json })
            $frames = @($events | Where-Object { $_.event -eq 'frame_metrics' -and $_.data.mode -eq 'full' -and
                         $_.data.ready -and $_.data.source_serial -gt 0 -and "full-$($_.data.capture_transfer)" -in $expected })
            $serials = @($frames | ForEach-Object { $_.data.source_serial } | Sort-Object -Unique)
            if ('automatic_window_selected' -notin $events.event -or
                !($events | Where-Object { $_.event -eq 'state_changed' -and $_.data.phase -eq 'active' }) -or
                $serials.Count -lt 3 -or $app.HasExited -or $p.HasExited) { throw "No sustained automatic capture for $apiName" }
            Write-Host "session=$($frames[0].session_id) transfer=$($frames[0].data.capture_transfer) serials=$serials"
        }
        Write-Host "PASS $apiName $mode"
    }
    if ($Desktop) {
        $sessions = @(Get-Content -LiteralPath $log -Encoding UTF8 | ForEach-Object { ($_ | ConvertFrom-Json).session_id } | Sort-Object -Unique)
        $cfg = Get-Content -LiteralPath $testProfile -Raw -Encoding UTF8 | ConvertFrom-Json
        if ($cfg.capture.allow_window_capture -ne $true -or $cfg.capture.transfer -ne 'auto') {
            throw 'Desktop lost the Windows capture preference'
        }
        if ($sessions.Count -ne 1 -or !$sessions[0] -or !$cfg.auto_window -or $cfg.target.window_title) {
            throw 'Desktop session changed or game was pinned'
        }
        return
    }
    $null=Send 'quit'
    if (!$p.WaitForExit(6000) -or $p.ExitCode -ne 0) { throw 'Test engine did not stop' }
    Write-Host "PASS one automatic engine, three native Direct3D processes, promotion=$Promote"
    return
 }
 $launch.Arguments = '--seconds 8 --probe'
 if ($VulkanLayer) {
    $launch.EnvironmentVariables['VK_LAYER_PATH'] = Join-Path $root 'engine\vulkan'
    $launch.EnvironmentVariables['VK_INSTANCE_LAYERS'] = 'VK_LAYER_LUMATAPE_signal'
    $launch.EnvironmentVariables['LUMATAPE_VK_GAME'] = $Card
    if (!$ControllerLoss) { $launch.Arguments = '--seconds 30 --probe --resize' }
    if ($Srgb) { $launch.Arguments += ' --srgb' }
 } elseif ($Direct) {
    $launch.Arguments = '--controlled --seconds 8'
 } elseif ($Addon) {
    $duration = if ($ControllerLoss) { 8 } else { 36 }
    $launch.Arguments = "--api $Api --seconds $duration --probe"
    if (!$ControllerLoss) { $launch.Arguments += ' --wide' }
 } elseif ($D3D12Fallback) {
    $launch.Arguments = '--controlled --fallback --seconds 10'
 } else {
    # Never inherit the developer's opt-in to a Vulkan layer in ordinary mode.
    foreach ($key in @('VK_LAYER_PATH','VK_ADD_LAYER_PATH','VK_INSTANCE_LAYERS','VK_LOADER_LAYERS_ENABLE','LUMATAPE_VK_GAME')) {
        $launch.EnvironmentVariables.Remove($key)
    }
    $launch.Arguments = '--seconds 14 --probe'
    $Api = $Api.ToLowerInvariant()
    if ($Api -ne 'vulkan') { $launch.Arguments += " --api $Api" }
    Write-Host "Testing $Api borderless=$Borderless via automatic foreground selection"
 }
 if ($Borderless) { $launch.Arguments += ' --borderless' }
 $game = [Diagnostics.Process]::Start($launch)
 $null = $game.Handle
 $pixels = $game.StandardOutput.ReadToEndAsync()
 $errors = $game.StandardError.ReadToEndAsync()
 if ($D3D12Fallback) {
    # The scene requests scRGB on an SDR buffer, then resets and offers SDR.
    # Observe the rejected host for at least one second before direct recovery.
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $waiting = $null
    do {
        if ($game.HasExited -or $timer.ElapsedMilliseconds -gt 9000) { throw 'No direct recovery after reset' }
        $s = Send 'snapshot'
        $r = $s.runtime
        if (!$s.config.auto_window -or $s.config.capture.transfer -ne 'direct' -or
            $s.config.capture.allow_window_capture -ne $false -or ($r.backend -and $r.backend -ne 'd3d12')) {
            throw 'Unexpected capture or profile change after direct rejection'
        }
        if ($s.source.pid -eq $game.Id -and $r.phase -eq 'waiting-source' -and !$r.effect_active -and $null -eq $waiting) {
            $waiting = $timer.ElapsedMilliseconds
        }
        if ($r.effect_active) {
            if ($r.backend -ne 'd3d12' -or $s.source.pid -ne $game.Id -or
                $null -eq $waiting -or $timer.ElapsedMilliseconds-$waiting -lt 1000) {
                throw 'Expected an inactive wait followed by the replacement D3D12 host'
            }
            break
        }
        Start-Sleep -Milliseconds 100
    } while ($true)
    if (!$game.WaitForExit(14000) -or $game.ExitCode -ne 0) {throw 'D3D12 scene failed'}
    if ($pixels.Result -notmatch '(?s)windowed fallback refusals=[1-9]\d* reset=1.*pixels enabled=1 channels_changed=[1-9]') {
        throw 'D3D12 produced no filtered pixels after reset'
    }
    $null=Send 'quit'
    if (!$p.WaitForExit(6000) -or $p.ExitCode -ne 0) {throw 'Test engine did not stop'}
    $events = @(Get-Content -LiteralPath (Join-Path $work 'LumaTape\lumatape.log') -Encoding UTF8 | ForEach-Object { $_ | ConvertFrom-Json })
    $rejections = @($events | Where-Object { $_.event -eq 'direct_host_rejected' })
    if ($rejections.Count -ne 1 -or $rejections[0].data.api -ne 'D3D12' -or
        $rejections[0].data.reason -ne 'windowed-incompatible') { throw 'Expected one D3D12 format rejection' }
    if ($events | Where-Object { $_.event -in @('direct_windowed_fallback','capture_opened','capture_auto_fallback','frame_metrics') }) {
        throw 'Direct mode unexpectedly switched to window capture'
    }
    Write-Host 'PASS D3D12 rejection without WGC, reset and direct pixels'
    return
 }
 $s = ReadFrame $expected
 Start-Sleep -Milliseconds 1450
 if ($ControllerLoss) {
    if ($p.HasExited -or $p.Path -ne $exe) { throw 'Test engine changed' }
    $p.Kill()
    if (!$p.WaitForExit(3000)) {throw 'Test engine did not stop'}
    if (!$game.WaitForExit(13000) -or $game.ExitCode -ne 0) { throw 'Scene stopped with controller' }
    if ($Direct) {
        # These test cards probe on every change of state. The final change
        # must be a clean frame, with no later return to filtered pixels.
        if ($pixels.Result -notmatch '(?s)pixels enabled=1 channels_changed=[1-9].*pixels enabled=0 channels_changed=0 (?!.*pixels enabled=1).*summary processed=[1-9]') {
            throw 'Direct presentation did not stay clean after controller loss'
        }
        Write-Host "PASS $Direct clean pixels after controller loss"
        return
    }
    if ($pixels.Result -notmatch 'status=valid grain=[1-9]' -or
        [regex]::Matches($pixels.Result,'probe ms=[5-7][0-9]{3} status=valid grain=0\.000').Count -lt 2) {
        throw 'No confirmed return to a clean image'
    }
    Write-Host 'PASS expired lease'
    return
 }
 $r=Send 'emergency' @{session_only=$true}
 Start-Sleep -Milliseconds 1850
 $s=Send 'snapshot'
 if($s.runtime.effect_active -or $s.runtime.enabled -or !$s.config.auto_window){throw 'Off did not latch'}
 Write-Host 'OFF latched'
 $payload=@{config=$s.config;source=$s.source;expected_config=$s.config.psobject.Copy();expected_emergency_sequence=$s.emergency_sequence}
 $payload.config.enabled=$true
 $r=Send 'apply' $payload
 $s=ReadFrame $expected
 $actual = $s.runtime.backend
 if ($Direct) {
    if (!$game.WaitForExit(13000) -or $game.ExitCode -ne 0) { throw 'Direct test scene failed' }
    if ($pixels.Result -notmatch '(?s)pixels enabled=1 channels_changed=[1-9].*pixels enabled=0 channels_changed=0 .*pixels enabled=1 channels_changed=[1-9]') {
        throw 'Missing direct On-Off-On pixels'
    }
    $null=Send 'quit'
    if (!$p.WaitForExit(6000) -or $p.ExitCode -ne 0) {throw 'Test engine did not stop'}
    Write-Host "PASS $Direct direct On-Off-On pixels"
    return
 }
 if ($VulkanLayer -or $Addon) { Test-Presets }
 if ($Addon) { Test-Geometry }
 if (!$VulkanLayer -and !$Addon) {
    $r=Send 'quit'
    if (!$p.WaitForExit(6000) -or $p.ExitCode -ne 0) {throw 'Test engine did not stop'}
    Test-BackBuffer
 }
 if (!$game.WaitForExit(16000) -or $game.ExitCode -ne 0) {throw 'Test scene did not exit successfully'}
 $data=$pixels.Result
 # Check the ordered sequence. An initial unprocessed frame cannot count as Off.
 if (($VulkanLayer -or $Addon) -and $data -notmatch '(?s)status=valid grain=[1-9].*status=valid grain=0\.000.*status=valid grain=[1-9]') {
     throw 'Expected processed, clean and processed pixels in that order'
 }
 if ($VulkanLayer -and $data -notmatch 'generations=3') { throw 'Resize not verified' }
 $mode = if ($Borderless) { 'borderless' } else { 'windowed' }
 if (!$VulkanLayer -and $Api -ne 'vulkan' -and $data -notmatch "(?m)^api=$Api mode=$mode") {
     throw "Scene did not report requested API $Api in $mode mode"
 }
 if ($VulkanLayer -or $Addon) {
    $r=Send 'quit'
    if (!$p.WaitForExit(6000) -or $p.ExitCode -ne 0) {throw 'Test engine did not stop'}
    if ($Addon) {
        Test-LayoutPixels $data
        Write-Host "PASS $Api add-on, On-Off-On pixels and all preset/shape pairs"
    } else {
        Write-Host 'PASS Vulkan pixel comparison, toggles, presets and resize'
    }
 }
 else {
    if ($data -notmatch 'status=valid grain=0\.000') { throw 'No clean source patches' }
    Write-Host "PASS $Api borderless=$Borderless backend=$actual auto On-Off-On and CLI back buffer"
 }
} finally {
 if (!$Desktop) {
    if (!$p.HasExited) { $p.StandardInput.Close(); [void]$p.WaitForExit(5000) }
    if ($p.HasExited) { Write-Host $err.Result }
 }
 if ($game -and !$game.HasExited) {
    [void]$game.CloseMainWindow()
    [void]$game.WaitForExit(5000)
 }
 if ($game -and $game.HasExited -and $pixels -and $errors) {
    Write-Host $pixels.Result $errors.Result
    Set-Content -Path (Join-Path $work 'pixels.log') -Value $pixels.Result -Encoding UTF8
 }
 if ($Desktop -and $app -and !$app.HasExited) {
    & $probe -Bundle $root -HostProcessId $app.Id -MenuPath @('Quit') -Output (Join-Path $work 'quit.json') | Out-Null
    if (!$app.WaitForExit(14000) -or $app.ExitCode -ne 0 -or ($p -and !$p.WaitForExit(5000))) { throw 'Tray shutdown failed' }
    Write-Host 'PASS desktop shutdown'
 }
}
