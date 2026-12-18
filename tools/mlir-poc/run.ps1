$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$compiler = Join-Path $root 'work\api-build-mlir\build\clasp_api.exe'
$mlirTools = 'E:\Dev_Evens\_vcpkg\installed\x64-windows-release\tools\llvm'
$mlirOpt = Join-Path $mlirTools 'mlir-opt.exe'
$mlirTranslate = Join-Path $mlirTools 'mlir-translate.exe'
$outDir = Join-Path $PSScriptRoot 'out'
New-Item -ItemType Directory -Force $outDir | Out-Null
if (-not $env:CLASP_CLANG) {
    $env:CLASP_CLANG = 'E:\Dev_Evens\_LLVM\clang+llvm-23.1.7-x86_64-pc-windows-msvc\bin\clang.exe'
}
foreach ($p in @($compiler, $mlirOpt, $mlirTranslate)) {
    if (-not (Test-Path $p)) { throw "missing tool: $p" }
}

$cases = @(
    @{ Name = 'main';   Dir = $PSScriptRoot;                         Expected = 69;  BadCheck = $true },
    @{ Name = 'float';  Dir = (Join-Path $PSScriptRoot 'cases\float');  Expected = 7;   BadCheck = $false },
    @{ Name = 'array';  Dir = (Join-Path $PSScriptRoot 'cases\array');  Expected = 32;  BadCheck = $false },
    @{ Name = 'struct'; Dir = (Join-Path $PSScriptRoot 'cases\struct'); Expected = 46;  BadCheck = $false },
    @{ Name = 'mem';    Dir = (Join-Path $PSScriptRoot 'cases\mem');    Expected = 46;  BadCheck = $false },
    @{ Name = 'atomic'; Dir = (Join-Path $PSScriptRoot 'cases\atomic'); Expected = 111; BadCheck = $false },
    @{ Name = 'fp';     Dir = (Join-Path $PSScriptRoot 'cases\fp');     Expected = 7;   BadCheck = $false },
    @{ Name = 'not';    Dir = (Join-Path $PSScriptRoot 'cases\not');    Expected = 8;   BadCheck = $false },
    @{ Name = 'string'; Dir = (Join-Path $PSScriptRoot 'cases\string'); Expected = 98;  BadCheck = $false },
    @{ Name = 'static'; Dir = (Join-Path $PSScriptRoot 'cases\static'); Expected = 6;   BadCheck = $false },
    @{ Name = 'global'; Dir = (Join-Path $PSScriptRoot 'cases\global'); Expected = 6;   BadCheck = $false },
    @{ Name = 'hello';  Dir = (Join-Path $PSScriptRoot 'cases\hello');  Expected = 0;   BadCheck = $false; ExpectOut = 'hello, clasp! 42' }
)

$passed = 0
foreach ($c in $cases) {
    $caseOut = Join-Path $outDir $c.Name
    New-Item -ItemType Directory -Force $caseOut | Out-Null
    $mlirPath = Join-Path $caseOut 'main.mlir'
    $exePath = Join-Path $caseOut 'main.exe'
    $optPath = Join-Path $caseOut 'opt.mlir'
    $llPath = Join-Path $caseOut 'main.ll'
    Remove-Item $mlirPath, $exePath, $optPath, $llPath -Force -ErrorAction SilentlyContinue

    Push-Location $root
    try {
        $env:CLASP_EMIT_MLIR = $mlirPath
        & $compiler $c.Dir -o $exePath 2>&1 | Out-Null
        $rc = $LASTEXITCODE
    } finally {
        Remove-Item Env:CLASP_EMIT_MLIR -ErrorAction SilentlyContinue
        Pop-Location
    }
    if ($rc -ne 0) { throw "MLIR POC compile failed for $($c.Name) (rc=$rc)" }
    if (-not (Test-Path $mlirPath)) { throw "no MLIR output for $($c.Name)" }
    $mlirText = Get-Content $mlirPath -Raw
    if ($mlirText -notmatch 'cir#\d+') { throw "no CIR id locations in $($c.Name)" }

    & $mlirOpt $mlirPath --verify-each -o $optPath
    if ($LASTEXITCODE -ne 0) { throw "mlir-opt failed for $($c.Name) (rc=$LASTEXITCODE)" }
    & $mlirTranslate --mlir-to-llvmir $mlirPath -o $llPath
    if ($LASTEXITCODE -ne 0) { throw "mlir-translate failed for $($c.Name) (rc=$LASTEXITCODE)" }

    $runOut = (& $exePath 2>&1 | Out-String).TrimEnd()
    if ($LASTEXITCODE -ne $c.Expected) {
        throw "$($c.Name) returned $LASTEXITCODE, expected $($c.Expected)"
    }
    if ($null -ne $c.ExpectOut -and $runOut -ne $c.ExpectOut) {
        throw "$($c.Name) printed '$runOut', expected '$($c.ExpectOut)'"
    }

    if ($c.BadCheck) {
        # Remove a verifier-required return operand and confirm mlir-opt reports
        # the source line together with the CIR instruction anchor.
        $badText = [regex]::Replace($mlirText,
            '(?m)^(\s*)llvm\.return\s+%\S+\s+:\s*i32\s+(loc\(#loc\d+\))\s*$',
            '$1llvm.return $2')
        if ($badText -eq $mlirText) { throw 'could not create verifier-failure input' }
        $badPath = Join-Path $caseOut 'bad.mlir'
        Set-Content $badPath -Value $badText -Encoding ascii
        $badErr = (& $mlirOpt $badPath --verify-each -o (Join-Path $caseOut 'bad_out.mlir') 2>&1 | Out-String)
        $badRc = $LASTEXITCODE
        if ($badRc -eq 0) { throw 'bad MLIR unexpectedly verified' }
        if ($badErr -notmatch 'main\.clsp#cir\d+:\d+:0: error:') {
            throw "verifier diagnostic lacks CIR anchor: $badErr"
        }
    }

    $passed += 1
    Write-Host ("{0} PASS" -f $c.Name)
}

Write-Host 'MLIR POC PASS'
Write-Host ("  {0}/{1} cases: CIR -> MLIR -> mlir-opt --verify-each -> mlir-translate -> LLVM IR" -f $passed, $cases.Count)
Write-Host '  verifier error carries main.clsp#cirN:line:0'
