# Every test is a package (a directory with main.clsp + expect.txt)
$ErrorActionPreference = 'Continue'
$root  = Split-Path -Parent $PSScriptRoot
$clasp = Join-Path $root 'clasp.exe'
if (-not (Test-Path $clasp)) { $clasp = Join-Path $root 'clasp' }
$out   = Join-Path $PSScriptRoot 'out'
$cases = $PSScriptRoot

if (-not (Test-Path $clasp)) { Write-Host "build clasp first (make or tools/build-linux.sh)" -ForegroundColor Red; exit 2 }
New-Item -ItemType Directory -Force -Path $out | Out-Null

function Normalize([string]$s) {
    if ($null -eq $s) { return '' }
    return (($s -replace "`r`n", "`n") -replace "`r", "`n").TrimEnd()
}

$pass = 0
$fail = 0
$msgs = @()

Get-ChildItem $cases -Directory | Where-Object { $_.Name -notin @('out', 'inc', 'negative') } | Sort-Object Name | ForEach-Object {
    $name = $_.Name
    $pkg  = $_.FullName
    $exe  = Join-Path $cases "$name.exe"
    # 测试目录里如果有 stub.c(模拟外部 C 库),先编成 .obj 再链进来
    $linkArgs = @()
    $linkObjs = @()
    $stubC = Join-Path $pkg 'stub.c'
    if (Test-Path $stubC) {
        $stubObj = Join-Path $out "$name.stub.obj"
        $null = & clang -c $stubC -o $stubObj 2>&1
        if ($LASTEXITCODE -ne 0) {
            $fail++
            $msgs += ("{0}: stub.c failed to compile" -f $name)
            Write-Host ("  FAIL {0} (stub)" -f $name) -ForegroundColor Red
            return
        }
        $linkObjs += $stubObj
    }
    # POSIX 上 tui 的终端层在独立 C 文件里
    if ($name -eq 'tui' -and -not $IsWindows) {
        $tuiC = Join-Path $root 'std\tui_posix.c'
        if (-not (Test-Path $tuiC)) { $tuiC = Join-Path $root 'std/tui_posix.c' }
        $tuiObj = Join-Path $out "$name.tui_posix.obj"
        $null = & clang -c $tuiC -o $tuiObj 2>&1
        if ($LASTEXITCODE -ne 0) {
            $fail++
            $msgs += ("{0}: tui_posix.c failed to compile" -f $name)
            Write-Host ("  FAIL {0} (tui stub)" -f $name) -ForegroundColor Red
            return
        }
        $linkObjs += $tuiObj
    }
    if ($linkObjs.Count -gt 0) {
        $linkArgs = @('--link', ($linkObjs -join ' '))
    }
    $null = & $clasp $pkg @linkArgs 2>&1
    if ($LASTEXITCODE -ne 0) {
        $fail++
        $msgs += ("{0}: compile failed" -f $name)
        Write-Host ("  FAIL {0} (compile)" -f $name) -ForegroundColor Red
        return
    }
    $stdinFile = Join-Path $pkg 'stdin.txt'
    if (Test-Path -LiteralPath $stdinFile) {
        $inputText = [IO.File]::ReadAllText($stdinFile)
        $actual = Normalize ((($inputText | & $exe) | Out-String))
    } else {
        $actual = Normalize ((& $exe | Out-String))
    }
    $expPath = Join-Path $pkg 'expect.txt'
    if (-not (Test-Path $expPath)) {
        $fail++
        $msgs += ("{0}: missing expect.txt" -f $name)
        Write-Host ("  FAIL {0} (no expect.txt)" -f $name) -ForegroundColor Red
        return
    }
    $exp = Normalize (Get-Content $expPath -Raw)
    if ($actual -eq $exp) {
        $pass++
        Write-Host ("  OK   {0}" -f $name) -ForegroundColor Green
    } else {
        $fail++
        $msgs += ("{0}: output mismatch`n--- expected ---`n{1}`n--- actual ---`n{2}" -f $name, $exp, $actual)
        Write-Host ("  FAIL {0}" -f $name) -ForegroundColor Red
    }
}

Write-Host ""
if ($fail -eq 0) {
    Write-Host ("PASS  {0}/{0}" -f $pass) -ForegroundColor Green
    exit 0
}
$msgs | ForEach-Object { Write-Host $_ }
Write-Host ("FAIL  {0} of {1}" -f $fail, ($pass + $fail)) -ForegroundColor Red
exit 1
