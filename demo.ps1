# Build and run examples/ (demo; use make to build the compiler)
$ErrorActionPreference = 'Continue'
$root  = $PSScriptRoot
$clasp = Join-Path $root 'clasp.exe'
if (-not (Test-Path $clasp)) {
    Write-Host "Build clasp.exe first (run make)" -ForegroundColor Red
    exit 2
}
Get-ChildItem (Join-Path $root 'examples') -Directory |
    Where-Object { $_.Name -notin @('inc', 'editor', 'player') } |   # editor/player need extra linking
    Sort-Object Name |
    ForEach-Object {
        $exe = Join-Path $root ("examples/" + $_.Name + ".exe")
        Write-Host ("--- {0} ---" -f $_.Name) -ForegroundColor Cyan
        $out = & $clasp $_.FullName -o $exe 2>&1
        if ($LASTEXITCODE -ne 0) { $out | Select-Object -First 5; return }
        & $exe
        Write-Host ""
    }
