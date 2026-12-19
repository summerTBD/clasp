# Negative / diagnostic tests.
#
# Every case under tests/negative/ is a package that MUST FAIL to compile.
#   expect.txt      one or more substrings that must appear in the diagnostic
#   expect.line     optional: the 1-based source line the first error must point at
#
# The checks are run through the unified clasp compiler.
param(
    [string]$Only = ''
)

$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
$out = Join-Path $PSScriptRoot 'out'
New-Item -ItemType Directory -Force -Path $out | Out-Null

function Collapse([string]$s) {
    if ($null -eq $s) { return '' }
    return (($s -replace '\s+', ' ').Trim())
}

$compilers = @()
$clasp = Join-Path $root 'clasp.exe'
if (-not (Test-Path $clasp)) { $clasp = Join-Path $root 'clasp' }
if (-not (Test-Path $clasp)) {
    Write-Host "build clasp first (make or tools/build-linux.sh)" -ForegroundColor Red
    exit 2
}
if (-not $env:CLASP_CLANG) {
    $c = 'E:\Dev_Evens\_LLVM\clang+llvm-23.1.7-x86_64-pc-windows-msvc\bin\clang.exe'
    if (Test-Path $c) { $env:CLASP_CLANG = $c }
}
$compilers += [pscustomobject]@{ Name = 'clasp'; Exe = $clasp }

$cases = Get-ChildItem (Join-Path $PSScriptRoot 'negative') -Directory | Sort-Object Name
if ($Only) {
    $want = $Only.Split(',') | ForEach-Object { $_.Trim() }
    $cases = $cases | Where-Object { $want -contains $_.Name }
}

$pass = 0
$fail = 0
$details = @()

foreach ($case in $cases) {
    $expectPath = Join-Path $case.FullName 'expect.txt'
    if (-not (Test-Path $expectPath)) {
        $fail += $compilers.Count
        $details += ("{0}: missing expect.txt" -f $case.Name)
        Write-Host ("  FAIL {0} (no expect.txt)" -f $case.Name) -ForegroundColor Red
        continue
    }
    $expect = @(Get-Content $expectPath -Raw | ForEach-Object { $_ -split '\r?\n' } |
                Where-Object { $_.Trim() -ne '' } | ForEach-Object { Collapse $_ })
    $linePath = Join-Path $case.FullName 'expect.line'
    $expectLine = ''
    if (Test-Path $linePath) { $expectLine = (Get-Content $linePath -Raw).Trim() }

    foreach ($compiler in $compilers) {
        $exeOut = Join-Path $out ("neg_{0}_{1}.exe" -f $case.Name, $compiler.Name)
        Remove-Item $exeOut -Force -ErrorAction SilentlyContinue
        $raw = (& $compiler.Exe $case.FullName -o $exeOut 2>&1 | Out-String)
        $rc = $LASTEXITCODE
        $ok = $true
        $why = ''

        if ($rc -eq 0) {
            $ok = $false
            $why = 'compiled successfully; expected a diagnostic'
        } elseif ($raw -notmatch 'error:') {
            $ok = $false
            $why = 'non-zero exit without an "error:" diagnostic: ' + (Collapse $raw)
        } else {
            $flat = Collapse $raw
            foreach ($e in $expect) {
                if (-not $flat.Contains($e)) {
                    $ok = $false
                    $why = "missing expected diagnostic text: $e"
                    break
                }
            }
            if ($ok -and $expectLine -and
                $raw -notmatch (':' + [regex]::Escape($expectLine) + ':\s*error:')) {
                $ok = $false
                $why = "diagnostic does not point at line $expectLine"
            }
        }

        if ($ok) {
            $pass++
            Write-Host ("  OK   {0} [{1}]" -f $case.Name, $compiler.Name) -ForegroundColor Green
        } else {
            $fail++
            $one = (Collapse $raw)
            if ($one.Length -gt 240) { $one = $one.Substring(0, 240) + '...' }
            $details += ("{0} [{1}]: {2}`n--- compiler output ---`n{3}" -f $case.Name, $compiler.Name, $why, $one)
            Write-Host ("  FAIL {0} [{1}]: {2}" -f $case.Name, $compiler.Name, $why) -ForegroundColor Red
        }
    }
}

Write-Host ""
if ($fail -eq 0) {
    Write-Host ("PASS  {0}/{0} negative checks" -f $pass) -ForegroundColor Green
    exit 0
}
$details | ForEach-Object { Write-Host $_ }
Write-Host ("FAIL  {0} of {1} negative checks" -f $fail, ($pass + $fail)) -ForegroundColor Red
exit 1
