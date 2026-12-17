# cir-status.ps1 —— 用 API 后端跑一遍所有测试,列出每个测试的失败原因
#
# 用法:
#   pwsh tools\cir-status.ps1                 # 表格(只看能不能编译)
#   pwsh tools\cir-status.ps1 -Run            # 编译 + 运行,和 expect.txt 比输出
#   pwsh tools\cir-status.ps1 -Group          # 按原因聚合
#   pwsh tools\cir-status.ps1 -Only vec,map   # 只看几个

param(
    [switch]$Group,
    [switch]$Run,
    [string]$Only = ''
)

$ErrorActionPreference = 'Continue'
$root   = Split-Path -Parent $PSScriptRoot
$compiler = Join-Path $root 'work\api-build\build-clang\clasp_api.exe'
# API 后端链接的是 LLVM 23 的库,生成 .ll 的 clang 也必须是 23 ——
# 22 的解析器不认识 23 打印的浮点常量(f0x…)
if (-not $env:CLASP_CLANG) {
    $c = 'E:\Dev_Evens\_LLVM\clang+llvm-23.1.7-x86_64-pc-windows-msvc\bin\clang.exe'
    if (Test-Path $c) { $env:CLASP_CLANG = $c }
}
if (-not (Test-Path $compiler)) {
    Write-Host "先构建 API 后端:" -ForegroundColor Red
    Write-Host "  cmake -S work/api-build -B work/api-build/build-clang -G Ninja \"
    Write-Host "        -DCMAKE_CXX_COMPILER=<clang++> -DLLVM_DIR=<llvm>/lib/cmake/llvm"
    exit 2
}

$tests = Get-ChildItem (Join-Path $root 'tests') -Directory |
         Where-Object { $_.Name -notin @('out', 'inc', 'negative') } |
         Sort-Object Name
if ($Only) {
    $want = $Only.Split(',') | ForEach-Object { $_.Trim() }
    $tests = $tests | Where-Object { $want -contains $_.Name }
}

$outDir = Join-Path $root 'tests\out'
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

$rows = @()
foreach ($t in $tests) {
    $exe = Join-Path $outDir ($t.Name + '.exe')
    Remove-Item $exe -Force -ErrorAction SilentlyContinue

    # 测试目录里如果有 stub.c(模拟外部 C 库),先编成 .obj 再链进来
    $linkArgs = @()
    $stubC = Join-Path $t.FullName 'stub.c'
    if (Test-Path $stubC) {
        $stubObj = Join-Path $outDir ($t.Name + '.stub.obj')
        $null = & $env:CLASP_CLANG -c $stubC -o $stubObj 2>&1
        if ($LASTEXITCODE -ne 0) {
            $rows += [pscustomobject]@{ Test = $t.Name; Ok = $false; Why = 'stub.c failed to compile' }
            continue
        }
        $linkArgs = @('--link', "$stubObj")
    }

    $err = & $compiler $t.FullName -o $exe @linkArgs 2>&1
    $rc  = $LASTEXITCODE

    if ($rc -eq 0 -and (Test-Path $exe)) {
        if ($Run) {
            $expPath = Join-Path $t.FullName 'expect.txt'
            $actual  = (& $exe 2>&1 | Out-String)
            $actual  = (($actual -replace "`r`n", "`n") -replace "`r", "`n").TrimEnd()
            $exp     = (Get-Content $expPath -Raw)
            $exp     = (($exp -replace "`r`n", "`n") -replace "`r", "`n").TrimEnd()
            if ($actual -eq $exp) {
                $rows += [pscustomobject]@{ Test = $t.Name; Ok = $true; Why = '' }
            } else {
                $rows += [pscustomobject]@{ Test = $t.Name; Ok = $false; Why = 'output mismatch' }
            }
        } else {
            $rows += [pscustomobject]@{ Test = $t.Name; Ok = $true; Why = '' }
        }
        continue
    }

    # 把多行错误压成一行,取最有信息量的那条
    $lines = @($err | ForEach-Object { ("$_" -replace '\s+', ' ').Trim() } | Where-Object { $_ -ne '' })
    $why = 'unknown'
    foreach ($l in $lines) {
        if ($l -match 'error:|invalid:|Does not|mismatch|unsupported|not implemented') { $why = $l; break }
    }
    if ($why -eq 'unknown' -and $lines.Count -gt 0) { $why = $lines[-1] }

    # 去掉 "路径:行:列: error: " 前缀,只留消息本体
    $why = $why -replace '^.*?:\d+:(?:\d+:)?\s*(?:error|warning):\s*', ''
    $why = $why -replace '^.*?:error:\s*', ''
    if ($why.Length -gt 90) { $why = $why.Substring(0, 90) + '…' }

    $rows += [pscustomobject]@{ Test = $t.Name; Ok = $false; Why = $why }
}

$ok = @($rows | Where-Object Ok).Count
Write-Host ""
Write-Host ("API 后端: {0} / {1} 通过" -f $ok, $rows.Count) -ForegroundColor Cyan
Write-Host ""

if ($Group) {
    $rows | Where-Object { -not $_.Ok } | Group-Object Why |
        Sort-Object Count -Descending |
        ForEach-Object {
            Write-Host ("  x{0,-3} {1}" -f $_.Count, $_.Name) -ForegroundColor Yellow
            Write-Host ("        " + (($_.Group | ForEach-Object { $_.Test }) -join ', ')) -ForegroundColor DarkGray
        }
} else {
    $rows | ForEach-Object {
        if ($_.Ok) {
            Write-Host ("  {0,-16} OK" -f $_.Test) -ForegroundColor Green
        } else {
            Write-Host ("  {0,-16} {1}" -f $_.Test, $_.Why)
        }
    }
}
Write-Host ""
