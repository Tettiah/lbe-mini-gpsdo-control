# The Windows app's Alerts, Events and Settings pages and what the app does as the owner of the device, on the
# simulator (see app-win1-lib.ps1 for the rules). Prints one line per check and RESULT: PASS or how many failed.
# Needs gui-test.exe beside gui.exe (app-win1-build.sh) for the parts that save a file.
# usage: powershell -NoProfile -ExecutionPolicy Bypass -File app-win1.ps1 [-Exe gui.exe] [-Cli cli.exe] [-Out folder] [-Only settings,alerts,...] [-Channel w1]
param([string]$Exe, [string]$Cli, [string]$Out, [string]$Only, [string]$Channel = 'w1')
. "$PSScriptRoot\app-win1-lib.ps1" -Exe $Exe -Cli $Cli -Out $Out -Channel $Channel
Remove-Item "$Out\test.log", "$Out\hooks.txt" -ErrorAction SilentlyContinue
$hook = 23610; $web = 23611
$parts = if ($Only) { $Only -split ',' } else { 'settings', 'alerts', 'readonly', 'hidden', 'reports', 'job', 'service', 'events', 'unplugged' }
function Hooks { if (Test-Path "$Out\hooks.txt") { @(Get-Content "$Out\hooks.txt" -Encoding utf8 | Select-Object -Skip $script:hooked) } else { @() } }
function New-Hooks { $script:hooked = 0; $script:hooked = @(Hooks).Count }
function Status($port) { (Invoke-WebRequest "http://127.0.0.1:$port/status" -UseBasicParsing -TimeoutSec 5).Content | ConvertFrom-Json }
function Count-In($list, $regex) { @($list | Where-Object { $_ -match $regex }).Count }

function Test-Settings {
    New-Part 'settings'
    $p = App
    Check 'the sixteen usual pages and the two new ones' ($Id['PG_ALERTS'] -eq $Id['PG_AUTO'] + 1 -and $Id['PG_EVENTS'] -eq $Id['PG_AUTO'] + 2)
    Page $p 'PG_AUTO'; $t = Seen $p
    Check 'Automation has no alert actions any more' ($t -match 'Automatic profiles' -and $t -notmatch 'Webhook URL|Run command|Alert actions|GPSDO_ALERT')
    Page $p 'PG_ALERTS'; $t = Seen $p
    Check 'Alerts has them, and the four new parts' ($t -match 'Alert actions' -and $t -match 'Webhook URL' -and $t -match 'What is reported' -and $t -match 'Still running' -and $t -match 'Reports' -and $t -match 'Output off after a long loss of lock')
    Check 'usual values' ((Text $p 'N_HOLD') -eq '3' -and (Text $p 'N_SATS') -eq '0' -and (Text $p 'N_CNO') -eq '0' -and (Text $p 'N_HOLDOVER') -eq '0' -and (Text $p 'N_BEAT') -eq '24' -and (Text $p 'N_OFF') -eq '30' -and (Text $p 'N_READY') -eq '15')
    Check 'nothing new is on' (-not (Is-Checked $p 'ID_AL_BEAT') -and -not (Is-Checked $p 'ID_AL_OFF') -and -not (Is-Checked $p 'ID_AL_REPORT_SEND') -and -not (Is-Checked $p 'ID_SET_READONLY') -and -not (Is-Checked $p 'ID_SET_HIDE') -and (Text $p 'ID_AL_REPORT') -eq 'Off' -and (Text $p 'ID_AL_FORMAT') -eq 'Automatic')
    Check 'nothing is saved unasked' ($null -eq (Saved 'LockOff') -and $null -eq (Saved 'Heartbeat') -and $null -eq (Saved 'AlertHold'))
    foreach ($s in @('N_HOLD', '10', 'AlertHold'), @('N_SATS', '5', 'AlertSats'), @('N_CNO', '30', 'AlertSignal'), @('N_HOLDOVER', '60', 'AlertHoldover'), @('N_OFF', '45', 'LockOffMin'), @('N_READY', '20', 'ReadyAfter')) {
        Set-Box $p $s[0] $s[1]; Check "$($s[2]) is saved" ((Saved $s[2]) -eq [int]$s[1])
    }
    foreach ($s in @('N_HOLD', '3601', 'AlertHold', 10, 3600), @('N_SATS', '51', 'AlertSats', 5, 50), @('N_CNO', '61', 'AlertSignal', 30, 60), @('N_HOLDOVER', '10081', 'AlertHoldover', 60, 10080), @('N_OFF', '0', 'LockOffMin', 45, 1440), @('N_OFF', '', 'LockOffMin', 45, 1440)) {
        Set-Box $p $s[0] $s[1]
        Check "$($s[2]) '$($s[1])' is refused, not cut" ((Saved $s[2]) -eq $s[3] -and (Seen $p) -match "'$($s[1])' is not a whole number from \d+ to $($s[4]): $($s[3]) is still used")
    }
    Set-Box $p 'N_OFF' '45'; Check 'the message goes once the number is right' ((Seen $p) -notmatch 'is not a whole number')
    Set-Box $p 'N_BEAT' '12'; Check 'hours are not saved while the message is off' ($null -eq (Saved 'Heartbeat'))
    Click $p 'ID_AL_BEAT'; Check 'Heartbeat 12' ((Saved 'Heartbeat') -eq 12)
    Set-Box $p 'N_BEAT' '168'; Check 'Heartbeat 168' ((Saved 'Heartbeat') -eq 168)
    Click $p 'ID_AL_OFF'; Check 'LockOff 1' ((Saved 'LockOff') -eq 1)
    Pick $p 'ID_AL_FORMAT' 2; Check 'HookFormat 2' ((Saved 'HookFormat') -eq 2)
    Check 'sending the figures waits for a report' (-not (Enabled $p 'ID_AL_REPORT_SEND'))
    Pick $p 'ID_AL_REPORT' 2; Check 'Report 2' ((Saved 'Report') -eq 2 -and (Enabled $p 'ID_AL_REPORT_SEND'))
    Click $p 'ID_AL_REPORT_SEND'; Check 'ReportSend 1, and the missing address is said' ((Saved 'ReportSend') -eq 1 -and (Seen $p) -match 'type its address above')
    foreach ($s in @('N_HOLD', 'A change must last'), @('N_SATS', 'Fewer than'), @('N_CNO', 'Mean signal below'), @('N_HOLDOVER', 'Holdover longer than'), @('N_BEAT', 'Hours between the messages'), @('N_OFF', 'Minutes without lock'), @('ID_AL_FORMAT', 'Message format'), @('ID_AL_REPORT', 'Reports'), @('ID_HOOK', 'Webhook URL'), @('ID_AL_BEAT', 'Send a message every'), @('ID_AL_OFF', 'Switch the output off when')) {
        $n = Reader-Name $p $s[0]; Check "a screen reader says '$n'" ($n -like "$($s[1])*")
    }
    Page $p 'PG_SETTINGS'; $t = Seen $p
    Check 'Settings has the three rows' ($t -match 'Read-only' -and $t -match 'No change of frequency, output, drive or registers can be made from this app\.' -and $t -match 'Hide the position' -and $t -match 'minutes of lock')
    Check "a screen reader says '$(Reader-Name $p 'N_READY')'" ((Reader-Name $p 'N_READY') -like 'Ready after*')
    Set-Box $p 'N_READY' '1441'; Check 'ReadyAfter 1441 is refused on its own page' ((Saved 'ReadyAfter') -eq 20 -and (Seen $p) -match "'1441' is not a whole number from 1 to 1440: 20 is still used")
    [W1]::Put((Ctl $p 'N_READY'), '25')                    # typed, not left: closing the window saves it
    Check 'the app closes' (Close-App $p)
    Check 'ReadyAfter 25 was saved while closing' ((Saved 'ReadyAfter') -eq 25)
    $p = App
    Check 'all is back after a restart' ((Text $p 'N_HOLD') -eq '10' -and (Text $p 'N_SATS') -eq '5' -and (Text $p 'N_CNO') -eq '30' -and (Text $p 'N_HOLDOVER') -eq '60' -and (Text $p 'N_BEAT') -eq '168' -and (Text $p 'N_OFF') -eq '45' -and (Text $p 'N_READY') -eq '25' -and (Is-Checked $p 'ID_AL_BEAT') -and (Is-Checked $p 'ID_AL_OFF') -and (Is-Checked $p 'ID_AL_REPORT_SEND') -and (Text $p 'ID_AL_REPORT') -eq 'Every month' -and (Text $p 'ID_AL_FORMAT') -eq 'Text for ntfy')
    Click $p 'ID_AL_BEAT'; Check 'Heartbeat 0 = off' ((Saved 'Heartbeat') -eq 0)
    Close-App $p | Out-Null
}

function Test-Alerts {                                     # lock is lost 8 s after the start for 10 s; a minute has 2 s
    New-Part 'alerts'; New-Hooks
    $env:GPSDO_SIM_FAULT = '8,10'; $env:GPSDO_SIM_MINUTE = '2'; $env:GPSDO_SIM_HEARTBEAT = '6'; $env:GPSDO_SIM_HURRY = '30'
    Save 'ActWebhook' "http://127.0.0.1:$hook/a"; Save 'LockOff' 1; Save 'LockOffMin' 2; Save 'Heartbeat' 24; Save 'AlertHold' 1; Save 'AlertHoldover' 1
    $p = App @('--http', "$web")
    Click $p 'ID_HOOK_TEST'; Check 'the test message is JSON' (Until { (Count-In (Hooks) '"text"') -ge 1 } 8)
    Pick $p 'ID_AL_FORMAT' 2; $n = @(Hooks).Count; Click $p 'ID_HOOK_TEST'
    Check 'and plain text for ntfy' (Until { $h = @(Hooks); $h.Count -gt $n -and $h[-1] -notmatch '"text"' -and $h[-1] -match 'POST /a HTTP/1.1 \S' } 8)
    Pick $p 'ID_AL_FORMAT' 0
    Check 'the output is on before' (Is-Checked $p 'ID_OUTPUT')
    Check 'the output goes off after two minutes without lock' (Until { -not (Is-Checked $p 'ID_OUTPUT') } 20)
    Check 'lock comes back' (Until { (Count-Events ',app,lock,PLL .* after ') -eq 1 } 20)
    Start-Sleep 2
    Check 'and the output stays off' (-not (Is-Checked $p 'ID_OUTPUT'))
    Check 'one alert for it in the log' ((Count-Events 'app,alert,.*output switched off.*without lock') -eq 1 -or (Count-Events 'app,alert,.*[Oo]utput .*lock') -eq 1)
    Check 'the change itself once' ((Count-Events 'app,output,output switched off') -eq 1)
    Check 'GPS signal lost and back, once each' ((Count-Events 'app,signal,"GPS signal lost, holdover') -eq 1 -and (Count-Events 'app,signal,GPS signal back after') -eq 1)
    Check 'PLL lost and back, once each' ((Count-Events 'app,lock,PLL') -eq 2)
    Check 'the holdover limit' ((Count-Events 'app,alert,in holdover for more than 1 min') -eq 1)
    Check 'start and connected first' ((Events)[1] -match ',app,start,"app started, version ' -and (Events)[2] -match ',app,connected,"device connected, firmware ')
    $h = Hooks
    Check 'each went to the webhook once' ((Count-In $h '"text".*ALERT +GPS signal lost') -eq 1 -and (Count-In $h '"text".*GPS signal back') -eq 1 -and (Count-In $h '"text".*[Oo]utput.*without lock') -eq 1)
    Check 'still running is sent, and is no event' ((Count-In $h 'RUNNING.*still running') -ge 2 -and (Count-Events 'still running') -eq 0)
    $t = Term $p
    Check 'and stands in the terminal' ($t -match 'RUNNING +still running: GPS signal' -and $t -match 'output 10 MHz off')
    $s = Status $web
    Check 'the status page lists the last five, none twice' (@($s.last_alerts).Count -eq 5 -and @($s.last_alerts | Group-Object text | Where-Object Count -gt 1).Count -eq 0)
    Check 'the app closes' (Close-App $p)
    Check 'stop is the last line' ((Events)[-1] -match ',app,stop,app stopped$')
}

function Test-Readonly {
    New-Part 'readonly'
    $env:GPSDO_SIM_FAULT = '7,6'; $env:GPSDO_SIM_MINUTE = '1'; $env:GPSDO_SIM_COMMANDS = "$Dir\commands.txt"
    Save 'ReadOnly' 1; Save 'LockOff' 1; Save 'LockOffMin' 2
    $p = App
    Check 'output, drive and frequency cannot be used' (-not ((Enabled $p 'ID_OUTPUT') -or (Enabled $p 'ID_DRIVE') -or (Enabled $p 'ID_WRITE') -or (Enabled $p 'ID_FACTORY') -or (Enabled $p 'ID_LOAD')))
    Check 'blink can, and the box says why' ((Enabled $p 'ID_BLINK') -and (All $p) -match 'read-only is switched on, see Settings')
    Say $p 'output off -y'; Say $p 'set 5M -y'
    Check 'the terminal refuses too' (Until { ([regex]::Matches((Term $p), 'Read-only')).Count -ge 2 } 8)
    Check 'the lock-off says that the output stays on, once' ((Until { (Count-Events 'app,alert,.*stays on') -eq 1 } 15) -and (Is-Checked $p 'ID_OUTPUT'))
    Check 'no write reached the device' (-not (Test-Path "$Dir\commands.txt") -or -not (Select-String -Path "$Dir\commands.txt" -Pattern '^\S+ 0[1345] ' -Quiet))
    Click $p 'ID_SET_READONLY'
    Check 'switched off: at once' ((Saved 'ReadOnly') -eq 0 -and (Enabled $p 'ID_OUTPUT') -and (Enabled $p 'ID_WRITE') -and (All $p) -notmatch 'read-only is switched on')
    Say $p 'drive 8 -y'; Check 'and a change goes through' (Until { (Count-Events ',app,setting,drive set to 8 mA') -eq 1 } 10)
    Close-App $p | Out-Null
}

function Test-Hidden {
    New-Part 'hidden'
    $latlon = '\b\d{1,3}\.\d{4,} ?[NSEW,]'                          # as every page writes a latitude or longitude
    Save 'HidePosition' 1; Save 'UbxOn' 1; Save 'UbxPort' "$($web + 1)"
    $p = App @('--page', 'position') -NoWait
    Start-Sleep 6
    foreach ($page in 'PG_HOME', 'PG_DASH', 'PG_POS', 'PG_AUTO') { Page $p $page; Check "no position on $page" ((Seen $p) -notmatch $latlon) }
    Check 'Home says hidden' ((All $p) -match 'hidden')
    Check 'the UBX bridge stays off and says why' ((All $p) -match 'Off: the position is hidden' -and (Saved 'UbxOn') -eq 1)
    Post-Click $p 'ID_UBX'; $d = Dialog $p; Check 'a click is refused with a message' ($d -ne [IntPtr]::Zero); if ($d -ne [IntPtr]::Zero) { Answer $d 2; Answer $d 1 }; Start-Sleep 1
    Page $p 'PG_POS'; Check 'the box of the reference is not there' (-not [W1]::IsWindowVisible((Ctl $p 'ID_REF')) -and (Seen $p) -match 'The position is hidden \(Settings\): distances are from the average')
    Say $p 'status -t 3'; Say $p 'ubx -t 2'; Until { (Term $p) -match 'hidden' } 10 | Out-Null; Start-Sleep 3
    Check 'the terminal shows none either' ((Term $p) -notmatch $latlon)
    Click $p 'ID_SET_HIDE'; Page $p 'PG_HOME'
    Check 'switched off: the position is back at once' ((Saved 'HidePosition') -eq 0 -and (Until { (Seen $p) -match $latlon } 8))
    Check 'and the UBX bridge, as it was left' (Until { (All $p) -match 'On, 0 programs?' -or (Is-Checked $p 'ID_UBX') } 5)
    Click $p 'ID_SET_HIDE'; Check 'hidden again at once' ((Seen $p) -notmatch $latlon -and -not (Is-Checked $p 'ID_UBX') -and (All $p) -match 'Off: the position is hidden')
    Close-App $p | Out-Null
    Save 'HidePosition' 1
    $q = Get-Process -Id ([W1]::Start($Exe, "--sim --history-dir `"$Dir\hist`" --demo-history 1 --export-csv `"$Dir\out.csv`" --with-position", "$Dir\tmp"))
    $script:started += $q; $q.WaitForExit(20000) | Out-Null
    $csv = if (Test-Path "$Dir\out.csv") { Get-Content "$Dir\out.csv" -TotalCount 1 } else { 'none' }
    Check 'an export has no position' ($csv -ne 'none' -and $csv -notmatch 'latitude|longitude')
}

function Test-Reports {                                    # a period of 8 s
    New-Part 'reports'; New-Hooks
    $env:GPSDO_SIM_PERIOD = '8'
    Save 'Report' 1; Save 'ReportSend' 1; Save 'ActWebhook' "http://127.0.0.1:$hook/r"; Save 'HookFormat' 1
    $p = App @('--page', 'alerts')
    Check 'a report is written by itself' (Until { @(Get-ChildItem "$Dir\data\reports" -ErrorAction SilentlyContinue).Count -ge 1 } 30)
    Check 'said on the page and in the terminal' (Until { (Seen $p) -match 'Report written: ' -and (Term $p) -match 'Report written: ' } 5)
    Check 'the figures were sent' (Until { (Count-In (Hooks) 'POST /r .*REPORT') -ge 1 } 8)
    $f = Get-ChildItem "$Dir\data\reports" | Select-Object -First 1; Check 'it has text' ((Get-Content $f.FullName -Raw).Length -gt 100)
    Pick $p 'ID_AL_REPORT' 0
    Post-Click $p 'ID_AL_REPORT_NOW'; Check 'Report now... asks for the file, and Cancel is quiet' (Cancelled $p 'Report of this month so far')
    Check 'the app closes' (Close-App $p)
    Remove-Item env:GPSDO_SIM_PERIOD; Save 'Report' 2; $env:GPSDO_TEST_SAVE = "$Dir\now.txt"
    $p = App @('--page', 'alerts') -Use $TestExe; Start-Sleep 3; Click $p 'ID_AL_REPORT_NOW'
    Check 'and writes it' (Until { (Test-Path "$Dir\now.txt") -and (Get-Item "$Dir\now.txt").Length -gt 100 -and (Seen $p) -match 'Report written: .*now\.txt' } 8)
    Check 'the month so far' ((Get-Content "$Dir\now.txt" -Raw) -match 'report for the month .*so far')
    Close-App $p | Out-Null
    $env:GPSDO_TEST_SAVE = "$Dir\no-such-folder\now.txt"
    $p = App @('--page', 'alerts') -Use $TestExe; Start-Sleep 3; Click $p 'ID_AL_REPORT_NOW'; Check 'a file that cannot be written is said' (Until { (Seen $p) -match 'Cannot write .*now\.txt \(error 3\)' } 8)
    Close-App $p | Out-Null
    Remove-Item "$Dir\hist\*"; Remove-Item "$Dir\data\reports" -Recurse
    Set-Content "$Dir\data\reports" 'a file where the folder should be'; $env:GPSDO_SIM_PERIOD = '8'; Save 'Report' 1
    $p = App @('--page', 'alerts'); Check 'a report that cannot be written is said' (Until { (Seen $p) -match 'Cannot write the report .*error \d+' } 30)
    Close-App $p | Out-Null
}

function Test-Job {                                        # http in the app's own terminal, a fault meanwhile
    New-Part 'job'
    $env:GPSDO_SIM_FAULT = '9,7'; Save 'AlertHold' 1
    $p = App; Say $p "http -p $web"
    Check 'http runs in the terminal' (Until { try { (Status $web) -ne $null } catch { $false } } 10)
    Check 'the app reports while it runs' (Until { (Count-Events 'GPS signal back after') -eq 1 } 25)
    Start-Sleep 1; $a = @((Status $web).last_alerts)
    Check "its page lists each alert once ($($a.Count))" ($a.Count -eq 5 -and @($a | Group-Object text | Where-Object Count -gt 1).Count -eq 0)
    Command $p $Id['ID_STOP']; Check 'the app closes' (Close-App $p)
}

function Test-Service {
    New-Part 'service'; New-Hooks
    $env:GPSDO_SIM_FAULT = '9,5'; $env:GPSDO_SIM_HEARTBEAT = '3'; $env:GPSDO_SIM_MINUTE = '1'
    Save 'ActWebhook' "http://127.0.0.1:$hook/s"; Save 'Heartbeat' 24; Save 'LockOff' 1; Save 'LockOffMin' 1; Save 'Report' 1
    $s = Run-Cli @('serve', '--alerts', '-t', '20') "$Dir\serve.txt"
    Until { (Get-Content "$Dir\serve.txt" -Raw) -match 'Service ready' } 10 | Out-Null
    $p = App @('--page', 'alerts') -NoWait; Start-Sleep 3
    Check 'the boxes are grey and the page says why' ((Seen $p) -match 'The service that has the device does this\. See its configuration file\.' -and -not ((Enabled $p 'ID_AL_BEAT') -or (Enabled $p 'ID_AL_OFF') -or (Enabled $p 'ID_AL_REPORT') -or (Enabled $p 'ID_HOOK') -or (Enabled $p 'ID_AL_REPORT_SEND')))
    Check 'except the limits, which count for what the app shows' ((Enabled $p 'N_SATS') -and -not (Enabled $p 'N_OFF'))
    Check 'the service has ended' ($s.WaitForExit(30000))
    $h = Hooks; $e = Events
    Check "the app did nothing about it ($(@($h).Count) messages)" (@($h).Count -eq 0 -and (Count-In $e ',app,(signal|lock|fix|alert|output|connected)') -eq 0)
    Check 'the service did, once' ((Count-In $e ',service,signal,"GPS signal lost') -eq 1)
    Check 'then the app has the device, and the boxes work' (Until { (Enabled $p 'ID_AL_BEAT') -and (Enabled $p 'N_SATS') -and (Enabled $p 'ID_HOOK') } 15)
    Check 'and says so in the log' (Until { (Count-Events ',app,connected,') -eq 1 } 5)
    Check 'its own messages begin' (Until { (Count-In (Hooks) 'still running') -ge 1 } 10)
    Close-App $p | Out-Null
}

function Test-Events {
    New-Part 'events'
    $lines = @('utc,source,kind,text') + (1..600 | ForEach-Object { "2026-11-$('{0:00}' -f (1 + [math]::Floor($_ / 60)))T10:$('{0:00}' -f ($_ % 60)):00Z,service,setting,event number $_" })
    [IO.File]::WriteAllLines("$Dir\data\events.csv", $lines)
    $p = App @('--page', 'events')
    Check 'the newest 500' (Until { (Seen $p) -match 'The newest 500 events' } 8)
    $n = [W1]::Send((Ctl $p 'ID_EV_LIST'), 0x1004, [IntPtr]::Zero, [IntPtr]::Zero); Check "500 rows ($n)" ([int]$n -eq 500)
    Until { (Count-Events ',app,connected') -eq 1 } 5 | Out-Null; Start-Sleep 2
    $r = @(Rows $p | Select-Object -First 3)
    Check "newest first, three columns, readable: $($r[0])" ($r[0] -match '^\d{4}-\d\d-\d\d \d\d:\d\d:\d\d \| Source: app, Event: device connected' -and $r[1] -match ' \| Source: app, Event: app started' -and $r[2] -match '\| Source: service, Event: event number 600$')
    Say $p 'drive 16 -y'
    Check 'a new line appears by itself' (Until { (Rows $p | Select-Object -First 1) -match 'drive set to 16 mA' } 8)
    Check 'still 500' ([int][W1]::Send((Ctl $p 'ID_EV_LIST'), 0x1004, [IntPtr]::Zero, [IntPtr]::Zero) -eq 500)
    Check "a screen reader says '$(Reader-Name $p 'ID_EV_LIST')'" ((Reader-Name $p 'ID_EV_LIST') -eq 'Events')
    Post-Click $p 'ID_EV_EXPORT'; Check 'Export... asks for the file, and Cancel is quiet' (Cancelled $p 'Export the event log as CSV')
    Close-App $p | Out-Null
    $env:GPSDO_TEST_SAVE = "$Dir\copy.csv"; $p = App @('--page', 'events') -Use $TestExe; Start-Sleep 2; $n = @(Events).Count
    Click $p 'ID_EV_EXPORT'
    Check "Export writes the whole log ($($n - 1) events)" (Until { (Seen $p) -match "$($n - 1) events written to .*copy\.csv" -and @(Get-Content "$Dir\copy.csv").Count -eq $n } 8)
    Close-App $p | Out-Null
    $env:GPSDO_TEST_SAVE = "$Dir\data\events.csv"; $p = App @('--page', 'events') -Use $TestExe; Start-Sleep 2; Click $p 'ID_EV_EXPORT'
    Check 'never over the log itself' ((Until { (Seen $p) -match 'That is the event log itself' } 6) -and @(Events).Count -gt $n)
    Close-App $p | Out-Null; Remove-Item env:GPSDO_TEST_SAVE
    Remove-Item "$Dir\data" -Recurse; Set-Content "$Dir\data" 'no folder'
    $p = App @('--page', 'events'); Start-Sleep 3
    Check 'a log that cannot be written is said once' (([regex]::Matches((Term $p), 'event log in .* cannot be written')).Count -eq 1)
    Check "and the page says: $([regex]::Match((Seen $p), 'No events yet\.|The event log cannot be read[^\r\n]*').Value)" ((Seen $p) -match 'No events yet\.|The event log cannot be read')
    Check 'the app closes' (Close-App $p)
}

function Test-Unplugged {
    New-Part 'unplugged'
    $env:GPSDO_SIM_GONE = '7'; $env:GPSDO_SIM_UNPLUGGED = "$Dir\gone"
    $p = App; Set-Content "$Dir\gone" 'x'
    Check 'unplugged is one alert' (Until { (Count-Events ',app,disconnected,device disconnected') -eq 1 } 15)
    Start-Sleep 2; Check 'without a second line' ((Count-Events ',app,disconnected,') -eq 1)      # now: once it is back, GPSDO_SIM_GONE takes it away again
    Remove-Item "$Dir\gone"
    Check 'connected again' (Until { (Count-Events ',app,connected,device connected again') -ge 1 } 15)
    Post-Click $p 'ID_CLEARHIST'; $d = Dialog $p; if ($d -ne [IntPtr]::Zero) { Answer $d 6 }
    Check 'clearing the history is an event' (Until { (Count-Events ',app,clear,saved history cleared') -eq 1 } 8)
    Close-App $p | Out-Null
}

$began = Get-Date
try {
    $listen = Start-Process powershell -PassThru -WindowStyle Hidden -ArgumentList "-NoProfile -ExecutionPolicy Bypass -File `"$Repo\tests\scripts\phase8\hook-listener.ps1`" -Port $hook -Log `"$Out\hooks.txt`" -Seconds 900"
    $null = $listen.Handle; $script:started += $listen
    New-Hooks
    foreach ($part in $parts) { try { & "Test-$part" } catch { Check "$part ran to its end: $_ ($($_.InvocationInfo.ScriptLineNumber))" $false } ; foreach ($x in $script:started) { if ($x.Id -ne $listen.Id -and -not $x.HasExited) { Stop-Process -Id $x.Id -Force; $x.WaitForExit(3000) | Out-Null } } }
} finally { End-All }
Log "$([int]((Get-Date) - $began).TotalSeconds) s"
Log $(if ($bad) { "RESULT: FAIL ($bad)" } else { 'RESULT: PASS' })
exit $bad
