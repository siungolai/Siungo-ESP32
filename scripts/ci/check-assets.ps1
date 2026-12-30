#Requires -Version 5.1

<#
.SYNOPSIS
    资产 / 隐私门检查：拒绝二进制签名类、日志、截图类与超大文件，命中隐私模式即违规。

.DESCRIPTION
    拒绝清单固定：
      - 扩展名 apk/exe/dll/jks/keystore/aab
      - 扩展名 log
      - 扩展名 png/jpg/jpeg（截图类；加 -AllowScreenshots 放行）
      - 单文件超过 512 KiB
      - 内容命中手机号、车牌、群号模式、非允许清单域名
    内容扫描前先遮蔽 64 位十六进制哈希，避免证据包 SHA256SUMS 这类清单里的哈希
    恰好含 11 位数字被误判为手机号。读取失败一律 fail closed，不静默跳过。
    允许域名登记在 scripts/ci/asset-allowlist.txt（域名 理由 日期）；
    路径例外登记在 scripts/ci/asset-exceptions.txt（路径 理由 日期）。

.PARAMETER Repo
    仓库目录，默认当前目录。

.PARAMETER Staged
    只检查暂存区（供 pre-commit 钩子调用）。

.PARAMETER All
    检查全部已跟踪文件。

.PARAMETER Quiet
    减少非违规输出。

.PARAMETER AllowScreenshots
    放行 png/jpg/jpeg 截图类文件。

.EXITCODE
    0 = 未发现违规；1 = 存在违规或读取失败。
#>
param(
    [string]$Repo,
    [switch]$Staged,
    [switch]$All,
    [switch]$Quiet,
    [switch]$AllowScreenshots
)

$ErrorActionPreference = 'Stop'

# git 输出按 UTF-8 解码，避免含中文文件名在 powershell.exe 5.1 下被误读成乱码路径
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
$OutputEncoding = [System.Text.Encoding]::UTF8

# ---------- 仓库目录定位 ----------
if ([string]::IsNullOrWhiteSpace($Repo)) {
    $Repo = (Get-Location).Path
}
$repoRoot = [System.IO.Path]::GetFullPath($Repo)
if (-not (Test-Path -LiteralPath $repoRoot)) {
    Write-Output "POLICY: 仓库目录不存在: $Repo"
    exit 1
}

$maxBytes = 512 * 1024
$violations = 0

$hardExt = @('apk', 'exe', 'dll', 'jks', 'keystore', 'aab')
$logExt  = @('log')
$shotExt = @('png', 'jpg', 'jpeg')

$phoneRegex  = '1[3-9]\d{9}'
$plateRegex  = '[京津沪渝冀豫云辽黑湘皖鲁新苏浙赣鄂桂甘晋蒙陕吉闽贵粤青藏川宁琼][A-Z][A-Z0-9]{5}'
$urlRegex    = 'https?://[^\s"''<>)\]]+'
$groupRegex  = '(?:群号|QQ群|qq群|QQ群号|group\s*id)\s*[:：]?\s*\d{5,12}'

# ---------- 允许清单（域名 理由 日期） ----------
$allowDomains = @()
$allowFile = Join-Path $repoRoot 'scripts/ci/asset-allowlist.txt'
if (Test-Path -LiteralPath $allowFile) {
    foreach ($line in (Get-Content -LiteralPath $allowFile)) {
        $trim = $line.Trim()
        if (-not $trim -or $trim.StartsWith('#')) { continue }
        $parts = $line -split '\s+', 3
        $domain = $parts[0].Trim()
        if ($domain) { $allowDomains += $domain }
    }
}

# ---------- 路径例外（路径 理由 日期） ----------
$exceptions = @()
$excFile = Join-Path $repoRoot 'scripts/ci/asset-exceptions.txt'
if (Test-Path -LiteralPath $excFile) {
    foreach ($line in (Get-Content -LiteralPath $excFile)) {
        $trim = $line.Trim()
        if (-not $trim -or $trim.StartsWith('#')) { continue }
        $parts = $line -split '\s+', 3
        $path = $parts[0].Trim()
        if ($path) {
            $reason = if ($parts.Count -ge 2) { $parts[1] } else { '' }
            $exceptions += [pscustomobject]@{ Path = $path; Reason = $reason }
        }
    }
}

function Test-Exception {
    param([string]$RelPath)
    foreach ($exc in $exceptions) {
        if ($RelPath -eq $exc.Path -or $RelPath -like "*$($exc.Path)*") {
            return $exc.Reason
        }
    }
    return $null
}

function Get-UrlHost {
    param([string]$Url)
    $clean = $Url.TrimEnd('.', ',', ';', ']', ')', '`', "'", '"')
    try {
        $u = [uri]$clean
        if ($u.Host) { return $u.Host }
    }
    catch { }
    $m = [regex]::Match($clean, '^https?://([^/:\\]+)')
    if ($m.Success) { return $m.Groups[1].Value }
    return ''
}

# 可注册域后缀匹配：host 等于白名单条目，或以 .条目 结尾（大小写不敏感）。
# 不用子串包含，避免 siungo.top.evil.example、evil-siungo.top 这类伪冒域名混过。
function Test-AllowedHost {
    param([string]$HostName)
    if ([string]::IsNullOrWhiteSpace($HostName)) { return $false }
    $hostLower = $HostName.TrimEnd('.').ToLowerInvariant()
    foreach ($wl in $allowDomains) {
        $wlLower = $wl.Trim().ToLowerInvariant()
        if (-not $wlLower) { continue }
        if ($hostLower -eq $wlLower) { return $true }
        if ($hostLower.EndsWith('.' + $wlLower)) { return $true }
    }
    return $false
}

# ---------- 收集待检文件 ----------
Push-Location -LiteralPath $repoRoot
try {
    if ($All) {
        $files = & git -c core.quotepath=false ls-files 2>$null
    }
    else {
        $files = & git -c core.quotepath=false diff --cached --name-only 2>$null
        if (-not $Staged -and @($files).Count -eq 0) {
            # 未显式指定时默认按暂存区；暂存区为空则回退到已跟踪文件
            $files = & git -c core.quotepath=false ls-files 2>$null
        }
    }
}
finally {
    Pop-Location
}

if (-not $Quiet) {
    Write-Output "待检文件: $(@($files).Count) 个；仓库: $repoRoot"
}

foreach ($rel in $files) {
    $rel = "$rel".Trim()
    if (-not $rel) { continue }
    $full = Join-Path $repoRoot $rel

    $excReason = Test-Exception -RelPath $rel
    if ($excReason) {
        if (-not $Quiet) {
            Write-Output "跳过 | $rel | 例外登记: $excReason"
        }
        continue
    }

    if (-not (Test-Path -LiteralPath $full)) { continue }

    $ext = [System.IO.Path]::GetExtension($rel).TrimStart('.').ToLowerInvariant()

    # Get-Item 的非终止错误进入 catch，读取失败一律 fail closed
    try {
        $item = Get-Item -LiteralPath $full -Force -ErrorAction Stop
    }
    catch {
        Write-Output "POLICY: ${rel}: 无法读取（$($_.Exception.Message)）"
        $violations++
        continue
    }

    # 扩展名硬拒绝
    if ($hardExt -contains $ext) {
        Write-Output "POLICY: ${rel}: 拒绝二进制/签名类文件（.$ext）"
        $violations++
        continue
    }
    if ($logExt -contains $ext) {
        Write-Output "POLICY: ${rel}: 拒绝日志文件（*.log）"
        $violations++
        continue
    }
    if ($shotExt -contains $ext -and -not $AllowScreenshots) {
        Write-Output "POLICY: ${rel}: 拒绝截图类文件（.$ext）；如需放行请走例外登记或 -AllowScreenshots"
        $violations++
        continue
    }

    # 体积上限
    if ($item.Length -gt $maxBytes) {
        $sizeKiB = [math]::Round($item.Length / 1024, 1)
        Write-Output "POLICY: ${rel}: 单文件 $sizeKiB KiB，超过 512 KiB 上限"
        $violations++
        continue
    }

    # 内容读取失败同样 fail closed
    try {
        $bytes = [System.IO.File]::ReadAllBytes($full)
    }
    catch {
        Write-Output "POLICY: ${rel}: 无法读取（$($_.Exception.Message)）"
        $violations++
        continue
    }
    if ($bytes.Count -eq 0) { continue }

    # 二进制跳过：前 4 KiB 内含空字节即视为二进制
    $hasNull = $false
    $limit = [math]::Min($bytes.Count - 1, 4095)
    for ($i = 0; $i -le $limit; $i++) {
        if ($bytes[$i] -eq 0) { $hasNull = $true; break }
    }
    if ($hasNull) { continue }

    $text = [System.Text.Encoding]::UTF8.GetString($bytes)

    # 64 位十六进制哈希先遮蔽，避免 SHA256 清单误报手机号
    $scanText = [regex]::Replace($text, '\b[0-9a-fA-F]{64}\b', '<sha256>')

    if ($scanText -match $phoneRegex) {
        Write-Output "POLICY: ${rel}: 内容命中手机号模式"
        $violations++
    }
    if ($scanText -match $plateRegex) {
        Write-Output "POLICY: ${rel}: 内容命中车牌模式"
        $violations++
    }
    if ($scanText -match $groupRegex) {
        Write-Output "POLICY: ${rel}: 内容命中群号模式"
        $violations++
    }

    foreach ($m in [regex]::Matches($text, $urlRegex)) {
        $hostName = Get-UrlHost -Url $m.Value
        if (-not $hostName) { continue }
        $hostOk = Test-AllowedHost -HostName $hostName
        if (-not $hostOk) {
            Write-Output "POLICY: ${rel}: 内容命中非白名单域名: $($m.Value)"
            $violations++
            break
        }
    }
}

if ($violations -gt 0) {
    Write-Output "检查结束: $violations 条违规。"
    exit 1
}
if (-not $Quiet) {
    Write-Output "检查结束: 未发现违规。"
}
exit 0
