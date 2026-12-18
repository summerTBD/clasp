$ErrorActionPreference = 'Stop'
$root = 'D:\_project\ClaspLanguage\clasp'
$compiler = Join-Path $root 'work\api-build-mlir\build\clasp_api.exe'
$mlirTools = 'E:\Dev_Evens\_vcpkg\installed\x64-windows-release\tools\llvm'
$mlirOpt = Join-Path $mlirTools 'mlir-opt.exe'
$mlirTranslate = Join-Path $mlirTools 'mlir-translate.exe'
$clang = 'E:\Dev_Evens\_LLVM\clang+llvm-23.1.7-x86_64-pc-windows-msvc\bin\clang.exe'
$env:CLASP_CLANG = $clang
$outDir = Join-Path $root 'work\mlir_all_regress'
New-Item -ItemType Directory -Force $outDir | Out-Null
$tests = Get-ChildItem (Join-Path $root 'tests') -Directory |
    Where-Object { $_.Name -notin @('out', 'inc', 'negative') } | Sort-Object Name
$rows = @()
foreach ($t in $tests) {
    $caseDir = Join-Path $outDir $t.Name
    New-Item -ItemType Directory -Force $caseDir | Out-Null
    $mlir = Join-Path $caseDir 'main.mlir'
    $ll = Join-Path $caseDir 'main.ll'
    $optOut = Join-Path $caseDir 'opt.mlir'
    $compiledExe = Join-Path $caseDir 'compiler.exe'
    $runExe = Join-Path $caseDir 'run.exe'
    $stubObj = Join-Path $caseDir 'stub.obj'
    Remove-Item $mlir, $ll, $optOut, $compiledExe, $runExe, $stubObj -Force -ErrorAction SilentlyContinue
    $linkArgs = @()
    $runLink = @()
    $stubC = Join-Path $t.FullName 'stub.c'
    if (Test-Path $stubC) {
        & $clang -c $stubC -o $stubObj 2>&1 | Out-Null
        if ($LASTEXITCODE -ne 0) { $rows += [pscustomobject]@{Test=$t.Name;Ok=$false;Why='stub compile failed'}; continue }
        $linkArgs = @('--link', $stubObj)
        $runLink = @($stubObj)
    }
    $env:CLASP_EMIT_MLIR = $mlir
    $err = & $compiler $t.FullName -o $compiledExe @linkArgs 2>&1 | Out-String
    $crc = $LASTEXITCODE
    Remove-Item Env:CLASP_EMIT_MLIR -ErrorAction SilentlyContinue
    if ($crc -ne 0) {
        $why = ($err -split "`r?`n" | Where-Object { $_ -match 'error:|mlir-poc:' } | Select-Object -First 1)
        if (-not $why) { $why = "compile rc=$crc" }
        $rows += [pscustomobject]@{Test=$t.Name;Ok=$false;Why=$why}
        continue
    }
    $verr = & $mlirOpt $mlir --verify-each -o $optOut 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0) {
        $why = ($verr -split "`r?`n" | Where-Object { $_ -match 'error:' } | Select-Object -First 1)
        $rows += [pscustomobject]@{Test=$t.Name;Ok=$false;Why=$why}
        continue
    }
    & $mlirTranslate --mlir-to-llvmir $mlir -o $ll 2>&1 | Out-Null
    if ($LASTEXITCODE -ne 0) { $rows += [pscustomobject]@{Test=$t.Name;Ok=$false;Why='mlir-translate failed'}; continue }
    & $clang --target=x86_64-pc-windows-msvc $ll @runLink -o $runExe -Wno-override-module 2>&1 | Out-Null
    if ($LASTEXITCODE -ne 0) { $rows += [pscustomobject]@{Test=$t.Name;Ok=$false;Why='clang link failed'}; continue }
    $actual = (& $runExe 2>&1 | Out-String)
    $actual = (($actual -replace "`r`n", "`n") -replace "`r", "`n").TrimEnd()
    $exp = Get-Content (Join-Path $t.FullName 'expect.txt') -Raw
    $exp = (($exp -replace "`r`n", "`n") -replace "`r", "`n").TrimEnd()
    if ($actual -eq $exp) {
        $rows += [pscustomobject]@{Test=$t.Name;Ok=$true;Why=''}
    } else {
        $rows += [pscustomobject]@{Test=$t.Name;Ok=$false;Why='output mismatch'}
    }
}
$passed = @($rows | Where-Object Ok).Count
$rows | ConvertTo-Json -Depth 3 | Set-Content (Join-Path $outDir 'results.json') -Encoding utf8
Write-Host ("MLIR ALL TESTS: {0}/{1}" -f $passed, $rows.Count)
$rows | Where-Object { -not $_.Ok } | ForEach-Object { Write-Host ("FAIL {0}: {1}" -f $_.Test, $_.Why) }
exit ([int]($passed -ne $rows.Count))
