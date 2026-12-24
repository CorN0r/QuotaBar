#include "scheduler.hpp"
#include "config.hpp"
#include "http.hpp"
#include "log.hpp"
#include "providers.hpp"
#include "state.hpp"
#include "util.hpp"
#include <algorithm>
#include <cstdlib>

namespace qb {

// 5, 10, 20, 30 分钟；之后封顶 30 分钟
int64_t BackoffSeconds(int consecutive_failures) {
    if (consecutive_failures <= 0) return 0;
    static const int64_t kTable[] = {300, 600, 1200, 1800};
    int idx = consecutive_failures - 1;
    if (idx >= 4) return 1800;
    return kTable[idx];
}

// 信封业务失败的服务端明细："code=1000 身份验证失败。"（无 code 只留文案,无文案只留 code）。
// 解析器已去控制字符并限长;密钥非空时再抹一遍——网关理论上可能把收到的凭证回显进 msg,
// 而这段文字会进日志和快照（error_text 随 cache.json 落盘）。
std::string EnvelopeFailureDetail(const ParseResult& pr, const std::string& secret) {
    std::string msg = pr.server_msg;
    if (secret.size() >= 8) {
        for (size_t pos = 0; (pos = msg.find(secret, pos)) != std::string::npos; pos += 3) {
            msg.replace(pos, secret.size(), "***");
        }
    }
    std::string out = pr.server_code.empty() ? std::string() : "code=" + pr.server_code;
    if (!msg.empty()) {
        if (!out.empty()) out.push_back(' ');
        out += msg;
    }
    return out;
}

int64_t ComputeNextPollDelaySec(const ProviderSnapshot& snap, int64_t now_utc,
                                int64_t normal_interval_sec, ResetPollState& state) {
    if (normal_interval_sec < 15) normal_interval_sec = 15;
    int64_t earliest_future = 0;
    int64_t exhausted_overdue = 0;

    for (const auto& w : snap.windows) {
        if (w.availability != Availability::Known) continue;
        if (!w.has_reset || w.reset_at_utc <= 0) continue;
        if (w.remaining_percent < 0 || w.remaining_percent >= 100) continue;

        if (w.reset_at_utc > now_utc) {
            if (!earliest_future || w.reset_at_utc < earliest_future) {
                earliest_future = w.reset_at_utc;
            }
        } else if (w.remaining_percent == 0 && !w.tiny_positive &&
                   (now_utc - w.reset_at_utc) <= 300) {
            // 重置时刻刚过去 ≤5 分钟但窗口仍报 0%（服务端时钟/缓存延迟）：有限次短重查
            if (!exhausted_overdue || w.reset_at_utc < exhausted_overdue) {
                exhausted_overdue = w.reset_at_utc;
            }
        }
    }

    if (exhausted_overdue > 0) {
        if (state.watched_reset_utc != exhausted_overdue) {
            state.watched_reset_utc = exhausted_overdue;
            state.recheck_count = 0;
        }
        if (state.recheck_count < 3) {
            static constexpr int64_t kOverdueRetrySec[3] = {30, 60, 120};
            const int64_t d = kOverdueRetrySec[state.recheck_count++];
            return std::min(d, normal_interval_sec);
        }
    }

    if (earliest_future > 0) {
        constexpr int64_t kResetGraceSec = 10;      // 重置时刻后留 10s 缓冲，防服务端尚未翻转
        constexpr int64_t kMinResetPollGapSec = 15; // 最小轮询间隔护栏
        const int64_t delta = earliest_future - now_utc;
        const int64_t target = std::max(delta + kResetGraceSec, kMinResetPollGapSec);
        if (earliest_future != state.watched_reset_utc) {
            state.watched_reset_utc = earliest_future;
            state.recheck_count = 0;
        }
        if (target < normal_interval_sec) {
            return target;
        }
    } else if (exhausted_overdue == 0) {
        state = ResetPollState{};
    }

    return normal_interval_sec;
}

namespace {
constexpr int64_t kMs = 1000;
// 本机 hub 类（antigravity）缺源/瞬态失败的重探周期：hub 随 Antigravity 启停,若走通用退避
// （5→30 分钟封顶）,刚启动 Antigravity 的用户最长要等半小时才见数;一次重探只是读本地
// 描述文件 + 一次回环 RPC,代价可忽略
constexpr int64_t kHubReprobeSec = 60;
} // namespace

void Scheduler::Init(ISchedulerHost* host, HttpClient* http, HWND wnd) {
    host_ = host;
    http_ = http;
    wnd_ = wnd;
}

int64_t Scheduler::EffectiveIntervalSec() const {
    return host_->Cfg().EffectiveIntervalSec();
}

// 账户列表变化（新增/删除）后对齐调度表：新增账户拿干净调度态，删除账户直接丢弃。
// 各入口（Start/OnTimer/OnSettingsChanged/...）先进此处，保证与 cfg.accounts 一致。
void Scheduler::SyncAccounts() {
    for (size_t i = 0; i < host_->AccountCount(); ++i) {
        const AccountConfig& a = host_->AccountAt(i);
        bool found = false;
        for (const auto& s : sched_) found = found || s.account_id == a.id;
        if (!found) {
            ProviderSched ns;
            ns.account_id = a.id;
            sched_.push_back(std::move(ns));
        }
    }
    sched_.erase(std::remove_if(sched_.begin(), sched_.end(),
                                [&](const ProviderSched& s) {
                                    return host_->Cfg().FindAccount(s.account_id) == nullptr;
                                }),
                 sched_.end());
}

Scheduler::ProviderSched* Scheduler::FindSched(const std::string& account_id) {
    for (auto& s : sched_)
        if (s.account_id == account_id) return &s;
    return nullptr;
}

void Scheduler::ScheduleProvider(ProviderSched& s, int64_t at_mono) {
    s.next_fetch_mono = at_mono;
}

bool Scheduler::CanAutoFetch(ProviderSched& s, int64_t now_mono) const {
    (void)this;
    if (!s.next_fetch_mono) return false;
    if (s.in_flight) return false;
    if (s.stopped) return false;
    if (now_mono < s.rate_limited_until_mono) return false;
    return true;
}

void Scheduler::Start() {
    started_ = true;
    SyncAccounts();
    int64_t now = NowMono();
    for (auto& feed : aihot_feeds_) feed.next_fetch_mono = now;
    for (size_t i = 0; i < host_->AccountCount(); ++i) {
        const AccountConfig& a = host_->AccountAt(i);
        if (!a.enabled) continue;
        ProviderSnapshot* snap = host_->FindSnap(a.id);
        if (!snap || !snap->IsConfigured()) continue;
        ProviderSched* s = FindSched(a.id);
        if (!s) continue;
        // 启动：缓存可能已显示；首批查询合并安排（同批次，小随机延迟）
        ScheduleProvider(*s, now + RandRange(1, 4) * kMs);
    }
    RescheduleTimer();
}

void Scheduler::OnTimer() {
    int64_t now = NowMono();
    RunDue(now);
    RescheduleTimer();
}

void Scheduler::RunDue(int64_t now_mono) {
    if (!started_) return;
    SyncAccounts();
    const AppConfig& cfg = host_->Cfg();
    for (size_t i = 0; i < host_->AccountCount(); ++i) {
        const AccountConfig& a = host_->AccountAt(i);
        if (!a.enabled) continue;                      // 账户停用：不调度
        ProviderSnapshot* snap = host_->FindSnap(a.id);
        if (!snap || !snap->IsConfigured()) continue;
        if (cfg.query.pause) continue;                 // 用户暂停：取消自动调度
        if (locked_or_suspended_) continue;            // 锁屏/休眠
        ProviderSched* s = FindSched(a.id);
        if (!s || !CanAutoFetch(*s, now_mono)) continue;
        if (now_mono >= s->next_fetch_mono) StartFetch(*s, a, now_mono, false);
    }
    RunAihotDue(now_mono);
}

void Scheduler::StartAihotMonitor() {
    if (aihot_view_opened_) return;
    aihot_view_opened_ = true;
    RescheduleTimer();
}

int64_t Scheduler::AihotDeadline() const {
    if (!started_ || aihot_request_id_ || locked_or_suspended_ || host_->IsShuttingDown()) return 0;
    const auto& cfg = host_->Cfg();
    if (cfg.query.pause || (!aihot_view_opened_ && !cfg.notify.aihot_reset_reminder)) return 0;
    int64_t due = aihot_feeds_.front().next_fetch_mono;
    for (const auto& feed : aihot_feeds_) due = std::min(due, feed.next_fetch_mono);
    return std::max(due, aihot_earliest_fetch_mono_);
}

void Scheduler::RunAihotDue(int64_t now_mono) {
    const int64_t due = AihotDeadline();
    if (!due || now_mono < due) return;
    if (http_->InFlightCount() >= 2) {
        aihot_earliest_fetch_mono_ = now_mono + kMs;
        return;
    }
    for (size_t i = 0; i < aihot_feeds_.size(); ++i) {
        auto& feed = aihot_feeds_[i];
        if (now_mono < feed.next_fetch_mono) continue;
        aihot_active_feed_ = i;
        aihot_request_id_ = http_->Start(BuildAihotResetRequest(kAihotResetSources[i], feed.etag));
        if (aihot_request_id_) {
            feed.status = AihotFetchStatus::Fetching;
            host_->OnAihotMonitorChanged(kAihotResetSources[i], feed);
        } else {
            FinishAihot(HttpResponse{}, now_mono);
        }
        return; // 公开源按顺序取数，最多一个 AIHOT 请求在途
    }
}

void Scheduler::FinishAihot(const HttpResponse& response, int64_t now_mono) {
    aihot_request_id_ = 0;
    if (host_->IsShuttingDown()) return;
    auto& feed = aihot_feeds_[aihot_active_feed_];
    const int64_t delay = UpdateAihotResetFeed(feed, response, NowUnix());
    feed.next_fetch_mono = now_mono + delay * kMs;
    if (response.http_status == 566 || response.http_status == 567) {
        aihot_earliest_fetch_mono_ = feed.next_fetch_mono; // 整个 AIHOT API 的小时限额
    }
    Log::WriteF(feed.status == AihotFetchStatus::Ready ? LogLevel::Info : LogLevel::Warn,
                "aihot", "%s HTTP %d, %zu bytes, next=%llds", kAihotResetSources[aihot_active_feed_].slug,
                response.http_status, response.body.size(), (long long)delay);
    host_->OnAihotMonitorChanged(kAihotResetSources[aihot_active_feed_], feed);
}

void Scheduler::StartFetch(ProviderSched& s, const AccountConfig& acc, int64_t now_mono,
                           bool manual) {
    const ProviderOps& ops = ProviderOpsOf(acc.type); // 组请求/平台 id/解析器全查分派表
    ProviderRequest req;
    // 本机 hub 类的基址随 hub 重启变化,由宿主现场解析（其余类型传空 = 固定地址）；
    // 若该凭证版本曾因 403 回退备用端点（OpenRouter 普通 Key → /api/v1/key），直接走备用端点
    const bool use_fb = ops.build_fallback_request && s.use_fallback_endpoint &&
                        s.fallback_cred_rev == acc.cred_rev;
    const std::string base_url = host_->GetEndpointBase(acc);
    req.spec = use_fb ? ops.build_fallback_request(base_url) : ops.build_request(base_url);
    std::string key = host_->GetKey(acc);
    if (key.empty()) {
        if (ops.local_hub) {
            // hub 未运行（无存活描述文件）：不是凭证问题——不计失败、不走长退避;快照转
            // 「未运行」并短周期重探（hub 随时可能被用户启动）。特意保留上次成功的
            // windows / last_success_at_utc，供 UI 离线常驻展示旧值并标 †。暂停态保留「已暂停」。
            s.consecutive_failures = 0;
            ScheduleProvider(s, now_mono + kHubReprobeSec * kMs);
            ProviderSnapshot* hs = host_->FindSnap(acc.id);
            if (hs && hs->status != FetchStatus::Unconfigured &&
                hs->status != FetchStatus::Paused) {
                hs->status = FetchStatus::Unconfigured;
                hs->http_status = 0;
                hs->error_text.clear();
                Log::Write(LogLevel::Info, "fetch", acc.id + " 本机 hub 未运行，转入重探");
                host_->OnSnapshotsChanged(false);
            }
            RescheduleTimer();
            return;
        }
        Log::Write(LogLevel::Info, "fetch", acc.id + " 无密钥，跳过");
        // 密钥消失（如 codex 登出后 auth.json 不在）也必须推进 next_fetch：
        // 直接 return 会让 deadline 停留在过去，RescheduleTimer 把定时器钉在
        // 100ms 下限，RunDue 每 tick 重进本分支——每秒 10 次文件读+日志，
        // 退避/停机语义全部被绕过（实测定时器风暴）。密钥恢复后
        // OnAccountChanged 会清零失败计数并立即重查，退避残留无影响。
        s.consecutive_failures++;
        int64_t delay = BackoffSeconds(s.consecutive_failures);
        ScheduleProvider(s, now_mono + (delay + JitterSeconds(delay, 10)) * kMs);
        return;
    }
    // 认证方案随 provider：GLM 监控端点要求裸 Key（无 Bearer 前缀），其余 "Bearer <key>"
    req.auth_header = req.spec.auth_bearer ? "Bearer " + key : key;
    req.provider_id = ops.id;
    req.account_id = acc.id;
    req.credential_revision = acc.cred_rev;
    Log::WriteF(LogLevel::Info, "fetch", "%s(%s) 请求开始 rev=%lld", acc.id.c_str(),
                req.provider_id.c_str(), (long long)req.credential_revision);
    std::string account = host_->GetAccountId(acc);
    if (!account.empty()) req.extra_headers.push_back({"ChatGPT-Account-Id", account});

    int64_t id = http_->Start(std::move(req));
    if (!id) {
        Log::Write(LogLevel::Warn, "fetch", acc.id + " HTTP 启动失败");
        // 启动失败按一次网络失败退避
        s.consecutive_failures++;
        int64_t delay = BackoffSeconds(s.consecutive_failures);
        ScheduleProvider(s, now_mono + (delay + JitterSeconds(delay, 10)) * kMs);
        RescheduleTimer();
        return;
    }
    s.in_flight = true;
    if (manual) s.last_manual_mono = now_mono;
    ProviderSnapshot* snap = host_->FindSnap(acc.id);
    if (snap) {
        snap->status = FetchStatus::Fetching;
        snap->last_attempt_at_utc = NowUnix();
        snap->last_attempt_mono = now_mono;
        if (snap->last_success_at_utc == 0) {
            snap->error_text.clear(); // 无旧值时显示"查询中"
        }
    }
    host_->OnSnapshotsChanged(false);
    RescheduleTimer();
}

ManualKick Scheduler::RequestManual(const std::string& account_id, int* retry_after_sec) {
    if (retry_after_sec) *retry_after_sec = 0;
    SyncAccounts();
    const AccountConfig* acc = host_->Cfg().FindAccount(account_id);
    if (!acc) return ManualKick::NoAccount;
    if (!acc->enabled) return ManualKick::Disabled;
    ProviderSched* s = FindSched(account_id);
    if (!s) return ManualKick::NoAccount;
    int64_t now = NowMono();
    ProviderSnapshot* snap = host_->FindSnap(account_id);
    if (!snap || !snap->IsConfigured()) return ManualKick::NotConfigured;
    if (s->in_flight) return ManualKick::InFlight; // 合并触发：保持单个在途
    if (now - s->last_manual_mono < 60 * kMs) return ManualKick::Throttled; // 每账户至少间隔 60s
    if (now < s->rate_limited_until_mono) {
        // 不绕过 Retry-After；剩余秒数向上取整交给 UI 提示
        if (retry_after_sec)
            *retry_after_sec = (int)((s->rate_limited_until_mono - now + kMs - 1) / kMs);
        return ManualKick::RateLimited;
    }
    // 暂停时手动刷新：允许一次，但保持暂停调度（不安排 next_fetch）
    // 本机 hub 未运行：如实回绝,不谎报「已开始刷新」；同时对齐为「未运行」（保留上次成功快照）
    // 并缩短至 60s 重探，避免用户关掉 Antigravity 后手动刷新仍滞留在「正常」长达一个轮询周期
    if (ProviderOpsOf(acc->type).local_hub && host_->GetKey(*acc).empty()) {
        s->consecutive_failures = 0;
        if (!host_->Cfg().query.pause &&
            (!s->next_fetch_mono || s->next_fetch_mono > now + kHubReprobeSec * kMs)) {
            ScheduleProvider(*s, now + kHubReprobeSec * kMs);
            RescheduleTimer();
        }
        if (snap->status != FetchStatus::Unconfigured && snap->status != FetchStatus::Paused) {
            snap->status = FetchStatus::Unconfigured;
            snap->http_status = 0;
            snap->error_text.clear();
            Log::Write(LogLevel::Info, "fetch", acc->id + " 本机 hub 未运行，转入重探");
            host_->OnSnapshotsChanged(false);
        }
        return ManualKick::SourceOffline;
    }
    StartFetch(*s, *acc, now, true);
    return ManualKick::Started;
}

// ---- 手动刷新汇总（纯函数，selftest 覆盖） ----
ManualKickSummary SummarizeManualKicks(const std::vector<ManualKick>& kicks) {
    ManualKickSummary s;
    s.total = (int)kicks.size();
    for (ManualKick k : kicks) {
        switch (k) {
            case ManualKick::Started: ++s.started; break;
            case ManualKick::InFlight: ++s.in_flight; break;
            case ManualKick::Throttled: ++s.throttled; break;
            case ManualKick::RateLimited: ++s.rate_limited; break;
            case ManualKick::NotConfigured: ++s.not_configured; break;
            case ManualKick::Disabled: ++s.inactive; break;
            case ManualKick::NoAccount: ++s.no_account; break;
            case ManualKick::SourceOffline: ++s.source_offline; break;
        }
    }
    return s;
}
// 文案优先级：有启动→成功口径（附拒绝尾注）；全被拒→按可解释性排序取首要原因
void ManualKickEchoText(const ManualKickSummary& s, int* kind, std::wstring* text) {
    *kind = 1;
    if (s.started > 0) {
        *text = s.started == 1 ? std::wstring(L"已开始刷新 1 张卡片")
                               : L"已开始刷新 " + std::to_wstring(s.started) + L" 张卡片";
        if (s.not_configured > 0)
            *text += L"，" + std::to_wstring(s.not_configured) + L" 张未配置 Key";
        else if (s.throttled > 0)
            *text += L"，" + std::to_wstring(s.throttled) + L" 张刚刷新过";
        else if (s.source_offline > 0)
            *text += L"，" + std::to_wstring(s.source_offline) + L" 张数据源未运行";
        else if (s.inactive + s.no_account > 0)
            *text += L"，" + std::to_wstring(s.inactive + s.no_account) + L" 张已停用";
        return;
    }
    *kind = 0;
    if (s.in_flight > 0) {
        *text = L"已在查询中，请稍候";
    } else if (s.rate_limited > 0) {
        if (s.retry_after_sec >= 60)
            *text = L"平台限频中，约 " + std::to_wstring((s.retry_after_sec + 59) / 60) +
                    L" 分钟后可再刷新";
        else
            *text = L"平台限频中，请稍后再试";
    } else if (s.throttled > 0) {
        *text = L"刚刚已刷新过，请 1 分钟后再试";
    } else if (s.not_configured > 0) {
        *text = L"请先在卡片设置中配置 API Key";
    } else if (s.source_offline > 0) {
        *text = L"Antigravity 未运行：启动并登录后自动连接";
    } else {
        *text = L"没有可刷新的卡片";
    }
}

void Scheduler::OnResponse(HttpResponse&& r) {
    if (aihot_request_id_ && r.request_id == aihot_request_id_) {
        FinishAihot(r, NowMono());
        RescheduleTimer();
        return;
    }
    ProviderSched* sp = FindSched(r.account_id);
    if (!sp) return; // 账户已被删除：丢弃
    sp->in_flight = false;
    if (host_->IsShuttingDown()) return;

    const AccountConfig* acc = host_->Cfg().FindAccount(r.account_id);
    ProviderSnapshot* snap = host_->FindSnap(r.account_id);
    if (!acc || !snap) return;
    AppConfig& cfg = host_->Cfg();
    (void)cfg;
    int64_t my_rev = acc->cred_rev;
    if (r.credential_revision != my_rev) {
        Log::Write(LogLevel::Info, "fetch", acc->id + " 丢弃旧凭证版本的响应");
        return; // 旧结果不覆盖新账户状态
    }

    int64_t now = NowMono();
    int64_t now_utc = NowUnix();
    ProviderSched& s = *sp;
    // 本机 hub 类（antigravity）永不停机：hub 随宿主应用启停/重启,401（重启后 CSRF 令牌
    // 换了）、连接被拒、空响应都是瞬态——状态靠短周期重探自愈（每次请求都现场重读描述
    // 文件,拿到的必是当前 hub 的端口与令牌）。停机语义只属于真正的凭证/接口问题。
    const ProviderOps* req_ops = ProviderOpsById(r.provider_id);
    const bool local_hub = req_ops && req_ops->local_hub;
    auto hub_delay = [&]() { return kHubReprobeSec + JitterSeconds(kHubReprobeSec, 10); };

    if (r.network_error) {
        if (r.cancelled && host_->IsShuttingDown()) return;
        s.consecutive_failures = local_hub ? 0 : s.consecutive_failures + 1;
        // 瞬态网络失败/超时后放开手动重试节流，不让用户被 60s 锁在旧数据上
        s.last_manual_mono = 0;
        snap->status = FetchStatus::Offline;
        snap->http_status = 0;
        if (r.cancelled) {
            char tbuf[48];
            sprintf_s(tbuf, "请求超时（%us 上限）", (unsigned)(kHttpTotalTimeoutMs / 1000));
            snap->error_text = tbuf;
        } else {
            snap->error_text = local_hub ? "本机 hub 无响应" : "网络异常";
        }
        snap->next_allowed_mono = 0;
        int64_t delay = BackoffSeconds(s.consecutive_failures);
        delay += JitterSeconds(delay, 10); // 0–10% 正向抖动
        if (local_hub) delay = hub_delay();
        if (!cfg.query.pause) ScheduleProvider(s, now + delay * kMs);
        host_->OnSnapshotsChanged(false);
        char tls[80];
        const char* tls_text = SecureFailureText(r.error_code, tls, sizeof(tls));
        if (tls_text) {
            Log::WriteF(LogLevel::Warn, "fetch", "%s %s code=%lx elapsed=%lldms 退避=%llds",
                        acc->id.c_str(), tls_text, (unsigned long)(r.error_code & 0x7FFFFFFFu),
                        (long long)r.elapsed_ms, (long long)delay);
        } else {
            Log::WriteF(LogLevel::Warn, "fetch", "%s 网络失败 code=%lu elapsed=%lldms 退避=%llds",
                        acc->id.c_str(), (unsigned long)r.error_code, (long long)r.elapsed_ms,
                        (long long)delay);
        }
        RescheduleTimer();
        return;
    }

    snap->http_status = r.http_status;
    // 解析器与契约版本查分派表（provider_id 路由）；未知 id → pr 保持默认
    // （ok=false、无失败性质）走下方 case 200 的 ProtocolError 停机，与旧 if-chain 未命中分支同语义
    const ProviderOps* ops = ProviderOpsById(r.provider_id);
    ParseResult pr;
    if (r.http_status == 200 && ops) pr = ops->parse(r.body, now_utc, now);
    // 信封业务失败（HTTP 200 + success=false：服务端把错误包在 200 里）按性质折算成等价的
    // HTTP 状态,复用下方既有的停机/退避分支——鉴权类 ≡ 401（停机,等用户改 Key）,其余
    // （限流/内部错误等）≡ 5xx（瞬态,退避重试）。2026-12-02 真机事故：GLM 一次 success=false
    // 落进「结构不兼容 → 停机」,同 Key 复现正常,卡片却停摆 23 小时直到人工刷新。
    bool envelope = false; // 失败来自 200 信封：文案与日志带服务端给的 code、msg
    int status = r.http_status;
    if (status == 200 && !pr.ok && pr.failure != ParseFailure::None) {
        envelope = true;
        status = pr.failure == ParseFailure::ServerAuth ? 401 : 503;
    }
    const std::string detail =
        envelope ? EnvelopeFailureDetail(pr, host_->GetKey(*acc)) : std::string();
    auto with_detail = [&](const char* base) {
        return detail.empty() ? std::string(base) : std::string(base) + "（" + detail + "）";
    };
    switch (status) {
        case 200: {
            if (!pr.ok) {
                s.consecutive_failures = 0;
                snap->status = FetchStatus::ProtocolError;
                snap->error_text = pr.error;
                s.stopped = !local_hub; // 结构不兼容：暂停自动查询，避免重复错误请求（hub 类除外）
                // 尾部附响应体头 8 字节 hex：区分 gzip(1f8b)/BOM(efbbbf)/错误页,不泄露内容
                char hex[17]{};
                if (!r.body.empty()) {
                    unsigned char* p = (unsigned char*)r.body.data();
                    int n = (int)std::min<size_t>(8, r.body.size());
                    for (int k = 0; k < n; ++k) sprintf_s(hex + k * 2, 3, "%02x", p[k]);
                }
                Log::WriteF(LogLevel::Warn, "fetch", "%s %s (http=%d %zuB hdr=%s)",
                            acc->id.c_str(), pr.error.c_str(), r.http_status, r.body.size(),
                            hex);
                break;
            }
            // 成功：发布新快照（保留原 cred_rev/last_attempt）
            int64_t attempt = snap->last_attempt_at_utc;
            int64_t rev = snap->credential_revision;
            *snap = ProviderSnapshot{};
            snap->provider_id = r.provider_id;
            snap->account_id = r.account_id;
            snap->credential_revision = rev;
            snap->status = FetchStatus::Ok;
            snap->last_attempt_at_utc = attempt;
            snap->last_attempt_mono = now;
            snap->last_success_at_utc = now_utc;
            snap->last_success_mono = now;
            snap->http_status = r.http_status; // 重建快照时保留实际 HTTP 码（此前被清零）
            if (ops) snap->contract_revision = ops->contract; // 成功必然查得到（pr.ok ⟺ 已解析）
            snap->completeness = pr.completeness;
            snap->windows = std::move(pr.windows);
            snap->balances = std::move(pr.balances);
            snap->from_cache = false;
            s.consecutive_failures = 0;
            s.stopped = false;
            s.rate_limited_until_mono = 0;
            if (!cfg.query.pause) {
                const int64_t next_sec =
                    ComputeNextPollDelaySec(*snap, now_utc, EffectiveIntervalSec(), s.reset_poll);
                ScheduleProvider(s, now + next_sec * kMs);
            }
            host_->OnNotifyThreshold(*acc);
            host_->OnSnapshotsChanged(true);
            Log::Write(LogLevel::Info, "fetch", acc->id + " 查询成功");
            RescheduleTimer();
            return;
        }
        case 401:
        case 403:
            // OpenRouter 等双端点平台：主端点（/api/v1/credits，需 Management Key）遇 HTTP 403 时
            // 自动切至备用端点（/api/v1/key，普通 Key 可读），按当前 cred_rev 记住，后续轮询不再发 403；
            // 仅限真实 HTTP 403（非 401/信封失败）且尚未切至备用端点，杜绝死循环。
            if (status == 403 && !envelope && ops && ops->build_fallback_request &&
                !(s.use_fallback_endpoint && s.fallback_cred_rev == acc->cred_rev)) {
                s.use_fallback_endpoint = true;
                s.fallback_cred_rev = acc->cred_rev;
                s.stopped = false;
                s.consecutive_failures = 0;
                Log::Write(LogLevel::Info, "fetch", acc->id + " 主端点 403，自动回退备用端点");
                if (http_) {
                    StartFetch(s, *acc, now, false);
                } else {
                    snap->status = FetchStatus::Fetching;
                    if (!cfg.query.pause) ScheduleProvider(s, now + kMs);
                    RescheduleTimer();
                }
                return;
            }
            s.stopped = !local_hub; // 停止该账户自动重试，等待用户修改设置
            s.consecutive_failures = 0;
            snap->status = FetchStatus::AuthError;
            // 信封里的鉴权失败带上服务端原因（「身份验证失败」/「Token 已过期」等）
            snap->error_text = local_hub ? "连接已失效（Antigravity 刚重启），稍后自动重连"
                                         : with_detail("凭证无效或权限不足");
            if (envelope) {
                Log::WriteF(LogLevel::Warn, "fetch", "%s 服务端拒绝凭证 %s",
                            acc->id.c_str(), detail.c_str());
            }
            break;
        case 429: {
            snap->status = FetchStatus::QueryRateLimited;
            snap->error_text = "查询频率受限";
            int64_t delay = 0;
            std::string ra = r.retry_after;
            if (!ra.empty()) {
                if (ra.find_first_not_of("0123456789 ") == std::string::npos) {
                    delay = strtoll(ra.c_str(), nullptr, 10);
                } else {
                    auto t = ParseHttpDate(ra);
                    if (t) delay = *t - now_utc;
                }
            }
            if (delay <= 0) {
                s.consecutive_failures++;
                delay = BackoffSeconds(s.consecutive_failures);
            }
            delay += JitterSeconds(delay, 10);
            if (delay < 60) delay = 60;
            if (delay > 24 * 3600) delay = 24 * 3600;
            s.rate_limited_until_mono = now + delay * kMs;
            s.next_fetch_mono = s.rate_limited_until_mono;
            snap->next_allowed_mono = s.rate_limited_until_mono; // 详情显示"下次允许查询"
            Log::WriteF(LogLevel::Warn, "fetch", "%s 429 受限 %llds", acc->id.c_str(),
                        (long long)delay);
            RescheduleTimer();
            host_->OnSnapshotsChanged(false);
            return;
        }
        case 404:
        case 410:
            s.stopped = !local_hub;
            snap->status = FetchStatus::ProtocolError;
            snap->error_text = "接口不支持或已变化";
            break;
        default:
            if (status >= 500) {
                s.consecutive_failures = local_hub ? 0 : s.consecutive_failures + 1;
                // 远端服务端错误单列为 ServerError（状态章「服务端异常」,不说「网络异常」）;
                // hub 的 5xx 是本机服务未就绪,仍按离线口径,文案另行说明
                snap->status = local_hub ? FetchStatus::Offline : FetchStatus::ServerError;
                // hub 冷启动/未登录时也会回 5xx（社区报告,未真机复现）:只描述现象,不断言原因
                snap->error_text = local_hub ? "Antigravity hub 暂不可用（启动中或未登录）"
                                             : with_detail("服务端错误");
                int64_t delay = BackoffSeconds(s.consecutive_failures);
                delay += JitterSeconds(delay, 10);
                if (local_hub) delay = hub_delay();
                if (!cfg.query.pause) ScheduleProvider(s, now + delay * kMs);
                if (envelope) {
                    // 2026-12-02 的教训：失败日志只留正文前 8 字节,事后无从判断服务端说了什么
                    Log::WriteF(LogLevel::Warn, "fetch", "%s 服务端业务失败 %s 退避=%llds",
                                acc->id.c_str(), detail.c_str(), (long long)delay);
                } else {
                    Log::WriteF(LogLevel::Warn, "fetch", "%s 5xx=%d 退避=%llds",
                                acc->id.c_str(), r.http_status, (long long)delay);
                }
                RescheduleTimer();
                host_->OnSnapshotsChanged(false);
                return;
            }
            s.stopped = !local_hub;
            snap->status = FetchStatus::RequestError;
            char buf[32];
            sprintf_s(buf, "HTTP %d", r.http_status);
            snap->error_text = buf;
            break;
    }
    host_->OnSnapshotsChanged(false);
    // hub 类走到这里（解析失败/401/404/其它 4xx）未停机：安排下一次重探
    if (local_hub && !cfg.query.pause) ScheduleProvider(s, now + hub_delay() * kMs);
    RescheduleTimer();
}

void Scheduler::OnSettingsChanged() {
    SyncAccounts();
    int64_t now = NowMono();
    const AppConfig& cfg = host_->Cfg();
    for (size_t i = 0; i < host_->AccountCount(); ++i) {
        const AccountConfig& a = host_->AccountAt(i);
        ProviderSnapshot* snap = host_->FindSnap(a.id);
        ProviderSched* s = FindSched(a.id);
        if (!s) continue;
        if (!a.enabled || !snap || !snap->IsConfigured()) {
            s->next_fetch_mono = 0;
            continue;
        }
        if (cfg.query.pause) {
            snap->status = FetchStatus::Paused;
            s->next_fetch_mono = 0;
            continue;
        }
        if (snap->status == FetchStatus::Paused) snap->status = FetchStatus::Ok;
        if (s->stopped) continue;   // auth/protocol 停机需用户干预
        // 数据到期则立即补查；否则按周期
        int64_t due = s->next_fetch_mono;
        if (!due || now >= due) ScheduleProvider(*s, now + RandRange(1, 3) * kMs);
    }
    host_->OnSnapshotsChanged(false);
    RescheduleTimer();
}

void Scheduler::OnAccountChanged(const std::string& account_id) {
    SyncAccounts();
    ProviderSched* s = FindSched(account_id);
    if (!s) return;
    // 清理旧账户数据与错误（跨账户隔离）。
    // 凭证版本由 App 递增后本函数才被调用；是否"已配置"以实际密钥为准，
    // 删除密钥 → 快照版本归 0 → 显示"待配置"，不沿用旧账户版本。
    s->consecutive_failures = 0;
    s->stopped = false;
    s->rate_limited_until_mono = 0;
    s->next_fetch_mono = 0;
    s->reset_poll = ResetPollState{};
    s->use_fallback_endpoint = false;
    s->fallback_cred_rev = 0;
    const AccountConfig* acc = host_->Cfg().FindAccount(account_id);
    ProviderSnapshot* snap = host_->FindSnap(account_id);
    if (!acc || !snap) return;
    // 本机 hub 类恒视为已配置：hub 未运行也保持调度（StartFetch 缺源分支短周期重探）
    const bool local_hub = ProviderOpsOf(acc->type).local_hub;
    int64_t rev = (local_hub || !host_->GetKey(*acc).empty()) ? acc->cred_rev : 0;
    *snap = ProviderSnapshot{};
    snap->provider_id = ProviderIdOf(acc->type);
    snap->account_id = acc->id;
    snap->credential_revision = rev;
    snap->status = rev > 0 ? FetchStatus::Fetching : FetchStatus::Unconfigured;
    if (rev > 0 && !host_->Cfg().query.pause) {
        // 立即安排一次查询验证新密钥（无需等待下个周期）
        ScheduleProvider(*s, NowMono() + RandRange(1, 3) * kMs);
    }
    host_->OnSnapshotsChanged(true);
    RescheduleTimer();
}

void Scheduler::OnSessionLock() {
    locked_or_suspended_ = true;
    RescheduleTimer();
    Log::Write(LogLevel::Info, "sched", "锁屏：暂停自动查询");
}
void Scheduler::OnSuspend() {
    locked_or_suspended_ = true;
    RescheduleTimer();
}
void Scheduler::OnSessionUnlock() {
    locked_or_suspended_ = false;
    AfterResume();
}
void Scheduler::OnResume() {
    locked_or_suspended_ = false;
    AfterResume();
}
void Scheduler::AfterResume() {
    // 数据到期 → 5–15s 随机延迟后各补查一次；合并重复系统事件
    SyncAccounts();
    int64_t now = NowMono();
    int64_t now_utc = NowUnix();
    int64_t interval = EffectiveIntervalSec();
    for (size_t i = 0; i < host_->AccountCount(); ++i) {
        const AccountConfig& a = host_->AccountAt(i);
        if (!a.enabled) continue;
        ProviderSnapshot* snap = host_->FindSnap(a.id);
        ProviderSched* s = FindSched(a.id);
        if (!snap || !snap->IsConfigured() || !s) continue;
        if (host_->Cfg().query.pause) continue;
        if (s->stopped || s->in_flight) continue;
        bool expired = snap->last_success_mono == 0 ||
                       (now - snap->last_success_mono) > (int64_t)interval * kMs;
        bool reset_passed = false;
        for (const auto& w : snap->windows) {
            if (w.availability == Availability::Known && w.has_reset && w.reset_at_utc > 0 &&
                w.remaining_percent >= 0 && w.remaining_percent < 100 &&
                w.reset_at_utc <= now_utc) {
                reset_passed = true;
                break;
            }
        }
        if ((expired && now >= s->next_fetch_mono) || reset_passed) {
            ScheduleProvider(*s, now + RandRange(5, 15) * kMs);
        }
    }
    RescheduleTimer();
}

void Scheduler::OnNetworkChange() {
    int64_t now = NowMono();
    if (now - last_net_event_mono_ < 10 * kMs) return; // 事件风暴合并
    last_net_event_mono_ = now;
    SyncAccounts();
    for (size_t i = 0; i < host_->AccountCount(); ++i) {
        const AccountConfig& a = host_->AccountAt(i);
        if (!a.enabled) continue;
        ProviderSnapshot* snap = host_->FindSnap(a.id);
        ProviderSched* s = FindSched(a.id);
        if (!snap || !snap->IsConfigured() || !s) continue;
        if (host_->Cfg().query.pause) continue;
        if (s->stopped || s->in_flight) continue;
        // 网络恢复：允许提前重试一次（仅当正处于退避）
        if (snap->status == FetchStatus::Offline &&
            s->next_fetch_mono > now + 30 * kMs) {
            ScheduleProvider(*s, now + RandRange(5, 15) * kMs);
        }
    }
    RescheduleTimer();
}

void Scheduler::SetNetworkOnline(bool) {
    // 保留接口：实际通过 OnNetworkChange 驱动
}

void Scheduler::RescheduleTimer() {
    int64_t now = NowMono();
    int64_t best = NextDeadlineMono();
    // 缓存合并落盘时间点（15 分钟）也纳入同一截止时间集合
    int64_t due_ms = best ? (best - now) : 0;
    if (best == 0) {
        KillTimer(wnd_, 1);
        return;
    }
    UINT delay = (UINT)std::max((int64_t)100, std::min(due_ms, (int64_t)3600 * 1000));
    SetTimer(wnd_, 1, delay, nullptr);
}

int64_t Scheduler::NextDeadlineMono() const {
    int64_t best = AihotDeadline();
    for (const auto& s : sched_) {
        int64_t t = s.next_fetch_mono;
        if (t && (!best || t < best)) best = t;
    }
    return best;
}

int64_t Scheduler::NextDeadlineMs() const {
    const int64_t best = NextDeadlineMono();
    return best ? best - NowMono() : -1;
}

bool Scheduler::UsingFallbackEndpoint(const std::string& account_id) const {
    for (const auto& s : sched_)
        if (s.account_id == account_id) return s.use_fallback_endpoint;
    return false;
}

} // namespace qb
