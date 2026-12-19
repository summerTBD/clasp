$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$repo = Split-Path -Parent (Split-Path -Parent $root)
$cases = Join-Path $root 'cases'
$out = Join-Path $root 'out'
New-Item -ItemType Directory -Force $out | Out-Null
$clang = 'E:\Dev_Evens\_LLVM\clang+llvm-23.1.7-x86_64-pc-windows-msvc\bin\clang.exe'
if (-not (Test-Path $clang)) { $clang = 'clang' }
if ($env:CLASP_CLANG -and (Test-Path $env:CLASP_CLANG)) { $clang = $env:CLASP_CLANG }
$claspExe = Join-Path $repo 'clasp.exe'
if (-not (Test-Path $claspExe)) { $claspExe = Join-Path $repo 'clasp' }
$hostIsWindows = [System.Runtime.InteropServices.RuntimeInformation]::IsOSPlatform(
    [System.Runtime.InteropServices.OSPlatform]::Windows)
$oracleTarget = @()
if ($hostIsWindows) { $oracleTarget = @('--target=x86_64-pc-windows-msvc') }
$oracleLibs = @()
if (-not $hostIsWindows) { $oracleLibs = @('-lm') }
$claspLink = @()
if (-not $hostIsWindows) { $claspLink = @('--link', '-lm') }
$failed = @()
$total = 0
foreach ($caseDir in Get-ChildItem $cases -Directory | Sort-Object Name) {
    $name = $caseDir.Name
    $cSrc = Join-Path $caseDir.FullName 'case.c'
    $claspSrc = Join-Path $caseDir.FullName 'main.clsp'
    if (-not (Test-Path $cSrc) -or -not (Test-Path $claspSrc)) { continue }
    $total++
    $cExe = Join-Path $out "${name}_c.exe"
    $claspOut = Join-Path $out "${name}_clasp.exe"
    & $clang @oracleTarget -std=c99 -O0 $cSrc -o $cExe @oracleLibs 2>&1 | Out-Null
    if ($LASTEXITCODE -ne 0) { $failed += "${name}: C reference compile failed"; continue }
    $env:CLASP_CLANG = $clang
    Push-Location $repo
    try {
        & $claspExe $caseDir.FullName -o $claspOut @claspLink 2>&1 | Out-Null
        $claspRc = $LASTEXITCODE
    } finally { Pop-Location }
    if ($claspRc -ne 0) {
        $failed += "${name}: clasp compile failed (rc=$claspRc)"
        continue
    }
    $outputs = @()
    foreach ($exe in @($cExe, $claspOut)) {
        $text = (& $exe 2>&1 | Out-String)
        $rc = $LASTEXITCODE
        $text = (($text -replace "`r`n", "`n") -replace "`r", "`n").TrimEnd()
        $outputs += [pscustomobject]@{Exe=$exe;Text=$text;Rc=$rc}
    }
    if ($outputs[0].Text -ne $outputs[1].Text) {
        $failed += "${name}: stdout mismatch"
        Write-Host "-- $name --" -ForegroundColor Yellow
        Write-Host ("C:    {0}" -f $outputs[0].Text)
        Write-Host ("clasp:{0}" -f $outputs[1].Text)
    } elseif ($outputs[0].Rc -ne $outputs[1].Rc) {
        $failed += "${name}: exit code mismatch (C=$($outputs[0].Rc) clasp=$($outputs[1].Rc))"
    } else {
        Write-Host ("{0}: PASS" -f $name)
    }
}
Write-Host ("C-DIFF: {0}/{1} passed" -f ($total - $failed.Count), $total)
if ($failed.Count -gt 0) {
    $failed | ForEach-Object { Write-Host $_ -ForegroundColor Red }
    exit 1
}
