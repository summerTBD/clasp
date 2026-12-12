$ErrorActionPreference = 'Stop'
Push-Location $PSScriptRoot
$cc = if ($env:CC) { $env:CC } else { 'cc' }
& $cc -std=c23 -O2 -Wall -Wextra -o clasp.exe src/claspc.c
if ($LASTEXITCODE -ne 0) { Write-Host "build failed"; exit 1 }
Get-ChildItem examples -Directory | Where-Object { $_.Name -ne 'inc' } | Sort-Object Name | ForEach-Object {
    $exe = Join-Path $PSScriptRoot ("examples/" + $_.Name + ".exe")
    Write-Host ("--- {0} ---" -f $_.Name) -ForegroundColor Cyan
    $out = & ./clasp.exe $_.FullName 2>&1
    if ($LASTEXITCODE -ne 0) { $out | Select-Object -First 5; return }
    if (Test-Path $exe) { & $exe }
    Write-Host ""
}
Pop-Location