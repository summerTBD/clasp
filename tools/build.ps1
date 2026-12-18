$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root 'work\api-build-mlir\build'
$clangxx = 'E:\Dev_Evens\_LLVM\clang+llvm-23.1.7-x86_64-pc-windows-msvc\bin\clang++.exe'
if (-not (Test-Path $clangxx)) { $clangxx = 'clang++' }
& cmake -S (Join-Path $root 'work\api-build-mlir') -B $build -G Ninja `
    '-DCMAKE_BUILD_TYPE=Release' "-DCMAKE_CXX_COMPILER=$clangxx"
if ($LASTEXITCODE -ne 0) { throw 'clasp configure failed' }
& cmake --build $build --target clasp_api
if ($LASTEXITCODE -ne 0) { throw 'clasp build failed' }
Copy-Item (Join-Path $build 'clasp_api.exe') (Join-Path $root 'clasp.exe') -Force
Write-Host "built $root\clasp.exe (CIR + LLVM C++ API backend)"
