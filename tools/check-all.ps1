param([switch]$NoBuild)

$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
$clang = 'E:\Dev_Evens\_LLVM\clang+llvm-23.1.7-x86_64-pc-windows-msvc\bin\clang.exe'
if ((-not $env:CLASP_CLANG) -and (Test-Path $clang)) {
    $env:CLASP_CLANG = $clang
}
Push-Location $root
try {
    if (-not $NoBuild) {
        pwsh -NoProfile -File tools\build.ps1
        if ($LASTEXITCODE -ne 0) { throw 'build failed' }
    }
    $checks = @(
        @{ Name = 'text';  File = 'tests\run.ps1' },
        @{ Name = 'negative'; File = 'tests\run-negative.ps1' },
        @{ Name = 'api';   File = 'tools\cir-status.ps1'; Args = @('-Run') },
        @{ Name = 'c-diff'; File = 'tools\c-diff\run.ps1' },
        @{ Name = 'mlir-poc'; File = 'tools\mlir-poc\run.ps1' },
        @{ Name = 'mlir-all'; File = 'tools\mlir-all-tests.ps1' }
    )
    $failed = @()
    foreach ($c in $checks) {
        Write-Host "=== $($c.Name) ===" -ForegroundColor Cyan
        $argsList = @('-NoProfile', '-File', $c.File)
        if ($c.Args) { $argsList += $c.Args }
        & pwsh @argsList
        if ($LASTEXITCODE -ne 0) {
            $failed += $c.Name
            Write-Host "FAIL: $($c.Name)" -ForegroundColor Red
        }
    }
    if ($failed.Count -gt 0) {
        Write-Host ("CHECK-ALL FAILED: {0}" -f ($failed -join ', ')) -ForegroundColor Red
        exit 1
    }
    Write-Host 'CHECK-ALL PASSED' -ForegroundColor Green
} finally {
    Pop-Location
}
