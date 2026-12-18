$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$claspRoot = 'D:\_project\ClaspLanguage\clasp'
$compiler = Join-Path $claspRoot 'clasp.exe'
$clang23 = 'E:\Dev_Evens\_LLVM\clang+llvm-23.1.7-x86_64-pc-windows-msvc\bin\clang.exe'
if (Test-Path $clang23) { $env:CLASP_CLANG = $clang23 }
$exe = Join-Path $root 'input_probe.exe'
$log = Join-Path $root 'input_probe.log'
$link = '-LD:/_project/needles/build/_deps/raylib-build/raylib/Release -lraylib -luser32 -lgdi32 -lwinmm -lshell32 -lole32 -ladvapi32 -lopengl32'
Push-Location $claspRoot
try { & $compiler $root -o $exe --link $link 2>&1 | Out-Null; $rc = $LASTEXITCODE } finally { Pop-Location }
if ($rc -ne 0) { throw "input_probe compile failed (rc=$rc)" }
Write-Host "Built $exe"
Write-Host "Operate the window, then close it (or press ESC). Log: $log"
& $exe 2>&1 | Tee-Object -FilePath $log
if ($LASTEXITCODE -ne 0) { throw "input_probe exited with rc=$LASTEXITCODE" }
Write-Host "Probe finished. Send the contents of input_probe.log."
