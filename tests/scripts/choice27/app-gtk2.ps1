# app-gtk2.ps1 - the GTK app: Home's time lines, Frequency, antenna test, survey, self-test, hidden position, number
# formats and the chrony group. Simulator only (--sim, GPSDO_SIM=1 and a channel per part), folders of its own, no
# registry; clicks and keys are messages to the app's own windows (gtk2-lib.ps1). The parts run side by side.
#   powershell -ExecutionPolicy Bypass -File app-gtk2.ps1 -Gtk <app.exe> -Cli <cli.exe> -Out <folder> [-Channel g2] [-Part name]
# Prints ok and FAIL lines and at the end PASS, or what failed. Pictures are left in <folder>\<part>. About 100 s.
param([Parameter(Mandatory)][string]$Gtk, [Parameter(Mandatory)][string]$Cli, [Parameter(Mandatory)][string]$Out,
      [string]$Channel = 'g2', [int]$Port = 9640, [string]$Part = '')
$ErrorActionPreference = 'Stop'
$parts = 'home', 'write', 'lists', 'antenna', 'survey', 'hidden', 'service', 'german', 'chrony'
if (-not $Part) {
    New-Item -ItemType Directory -Force $Out | Out-Null
    $run = foreach ($x in $parts) {
        $a = "-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`" -Gtk `"$Gtk`" -Cli `"$Cli`" -Out `"$Out`" -Channel $Channel -Port $Port -Part $x"
        $q = Start-Process powershell.exe -ArgumentList $a -PassThru -WindowStyle Hidden -RedirectStandardOutput "$Out\$x.log" -RedirectStandardError "$Out\$x.err"
        $null = $q.Handle
        [pscustomobject]@{ Name = $x; Process = $q }
        Start-Sleep -Milliseconds 700
    }
    $failed = @()
    foreach ($r in $run) {
        if (-not $r.Process.WaitForExit(180000)) { Stop-Process -Id $r.Process.Id -Force; $failed += "$($r.Name): no end after 180 s" }
        "--- $($r.Name)"
        $log = @(Get-Content "$Out\$($r.Name).log")
        $log; Get-Content "$Out\$($r.Name).err"
        $f = @($log | Where-Object { $_ -like 'FAIL*' })
        if ($f) { $failed += $f | ForEach-Object { "$($r.Name): $($_.Substring(6))" } }
        elseif ($log -notcontains 'part done') { $failed += "$($r.Name): did not get to its end" }
    }
    if ($failed) { 'FAILED:'; $failed; exit 1 }
    'PASS'; exit 0
}

. "$PSScriptRoot\gtk2-lib.ps1"
$no = [array]::IndexOf($parts, $Part)
$D = "$Out\$Part"; $Port += 2 * $no
Set-Env $D "$Channel$no" (Split-Path $Gtk)
function Sent([string]$code) { return @(Get-Content "$D\commands.txt" | Where-Object { ($_ -split ' ')[1] -eq $code }).Count }
function Ini { return [IO.File]::ReadAllText("$D\config\lbe-mini-gpsdo-control-gtk\gtk.ini") }
function Dlg($p) { return [IntPtr](Layout $p)['dialog'].Window }
function Listening([int]$n) { try { $c = New-Object Net.Sockets.TcpClient('127.0.0.1', $n); $c.Close(); return $true } catch { return $false } }

function Part-home {
    Settings 'ready-after=1', 'theme=light'
    $env:GPSDO_SIM_LEAP = '400000'
    $p = App @('--http', "$Port")
    Check 'settling after the lock' ((Until $p 'ready' '^Settling' 12) -match '^Settling, ready in 1 min$') (Label $p 'ready')
    Check 'accuracy of the receiver' ((Label $p 'time-accuracy') -match '^25 ns \(the receiver') (Label $p 'time-accuracy')
    Check 'leap second, only when announced' ((Until $p 'leap-second' '.' 5) -match '^One second is added in 4\.\d days, at the end of a UTC day\.$') (Label $p 'leap-second')
    $t = Until $p 'computer-clock' 'ms' 40
    Check 'computer clock with the USB delay in it' ($t -match '^[+-][\d.]+ ms against GPS time \(includes the USB delay\)$') $t
    $t = Until $p 'ready' '^Yes$' 70
    Check 'ready after the time of the setting' ($t -eq 'Yes') $t
    Shot $p "$D\home.png"
    $j = Get-Json $Port | ConvertFrom-Json
    Check 'the same on the status server' ($j.ready.state -eq 'ready' -and $j.ready.limit_s -eq 60 -and $j.time.accuracy_ns -eq 25 -and
        $null -ne $j.time.computer_offset_ms -and $j.time.leap_second.change -eq 1) (Get-Json $Port)
    Check 'it closes by itself' (Close-App $p)
    # with a correction, without a leap second, and without lock
    $env:GPSDO_SIM_LEAP = $null; $env:GPSDO_SIM_FAULT = '45,99'
    $p = App @('--set', 'ntp-delay=250')
    $t = Until $p 'computer-clock' 'ms' 38
    Check 'computer clock with the NTP correction' ($t -match '^[+-][\d.]+ ms against GPS time \(NTP correction of 250 ms applied\)$') $t
    Check 'no line without a leap second' (-not (Has $p 'leap-second'))
    $t = Until $p 'ready' '^No$' 40
    Check 'not ready without signal' ($t -eq 'No') $t
    Check 'it closes by itself' (Close-App $p)
}

function Part-write {
    $env:GPSDO_SIM_COMMANDS = "$D\commands.txt"; $env:GPSDO_SIM_RELOCK = '7'
    $p = App @('--page', 'frequency', '--theme', 'black')
    Start-Sleep -Seconds 3
    Type-In $p 'freq' '1000.5'
    Click $p 'calculate'
    Check 'a fraction of a hertz' ((Until $p 'preview' '1000\.5 Hz' 5) -match 'exact.*Output +1000\.5 Hz') (Label $p 'preview')
    $n = Sent '04'
    Click $p 'write'
    $h = Alert $p
    Check 'a write asks' ($h -ne [IntPtr]::Zero)
    Shot $p "$D\question.png" $h
    Alert-Button $h 0 2; Start-Sleep -Milliseconds 1500
    Check 'Cancel writes nothing' ((Sent '04') -eq $n)
    Click $p 'write'; Alert-Button (Alert $p) 1 2
    $t = Until $p 'result' 'Waiting for the PLL' 8
    Check 'written after one question' ((Sent '04') -eq $n + 1 -and $t -match 'Written and verified') $t
    Click $p 'nav-home'; Start-Sleep -Milliseconds 600
    $l = Layout $p
    Check 'the window answers while the lock is waited for' ($l['page'] -eq 'home') $l['page']
    Click $p 'nav-frequency'
    $t = Until $p 'result' 'locked again' 15
    Check 'the lock in the result line' ($t -match '^Written and verified\. Output is now 1000\.5.* PLL locked again after \d+ s\.$') $t
    Shot $p "$D\result.png"
    # output and drive: one question of the app, none of the core
    $all = @(Get-Content "$D\commands.txt").Count
    Click $p 'output'; $h = Alert $p
    Shot $p "$D\output.png" $h
    Alert-Button $h 0 2; Start-Sleep -Milliseconds 1000
    Check 'output: Cancel keeps it on' ((Label $p 'output') -eq 'on')
    Click $p 'output'; Alert-Button (Alert $p) 1 2
    $t = Until $p 'output' '^off$' 8; $r = Until $p 'result' '(?i)output' 5
    Check 'output: off after one question' ($t -eq 'off' -and $r -notmatch '(?i)y/n|type yes') "$t / $r"
    Click $p 'nav-home'; Start-Sleep 2; Check 'the app still has its device' ((Label $p 'connection') -match 'SIM0001')
    Click $p 'nav-frequency'
    Click $p 'output'; Start-Sleep 1; $h = Alert $p 1; if ($h -ne [IntPtr]::Zero) { Alert-Button $h 1 2 }
    Check 'output: on again' ((Until $p 'output' '^on$' 8) -eq 'on')
    $n = Sent '03'
    Click $p 'drive'; Start-Sleep -Milliseconds 700; [G2]::Key($p.Main, 0x26); Start-Sleep -Milliseconds 300; [G2]::Key($p.Main, 0x0D)
    $h = Alert $p; Shot $p "$D\drive.png" $h; Alert-Button $h 1 2
    $t = Until $p 'result' '^Drive \d+ mA' 6
    Check 'drive: written after one question' ($t -match '^Drive (8|16|24) mA' -and (Sent '03') -eq $n + 1 -and (Alert $p 1) -eq [IntPtr]::Zero) $t
    # a value that cannot be made, and one without an exact plan
    Type-In $p 'freq' '3'
    $n = Sent '04'
    Click $p 'write'; $h = Alert $p
    Check 'a value out of range is refused with the reason' ($h -ne [IntPtr]::Zero -and (Sent '04') -eq $n)
    Shot $p "$D\refused.png" $h
    [G2]::Key($h, 0x1B); Start-Sleep 1
    Type-In $p 'freq' '805000001'; Click $p 'write'; $h = Alert $p
    Shot $p "$D\closest.png" $h
    [G2]::Key($h, 0x1B); Start-Sleep 1
    Check 'Esc writes nothing' ((Sent '04') -eq $n)
    Check 'it closes by itself' (Close-App $p)
    # a divider that does not take the value; --freq fills the box
    $env:GPSDO_SIM_STUCK = 'n2_ls'
    $p = App @('--freq', '1M', '--theme', 'light')
    Check '--freq fills the box and the preview' ((Until $p 'preview' '1\.000000 MHz' 6) -match 'exact' -and (Label $p 'freq') -eq '1M') (Label $p 'preview')
    Click $p 'write'; Alert-Button (Alert $p) 1 2
    $t = Until $p 'result' 'Read-back|failed' 8
    Check 'a write that was not taken says so' ($t -match '^Read-back does not match what was written: N2_LS is \d+ instead of 500\.$') $t
    Shot $p "$D\stuck.png"
    Check 'it closes by itself' (Close-App $p)
}

function Part-lists {
    $env:GPSDO_SIM_COMMANDS = "$D\commands.txt"
    Settings 'favourites=10 MHz|10M;SDR 28.8|28.8M;Broken|7;Pulse|100us', 'theme=light'
    $p = App @('--page', 'frequency')
    Start-Sleep -Seconds 3
    Check 'the saved buttons, without the damaged one' ((Label $p 'fav1') -eq '10 MHz' -and (Label $p 'fav3') -eq 'Pulse' -and -not (Has $p 'fav4'))
    Click $p 'fav3'
    Check 'a period as frequency' ((Until $p 'preview' '10\.0+ kHz' 5) -match 'exact' -and (Label $p 'freq') -eq '100us') (Label $p 'preview')
    Click $p 'fav1'; $null = Until $p 'freq' '^10M$' 5
    Click $p 'other-plans'
    $t = Until $p 'dlg-plans-head' '.' 5
    Check 'ten other plans' ($t -match '^10 plans for 10000000 Hz' -and (Has $p 'dlg-plan10')) $t
    Shot $p "$D\plans.png" (Dlg $p)
    Click $p 'dlg-plan3'; $t = Until $p 'dlg-write' '3' 5
    $want = (Label $p 'dlg-plan3') -split ' {2,}'
    Check 'the button names the plan' ($t -eq 'Write plan 3 to device') $t
    $n = Sent '04'
    Click $p 'dlg-write'
    $t = Until $p 'result' 'locked again' 15
    Check 'it is written without a second question' ((Sent '04') -eq $n + 1 -and $t -match 'PLL locked again') $t
    $t = Until $p 'plan-running' ([regex]::Escape(($want | Where-Object { $_ -match 'Hz$' } | Select-Object -First 1))) 5
    Check 'the device has the chosen plan' ($t -match [regex]::Escape(($want | Where-Object { $_ -match '\d Hz$' } | Select-Object -First 1))) "$t / $want"
    Click $p 'other-plans'
    Check 'the list knows the plan of the device' ((Until $p 'dlg-plan3' 'device' 5) -match 'in the device$') (Label $p 'dlg-plan3')
    Shot $p "$D\plans-device.png" (Dlg $p)
    [G2]::Key((Dlg $p), 0x1B)
    Check 'Esc closes the list' (Until-Gone $p 'dialog')
    # My frequencies
    Click $p 'favs-edit'
    $null = Until $p 'dlg-fav-name1' '.' 5
    Type-In $p 'dlg-fav-name4' 'ref'; Type-In $p 'dlg-fav-freq4' '1'
    Click $p 'dlg-save'
    $t = Until $p 'dlg-why' '.' 5
    Check 'a bad frequency is named, nothing is saved' ($t -match '^Button 4: ' -and (Ini) -notmatch 'ref\|') $t
    Shot $p "$D\favourites.png" (Dlg $p)
    Type-In $p 'dlg-fav-freq4' '1000.25'
    [G2]::Key((Dlg $p), 0x0D)                                                       # Enter saves
    Check 'Enter saves' (Until-Gone $p 'dialog')
    Check 'the new button and its key' ((Until $p 'fav4' '.' 5) -eq 'ref' -and (Ini) -match 'favourites=10 MHz\|10M;SDR 28\.8\|28\.8M;Pulse\|100us;ref\|') (Ini)
    Shot $p "$D\frequency.png"
    Check 'it closes by itself' (Close-App $p)
}

function Part-antenna {
    [IO.File]::WriteAllText("$D\core\antenna.csv", "utc,name,seconds,strongest_four_dbhz,satellites_used,satellites_received`n" +
        "2026-12-20T10:00:00Z,roof,60,45.0,11.0,14.0`n2026-12-20T10:10:00Z,`"shelf, north`",60,31.5,6.0,9.0`n")
    $p = App @('--page', 'satellites', '--theme', 'light')
    Start-Sleep -Seconds 3
    Check 'the test is not in the way' (-not (Has $p 'ant-start'))
    Click $p 'antenna'
    $t = Until $p 'ant-diff2' '.' 5
    Check 'the saved tests, best first, with the difference' ((Label $p 'ant-name1') -eq 'roof' -and (Label $p 'ant-diff1') -eq 'best' -and $t -eq '-13.5') $t
    Click $p 'ant-start'
    Check 'a name is needed' ((Until $p 'ant-state' 'Type a name' 5) -match 'Type a name') (Label $p 'ant-state')
    Type-In $p 'ant-name' 'window'
    Click $p 'ant-start'
    $t = Until $p 'ant-state' '\d s of 60 s: strongest four' 6
    Check 'progress' ($t -match 'strongest four 43\.8 dBHz') $t
    Start-Sleep -Seconds 6
    Click $p 'ant-start'
    $t = Until $p 'ant-state' '^Saved' 6
    Check 'Stop saves the result so far' ($t -match '^Saved: 43\.8 dBHz') $t
    Check 'in its place of the list' ((Until $p 'ant-name2' 'window' 5) -eq 'window' -and (Label $p 'ant-diff2') -eq '-1.2') (Label $p 'ant-diff2')
    Shot $p "$D\antenna.png"
    Click $p 'ant-start'; Start-Sleep -Milliseconds 2500; Click $p 'ant-start'
    $t = Until $p 'ant-state' 'Not enough' 5
    Check 'too few samples save nothing' ($t -match 'Nothing was saved') $t
    Click $p 'ant-row3'; Start-Sleep -Milliseconds 400; Click $p 'ant-delete'
    $h = Alert $p; Shot $p "$D\delete.png" $h; Alert-Button $h 1 2
    $null = Until $p 'ant-state' '^Deleted' 5
    $csv = [IO.File]::ReadAllText("$D\core\antenna.csv")
    Check 'Delete takes the chosen one away' ($csv -match 'roof' -and $csv -match 'window' -and $csv -notmatch 'shelf') $csv
    # the self-test
    Click $p 'nav-about'; Click $p 'about-selftest'
    $null = Until $p 'dlg-st-state' 'Watching' 5
    Shot $p "$D\selftest-runs.png" (Dlg $p)
    $t = Until $p 'dlg-st-state' '^(Done|The self)' 30
    Check 'self-test' ($t -eq 'Done: nothing failed.') $t
    Start-Sleep -Milliseconds 500; Shot $p "$D\selftest.png" (Dlg $p)
    Click $p 'dlg-cancel'; $null = Until-Gone $p 'dialog'
    Click $p 'about-selftest'; $null = Until $p 'dlg-st-state' 'Watching' 5; Click $p 'dlg-cancel'
    $end = (Get-Date).AddSeconds(5)
    do { Start-Sleep -Milliseconds 200; $b = Get-Content $p.LayoutFile -TotalCount 1 } while ($b -notmatch 'busy 0' -and (Get-Date) -lt $end)
    Check 'closing the self-test ends it' ($b -match 'busy 0') $b
    Check 'it closes by itself' (Close-App $p)
}

function Part-survey {
    $env:GPSDO_GTK_TEST_HOUR = '1'                                                  # 48 "hours" are 48 s
    $p = App @('--page', 'position', '--theme', 'light')
    Start-Sleep -Seconds 4
    Check 'nothing to use as reference yet' ((Label $p 'reference') -eq '')
    Click $p 'survey-start'
    $t = Until $p 'survey-text' 'so far \d' 16
    Check 'progress of the survey' ($t -match '^Survey: \d+ s of 48 s, \d+ fixes; so far 51\.4778\d+, -0\.0014\d+, .*spread [\d.]+ m horizontal') $t
    Shot $p "$D\survey.png"
    $t = Until $p 'survey-text' 'Saved in' 50
    Check 'the result after its time' ($t -match '^Survey result over 48 s, \d+ fixes: 51\.4778.*Saved in survey\.csv\.') $t
    Click $p 'survey-reference'; Start-Sleep -Milliseconds 700
    $r = Label $p 'reference'
    Check 'Use as reference' ($r -match '^51\.4778\d+, -0\.0014\d+$' -and $t.Contains($r) -and (Ini).Contains("reference=$r")) "$r / $(Ini)"
    $csv = @(Get-Content "$D\core\survey.csv")
    Check 'one row in survey.csv' ($csv.Count -eq 2 -and $csv[1] -match ',48,\d+,51\.4778') "$csv"
    Shot $p "$D\reference.png"
    Click $p 'survey-start'; $null = Until $p 'survey-text' 'so far \d' 16
    Check 'it closes by itself' (Close-App $p)
    $csv = @(Get-Content "$D\core\survey.csv")
    Check 'a running survey is saved at the end of the app' ($csv.Count -eq 3) "$csv"
}

function Part-hidden {
    $place = '51\.47|0\.0014|51\.5'
    $env:GPSDO_GTK_TEST_HOUR = '1'
    Settings 'hide-position=1', 'reference=51.5, -0.1', 'ubx-on=1', "ubx-port=$Port", 'nmea-on=1', "nmea-port=$($Port + 1)", 'theme=black'
    $p = App @('--exec', 'status -t 4', '--page', 'home')
    $null = Until $p 'ready' 'Settling' 10
    $seen = @(); foreach ($g in 'home', 'dashboard', 'position', 'xy', 'automation', 'nmea', 'frequency', 'about') {
        Click $p "nav-$g"; Start-Sleep -Milliseconds 700; Shot $p "$D\$g.png"
        $seen += (Layout $p).Values | Where-Object { $_ -is [hashtable] } | ForEach-Object { $_.Text } }
    Check 'Home says hidden' (@($seen -match 'hidden').Count -and @($seen -match 'UTC|^\d+D fix').Count) "$seen"
    Check 'no label or box has the position' (-not ($seen -match $place)) "$($seen -match $place)"
    Check 'the UBX bridge does not start' (-not (Listening $Port))
    $c = New-Object Net.Sockets.TcpClient('127.0.0.1', ($Port + 1)); $s = $c.GetStream(); $s.ReadTimeout = 4000; $b = New-Object byte[] 4000; $n = ''
    while (([regex]::Matches($n, 'GGA')).Count -lt 3) { $k = $s.Read($b, 0, 4000); if (-not $k) { break }; $n += [Text.Encoding]::ASCII.GetString($b, 0, $k) }
    $c.Close()
    Check 'the NMEA server leaves it out' ($n -match 'GGA' -and $n -notmatch '5128') $n
    Click $p 'nav-position'; Click $p 'survey-start'; Start-Sleep -Seconds 14; Click $p 'survey-start'
    $t = Until $p 'survey-text' 'nothing was saved' 5
    Check 'a survey gives its spread only and saves nothing' ($t -match 'spread' -and $t -notmatch $place -and -not (Test-Path "$D\core\survey.csv")) $t
    Shot $p "$D\survey.png"
    Check 'it closes by itself' (Close-App $p)
    Check 'the reference stays in the settings' ((Ini) -match 'reference=51\.5, -0\.1') (Ini)
    $f = "$D\export.csv"
    $q = Start-Process $Gtk -ArgumentList "--sim --history-dir `"$D\history`" --export-csv `"$f`" --with-position" -PassThru -WindowStyle Hidden -RedirectStandardError "$D\export.err" -RedirectStandardOutput "$D\export.out"
    $null = $q.Handle; $script:started += $q; $null = Wait-Cli $q
    $t = "$(Get-Content "$D\export.out" -Raw)$(Get-Content "$D\export.err" -Raw)"
    Check 'nor has the CSV' ((Test-Path $f) -and [IO.File]::ReadAllText($f) -notmatch $place -and $t -match 'hidden') $t
}

function Part-service {
    $svc = Run-Cli 'service' 'serve --hide-position -t 40'
    Start-Sleep -Seconds 8
    $p = App @('--page', 'home', '--theme', 'light')
    $t = Until $p 'ready' 'Settling' 12
    Check 'ready state from the service' ($t -match '^Settling, ready in \d+ min$') $t
    Check 'the service''s hidden position is hidden here' ((Label $p 'fix-lines') -match ' hidden ' -and (Label $p 'status2') -match 'through') (Label $p 'fix-lines')
    Shot $p "$D\home.png"
    Click $p 'nav-terminal'; Start-Sleep -Milliseconds 700; Shot $p "$D\terminal.png"
    Click $p 'nav-position'; Start-Sleep -Milliseconds 700; Shot $p "$D\position.png"
    Click $p 'nav-frequency'; Click $p 'other-plans'; $null = Until $p 'dlg-plans-head' '.' 5
    Click $p 'dlg-plan2'; $null = Until $p 'dlg-write' '2' 5; Click $p 'dlg-write'
    $t = Until $p 'result' 'locked again|service' 15
    Check 'a plan is written through the service' ($t -match 'PLL locked again') $t
    $null = Wait-Cli $svc 45
    $t = Until $p 'status2' '^Simulated device$' 10
    Check 'the app takes the device back' ($t -eq 'Simulated device') $t
    Click $p 'nav-home'; Start-Sleep -Seconds 3; Shot $p "$D\home-own.png"
    Check 'it closes by itself' (Close-App $p)
}

function Part-german {
    $env:GPSDO_GTK_TEST_LOCALE = 'de-DE'; $env:GPSDO_SIM_LEAP = '400000'
    $p = App @('--page', 'frequency', '--http', "$Port", '--demo-history', '0.01', '--theme', 'light')
    $t = Until $p 'locale' 'number' 5
    Check 'the German locale is in use, with points in numbers' ($t -eq 'number . money ,') $t
    Type-In $p 'freq' '1000.5'; Click $p 'calculate'
    Check 'a point is taken in the box' ((Until $p 'preview' '1000\.5 Hz' 5) -match 'exact.*1000\.5 Hz') (Label $p 'preview')
    $j = Get-Json $Port
    $ok = $true; try { $null = $j | ConvertFrom-Json } catch { $ok = $false }
    Check '/status is JSON with points' ($ok -and $j -match '"frequency_hz": 10000000\.000') $j
    Check '/metrics has points' ((Get-Json $Port '/metrics') -match '(?m)^\S+ \d+\.\d+$') (Get-Json $Port '/metrics')
    Check 'it closes by itself' (Close-App $p)
    $f = "$D\export.csv"
    $q = Start-Process $Gtk -ArgumentList "--sim --demo-history 0.01 --export-csv `"$f`" --with-position" -PassThru -WindowStyle Hidden -RedirectStandardError "$D\export.err" -RedirectStandardOutput "$D\export.out"
    $null = $q.Handle; $script:started += $q; $null = Wait-Cli $q
    $rows = @(Get-Content $f); $n = ($rows[0] -split ',').Count
    $wrong = @($rows | Where-Object { ($_ -split ',').Count -ne $n })
    Check 'the CSV has points and as many fields in every row' ($rows.Count -gt 50 -and -not $wrong -and ($rows[-1] -match '\d\.\d')) "$($rows.Count) rows, $($rows[0]) / $($rows[-1])"
}

function Part-chrony {
    New-Item -ItemType Directory "$D\chr" | Out-Null
    [IO.File]::WriteAllText("$D\chr\chronyc.cmd", "@if not exist `"%~dp0%3.txt`" exit /b 1`r`n@type `"%~dp0%3.txt`"`r`n")
    $file = { param($n, $t) [IO.File]::WriteAllText("$D\chr\$n.txt", $t + "`n") }
    & $file 'tracking' '47505300,GPS,1,1766440000.123456789,0.000012345,-0.000000500,0.000010000,-12.345,0.001,0.050,0.000000001,0.000500000,16.0,Normal'
    & $file 'sources' "^,-,192.0.2.1,2,6,377,33,-0.000200000,-0.000210000,0.012000000`n#,*,GPS,0,4,377,7,0.053210000,0.053210000,0.001000000"
    & $file 'sourcestats' "192.0.2.1,10,5,640,-0.01,0.05,0.000001000,0.000200000`nGPS,16,8,240,-0.012,0.123,0.000001000,0.000900000"
    & $file 'clients' "127.0.0.1,0,0,127,127,4294967295,12,0,3,127,2`n192.0.2.77,1234,2,6,127,17,0,0,127,127,4294967295"
    $env:GPSDO_CHRONYC = "$D\chr\chronyc.cmd"
    Settings 'ntp-menu=1', 'theme=light'
    $p = App @('--page', 'ntp')
    $t = Until $p 'chrony' 'follows' 10
    Check 'chrony''s state and its clients' ($t -match 'follows this device \(GPS\)' -and $t -match '\+53\.210 ms' -and $t -match '192\.0\.2\.77: 1234 requests, last 17 s ago, 2 not answered') $t
    Shot $p "$D\chrony.png"
    Remove-Item "$D\chr\clients.txt"
    $t = Until $p 'chrony' 'sudo' 14
    Check 'read again after 10 s; the clients need root' ($t -match 'sudo lbe-mini-gpsdo-control-cli chrony-status --clients') $t
    Remove-Item "$D\chr\tracking.txt"
    $t = Until $p 'chrony' '^(?!.*follows)' 14
    Check 'chrony not running' ($t -and $t -notmatch 'follows') $t
    Check 'it closes by itself' (Close-App $p)
    $env:GPSDO_CHRONYC = $null
    $p = App @('--page', 'ntp'); Start-Sleep -Seconds 2
    Check 'no chrony group on Windows' (-not (Has $p 'chrony'))
    Check 'it closes by itself' (Close-App $p)
}

try { & "Part-$Part"; Write-Output 'part done' } catch { $l = $_.InvocationInfo.ScriptLineNumber; Check "stopped: $_ (line $l) $($_.ScriptStackTrace -split "`n" | Select-Object -Last 3)" $false }
finally { End-Part }
