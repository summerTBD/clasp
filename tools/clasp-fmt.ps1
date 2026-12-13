$ErrorActionPreference = 'Stop'
<#
  clasp-fmt.ps1 —— .clsp 的格式化器

  只做三件安全的事:
    1. 按花括号深度重新缩进(4 空格)
    2. 去掉行尾空白
    3. 连续空行压成一行

  不重排行、不加空格、不改 token —— 所以永远不会改变语义。
  (clang-format 做不到这一点:`:=` 会被拆成 `: =`,`name:` 会被当 C 标签)

  用法:
    .\tools\clasp-fmt.ps1 <文件或目录>
#>

function Format-Source([string]$text) {
    $out      = New-Object System.Collections.Generic.List[string]
    $depth    = 0
    $lastBlank = $false

    foreach ($raw in ($text -split "`r?`n")) {
        $line = $raw.TrimEnd()
        $t    = $line.Trim()

        if ($t -eq '') {
            if (-not $lastBlank -and $out.Count -gt 0) { $out.Add('') }
            $lastBlank = $true
            continue
        }
        $lastBlank = $false

        # 行首是闭括号 -> 先回退一级
        if ($t -match '^[}\)]') { $depth = [Math]::Max(0, $depth - 1) }

        $out.Add(('    ' * $depth) + $t)

        # 统计本行的括号变化(粗略:注释和字符串里的括号会算进来,极少见)
        $opens  = ([regex]::Matches($t, '\{')).Count
        $closes = ([regex]::Matches($t, '\}')).Count
        if ($t -notmatch '^[}\)]') { $depth += $opens - $closes }
        else { $depth += $opens - ($closes - 1) }
    }

    return ($out -join "`n") + "`n"
}

$target = if ($args.Count -ge 1) { $args[0] } else { '.' }
$files  = if (Test-Path $target -PathType Container) {
    Get-ChildItem $target -Recurse -Filter *.clsp | Where-Object { $_.FullName -notmatch '\\out\\' }
} else { Get-Item $target }

$changed = 0
foreach ($f in $files) {
    $old = Get-Content -Raw $f.FullName
    $new = Format-Source $old
    if ($new -ne $old) {
        Set-Content -NoNewline -Path $f.FullName -Value $new
        Write-Host "formatted: $($f.Name)"
        $changed++
    }
}
Write-Host "$changed file(s)"