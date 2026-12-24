// scheduler.hpp — 统一调度器：所有网络请求的唯一入口（§5/§9）。
// 单个可合并定时器；退避 5/10/20/30 分钟后封顶 30 分钟 + 0–10% 抖动；
// 429 遵守 Retry-After；401/403 停止自动重试；锁屏/休眠暂停；并发上限 2（每账户 1 个在途）。
// 2026-09-14 起按账户（config.accounts）调度，不再按固定 4 平台槽位。
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "aihot.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace qb {

struct AppConfig;
struct AccountConfig;
struct ProviderSnapshot;
struct HttpResponse;
class HttpClient;
class Log;

// 宿主接口（App 实现）
struct ISchedulerHost {
    virtual AppConfig& Cfg() = 0;
    virtual size_t AccountCount() = 0;
    virtual const AccountConfig& AccountAt(size_t i) = 0;
    // 账户不存在（刚被删除等）返回 nullptr；调度器跳过
    virtual ProviderSnapshot* FindSnap(const std::string& account_id) = 0;
    // API Key：API Key 型账户取存储密钥；codex 返回 auth.json 令牌；antigravity 返回本机 hub
    // 的 CSRF 令牌（hub 未运行 → 空）
    virtual std::string GetKey(const AccountConfig& acc) = 0;
    // 附加认证标识：Codex 的 ChatGPT-Account-Id（其余返回空）
    virtual std::string GetAccountId(const AccountConfig& acc) = 0;
    // 本机 hub 类（antigravity）的现场基址 "http://127.0.0.1:<httpPort>"（随 hub 重启变化）；
    // 其余类型返回空 = 使用 ProviderRequestSpec.url 的固定地址
    virtual std::string GetEndpointBase(const AccountConfig& acc) = 0;
    virtual void OnSnapshotsChanged(bool cache_dirty) = 0; // UI 刷新 + 缓存合并
    virtual void OnAihotMonitorChanged(const AihotResetSource&, const AihotResetFeed&) {}
    virtual void OnNotifyThreshold(const AccountConfig& acc) = 0;
    virtual bool IsShuttingDown() const = 0;
    virtual ~ISchedulerHost() = default;
};

// 纯函数（selftest 复用）：连续失败次数 → 退避秒数（不含抖动）
int64_t BackoffSeconds(int consecutive_failures);

// 信封业务失败（HTTP 200 + success=false）的服务端明细："code=1000 身份验证失败。"。
// secret 非空时把其在文案中的出现抹成 ***（该文本会进日志与快照）。纯函数,selftest 覆盖。
struct ParseResult;
std::string EnvelopeFailureDetail(const ParseResult& pr, const std::string& secret);

// 重置边界补查状态（逐账户）：当已消耗窗口即将重置（reset_at_utc 在下一轮普通周期之前）
// 时提前在重置后数秒补查；若已过重置时刻但仍耗尽(0%)，允许有限次短重查兜底服务端时钟漂移。
struct ResetPollState {
    int64_t watched_reset_utc = 0; // 当前跟踪的重置时间戳（UTC 秒）
    int recheck_count = 0;         // 该时间戳过期后已执行的短重查次数
};
// 纯函数（selftest 复用）：计算成功快照后的下次自动轮询延迟（秒）
int64_t ComputeNextPollDelaySec(const ProviderSnapshot& snap, int64_t now_utc,
                                int64_t normal_interval_sec, ResetPollState& state);

// 手动刷新单次触发结果（2026-09-19 第十一轮：刷新被拒不再静默，UI 汇总后回显）。
// RequestManual 旧版所有拒绝路径 early-return void，点击「立即刷新」无反应时用户
// 无从得知原因（节流/限频/未配 Key）。
enum class ManualKick {
    Started,       // 已发起查询
    InFlight,      // 已有在途请求（合并触发；卡片 chip 已显示「查询中」）
    Throttled,     // 距上次手动刷新不足 60s
    RateLimited,   // 429 退避中（不绕过 Retry-After）
    NotConfigured, // 快照未就绪（未配置 Key / codex 未登录）
    Disabled,      // 账户已停用
    NoAccount,     // 账户不存在或调度表缺失
    SourceOffline, // 本机数据源未运行（antigravity hub 未启动；启动后自动连接）
};
// 汇总（纯函数，selftest 复用）：CmdRefreshAll 把各账户结果归并后取回显文案
struct ManualKickSummary {
    int started = 0, in_flight = 0, throttled = 0, rate_limited = 0;
    int not_configured = 0, inactive = 0, no_account = 0, source_offline = 0;
    int total = 0;
    int retry_after_sec = 0; // 限频剩余秒数（调用方取各账户最大值填充；0=未知）
};
ManualKickSummary SummarizeManualKicks(const std::vector<ManualKick>& kicks);
// 汇总 → 回显文案（纯函数，selftest 复用）：kind 1=成功(绿) 0=提示(蓝)；text 恒非空
void ManualKickEchoText(const ManualKickSummary& s, int* kind, std::wstring* text);

class Scheduler {
public:
    void Init(ISchedulerHost* host, HttpClient* http, HWND wnd);
    void Start();                 // 窗口创建后调用：安排首批查询（带随机小延迟合并）
    void OnTimer();               // WM_TIMER(id=1)：执行到期工作并重排
    void OnSettingsChanged();     // 间隔/暂停/账户启用变化后重算
    // 手动刷新：返回触发结果供 UI 回显；RateLimited 时经 out 参给出剩余秒数
    ManualKick RequestManual(const std::string& account_id,
                             int* retry_after_sec = nullptr);
    void OnResponse(HttpResponse&& r);
    // 账户凭证/结构变化（新增/删除/换 Key）：重置该账户调度态；已由 App 递增 cred_rev
    void OnAccountChanged(const std::string& account_id);
    void OnSessionLock();
    void OnSessionUnlock();
    void OnSuspend();
    void OnResume();
    void OnNetworkChange();       // 系统网络变化：允许提前重试一次
    void SetNetworkOnline(bool online); // 简化：与 OnNetworkChange 二选一使用
    void StartAihotMonitor(); // 标记已打开重置监控，提醒关闭时也为页面刷新
    const AihotResetFeeds& AihotFeeds() const { return aihot_feeds_; }
    int64_t NextDeadlineMs() const;      // 诊断用
    bool UsingFallbackEndpoint(const std::string& account_id) const; // 诊断/自测用

private:
    struct ProviderSched {
        std::string account_id;
        int consecutive_failures = 0;
        int64_t next_fetch_mono = 0;   // 0=未安排
        bool in_flight = false;
        int64_t last_manual_mono = 0;
        bool stopped = false;          // auth/protocol 错误停机（需用户干预）
        int64_t rate_limited_until_mono = 0;
        ResetPollState reset_poll{};   // 重置边界及时补查状态
        bool use_fallback_endpoint = false; // 403 回退备用端点（OpenRouter /credits → /key）
        int64_t fallback_cred_rev = 0;      // 绑定凭证版本，换 Key 后自动重试主端点
    };
    std::vector<ProviderSched> sched_; // 与 cfg.accounts 惰性同步（SyncAccounts）
    ISchedulerHost* host_ = nullptr;
    HttpClient* http_ = nullptr;
    HWND wnd_ = nullptr;
    bool locked_or_suspended_ = false;
    bool started_ = false;
    int64_t last_net_event_mono_ = 0;
    AihotResetFeeds aihot_feeds_{};
    bool aihot_view_opened_ = false;
    size_t aihot_active_feed_ = 0;
    int64_t aihot_request_id_ = 0;
    int64_t aihot_earliest_fetch_mono_ = 0;

    ProviderSched* FindSched(const std::string& account_id);
    void SyncAccounts();           // 账户增删后对齐 sched_（新增继承干净状态；删除丢弃）
    bool CanAutoFetch(ProviderSched& s, int64_t now_mono) const;
    void ScheduleProvider(ProviderSched& s, int64_t at_mono);
    void RunDue(int64_t now_mono);
    void StartFetch(ProviderSched& s, const AccountConfig& acc, int64_t now_mono, bool manual);
    void RunAihotDue(int64_t now_mono);
    void FinishAihot(const HttpResponse& response, int64_t now_mono);
    int64_t AihotDeadline() const;
    int64_t NextDeadlineMono() const;
    void AfterResume();           // 解锁/恢复：到期补查（5–15s 随机延迟，合并事件）
    void RescheduleTimer();
    int64_t EffectiveIntervalSec() const;
};

} // namespace qb
