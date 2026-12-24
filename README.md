<div align="center">

<img src="assets/branding/png/quotabar-128.png" width="88" alt="QuotaBar" />

# QuotaBar

**把 AI 编程额度钉在 Windows 11 任务栏上**

Kimi Code · Codex · GLM Coding Plan · DeepSeek · Antigravity · OpenRouter —— 余额与用量一眼可见，不必打开任何控制台。

[![Release](https://img.shields.io/github/v/release/CorN0r/QuotaBar?color=4C7EF9&label=%E6%9C%80%E6%96%B0%E7%89%88)](https://github.com/CorN0r/QuotaBar/releases/latest)
![平台](https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-0078D4)
![许可](https://img.shields.io/badge/%E8%AE%B8%E5%8F%AF%E8%AF%81-MIT-green)
![自测](https://img.shields.io/badge/%E8%87%AA%E6%B5%8B-592%20%E9%A1%B9-brightgreen)

**[⬇ 下载最新版](https://github.com/CorN0r/QuotaBar/releases/latest)**

<img src="docs/screenshots/overview.png" width="820" alt="额度看板 —— 账户卡片墙" />

<sub>额度看板：每账户一张卡片 —— 额度仪表、重置倒计时、续航赛跑条（同时看 5h 与周窗口，显示更危急的一个）；已暂停监控的账户收进底部折叠条。</sub>

<img src="docs/screenshots/embedded-taskbar.png" alt="嵌入任务栏" />

<sub>嵌入模式：融合进任务栏的小条（单行 / 双行），原厂图标 + 双窗口额度。</sub>

<img src="docs/screenshots/quick-peek.png" width="360" alt="快览浮层" />
<img src="docs/screenshots/account-inspector.png" width="450" alt="账户检查器" />

<sub>快览浮层：点嵌入条、托盘图标或按 Alt+Q，在任务栏上方直接查看全部账户。账户检查器：点卡片，从右侧滑出该账户的用量趋势、Key 管理与预警阈值。</sub>

</div>

## ✨ 特性

- **六类数据源**：Kimi Code 周期额度（5h 滚动 + 周窗）、Codex / ChatGPT 订阅（免密直连）、智谱 GLM Coding Plan（5h / 周 / 月度调用）、DeepSeek API 余额、**Antigravity 订阅额度**（经本机 Antigravity 免密直连，Gemini 池 5h / 周）、**OpenRouter**（自动兼容 Management Key 查账户总余额 `/api/v1/credits` 与普通 Key 查单 Key 预算/用量及免费模型日额 `/api/v1/key`）—— 多账户各一张卡片，随时增删。
- **四种显示模式**：**嵌入任务栏**（推荐，融合单行/双行）/ **桌面浮条**（可吸附任务栏、按住 Ctrl 直接拖动）/ **圆环浮标** / 仅托盘。
- **快览浮层**：点任务栏嵌入条、点托盘图标或按 `Alt+Q`，在任务栏上方直接查看全部账户的额度、重置倒计时与续航预估，不用打开主窗口；密钥失效时在浮层里粘贴新 Key 即可修复。
- **账户检查器**：点任意卡片，从右侧滑出该账户的用量趋势（近 24 小时 / 7 天 / 30 天，悬停出十字准星）、API Key 管理、「测试连接」、逐账户预警阈值与删除账户。
- **用量洞察**：每账户滚动采样 30 天历史 —— 趋势折线 + 消耗速率 + **预计用尽时间** + 金额账户今日消耗；卡片上的续航赛跑条同时看 5h 与周两个窗口，按近期消耗速度判断额度能否撑到下次重置，显示更危急的一个。
- **监控范围三态**：每个账户只有一个开关 —— 钉在任务栏（查询并常驻显示）/ 仅面板（查询，不占任务栏）/ 已暂停（停止查询，收进底部折叠条）。
- **低额预警**：Win11 Toast 通知（失败自动回落托盘气球）+ 逐账户阈值（继承全局 / 关闭 / 自定义档）。额度重置另有独立提醒：触发范围与提醒方式可选，独立弹窗不受系统勿扰影响。
- **平台重置监控**：主窗口「重置监控」页汇总 Codex、Antigravity、Claude、Grok Bot 的公开预告和确认，按北京时间展示公告时间与适用范围，支持打开各平台的 [AIHOT 重置日历](https://aihot.news/codex-reset)。首次打开页面或启用预告提醒后，每 10 分钟匿名检查一次，跟随全局查询暂停。
- **AIHOT 重置预告提醒**：在「显示与系统 → 刷新与提醒」中开启。发现仍待发生的重置或发卡预告时，QuotaBar 会显示置顶弹窗，点「确认」后收起或显示下一条。「查看详情」可打开重置监控页，未确认的预告会在应用重启后恢复。
- **手机推送（经 Hermes）**：在「显示与系统 → 刷新与提醒」打开后，经本机已配置的 [Hermes Agent](https://github.com/NousResearch/hermes-agent) 将提醒发到微信、飞书或 Telegram 等平台。可选「仅高优」或「全部提醒」，也可定时接收 DeepSeek 和 OpenRouter 的昨日消费日报。
- **深浅双主题**：跟随系统 / 深色 / 浅色，即点即换；低额度值段自动变琥珀 / 红。
- **添加卡片自动识别平台**：粘贴 API Key 即选中对应平台（Kimi / GLM / DeepSeek / OpenRouter）；本机已登录的 Codex、正在运行的 Antigravity 可一键接入。卡片标题可拖拽排序。
- **原生 Win32**：单进程、单文件 exe（约 1 MB，静态 CRT，无运行时依赖）；高 DPI、全屏自动隐藏、Explorer 重启自恢复、开机自启可选。

<p align="center">
<img src="docs/screenshots/reset-monitor.png" width="680" alt="重置监控" /><br/>
<sub>重置监控：汇总 Codex、Antigravity、Claude、Grok Bot 的公开重置公告与确认记录，按北京时间展示（数据来源 AIHOT）。</sub>
</p>

<p align="center">
<img src="docs/screenshots/display-settings.png" width="680" alt="显示与系统" /><br/>
<sub>显示与系统：实时预览与密度预设 / 外观与主题 / 位置定位 / 刷新与提醒 / 启动与数据，所见即所得、自动保存。</sub>
</p>

## 🚀 快速开始

1. 从 [**Releases**](https://github.com/CorN0r/QuotaBar/releases/latest) 下载 `QuotaBar-vX.Y.Z-x64.zip`，解压直接运行 `QuotaBar.exe`（无需安装）。
2. 首次运行自动打开主窗口 —— 点「**添加卡片**」粘贴对应平台的 API Key 即建卡即查询；**Codex 免密**：先用 [Codex CLI](https://github.com/openai/codex) 登录一次即可；**Antigravity 免密**：启动 Antigravity 并登录 Google 账户即可，卡片经它的本机服务只读查询（Antigravity 未运行时显示「未运行」，启动后约一分钟内自动连接）。
3. 托盘左键开关**快览浮层**，双击打开主窗口；右键：快览浮层 / 立即刷新 / 完整工作台 / 显示设置 / 暂停查询 / 仅托盘 / 退出。

自检用 `QuotaBar.exe --selftest`。592 项合成自测离线运行，结果写入程序同目录的 `selftest.txt`。

## 🛠 从源码构建

```bat
build.bat                                              :: MSVC（VS2022 BuildTools），产出 build\QuotaBar.exe
cmake -B build-cmake -G "Visual Studio 17 2022" -A x64 :: 备选：CMake
python tools\make_release.py                           :: 构建 + 592 项自测门禁 + 打包 dist\QuotaBar-vX.Y.Z-x64.zip
```

> 源码均为 UTF-8；`build.bat` 须保持 GBK + CRLF（cmd 兼容），勿转码。

## 🔒 数据与隐私

- 全部数据只存本机 `%LOCALAPPDATA%\QuotaBar\`：`config.json`（设置，无密钥）、`secrets.dat`（**DPAPI 加密**，绑定当前 Windows 账户）、`cache.json` / `history.json`（快照与历史，无密钥）、`logs\`（脱敏日志）。
- **API Key 永不出本机**：DPAPI 加密存储，请求只发往对应平台官方端点；「重置监控」另会匿名请求 aihot.news（不带任何凭证）；**Codex 令牌只读** `~/.codex/auth.json`，QuotaBar 不落盘、不复制；**Antigravity 不接触任何 Google 令牌**——只读本机 Antigravity 服务的连接描述文件（`~/.gemini/` 下的端口与本机访问令牌），额度查询发往 `127.0.0.1`，由 Antigravity 自己完成对 Google 的认证。
- 无遥测，无 QuotaBar 账号体系。开启手机推送或消费日报后，提醒或日报内容会经 Hermes 发往所选会话。清除数据可在显示设置中选择「清除数据」。

## 📋 已知限制

- Kimi 会员月度总池无 API Key 可达来源（仅网页 Cookie 可见），卡片固定显示「未获取」，不做估算。
- Antigravity 需在本机**安装、登录并保持运行**（额度经它的本机服务查询，关闭后卡片在下次刷新时转为「未运行」）；该通道是 Antigravity 的内部接口，随其版本升级可能变化（结构不兼容时卡片会提示「接口不支持或已变化」）。Claude / GPT 模型池的额度在卡片 ⓘ 注解里以文字给出，常驻条与圆环只显示 Gemini 池。
- 8 小时长稳压测尚未进行（短时采样数据见 [RELEASE-NOTES](RELEASE-NOTES.md)）。

## 📄 许可证

[MIT](LICENSE) · `assets/provider/` 内各厂商图标版权归原作者所有，仅用于标识对应服务。

面向维护者的工程笔记（架构约定、踩坑记录）见 [CLAUDE.md](CLAUDE.md)，版本历史见 [RELEASE-NOTES.md](RELEASE-NOTES.md)。
