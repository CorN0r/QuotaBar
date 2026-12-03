# glm_probe: 用与 QuotaBar 相同的方式真实调用 GLM monitor/quota/limit,导出响应 JSON 供契约分析。
# 密钥仅从 secrets.dat(DPAPI CurrentUser)读入内存,只发给 bigmodel.cn 本身;不打印密钥。
# 默认输出 glm_response.json —— 注意它会覆盖 2026-09-12 的锁定样本,排查问题时请用 -OutFile 另起文件名。
#
# 用法:
#   powershell -NoProfile -ExecutionPolicy Bypass -File probe_usage.ps1 [-DryRun] [-OutFile <文件名>]
#   -DryRun    只定位并解密 Key(报告段号 / 长度 / 形态),不发请求、不写文件
#   -OutFile   输出文件(相对本目录或绝对路径),默认 glm_response.json
param(
    [switch]$DryRun,
    [string]$OutFile = 'glm_response.json'
)
$ErrorActionPreference = 'Stop'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
Add-Type -AssemblyName System.Security

$dataDir = Join-Path $env:LOCALAPPDATA 'QuotaBar'
$bytes = [IO.File]::ReadAllBytes((Join-Path $dataDir 'secrets.dat'))
$magic = [Text.Encoding]::ASCII.GetString($bytes, 0, 8)

# 布局: 8 字节 magic + N 段 (4 字节 LE 长度 + DPAPI blob);无 Key 类账户(Codex / Antigravity)是占位空段
$blobs = New-Object System.Collections.Generic.List[byte[]]
$p = 8
while ($p + 4 -le $bytes.Length) {
    $len = [BitConverter]::ToInt32($bytes, $p)
    $p += 4
    if ($len -lt 0 -or $p + $len -gt $bytes.Length) { throw "blob 长度越界 (p=$p len=$len)" }
    if ($len -eq 0) {
        $blobs.Add((New-Object byte[] 0))
    } else {
        $blobs.Add([byte[]]$bytes[$p..($p + $len - 1)])
    }
    $p += $len
}

# 定位 GLM 那一段:
#   QBARSEC2 = 按 config.json 的 accounts 顺序逐段,取第一个 GLM 账户(type = 2)
#   QBARSEC1 = 固定 kimi/deepseek/glm 三段,取第 3 段
$index = -1
if ($magic -eq 'QBARSEC2') {
    $cfg = Get-Content -Raw -Encoding UTF8 (Join-Path $dataDir 'config.json') | ConvertFrom-Json
    for ($i = 0; $i -lt $cfg.accounts.Count; $i++) {
        if ([int]$cfg.accounts[$i].type -eq 2) { $index = $i; break }
    }
    if ($index -lt 0) { throw 'config.json 里没有 GLM 账户 (type=2)' }
} elseif ($magic -eq 'QBARSEC1') {
    $index = 2
} else {
    throw "secrets.dat magic 不识别: $magic"
}
if ($index -ge $blobs.Count) { throw "secrets.dat 只有 $($blobs.Count) 段,取不到第 $($index + 1) 段" }
if ($blobs[$index].Length -eq 0) { throw "第 $($index + 1) 段是空段: 该账户没有保存 Key" }

$plain = [System.Security.Cryptography.ProtectedData]::Unprotect(
    $blobs[$index], $null, [System.Security.Cryptography.DataProtectionScope]::CurrentUser)
$glmKey = [Text.Encoding]::UTF8.GetString($plain)
if (-not $glmKey) { throw 'GLM Key 为空' }
$shape = if ($glmKey -match '^[A-Za-z0-9_\-]+\.[A-Za-z0-9_\-]+$') { '<id>.<secret>' } else { '其它' }
Write-Host "GLM Key: secrets 第 $($index + 1) 段,长度 $($glmKey.Length),形态 $shape"
if ($DryRun) {
    Write-Host 'DryRun: 未发请求,未写文件'
    return
}

$url = 'https://open.bigmodel.cn/api/monitor/usage/quota/limit'
$headers = @{
    'Authorization'   = $glmKey   # 监控端点约定:裸 Key,无 Bearer 前缀
    'Accept-Language' = 'en-US,en'
    'Content-Type'    = 'application/json'
}

try {
    $resp = Invoke-WebRequest -Uri $url -Headers $headers -Method Get -UseBasicParsing
    $status = [int]$resp.StatusCode
    $body = $resp.Content
} catch {
    # 非 2xx:从异常中取响应体与状态码
    $stream = $_.Exception.Response.GetResponseStream()
    $reader = New-Object IO.StreamReader($stream)
    $body = $reader.ReadToEnd()
    $status = [int]$_.Exception.Response.StatusCode
}

$out = if ([IO.Path]::IsPathRooted($OutFile)) { $OutFile } else { Join-Path $PSScriptRoot $OutFile }
[IO.File]::WriteAllText($out, $body, (New-Object Text.UTF8Encoding($false)))
Write-Host "HTTP $status,$($body.Length) 字符 -> $out"
Write-Host '提示: 这个端点把业务错误也包在 HTTP 200 里,先看正文里的 success 字段'
