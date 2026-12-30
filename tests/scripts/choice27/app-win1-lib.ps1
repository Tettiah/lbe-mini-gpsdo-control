# Helpers for the tests of the Windows app's Alerts, Events and Settings pages; dot-source it. Simulator only, its own
# channel (-Channel, else w1), everything in private folders under -Out; the registry key is HKCU\Software\lbe-mini-gpsdo-control-test-<channel>, made
# by the app itself for a simulator with a channel. The user's own key and files are never read or written.
# No mouse or keyboard input: window messages only. Windows go to the ARZOPA screen; PrintWindow only.
#   App <args...>              starts the app; returns the process with .Main; Close-App ends it by WM_CLOSE
#   Ctl <p> <name>             a control's handle by the name of its number in the source (ID_AL_BEAT, N_HOLD ...)
#   Text / Set-Box / Click / Pick     Say <p> <words>: as on the terminal line    Until {test} <s>
param([string]$Exe, [string]$Cli, [string]$Out, [string]$Channel = 'w1')
$ErrorActionPreference = 'Stop'
if ($Channel -notmatch '^[a-z0-9]{1,16}$') { throw 'the channel takes letters and digits' }
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
$script:Repo = (Resolve-Path "$PSScriptRoot\..\..\..").Path
if (-not $Exe) { $Exe = "$Repo-out\win\gui.exe" }
if (-not $Cli) { $Cli = "$Repo-out\win\cli.exe" }
$script:TestExe = "$(Split-Path $Exe)\gui-test.exe"         # app-win1-build.sh
if (-not $Out) { $Out = "$Repo-out\app-win1" }
if (-not ('W1' -as [type])) {
Add-Type -ReferencedAssemblies Accessibility @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;
public static class W1 {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    delegate bool EnumProc(IntPtr h, IntPtr p);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc f, IntPtr p);
    [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr h, EnumProc f, IntPtr p);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out int pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr h);
    [DllImport("user32.dll")] public static extern int GetDlgCtrlID(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr h);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint f);
    [DllImport("user32.dll")] public static extern bool RedrawWindow(IntPtr h, IntPtr r, IntPtr g, uint f);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint f);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, string l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr SendMessageW(IntPtr h, uint m, IntPtr w, StringBuilder l);
    [DllImport("user32.dll", EntryPoint = "SendMessageW")] public static extern IntPtr Send(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll", EntryPoint = "PostMessageW")] public static extern bool Post(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("oleacc.dll")] static extern int AccessibleObjectFromWindow(IntPtr h, uint id, ref Guid g, [MarshalAs(UnmanagedType.Interface)] out object o);
    public static string ReaderName(IntPtr h) { object o; Guid g = new Guid("618736e0-3c3d-11cf-810c-00aa00389b71");
        return AccessibleObjectFromWindow(h, 0xFFFFFFFC, ref g, out o) == 0 ? ((Accessibility.IAccessible)o).get_accName(0) : "?"; }
    public static string[] Rows(IntPtr h, int n) { object o; Guid g = new Guid("618736e0-3c3d-11cf-810c-00aa00389b71"); var l = new List<string>();
        if (AccessibleObjectFromWindow(h, 0xFFFFFFFC, ref g, out o) != 0) return l.ToArray();
        var a = (Accessibility.IAccessible)o;
        for (int i = 1; i <= n && i <= a.accChildCount; i++) try { l.Add(a.get_accName(i) + " | " + a.get_accDescription(i)); } catch (ArgumentException) { break; }   // the last child is the header
        return l.ToArray(); }
    [DllImport("dwmapi.dll")] public static extern int DwmGetWindowAttribute(IntPtr h, int a, out RECT r, int size);
    public static string Class(IntPtr h) { var s = new StringBuilder(80); GetClassNameW(h, s, 80); return s.ToString(); }
    public static string Text(IntPtr h) { int n = (int)Send(h, 0x000E, IntPtr.Zero, IntPtr.Zero); var s = new StringBuilder(n + 2); SendMessageW(h, 0x000D, (IntPtr)(n + 1), s); return s.ToString(); }
    public static void Put(IntPtr h, string t) { SendMessageW(h, 0x000C, IntPtr.Zero, t); }
    public static IntPtr[] Tops(int pid) { var l = new List<IntPtr>();
        EnumWindows(delegate(IntPtr h, IntPtr p) { int o; GetWindowThreadProcessId(h, out o); if (o == pid) l.Add(h); return true; }, IntPtr.Zero); return l.ToArray(); }
    public static IntPtr[] Kids(IntPtr w) { var l = new List<IntPtr>(); EnumChildWindows(w, delegate(IntPtr h, IntPtr p) { l.Add(h); return true; }, IntPtr.Zero); return l.ToArray(); }
    public static IntPtr Child(IntPtr w, int id) { foreach (IntPtr h in Kids(w)) if (GetDlgCtrlID(h) == id) return h; return IntPtr.Zero; }
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)] public struct SI { public int cb; public string r, desk, title;
        public int x, y, w, h, cx, cy, fill, flags; public short show, r2; public IntPtr r3, i, o, e; }
    [StructLayout(LayoutKind.Sequential)] public struct PI { public IntPtr proc, thread; public int pid, tid; }
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern bool CreateProcessW(string app, StringBuilder cmd,
        IntPtr pa, IntPtr ta, bool inherit, int flags, IntPtr env, string dir, ref SI si, out PI pi);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    public static int Start(string exe, string args, string dir) {       // shown without taking the focus
        SI si = new SI(); si.cb = Marshal.SizeOf(typeof(SI)); si.flags = 1; si.show = 4; PI pi;
        if (!CreateProcessW(null, new StringBuilder("\"" + exe + "\" " + args), IntPtr.Zero, IntPtr.Zero, false, 0, IntPtr.Zero, dir, ref si, out pi))
            throw new System.ComponentModel.Win32Exception();
        CloseHandle(pi.thread); CloseHandle(pi.proc); return pi.pid; }
}
'@
}
$script:Key = "HKCU:\Software\lbe-mini-gpsdo-control-test-$Channel"
$script:bad = 0; $script:started = @()

# The control numbers, read from the source so that they stay right when others are added.
$script:Id = @{}
foreach ($x in Get-ChildItem "$Repo\core\*.h", "$Repo\gui\*.c") { if ([IO.File]::ReadAllText($x.FullName) -match '\bFAV_MAX\s*=?\s*(\d+)') { $script:Id['FAV_MAX'] = [int]$Matches[1] } }
foreach ($src in @('gui\lbe-mini-gpsdo-control.c', 'ID_DEVICE = 100'), @('gui\pages-alerts.c', 'ID_AL_FORMAT = '), @('gui\pages-dialog.c', 'ID_PLANS = '), @('gui\lbe-mini-gpsdo-control.c', 'PG_HOME'), @('gui\pages-alerts.c', 'N_HOLD,')) {
    $text = [IO.File]::ReadAllText("$Repo\$($src[0])") -replace '(?s)/\*.*?\*/', ''
    if ($text -notmatch "(?s)enum \{\s*($([regex]::Escape($src[1])).*?)\}") { throw "no enum with $($src[1])" }
    $v = -1
    foreach ($e in $Matches[1] -split ',') {
        if ($e -notmatch '(\w+)\s*(?:=\s*(.+))?') { continue }
        $name = $Matches[1]
        if ($Matches[2]) { $v = 0; foreach ($t in $Matches[2].Trim() -split '\s*\+\s*') { $v += $(if ($t -match '^\d+$') { [int]$t } elseif ($script:Id.ContainsKey($t)) { $script:Id[$t] } else { throw "no number for $t" }) } } else { $v++ }
        $script:Id[$name] = $v
    }
}
foreach ($n in @($script:Id.Keys | Where-Object { $_ -clike 'N_*' })) { $script:Id[$n] += $script:Id['ID_NUM'] }

function Log($s) { Write-Output $s; Add-Content -Encoding utf8 "$Out\test.log" $s }
function Check($name, $ok) { if ($ok) { Log "ok    $name" } else { Log "FAIL  $name"; $script:bad++ } }
function New-Part([string]$Name) {
    if (Test-Path $script:Key) { Remove-Item $script:Key -Recurse }
    $script:Dir = "$Out\$Name"
    if (Test-Path $script:Dir) { Remove-Item $script:Dir -Recurse -Force }
    foreach ($d in 'tmp', 'data', 'hist', 'home') { New-Item -ItemType Directory -Force "$($script:Dir)\$d" | Out-Null }
    Get-ChildItem env:GPSDO_* | Remove-Item
    $env:TMP = "$($script:Dir)\tmp"; $env:TEMP = $env:TMP; $env:HOME = "$($script:Dir)\home"
    $env:XDG_CONFIG_HOME = $env:HOME; $env:XDG_DATA_HOME = $env:HOME; $env:XDG_STATE_HOME = $env:HOME; $env:XDG_CACHE_HOME = $env:HOME
    $env:GPSDO_DATA_DIR = "$($script:Dir)\data"; $env:GPSDO_SIM = '1'; $env:GPSDO_SIM_CHANNEL = $Channel
    Log "--- $Name"
}
function Save([string]$Name, $Value) {                     # a setting as an earlier run would have left it
    if (-not (Test-Path $script:Key)) { New-Item $script:Key | Out-Null }
    New-ItemProperty $script:Key -Name $Name -Value $Value -PropertyType $(if ($Value -is [int]) { 'DWord' } else { 'String' }) -Force | Out-Null
}
function Saved([string]$Name) { (Get-ItemProperty $script:Key -ErrorAction SilentlyContinue).$Name }
function Until([scriptblock]$Is, [double]$s = 15) { $end = (Get-Date).AddSeconds($s); do { if (& $Is) { return $true }; Start-Sleep -Milliseconds 150 } while ((Get-Date) -lt $end); return $false }
function App([string[]]$a = @(), [switch]$NoWait, [string]$Use = $Exe) {
    $q = (@('--sim', '--history-dir', "$($script:Dir)\hist") + $a | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }) -join ' '
    $p = Get-Process -Id ([W1]::Start($Use, $q, "$($script:Dir)\tmp")); $null = $p.Handle
    $script:started += $p
    $m = [IntPtr]::Zero
    $end = (Get-Date).AddSeconds(15)
    while ($m -eq [IntPtr]::Zero -and (Get-Date) -lt $end -and -not $p.HasExited) {
        Start-Sleep -Milliseconds 100
        foreach ($h in [W1]::Tops($p.Id)) { if ([W1]::Class($h) -eq 'MiniGpsMain' -and [W1]::IsWindowVisible($h)) { $m = $h } }
    }
    if ($m -eq [IntPtr]::Zero) { throw 'the window did not come up' }
    $p | Add-Member Main $m
    if (-not $NoWait) { Until { (Text $p 'ID_OUTPUT') -and [W1]::IsWindowEnabled((Ctl $p 'ID_BLINK')) } 10 | Out-Null }
    return $p
}
function Ctl($p, $name) { if ($null -eq $script:Id[$name]) { throw "no number for $name" }; $h = [W1]::Child($p.Main, $script:Id[$name]); if ($h -eq [IntPtr]::Zero) { throw "no control $name ($($script:Id[$name]))" }; return $h }
function Text($p, $name) { [W1]::Text((Ctl $p $name)) }
function Enabled($p, $name) { [W1]::IsWindowEnabled((Ctl $p $name)) }
function Command($p, $id, $code = 0, $h = [IntPtr]::Zero) { [W1]::Send($p.Main, 0x111, [IntPtr](($code -shl 16) -bor $id), $h) | Out-Null }
function Set-Box($p, $name, $text) { $h = Ctl $p $name; [W1]::Put($h, $text); Command $p $script:Id[$name] 0x200 $h }          # as leaving the box
function Is-Checked($p, $name) { [int][W1]::Send((Ctl $p $name), 0xF0, [IntPtr]::Zero, [IntPtr]::Zero) -eq 1 }
function Click($p, $name) { [W1]::Send((Ctl $p $name), 0xF5, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null }
function Post-Click($p, $name) { [W1]::Post((Ctl $p $name), 0xF5, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null }                  # opens a dialog
function Pick($p, $name, [int]$i) { $h = Ctl $p $name; [W1]::Send($h, 0x14E, [IntPtr]$i, [IntPtr]::Zero) | Out-Null; Command $p $script:Id[$name] 1 $h }
function Page($p, $name) { Command $p ($script:Id['ID_NAV'] + $script:Id[$name]); Start-Sleep -Milliseconds 300 }
function Say($p, $line) { [W1]::Put((Ctl $p 'ID_INPUT'), $line); Command $p $script:Id['ID_RUN'] }
function All($p) { ([W1]::Kids($p.Main) | ForEach-Object { [W1]::Text($_) }) -join "`n" }                                # every text of the window
function Seen($p) { ([W1]::Kids($p.Main) | Where-Object { [W1]::IsWindowVisible($_) } | ForEach-Object { [W1]::Text($_) }) -join "`n" }
function Term($p) { ([W1]::Kids($p.Main) | Where-Object { [W1]::Class($_) -like 'RICHEDIT*' } | ForEach-Object { [W1]::Text($_) }) -join "`n" }
function Events { $f = "$($script:Dir)\data\events.csv"; if (Test-Path $f) { @(Get-Content $f -Encoding utf8) } else { @() } }
function Count-Events($regex) { @(Events | Where-Object { $_ -match $regex }).Count }
function Dialog($p, [double]$s = 8) {
    $script:dlg = [IntPtr]::Zero
    Until { foreach ($h in [W1]::Tops($p.Id)) { if ([W1]::Class($h) -eq '#32770' -and [W1]::IsWindowVisible($h)) { $script:dlg = $h } }; $script:dlg -ne [IntPtr]::Zero } $s | Out-Null
    return $script:dlg
}
function Answer([IntPtr]$h, [int]$id) { [W1]::Post($h, 0x111, [IntPtr]$id, [W1]::Child($h, $id)) | Out-Null }
function Cancelled($p, [string]$title) {                   # a file dialog: right title, then Cancel. NEVER Save: it opens in the
    $h = Dialog $p                                         # user's Documents, and a name put into its box by message is ignored.
    if ($h -eq [IntPtr]::Zero) { return $false }           # Saving is tested with gui-test.exe and GPSDO_TEST_SAVE instead.
    $ok = [W1]::Text($h) -eq $title; Start-Sleep -Milliseconds 700
    Answer $h 2
    return ($ok -and (Until { -not [W1]::IsWindowVisible($h) } 8))
}
function Rows($p, [int]$n = 3) { [W1]::Rows((Ctl $p 'ID_EV_LIST'), $n) }                                                  # the list's first rows as a screen reader gets them
function Reader-Name($p, $name) { [W1]::ReaderName((Ctl $p $name)) }                                                       # by MSAA, as screen readers name a Win32 control
function Shot($p, $file, [int]$w = 0, [int]$h = 0) {
    if ($w) {                                               # from the corner of its screen: a part beyond the edge is not drawn
        $at = [Windows.Forms.Screen]::FromHandle($p.Main).WorkingArea
        [W1]::SetWindowPos($p.Main, [IntPtr]::Zero, $at.X, $at.Y, $w, $h, 0x14) | Out-Null; Start-Sleep -Milliseconds 600
    }
    [W1]::Send($p.Main, 0x127, [IntPtr]0x10001, [IntPtr]::Zero) | Out-Null; [W1]::Send($p.Main, 0x86, [IntPtr]1, [IntPtr]::Zero) | Out-Null
    [W1]::RedrawWindow($p.Main, [IntPtr]::Zero, [IntPtr]::Zero, 0x585) | Out-Null; Start-Sleep -Milliseconds 500
    $f = New-Object W1+RECT; [W1]::DwmGetWindowAttribute($p.Main, 9, [ref]$f, 16) | Out-Null
    $r = New-Object W1+RECT; [W1]::GetWindowRect($p.Main, [ref]$r) | Out-Null
    # Now and then a picture taken soon after a change of page lacks a part (a frame, one line of a text), and the next one
    # has it again: take it again until three in a row are the same, 12 at most.
    $all = $null; $same = 0; $was = ''
    for ($turn = 0; $turn -lt 12 -and $same -lt 2; $turn++) {
        if ($all) { $all.Dispose(); Start-Sleep -Milliseconds 250 }
        $all = New-Object Drawing.Bitmap ($r.R - $r.L), ($r.B - $r.T)
        $g = [Drawing.Graphics]::FromImage($all); $dc = $g.GetHdc(); [W1]::PrintWindow($p.Main, $dc, 2) | Out-Null; $g.ReleaseHdc($dc); $g.Dispose()
        $m = New-Object IO.MemoryStream; $all.Save($m, [Drawing.Imaging.ImageFormat]::Bmp); $now = [BitConverter]::ToString([Security.Cryptography.MD5]::Create().ComputeHash($m.ToArray())); $m.Dispose()
        if ($now -eq $was) { $same++ } else { $same = 0 }; $was = $now
    }
    $cut = New-Object Drawing.Rectangle ($f.L + 4 - $r.L), ($f.T + 4 - $r.T), ($f.R - $f.L - 8), ($f.B - $f.T - 8)
    $b = $all.Clone($cut, $all.PixelFormat); $b.Save($file); Write-Output "$file $($b.Width)x$($b.Height)"; $b.Dispose(); $all.Dispose()
}
function Close-App($p) {
    if (-not $p.HasExited) { [W1]::Post($p.Main, 0x10, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null }
    if ($p.WaitForExit(10000)) { return $true }
    Stop-Process -Id $p.Id -Force; return $false
}
function Run-Cli([string[]]$a, [string]$file) {            # the command line in the background, its text to <file>
    $q = Start-Process $Cli -ArgumentList (@('--sim') + $a) -PassThru -WindowStyle Hidden -WorkingDirectory "$($script:Dir)\tmp" -RedirectStandardOutput $file -RedirectStandardError "$file.err"
    $null = $q.Handle; $script:started += $q; return $q
}
function End-All {                                         # only what this script started, by its number
    foreach ($x in $script:started) { if (-not $x.HasExited) { Stop-Process -Id $x.Id -Force; $x.WaitForExit(3000) | Out-Null } }
    if (Test-Path $script:Key) { Remove-Item $script:Key -Recurse }
}
New-Item -ItemType Directory -Force $Out | Out-Null
& "$Repo\docs\test-screen.ps1" -Watch | Out-Null
