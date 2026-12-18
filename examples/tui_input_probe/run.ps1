$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$claspRoot = 'D:\_project\ClaspLanguage\clasp'
$compiler = Join-Path $claspRoot 'clasp.exe'
$clang23 = 'E:\Dev_Evens\_LLVM\clang+llvm-23.1.7-x86_64-pc-windows-msvc\bin\clang.exe'
if (Test-Path $clang23) { $env:CLASP_CLANG = $clang23 }
$exe = Join-Path $root 'tui_input_probe.exe'
$log = Join-Path $root 'tui_input_probe.log'
Push-Location $claspRoot
try { & $compiler $root -o $exe 2>&1 | Out-Null; $rc = $LASTEXITCODE } finally { Pop-Location }
if ($rc -ne 0) { throw "tui_input_probe compile failed (rc=$rc)" }
Write-Host "Built $exe"
Write-Host "Operate the console window, then press ESC. Log: $log"
& $exe 2>&1 | Tee-Object -FilePath $log
if ($LASTEXITCODE -ne 0) { throw "tui_input_probe exited with rc=$LASTEXITCODE" }
Write-Host "Probe finished. Send the contents of tui_input_probe.log."
