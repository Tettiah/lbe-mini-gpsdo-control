# Pictures of the pages: every page in every theme from one start of the app per theme.
# usage: powershell -NoProfile -ExecutionPolicy Bypass -File app-win1-shots.ps1 [-Exe gui.exe] [-Out folder]
#          [-Themes light,black] [-Pages PG_ALERTS,PG_EVENTS,PG_SETTINGS,PG_AUTO | all] [-Size 1100x800, 100x100 = the smallest the app allows] [-Hidden] [-Service] [-Dpi 96] [-Channel w1]
#        -Dpi: draw at that scale, with gui-test.exe (app-win1-build.sh); else the scale of this PC
param([string]$Exe, [string]$Out, [string]$Themes = 'light,black', [string]$Pages = 'PG_ALERTS,PG_EVENTS,PG_SETTINGS,PG_AUTO', [string]$Size, [switch]$Hidden, [switch]$Service, [int]$Dpi, [string]$Channel = 'w1')
. "$PSScriptRoot\app-win1-lib.ps1" -Exe $Exe -Out $Out -Channel $Channel
if ($Pages -eq 'all') { $Pages = ($Id.Keys | Where-Object { $_ -clike 'PG_*' -and $_ -ne 'PG_COUNT' } | Sort-Object { $Id[$_] }) -join ',' }
try {
    foreach ($theme in $Themes -split ',') {
        New-Part "shots-$theme"
        Save 'AlertSats' 4; Save 'Heartbeat' 24; Save 'Report' 1; Save 'LockOff' 0
        Save 'NtpMenu' 1; Save 'Favourites' 'Lab 10 MHz|10M;Transverter|28.8M;Two and a half ms|2.5ms;Sound card|24.576M'
        'utc,name,seconds,strongest_four_dbhz,satellites_used,satellites_received', '2026-12-20T10:00:00Z,"Window sill",60,38.4,7.1,11.0', '2026-12-21T10:00:00Z,"Roof",60,47.9,12.3,19.5' + (1..12 | ForEach-Object { "2026-12-$('{0:00}' -f $_)T10:00:00Z,`"Place $_`",60,$(30 + $_).5,8.0,12.0" }) | Set-Content "$Dir\data\antenna.csv" -Encoding ascii
        if ($Hidden) { Save 'HidePosition' 1; Save 'ReadOnly' 1 }
        "utc,source,kind,text", "2026-12-01T08:00:00Z,service,start,`"service started, version 1.0.3`"", "2026-12-01T08:15:00Z,command,setting,frequency set to 10 MHz" | Set-Content "$Dir\data\events.csv" -Encoding ascii
        $env:GPSDO_SIM_FAULT = '4,8'; $env:GPSDO_SIM_LEAP = '260000'
        if ($Service) { $s = Run-Cli @('serve') "$Dir\serve.txt"; Start-Sleep 2 }
        if ($Dpi) { $env:GPSDO_TEST_DPI = "$Dpi" }
        $p = App @('--theme', $theme) -NoWait:$Service -Use $(if ($Dpi) { $TestExe } else { $Exe })
        Start-Sleep 14
        $w, $h = if ($Size) { $Size -split 'x' } else { 0, 0 }
        foreach ($page in $Pages -split ',') { Page $p $page; Start-Sleep -Milliseconds 700; Shot $p "$Out\$($page.Substring(3).ToLower())-$theme.png" $w $h }
        Close-App $p | Out-Null
        if ($Service) { Stop-Process -Id $s.Id }
    }
} finally { End-All }
