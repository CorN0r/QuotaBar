# glm_probe — GLM Coding Plan 额度端点真机探针

`probe_usage.ps1`：用与 QuotaBar 完全相同的方式调用智谱
`open.bigmodel.cn/api/monitor/usage/quota/limit`，把响应 JSON 原样导出，供
`ParseGlmResponse` 契约锁定 / 字段漂移 / 服务端错误包排查用。

- 密钥来源：`%LOCALAPPDATA%\QuotaBar\secrets.dat`（DPAPI CurrentUser 解密），只在内存中，
  只发往 bigmodel.cn 本身，不打印、不落盘。取段规则与 `App` 一致：
  - `QBARSEC2`（现网格式）：段序 = `config.json` 的 `accounts` 顺序，取第一个 GLM 账户
    （`type = 2`）那一段；无 Key 类账户（Codex / Antigravity）在其中是占位空段，不影响取段。
  - `QBARSEC1`（旧格式）：固定 kimi / deepseek / glm 三段，取第 3 段。
- 请求形态：GET，`Authorization: <裸Key>`（**无 Bearer 前缀**，与监控端点约定一致）。
- **这个端点把业务错误也包在 HTTP 200 里**：先看正文 `success` 字段，为 `false` 时 `code` /
  `msg` 是服务端错误码与文案（实测伪造 Key → 1000「身份验证失败」、不带 Authorization → 1001，
  全表见 docs.bigmodel.cn/cn/faq/api-code）。
- 2026-09-12 真机样本即由本探针导出并锁定为 `glm_response.json`（首版按社区旧形态实现解析
  失败，靠它定位到 CREDIT_LIMIT 新契约）。**默认输出文件名就是它**，排查问题时务必用
  `-OutFile` 另起文件名，不要覆盖锁定样本。

## 用法

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File probe_usage.ps1 [-DryRun] [-OutFile <文件名>]
```

- `-DryRun`：只定位并解密 Key（报告段号 / 长度 / 形态），不发请求、不写文件——用来确认取段正确。
- `-OutFile`：输出文件，相对本目录或绝对路径，默认 `glm_response.json`。

排查示例（写到临时目录，不碰仓库里的锁定样本）：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File probe_usage.ps1 -OutFile "$env:TEMP\glm_response.json"
```

导出的响应里含账户额度数字。仓库里只保留 `glm_response.json` 这一份锁定样本，
其余导出（尤其是带日期的排查文件）不要提交。
