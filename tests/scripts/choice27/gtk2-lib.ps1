# gtk2-lib.ps1 - helpers of app-gtk2.ps1; dot-source it. Simulator only: Set-Env sets GPSDO_SIM=1 and a channel, App and
# Run-Cli add --sim. No real mouse or keyboard: clicks and keys are messages posted to the app's own windows, pictures are
# PrintWindow. Unlike phase7/gtk-lib.ps1 it does not read the user's registry key or files.
#   Set-Env <dir> <channel> <build>   Settings <lines>   App <args>   Run-Cli <name> <line>   Wait-Cli <q> <s>   Text <name>
#   Layout <p>   Label <p> <control>   Until <p> <control> <regex> <s>   Has <p> <control>
#   Click <p> <control>   Click-At <h> <x> <y>   Keys <h> <text>   Key <h> <vk>   Alert <p>   Alert-Button <h> <i> <n>
#   Shot <p> <file> [<h>]   Close-App <p>   Check <text> <ok> [<detail>]
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
if (-not ('G2' -as [type])) {
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class G2 {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] static extern bool ScreenToClient(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] static extern uint MapVirtualKeyW(uint c, uint t);
    [DllImport("user32.dll")] static extern short VkKeyScanW(char c);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint f);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint f);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetClassNameW(IntPtr h, System.Text.StringBuilder s, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, System.Text.StringBuilder s, int n);
    [DllImport("dwmapi.dll")] public static extern int DwmGetWindowAttribute(IntPtr h, int a, out RECT r, int size);
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)] struct SI {
        public int cb; public string r, desk, title; public int x, y, w, h, cx, cy, fill, flags; public short show, r2; public IntPtr r3, i, o, e; }
    [StructLayout(LayoutKind.Sequential)] struct PI { public IntPtr proc, thread; public int pid, tid; }
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern bool CreateProcessW(string app,
        System.Text.StringBuilder cmd, IntPtr pa, IntPtr ta, bool inherit, int flags, IntPtr env, string dir, ref SI si, out PI pi);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    delegate bool EnumProc(IntPtr h, IntPtr p);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc f, IntPtr p);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out int pid);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    public static string Class(IntPtr h) { var s = new System.Text.StringBuilder(200); GetClassNameW(h, s, 200); return s.ToString(); }
    public static string Title(IntPtr h) { var s = new System.Text.StringBuilder(200); GetWindowTextW(h, s, 200); return s.ToString(); }
    public static IntPtr[] Windows(int pid) {
        var l = new System.Collections.Generic.List<IntPtr>();
        EnumWindows(delegate(IntPtr h, IntPtr p) { int o; GetWindowThreadProcessId(h, out o); if (o == pid && IsWindowVisible(h)) l.Add(h); return true; }, IntPtr.Zero);
        return l.ToArray();
    }
    public static int Start(string exe, string args, string dir) {
        SI si = new SI(); si.cb = Marshal.SizeOf(typeof(SI)); si.flags = 1; si.show = 4;   // SW_SHOWNOACTIVATE
        PI pi; var cmd = new System.Text.StringBuilder("\"" + exe + "\" " + args);
        if (!CreateProcessW(null, cmd, IntPtr.Zero, IntPtr.Zero, false, 0, IntPtr.Zero, dir, ref si, out pi)) throw new System.ComponentModel.Win32Exception();
        CloseHandle(pi.thread); CloseHandle(pi.proc); return pi.pid;
    }
    public static void Click(IntPtr h, int x, int y) {
        POINT p; p.X = x; p.Y = y; ScreenToClient(h, ref p);
        IntPtr l = (IntPtr)(((p.Y & 0xffff) << 16) | (p.X & 0xffff));
        PostMessageW(h, 0x0200, IntPtr.Zero, (IntPtr)((long)l + 2));       // GDK drops a move to where it saw the pointer last
        PostMessageW(h, 0x0200, IntPtr.Zero, l); PostMessageW(h, 0x0201, (IntPtr)1, l); PostMessageW(h, 0x0202, IntPtr.Zero, l);
    }
    public static void Key(IntPtr h, int vk) {
        long scan = MapVirtualKeyW((uint)vk, 0);
        PostMessageW(h, 0x0100, (IntPtr)vk, (IntPtr)(scan << 16 | 1));
        PostMessageW(h, 0x0101, (IntPtr)vk, (IntPtr)(scan << 16 | 0xC0000001L));
    }
    public static void Keys(IntPtr h, string s) { foreach (char c in s) Key(h, VkKeyScanW(c) & 0xff); }     // lower case, digits, point, minus
}
'@
}
$script:Repo = (Resolve-Path "$PSScriptRoot\..\..\..").Path
$script:Screen = & "$script:Repo\docs\test-screen.ps1" -Watch
$script:bad = 0; $script:started = @(); $script:n = 0
function Check([string]$what, $ok, [string]$detail = '') {
    if ($ok) { Write-Output "ok    $what" } else { $script:bad = 1; Write-Output "FAIL  $what"; if ($detail) { Write-Output "      $detail" } }
}
function Set-Env([string]$Dir, [string]$Channel, [string]$Build) {
    if (Test-Path $Dir) { Remove-Item $Dir -Recurse -Force }
    foreach ($d in 'tmp', 'config\gtk-4.0', 'data', 'state', 'cache', 'home', 'core', 'history') { New-Item -ItemType Directory -Force "$Dir\$d" | Out-Null }
    Get-ChildItem env:GPSDO_* | ForEach-Object { Remove-Item "env:$($_.Name)" }
    $env:TMP = "$Dir\tmp"; $env:TEMP = "$Dir\tmp"; $env:HOME = "$Dir\home"; $env:GPSDO_DATA_DIR = "$Dir\core"
    $env:XDG_CONFIG_HOME = "$Dir\config"; $env:XDG_DATA_HOME = "$Dir\data"; $env:XDG_STATE_HOME = "$Dir\state"
    $env:XDG_CACHE_HOME = "$Dir\cache"; $env:XDG_RUNTIME_DIR = "$Dir\tmp"
    $env:GPSDO_SIM = '1'; $env:GPSDO_SIM_CHANNEL = $Channel; $env:GSK_RENDERER = 'cairo'
    $env:DBUS_SESSION_BUS_ADDRESS = 'disabled:'     # GLib on Windows shares one bus per user, and a second HOME waits at its login
    $env:PATH = "C:\msys64\ucrt64\bin;$Build\zlib-name;C:\Windows\System32;C:\Windows;C:\Windows\System32\WindowsPowerShell\v1.0"
    # without the shadow of GTK's own frame, which PrintWindow gives as a black margin
    Set-Content -Encoding ascii "$Dir\config\gtk-4.0\gtk.css" 'window.csd, window.csd:backdrop { box-shadow: none; margin: 0; }'
    $script:Dir = $Dir
}
# writes the app's settings file, for keys that --set may not take
function Settings([string[]]$lines) {
    New-Item -ItemType Directory -Force "$script:Dir\config\lbe-mini-gpsdo-control-gtk" | Out-Null
    [IO.File]::WriteAllText("$script:Dir\config\lbe-mini-gpsdo-control-gtk\gtk.ini", "[settings]`n" + ($lines -join "`n") + "`n")
}
function App([string[]]$a, [string]$Size = '1280x900') {
    $script:n++
    $file = "$script:Dir\layout$script:n.txt"
    $env:GPSDO_GTK_LAYOUT = $file
    $all = @('--sim', '--size', $Size, '--history-dir', "$script:Dir\history") + $a
    $line = ($all | ForEach-Object { if ($_ -match '\s' -or $_ -eq '') { '"' + $_ + '"' } else { $_ } }) -join ' '
    $p = Get-Process -Id ([G2]::Start($Gtk, $line, "$script:Dir\tmp"))
    $env:GPSDO_GTK_LAYOUT = $null
    $null = $p.Handle
    $script:started += $p
    $end = (Get-Date).AddSeconds(30); $h = $null
    while ((Get-Date) -lt $end -and -not $p.HasExited -and -not ($h -and (Test-Path $file))) {
        Start-Sleep -Milliseconds 100
        $h = [G2]::Windows($p.Id) | Where-Object { [G2]::Title($_) -like 'LBE-Mini GPSDO Control*' } | Select-Object -First 1
    }
    if ($p.HasExited) { throw "the app ended at once: $line" }
    if (-not $h) { throw "the app has no window: $line" }
    if ($script:Screen) { $w = $script:Screen.WorkingArea; [G2]::SetWindowPos($h, [IntPtr]::Zero, $w.Left + 20, $w.Top + 20, 0, 0, 0x0015) | Out-Null }
    $p | Add-Member LayoutFile $file; $p | Add-Member Main $h
    return $p
}
function Run-Cli([string]$Name, [string]$Line) {
    $q = Start-Process $Cli -ArgumentList "--sim $Line" -PassThru -WindowStyle Hidden -WorkingDirectory "$script:Dir\tmp" `
         -RedirectStandardOutput "$script:Dir\$Name.out" -RedirectStandardError "$script:Dir\$Name.err"
    $null = $q.Handle; $script:started += $q; return $q
}
function Wait-Cli($q, [int]$s = 20) { if (-not $q.WaitForExit($s * 1000)) { Stop-Process -Id $q.Id -Force; return 'timeout' }; return $q.ExitCode }
function Text([string]$Name) { return "$(Get-Content "$script:Dir\$Name.out" -Raw)$(Get-Content "$script:Dir\$Name.err" -Raw)" }
function Layout($p) {
    $l = @{}; $lines = $null
    for ($try = 0; $try -lt 40 -and -not $lines; $try++) { try { $lines = Get-Content $p.LayoutFile -Encoding UTF8 -ErrorAction Stop } catch { Start-Sleep -Milliseconds 80 } }
    if (-not $lines) { return $l }
    $r = New-Object G2+RECT; [G2]::GetWindowRect($p.Main, [ref]$r) | Out-Null
    $f = $lines[0] -split ' '; $k = [double]$f[3]; $x0 = [double]$f[1]; $y0 = [double]$f[2]; $h = $p.Main
    $l['page'] = $f[5]
    foreach ($line in $lines | Select-Object -Skip 1) {
        $head, $text = $line -split ' \| ', 2
        $a = $head -split ' '
        if ($a.Count -lt 5) { continue }
        if ($a[0] -eq 'dialog') {                                   # from here on by the dialog's own corner
            $h = [G2]::Windows($p.Id) | Where-Object { [G2]::Title($_) -eq $text } | Select-Object -First 1
            $x0 = [double]$a[1]; $y0 = [double]$a[2]
            if ($h) { [G2]::GetWindowRect($h, [ref]$r) | Out-Null }
        }
        $l[$a[0]] = @{ X = [int]($r.L + ($x0 + [double]$a[1] + [double]$a[3] / 2) * $k); Y = [int]($r.T + ($y0 + [double]$a[2] + [double]$a[4] / 2) * $k)
                       W = [double]$a[3]; H = [double]$a[4]; L = [double]$a[1]; T = [double]$a[2]; Text = $text; Window = $h }
    }
    return $l
}
function Label($p, $c) { $l = Layout $p; if ($l[$c]) { return $l[$c].Text } else { return '' } }
function Has($p, $c) { $l = Layout $p; return $null -ne $l[$c] }
function Until($p, $c, $regex, [double]$s = 15) {
    $end = (Get-Date).AddSeconds($s)
    do { $t = Label $p $c; if ($t -match $regex) { break }; Start-Sleep -Milliseconds 150 } while ((Get-Date) -lt $end)
    return $t
}
function Until-Gone($p, $c, [double]$s = 5) {
    $end = (Get-Date).AddSeconds($s)
    do { if (-not (Has $p $c)) { return $true }; Start-Sleep -Milliseconds 150 } while ((Get-Date) -lt $end)
    return $false
}
function Click($p, $c, [double]$s = 5) {
    $end = (Get-Date).AddSeconds($s)
    do { $l = Layout $p; if ($l[$c]) { break }; Start-Sleep -Milliseconds 150 } while ((Get-Date) -lt $end)
    if (-not $l[$c]) { throw "no control $c in view" }
    [G2]::Click($l[$c].Window, $l[$c].X, $l[$c].Y)
}
function Type-In($p, $c, [string]$text) {                                  # instead of what is in the box
    Click $p $c; Start-Sleep -Milliseconds 250
    $l = (Layout $p)[$c]
    [G2]::Key($l.Window, 0x23); for ($i = $l.Text.Length; $i -gt 0; $i--) { [G2]::Key($l.Window, 8) }
    $null = Until $p $c '^$' 3
    [G2]::Keys($l.Window, $text)
    $null = Until $p $c ('^' + [regex]::Escape($text) + '$') 3
}
# GTK's own question windows, which the app does not list; a drop-down's list has the program's name as its title
function Alert($p, [double]$s = 8) {
    $end = (Get-Date).AddSeconds($s)
    do {
        foreach ($h in [G2]::Windows($p.Id)) {
            if ($h -eq $p.Main -or [G2]::Class($h) -eq 'PseudoConsoleWindow' -or [G2]::Title($h) -in 'Other plans', 'My frequencies', 'Self-test', 'lbe-mini-gpsdo-control-gtk.exe') { continue }
            $r = New-Object G2+RECT; [G2]::GetWindowRect($h, [ref]$r) | Out-Null
            if ($r.R - $r.L -gt 100 -and $r.B - $r.T -gt 60) { Start-Sleep -Milliseconds 700; return $h }
        }
        Start-Sleep -Milliseconds 150
    } while ((Get-Date) -lt $end)
    return [IntPtr]::Zero
}
function Alert-Button([IntPtr]$h, [int]$i, [int]$n) {
    $r = New-Object G2+RECT; [G2]::DwmGetWindowAttribute($h, 9, [ref]$r, 16) | Out-Null
    [G2]::Click($h, [int]($r.L + ($r.R - $r.L) * ($i + 0.5) / $n), $r.B - 24)
}
function Shot($p, [string]$file, [IntPtr]$h = [IntPtr]::Zero) {
    if ($h -eq [IntPtr]::Zero) { $h = $p.Main }
    $fr = New-Object G2+RECT; [G2]::DwmGetWindowAttribute($h, 9, [ref]$fr, 16) | Out-Null
    $wr = New-Object G2+RECT; [G2]::GetWindowRect($h, [ref]$wr) | Out-Null
    $all = New-Object System.Drawing.Bitmap(($wr.R - $wr.L), ($wr.B - $wr.T))
    $g = [System.Drawing.Graphics]::FromImage($all); $dc = $g.GetHdc()
    [G2]::PrintWindow($h, $dc, 2) | Out-Null
    $g.ReleaseHdc($dc); $g.Dispose()
    $all.Save($file, [System.Drawing.Imaging.ImageFormat]::Png); $all.Dispose()
}
function Close-App($p) {
    if ($p.HasExited) { return $true }
    [G2]::PostMessageW($p.Main, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null     # WM_CLOSE
    if ($p.WaitForExit(10000)) { return $true }
    Stop-Process -Id $p.Id -Force
    return $false
}
function End-Part {
    foreach ($x in $script:started) { if (-not $x.HasExited) { Check "process $($x.Id) was left over" $false; Stop-Process -Id $x.Id -Force } }
}
function Get-Json([int]$port, [string]$path = '/status') { return (New-Object System.Net.WebClient).DownloadString("http://127.0.0.1:$port$path") }
