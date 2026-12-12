# Build clasp (the compiler), then run every example.
$ErrorActionPreference = 'Stop'
Push-Location $PSScriptRoot
try {
    $cc = if ($env:CC) { $env:CC } else { 'cc' }
    & $cc -std=c23 -O2 -Wall -Wextra -o clasp.exe src/claspc.c
    if ($LASTEXITCODE -ne 0) { Write-Host "build failed" -ForegroundColor Red; exit 1 }
    Write-Host "built clasp.exe" -ForegroundColor Green
} finally {
    Pop-Location
}
