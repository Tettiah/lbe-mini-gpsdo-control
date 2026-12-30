# The Windows app: Home (ready, accuracy, clock, leap second), Frequency (questions, result, other plans, own buttons),
# antenna tests, survey, self-test, hidden position, read-only. Prints PASS or what failed; about four minutes.
# usage: powershell -NoProfile -ExecutionPolicy Bypass -File app-win2.ps1 -Gui <gui.exe> -Cli <cli.exe> -Out <folder>
#        [-Channel w2] [-Only main,hidden,files,objects,leap] [-Shots light,black]     with -Shots only pictures are made
# Simulator only: --sim, GPSDO_SIM=1 and a channel on every start, so the app keeps its settings under
# HKCU\Software\lbe-mini-gpsdo-control-test-<channel>; that key is made anew and deleted at the end. Own TMP, TEMP,
# GPSDO_DATA_DIR and --history-dir under -Out. Clicks are messages to the app's own controls; no mouse, no keyboard,
# no clipboard. Pictures by PrintWindow. Only processes that this script started are ended.
param([Parameter(Mandatory)][string]$Gui, [Parameter(Mandatory)][string]$Cli, [Parameter(Mandatory)][string]$Out,
      [string]$Channel = 'w2', [string]$Only = 'main,hidden,files,objects,leap', [string]$Shots = '')
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..\..").Path
$Gui = (Resolve-Path $Gui).Path; $Cli = (Resolve-Path $Cli).Path
if ($Channel -notmatch '^[a-z0-9]{1,16}$') { throw 'the channel takes letters and digits' }
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path; $run = "$Out\run"
if (Test-Path $run) { Remove-Item $run -Recurse -Force }
New-Item -ItemType Directory -Force "$run\tmp", "$run\data", "$run\hist", "$run\home" | Out-Null
$env:TMP = "$run\tmp"; $env:TEMP = "$run\tmp"; $env:GPSDO_DATA_DIR = "$run\data"; $env:HOME = "$run\home"
foreach ($x in 'CONFIG', 'DATA', 'STATE', 'CACHE') { Set-Item "env:XDG_${x}_HOME" "$run\home" }
$env:GPSDO_SIM = '1'; $env:GPSDO_SIM_CHANNEL = $Channel
$key = "HKCU:\Software\lbe-mini-gpsdo-control-test-$Channel"
function New-Settings($values = @{}) {              # never empty: a missing key takes over settings of the oldest versions
    if (Test-Path $key) { Remove-Item $key -Recurse }
    New-Item $key | Out-Null
    New-ItemProperty $key Theme -Value 1 -PropertyType DWord | Out-Null
    foreach ($n in $values.Keys) { New-ItemProperty $key $n -Value $values[$n] -PropertyType $(if ($values[$n] -is [int]) { 'DWord' } else { 'String' }) | Out-Null }
}
function Saved($n) { (Get-ItemProperty $key).$n }
Set-Location $run
& "$root\docs\test-screen.ps1" -Watch | Out-Null
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Text; using System.Collections.Generic; using System.Runtime.InteropServices;
public static class W {
    delegate bool EnumProc(IntPtr h, IntPtr p);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr h, EnumProc f, IntPtr p);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc f, IntPtr p);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out int pid);
    [DllImport("user32.dll")] public static extern uint GetGuiResources(IntPtr p, uint what);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr h);
    [DllImport("user32.dll")] public static extern int GetDlgCtrlID(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr h);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "SendMessageW")] static extern IntPtr SendText(IntPtr h, uint m, IntPtr w, StringBuilder l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "SendMessageW")] static extern IntPtr SendStr(IntPtr h, uint m, IntPtr w, string l);
    [DllImport("user32.dll", EntryPoint = "SendMessageW")] public static extern IntPtr Send(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll", EntryPoint = "PostMessageW")] public static extern bool Post(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll", EntryPoint = "SendMessageTimeoutW")] static extern IntPtr SendT(IntPtr h, uint m, IntPtr w, IntPtr l, uint f, uint ms, out IntPtr r);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int w, int t, uint f);
    [DllImport("user32.dll")] public static extern bool RedrawWindow(IntPtr h, IntPtr r, IntPtr g, uint f);
    [DllImport("user32.dll")] static extern bool PrintWindow(IntPtr h, IntPtr dc, uint f);
    [DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(IntPtr h, int a, out RECT r, int size);
    public static string Class(IntPtr h) { var s = new StringBuilder(64); GetClassNameW(h, s, 64); return s.ToString(); }
    public static string Text(IntPtr h) { int n = (int)Send(h, 0x0E, IntPtr.Zero, IntPtr.Zero); var s = new StringBuilder(n + 2); SendText(h, 0x0D, (IntPtr)(n + 1), s); return s.ToString().Replace("\r", ""); }
    public static void SetText(IntPtr h, string t) { SendStr(h, 0x0C, IntPtr.Zero, t); }
    public static IntPtr[] Children(IntPtr top) { var l = new List<IntPtr>(); EnumChildWindows(top, (h, p) => { l.Add(h); return true; }, IntPtr.Zero); return l.ToArray(); }
    public static IntPtr ById(IntPtr top, int id) { foreach (var h in Children(top)) if (GetDlgCtrlID(h) == id) return h; return IntPtr.Zero; }
    public static string After(IntPtr top, string label) { bool next = false; foreach (var h in Children(top)) { if (next) return Text(h); if (Class(h) == "Static" && Text(h) == label) next = true; } return null; }
    public static string All(IntPtr top) { var o = new StringBuilder(); foreach (var h in Children(top)) { if (IsWindowVisible(h)) o.Append(Text(h)).Append('\n'); } return o.ToString(); }
    public static IntPtr[] Tops(int pid) { var l = new List<IntPtr>(); EnumWindows((h, p) => { int o; GetWindowThreadProcessId(h, out o); if (o == pid && IsWindowVisible(h)) l.Add(h); return true; }, IntPtr.Zero); return l.ToArray(); }
    public static bool Answers(IntPtr h, uint ms) { IntPtr r; return SendT(h, 0, IntPtr.Zero, IntPtr.Zero, 2, ms, out r) != IntPtr.Zero; }
    public static string[] List(IntPtr h) { int n = (int)Send(h, 0x18B, IntPtr.Zero, IntPtr.Zero); var a = new string[Math.Max(n, 0)]; for (int i = 0; i < a.Length; i++) { var s = new StringBuilder(500); SendText(h, 0x189, (IntPtr)i, s); a[i] = s.ToString(); } return a; }
    public static void Shot(IntPtr h, string file) {
        RECT f, w; Send(h, 0x127, (IntPtr)0x10001, IntPtr.Zero); Send(h, 0x86, (IntPtr)1, IntPtr.Zero);
        RedrawWindow(h, IntPtr.Zero, IntPtr.Zero, 0x585); System.Threading.Thread.Sleep(700);
        DwmGetWindowAttribute(h, 9, out f, 16); GetWindowRect(h, out w);
        using (var all = new System.Drawing.Bitmap(w.R - w.L, w.B - w.T)) {
            string was = ""; int same = 0;               // until three in a row are the same: see Shot in app-win1-lib.ps1
            for (int turn = 0; turn < 12 && same < 2; turn++) {
                if (turn > 0) System.Threading.Thread.Sleep(250);
                using (var g = System.Drawing.Graphics.FromImage(all)) { IntPtr dc = g.GetHdc(); PrintWindow(h, dc, 2); g.ReleaseHdc(dc); }
                using (var m = new System.IO.MemoryStream()) using (var md5 = System.Security.Cryptography.MD5.Create()) {
                    all.Save(m, System.Drawing.Imaging.ImageFormat.Bmp); string now = BitConverter.ToString(md5.ComputeHash(m.ToArray()));
                    same = now == was ? same + 1 : 0; was = now;
                }
            }
            using (var part = all.Clone(new System.Drawing.Rectangle(f.L - w.L, f.T - w.T, f.R - f.L, f.B - f.T), all.PixelFormat)) part.Save(file);
        }
    }
}
'@ -ReferencedAssemblies System.Drawing

# control IDs: gui/lbe-mini-gpsdo-control.c and gui/pages-dialog.c
$ID = @{ output = 102; drive = 103; freq = 105; calc = 106; write = 107; plans = 700; fav = 701; favedit = 707; antname = 708; antsec = 709; antlist = 710
         antdel = 711; hours = 712; survey = 713; use = 714; selftest = 715; dlist = 716; dtext = 717; row = 720 }
$src = Get-Content "$root\gui\lbe-mini-gpsdo-control.c" -Raw
if ($src -notmatch '(?s)enum \{ (ID_DEVICE = 100.*?ID_PRESET = ID_NAV \+ (\d+))') { throw 'the control IDs have moved' }
$v = 99; $ids = @{}
foreach ($e in ($Matches[1] -replace '/\*.*?\*/', '') -split ',') { $e = $e.Trim(); if ($e -match '^(\w+) = (\d+)$') { $v = [int]$Matches[2] } elseif ($e -match '^\w+$') { $v++ } else { continue }; $ids[($e -split ' ')[0]] = $v }
foreach ($p in @{ output = 'ID_OUTPUT'; drive = 'ID_DRIVE'; freq = 'ID_FREQ'; calc = 'ID_CALC'; write = 'ID_WRITE'; antenna = 'ID_ANTENNA'; ref = 'ID_REF'; nav = 'ID_NAV'; ubx = 'ID_UBX'; http = 'ID_HTTP' }.GetEnumerator()) { $ID[$p.Key] = $ids[$p.Value] }

$script:bad = 0; $script:started = @()
function Check($name, $ok) { if ($name -is [scriptblock]) { $name = & $name }; if ($ok) { "ok    $name" } else { "FAIL  $name"; $script:bad = 1 } }
function Start-App([string]$more) {
    $p = Start-Process $Gui -ArgumentList "--sim --history-dir `"$run\hist`" $more" -PassThru -WindowStyle Minimized
    $null = $p.Handle; $script:started += $p
    for ($i = 0; $i -lt 100 -and $p.MainWindowHandle -eq 0; $i++) { Start-Sleep -Milliseconds 100; $p.Refresh() }
    [W]::Post($p.MainWindowHandle, 0x112, [IntPtr]0xF120, [IntPtr]::Zero) | Out-Null        # SC_RESTORE; it was started behind the user's windows
    Start-Sleep -Milliseconds 300
    $script:top = $p.MainWindowHandle; $script:app = $p; $p
}
function Close-App($p) { [W]::Post($p.MainWindowHandle, 0x10, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null; $ok = $p.WaitForExit(8000); if (-not $ok) { Stop-Process -Id $p.Id }; $ok }
function Until([scriptblock]$until, $forS = 8) { for ($turn = 0; $turn -lt $forS * 10; $turn++) { if (& $until) { return $true }; Start-Sleep -Milliseconds 100 }; $false }
function Ctl($n) { [W]::ById($top, $ID[$n]) }
function Click($n) { [W]::Post((Ctl $n), 0xF5, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null }                # BM_CLICK, posted: a question may come
function Click-In($dlg, $id) { [W]::Post([W]::ById($dlg, $id), 0xF5, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null }
function Page($i) { [W]::Send($top, 0x111, [IntPtr]($ID.nav + $i), [IntPtr]::Zero) | Out-Null }
$names = 'HOME', 'DASH', 'SKY', 'SATS', 'HIST', 'STAB', 'POS'                                             # the same before and after new pages
function Dialog($class = '#32770', $s = 5) { $script:dlg = [IntPtr]::Zero; $null = Until { foreach ($h in [W]::Tops($app.Id)) { if ([W]::Class($h) -eq $class) { $script:dlg = $h; return $true } } } $s; $script:dlg }
function Answer($id) { $d = Dialog; if ($d -eq 0) { return '' }; $t = [W]::All($d); [W]::Post($d, 0x111, [IntPtr]$id, [IntPtr]::Zero) | Out-Null; $null = Until { -not [W]::IsWindowVisible($d) }; $t }
function None { Start-Sleep -Milliseconds 700; -not ([W]::Tops($app.Id) | Where-Object { [W]::Class($_) -eq '#32770' }) }
function Row($label) { [W]::After($top, $label) }
function Ran($line) { $o = "$run\cli.out"; $q = Start-Process $Cli -ArgumentList "--sim $line" -PassThru -WindowStyle Hidden -RedirectStandardOutput $o -RedirectStandardError "$run\cli.err"; $null = $q.Handle
    if (-not $q.WaitForExit(20000)) { Stop-Process -Id $q.Id }; "$(Get-Content $o -Raw)$(Get-Content "$run\cli.err" -Raw)" }
function Result { $h = [W]::Children($top); for ($i = 0; $i -lt $h.Count; $i++) { if ([W]::GetDlgCtrlID($h[$i]) -eq $ID.plans) { return [W]::Text($h[$i + 1]) } } }
function Said($what, $s = 12) { Until { (Result) -match $what } $s }
function Freq-Page { $n = ([regex]::Match($src, 'enum \{ (PG_HOME.*?)PG_COUNT', 'Singleline').Groups[1].Value -split ',' | ForEach-Object { $_.Trim() }); Page ([array]::IndexOf($n, 'PG_FREQ')) }
function Page-Of($name) { $n = ([regex]::Match($src, 'enum \{ (PG_HOME.*?)PG_COUNT', 'Singleline').Groups[1].Value -split ',' | ForEach-Object { $_.Trim() }); Page ([array]::IndexOf($n, "PG_$name")) }
function Free-Port { $l = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0); $l.Start(); $p = $l.LocalEndpoint.Port; $l.Stop(); $p }
function Shot($name) { [W]::Shot($top, "$Out\$name.png") }

try {
    if ($Shots) {
        foreach ($theme in $Shots -split ',') {
            Remove-Item "$run\data\*" -Force
            New-Settings @{ Favourites = 'Lab 10 MHz|10M;Transverter|28.8M;Two and a half ms|2.5ms;Sound card|24.576M' }
            Set-Content "$run\data\antenna.csv" "utc,name,seconds,strongest_four_dbhz,satellites_used,satellites_received`n2026-12-20T10:00:00Z,`"Window sill`",60,38.4,7.1,11.0`n2026-12-21T10:00:00Z,`"Roof`",60,47.9,12.3,19.5`n2026-12-22T10:00:00Z,`"Balcony, east`",120,44.0,9.8,15.2" -NoNewline
            Add-Content "$run\data\antenna.csv" "`n" -NoNewline
            $env:GPSDO_SIM_LEAP = '260000'
            $p = Start-App "--theme $theme --page satellites"
            $env:GPSDO_SIM_LEAP = $null
            [W]::SetText((Ctl 'antname'), 'Garden'); Start-Sleep 9; Click 'antenna'; Page-Of 'POS'; Click 'survey'; Start-Sleep 14
            Shot "$theme-position"; Page-Of 'SATS'; Shot "$theme-satellites"; Page-Of 'HOME'; Shot "$theme-home"
            Page-Of 'FREQ'; [W]::SetText((Ctl 'freq'), '1000.5'); Click 'calc'; Start-Sleep 1; Click 'plans'
            $d = Dialog 'MiniGpsDialog'; $null = Until { [W]::List([W]::ById($d, $ID.dlist)).Count -gt 1 }; [W]::Shot($d, "$Out\$theme-plans.png"); [W]::Send($d, 0x111, [IntPtr]2, [IntPtr]::Zero) | Out-Null
            Click 'favedit'; $d = Dialog 'MiniGpsDialog'; [W]::SetText([W]::ById($d, $ID.row + 9), '10X'); [W]::SetText([W]::ById($d, $ID.row + 8), 'Wrong'); [W]::Send($d, 0x111, [IntPtr]1, [IntPtr]::Zero) | Out-Null
            [W]::Shot($d, "$Out\$theme-favourites.png"); [W]::Send($d, 0x111, [IntPtr]2, [IntPtr]::Zero) | Out-Null
            Click 'write'; $null = Answer 6; $null = Said 'locked again'; Shot "$theme-frequency"
            Page-Of 'ABOUT'; Click 'selftest'; $d = Dialog 'MiniGpsDialog'; $null = Until { [W]::Text([W]::ById($d, $ID.dtext)) -match 'Result:' } 40
            [W]::Shot($d, "$Out\$theme-selftest.png"); [W]::Send($d, 0x111, [IntPtr]2, [IntPtr]::Zero) | Out-Null
            $about = [W]::GetParent((Ctl 'selftest')); [W]::Send($about, 0x115, [IntPtr]7, [IntPtr]::Zero) | Out-Null; Shot "$theme-about"
            Set-ItemProperty $key ReadOnly 1; Set-ItemProperty $key HidePosition 1
            $null = Close-App $p
            $p = Start-App "--theme $theme --page position"; Start-Sleep 12; Shot "$theme-position-hidden"; Page-Of 'FREQ'; Click 'write'; Start-Sleep 1; Shot "$theme-frequency-read-only"; Page-Of 'HOME'; Shot "$theme-home-hidden"; $null = Close-App $p
        }
        'pictures made'; return
    }
    if ($Only -match 'main') {
        '--- the running app'
        New-Settings @{ ReadyAfter = 1 }
        $port = Free-Port
        $t0 = Get-Date; $p = Start-App "--page home --http $port"
        Check 'before the first reports the rows are empty or settling' ((Row 'Ready to use') -match '^(-|No|Settling)')
        Check 'ready: settling with the minutes left' (Until { (Row 'Ready to use') -match '^Settling, ready in 1 min' } 15)
        Page-Of 'POS'; [W]::SetText((Ctl 'hours'), '0.001'); Click 'survey'; Start-Sleep 1
        Check 'survey: a length that is too short is refused' ([W]::All($top) -match 'survey was not started: the length takes 0.02')
        [W]::SetText((Ctl 'hours'), '0.02'); Click 'survey'
        Page-Of 'SATS'; [W]::SetText((Ctl 'antsec'), '5'); Click 'antenna'; Start-Sleep 1
        Check 'antenna: a length out of range is refused' ([W]::All($top) -match 'not started: the length takes 10 to 3600')
        [W]::SetText((Ctl 'antsec'), '10'); $name = 'Roof, "north"'; [W]::SetText((Ctl 'antname'), $name); Click 'antenna'
        Check 'antenna: runs' (Until { [W]::Text((Ctl 'antenna')) -eq 'Stop test' })

        Page-Of 'HOME'
        Check { "time accuracy: $(Row 'Time accuracy')" } (Until { (Row 'Time accuracy') -match "^\d+(\.\d)? (ns|us|ms) \(receiver's estimate\)$" } 15)
        Check { "computer clock: $(Row 'Computer clock')" } (Until { (Row 'Computer clock') -match '^[+-]\d+\.\d ms against GPS time \(includes the USB delay\)$' } 25)
        Check 'no leap second row' (-not ([W]::All($top) -match 'Leap second'))
        $j = (New-Object Net.WebClient).DownloadString("http://127.0.0.1:$port/status") | ConvertFrom-Json
        Check "status server: ready $($j.ready.state), offset $($j.time.computer_offset_ms), accuracy $($j.time.accuracy_ns)" ($j.ready.state -match 'settling|ready' -and $j.ready.limit_s -eq 60 -and $null -ne $j.time.computer_offset_ms -and $j.time.accuracy_ns -gt 0)

        '--- frequency'
        Page-Of 'FREQ'
        [W]::SetText((Ctl 'freq'), '1000.5'); Click 'calc'
        Check 'a fraction is planned exactly' (Until { [W]::All($top) -match 'Preview: exact.*\n\s+Output\s+1000\.5 Hz' })
        [W]::SetText((Ctl 'freq'), '5 ms'); Click 'write'; $t = Answer 2
        Check 'a period that is too long is refused with the reason' ($t -match 'A period of 5ms' -and $t -match '2\.739 ms')
        [W]::SetText((Ctl 'freq'), '100us'); Click 'write'; $t = Answer 7
        Check 'writing asks first' ($t -match 'for 100us \(10000 Hz\)')
        Check 'No writes nothing' ((None) -and (Ran 'info') -match '10000000\.000 Hz')
        Click 'write'; $null = Answer 6
        Check 'Yes: the check is shown' (Said 'Written and verified\. Output is now 10000')
        $slow = 0; $n0 = $null; $seen = Until { if (-not [W]::Answers($top, 400)) { $script:slow++ }; (Result) -match 'Waiting for the PLL to lock' } 3
        Check 'the wait for the lock is shown, no second question, and the window answers meanwhile' ($seen -and $slow -eq 0 -and (None))
        Check { "then the lock: $(Result)" } (Said 'PLL locked again after \d+ s\.')
        Click 'output'; $t = Answer 7; Check 'output off asks, No leaves it on' ($t -match 'Turn the output OFF' -and [W]::Send((Ctl 'output'), 0xF0, [IntPtr]::Zero, [IntPtr]::Zero) -eq 1)
        Click 'output'; $null = Answer 6; Check { "output off: $(Result)" } ((Said 'Output off, verified') -and (None))
        $null = Until { [W]::Send((Ctl 'output'), 0xF0, [IntPtr]::Zero, [IntPtr]::Zero) -eq 0 }; Start-Sleep 1
        Click 'output'; $null = Answer 6; Check 'and on again' (Said 'Output on, verified')
        function Drive($i) { [W]::Send((Ctl 'drive'), 0x14E, [IntPtr]$i, [IntPtr]::Zero) | Out-Null; [W]::Post($top, 0x111, [IntPtr]($ID.drive -bor 0x10000), (Ctl 'drive')) | Out-Null }
        $was = [W]::Send((Ctl 'drive'), 0x147, [IntPtr]::Zero, [IntPtr]::Zero).ToInt32(); $to = if ($was -eq 1) { 2 } else { 1 }
        Drive $to; $t = Answer 7; Start-Sleep 1; Check 'drive asks, No puts the list back' ($t -match 'Set the drive to' -and [W]::Send((Ctl 'drive'), 0x147, [IntPtr]::Zero, [IntPtr]::Zero).ToInt32() -eq $was)
        Drive $to; $null = Answer 6; Check { "drive: $(Result)" } ((Said 'Drive (16|24) mA') -and (None))

        '--- other plans'
        [W]::SetText((Ctl 'freq'), '10M'); Click 'plans'; $d = Dialog 'MiniGpsDialog'
        $l = $null; $null = Until { $script:l = [W]::List([W]::ById($d, $ID.dlist)); $script:l.Count -gt 1 }
        Check "ten plans are listed ($($l.Count))" ($l.Count -eq 10)
        [W]::Send([W]::ById($d, $ID.dlist), 0x186, [IntPtr]2, [IntPtr]::Zero) | Out-Null; Click-In $d 1
        Check { "the third one is written: $(Result)" } ((Said 'Written and verified\. Output is now 10000000') -and (Said 'PLL locked|PLL is locked'))
        Check 'and is the third of the command line' ((Ran 'plans 10M') -match '(?m)^\*  3 ')
        Click 'plans'; $d = Dialog 'MiniGpsDialog'; $null = Until { $script:l = [W]::List([W]::ById($d, $ID.dlist)); $script:l.Count -gt 1 }
        Check 'the list marks the plan in the device' ($l[2] -match '^\*' ); [W]::Send($d, 0x111, [IntPtr]2, [IntPtr]::Zero) | Out-Null

        '--- my frequencies'
        Click 'favedit'; $d = Dialog 'MiniGpsDialog'
        [W]::SetText([W]::ById($d, $ID.row), 'A & B; |x'); [W]::SetText([W]::ById($d, $ID.row + 1), '10X'); Click-In $d 1; Start-Sleep 1
        Check 'a wrong frequency is refused' ([W]::All($d) -match "Line 1: Bad frequency '10X'")
        [W]::SetText([W]::ById($d, $ID.row + 1), '12.8 MHz'); [W]::SetText([W]::ById($d, $ID.row + 6), 'Zwoelf ' + [char]0xB5); [W]::SetText([W]::ById($d, $ID.row + 7), '2.5ms'); Click-In $d 1
        $null = Until { -not [W]::IsWindowVisible($d) }
        Check "saved: $(Saved 'Favourites')" ((Saved 'Favourites') -match '^A & B\\; \\\|x\|12\.8MHz;Zwoelf .\|2\.5ms$')
        Click 'fav'; Check 'a button fills the box and calculates' ((Until { [W]::Text((Ctl 'freq')) -eq '12.8MHz' -and [W]::All($top) -match 'Output\s+12\.800000 MHz' }) -and (None))

        '--- antenna tests'
        Page-Of 'SATS'
        Check 'the first test is saved' (Until { [W]::List((Ctl 'antlist')).Count -eq 1 } 15)
        $t = [W]::List((Ctl 'antlist'))[0]; Check "listed: $t" ($t -match 'best\s+\d+\.\d\s.*Roof, "north"$')
        $null = Ran 'antenna -t 6 --name Cellar'; [W]::SetText((Ctl 'antname'), ''); Click 'antenna'; $null = Until { [W]::Text((Ctl 'antenna')) -eq 'Stop test' }; Start-Sleep 7; Click 'antenna'
        Check 'Stop gives the result so far; without a name it is not saved' (Until { [W]::All($top) -match 'Result over \d+ s: strongest four .*Not saved: the test had no name' })
        Page-Of 'HOME'; Page-Of 'SATS'; Check 'a test of the command line is in the list too' (Until { [W]::List((Ctl 'antlist')).Count -eq 2 })
        [W]::Send((Ctl 'antlist'), 0x186, [IntPtr]0, [IntPtr]::Zero) | Out-Null; [W]::Send($top, 0x111, [IntPtr]($ID.antlist -bor 0x10000), (Ctl 'antlist')) | Out-Null
        $first = [W]::List((Ctl 'antlist'))[0]; Click 'antdel'; $t = Answer 6
        Check 'Delete asks and deletes the chosen one' ($t -match 'Delete the antenna test' -and (Until { $x = [W]::List((Ctl 'antlist')); $x.Count -eq 1 -and $x[0] -ne $first }) -and @(Get-Content "$run\data\antenna.csv").Count -eq 2)

        '--- survey'
        Page-Of 'POS'
        Check 'the survey ends by itself and is saved' (Until { [W]::All($top) -match 'Result over 1 min 1[23] s, \d+ fixes: spread .*Saved in survey\.csv' } ([math]::Max(5, 95 - ((Get-Date) - $t0).TotalSeconds)))
        $t = [regex]::Match([W]::All($top), 'Average (-?\d+\.\d{7}, -?\d+\.\d{7}), '); Click 'use'
        Check 'Use as reference fills the box and is remembered' (Until { $t.Success -and [W]::Text((Ctl 'ref')) -eq $t.Groups[1].Value -and (Saved 'Reference') -eq $t.Groups[1].Value })
        Page-Of 'HOME'; Check { "ready after a minute: $(Row 'Ready to use')" } (Until { (Row 'Ready to use') -match '^Yes: locked for (at least )?1 min' } 70)

        '--- self-test'
        Page-Of 'ABOUT'; Click 'selftest'; $d = Dialog 'MiniGpsDialog'; $box = [W]::ById($d, $ID.dtext)
        Check 'the lines come as the test runs' ((Until { [W]::Text($box) -match 'PASS  Device found' }) -and [W]::Text($box) -notmatch 'Result:')
        Check 'it ends with the result' (Until { [W]::Text($box) -match '(?s)self-test.*PASS  PLL lock.*Result: PASS' } 30)
        Check 'only the report is in it' ([W]::Text($box) -notmatch 'Watching the device'); [W]::Send($d, 0x111, [IntPtr]2, [IntPtr]::Zero) | Out-Null
        Click 'selftest'; $d = Dialog 'MiniGpsDialog'; $null = Until { [W]::Text([W]::ById($d, $ID.dtext)) -match 'Device found' }; $t1 = Get-Date
        [W]::Send($d, 0x111, [IntPtr]2, [IntPtr]::Zero) | Out-Null; Page-Of 'TERM'
        Check 'closing its window ends the command' (Until { [W]::All($top) -notmatch 'Running: lbe' -and [regex]::Matches([W]::All($top), 'Result: ').Count -ge 2 } 6)
        Check 'the app closes by itself' (Close-App $p)
    }
    if ($Only -match 'hidden') {
        '--- hidden position and read-only'
        $port = Free-Port
        New-Settings @{ HidePosition = 1; ReadOnly = 1; UbxOn = 1; UbxPort = $port; Reference = '12.3456789, 98.7654321' }
        $where = [regex]::Match((Ran 'status -t 12'), '(-?\d+\.\d{4})\d*,\s?(-?\d+\.\d{4})'); if (-not $where.Success) { throw 'no position to look for' }
        $find = [regex]::Escape($where.Groups[1].Value.Substring(0, $where.Groups[1].Value.Length - 2)) + '|' + [regex]::Escape($where.Groups[2].Value.Substring(0, $where.Groups[2].Value.Length - 2)) + '|12\.34|98\.76'
        $p = Start-App '--page home --exec "status -t 12"'
        Check 'the UBX bridge does not start' ([bool](-not (Get-NetTCPConnection -LocalPort $port -State Listen -ErrorAction SilentlyContinue)))
        Page-Of 'AUTO'; Check 'and says why' ([W]::All($top) -match 'Off: the position is hidden'); Click 'ubx'; $t = Answer 2; Check 'also when it is switched on by hand' ($t -match 'cannot run while the position is hidden')
        if (Test-Path "$run\data\survey.csv") { Remove-Item "$run\data\survey.csv" }
        Page-Of 'POS'; [W]::SetText((Ctl 'hours'), '0.02'); Click 'survey'; Start-Sleep 14; Click 'survey'
        Check 'the survey shows the spread only' (Until { [W]::All($top) -match 'Result over .*spread .*The position is hidden and not saved' }); Check 'nothing is saved' (-not (Test-Path "$run\data\survey.csv"))
        Check 'Use as reference is off' (-not [W]::IsWindowEnabled((Ctl 'use')))
        $hits = @(); foreach ($n in 'HOME', 'DASH', 'POS', 'XY', 'TERM', 'NMEA') { Page-Of $n; Start-Sleep -Milliseconds 700; if ([W]::All($top) -match $find) { $hits += $n } }
        Check "no page shows it $hits" ($hits.Count -eq 0); Page-Of 'HOME'; Check 'Home says that it is hidden' ([W]::All($top) -match '(?m)^hidden$')
        Page-Of 'FREQ'; Check 'read-only: Write, Output and Drive are grey, and the page says why' (-not ([W]::IsWindowEnabled((Ctl 'write')) -or [W]::IsWindowEnabled((Ctl 'output')) -or [W]::IsWindowEnabled((Ctl 'drive'))) -and [W]::All($top) -match 'read-only is switched on, see Settings')
        [W]::Send($top, 0x111, [IntPtr]$ID.write, [IntPtr]::Zero) | Out-Null; Check { "and the command itself is refused: $(Result)" } ((Said 'Read-only: nothing was changed') -and (None))
        [W]::SetText((Ctl 'freq'), '10M'); Click 'plans'; $d = Dialog 'MiniGpsDialog'; $null = Until { [W]::List([W]::ById($d, $ID.dlist)).Count -gt 1 }
        Check 'Other plans lists them and writes none' ([W]::All($d) -match 'Read-only is on \(Settings\)' -and -not [W]::IsWindowEnabled([W]::ById($d, 1))); [W]::Send($d, 0x111, [IntPtr]2, [IntPtr]::Zero) | Out-Null
        Check 'the output stays, and the box shows it' ((None) -and [W]::Send((Ctl 'output'), 0xF0, [IntPtr]::Zero, [IntPtr]::Zero) -eq 1)
        Check 'the app closes by itself' (Close-App $p)
    }
    if ($Only -match 'files') {
        '--- a save that fails; the end of the app during a survey'
        New-Settings; Remove-Item "$run\data\antenna.csv", "$run\data\survey.csv" -Recurse -Force -ErrorAction SilentlyContinue
        New-Item -ItemType Directory "$run\data\antenna.csv" | Out-Null            # a folder in the way: the file can be neither read nor written
        $p = Start-App '--page position'; Start-Sleep 4; Click 'survey'; Page-Of 'SATS'
        Check 'a list that cannot be read is said' (Until { [W]::All($top) -match 'The saved tests cannot be listed: ' })
        [W]::SetText((Ctl 'antname'), 'Roof'); [W]::SetText((Ctl 'antsec'), '10'); Click 'antenna'
        Check 'a result that cannot be saved is said' (Until { [W]::All($top) -match 'The result was not saved: ' } 16)
        Start-Sleep 5; Check 'the app closes by itself' (Close-App $p)
        Check 'the survey so far was saved' ((Test-Path "$run\data\survey.csv") -and @(Get-Content "$run\data\survey.csv").Count -eq 2)
        Remove-Item "$run\data\antenna.csv" -Recurse -Force
    }
    if ($Only -match 'objects') {
        '--- GDI and window objects'
        New-Settings @{ Favourites = 'Lab|10M;Two|28.8M' }
        $p = Start-App '--page home'; Start-Sleep 5
        function Turn { foreach ($n in 'HOME', 'FREQ', 'SATS', 'POS', 'ABOUT') { Page-Of $n; Start-Sleep -Milliseconds 60 }
            foreach ($b in 'favedit', 'plans') { Click $b; $d = Dialog 'MiniGpsDialog'; [W]::Send($d, 0x111, [IntPtr]2, [IntPtr]::Zero) | Out-Null; $null = Until { -not [W]::IsWindowVisible($d) } } }
        1..5 | ForEach-Object { Turn }; Start-Sleep 1; $g = [W]::GetGuiResources($p.Handle, 0); $u = [W]::GetGuiResources($p.Handle, 1)
        1..25 | ForEach-Object { Turn }; Start-Sleep 1; $g2 = [W]::GetGuiResources($p.Handle, 0); $u2 = [W]::GetGuiResources($p.Handle, 1)
        Check "25 rounds of five pages and two dialogs leave none behind: GDI $g -> $g2, window $u -> $u2" ($g2 -le $g + 12 -and $u2 -le $u + 5)
        Check 'the app closes by itself' (Close-App $p)
    }
    if ($Only -match 'leap') {
        '--- a leap second; no lock after a write'
        New-Settings @{ NtpDelay = 53 }
        $env:GPSDO_SIM_LEAP = '200000'; $env:GPSDO_SIM_RELOCK = '60'
        $p = Start-App '--page home'; $env:GPSDO_SIM_LEAP = $null; $env:GPSDO_SIM_RELOCK = $null
        Check { "the row is there: $(Row 'Leap second')" } (Until { [W]::All($top) -match 'Leap second\nOne second is added in 2\.\d days' } 20)
        Check { "the correction counts: $(Row 'Computer clock')" } (Until { (Row 'Computer clock') -match 'with the correction of 53 ms' } 25)
        Page-Of 'FREQ'; [W]::SetText((Ctl 'freq'), '28.8M'); Click 'write'; $null = Answer 6; $null = Said 'verified'; $said = Until { (Result) -match '10 s: not locked yet' } 15
        Check 'the unlocked PLL is seen while the command waits' ((Row 'PLL') -eq 'UNLOCKED' -and $said)
        Check { "30 s without lock is said: $(Result)" } (Said 'has not locked within 30 s' 35); Check 'the app closes by itself' (Close-App $p)
    }
} finally {
    foreach ($q in $started) { if (-not $q.HasExited) { Stop-Process -Id $q.Id } }
    if (Test-Path $key) { Remove-Item $key -Recurse }
}
"app-win2: $(if ($script:bad) { 'FAIL' } else { 'PASS' })"
exit $script:bad
