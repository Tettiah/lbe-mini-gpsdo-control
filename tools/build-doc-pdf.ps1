# Prints a brochure or guide to a PDF beside it with Microsoft Edge. @EDITION@ in the page becomes the text of -Edition.
# Usage:  powershell -ExecutionPolicy Bypass -File tools\build-doc-pdf.ps1 -Html docs\guides\install-windows.html [-Edition "Version 1.1.0, December 2026"]
param([Parameter(Mandatory)][string]$Html, [string]$Edition = 'Version 1.1.0, December 2026')
$ErrorActionPreference = 'Stop'
$Html = (Resolve-Path $Html).Path
$pdf = [IO.Path]::ChangeExtension($Html, '.pdf')
$page = [IO.Path]::ChangeExtension($Html, '.print.html')      # in the same folder, so that the pictures are found
$edge = @("${env:ProgramFiles(x86)}\Microsoft\Edge\Application\msedge.exe", "$env:ProgramFiles\Microsoft\Edge\Application\msedge.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $edge) { throw 'Microsoft Edge was not found.' }
$prof = Join-Path $env:TEMP ('lbe-mini-doc-edge-' + [guid]::NewGuid().ToString('N'))
try {
    [IO.File]::WriteAllText($page, [IO.File]::ReadAllText($Html).Replace('@EDITION@', $Edition), (New-Object Text.UTF8Encoding $false))
    if (Test-Path $pdf) { Remove-Item $pdf -Force }
    $p = Start-Process $edge -ArgumentList @('--headless=new', '--disable-gpu', "--user-data-dir=`"$prof`"", '--no-pdf-header-footer',
        '--virtual-time-budget=10000', "--print-to-pdf=`"$pdf`"", "`"$(([Uri]$page).AbsoluteUri)`"") -PassThru -WindowStyle Hidden
    if (-not $p.WaitForExit(90000)) { $p.Kill(); throw 'Edge took too long.' }
    Start-Sleep -Milliseconds 500
} finally { Remove-Item $page -Force -ErrorAction SilentlyContinue; Remove-Item $prof -Recurse -Force -ErrorAction SilentlyContinue }
if (-not (Test-Path $pdf)) { throw 'Edge did not write the PDF.' }
$pages = ([regex]::Matches([IO.File]::ReadAllText($pdf, [Text.Encoding]::GetEncoding(28591)), '/Type\s*/Page[^s]')).Count
'{0}: {1} pages, {2:N0} KB' -f [IO.Path]::GetFileName($pdf), $pages, ((Get-Item $pdf).Length / 1KB)
