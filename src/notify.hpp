// notify.hpp — 提醒通道：Win11 原生 Toast 通知 + QuotaBar 独立置顶轻弹窗 + 逐窗口重置/耗尽恢复判定。
// Toast 走 C++/WinRT（Windows.UI.Notifications），免打包应用需一个带 AUMID 属性的
// 开始菜单捷径做应用标识——首用时自动创建并在 exe 路径变化时自动更新。
// 任何 Toast 失败（系统关闭通知/COM 错误）静默返回 false，由调用方回落托盘气球。
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "config.hpp"
#include "state.hpp"
#include <cstdint>
#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace qb {
namespace notify {

// 应用的 AUMID（与开始菜单捷径的 System.AppUserModel.ID 一致）
inline constexpr const wchar_t* kAumid = L"QuotaBar.QuotaBar";

// Toast 提醒样式档位
enum class ToastStyle {
    Silent,    // 静音（低额预警）
    Standard,  // 系统默认提示音 + 较长停留（普通额度重置）
    Reminder,  // Win11 常驻提醒（scenario="reminder" + 提醒音 + 「继续工作」按钮；耗尽恢复）
};

// 纯函数（selftest 覆盖）：组装 Toast XML（含 XML 转义与样式属性）
std::wstring BuildToastXml(const std::wstring& title, const std::wstring& body,
                           ToastStyle style);

// 确保带 AUMID 且指向当前 exe 的开始菜单捷径存在（幂等；路径漂移时自动修复）。
// 需在已初始化 COM 的线程调用。
bool EnsureToastShortcut();

// 发送一条 Win11 Toast。成功返回 true；通知关闭或任何 COM 失败 → false（由调用方回落气球）。
bool ShowToast(const wchar_t* aumid, const std::wstring& title, const std::wstring& body,
               ToastStyle style = ToastStyle::Silent);

// ---------- 逐窗口重置 / 耗尽恢复 & 低额预警检测（纯逻辑，selftest 覆盖） ----------
// 判定是否为长周期窗口（周/月）：用于「周重置+耗尽」过滤掉 5h 高频常规重置，及手机高优推送分级。
bool IsLongCycleWindow(const QuotaWindow& w);

struct WindowResetTrack {
    std::string stable_key;
    int32_t last_pct = -1;           // 上次已知剩余%（-1=未知）
    bool last_tiny_positive = false; // 0 < 剩余 < 1%（非真耗尽）
    bool last_has_reset = false;
    int64_t last_reset_utc = 0;      // 上次观测到的 reset_at_utc（UTC 秒）
    bool below_fired = false;        // 逐窗口低额滞回：已提醒、未回升到阈值+5% 以上
};

struct AccountNotifyTrack {
    std::string id;
    bool below_fired = false;               // 金额账户低余额滞回：已提醒、未回升
    bool observed = false;                  // 启动后已处理过一次成功快照。手机推送跳过首轮：below_fired 只在
                                            // 内存里，每次启动都会把「本来就低于阈值」重新判成刚跌破——
                                            // 本机弹窗照旧，手机不重复打扰（QuotaBar 常随开机启动）
    std::vector<WindowResetTrack> windows;  // 逐窗口跟踪（解决多窗口只盯 7d 忽略 5h 的问题）
};

struct ResetNotifyEvent {
    bool triggered = false;          // 是否命中当前触发范围并应提醒
    bool from_exhausted = false;     // 至少一个恢复窗口此前已耗尽（0%）
    bool still_blocked = false;      // 同池仍有另一窗口处于 0% 耗尽态（不误报「可继续工作」）
    bool has_long_cycle = false;     // 至少一个恢复窗口属于周/月长周期
    ToastStyle style = ToastStyle::Standard;
    std::wstring title;
    std::wstring body;
};

struct LowQuotaAlertEvent {
    bool triggered = false;
    bool is_money = false;
    std::wstring title;
    std::wstring body;
};

// 按逐窗口状态评估本次成功快照是否发生额度重置/耗尽恢复，并原地更新跟踪状态。
// 跟踪恒续（即使 reset_reminder=false 或未命中触发范围），保证开关切换后不误报陈旧状态。
ResetNotifyEvent EvaluateQuotaReset(AccountNotifyTrack& tr, const AccountConfig& acc,
                                    const ProviderSnapshot& snap, const NotifyConfig& ncfg);

// 评估本次成功快照是否触发低额/低余额预警（逐窗口滞回 + 窗口名与重置倒计时），原地更新滞回态。
// 仅在 ncfg.enabled=true 时调用。
LowQuotaAlertEvent EvaluateLowQuotaAlert(AccountNotifyTrack& tr, const AccountConfig& acc,
                                         const ProviderSnapshot& snap, const NotifyConfig& ncfg,
                                         int64_t now_utc);

// 手机推送（Hermes）是否放行当前提醒：priority_only=true 时仅放行高优事件
// （耗尽恢复 / 周·月长周期重置 / AIHOT 重置预告）。
inline bool ShouldForwardAgentAlert(const NotifyConfig& ncfg, bool high_priority) {
    if (!ncfg.agent_enabled) return false;
    return !ncfg.agent_priority_only || high_priority;
}

// 重置事件是否属于高优（耗尽且未阻塞恢复，或周/月长周期重置）
inline bool IsHighPriorityResetEvent(const ResetNotifyEvent& ev) {
    return (ev.from_exhausted && !ev.still_blocked) || ev.has_long_cycle;
}

// 判定本次重置事件是否应走 QuotaBar 独立置顶轻弹窗（按 NotifyConfig::reset_popup_mode）：
//   0=系统通知  1=全部独立弹窗  2=仅耗尽恢复(未阻塞)走独立弹窗
inline bool ShouldUseFloatingPopup(int reset_popup_mode, const ResetNotifyEvent& ev) {
    if (reset_popup_mode == 1) return true;
    if (reset_popup_mode == 2) return ev.from_exhausted && !ev.still_blocked;
    return false;
}

struct AihotPopupText {
    std::wstring heading;
    std::wstring time_label;
    std::wstring time;
    std::wstring scope;
    std::wstring quota_hint; // 可选第 4 行：本机已启用账户当前余量上下文
};

// 待确认记录沿用缓存中的标题和三行正文，显示时提取为各自的字段。
AihotPopupText BuildAihotPopupText(std::wstring_view title, std::wstring_view body);

// ---------- Agent 推送：经外部命令把提醒发到手机 IM（默认 Hermes 的 `hermes send`） ----------
// `hermes send` 是一次性命令：每条消息起一个新进程（启动约 8 秒），发完即退，不排队、不补发；
// 退出码 0=成功 1=投递/后端失败 2=用法错误，`--json` 把结果 JSON 写到 stdout。
// AgentPusher 不开线程：子进程由 UI 线程的定时器轮询（Tick）驱动，与调度器/嵌入槽的轮询同构。

// 推送目标候选（显示页步进器循环用）。id 即 `hermes send --to` 的平台名：不带会话 id 时发往
// 该平台在 Hermes 里配置的默认会话（home channel）。精确到会话的目标（platform:chat_id）
// 不进 UI，可手改 config.json 的 notify.agent_target。
struct AgentTargetDef {
    const char* id;
    const wchar_t* label;
};
extern const AgentTargetDef kAgentTargets[12];
// 目标串在候选表中的下标；不在表内（手改的自定义值）→ -1
int AgentTargetIndex(std::string_view target);
// 目标校验（读入配置与下发命令行前）：1..120 个 [A-Za-z0-9_.:@#+-]，不含空白与引号。
// 它最终是命令行参数，白名单字符集杜绝转义/注入类问题。
bool AgentTargetValid(std::string_view target);
// 步进器循环：delta=±1，到头回绕；自定义值（不在表内）+1 回到首项、-1 到末项
std::string AgentTargetStep(std::string_view target, int delta);
// 目标显示名：候选表项 → label；自定义值 → 原样
std::wstring AgentTargetLabel(std::string_view target);

// 提醒文本合成：标题 + 空行 + 正文（正文为空只留标题）。UTF-8，经 --file 以 UTF-8 落盘
std::string BuildAgentMessage(const std::wstring& title, const std::wstring& body);
// 同批次多条提醒合并（串行发送时把积压的消息并成一条，省掉每条约 8 秒的进程启动）
std::string JoinAgentMessages(const std::vector<std::string>& messages);
// Windows 命令行参数转义（CommandLineToArgvW 规则：成对引号包裹，内部 " 前加反斜杠、
// 结尾反斜杠加倍）
std::wstring QuoteArg(const std::wstring& arg);
// 组装完整命令行：`"<exe>" send --to <target> --json --file "<file>"`；目标非法 → 空串
std::wstring BuildHermesCommandLine(const std::wstring& exe, std::string_view target,
                                    const std::wstring& file);

struct AgentSendOutcome {
    bool ok = false;         // 退出码 0 且结果 JSON 未报错
    bool timed_out = false;  // 超过总期限被终止
    int64_t elapsed_ms = 0;  // 本批从起子进程到结束的耗时
    std::wstring detail;     // 原始结果（成功=「已发送」；失败=Hermes 的报错原文，可能很长）
    std::wstring hint;       // 已知故障的中文处置办法（界面优先显示它；没有则为空）
};
// 解析一次发送：退出码 + stdout（--json 的结果 JSON）+ stderr（纯文本），均为 UTF-8
AgentSendOutcome ParseAgentResult(DWORD exit_code, const std::string& stdout_text,
                                  const std::string& stderr_text, bool timed_out);
// 已知故障的中文处置提示（匹配不上 → 空串）：会话未就绪 / 限频 / 未登录该平台 / 缺依赖
std::wstring AgentErrorHint(const std::string& text);
// 日志用单行摘要（不含消息正文；失败原因折成单行并限长）
std::string AgentOutcomeLogLine(const AgentSendOutcome& r);
// 探测 hermes.exe：配置路径（可含 %环境变量%，必须是已存在的文件；配了却不存在 → 空串，
// 不悄悄回退到别处）→ %LOCALAPPDATA%\hermes\bin\hermes.exe → PATH。找不到 → 空串
std::wstring FindHermesExe(const std::wstring& configured);

// ---------- 余额类账户每日消费日报（经 Hermes 推送昨日消耗；纯函数，selftest 覆盖） ----------
// 本地时区日期串 "YYYY-MM-DD" 与小时（0..23）；异常时间戳返回空串 / -1
std::string LocalDateString(int64_t unix_sec);
std::string YesterdayLocalDateString(int64_t unix_sec);
int LocalHour(int64_t unix_sec);
// 判定当前时刻是否应触发今日的自动余额日报：
// 本地小时 >= report_hour（钳制 0..23）且 last_sent_date != 今日日期
bool ShouldSendDailyReport(int64_t now_utc, int report_hour, std::string_view last_sent_date);

struct DailyBalanceReport {
    bool has_accounts = false;  // 是否存在可汇报的已启用余额类账户
    std::string report_date;    // 昨日本地日期 "YYYY-MM-DD"
    std::wstring title;         // 如 L"QuotaBar · 余额消耗日报（2026-12-12）"
    std::wstring body;          // 各余额账户昨日消耗 + 当前余额
};
// 汇总所有已启用且已配置的余额类账户（DeepSeek / OpenRouter 等）昨日消耗与当前余额
DailyBalanceReport BuildDailyBalanceReport(const std::vector<AccountView>& accounts,
                                           const UsageHistory& hist, int64_t now_utc);

// 串行推送器：同一时刻最多一个在途子进程，期间入队的消息合并成下一条。
// 全部成员只在调用方线程（UI）访问；回调也在该线程同步执行。
class AgentPusher {
public:
    using DoneFn = std::function<void(const AgentSendOutcome&)>;

    AgentPusher() = default;
    ~AgentPusher();
    AgentPusher(const AgentPusher&) = delete;
    AgentPusher& operator=(const AgentPusher&) = delete;

    // 绑定消息窗口与轮询定时器 id（在途期间本类自管 SetTimer/KillTimer）
    void Init(HWND hwnd, UINT timer_id);
    // 入队一条；空闲则立即起子进程。目标非法或找不到 hermes.exe 时不入队，on_done 立即以
    // 失败回调，返回 false。on_done 可空（普通提醒只更新状态行）。
    bool Enqueue(const std::string& message, const std::wstring& hermes_exe,
                 const std::string& target, DoneFn on_done = nullptr);
    // 定时器驱动：排水/查退出/超时；仅 Busy() 时有意义
    void Tick();
    // 退出：终止在途子进程、丢弃排队消息并清理（不回调）
    void Shutdown();

    bool Busy() const { return proc_ != nullptr; }
    size_t Pending() const { return queue_.size(); }

    static constexpr UINT kPollMs = 250;          // 轮询周期
    static constexpr int64_t kTimeoutMs = 150000; // 单次发送总期限：hermes 启动约 8 秒；
                                                  // 网络异常时其在进程内最多重试 4 次（每次
                                                  // 请求 15 秒超时），最坏约 90 秒

private:
    struct Job {
        std::string message;
        DoneFn on_done;
    };
    bool Spawn(const std::string& text, AgentSendOutcome& fail);
    void StartNext();
    void Drain(HANDLE pipe, std::string& into);
    void Finish(const AgentSendOutcome& outcome);
    void Cleanup();

    HWND hwnd_ = nullptr;
    UINT timer_id_ = 0;
    HANDLE proc_ = nullptr;     // 在途子进程
    HANDLE job_ = nullptr;      // 子进程作业：关闭句柄即连带结束其子进程（hermes 启动器会再拉起 Python）
    HANDLE out_pipe_ = nullptr; // 子进程 stdout 读端（结果 JSON）
    HANDLE err_pipe_ = nullptr; // 子进程 stderr 读端（报错/ traceback）
    int64_t start_mono_ = 0;
    int64_t deadline_mono_ = 0;
    unsigned seq_ = 0;          // 临时文件序号
    size_t batch_count_ = 0;    // 本批合并的消息条数
    std::string out_text_;      // 本批累计的 stdout（保末 32 KiB）
    std::string err_text_;      // 本批累计的 stderr（保末 8 KiB）
    std::wstring temp_file_;    // 本批的消息文件（--file），结束后删除
    std::wstring exe_;          // 本批路由：配置的 hermes 路径（空=自动探测）
    std::string target_;        // 本批路由：推送目标
    std::vector<DoneFn> batch_; // 本批完成后的回调
    std::deque<Job> queue_;     // 待发
};

// ---------- QuotaBar 原生置顶轻弹窗（右下角浮现、不抢焦点、不受 Windows 勿扰拦截） ----------
class ResetPopupWnd {
public:
    ResetPopupWnd() = default;
    ~ResetPopupWnd();

    bool Init(HINSTANCE hinst, std::function<void()> on_open_detail,
              std::function<void()> on_confirm = {});
    void Shutdown();
    // 展示提醒弹窗：persistent=true（耗尽恢复）常驻直到手动关闭；false=12 秒后自动收起（悬停暂停）
    void Show(const std::wstring& title, const std::wstring& body, bool urgent, bool persistent);
    void Hide();
    void ApplyTheme();
    bool IsVisible() const;
    int HeightDip() const;
    void SetBottomInsetDip(int inset);
    void SetPendingCount(size_t count);

private:
    enum { kHitNone = 0, kHitClose, kHitPrimary, kHitDetail };
    static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l);
    LRESULT HandleMsg(HWND h, UINT m, WPARAM w, LPARAM l);
    void EnsureWindow();
    void PositionBottomRight();
    void ComputeButtons(RECT& rc_close, RECT& rc_detail, RECT& rc_primary) const;
    int HitTest(POINT pt) const;
    void Paint(HDC hdc);
    void PaintQuotaReminder(HDC dc, const RECT& client);
    void PaintAihotReminder(HDC dc, const RECT& client);
    int WidthDip() const;
    int LS(int dip) const { return dip * dpi_ / 96; }

    HINSTANCE inst_ = nullptr;
    HWND hwnd_ = nullptr;
    std::function<void()> on_open_detail_;
    std::function<void()> on_confirm_;
    int dpi_ = 96;
    int bottom_inset_dip_ = 0;
    size_t pending_count_ = 0;
    std::wstring title_;
    std::wstring body_;
    AihotPopupText aihot_text_;
    bool urgent_ = false;
    bool persistent_ = false;
    int hover_ = kHitNone;
    int pressed_ = kHitNone;
    bool tracked_ = false;
    bool hovering_wnd_ = false;
};

} // namespace notify
} // namespace qb
