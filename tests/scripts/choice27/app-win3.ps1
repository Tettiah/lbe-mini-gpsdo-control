# The Windows app: what the review of the merged app looked for, on the simulator (rules and helpers: app-win1-lib.ps1).
# Prints one line per check and RESULT: PASS or how many failed; about six minutes.
# usage: powershell -NoProfile -ExecutionPolicy Bypass -File app-win3.ps1 [-Exe gui.exe] [-Cli cli.exe] [-Out folder] [-Only start,jobs,...] [-Channel w3] [-Port 23640, and the next one]
param([string]$Exe, [string]$Cli, [string]$Out, [string]$Only, [string]$Channel = 'w3', [int]$Port = 23640)
. "$PSScriptRoot\app-win1-lib.ps1" -Exe $Exe -Cli $Cli -Out $Out -Channel $Channel
Remove-Item "$Out\test.log", "$Out\hooks.txt" -ErrorAction SilentlyContinue
if (-not ('W3' -as [type])) { Add-Type 'using System; using System.Runtime.InteropServices; public static class W3 { [DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr h); [DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr h); [DllImport("user32.dll")] public static extern int GetGuiResources(IntPtr h, int what); [DllImport("user32.dll")] public static extern int GetWindowLongW(IntPtr h, int i); }' }
$hook = $Port; $ubx = $Port + 1
$parts = if ($Only) { $Only -split ',' } else { 'start', 'ubx', 'jobs', 'wait', 'exact', 'lockoff', 'gone', 'reports', 'names', 'leaks', 'close', 'hide', 'copies', 'queue',
    'drive', 'choose', 'antenna', 'selftest', 'numbers', 'nosave', 'pane', 'border' }
function Hooks { if (Test-Path "$Out\hooks.txt") { @(Get-Content "$Out\hooks.txt" -Encoding utf8 | Select-Object -Skip $script:hooked) } else { @() } }
function New-Hooks { $script:hooked = 0; $script:hooked = @(Hooks).Count }
function Count-In($list, $regex) { @($list | Where-Object { $_ -match $regex }).Count }
function Listens($port) { [bool](Get-NetTCPConnection -LocalPort $port -State Listen -ErrorAction SilentlyContinue) }
function Yes($p) { $d = Dialog $p; if ($d -eq [IntPtr]::Zero) { return $false }; Answer $d 6; return $true }
function Own-Dialog($p) {                                  # a dialog of the app, not one of Windows
    $script:own = [IntPtr]::Zero
    Until { foreach ($h in [W1]::Tops($p.Id)) { if ([W1]::Class($h) -eq 'MiniGpsDialog' -and [W1]::IsWindowVisible($h)) { $script:own = $h } }; $script:own -ne [IntPtr]::Zero } 5 | Out-Null
    return $script:own
}
function Row($p, $label) { $k = [W1]::Kids($p.Main); for ($i = 0; $i -lt $k.Count - 1; $i++) { if ([W1]::Text($k[$i]) -eq $label) { return [W1]::Text($k[$i + 1]) } } }

function Test-Start {                                      # settings of version 1.0.3, and what is said at the start
    New-Part 'start'
    Save 'ActCommand' 'cmd /c rem'; Save 'ActWebhook' 'http://127.0.0.1:9/x'; Save 'ActEventLog' 0
    $p = App @('--ubx', '99999')
    Check 'command and address of the version before are on the new page' ((Text $p 'ID_RUNCMD') -eq 'cmd /c rem' -and (Text $p 'ID_HOOK') -eq 'http://127.0.0.1:9/x')
    Page $p 'PG_AUTO'
    Check 'a wrong port of --ubx is still said once the window is there' ((Seen $p) -match 'port' -and (Seen $p) -match '65535')
    Close-App $p | Out-Null
    Check 'and both are still saved' ((Saved 'ActCommand') -eq 'cmd /c rem' -and (Saved 'ActWebhook') -eq 'http://127.0.0.1:9/x')
}

function Test-Ubx {                                        # the UBX server of the terminal, and the position is hidden while it runs
    New-Part 'ubx'
    $p = App; Say $p "ubx -p $ubx"
    Check 'the server of the terminal runs' (Until { Listens $ubx } 10)
    Click $p 'ID_SET_HIDE'
    Check 'hiding the position ends it' (Until { -not (Listens $ubx) } 5)
    Check 'and the terminal says why' (Until { (Term $p) -match 'cannot run while the position is hidden' } 3)
    Close-App $p | Out-Null
}

function Test-Jobs {                                       # a fault while a command of the terminal reads the data
    New-Part 'jobs'; New-Hooks
    $env:GPSDO_SIM_FAULT = '9,7'; Save 'AlertHold' 1; Save 'ActWebhook' "http://127.0.0.1:$hook/j"
    $p = App; Say $p "log -o `"$Dir\log.csv`""
    Check 'log runs' (Until { Test-Path "$Dir\log.csv" } 10)
    Check 'the loss is in the event log' (Until { (Count-Events 'app,signal,"GPS signal lost, holdover') -eq 1 } 15)
    Check 'and the return' (Until { (Count-Events 'app,signal,GPS signal back after') -eq 1 } 15)
    Check 'the terminal shows the loss and the return' (Until { (Term $p) -match 'ALERT +GPS signal lost' -and (Term $p) -match 'GPS signal back' } 8); Start-Sleep 1    # log waits 3 s, the app 1 s
    Check 'each once' (([regex]::Matches((Term $p), 'ALERT +GPS signal lost')).Count -eq 1 -and ([regex]::Matches((Term $p), 'GPS signal back')).Count -eq 1)
    Check 'each was sent once' ((Count-In (Hooks) 'POST /j .*ALERT +GPS signal lost') -eq 1 -and (Count-In (Hooks) 'POST /j .*GPS signal back') -eq 1)
    Command $p $Id['ID_STOP']; Check 'the app closes' (Close-App $p)
}

function Test-Wait {                                       # the PLL does not lock after a write; meanwhile the output is wanted off
    New-Part 'wait'
    $env:GPSDO_SIM_RELOCK = '60'
    $p = App @('--freq', '28.8M'); Post-Click $p 'ID_WRITE'; $null = Yes $p
    Check 'the command waits for the lock' (Until { (All $p) -match 'Waiting for the PLL to lock' } 10)
    Post-Click $p 'ID_OUTPUT'; $null = Yes $p
    Check 'output off does not wait for it' (Until { (Count-Events ',app,output,output switched off') -eq 1 } 5)
    Check 'the box and the line follow' (Until { -not (Is-Checked $p 'ID_OUTPUT') -and (All $p) -match 'Output off, verified' } 5)
    Close-App $p | Out-Null
    New-Part 'wait2'                                         # both changes are queued before the first one begins
    $env:GPSDO_SIM_RELOCK = '60'
    $p = App @('--freq', '28.8M', '--exec', 'antenna -t 10'); Post-Click $p 'ID_WRITE'; $d = Dialog $p; $first = Yes $p
    $null = Until { -not [W1]::IsWindowVisible($d) } 5; Post-Click $p 'ID_OUTPUT'
    Check 'both questions are answered' ($first -and (Yes $p))
    Check 'neither change has begun yet' ((Count-Events ',app,setting,') -eq 0)
    Check 'the first is written' (Until { (Count-Events ',app,setting,frequency set to 28.8 MHz') -eq 1 } 20)
    Check 'output off behind it does not wait for the lock either' (Until { (Count-Events ',app,output,output switched off') -eq 1 } 5)
    Close-App $p | Out-Null
}

function Test-Exact {                                      # no rounded frequency
    New-Part 'exact'; New-Hooks
    $env:GPSDO_SIM_HEARTBEAT = '5'; Save 'Heartbeat' 24
    $p = App @('--freq', '1234.56789'); Post-Click $p 'ID_WRITE'; $null = Yes $p
    Check 'written' (Until { (All $p) -match 'Written and verified\. Output is now 1234\.56789 Hz' } 10)
    Check "event: $((Events)[-1])" (Until { (Count-Events ',app,setting,frequency set to 1234\.56789 Hz') -eq 1 } 3)
    $t = Get-Date; $ok = Until { (All $p) -match 'Running on the device\s+Output +1234\.56789 Hz' } 12
    Check "the plan in the device, $([int]((Get-Date) - $t).TotalSeconds) s later" $ok                      # read back once the lock is there
    Page $p 'PG_AUTO'; Set-Box $p 'ID_HTTP_PORT' "$ubx"; Click $p 'ID_HTTP'
    $script:json = ''; $null = Until { try { $script:json = [string](Invoke-WebRequest -UseBasicParsing -TimeoutSec 3 "http://127.0.0.1:$ubx/status").Content } catch { }; $script:json -match 'frequency_hz' } 5
    Check 'the status server' ($script:json -match '"frequency_hz": 1234\.567890000,')
    Check 'still running' (Until { (Term $p) -match 'still running: .*output 1234\.56789 Hz on' } 12)
    Close-App $p | Out-Null
}

function Test-Lockoff {
    New-Part 'lockoff'
    $env:GPSDO_SIM_MINUTE = '1'; $env:GPSDO_SIM_FAULT = '7,9'; Save 'LockOffMin' 2; Save 'AlertHold' 0
    $p = App
    Check 'the lock is lost' (Until { (Count-Events ',app,lock,PLL UNLOCKED') -eq 1 } 15); Start-Sleep 4
    Check 'switched off, the rule does nothing' ((Is-Checked $p 'ID_OUTPUT') -and (Count-Events 'output') -eq 0)
    Click $p 'ID_AL_OFF'; Start-Sleep -Milliseconds 700; Click $p 'ID_AL_OFF'; Start-Sleep 3
    Check 'nor on and off again' ((Is-Checked $p 'ID_OUTPUT') -and (Count-Events 'output') -eq 0)
    Close-App $p | Out-Null
    $env:GPSDO_SIM_FAULT = '0,12'; Save 'LockOff' 1                                          # as after a restart: no lock from the start
    $p = App; Start-Sleep 6
    Check 'without a lock since the start it waits for the first one' ((Row $p 'PLL') -eq 'UNLOCKED' -and (Is-Checked $p 'ID_OUTPUT') -and (Count-Events ',app,output') -eq 0)
    Close-App $p | Out-Null
}

function Test-Gone {                                       # what the pages say once the device is gone
    New-Part 'gone'
    $env:GPSDO_SIM_GONE = '12'; $env:GPSDO_SIM_UNPLUGGED = "$Dir\gone"; $env:GPSDO_SIM_HEARTBEAT = '4'; Save 'Heartbeat' 1
    $p = App; Set-Content "$Dir\gone" 'x'; Click $p 'ID_ANTENNA'
    Check 'connected: the rows are filled' (Until { (Row $p 'Ready to use') -match '^Settling' -and (Row $p 'Time accuracy') -match 'estimate' } 9)
    Check 'unplugged' (Until { (Count-Events ',app,disconnected,') -eq 1 } 15); Start-Sleep 1
    Check 'then they are empty' ((Row $p 'Ready to use') -eq '-' -and (Row $p 'Time accuracy') -eq '-' -and (Row $p 'Computer clock') -eq '-' -and (Row $p 'GPS') -eq '-' -and (Row $p 'PLL') -eq '-')
    Check 'nothing can be written' (-not ((Enabled $p 'ID_OUTPUT') -or (Enabled $p 'ID_DRIVE') -or (Enabled $p 'ID_WRITE') -or (Enabled $p 'ID_LOAD') -or (Enabled $p 'ID_ANTENNA')))
    Check 'the antenna test has ended' ((All $p) -match 'The device was disconnected: the test was stopped')
    Check 'still running says so' (Until { (Term $p) -match 'still running: no device' } 8)
    Close-App $p | Out-Null
    foreach ($c in 'log', 'watch') {                         # they say it themselves, and the app says it everywhere else
        New-Part "gone-$c"
        $env:GPSDO_SIM_GONE = '9'; $env:GPSDO_SIM_UNPLUGGED = "$Dir\gone"
        $p = App @('--exec', "$c$(if ($c -eq 'log') { " -o $($Dir -replace '\\', '/')/l.csv" })"); Set-Content "$Dir\gone" 'x'
        $null = Until { (Count-Events ',app,disconnected,') -eq 1 } 20; Start-Sleep 2
        Check "$c, unplugged: once in the events and once in the terminal" ((Count-Events ',app,disconnected,') -eq 1 -and [regex]::Matches((Term $p), 'ALERT +device disconnected').Count -eq 1)
        Close-App $p | Out-Null
    }
}

function Test-Reports {                                    # periods of 5 s; then a service has the device
    New-Part 'reports'
    $env:GPSDO_SIM_PERIOD = '5'; Save 'Report' 1
    function Made { @(Get-ChildItem "$Dir\data\reports" -Filter *.txt -ErrorAction SilentlyContinue).Count }
    $p = App; Check 'the owner makes reports' (Until { (Made) -ge 2 } 25); Close-App $p | Out-Null
    $s = Run-Cli @('serve', '--history', 'off', '-t', '14') "$Dir\serve.txt"
    Until { (Get-Content "$Dir\serve.txt" -Raw) -match 'Service ready' } 10 | Out-Null; $n = Made
    $p = App -NoWait; Start-Sleep 7
    Check "beside a service the app makes none ($n, $(Made))" ((Made) -eq $n)
    Close-App $p | Out-Null; $s.WaitForExit(20000) | Out-Null
    # a service that answers late: the app does not know yet that somebody has the device, and must not act for it
    $env:GPSDO_SIM_PERIOD = '15'
    $p = App; Start-Sleep 12; Close-App $p | Out-Null; Remove-Item "$Dir\data\reports" -Recurse -ErrorAction SilentlyContinue
    $s = Run-Cli @('serve', '--history', 'off', '-t', '30') "$Dir\serve.txt"
    Until { (Get-Content "$Dir\serve.txt" -Raw) -match 'Service ready' } 10 | Out-Null
    [W3]::NtSuspendProcess($s.Handle) | Out-Null
    $p = App -NoWait; Start-Sleep -Milliseconds 2500; $n = Made; [W3]::NtResumeProcess($s.Handle) | Out-Null; Start-Sleep 4
    Check "nor while the service is slow to answer ($n, $(Made))" ($n -eq 0 -and (Made) -eq 0)
    Check 'then it shows who has the device' ((All $p) -match 'Live data through the background service')
    Close-App $p | Out-Null
}

function Test-Names {                                      # every control that the Tab key reaches has a name for a screen reader
    New-Part 'names'
    Save 'ShowNtp' 1
    $p = App; $none = @(); $n = 0
    foreach ($page in @($Id.Keys | Where-Object { $_ -clike 'PG_*' -and $_ -ne 'PG_COUNT' })) {
        Page $p $page; $said = @()
        foreach ($h in [W1]::Kids($p.Main)) {
            if (-not [W1]::IsWindowVisible($h) -or -not ([W3]::GetWindowLongW($h, -16) -band 0x10000)) { continue }
            $name = [W1]::ReaderName($h); $n++; $said += "$([W1]::Class($h)) $([W1]::GetDlgCtrlID($h)) '$name'"
            if (-not $name) { $none += "$page $([W1]::Class($h)) $([W1]::GetDlgCtrlID($h))" }
        }
        Add-Content -Encoding utf8 "$Dir\names.txt" (@("== $page") + $said)
    }
    Check "$n controls, without a name: $($none -join '; ')" ($n -gt 100 -and -not $none)
    Close-App $p | Out-Null
}

function Test-Leaks {                                      # pages and dialogs again and again, and what they take from the system
    New-Part 'leaks'
    $p = App; $pages = @($Id.Keys | Where-Object { $_ -clike 'PG_*' -and $_ -ne 'PG_COUNT' })
    function Round([int]$n) {
        for ($i = 0; $i -lt $n; $i++) {
            foreach ($x in $pages) { Command $p ($Id['ID_NAV'] + $Id[$x]); [W1]::RedrawWindow($p.Main, [IntPtr]::Zero, [IntPtr]::Zero, 0x585) | Out-Null }
            foreach ($t in 'ID_TH_BLACK', 'ID_TH_LIGHT') { Command $p $Id[$t] }
            Page $p 'PG_FREQ'
            foreach ($b in 'ID_PLANS', 'ID_FAV_EDIT') { Post-Click $p $b; $d = Own-Dialog $p; if ($d -ne [IntPtr]::Zero) { Answer $d 2; Until { -not [W1]::IsWindowVisible($d) } 4 | Out-Null; $script:dialogs++ } }
        }
        $p.Refresh(); Start-Sleep 1
        "$([W3]::GetGuiResources($p.Handle, 0)) $([W3]::GetGuiResources($p.Handle, 1)) $($p.HandleCount)"
    }
    $script:dialogs = 0; Set-Box $p 'ID_FREQ' '10M'
    $a = (Round 3) -split ' '; $b = (Round 10) -split ' '
    Check "26 dialogs were opened ($script:dialogs)" ($script:dialogs -eq 26)
    Check "GDI objects, windows, handles after 3 and 13 rounds: $a, $b" (([int]$b[0] - [int]$a[0]) -lt 10 -and ([int]$b[1] - [int]$a[1]) -lt 10 -and ([int]$b[2] - [int]$a[2]) -lt 25)
    Close-App $p | Out-Null
}

function Test-Close {                                      # the window is closed from outside while a dialog is open
    New-Part 'close'
    $p = App; Page $p 'PG_FREQ'; Set-Box $p 'ID_FREQ' '10M'
    Post-Click $p 'ID_FAV_EDIT'; Check 'a dialog is open' ((Own-Dialog $p) -ne [IntPtr]::Zero)
    Check 'the app closes all the same' ((Close-App $p) -and $p.ExitCode -eq 0)
    Check 'and the stop is in the event log' ((Count-Events ',app,stop,') -eq 1)
}

function Pane($p) { @([W1]::Kids($p.Main) | Where-Object { [W1]::Class($_) -like 'RICHEDIT*' })[0] }
function Serve([int]$s, [string[]]$more = @()) {           # a service that has the device
    $q = Run-Cli (@('serve', '--history', 'off', '-t', "$s") + $more) "$Dir\serve.txt"
    Until { (Get-Content "$Dir\serve.txt" -Raw) -match 'Service ready' } 10 | Out-Null
    return $q
}
function Questions($p, [string]$title, [double]$s) {       # how many such message boxes come, each answered with Yes
    $n = 0; $end = (Get-Date).AddSeconds($s)
    while ((Get-Date) -lt $end) {
        $d = Dialog $p 0.3
        if ($d -ne [IntPtr]::Zero -and [W1]::Text($d) -eq $title) { $n++; Answer $d 6; Until { -not [W1]::IsWindowVisible($d) } 3 | Out-Null }
    }
    return $n
}
function Keys([IntPtr]$h, [int[]]$keys) { foreach ($k in $keys) { [W1]::Post($h, 0x100, [IntPtr]$k, [IntPtr]::Zero) | Out-Null; Start-Sleep -Milliseconds 150 } }     # to one control, not from the keyboard

function Test-Hide {                                       # the position hidden while a command runs through a service, which cannot know it
    $pos = '-?\d+\.\d{6,7}, ?-?\d+\.\d{6,7}'; $note = 'The position is hidden from now on'
    foreach ($cmd in 'status -t 25', 'log -t 25', 'survey -t 60') {
        New-Part 'hide'; $env:GPSDO_SIM_PROGRESS = '1'
        $s = Serve 30; $p = App -NoWait
        $null = Until { (All $p) -match 'Live data through the background service' } 10
        $line = if ($cmd -like 'log*') { "$cmd -o `"$Dir\log.csv`"" } else { $cmd }; Say $p $line
        $rows = { if (Test-Path "$Dir\log.csv") { @(Get-Content "$Dir\log.csv" | Where-Object { $_ -match '\d\.\d{7},-?\d+\.\d{7}' }).Count } else { 0 } }
        $seen = if ($cmd -like 'log*') { Until { (& $rows) -ge 2 } 15 } else { Until { (Term $p) -match $pos } 15 }
        Check "$cmd through the service shows the position" $seen
        Click $p 'ID_SET_HIDE'; Start-Sleep -Milliseconds 400; $n = & $rows; Start-Sleep 4
        $after = ((Term $p) -split $note, 2)[1]
        Check 'nothing of it comes after the switch' ($after -and $after -notmatch $pos -and (& $rows) -eq $n)
        Check 'the command ends and says why' ($after -match 'the position was hidden')
        $null = Until { -not (Enabled $p 'ID_STOP') } 5; Say $p 'status -t 3'; $null = Until { -not (Enabled $p 'ID_STOP') -and ((Term $p) -split 'status -t 3', 2)[1] -match 'locked' } 12
        Check 'the next one runs, without the position' (((Term $p) -split 'status -t 3', 2)[1] -match 'locked' -and ((Term $p) -split $note, 2)[1] -notmatch $pos)
        Close-App $p | Out-Null; if (-not $s.HasExited) { Stop-Process -Id $s.Id }
    }
    New-Part 'hide'; Save 'UbxOn' 1; Save 'UbxPort' $ubx    # a service that hides the position ends
    $s = Serve 8 @('--hide-position', '--ubx', 'off'); Save 'HidePosition' 1
    $p = App -NoWait; Say $p 'status -t 2'; $null = Until { (Term $p) -match 'locked' } 8
    Check 'the app is hidden too' ((Term $p) -notmatch $pos -and -not (Listens $ubx)); $s.WaitForExit(15000) | Out-Null
    Check 'it has the device once the service has ended' (Until { (Row $p 'PLL') -eq 'LOCKED' } 25)      # after the 8 s in which the service may come back
    Check 'and still hides the position; the bridge stays off' ((All $p) -match '(?m)^hidden\r?$' -and (All $p) -notmatch '\d\.\d{6} [NS]' -and -not (Listens $ubx) -and (Saved 'UbxOn') -eq 1)
    Click $p 'ID_SET_HIDE'; Check 'shown again: the bridge runs as it was left' (Until { Listens $ubx } 5)
    Post-Click $p 'ID_SET_HIDE'; $null = Until { -not (Listens $ubx) } 5; Post-Click $p 'ID_UBX'; $d = Dialog $p; Answer $d 2; Start-Sleep -Milliseconds 500
    Check 'a start that was refused leaves the setting alone' ((Saved 'UbxOn') -eq 1)
    Close-App $p | Out-Null
    New-Part 'hide'                                         # the bridge of this run only (--ubx)
    $p = App @('--ubx', "$ubx"); Click $p 'ID_SET_HIDE'; $off = Until { -not (Listens $ubx) } 5; Click $p 'ID_SET_HIDE'
    Check 'the bridge of --ubx comes back as well' ($off -and (Until { Listens $ubx } 5))
    Close-App $p | Out-Null
}

function Test-Copies {                                     # two copies of the app: only the owner of the device acts
    New-Part 'copies'; New-Hooks
    $env:GPSDO_SIM_FAULT = '9,6'; $env:GPSDO_SIM_HEARTBEAT = '5'; $env:GPSDO_SIM_PERIOD = '5'
    Save 'AlertHold' 1; Save 'ActWebhook' "http://127.0.0.1:$hook/c"; Save 'Heartbeat' 1; Save 'Report' 1; Save 'LockOff' 1; Save 'LockOffMin' 60
    $a = App; $b = App -NoWait
    Check 'the second copy says who has the device' (Until { (All $b) -match 'Live data through another copy of the app' } 10)
    Check 'the loss comes once' ((Until { (Count-Events 'app,signal,"GPS signal lost') -ge 1 } 15) -and -not (Until { (Count-Events 'app,signal,"GPS signal lost') -gt 1 } 3) -and (Count-In (Hooks) 'POST /c .*ALERT +GPS signal lost') -eq 1)
    Check 'the second copy shows the alert, but sends and reports nothing' ((Term $b) -match 'ALERT +GPS signal lost' -and (Term $b) -notmatch 'still running|Report written')
    $made = @(Get-ChildItem "$Dir\data\reports" -Filter *.txt).Count
    Close-App $a | Out-Null; $t = Get-Date
    Check 'the owner closes: the second copy takes over' ((Until { (Row $b 'PLL') -match 'LOCKED' } 12) -and (Until { (Term $b) -match 'still running' } 12))
    Close-App $b | Out-Null
    Check "settings, start and stop of both ($made reports)" ($made -ge 1 -and (Saved 'AlertHold') -eq 1 -and (Saved 'LockOffMin') -eq 60 -and (Count-Events ',app,start,') -eq 2 -and (Count-Events ',app,stop,') -eq 2)
}

function Test-Queue {                                      # commands that are too long, have too many parts, or are too many
    New-Part 'queue'
    $long = "log -t 1 -o `"$Dir\" + ('x' * 520) + '"'
    $p = App @('--exec', ($long -replace '"', '')); Start-Sleep 1
    Check 'a line over 511 bytes is refused, not cut' ((Term $p) -match 'too long' -and (Term $p) -notmatch 'cli> log')
    $many = 'plan 10M ' + ('-s SIM0001 ' * 20)
    Say $p $many; Start-Sleep 1; Check 'one with too many parts too' ((Term $p) -match 'too many parts')
    Say $p "log -t 60 -o `"$Dir\log.csv`""; $null = Until { Enabled $p 'ID_STOP' } 5; [W1]::Put((Ctl $p 'ID_FREQ'), '10M')
    for ($i = 0; $i -lt 33; $i++) { Command $p $Id['ID_CALC'] }
    Check 'the one that finds no room is said' (Until { (Term $p) -match 'Too many commands are waiting' } 3)
    Page $p 'PG_FREQ'; Post-Click $p 'ID_OUTPUT'; $null = Yes $p
    Check 'a change that finds none is not taken for done' ((Until { (All $p) -match 'Not done: too many commands' } 3) -and (Is-Checked $p 'ID_OUTPUT'))
    Command $p $Id['ID_STOP']; Close-App $p | Out-Null
}

function Test-Drive {                                      # one choice, one question
    New-Part 'drive'
    $p = App; Page $p 'PG_FREQ'; $h = Ctl $p 'ID_DRIVE'
    Keys $h @(0x73, 0x26, 0x0D)                             # F4, up, Enter: 32 to 24 mA
    Check 'chosen in the open list' ((Questions $p 'Drive' 4) -eq 1 -and (Until { (Count-Events 'drive set to 24 mA') -eq 1 } 5))
    Keys $h @(0x26)                                         # with the list closed
    Check 'and with the list closed' ((Questions $p 'Drive' 4) -eq 1 -and (Until { (Count-Events 'drive set to 16 mA') -eq 1 } 5))
    Say $p "log -t 60 -o `"$Dir\log.csv`""; $null = Until { Enabled $p 'ID_STOP' } 5
    Keys $h @(0x26); $n = Questions $p 'Drive' 2; Keys $h @(0x73, 0x0D)       # the command waits for log; the list is opened and closed
    Check "no second question while the command waits ($n)" ($n -eq 1 -and (Questions $p 'Drive' 2) -eq 0)
    Command $p $Id['ID_STOP']; Check 'then it runs' (Until { (Count-Events 'drive set to 8 mA') -eq 1 } 10)
    Close-App $p | Out-Null
}

function Test-Choose {                                     # another device is chosen; the simulator has one, so the same one again
    New-Part 'choose'; New-Hooks
    $env:GPSDO_SIM_FAULT = '24,6'; Save 'AlertHold' 1; Save 'ActWebhook' "http://127.0.0.1:$hook/d"
    $p = App; Start-Sleep 2; Say $p "log -t 60 -o `"$Dir\log.csv`""; $null = Until { Enabled $p 'ID_STOP' } 5
    Pick $p 'ID_DEVICE' 0; Start-Sleep 3; Command $p $Id['ID_STOP']
    Check 'released, once the command has ended' (Until { (Count-Events 'device released after another one was chosen') -eq 1 } 8)
    Check 'which is no alert' ((Until { (Count-Events ',app,connected,') -eq 2 } 8) -and (Count-Events 'device disconnected') -eq 0 -and (Term $p) -notmatch 'disconnected' -and (Count-In (Hooks) 'POST /d .*disconnected') -eq 0)
    Check 'and the app goes on acting: a loss of signal is one' ((Until { (Count-Events 'app,signal,"GPS signal lost') -eq 1 } 25) -and (Until { (Count-In (Hooks) 'POST /d .*ALERT +GPS signal lost') -eq 1 } 5))
    Close-App $p | Out-Null
    New-Part 'choose2'; New-Hooks                           # after a loss
    $env:GPSDO_SIM_UNPLUGGED = "$Dir\gone"; $env:GPSDO_SIM_GONE = '8'; Save 'AlertHold' 1; Save 'ActWebhook' "http://127.0.0.1:$hook/d"
    $p = App; Set-Content "$Dir\gone" 'x'
    Check 'the loss is an alert' (Until { (Count-Events ',app,disconnected,"?device disconnected') -eq 1 } 15)
    Pick $p 'ID_DEVICE' 0; Remove-Item "$Dir\gone"
    Check 'the new one is connected, not back again' ((Until { (Count-Events ',app,connected,') -eq 2 } 8) -and (Count-Events 'connected again') -eq 0)
    Close-App $p | Out-Null
}

function Test-Antenna {                                    # a test ends while an entry of a long list is being deleted
    New-Part 'antenna'
    $lines = New-Object Collections.Generic.List[string]; $lines.Add('utc,name,seconds,strongest_four_dbhz,satellites_used,satellites_received')
    for ($i = 0; $i -lt 50000; $i++) { $lines.Add("2026-12-01T10:00:00Z,`"Old $i`",60,30.0,7.0,11.0") }; $lines.Add('2026-12-02T10:00:00Z,"Roof",60,60.0,12.0,19.0')
    [IO.File]::WriteAllText("$Dir\data\antenna.csv", (($lines -join "`n") + "`n"))
    $p = App; Page $p 'PG_SATS'; $list = Ctl $p 'ID_ANT_LIST'
    $null = Until { [int][W1]::Send($list, 0x18B, [IntPtr]::Zero, [IntPtr]::Zero) -eq 50001 } 60
    [W1]::Put((Ctl $p 'ID_ANT_NAME'), 'New one'); Click $p 'ID_ANTENNA'; $null = Until { (All $p) -match '1\d of 60 s' } 20
    [W1]::Send($list, 0x186, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null; Command $p $Id['ID_ANT_LIST'] 1 $list
    Post-Click $p 'ID_ANT_DELETE'; $d = Dialog $p
    Answer $d 6; [W1]::Post($p.Main, 0x111, [IntPtr]$Id['ID_ANTENNA'], [IntPtr]::Zero) | Out-Null           # Yes, and at once Stop test
    $null = Until { (All $p) -match 'Saved;|not saved' } 60; Start-Sleep 3
    $text = [IO.File]::ReadAllText("$Dir\data\antenna.csv")
    Check "deleted, and the new test is in the file" ($text -notmatch '"Roof"' -and $text -match '"New one"' -and ($text -split "`n").Count -eq 50003)
    Close-App $p | Out-Null
}

function Test-Selftest {                                   # its window is closed while it waits for a command, or as it begins
    New-Part 'selftest'
    $p = App; Page $p 'PG_ABOUT'; Say $p "log -t 60 -o `"$Dir\log.csv`""; $null = Until { Enabled $p 'ID_STOP' } 5
    Post-Click $p 'ID_SELFTEST'; $d = Own-Dialog $p; Start-Sleep -Milliseconds 500; Answer $d 2
    $null = Until { -not [W1]::IsWindowVisible($d) } 4; Command $p $Id['ID_STOP']; Start-Sleep 4
    Check 'closed while it waited: it does not run' ((Term $p) -notmatch 'cli> selftest')
    for ($i = 0; $i -lt 12; $i++) { Post-Click $p 'ID_SELFTEST'; $d = Own-Dialog $p; Start-Sleep -Milliseconds (15 * $i); Answer $d 2; $null = Until { -not [W1]::IsWindowVisible($d) } 4 }
    Start-Sleep 3
    Check 'closed soon after the start, 12 times: none goes on' (-not (Enabled $p 'ID_STOP'))
    Close-App $p | Out-Null
}

function Test-Numbers {                                    # decimal points in /status, /metrics and the files, whatever this PC's language
    New-Part 'numbers'
    $p = App @('--log', "$Dir\rec.csv"); Page $p 'PG_AUTO'; Set-Box $p 'ID_HTTP_PORT' "$ubx"; Click $p 'ID_HTTP'; Start-Sleep 6
    $a = [string](Invoke-WebRequest -UseBasicParsing -TimeoutSec 3 "http://127.0.0.1:$ubx/status").Content; $m = [string](Invoke-WebRequest -UseBasicParsing -TimeoutSec 3 "http://127.0.0.1:$ubx/metrics").Content
    Check '/status and /metrics' ($a -match '"frequency_hz": 10000000\.000,' -and $a -notmatch '\d,\d' -and $m -match '\d\.\d' -and $m -notmatch '\d,\d')
    Close-App $p | Out-Null; $rows = @(Get-Content "$Dir\rec.csv")
    Check 'the CSV has as many columns in every row as in its head' ($rows.Count -ge 4 -and -not @($rows | Where-Object { ($_ -split ',').Count -ne ($rows[0] -split ',').Count }) -and $rows[-1] -match '\d\.\d')
}

function Test-Nosave {                                     # the registry takes nothing: a key that this user may only read
    New-Part 'nosave'; Save 'Theme' 1
    $p = App
    $k = [Microsoft.Win32.Registry]::CurrentUser.OpenSubKey("Software\lbe-mini-gpsdo-control-test-$Channel", 'ReadWriteSubTree', 'ChangePermissions,ReadKey')
    $acl = $k.GetAccessControl(); $who = [Security.Principal.WindowsIdentity]::GetCurrent().User
    $deny = New-Object Security.AccessControl.RegistryAccessRule($who, 'SetValue,CreateSubKey', 'Deny'); $acl.AddAccessRule($deny); $k.SetAccessControl($acl)
    try {
        Command $p $Id['ID_TH_BLACK']; Click $p 'ID_SOUND'
        Check 'it is said that the settings are not saved' (Until { (Term $p) -match 'settings cannot be saved' } 3)
        Click $p 'ID_NMEA_LAN'; Set-Box $p 'ID_RUNCMD' 'cmd /c rem'; Click $p 'ID_HEAT'; Start-Sleep 1
        Check 'once, not for each of them' (([regex]::Matches((Term $p), 'settings cannot be saved')).Count -eq 1)
        Set-Box $p 'N_HOLD' '7'; Check 'the page of a number says it too' ((All $p) -match 'The setting could not be saved \(error 5\)')
        Page $p 'PG_FREQ'; Post-Click $p 'ID_FAV_EDIT'; $d = Own-Dialog $p; [W1]::Put([W1]::Child($d, $Id['ID_D_ROW']), 'Lab'); [W1]::Put([W1]::Child($d, $Id['ID_D_ROW'] + 1), '10M'); Answer $d 1
        Check 'and My frequencies stays open and says so' (Until { ([W1]::Kids($d) | ForEach-Object { [W1]::Text($_) }) -match 'could not be saved in the registry \(error 5\)' } 4)
        Answer $d 2; Start-Sleep -Milliseconds 500
        Check 'nothing was saved' ((Saved 'Theme') -eq 1 -and $null -eq (Saved 'AlertSound') -and $null -eq (Saved 'AlertHold') -and $null -eq (Saved 'ActCommand'))
    } finally { $acl.RemoveAccessRule($deny) | Out-Null; $k.SetAccessControl($acl); $k.Close() }
    Click $p 'ID_SOUND'; Check 'it saves again as soon as it can' ((Saved 'AlertSound') -eq 0)
    Close-App $p | Out-Null
}

function Test-Pane {                                       # the terminal of the Frequency page, first shown on a small window with text that fits the larger one
    New-Part 'pane'
    $env:GPSDO_SIM_FAULT = '3,3'; Save 'AlertHold' 0
    $p = App; $at = [Windows.Forms.Screen]::FromHandle($p.Main).WorkingArea; [W1]::SetWindowPos($p.Main, [IntPtr]::Zero, $at.X, $at.Y, 900, 660, 0x14) | Out-Null
    $null = Until { (Term $p) -match 'RECOVERED' } 12; Start-Sleep 1; $h = Pane $p
    Page $p 'PG_FREQ'; Start-Sleep -Milliseconds 700
    $lines = [int][W1]::Send($h, 0xBA, [IntPtr]::Zero, [IntPtr]::Zero); $first = [int][W1]::Send($h, 0xCE, [IntPtr]::Zero, [IntPtr]::Zero)
    Check "it stands at the newest lines (line $first of $lines is the first shown)" ($first -ge 1)
    Close-App $p | Out-Null
}

function Test-Border {                                     # the frame of the lists: no white in the dark themes, Windows' own in light
    New-Part 'border'
    $p = App
    foreach ($t in @('ID_TH_BLACK', $true), @('ID_TH_DARK', $true), @('ID_TH_LIGHT', $false)) {
        Command $p $Id[$t[0]]
        foreach ($c in @('PG_SATS', 'ID_ANT_LIST'), @('PG_NMEA', 'ID_NMEA_LIST'), @('PG_EVENTS', 'ID_EV_LIST')) {
            Page $p $c[0]; $h = Ctl $p $c[1]; [W1]::RedrawWindow($p.Main, [IntPtr]::Zero, [IntPtr]::Zero, 0x585) | Out-Null; Start-Sleep -Milliseconds 500
            $w = New-Object W1+RECT; [W1]::GetWindowRect($p.Main, [ref]$w) | Out-Null; $r = New-Object W1+RECT; [W1]::GetWindowRect($h, [ref]$r) | Out-Null
            $b = New-Object Drawing.Bitmap ($w.R - $w.L), ($w.B - $w.T); $g = [Drawing.Graphics]::FromImage($b); $dc = $g.GetHdc(); [W1]::PrintWindow($p.Main, $dc, 2) | Out-Null; $g.ReleaseHdc($dc); $g.Dispose()
            $y = [int](($r.T + $r.B) / 2) - $w.T; $x = $r.L - $w.L; $most = (0..2 | ForEach-Object { $b.GetPixel($x + $_, $y).R } | Measure-Object -Maximum).Maximum; $b.Dispose()
            Check "$($t[0].Substring(6)) $($c[1]): brightest $most" ($(if ($t[1]) { $most -lt 200 } else { $most -gt 200 }))
        }
    }
    Close-App $p | Out-Null
}

$began = Get-Date
try {
    $listen = Start-Process powershell -PassThru -WindowStyle Hidden -ArgumentList "-NoProfile -ExecutionPolicy Bypass -File `"$Repo\tests\scripts\phase8\hook-listener.ps1`" -Port $hook -Log `"$Out\hooks.txt`" -Seconds 2400"
    $null = $listen.Handle; $script:started += $listen
    New-Hooks
    foreach ($part in $parts) { try { & "Test-$part" } catch { Check "$part ran to its end: $_ ($($_.InvocationInfo.ScriptLineNumber))" $false } ; foreach ($x in $script:started) { if ($x.Id -ne $listen.Id -and -not $x.HasExited) { Stop-Process -Id $x.Id -Force; $x.WaitForExit(3000) | Out-Null } } }
} finally { End-All }
Log "$([int]((Get-Date) - $began).TotalSeconds) s"
Log $(if ($bad) { "RESULT: FAIL ($bad)" } else { 'RESULT: PASS' })
exit $bad
