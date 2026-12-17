param(
    [ValidateSet('text', 'api')][string]$Backend = 'text',
    [string]$Out = '',
    [string]$Clang = ''
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $Clang) {
    if ($env:CLASP_CLANG) { $Clang = $env:CLASP_CLANG } else { $Clang = 'clang' }
}

$work = Join-Path $root 'work'
New-Item -ItemType Directory -Force $work | Out-Null
$audio = Join-Path $root 'third_party\miniaudio'
$obj1 = Join-Path $work 'miniaudio.obj'
$obj2 = Join-Path $work 'clasp_miniaudio.obj'

& $Clang -O2 -c (Join-Path $audio 'miniaudio.c') -o $obj1
if ($LASTEXITCODE -ne 0) { throw 'miniaudio.c compile failed' }
& $Clang -O2 -c (Join-Path $audio 'clasp_miniaudio.c') -o $obj2
if ($LASTEXITCODE -ne 0) { throw 'clasp_miniaudio.c compile failed' }

if (-not $Out) { $Out = Join-Path $work 'player.exe' }
if ($Backend -eq 'api') {
    $compiler = Join-Path $root 'work\api-build\build-clang\clasp_api.exe'
} else {
    $compiler = Join-Path $root 'clasp.exe'
}
$link = '"' + $obj1 + '" "' + $obj2 + '"'
& $compiler (Join-Path $root 'examples\player') -o $Out --link $link
if ($LASTEXITCODE -ne 0) { throw 'clasp build failed' }
Write-Host "built $Out"
