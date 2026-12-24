#include "state.hpp"
#include "config.hpp"
#include "providers.hpp"
#include "util.hpp"
#include "json.hpp"
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <ctime>
#include <utility>

namespace qb {

// ---------- 序列化 ----------
namespace {
const char* PeriodKindName(PeriodKind k) {
    switch (k) {
        case PeriodKind::Monthly: return "monthly";
        case PeriodKind::Weekly: return "weekly";
        case PeriodKind::Rolling: return "rolling";
        case PeriodKind::Other: return "other";
        default: return "unknown";
    }
}
PeriodKind PeriodKindFrom(const std::string& s) {
    if (s == "monthly") return PeriodKind::Monthly;
    if (s == "weekly") return PeriodKind::Weekly;
    if (s == "rolling") return PeriodKind::Rolling;
    if (s == "other") return PeriodKind::Other;
    return PeriodKind::Unknown;
}
const char* AvailabilityName(Availability a) {
    switch (a) {
        case Availability::Known: return "known";
        case Availability::Invalid: return "invalid";
        default: return "unknown";
    }
}
Availability AvailabilityFrom(const std::string& s) {
    if (s == "known") return Availability::Known;
    if (s == "invalid") return Availability::Invalid;
    return Availability::Unknown;
}
const char* StatusName(FetchStatus s) {
    switch (s) {
        case FetchStatus::Unconfigured: return "unconfigured";
        case FetchStatus::Fetching: return "fetching";
        case FetchStatus::Ok: return "ok";
        case FetchStatus::Offline: return "offline";
        case FetchStatus::AuthError: return "auth_error";
        case FetchStatus::QueryRateLimited: return "query_rate_limited";
        case FetchStatus::ProtocolError: return "protocol_error";
        case FetchStatus::RequestError: return "request_error";
        case FetchStatus::Paused: return "paused";
        case FetchStatus::ServerError: return "server_error";
    }
    return "unknown";
}
FetchStatus StatusFrom(const std::string& s) {
    if (s == "unconfigured") return FetchStatus::Unconfigured;
    if (s == "fetching") return FetchStatus::Fetching;
    if (s == "ok") return FetchStatus::Ok;
    if (s == "offline") return FetchStatus::Offline;
    if (s == "auth_error") return FetchStatus::AuthError;
    if (s == "query_rate_limited") return FetchStatus::QueryRateLimited;
    if (s == "protocol_error") return FetchStatus::ProtocolError;
    if (s == "request_error") return FetchStatus::RequestError;
    if (s == "paused") return FetchStatus::Paused;
    if (s == "server_error") return FetchStatus::ServerError;
    return FetchStatus::RequestError;
}

// 可选 double 字段序列化
void PutNum(JsonObject& o, const char* key, bool has, double v) {
    if (!has) return;
    o.emplace_back(key, JsonValue::MakeNumber(I64((int64_t)v)));
}
} // namespace

std::string SnapshotJson::Dump(const ProviderSnapshot& s) {
    JsonValue root = JsonValue::MakeObject();
    JsonObject& o = root.MutObject();
    o.emplace_back("provider_id", JsonValue::MakeString(s.provider_id));
    o.emplace_back("account_id", JsonValue::MakeString(s.account_id));
    o.emplace_back("credential_revision", JsonValue::MakeNumber(I64(s.credential_revision)));
    o.emplace_back("status", JsonValue::MakeString(StatusName(s.status)));
    o.emplace_back("last_attempt_at_utc", JsonValue::MakeNumber(I64(s.last_attempt_at_utc)));
    o.emplace_back("last_success_at_utc", JsonValue::MakeNumber(I64(s.last_success_at_utc)));
    o.emplace_back("contract_revision", JsonValue::MakeString(s.contract_revision));
    o.emplace_back("completeness", JsonValue::MakeString(s.completeness));
    o.emplace_back("http_status", JsonValue::MakeNumber(I64(s.http_status)));
    o.emplace_back("error_text", JsonValue::MakeString(s.error_text));

    JsonValue wins = JsonValue::MakeArray();
    for (const auto& w : s.windows) {
        JsonValue jw = JsonValue::MakeObject();
        JsonObject& wo = jw.MutObject();
        wo.emplace_back("stable_key", JsonValue::MakeString(w.stable_key));
        wo.emplace_back("label", JsonValue::MakeString(w.label));
        wo.emplace_back("period_kind", JsonValue::MakeString(PeriodKindName(w.period_kind)));
        wo.emplace_back("duration_seconds", JsonValue::MakeNumber(I64(w.duration_seconds)));
        PutNum(wo, "limit", w.has_limit, w.limit);
        PutNum(wo, "used", w.has_used, w.used);
        PutNum(wo, "remaining", w.has_remaining, w.remaining);
        wo.emplace_back("remaining_percent", JsonValue::MakeNumber(I64(w.remaining_percent)));
        if (w.used_percent_raw >= 0)
            wo.emplace_back("used_percent_raw", JsonValue::MakeNumber(I64((int64_t)w.used_percent_raw)));
        wo.emplace_back("tiny_positive", JsonValue::MakeBool(w.tiny_positive));
        wo.emplace_back("has_reset", JsonValue::MakeBool(w.has_reset));
        wo.emplace_back("reset_at_utc", JsonValue::MakeNumber(I64(w.reset_at_utc)));
        wo.emplace_back("observed_at_utc", JsonValue::MakeNumber(I64(w.observed_at_utc)));
        wo.emplace_back("availability", JsonValue::MakeString(AvailabilityName(w.availability)));
        wins.MutArray().push_back(std::move(jw));
    }
    o.emplace_back("windows", std::move(wins));

    JsonValue bals = JsonValue::MakeArray();
    for (const auto& b : s.balances) {
        JsonValue jb = JsonValue::MakeObject();
        JsonObject& bo = jb.MutObject();
        bo.emplace_back("currency", JsonValue::MakeString(b.currency));
        bo.emplace_back("has_total", JsonValue::MakeBool(b.has_total));
        bo.emplace_back("total_raw", JsonValue::MakeString(b.total_raw));
        bo.emplace_back("has_granted", JsonValue::MakeBool(b.has_granted));
        bo.emplace_back("granted_raw", JsonValue::MakeString(b.granted_raw));
        bo.emplace_back("has_topped", JsonValue::MakeBool(b.has_topped));
        bo.emplace_back("topped_raw", JsonValue::MakeString(b.topped_raw));
        if (!b.kind.empty()) bo.emplace_back("kind", JsonValue::MakeString(b.kind));
        if (!b.spend_daily_raw.empty())
            bo.emplace_back("spend_daily_raw", JsonValue::MakeString(b.spend_daily_raw));
        if (!b.spend_weekly_raw.empty())
            bo.emplace_back("spend_weekly_raw", JsonValue::MakeString(b.spend_weekly_raw));
        if (!b.spend_monthly_raw.empty())
            bo.emplace_back("spend_monthly_raw", JsonValue::MakeString(b.spend_monthly_raw));
        if (!b.spend_total_raw.empty())
            bo.emplace_back("spend_total_raw", JsonValue::MakeString(b.spend_total_raw));
        if (b.is_available.has_value())
            bo.emplace_back("is_available", JsonValue::MakeBool(*b.is_available));
        bo.emplace_back("availability_invalid", JsonValue::MakeBool(b.availability_invalid));
        bo.emplace_back("observed_at_utc", JsonValue::MakeNumber(I64(b.observed_at_utc)));
        bals.MutArray().push_back(std::move(jb));
    }
    o.emplace_back("balances", std::move(bals));
    return JsonDump(root);
}

bool SnapshotJson::Parse(const std::string& text, ProviderSnapshot& out) {
    auto root = JsonParse(text);
    if (!root || !root->IsObject()) return false;
    const JsonValue& v = *root;
    out.provider_id = v.Find("provider_id").AsString();
    out.account_id = v.Find("account_id").AsString();
    v.Find("credential_revision").AsInt(out.credential_revision);
    out.status = StatusFrom(v.Find("status").AsString());
    v.Find("last_attempt_at_utc").AsInt(out.last_attempt_at_utc);
    v.Find("last_success_at_utc").AsInt(out.last_success_at_utc);
    out.contract_revision = v.Find("contract_revision").AsString();
    out.completeness = v.Find("completeness").AsString();
    v.Find("http_status").AsInt(out.http_status);
    out.error_text = v.Find("error_text").AsString();
    for (const auto& jw : v.Find("windows").AsArray()) {
        QuotaWindow w;
        w.stable_key = jw.Find("stable_key").AsString();
        w.label = jw.Find("label").AsString();
        w.period_kind = PeriodKindFrom(jw.Find("period_kind").AsString());
        jw.Find("duration_seconds").AsInt(w.duration_seconds);
        w.limit = jw.Find("limit").AsDouble();
        w.has_limit = jw.Find("limit").IsNumber();
        w.used = jw.Find("used").AsDouble();
        w.has_used = jw.Find("used").IsNumber();
        w.remaining = jw.Find("remaining").AsDouble();
        w.has_remaining = jw.Find("remaining").IsNumber();
        int64_t pct = -1;
        if (jw.Find("remaining_percent").AsInt(pct)) w.remaining_percent = (int32_t)pct;
        // AsDouble 按值返回：键缺失返回默认值（旧缓存无此键 → -1）
        w.used_percent_raw = jw.Find("used_percent_raw").AsDouble(-1.0);
        w.tiny_positive = jw.Find("tiny_positive").AsBool();
        w.has_reset = jw.Find("has_reset").AsBool();
        jw.Find("reset_at_utc").AsInt(w.reset_at_utc);
        jw.Find("observed_at_utc").AsInt(w.observed_at_utc);
        w.availability = AvailabilityFrom(jw.Find("availability").AsString());
        out.windows.push_back(std::move(w));
    }
    for (const auto& jb : v.Find("balances").AsArray()) {
        MoneyBalance b;
        b.currency = jb.Find("currency").AsString();
        b.has_total = jb.Find("has_total").AsBool();
        b.total_raw = jb.Find("total_raw").AsString();
        b.total = jb.Find("total_raw").AsDouble();
        b.has_granted = jb.Find("has_granted").AsBool();
        b.granted_raw = jb.Find("granted_raw").AsString();
        b.has_topped = jb.Find("has_topped").AsBool();
        b.topped_raw = jb.Find("topped_raw").AsString();
        b.kind = jb.Find("kind").AsString();
        b.spend_daily_raw = jb.Find("spend_daily_raw").AsString();
        b.spend_weekly_raw = jb.Find("spend_weekly_raw").AsString();
        b.spend_monthly_raw = jb.Find("spend_monthly_raw").AsString();
        b.spend_total_raw = jb.Find("spend_total_raw").AsString();
        const JsonValue& av = jb.Find("is_available");
        if (av.IsBool()) b.is_available = av.AsBool();
        b.availability_invalid = jb.Find("availability_invalid").AsBool();
        jb.Find("observed_at_utc").AsInt(b.observed_at_utc);
        out.balances.push_back(std::move(b));
    }
    return true;
}

// ---------- 新鲜度 ----------
static bool ProviderLevelStale(const ProviderSnapshot& snap, int interval_sec, int64_t now_mono) {
    if (snap.from_cache) return true; // 启动加载，尚未联网验证
    if (snap.last_success_mono <= 0) return true;
    return (now_mono - snap.last_success_mono) > 2LL * interval_sec * 1000;
}

bool IsWindowStale(const QuotaWindow& w, const ProviderSnapshot& snap, int interval_sec,
                   int64_t now_mono) {
    if (snap.status == FetchStatus::Ok && !snap.from_cache && snap.last_success_mono > 0 &&
        w.observed_mono == snap.last_success_mono) {
        return false; // 与平台级成功同批
    }
    if (snap.from_cache) return true;
    if (snap.status == FetchStatus::Unconfigured) return true; // 本机 hub 未运行：保留的旧值即刻标 †
    if (w.observed_mono <= 0) return true;
    return (now_mono - w.observed_mono) > 2LL * interval_sec * 1000;
}
bool IsBalanceStale(const MoneyBalance& b, const ProviderSnapshot& snap, int interval_sec,
                    int64_t now_mono) {
    (void)b;
    return ProviderLevelStale(snap, interval_sec, now_mono);
}

// ---------- 显示 ----------
namespace {
const wchar_t kStaleMark = L'\u2020'; // †
const wchar_t kPauseMark = L'\u23F8'; // ⏸

// 剩余百分比片段："62%" / "<1%" / "0%"
std::wstring PercentText(const QuotaWindow& w) {
    if (w.availability == Availability::Invalid) return L"!";
    if (w.remaining_percent < 0) return L"?";
    if (w.tiny_positive) return L"<1%";
    wchar_t buf[8];
    swprintf_s(buf, L"%d%%", w.remaining_percent);
    return buf;
}
COLORREF PickColor(const DisplayOptions& opt, COLORREF base, bool is_low, bool is_empty) {
    if (is_empty) return opt.dark_text ? RGB(200, 40, 40) : RGB(255, 92, 92);
    if (is_low) return opt.dark_text ? RGB(180, 105, 0) : RGB(255, 176, 32);
    return base;
}
bool LowPercent(const QuotaWindow& w, int threshold) {
    if (threshold < 0) return false; // 逐账户关闭（alert_pct=1）
    if (w.availability == Availability::Invalid) return true;
    if (w.tiny_positive) return true;
    if (w.remaining_percent < 0) return false;
    return w.remaining_percent <= threshold;
}

// 常驻显示查找：周精确 key；滚动窗口 stable_key 带时长后缀（如 "kimi_rolling_18000s"），
// 只取第一个已知窗口，避免数组次序/多窗口导致布局膨胀。
const QuotaWindow* FindDisplayWindow(const ProviderSnapshot& s, const std::string& prefix) {
    const QuotaWindow* best = nullptr;
    const std::string rolling = prefix + "_"; // 前缀串提出循环外，避免每次迭代堆分配
    for (const auto& w : s.windows) {
        if (w.availability == Availability::Unknown) continue;
        if (w.stable_key == prefix || StartsWith(w.stable_key, rolling)) {
            if (!best) best = &w;
        }
    }
    return best;
}

// 按 key 取比例窗口的值段（GLM / Antigravity 同形,单点实现防口径漂移）。每个窗口一段
// 「标签 剩余%」;无窗口时按状态给解释段。文案随平台:未配置态（Key 未填 / hub 未运行）
// 与凭证/连接告警不同。
struct PercentLineCopy {
    const wchar_t* unconfigured; // 未配置态："待配置" / "未运行"
    const wchar_t* auth_warn;    // 凭证/连接告警（无旧值时独立成段，有旧值时作尾注）
    bool retain_when_unconfigured = false; // 本机 hub 未运行时保留上次成功快照（无历史仍显 unconfigured）
};
void AppendKeyedPercentLine(std::vector<DisplaySegment>& line, const ProviderSnapshot& s,
                            const DisplayOptions& opt, int low_thr, const char* const* keys,
                            size_t key_count, const PercentLineCopy& copy, int64_t now_mono,
                            int interval_sec) {
    const COLORREF base = opt.dark_text ? RGB(16, 16, 16) : RGB(255, 255, 255);
    auto warn = [&]() { return WarnColor(opt, base); };
    if (s.status == FetchStatus::Unconfigured &&
        (!copy.retain_when_unconfigured || s.last_success_at_utc == 0)) {
        line.push_back({copy.unconfigured, base});
        return;
    }
    bool stale = false;
    if (s.status == FetchStatus::AuthError && s.last_success_at_utc == 0) {
        line.push_back({copy.auth_warn, warn()});
        return;
    }
    if (s.last_success_at_utc == 0 && s.status == FetchStatus::Fetching) {
        line.push_back({L"查询中", base});
        return;
    }
    std::vector<const QuotaWindow*> shown;
    for (size_t k = 0; k < key_count; ++k) {
        const QuotaWindow* w = FindDisplayWindow(s, keys[k]);
        if (w) shown.push_back(w);
    }
    if (shown.empty()) {
        switch (s.status) {
            case FetchStatus::Unconfigured:
                line.push_back({copy.unconfigured, base});
                break;
            case FetchStatus::AuthError:
                line.push_back({copy.auth_warn, warn()});
                break;
            case FetchStatus::Paused:
                line.push_back({L"已暂停", base});
                break;
            case FetchStatus::ProtocolError:
                line.push_back({L"接口变化", warn()});
                break;
            case FetchStatus::Fetching:
                line.push_back({L"查询中", base});
                break;
            default:
                line.push_back({L"未提供", base});
        }
    } else {
        for (size_t i = 0; i < shown.size(); ++i) {
            const QuotaWindow* w = shown[i];
            if (i > 0) line.push_back({L" · ", base});
            // 百分比口径窗口：保留窗口标签（5h/周）以免混淆（同 Codex）
            line.push_back({Utf8ToWide(w->label) + L" " + PercentText(*w),
                            ValueColor(opt, base, LowPercent(*w, low_thr),
                                       w->remaining_percent == 0 && !w->tiny_positive)});
            if (IsWindowStale(*w, s, interval_sec, now_mono)) stale = true;
        }
    }
    if (s.status == FetchStatus::AuthError) {
        line.push_back({std::wstring(L" · ") + copy.auth_warn, warn()});
    } else if (s.status == FetchStatus::Paused) {
        line.push_back({std::wstring(1, kPauseMark), base});
    }
    if (stale) line.push_back({std::wstring(1, kStaleMark), base});
}

} // namespace

// 公共色/阈值入口（selftest 覆盖）：值段走开关门控，状态告警恒生效。
// 与 state.hpp 声明同域（匿名命名空间内再放一份会与外层声明重载歧义）。
COLORREF ValueColor(const DisplayOptions& opt, COLORREF base, bool is_low, bool is_empty) {
    if (!opt.low_quota_color) return base;
    return PickColor(opt, base, is_low, is_empty);
}
COLORREF WarnColor(const DisplayOptions& opt, COLORREF base) {
    return PickColor(opt, base, true, false);
}
int EffectiveLowPct(const AccountConfig& a, int global_pct) {
    if (a.alert_pct == 1) return -1;                       // 用户关闭
    if (a.alert_pct >= 5 && a.alert_pct <= 95) return a.alert_pct;
    return global_pct;                                     // 0=继承全局
}
double EffectiveLowCny(const AccountConfig& a, double global_cny) {
    if (a.alert_cny < 0.0 || a.alert_pct == 1) return -1.0; // 用户关闭（兼容旧 alert_pct==1）
    if (a.alert_cny > 0.0) return a.alert_cny;              // 逐账户自定义
    return global_cny;                                      // 0=继承全局
}

namespace {

// 无速率时的兜底分级（见 ComputeRunwayVerdict）。
// kPaceTolerancePt：剩余额度% 与剩余时间% 相差在此之内视为同步——剩余百分比取整、刚重置的
//   头几分钟都有零点几个百分点的出入，不该被说成「消耗略快」；
// pace = 已用额度进度 ÷ 已过时间进度（1 = 正好按周期均速）：≤ kPaceSlightlyFast 略快，
//   ≤ kPaceSevere 明显快，再往上按周期均速外推就撑不到重置。
constexpr double kPaceTolerancePt = 3.0;
constexpr double kPaceSlightlyFast = 1.5;
constexpr double kPaceSevere = 2.5;

// 赛跑条同时评估两个窗口时取更危急的一个；同档保留主窗口（观感与此前一致）
int RunwayUrgency(RunwayVerdict v) {
    switch (v) {
        case RunwayVerdict::None: return 0;
        case RunwayVerdict::PaceHealthy:
        case RunwayVerdict::Safe: return 1;
        case RunwayVerdict::AheadOfPace: return 2;
        case RunwayVerdict::Tight: return 3;
        case RunwayVerdict::WillDeplete: return 4;
    }
    return 0;
}

} // namespace

RunwayStatus ComputeRunwayVerdict(int remaining_pct, bool tiny_positive,
                                  int64_t duration_sec, int64_t reset_left_sec,
                                  const DepletionEstimate& est) {
    RunwayStatus out;
    if (remaining_pct < 0) return out;
    const bool depleted = remaining_pct == 0 && !tiny_positive;
    out.remaining_pct = tiny_positive ? 0.5f : (float)std::min(std::max(remaining_pct, 0), 100);
    out.reset_left_sec = reset_left_sec > 0 ? reset_left_sec : 0;
    if (duration_sec > 0 && reset_left_sec > 0) {
        double frac = 100.0 * (double)reset_left_sec / (double)duration_sec;
        out.time_left_pct = (float)std::min(std::max(frac, 0.0), 100.0);
    }
    if (depleted) {
        out.verdict = RunwayVerdict::WillDeplete;
        out.tone = DetailTone::Bad;
        if (reset_left_sec > 0) {
            out.summary = L"已耗尽 · " +
                          Utf8ToWide(FormatRemainingZh(reset_left_sec, reset_left_sec <= 86400)) +
                          L"后重置";
        } else {
            out.summary = L"当前窗口已耗尽";
        }
        return out;
    }
    if (est.valid && est.eta_seconds > 0 && reset_left_sec > 0) {
        out.margin_sec = est.eta_seconds - reset_left_sec;
        if (out.margin_sec >= 1800) {
            out.verdict = RunwayVerdict::Safe;
            out.tone = DetailTone::Ok;
            out.summary = L"稳撑至重置";
        } else if (out.margin_sec >= 0) {
            out.verdict = RunwayVerdict::Tight;
            out.tone = DetailTone::Warn;
            int64_t m = std::max<int64_t>(out.margin_sec, 60);
            out.summary = L"安全垫仅剩 " + Utf8ToWide(FormatRemainingZh(m, true));
        } else {
            const int64_t short_sec = -out.margin_sec;
            out.verdict = RunwayVerdict::WillDeplete;
            out.tone = (short_sec > reset_left_sec / 2 || remaining_pct <= 15) ? DetailTone::Bad
                                                                               : DetailTone::Warn;
            out.summary = L"预计提前 " +
                          Utf8ToWide(FormatRemainingZh(short_sec, short_sec <= 6LL * 3600)) +
                          L" 耗尽";
        }
        return out;
    }
    if (est.valid && est.eta_seconds > 0 && est.eta_seconds <= 24LL * 3600) {
        out.verdict = RunwayVerdict::Tight;
        out.tone = DetailTone::Warn;
        out.summary = L"按当前速率约 " +
                      Utf8ToWide(FormatRemainingZh(est.eta_seconds, est.eta_seconds <= 6LL * 3600)) +
                      L" 后用尽";
        return out;
    }
    if (out.time_left_pct >= 0.0f) {
        // 无速率可用：比较「已用额度进度」与「已过时间进度」，分级给结论
        const double consumed = 100.0 - (double)out.remaining_pct;
        const double elapsed = 100.0 - (double)out.time_left_pct;
        if (consumed <= 0.0 ||
            (double)out.remaining_pct + kPaceTolerancePt >= (double)out.time_left_pct) {
            out.verdict = RunwayVerdict::PaceHealthy;
            out.tone = DetailTone::Ok;
            out.summary = L"余量充裕 · 节奏健康";
            return out;
        }
        const double pace = elapsed > 0.0 ? consumed / elapsed : 0.0;
        if (pace <= kPaceSlightlyFast) {
            out.verdict = RunwayVerdict::PaceHealthy;
            out.tone = remaining_pct <= 20 ? DetailTone::Warn : DetailTone::Neutral;
            out.summary = L"消耗略快于周期进度";
            return out;
        }
        if (pace <= kPaceSevere) {
            out.verdict = RunwayVerdict::AheadOfPace;
            out.tone = DetailTone::Warn;
            out.summary = L"消耗明显快于周期进度";
            return out;
        }
        // 按周期均速外推就撑不到重置：给出提前量（口径与速率 ETA 的「预计提前」一致）
        const int64_t elapsed_sec = duration_sec - reset_left_sec;
        if (elapsed_sec <= 0) { // 时长 / 重置时间不自洽：退一档
            out.verdict = RunwayVerdict::AheadOfPace;
            out.tone = DetailTone::Warn;
            out.summary = L"消耗明显快于周期进度";
            return out;
        }
        const int64_t eta_avg =
            (int64_t)((double)elapsed_sec * (double)out.remaining_pct / consumed + 0.5);
        out.margin_sec = eta_avg - reset_left_sec;
        out.verdict = RunwayVerdict::WillDeplete;
        const int64_t short_sec = std::max<int64_t>(reset_left_sec - eta_avg, 60);
        out.tone = (short_sec > reset_left_sec / 2 || remaining_pct <= 15) ? DetailTone::Bad
                                                                           : DetailTone::Warn;
        out.summary = L"预计提前 " +
                      Utf8ToWide(FormatRemainingZh(short_sec, short_sec <= 6LL * 3600)) +
                      L" 耗尽";
        return out;
    }
    return out;
}

const MoneyBalance* PrimaryBalance(const std::vector<MoneyBalance>& balances) {
    for (const auto& b : balances)
        if (b.currency == "CNY") return &b;
    return balances.empty() ? nullptr : &balances[0];
}

// 单账户显示行：首段恒为「别名 」前缀段（嵌入条按此拆名称/值），其后为值段。
// 类型决定窗口口径与文案；名称一律用别名（用户可改，空别名回落平台默认名）。
static std::vector<DisplaySegment> BuildAccountLine(const AccountView& av,
                                                    const DisplayOptions& opt,
                                                    int64_t now_mono, int interval_sec) {
    std::vector<DisplaySegment> line;
    const ProviderSnapshot& s = *av.snap;
    const AccountConfig& a = *av.cfg;
    std::wstring alias = Utf8ToWide(a.alias.empty() ? ProviderDefaultAlias(a.type) : a.alias);
    COLORREF base = opt.dark_text ? RGB(16, 16, 16) : RGB(255, 255, 255);
    auto warn = [&]() { return WarnColor(opt, base); };
    // 逐账户低额阈值（alert_pct：0=继承 1=关闭 5..95=自定义）；金额账户只认关闭
    const int low_thr = EffectiveLowPct(a, opt.low_percent_threshold);
    // 品牌色开关：账户名前缀段用平台品牌近似色（值段仍走语义色，低额警示不混色）
    const COLORREF name_color =
        opt.brand_color_names ? ProviderOpsOf(a.type).brand_color : base;
    line.push_back({alias + L" ", name_color});

    switch (a.type) {
        case AccountType::Kimi: {
            if (s.status == FetchStatus::Unconfigured) {
                line.push_back({L"待配置", base});
                break;
            }
            bool stale = false;
            if (s.status == FetchStatus::AuthError && s.last_success_at_utc == 0) {
                line.push_back({L"需更新密钥", warn()});
                break;
            }
            if (s.last_success_at_utc == 0 && s.status == FetchStatus::Fetching) {
                line.push_back({L"查询中", base});
                break;
            }
            std::vector<const QuotaWindow*> shown;
            // 显示顺序：5h 滚动窗优先 → 周
            static const char* keys[] = {"kimi_rolling", "kimi_weekly"};
            for (const char* k : keys) {
                const QuotaWindow* w = FindDisplayWindow(s, k);
                if (w) shown.push_back(w);
            }
            if (shown.empty()) {
                switch (s.status) {
                    case FetchStatus::AuthError:
                        line.push_back({L"需更新密钥", warn()});
                        break;
                    case FetchStatus::Paused:
                        line.push_back({L"已暂停", base});
                        break;
                    case FetchStatus::ProtocolError:
                        line.push_back({L"接口变化", warn()});
                        break;
                    case FetchStatus::Fetching:
                        line.push_back({L"查询中", base});
                        break;
                    default:
                        line.push_back({L"未提供", base});
                }
            } else {
                for (size_t i = 0; i < shown.size(); ++i) {
                    const QuotaWindow* w = shown[i];
                    if (i > 0) line.push_back({L" · ", base});
                    line.push_back({Utf8ToWide(w->label) + L" ", base});
                    line.push_back({PercentText(*w),
                                    ValueColor(opt, base, LowPercent(*w, low_thr),
                                              w->remaining_percent == 0 && !w->tiny_positive)});
                    if (IsWindowStale(*w, s, interval_sec, now_mono)) stale = true;
                }
            }
            if (s.status == FetchStatus::AuthError) {
                line.push_back({L" · 需更新密钥", warn()});
            } else if (s.status == FetchStatus::Paused) {
                line.push_back({std::wstring(1, kPauseMark), base});
            }
            if (stale) line.push_back({std::wstring(1, kStaleMark), base});
            break;
        }
        case AccountType::Deepseek: {
            if (s.status == FetchStatus::Unconfigured) {
                line.push_back({L"待配置", base});
                break;
            }
            if (s.status == FetchStatus::AuthError && s.last_success_at_utc == 0) {
                line.push_back({L"需更新密钥", warn()});
                break;
            }
            if (s.last_success_at_utc == 0 && s.status == FetchStatus::Fetching) {
                line.push_back({L"查询中", base});
                break;
            }
            // 主币种：CNY 优先，否则第一项
            const MoneyBalance* primary = PrimaryBalance(s.balances);
            if (!primary) {
                if (s.status == FetchStatus::AuthError)
                    line.push_back({L"需更新密钥", warn()});
                else if (s.status == FetchStatus::Paused)
                    line.push_back({L"已暂停", base});
                else
                    line.push_back({L"未提供", base});
            } else {
                Decimal d = ParseDecimal(primary->total_raw);
                std::wstring money = Utf8ToWide(FormatMoney(d, primary->currency));
                bool low = false, empty = false;
                Decimal zero{}; zero.valid = true;
                if (primary->currency == "CNY") {
                    // 阈值来自逐账户/全局设置（CNY 口径），十进制比较
                    const double eff_cny = EffectiveLowCny(a, opt.low_money_cny);
                    if (eff_cny < 0.0) {
                        low = false;
                    } else {
                        char thr_buf[32];
                        sprintf_s(thr_buf, "%.2f", eff_cny);
                        Decimal thr = ParseDecimal(thr_buf);
                        low = primary->has_total && CompareDecimal(d, thr) <= 0 &&
                              CompareDecimal(d, zero) > 0;
                    }
                    empty = primary->has_total && CompareDecimal(d, zero) <= 0;
                }
                line.push_back({money, ValueColor(opt, base, low, empty)});
                if (primary->is_available.has_value() && !*primary->is_available) {
                    line.push_back({L" · 不可调用", warn()});
                }
                if (s.status == FetchStatus::AuthError)
                    line.push_back({L" · 需更新密钥", warn()});
                else if (s.status == FetchStatus::Paused)
                    line.push_back({std::wstring(1, kPauseMark), base});
                else if (IsBalanceStale(*primary, s, interval_sec, now_mono))
                    line.push_back({std::wstring(1, kStaleMark), base});
            }
            break;
        }
        case AccountType::Codex: {
            // wham：仅百分比窗口，无绝对额度
            if (s.status == FetchStatus::Unconfigured) {
                line.push_back({L"待配置", base});
                break;
            }
            if (s.status == FetchStatus::AuthError && s.last_success_at_utc == 0) {
                line.push_back({L"需更新令牌", warn()});
                break;
            }
            if (s.last_success_at_utc == 0 && s.status == FetchStatus::Fetching) {
                line.push_back({L"查询中", base});
                break;
            }
            std::vector<const QuotaWindow*> shown;
            for (const auto& w : s.windows) {
                if (w.availability != Availability::Unknown && w.used_percent_raw >= 0)
                    shown.push_back(&w);
            }
            if (shown.empty()) {
                line.push_back({L"未提供", base});
            } else {
                for (size_t i = 0; i < shown.size(); ++i) {
                    const QuotaWindow* w = shown[i];
                    if (i > 0) line.push_back({L" · ", base});
                    // 百分比口径窗口：保留窗口标签（5h/7天）以免混淆
                    line.push_back({Utf8ToWide(w->label) + L" " + PercentText(*w),
                                    ValueColor(opt, base, LowPercent(*w, low_thr),
                                              w->remaining_percent == 0 && !w->tiny_positive)});
                    if (IsWindowStale(*w, s, interval_sec, now_mono))
                        line.push_back({std::wstring(1, kStaleMark), base});
                }
            }
            break;
        }
        case AccountType::Glm: {
            // 智谱 Coding Plan：5h/周 token 百分比窗口；月度 MCP 只进详情
            // 顺序与 Kimi/Codex 一致：5h 在前、周在后
            static const char* gkeys[] = {"glm_5h", "glm_week"};
            AppendKeyedPercentLine(line, s, opt, low_thr, gkeys, 2,
                                   {L"待配置", L"需更新密钥"}, now_mono, interval_sec);
            break;
        }
        case AccountType::Antigravity: {
            // 本机 hub：Gemini 池 5h/周比例窗口（Claude&GPT 池只进详情）。
            // 「未配置」在这里 = Antigravity 未运行；有上次成功快照时保留显示并标旧数据 †
            static const char* akeys[] = {"ag_5h", "ag_week"};
            AppendKeyedPercentLine(line, s, opt, low_thr, akeys, 2,
                                   {L"未运行", L"连接失效", true}, now_mono, interval_sec);
            break;
        }
        case AccountType::OpenRouter: {
            if (s.status == FetchStatus::Unconfigured) {
                line.push_back({L"待配置", base});
                break;
            }
            if (s.status == FetchStatus::AuthError && s.last_success_at_utc == 0) {
                line.push_back({L"需更新密钥", warn()});
                break;
            }
            if (s.last_success_at_utc == 0 && s.status == FetchStatus::Fetching) {
                line.push_back({L"查询中", base});
                break;
            }
            const MoneyBalance* primary = PrimaryBalance(s.balances);
            if (!primary) {
                if (const QuotaWindow* fw = s.FindWindow("or_free_day");
                    fw && fw->availability == Availability::Known && fw->has_remaining &&
                    fw->has_limit) {
                    wchar_t fbuf[40];
                    swprintf_s(fbuf, L"免费 %.0f/%.0f", fw->remaining, fw->limit);
                    line.push_back(
                        {fbuf, ValueColor(opt, base, LowPercent(*fw, low_thr),
                                          fw->remaining_percent == 0 && !fw->tiny_positive)});
                    if (s.status == FetchStatus::AuthError)
                        line.push_back({L" · 需更新密钥", warn()});
                    else if (s.status == FetchStatus::Paused)
                        line.push_back({std::wstring(1, kPauseMark), base});
                    else if (IsWindowStale(*fw, s, interval_sec, now_mono))
                        line.push_back({std::wstring(1, kStaleMark), base});
                } else if (s.status == FetchStatus::AuthError) {
                    line.push_back({L"需更新密钥", warn()});
                } else if (s.status == FetchStatus::Paused) {
                    line.push_back({L"已暂停", base});
                } else if (s.status == FetchStatus::ProtocolError) {
                    line.push_back({L"接口变化", warn()});
                } else {
                    line.push_back({L"未提供", base});
                }
            } else {
                Decimal d = ParseDecimal(primary->total_raw);
                std::wstring money = Utf8ToWide(FormatMoney(d, primary->currency));
                if (primary->kind == "spend") {
                    line.push_back(
                        {!primary->spend_monthly_raw.empty() ? L"月用 " : L"已用 ", base});
                    line.push_back({money, base});
                } else {
                    bool low = false, empty = false;
                    Decimal zero{};
                    zero.valid = true;
                    const double eff = EffectiveLowCny(a, opt.low_money_cny);
                    if (eff >= 0.0) {
                        char thr_buf[32];
                        sprintf_s(thr_buf, "%.2f", eff);
                        Decimal thr = ParseDecimal(thr_buf);
                        low = primary->has_total && CompareDecimal(d, thr) <= 0 &&
                              CompareDecimal(d, zero) > 0;
                    }
                    empty = primary->has_total && CompareDecimal(d, zero) <= 0;
                    line.push_back({money, ValueColor(opt, base, low, empty)});
                }
                if (s.status == FetchStatus::AuthError)
                    line.push_back({L" · 需更新密钥", warn()});
                else if (s.status == FetchStatus::Paused)
                    line.push_back({std::wstring(1, kPauseMark), base});
                else if (IsBalanceStale(*primary, s, interval_sec, now_mono))
                    line.push_back({std::wstring(1, kStaleMark), base});
            }
            break;
        }
    }
    return line;
}

DisplayModel BuildDisplayModel(const std::vector<AccountView>& accounts,
                               const DisplayOptions& opt,
                               int64_t now_unix, int64_t now_mono, int interval_sec) {
    (void)now_unix;
    DisplayModel model;
    std::vector<std::vector<DisplaySegment>> lines;
    for (const auto& av : accounts) {
        if (!av.cfg || !av.snap) continue;
        lines.push_back(BuildAccountLine(av, opt, now_mono, interval_sec));
    }
    if (opt.two_lines) {
        for (auto& l : lines)
            if (!l.empty()) model.lines.push_back(std::move(l));
    } else {
        // 单行合并：行间统一加 " | "
        std::vector<DisplaySegment> one;
        COLORREF base = opt.dark_text ? RGB(16, 16, 16) : RGB(255, 255, 255);
        for (auto& l : lines) {
            if (l.empty()) continue;
            if (!one.empty()) one.push_back({L" | ", base});
            for (auto& s : l) one.push_back(std::move(s));
        }
        if (!one.empty()) model.lines.push_back(std::move(one));
    }
    return model;
}

// 主窗口（趋势/速率/悬停口径）：与 BuildDetailCards 行序 key1/key2 一致
static void PrimaryWindowKeys(AccountType t, const char** k1, const char** k2) {
    switch (t) {
        case AccountType::Codex: *k1 = "codex_5h"; *k2 = "codex_7d"; break;
        case AccountType::Glm: *k1 = "glm_5h"; *k2 = "glm_week"; break;
        case AccountType::Antigravity: *k1 = "ag_5h"; *k2 = "ag_week"; break;
        default: *k1 = "kimi_rolling"; *k2 = "kimi_weekly"; break;
    }
}

std::vector<EmbedRowItem> BuildEmbedItems(const std::vector<AccountView>& accounts,
                                          const DisplayOptions& opt, int64_t now_unix,
                                          int64_t now_mono, int interval_sec) {
    // 两行语义：首段=别名前缀段，其余=值段（" · "压"·"、窗口标签去"余"）
    DisplayOptions o = opt;
    o.two_lines = true;
    std::vector<EmbedRowItem> out;
    COLORREF base = opt.dark_text ? RGB(16, 16, 16) : RGB(255, 255, 255);
    auto is_long_win = [](const QuotaWindow& w) {
        if (w.period_kind == PeriodKind::Weekly || w.period_kind == PeriodKind::Monthly) return true;
        if (w.duration_seconds >= 3LL * 86400) return true;
        const std::string& k = w.stable_key;
        return k.find("week") != std::string::npos || k.find("7d") != std::string::npos ||
               k.find("month") != std::string::npos;
    };
    auto short_win_label = [](const QuotaWindow& w) -> std::wstring {
        if (w.stable_key == "ag_5h") return L"Gemini 5h";
        if (w.stable_key == "ag_week") return L"Gemini 7d";
        if (w.stable_key == "ag_3p_5h") return L"Claude/GPT 5h";
        if (w.stable_key == "ag_3p_week") return L"Claude/GPT 7d";
        std::string lb = w.label;
        const char kYu[] = "\xE4\xBD\x99";
        if (lb.size() >= 3 && lb.compare(lb.size() - 3, 3, kYu) == 0) lb.resize(lb.size() - 3);
        if (lb.empty()) return L"周期";
        return Utf8ToWide(lb);
    };
    for (const auto& av : accounts) {
        if (!av.cfg || !av.snap) continue;
        const auto line = BuildAccountLine(av, o, now_mono, interval_sec);
        if (line.empty()) continue;
        EmbedRowItem it;
        it.name = Utf8ToWide(av.cfg->alias.empty() ? ProviderDefaultAlias(av.cfg->type)
                                                   : av.cfg->alias);
        it.name_color = opt.brand_color_names
                            ? ProviderOpsOf(av.cfg->type).brand_color
                            : base;
        it.type = av.cfg->type;
        for (size_t k = 1; k < line.size(); ++k) {
            DisplaySegment s2 = line[k];
            // 值行窗口分隔" · "压成"·"(段间已有 4DIP 间距):多账户并排时长行明显变短;
            // 浮窗模式空间充裕,保持" · "不动(用户拍板 2026-09-12)
            if (s2.text == L" · ") s2.text = L"·";
            if (!opt.embed_show_windows) {
                // 窗口标签关闭：纯标签段（"5h余 "/"月用 "/"已用 "）整段丢弃，合并段（"5h余 70%"）剥成"70%"
                if (s2.text == L"月用 " || s2.text == L"已用 ") continue;
                const size_t rp = s2.text.find(L"余 ");
                if (rp != std::wstring::npos) {
                    if (rp + 2 >= s2.text.size()) continue; // 纯标签段：丢弃
                    s2.text = s2.text.substr(rp + 2);
                }
            } else if (s2.text.size() >= 2 && s2.text.back() == L' ' &&
                       s2.text[s2.text.size() - 2] == L'余') {
                // 值行标签去"余"("5h余 "→"5h ")：名称行已表明账户，腾出宽度给数字
                s2.text = s2.text.substr(0, s2.text.size() - 2) + L" ";
            } else if (s2.text.size() >= 4) {
                // 合并段形态（label+pct 一段）："5h余 43%" / "周余 89%"
                size_t pos = s2.text.find(L"余 ");
                if (pos != std::wstring::npos && pos <= 2) {
                    s2.text = s2.text.substr(0, pos) + s2.text.substr(pos + 1); // 去"余"
                }
            }
            it.values.push_back(std::move(s2));
        }
        // 任务栏悬停重置倒计时 & 「即将重置」轻视觉判定（周窗 ≤24h / 5h 短窗 ≤30m）
        if (av.snap->status != FetchStatus::Unconfigured &&
            av.snap->status != FetchStatus::Paused) {
            std::vector<const QuotaWindow*> tip_wins;
            auto push_key = [&](const char* key) {
                if (!key) return;
                const std::string kp = std::string(key) + "_";
                for (const auto& w : av.snap->windows) {
                    if (w.availability != Availability::Known || w.remaining_percent < 0) continue;
                    if (w.stable_key == key || StartsWith(w.stable_key, kp)) {
                        tip_wins.push_back(&w);
                        return;
                    }
                }
            };
            const char *k1 = nullptr, *k2 = nullptr;
            PrimaryWindowKeys(av.cfg->type, &k1, &k2);
            push_key(k1);
            push_key(k2);
            if (av.cfg->type == AccountType::Antigravity) {
                push_key("ag_3p_5h");
                push_key("ag_3p_week");
            }
            if (tip_wins.empty()) {
                for (const auto& w : av.snap->windows) {
                    if (w.availability == Availability::Known && w.remaining_percent >= 0 &&
                        w.has_reset) {
                        tip_wins.push_back(&w);
                        if (tip_wins.size() >= 2) break;
                    }
                }
            }
            for (const QuotaWindow* pw : tip_wins) {
                const bool long_w = is_long_win(*pw);
                std::wstring row_s = short_win_label(*pw) + L" · ";
                if (pw->has_reset && now_unix > 0 && pw->reset_at_utc > now_unix) {
                    const int64_t left = pw->reset_at_utc - now_unix;
                    if (long_w && left <= 24LL * 3600) {
                        it.weekly_reset_soon = true;
                        it.reset_soon = true;
                    } else if (!long_w && left <= 30LL * 60) {
                        it.reset_soon = true;
                    }
                    row_s += Utf8ToWide(FormatRemainingZh(left, left <= 6LL * 3600)) + L"后重置";
                } else if (pw->has_reset && now_unix > 0 && pw->reset_at_utc <= now_unix) {
                    row_s += L"即将刷新";
                    it.reset_soon = true;
                } else {
                    row_s += L"满额未计时";
                }
                if (pw->remaining_percent == 0 && !pw->tiny_positive) {
                    row_s += L"（已耗尽）";
                } else if (pw->tiny_positive) {
                    row_s += L"（余 <1%）";
                } else {
                    row_s += L"（余 " + std::to_wstring(pw->remaining_percent) + L"%）";
                }
                if (!it.reset_tip.empty()) it.reset_tip += L"\n";
                it.reset_tip += row_s;
            }
            if (it.reset_soon) it.reset_badge = L"即将重置";
        }
        out.push_back(std::move(it));
    }
    return out;
}

const char* FetchStatusText(FetchStatus s) {
    switch (s) {
        case FetchStatus::Unconfigured: return "未配置";
        case FetchStatus::Fetching: return "查询中";
        case FetchStatus::Ok: return "正常";
        case FetchStatus::Offline: return "网络异常";
        case FetchStatus::ServerError: return "服务端异常";
        case FetchStatus::AuthError: return "凭证失效/权限不足";
        case FetchStatus::QueryRateLimited: return "查询受限";
        case FetchStatus::ProtocolError: return "接口不支持或已变化";
        case FetchStatus::RequestError: return "请求错误";
        case FetchStatus::Paused: return "已暂停";
    }
    return "未知";
}

const QuotaWindow* ProviderSnapshot::FindWindow(const std::string& key) const {
    for (const auto& w : windows) {
        if (w.stable_key == key) return &w;
    }
    return nullptr;
}

// ---------- 圆环模式条目 ----------
std::vector<RingItem> BuildRingItems(const std::vector<AccountView>& accounts,
                                     const DisplayOptions& opt, int64_t now_unix,
                                     int64_t now_mono, int interval_sec) {
    (void)now_unix;
    std::vector<RingItem> out;
    // 圆环是自包含小部件(overlay 垫深色圆盘),配色固定亮色系,不随壁纸文字色反转
    const COLORREF base = RGB(255, 255, 255);
    const COLORREF track = RGB(255, 255, 255);
    const COLORREF gray = RGB(150, 150, 150);
    auto pick = [&](bool low, bool empty) {
        if (!opt.low_quota_color) return RGB(255, 255, 255); // 变色关闭：环心/弧恒白
        if (empty) return RGB(255, 92, 92);
        if (low) return RGB(255, 176, 32);
        return RGB(255, 255, 255);
    };
    auto brand = [](AccountType t) { return ProviderOpsOf(t).brand_color; };

    // 百分比窗口账户:主窗口(5h)优先,其次 7d/周;状态语义与 BuildDisplayModel 对齐
    auto ring_percent = [&](const AccountView& av, const char* key1, const char* key2) {
        const ProviderSnapshot& s = *av.snap;
        const AccountConfig& a = *av.cfg;
        RingItem it;
        std::wstring alias = Utf8ToWide(a.alias.empty() ? ProviderDefaultAlias(a.type) : a.alias);
        it.badge = alias.empty() ? ProviderBadgeOf(a.type) : alias.front();
        it.type = a.type;
        it.accent = brand(a.type);
        it.value_color = base;
        it.track_color = track;
        const bool retain_unconf = ProviderOpsOf(a.type).local_hub && s.last_success_at_utc > 0;
        if (s.status == FetchStatus::Unconfigured && !retain_unconf) {
            it.unconfigured = true;
            it.accent = gray;
            it.center = L"—";
            return it;
        }
        if (s.status == FetchStatus::AuthError && s.last_success_at_utc == 0) {
            it.center = L"!";
            it.low = true;
            it.value_color = pick(true, false);
            return it;
        }
        if (s.last_success_at_utc == 0 && s.status == FetchStatus::Fetching) {
            it.center = L"…";
            return it;
        }
        const QuotaWindow* w = FindDisplayWindow(s, key1);
        if (!w) w = FindDisplayWindow(s, key2);
        if (!w) {
            if (s.status == FetchStatus::Unconfigured) {
                it.unconfigured = true;
                it.accent = gray;
                it.center = L"—";
            } else if (s.status == FetchStatus::AuthError) {
                it.center = L"!";
                it.low = true;
                it.value_color = pick(true, false);
            } else if (s.status == FetchStatus::Paused) {
                it.paused = true;
                it.center = L"—";
            } else {
                it.center = L"?";
            }
            return it;
        }
        it.center = PercentText(*w);
        it.arc_percent = w->tiny_positive ? 1 : std::max(0, (int)w->remaining_percent);
        it.low = LowPercent(*w, EffectiveLowPct(a, opt.low_percent_threshold));
        it.empty = w->remaining_percent == 0 && !w->tiny_positive;
        it.value_color = pick(it.low, it.empty);
        it.stale = IsWindowStale(*w, s, interval_sec, now_mono);
        if (s.status == FetchStatus::AuthError) {
            it.low = true; // 有旧值但凭证失效:琥珀提示
            it.value_color = pick(true, false);
        }
        if (s.status == FetchStatus::Paused) it.paused = true;
        return it;
    };

    for (const auto& av : accounts) {
        if (!av.cfg || !av.snap) continue;
        switch (av.cfg->type) {
            case AccountType::Kimi:
                out.push_back(ring_percent(av, "kimi_rolling", "kimi_weekly"));
                break;
            case AccountType::Codex:
                out.push_back(ring_percent(av, "codex_5h", "codex_7d"));
                break;
            case AccountType::Glm:
                out.push_back(ring_percent(av, "glm_5h", "glm_week"));
                break;
            case AccountType::Antigravity:
                out.push_back(ring_percent(av, "ag_5h", "ag_week"));
                break;
            case AccountType::Deepseek: {
                const ProviderSnapshot& s = *av.snap;
                const AccountConfig& a = *av.cfg;
                RingItem it;
                std::wstring alias =
                    Utf8ToWide(a.alias.empty() ? ProviderDefaultAlias(a.type) : a.alias);
                it.badge = alias.empty() ? ProviderBadgeOf(a.type) : alias.front();
                it.type = a.type;
                it.accent = brand(a.type);
                it.value_color = base;
                it.track_color = track;
                if (s.status == FetchStatus::Unconfigured) {
                    it.unconfigured = true;
                    it.accent = gray;
                    it.center = L"—";
                } else if (s.status == FetchStatus::AuthError &&
                           s.last_success_at_utc == 0) {
                    it.center = L"!";
                    it.low = true;
                    it.value_color = pick(true, false);
                } else if (s.last_success_at_utc == 0 &&
                           s.status == FetchStatus::Fetching) {
                    it.center = L"…";
                } else {
                    const MoneyBalance* primary = PrimaryBalance(s.balances);
                    if (!primary) {
                        if (s.status == FetchStatus::Paused) {
                            it.paused = true;
                            it.center = L"—";
                        } else {
                            it.center = L"?";
                        }
                    } else {
                        Decimal d = ParseDecimal(primary->total_raw);
                        std::wstring money = Utf8ToWide(FormatMoney(d, primary->currency));
                        if (money.size() > 5) {
                            // 环内空间有限:整数位表达("¥23"),精确值看详情/提示
                            std::wstring sym;
                            for (wchar_t ch : money) {
                                if (ch >= L'0' && ch <= L'9') break;
                                sym += ch;
                            }
                            money = sym + Utf8ToWide(DecimalToString(Rescale(d, 0), 0));
                        }
                        it.center = money;
                        it.full_ring = true; // 金额无比例语义:满环只表达状态色
                        Decimal zero{};
                        zero.valid = true;
                        const double eff_cny = EffectiveLowCny(a, opt.low_money_cny);
                        if (eff_cny >= 0.0) { // 逐账户/全局低额判定
                            char thr_buf[32];
                            sprintf_s(thr_buf, "%.2f", eff_cny);
                            Decimal thr = ParseDecimal(thr_buf);
                            it.low = primary->has_total && CompareDecimal(d, thr) <= 0 &&
                                     CompareDecimal(d, zero) > 0;
                        }
                        it.empty = primary->has_total && CompareDecimal(d, zero) <= 0;
                        it.value_color = pick(it.low, it.empty);
                        it.stale = IsBalanceStale(*primary, s, interval_sec, now_mono);
                        if (s.status == FetchStatus::AuthError) {
                            it.low = true;
                            it.value_color = pick(true, false);
                        }
                        if (s.status == FetchStatus::Paused) it.paused = true;
                    }
                }
                out.push_back(std::move(it));
                break;
            }
            case AccountType::OpenRouter: {
                const ProviderSnapshot& s = *av.snap;
                const AccountConfig& a = *av.cfg;
                RingItem it;
                std::wstring alias =
                    Utf8ToWide(a.alias.empty() ? ProviderDefaultAlias(a.type) : a.alias);
                it.badge = alias.empty() ? ProviderBadgeOf(a.type) : alias.front();
                it.type = a.type;
                it.accent = brand(a.type);
                it.value_color = base;
                it.track_color = track;
                if (s.status == FetchStatus::Unconfigured) {
                    it.unconfigured = true;
                    it.accent = gray;
                    it.center = L"—";
                } else if (s.status == FetchStatus::AuthError && s.last_success_at_utc == 0) {
                    it.center = L"!";
                    it.low = true;
                    it.value_color = pick(true, false);
                } else if (s.last_success_at_utc == 0 && s.status == FetchStatus::Fetching) {
                    it.center = L"…";
                } else {
                    const MoneyBalance* primary = PrimaryBalance(s.balances);
                    if (!primary) {
                        if (s.status == FetchStatus::Paused) {
                            it.paused = true;
                            it.center = L"—";
                        } else {
                            it.center = L"?";
                        }
                    } else {
                        Decimal d = ParseDecimal(primary->total_raw);
                        std::wstring money = Utf8ToWide(FormatMoney(d, primary->currency));
                        if (money.size() > 5) {
                            std::wstring sym;
                            for (wchar_t ch : money) {
                                if ((ch >= L'0' && ch <= L'9') || ch == L'-') break;
                                sym += ch;
                            }
                            money = sym + Utf8ToWide(DecimalToString(Rescale(d, 0), 0));
                        }
                        it.center = money;
                        if (primary->kind == "spend") {
                            it.full_ring = true;
                        } else {
                            const QuotaWindow* bw = s.FindWindow("or_budget");
                            if (primary->kind == "budget" && bw &&
                                bw->availability == Availability::Known &&
                                bw->remaining_percent >= 0) {
                                it.arc_percent =
                                    bw->tiny_positive ? 1 : std::max(0, (int)bw->remaining_percent);
                                it.full_ring = false;
                            } else {
                                it.full_ring = true;
                            }
                            Decimal zero{};
                            zero.valid = true;
                            const double eff = EffectiveLowCny(a, opt.low_money_cny);
                            if (eff >= 0.0) {
                                char thr_buf[32];
                                sprintf_s(thr_buf, "%.2f", eff);
                                Decimal thr = ParseDecimal(thr_buf);
                                it.low = primary->has_total && CompareDecimal(d, thr) <= 0 &&
                                         CompareDecimal(d, zero) > 0;
                            }
                            it.empty = primary->has_total && CompareDecimal(d, zero) <= 0;
                        }
                        it.value_color = pick(it.low, it.empty);
                        it.stale = IsBalanceStale(*primary, s, interval_sec, now_mono);
                        if (s.status == FetchStatus::AuthError) {
                            it.low = true;
                            it.value_color = pick(true, false);
                        }
                        if (s.status == FetchStatus::Paused) it.paused = true;
                    }
                }
                out.push_back(std::move(it));
                break;
            }
        }
    }
    return out;
}

// ---------- 用量历史采样/速率常量与卡片趋势填充（A 迭代 2026-09-15） ----------
namespace {
// 保留 30 天；每序列样本封顶（防磁盘/内存膨胀；到达封顶后丢最旧）
constexpr int64_t kHistRetentionSec = 30LL * 24 * 3600;
constexpr size_t kHistMaxSamples = 2000;
// 去重：与尾样本同值且间隔 <10 分钟不重复记录（同速率下 history.json 不随查询频率膨胀）
constexpr int64_t kHistDedupSec = 10 * 60;

// 十进制 → double（仅趋势绘图/速率拟合；金额业务口径仍走 Decimal）
double DecimalToDouble(const Decimal& d) {
    if (!d.valid) return 0.0;
    double v = (double)d.unit;
    for (int32_t i = 0; i < d.scale; ++i) v /= 10.0;
    return d.neg ? -v : v;
}

// 有符号十进制减法（a - b；任一 invalid → invalid）
Decimal SubSignedDecimal(const Decimal& a, const Decimal& b) {
    if (!a.valid || !b.valid) return Decimal{};
    int32_t s = MaxScale(a, b);
    Decimal x = Rescale(a, s), y = Rescale(b, s);
    int64_t xv = x.neg ? -x.unit : x.unit;
    int64_t yv = y.neg ? -y.unit : y.unit;
    int64_t dv = xv - yv;
    Decimal r;
    r.scale = s;
    r.neg = dv < 0;
    r.unit = dv < 0 ? -dv : dv;
    r.valid = true;
    return r;
}

// 非负十进制加法（消耗/充值累加用；任一 invalid → invalid）
Decimal AddNonNegDecimal(const Decimal& a, const Decimal& b) {
    if (!a.valid || !b.valid) return Decimal{};
    int32_t s = MaxScale(a, b);
    Decimal x = Rescale(a, s), y = Rescale(b, s);
    Decimal r;
    r.scale = s;
    r.neg = false;
    r.unit = x.unit + y.unit;
    r.valid = true;
    return r;
}

// 非负十进制减法（今日消耗用；任一 invalid → invalid）
Decimal SubNonNegDecimal(const Decimal& a, const Decimal& b) {
    return SubSignedDecimal(a, b);
}

// 卡片趋势带填充（BuildDetailCards 末段调用；hist 为空 = 功能关闭态全空）
void FillCardTrend(DetailCard& c, const AccountConfig& a, int64_t now_unix,
                   const UsageHistory* hist) {
    if (!hist) return;
    const AccountHistory* h = hist->Find(a.id);
    if (!h) return;
    // 选取序列：百分比账户按主窗口 key（找不到退回任意 ≥2 样本序列）；金额账户用余额
    const WindowHistory* wh = nullptr;
    if (!ProviderIsMoneyAccount(a.type)) {
        const char *k1 = nullptr, *k2 = nullptr;
        PrimaryWindowKeys(a.type, &k1, &k2);
        auto match = [&](const WindowHistory& w, const char* key) {
            return w.stable_key == key || StartsWith(w.stable_key, std::string(key) + "_");
        };
        for (const auto& w : h->windows)
            if (match(w, k1)) { wh = &w; break; }
        if (!wh)
            for (const auto& w : h->windows)
                if (match(w, k2)) { wh = &w; break; }
        if (!wh) {
            for (const auto& w : h->windows)
                if (w.samples.size() >= 2) { wh = &w; break; }
        }
    }
    const std::vector<UsageSample>* pct_series = wh ? &wh->samples : nullptr;
    const std::vector<BalanceSample>* bal_series =
        (ProviderIsMoneyAccount(a.type) && h->balance.samples.size() >= 2)
            ? &h->balance.samples
            : nullptr;
    if (!pct_series && !bal_series) return;

    // spark：最近 ≤48 个样本
    auto take_tail = [&](size_t n) { return n > 48 ? n - 48 : 0; };
    auto span_text = [](const std::vector<UsageSample>& s, size_t from) {
        if (s.empty()) return std::wstring();
        int64_t span = s.back().t_utc - s[from].t_utc;
        if (span < 60) span = 60;
        return L"近 " + Utf8ToWide(FormatRemainingZh(span, span <= 6LL * 3600));
    };
    if (pct_series && pct_series->size() >= 2) {
        c.has_trend = true;
        c.trend_is_percent = true;
        size_t from = take_tail(pct_series->size());
        for (size_t i = from; i < pct_series->size(); ++i)
            c.spark.push_back((double)pct_series->at(i).pct);
        c.trend_span = span_text(*pct_series, from);
        // ETA：有效且 ≤24h 才可操作（更长的估计噪声大于信息）
        DepletionEstimate e = EstimateDepletion(*pct_series, now_unix);
        const double pct_now = c.spark.back();
        if (e.valid && e.eta_seconds > 0 && e.eta_seconds <= 24LL * 3600 && pct_now > 0.5) {
            const bool minute_prec = e.eta_seconds <= 6LL * 3600;
            c.eta_text = L"按当前速率 " +
                         Utf8ToWide(FormatRemainingZh(e.eta_seconds, minute_prec)) +
                         L"后用尽";
        }
    } else if (bal_series) {
        c.has_trend = true;
        c.trend_is_percent = false;
        size_t from = take_tail(bal_series->size());
        for (size_t i = from; i < bal_series->size(); ++i)
            c.spark.push_back(DecimalToDouble(ParseDecimal(bal_series->at(i).total_raw)));
        // 金额序列的时间跨度（与百分比序列同口径的展示说明）
        {
            std::vector<UsageSample> proxy;
            proxy.reserve(bal_series->size());
            for (size_t i = from; i < bal_series->size(); ++i)
                proxy.push_back({bal_series->at(i).t_utc, 0});
            c.trend_span = span_text(proxy, 0);
        }
        if (c.spend_text.empty()) {
            std::string spend;
            if (TodaySpend(h->balance, now_unix, spend)) {
                Decimal d = ParseDecimal(spend);
                c.spend_text = L"今日消耗 " + Utf8ToWide(FormatMoney(d, h->balance.currency));
            }
        }
    }
}

// 续航赛跑结论填充（P0.1：结合主窗口实时余量、重置倒计时与历史消耗速率）
void FillCardRunway(DetailCard& c, const AccountConfig& a, const ProviderSnapshot& s,
                    int64_t now_unix, const UsageHistory* hist) {
    if (ProviderIsMoneyAccount(a.type) || s.status == FetchStatus::Unconfigured) return;
    const char *k1 = nullptr, *k2 = nullptr;
    PrimaryWindowKeys(a.type, &k1, &k2);
    auto find_win = [&](const char* key) -> const QuotaWindow* {
        if (!key) return nullptr;
        const std::string kp = std::string(key) + "_";
        for (const auto& w : s.windows) {
            if (w.availability != Availability::Known || w.remaining_percent < 0) continue;
            if (w.stable_key == key || StartsWith(w.stable_key, kp)) return &w;
        }
        return nullptr;
    };
    auto eval_win = [&](const QuotaWindow* pw) -> RunwayStatus {
        if (!pw) return {};
        int64_t dur = pw->duration_seconds;
        if (dur <= 0) {
            if (pw->stable_key == "codex_5h" || pw->stable_key == "glm_5h" ||
                pw->stable_key == "ag_5h" || StartsWith(pw->stable_key, "kimi_rolling")) {
                dur = 5LL * 3600;
            } else if (pw->stable_key == "codex_7d" || pw->stable_key == "glm_week" ||
                       pw->stable_key == "ag_week" || pw->stable_key == "kimi_weekly") {
                dur = 7LL * 86400;
            }
        }
        int64_t reset_left = (pw->has_reset && pw->reset_at_utc > now_unix)
                                 ? (pw->reset_at_utc - now_unix)
                                 : 0;
        DepletionEstimate est;
        // 速率拟合只用本窗口起点（下次重置 - 时长）之后的样本，不跨重置点
        const int64_t since_utc = (reset_left > 0 && dur > 0) ? (pw->reset_at_utc - dur) : 0;
        if (hist) {
            if (const AccountHistory* h = hist->Find(a.id)) {
                for (const auto& wh : h->windows) {
                    if (wh.stable_key == pw->stable_key && wh.samples.size() >= 3) {
                        est = EstimateDepletion(wh.samples, now_unix, since_utc);
                        break;
                    }
                }
            }
        }
        return ComputeRunwayVerdict(pw->remaining_percent, pw->tiny_positive, dur, reset_left,
                                    est);
    };

    const QuotaWindow* w1 = find_win(k1);
    const QuotaWindow* w2 = find_win(k2);
    RunwayStatus rw = eval_win(w1);
    // 两个窗口都评估，取更危急的一个：周窗口撑不到重置，比 5h 窗口刚重置值得提醒。
    // 5h 窗口满额未动时部分平台（如 GLM / Antigravity）不返回 resetTime、无结论，
    // 这一步同时完成了「回退用 7d 窗口评估续航赛跑条」。
    if (w2) {
        RunwayStatus rw2 = eval_win(w2);
        if (RunwayUrgency(rw2.verdict) > RunwayUrgency(rw.verdict)) rw = std::move(rw2);
    }
    // 两窗均未动（100% 且均无 resetTime）：给出满额可用状态，保持视觉一致
    if (rw.verdict == RunwayVerdict::None) {
        const QuotaWindow* pw = w1 ? w1 : w2;
        if (pw && pw->remaining_percent == 100 && !pw->tiny_positive) {
            rw.verdict = RunwayVerdict::PaceHealthy;
            rw.remaining_pct = 100.0f;
            rw.time_left_pct = -1.0f;
            rw.tone = DetailTone::Ok;
            rw.summary = L"满额可用";
        }
    }
    c.runway = std::move(rw);
}
} // namespace

// ---------- 详情仪表盘卡片 ----------
// 与常驻显示同口径（状态/旧数据/低额语义一致），输出结构化卡片：
// 关键数字独立成行、错误信息变成可行动的引导。每账户一张卡，标题=别名。
std::vector<DetailCard> BuildDetailCards(const std::vector<AccountView>& accounts,
                                         int64_t now_unix, int interval_sec,
                                         const UsageHistory* hist) {
    std::vector<DetailCard> out;
    const int64_t now_mono = NowMono();
    // 详情卡固定口径（DisplayOptions 默认值）：低额 20% / 低余额 ¥5
    constexpr int kLowPct = 20;
    constexpr double kLowCny = 5.0;

    auto status_tone = [](FetchStatus s) {
        switch (s) {
            case FetchStatus::Ok: return DetailTone::Ok;
            case FetchStatus::Fetching: return DetailTone::Info;
            case FetchStatus::Offline:
            case FetchStatus::ServerError:
            case FetchStatus::QueryRateLimited: return DetailTone::Warn;
            case FetchStatus::AuthError:
            case FetchStatus::ProtocolError:
            case FetchStatus::RequestError: return DetailTone::Bad;
            case FetchStatus::Unconfigured:
            case FetchStatus::Paused: return DetailTone::Muted;
        }
        return DetailTone::Muted;
    };
    auto chip_text = [](FetchStatus s) {
        std::wstring t = Utf8ToWide(FetchStatusText(s));
        if (s == FetchStatus::Fetching) t += L"…"; // 加载中文案以省略号收尾
        return t;
    };
    // 卡片带内空间有限：年份省略（"2026-09-14 01:58" → "09-14 01:58"）
    auto short_local = [](int64_t t) {
        std::wstring f = Utf8ToWide(FormatLocalShort(t)); // "YYYY-MM-DD HH:MM"
        return f.size() > 5 ? f.substr(5) : f;
    };
    auto last_update_text = [&short_local](const ProviderSnapshot& s) {
        if (s.last_success_at_utc > 0) return L"最后成功 " + short_local(s.last_success_at_utc);
        if (s.last_attempt_at_utc > 0)
            return L"最后尝试 " + short_local(s.last_attempt_at_utc) + L"（未成功）";
        return std::wstring();
    };
    auto reset_short = [now_unix](const QuotaWindow& w) {
        if (!w.has_reset || w.reset_at_utc <= 0) return std::wstring(L"到期未知");
        const int64_t left = w.reset_at_utc - now_unix;
        if (left <= 0) return std::wstring(L"已到期");
        const bool minute_prec = w.duration_seconds > 0 && w.duration_seconds <= 86400;
        return L"还有 " + Utf8ToWide(FormatRemainingZh(left, minute_prec));
    };
    // 百分比/次数窗口行：剩余比例决定环与语义色；旧数据附加标注
    auto push_window_row = [&](DetailCard& c, const QuotaWindow& w,
                               const ProviderSnapshot& s) {
        if (c.rows.size() >= 3) return;
        DetailWindowRow r;
        std::wstring label = Utf8ToWide(w.label);
        if (!label.empty() && label.back() == L'余') label.pop_back(); // "5h余"→"5h"
        if (label.empty()) label = L"窗口";
        r.label = label;
        if (w.availability == Availability::Invalid) {
            r.value_text = L"数据异常";
            r.tone = DetailTone::Bad;
        } else if (w.remaining_percent < 0) {
            r.value_text = L"未知";
            r.tone = DetailTone::Muted;
        } else {
            const bool empty = w.remaining_percent == 0 && !w.tiny_positive;
            const bool low = LowPercent(w, kLowPct);
            r.tone = empty ? DetailTone::Bad : (low ? DetailTone::Warn : DetailTone::Neutral);
            if (w.stable_key == "glm_month" && w.has_remaining) {
                char buf[40];
                sprintf_s(buf, "%.0f 次", w.remaining);
                r.value_text = Utf8ToWide(buf);
            } else {
                r.value_text = PercentText(w);
            }
            r.ring_percent = w.tiny_positive ? 1.0f : (float)w.remaining_percent;
        }
        r.reset_text = reset_short(w);
        if (w.has_reset && w.reset_at_utc > now_unix) {
            r.reset_left_sec = w.reset_at_utc - now_unix;
            int64_t dur = w.duration_seconds;
            if (dur <= 0) {
                if (w.stable_key == "codex_5h" || w.stable_key == "glm_5h" ||
                    w.stable_key == "ag_5h" || StartsWith(w.stable_key, "kimi_rolling")) {
                    dur = 5LL * 3600;
                } else if (w.stable_key == "codex_7d" || w.stable_key == "glm_week" ||
                           w.stable_key == "ag_week" || w.stable_key == "kimi_weekly") {
                    dur = 7LL * 86400;
                }
            }
            if (dur > 0) {
                const float tp = 100.0f * (float)r.reset_left_sec / (float)dur;
                r.time_left_pct = std::clamp(tp, 0.0f, 100.0f);
            }
        }
        if (IsWindowStale(w, s, interval_sec, now_mono)) r.reset_text += L" · 旧数据";
        if (s.status == FetchStatus::AuthError && r.tone == DetailTone::Neutral)
            r.tone = DetailTone::Warn; // 有旧值但凭证失效：琥珀提示（与圆环同语义）
        c.rows.push_back(std::move(r));
    };
    // 窗口行顺序与常驻显示一致：主窗口(5h/rolling)第一、周期窗第二、其余保持原序。
    // max_rank:取到第几优先级（默认 3 = 含"其余"）;antigravity 只取主池两窗,其余池进注解
    auto push_ordered_rows = [&](DetailCard& c, const ProviderSnapshot& s, const char* key1,
                                 const char* key2, int max_rank = 3) {
        const std::string k1 = key1, k1p = std::string(key1) + "_", k2 = key2;
        auto rank = [&](const QuotaWindow& w) {
            if (w.stable_key == k1 || StartsWith(w.stable_key, k1p)) return 0;
            if (w.stable_key == k2) return 1;
            return 2;
        };
        for (int r = 0; r < max_rank && r < 3 && c.rows.size() < 3; ++r) {
            for (const auto& w : s.windows) {
                if (rank(w) != r) continue;
                push_window_row(c, w, s);
            }
        }
    };
    auto type_subtitle = [](AccountType t) -> std::wstring {
        return ProviderOpsOf(t).subtitle; // 副题文案收敛在 providers 分派表（单点）
    };
    auto begin_card = [&](const AccountConfig& a) {
        DetailCard c;
        const ProviderOps& ops = ProviderOpsOf(a.type);
        c.badge = ops.badge;
        c.accent = ops.brand_color;
        c.title = Utf8ToWide(a.alias.empty() ? ProviderDefaultAlias(a.type) : a.alias);
        c.subtitle = type_subtitle(a.type);
        c.account_id = a.id;
        c.scope = a.Scope();
        c.uses_api_key = ProviderUsesApiKey(a.type);
        c.console_url = ProviderConsoleUrl(a.type);
        return c;
    };
    auto fill_status = [&](DetailCard& c, const ProviderSnapshot& s) {
        c.status_text = chip_text(s.status);
        c.status_tone = status_tone(s.status);
        c.dimmed = s.status == FetchStatus::Paused;
    };

    for (const auto& av : accounts) {
        if (!av.cfg || !av.snap) continue;
        const AccountConfig& a = *av.cfg;
        const ProviderSnapshot& s = *av.snap;
        DetailCard c = begin_card(a);

        switch (a.type) {
            case AccountType::Kimi: {
                if (s.status == FetchStatus::Unconfigured) {
                    c.unconfigured = true;
                    c.status_text = L"未配置";
                    c.note = L"填写 Kimi Code API Key 后显示周期额度（仅 Code 额度，非会员全部）。";
                } else {
                    fill_status(c, s);
                    push_ordered_rows(c, s, "kimi_rolling", "kimi_weekly");
                    if (!s.error_text.empty()) c.note = Utf8ToWide(s.error_text);
                    else if (s.status == FetchStatus::AuthError)
                        c.note = L"凭证失效：展开「设置」更新 Key 后恢复查询。";
                    else if (s.status == FetchStatus::QueryRateLimited &&
                             s.next_allowed_mono > 0) {
                        int64_t wait = s.next_allowed_mono - now_mono;
                        if (wait > 0)
                            c.note = L"下次允许查询：" + std::to_wstring((wait + 999) / 1000) +
                                     L" 秒后";
                    } else {
                        c.note = L"会员月额度：未获取（仅显示 Code 周期额度）。";
                    }
                }
                break;
            }
            case AccountType::Codex: {
                if (s.status == FetchStatus::Unconfigured) {
                    c.unconfigured = true;
                    c.status_text = L"未配置";
                    c.note = L"先用 Codex CLI 登录（生成 ~/.codex/auth.json），本工具只读令牌。";
                } else {
                    fill_status(c, s);
                    push_ordered_rows(c, s, "codex_5h", "codex_7d");
                    if (!s.error_text.empty()) c.note = Utf8ToWide(s.error_text);
                    else if (s.status == FetchStatus::AuthError)
                        c.note = L"令牌过期：运行 Codex CLI 刷新后重试。";
                    else c.note = L"仅百分比口径（官方端点不返回绝对额度数）。";
                }
                break;
            }
            case AccountType::Deepseek: {
                if (s.status == FetchStatus::Unconfigured) {
                    c.unconfigured = true;
                    c.status_text = L"未配置";
                    c.note = L"填写 DeepSeek API Key 后显示账户余额。";
                } else {
                    fill_status(c, s);
                    const MoneyBalance* primary = PrimaryBalance(s.balances);
                    for (const auto& b : s.balances) {
                        if (c.rows.size() >= 3) break;
                        DetailWindowRow r;
                        r.label = Utf8ToWide(b.currency);
                        Decimal d = ParseDecimal(b.total_raw);
                        r.value_text = Utf8ToWide(FormatMoney(d, b.currency));
                        if (b.currency == "CNY" && b.has_total) {
                            Decimal zero{};
                            zero.valid = true;
                            const double eff_cny = EffectiveLowCny(a, kLowCny);
                            const bool empty = CompareDecimal(d, zero) <= 0;
                            bool low = false;
                            if (!empty && eff_cny >= 0.0) {
                                char thr_buf[32];
                                sprintf_s(thr_buf, "%.2f", eff_cny);
                                Decimal thr = ParseDecimal(thr_buf);
                                low = CompareDecimal(d, thr) <= 0;
                            }
                            r.tone = empty ? DetailTone::Bad : (low ? DetailTone::Warn
                                                                    : DetailTone::Neutral);
                        }
                        c.rows.push_back(std::move(r));
                    }
                    std::vector<std::wstring> note_parts;
                    if (s.status == FetchStatus::AuthError) {
                        note_parts.push_back(L"凭证失效：展开「设置」更新 Key 后恢复查询。");
                    }
                    if (primary && IsBalanceStale(*primary, s, interval_sec, now_mono))
                        note_parts.push_back(L"余额数据可能已过期");
                    for (const auto& b : s.balances) {
                        if ((b.has_granted || b.has_topped) && b.currency == "CNY") {
                            note_parts.push_back(L"总额已含赠金/充值拆分，不重复相加");
                            // P0.2 次级条提权：将赠金/充值拆账展示在卡片表层
                            std::wstring split;
                            if (b.has_granted && !b.granted_raw.empty()) {
                                Decimal gd = ParseDecimal(b.granted_raw);
                                if (gd.valid)
                                    split += L"赠金 " + Utf8ToWide(FormatMoney(gd, b.currency));
                            }
                            if (b.has_topped && !b.topped_raw.empty()) {
                                Decimal td = ParseDecimal(b.topped_raw);
                                if (td.valid) {
                                    if (!split.empty()) split += L" · ";
                                    split += L"充值 " + Utf8ToWide(FormatMoney(td, b.currency));
                                }
                            }
                            if (!split.empty()) {
                                c.sub_pools.push_back(
                                    {L"余额构成", std::move(split), DetailTone::Neutral, -1.0f});
                            }
                            break;
                        }
                    }
                    for (const auto& b : s.balances) {
                        if (b.is_available.has_value() && !*b.is_available) {
                            note_parts.push_back(L"当前不可调用");
                            break;
                        }
                    }
                    for (size_t i = 0; i < note_parts.size(); ++i) {
                        if (i) c.note += L"；";
                        c.note += note_parts[i];
                    }
                    if (!s.error_text.empty()) c.note = Utf8ToWide(s.error_text);
                }
                break;
            }
            case AccountType::Glm: {
                if (s.status == FetchStatus::Unconfigured) {
                    c.unconfigured = true;
                    c.status_text = L"未配置";
                    c.note = L"填写智谱 GLM API Key（bigmodel.cn）后显示 5h/周额度与月 MCP 次数。";
                } else {
                    fill_status(c, s);
                    push_ordered_rows(c, s, "glm_5h", "glm_week");
                    // P0.2：月度 MCP 次数提权为卡片表层次级条（主数值区 2 格仅画 5h/周）
                    if (const QuotaWindow* mw = s.FindWindow("glm_month")) {
                        if (mw->availability == Availability::Known && mw->has_remaining) {
                            char buf[48];
                            sprintf_s(buf, "剩余 %.0f 次", mw->remaining);
                            DetailTone mt = DetailTone::Neutral;
                            float mp = mw->remaining_percent >= 0
                                           ? (mw->tiny_positive ? 1.0f : (float)mw->remaining_percent)
                                           : -1.0f;
                            if (mw->remaining_percent == 0 && !mw->tiny_positive)
                                mt = DetailTone::Bad;
                            else if (LowPercent(*mw, kLowPct))
                                mt = DetailTone::Warn;
                            else if (mp >= 0)
                                mt = DetailTone::Ok;
                            c.sub_pools.push_back({L"月度 MCP", Utf8ToWide(buf), mt, mp});
                        }
                    }
                    if (!s.error_text.empty()) c.note = Utf8ToWide(s.error_text);
                    else if (s.status == FetchStatus::AuthError)
                        c.note = L"凭证失效：展开「设置」更新 Key 后恢复查询。";
                    else c.note = L"月余为 MCP 调用次数，不计入常驻显示。";
                }
                break;
            }
            case AccountType::Antigravity: {
                // 「未配置」= hub 未运行（无 Key 可填）：从未连通过给启动引导；有上次缓存时
                // 保留主池/次级池数值与重置倒计时，状态标「未运行」（柔和态，不误报网络异常）
                if (s.status == FetchStatus::Unconfigured &&
                    (s.last_success_at_utc == 0 || s.windows.empty())) {
                    c.unconfigured = true;
                    c.status_text = L"未运行";
                    // 行动在前:数值区提示只有一行宽,chip 已说明状态,重复的前缀会把可操作信息挤到省略号后
                    c.note = L"启动 Antigravity 并登录后自动连接"
                             L"（免填 Key，经本机 hub 只读查询）。";
                } else {
                    fill_status(c, s);
                    if (s.status == FetchStatus::Unconfigured) {
                        c.status_text = L"未运行";
                        c.status_tone = DetailTone::Muted;
                    }
                    push_ordered_rows(c, s, "ag_5h", "ag_week", 2); // 数值区只放 Gemini 池两窗
                    std::vector<std::wstring> notes;
                    if (s.status == FetchStatus::Unconfigured) {
                        notes.push_back(
                            L"Antigravity 未运行，当前显示上次缓存；启动后自动恢复实时刷新");
                    } else if (!s.error_text.empty()) {
                        notes.push_back(Utf8ToWide(s.error_text));
                    } else if (s.status == FetchStatus::AuthError) {
                        notes.push_back(L"连接已失效：Antigravity 重启后约一分钟内自动重连。");
                    }
                    // Claude&GPT 模型池额度独立：P0.2 提权为卡片主视图次级条，同时保留 ⓘ 注解
                    const QuotaWindow* p5 = s.FindWindow("ag_3p_5h");
                    const QuotaWindow* pw = s.FindWindow("ag_3p_week");
                    if (p5 || pw) {
                        std::wstring pool = L"Claude/GPT 池：";
                        std::wstring sum;
                        std::wstring note_sum;
                        int min_p = 101;
                        bool any_empty = false;
                        if (p5) {
                            const std::wstring s5 = L"5h " + PercentText(*p5);
                            sum += s5;
                            note_sum += s5;
                            if (p5->remaining_percent >= 0) {
                                min_p = std::min(min_p, (int)p5->remaining_percent);
                                if (p5->remaining_percent == 0 && !p5->tiny_positive)
                                    any_empty = true;
                            }
                        }
                        if (p5 && pw) {
                            sum += L" · ";
                            note_sum += L" · ";
                        }
                        if (pw) {
                            const std::wstring pw_pct = PercentText(*pw);
                            sum += L"7d " + pw_pct;
                            note_sum += L"周 " + pw_pct;
                            if (pw->remaining_percent >= 0) {
                                min_p = std::min(min_p, (int)pw->remaining_percent);
                                if (pw->remaining_percent == 0 && !pw->tiny_positive)
                                    any_empty = true;
                            }
                        }
                        pool += note_sum;
                        notes.push_back(std::move(pool));
                        DetailTone pt = any_empty ? DetailTone::Bad
                                                  : (min_p <= kLowPct ? DetailTone::Warn
                                                                      : DetailTone::Ok);
                        c.sub_pools.push_back(
                            {L"Claude / GPT", std::move(sum), pt,
                             min_p <= 100 ? (float)min_p : -1.0f});
                    }
                    // 契约外的新池（argon-*/carbon-* 等未映射桶）同样进次级条与注解,不静默丢弃
                    std::wstring others;
                    for (const auto& w : s.windows) {
                        if (!StartsWith(w.stable_key, "ag_other_")) continue;
                        if (!others.empty()) others += L" · ";
                        others += Utf8ToWide(w.label) + L" " + PercentText(w);
                    }
                    if (!others.empty()) {
                        notes.push_back(L"其它池：" + others);
                        c.sub_pools.push_back(
                            {L"其它池", std::move(others), DetailTone::Neutral, -1.0f});
                    }
                    notes.push_back(L"仅百分比口径（hub 不返回绝对额度）。");
                    for (size_t i = 0; i < notes.size(); ++i) {
                        if (i) c.note += L"；";
                        c.note += notes[i];
                    }
                }
                break;
            }
            case AccountType::OpenRouter: {
                if (s.status == FetchStatus::Unconfigured) {
                    c.unconfigured = true;
                    c.status_text = L"未配置";
                    c.note = L"填写 OpenRouter API Key（Management Key 查账户余额，普通 Key 查限额与用量）。";
                } else {
                    fill_status(c, s);
                    const MoneyBalance* primary = PrimaryBalance(s.balances);
                    std::vector<std::wstring> note_parts;
                    if (s.status == FetchStatus::AuthError) {
                        note_parts.push_back(L"凭证失效：在右侧检查器更新 Key 后恢复查询。");
                    }
                    if (primary) {
                        DetailWindowRow r;
                        r.label = Utf8ToWide(primary->currency.empty() ? "USD" : primary->currency);
                        Decimal d = ParseDecimal(primary->total_raw);
                        r.value_text = Utf8ToWide(FormatMoney(d, primary->currency));
                        if (primary->kind == "spend") {
                            r.reset_text = !primary->spend_monthly_raw.empty() ? L"本月已用"
                                                                               : L"累计已用";
                            r.tone = DetailTone::Neutral;
                        } else {
                            r.reset_text = primary->kind == "budget" ? L"剩余预算" : L"可用余额";
                            if (primary->has_total) {
                                Decimal zero{};
                                zero.valid = true;
                                const double eff = EffectiveLowCny(a, kLowCny);
                                const bool empty = CompareDecimal(d, zero) <= 0;
                                bool low = false;
                                if (!empty && eff >= 0.0) {
                                    char thr_buf[32];
                                    sprintf_s(thr_buf, "%.2f", eff);
                                    Decimal thr = ParseDecimal(thr_buf);
                                    low = CompareDecimal(d, thr) <= 0;
                                }
                                r.tone = empty ? DetailTone::Bad
                                               : (low ? DetailTone::Warn : DetailTone::Neutral);
                            }
                        }
                        c.rows.push_back(std::move(r));

                        if (!primary->spend_daily_raw.empty()) {
                            Decimal dd = ParseDecimal(primary->spend_daily_raw);
                            if (dd.valid) {
                                c.spend_text =
                                    L"今日消耗 " + Utf8ToWide(FormatMoney(dd, primary->currency));
                            }
                        }
                        if (IsBalanceStale(*primary, s, interval_sec, now_mono))
                            note_parts.push_back(L"余额数据可能已过期");

                        auto fmt_opt = [&](const std::string& raw) -> std::wstring {
                            if (raw.empty()) return {};
                            Decimal dec = ParseDecimal(raw);
                            if (!dec.valid) return {};
                            return Utf8ToWide(FormatMoney(dec, primary->currency));
                        };
                        if (primary->kind == "credits") {
                            std::wstring split;
                            if (auto tc = fmt_opt(primary->topped_raw); !tc.empty())
                                split += L"总充值 " + tc;
                            if (auto tu = fmt_opt(primary->spend_total_raw); !tu.empty()) {
                                if (!split.empty()) split += L" · ";
                                split += L"已用 " + tu;
                            }
                            if (!split.empty()) {
                                c.sub_pools.push_back(
                                    {L"额度构成", std::move(split), DetailTone::Neutral, -1.0f});
                            }
                            note_parts.push_back(L"Management Key 账户余额（总充值减累计消耗）");
                        } else if (primary->kind == "budget") {
                            std::wstring bsum;
                            DetailTone bt = DetailTone::Neutral;
                            float bp = -1.0f;
                            if (auto lim = fmt_opt(primary->topped_raw); !lim.empty())
                                bsum += L"上限 " + lim;
                            if (const QuotaWindow* bw = s.FindWindow("or_budget")) {
                                if (bw->availability == Availability::Known &&
                                    bw->remaining_percent >= 0) {
                                    if (!bsum.empty()) bsum += L" · ";
                                    bsum += L"剩余 " + PercentText(*bw);
                                    bp = bw->tiny_positive ? 1.0f : (float)bw->remaining_percent;
                                    if (bw->remaining_percent == 0 && !bw->tiny_positive)
                                        bt = DetailTone::Bad;
                                    else if (LowPercent(*bw, kLowPct))
                                        bt = DetailTone::Warn;
                                    else
                                        bt = DetailTone::Ok;
                                }
                                if (bw->has_reset && bw->reset_at_utc > now_unix) {
                                    const int64_t left = bw->reset_at_utc - now_unix;
                                    bsum += L" · " +
                                            Utf8ToWide(FormatRemainingZh(left, left <= 86400)) +
                                            L"重置";
                                }
                            }
                            if (!bsum.empty()) {
                                c.sub_pools.push_back({L"预算限额", std::move(bsum), bt, bp});
                            }
                            note_parts.push_back(
                                L"普通 Key 预算限额（换用 Management Key 可看账户总余额）");
                        } else {
                            std::wstring sp;
                            if (auto dm = fmt_opt(primary->spend_daily_raw); !dm.empty())
                                sp += L"今日 " + dm;
                            if (auto wm = fmt_opt(primary->spend_weekly_raw); !wm.empty()) {
                                if (!sp.empty()) sp += L" · ";
                                sp += L"本周 " + wm;
                            }
                            if (auto tm = fmt_opt(primary->spend_total_raw); !tm.empty()) {
                                if (!sp.empty()) sp += L" · ";
                                sp += L"累计 " + tm;
                            }
                            if (!sp.empty()) {
                                c.sub_pools.push_back(
                                    {L"周期消耗", std::move(sp), DetailTone::Neutral, -1.0f});
                            }
                            note_parts.push_back(
                                L"普通 Key 未设预算上限，主显示已用金额（换用 Management Key 可看账户总余额）");
                        }
                    }

                    // 免费模型日额度（:free 变体每日请求配额，UTC 00:00 重置）
                    if (const QuotaWindow* fw = s.FindWindow("or_free_day")) {
                        if (fw->availability == Availability::Known && fw->has_remaining &&
                            fw->has_limit && c.sub_pools.size() < 2) {
                            char fbuf[48];
                            sprintf_s(fbuf, "剩余 %.0f / %.0f 次", fw->remaining, fw->limit);
                            DetailTone ft = DetailTone::Neutral;
                            float fp = fw->remaining_percent >= 0
                                           ? (fw->tiny_positive ? 1.0f
                                                                : (float)fw->remaining_percent)
                                           : -1.0f;
                            if (fw->remaining_percent == 0 && !fw->tiny_positive)
                                ft = DetailTone::Bad;
                            else if (LowPercent(*fw, kLowPct))
                                ft = DetailTone::Warn;
                            else if (fp >= 0)
                                ft = DetailTone::Ok;
                            c.sub_pools.push_back(
                                {L"免费模型日额", Utf8ToWide(fbuf), ft, fp});
                        }
                    } else if (primary && primary->kind == "budget" && c.sub_pools.size() < 2) {
                        std::wstring ksp;
                        auto fmt_opt2 = [&](const std::string& raw) -> std::wstring {
                            if (raw.empty()) return {};
                            Decimal dec = ParseDecimal(raw);
                            return dec.valid ? Utf8ToWide(FormatMoney(dec, primary->currency))
                                             : std::wstring();
                        };
                        if (auto wm = fmt_opt2(primary->spend_weekly_raw); !wm.empty())
                            ksp += L"本周 " + wm;
                        if (auto mm = fmt_opt2(primary->spend_monthly_raw); !mm.empty()) {
                            if (!ksp.empty()) ksp += L" · ";
                            ksp += L"本月 " + mm;
                        }
                        if (!ksp.empty()) {
                            c.sub_pools.push_back(
                                {L"Key 消耗", std::move(ksp), DetailTone::Neutral, -1.0f});
                        }
                    }

                    for (size_t i = 0; i < note_parts.size(); ++i) {
                        if (i) c.note += L"；";
                        c.note += note_parts[i];
                    }
                    if (!s.error_text.empty()) c.note = Utf8ToWide(s.error_text);
                }
                break;
            }
        }
        // 最近一次重置倒计时（供页头异常优先摘要使用）
        for (const auto& w : s.windows) {
            if (w.availability == Availability::Known && w.has_reset && w.reset_at_utc > now_unix) {
                int64_t left = w.reset_at_utc - now_unix;
                if (c.nearest_reset_sec == 0 || left < c.nearest_reset_sec)
                    c.nearest_reset_sec = left;
            }
        }
        c.last_update = last_update_text(s);
        FillCardTrend(c, a, now_unix, hist);
        FillCardRunway(c, a, s, now_unix, hist);
        out.push_back(std::move(c));
    }

    return out;
}

std::wstring FormatFlyoutResetText(const DetailCard& card) {
    if (card.badge == L'D' || card.badge == L'O' || card.rows.empty()) return {};
    const size_t n = std::min<size_t>(card.rows.size(), 2);
    std::wstring out;
    const std::wstring kStaleSuffix = L" · 旧数据";
    const std::wstring kPrefix = L"还有 ";
    for (size_t k = 0; k < n; ++k) {
        const DetailWindowRow& rw = card.rows[k];
        std::wstring rt = rw.reset_text;
        const size_t sp = rt.find(kStaleSuffix);
        if (sp != std::wstring::npos) rt.resize(sp);
        if (rt.empty() || rt == L"到期未知") continue;

        std::wstring seg;
        if (!rw.label.empty()) seg = rw.label + L" ";
        if (rt == L"已到期") {
            seg += L"已到期";
        } else if (rt.compare(0, kPrefix.size(), kPrefix) == 0) {
            std::wstring dur = rt.substr(kPrefix.size());
            if (dur.compare(0, 2, L"不足") == 0)
                seg += dur + L"后重置";
            else
                seg += L"剩余" + dur + L"重置";
        } else {
            seg += rt;
        }
        if (!out.empty()) out += L" · ";
        out += seg;
    }
    return out;
}

// ---------- 用量历史：公共入口 ----------
AccountHistory* UsageHistory::Find(const std::string& id) {
    for (auto& a : accounts)
        if (a.account_id == id) return &a;
    return nullptr;
}
const AccountHistory* UsageHistory::Find(const std::string& id) const {
    for (const auto& a : accounts)
        if (a.account_id == id) return &a;
    return nullptr;
}
void UsageHistory::Purge(int64_t now_utc) {
    const int64_t cutoff = now_utc - kHistRetentionSec;
    auto purge_samples = [&](auto& samples, auto&& keep_fn) {
        size_t w = 0;
        for (size_t i = 0; i < samples.size(); ++i)
            if (keep_fn(samples[i])) samples[w++] = std::move(samples[i]);
        samples.resize(w);
    };
    for (auto& acc : accounts) {
        for (auto& w : acc.windows) {
            purge_samples(w.samples, [&](const UsageSample& x) { return x.t_utc >= cutoff; });
            if (w.samples.size() > kHistMaxSamples)
                w.samples.erase(w.samples.begin(), w.samples.end() - kHistMaxSamples);
        }
        purge_samples(acc.balance.samples,
                      [&](const BalanceSample& x) { return x.t_utc >= cutoff; });
        if (acc.balance.samples.size() > kHistMaxSamples)
            acc.balance.samples.erase(acc.balance.samples.begin(),
                                      acc.balance.samples.end() - kHistMaxSamples);
    }
    accounts.erase(std::remove_if(accounts.begin(), accounts.end(),
                                  [](const AccountHistory& a) {
                                      return a.windows.empty() && a.balance.samples.empty();
                                  }),
                   accounts.end());
}

bool ApplyIdentityKey(AccountHistory& h, const std::string& key) {
    if (key.empty() || h.identity_key == key) return false;
    if (h.identity_key.empty()) {
        // 旧版磁盘段无键：首次补锚，数据保留（无键即无从比较，不误删）
        h.identity_key = key;
        return false;
    }
    h.windows.clear();
    h.balance = BalanceHistory{};
    h.identity_key = key;
    return true;
}

void RecordSnapshotSamples(AccountHistory& h, const AccountConfig& acc,
                           const ProviderSnapshot& snap, int64_t now_utc) {
    if (snap.status != FetchStatus::Ok) return;
    h.account_id = acc.id;
    auto append_pct = [&](std::vector<UsageSample>& samples, int32_t pct) {
        if (!samples.empty()) {
            const UsageSample& last = samples.back();
            if (last.pct == pct && now_utc - last.t_utc < kHistDedupSec) return;
        }
        samples.push_back({now_utc, pct});
        if (samples.size() > kHistMaxSamples)
            samples.erase(samples.begin(), samples.end() - kHistMaxSamples);
    };
    for (const auto& w : snap.windows) {
        if (w.availability != Availability::Known || w.remaining_percent < 0) continue;
        WindowHistory* target = nullptr;
        for (auto& wh : h.windows)
            if (wh.stable_key == w.stable_key) { target = &wh; break; }
        if (!target) {
            WindowHistory nh;
            nh.stable_key = w.stable_key;
            h.windows.push_back(std::move(nh));
            target = &h.windows.back();
        }
        append_pct(target->samples, w.tiny_positive ? 0 : w.remaining_percent);
    }
    if (ProviderIsMoneyAccount(acc.type) && !snap.balances.empty()) {
        const MoneyBalance* primary = PrimaryBalance(snap.balances);
        if (primary && primary->has_total && !primary->total_raw.empty()) {
            h.balance.currency = primary->currency;
            auto& samples = h.balance.samples;
            if (samples.empty() ||
                now_utc - samples.back().t_utc >= kHistDedupSec ||
                samples.back().total_raw != primary->total_raw) {
                samples.push_back({now_utc, primary->total_raw});
                if (samples.size() > kHistMaxSamples)
                    samples.erase(samples.begin(), samples.end() - kHistMaxSamples);
            }
        }
    }
}

DepletionEstimate EstimateDepletion(const std::vector<UsageSample>& samples,
                                    int64_t now_utc, int64_t since_utc) {
    // 近 2h 窗口；至少 3 个样本、跨度 ≥20 分钟才拟合（过滤单次抖动）
    constexpr int64_t kSpan = 2 * 3600, kMinSpan = 20 * 60;
    std::vector<const UsageSample*> pts;
    for (const auto& s : samples)
        if (s.pct >= 0 && s.t_utc <= now_utc && s.t_utc >= now_utc - kSpan &&
            (since_utc <= 0 || s.t_utc >= since_utc))
            pts.push_back(&s);
    if (pts.size() < 3) return {};
    const int64_t span = pts.back()->t_utc - pts.front()->t_utc;
    if (span < kMinSpan) return {};
    // 最小二乘：x=小时，y=剩余%。x 先减时间均值再累积：绝对 epoch 小时 (~5e4) 做
    // n*sxx - sx*sx 会灾难性消去，20 分钟跨度时 denom 的舍入误差可达百分之几，
    // 极端时 <=0 误判"无法估计"；中心化后斜率数学恒等、数值稳定
    const double n = (double)pts.size();
    double sx = 0, sy = 0;
    for (const auto* p : pts) {
        sx += (double)p->t_utc / 3600.0;
        sy += (double)p->pct;
    }
    const double mx = sx / n;
    double sxx = 0, sxy = 0;
    for (const auto* p : pts) {
        const double dx = (double)p->t_utc / 3600.0 - mx;
        sxx += dx * dx;
        sxy += dx * ((double)p->pct - sy / n);
    }
    const double denom = sxx;
    if (denom <= 0) return {};
    const double slope = sxy / denom; // %/小时
    // ≥-0.5%/h 视为平稳噪声；斜率为正（净恢复）不估"用尽"
    if (slope > -0.5) return {};
    const double pct_now = (double)pts.back()->pct;
    const double eta_h = pct_now / (-slope);
    DepletionEstimate out;
    out.valid = true;
    out.pct_per_hour = slope;
    out.eta_seconds = (int64_t)(eta_h * 3600.0 + 0.5);
    if (out.eta_seconds <= 0) return {};
    return out;
}

bool TodaySpend(const BalanceHistory& b, int64_t now_utc, std::string& spend_raw) {
    const auto& samples = b.samples;
    if (samples.size() < 2) return false;
    // 今日 0 点（本地时区）→ UTC 秒
    time_t tt = (time_t)now_utc;
    struct tm ltm{};
    localtime_s(&ltm, &tt);
    ltm.tm_hour = 0;
    ltm.tm_min = 0;
    ltm.tm_sec = 0;
    ltm.tm_isdst = -1;
    const int64_t midnight = (int64_t)mktime(&ltm);
    // 基线 = 今日 0 点前最后一个样本；无则取今日第一个样本
    const BalanceSample* base = nullptr;
    for (const auto& s : samples) {
        if (s.t_utc <= midnight) base = &s;
        else break;
    }
    if (!base) base = &samples.front();
    const BalanceSample& latest = samples.back();
    if (latest.t_utc <= midnight || latest.t_utc == base->t_utc) return false;
    Decimal a = ParseDecimal(base->total_raw);
    Decimal d = ParseDecimal(latest.total_raw);
    Decimal diff = SubNonNegDecimal(a, d);
    if (!diff.valid || diff.neg || diff.unit == 0) return false; // 净增加/持平不显示
    spend_raw = DecimalToString(Rescale(diff, 2), 2);
    return true;
}

YesterdaySpendResult ComputeYesterdaySpend(const BalanceHistory& b, int64_t now_utc,
                                           bool spend_counter) {
    YesterdaySpendResult res;
    if (b.samples.empty()) return res;

    // 今日 0 点 / 昨日 0 点（本地时区，mktime 自动处理跨月/跨年与夏令时）
    time_t tt = (time_t)now_utc;
    struct tm today_tm{};
    if (localtime_s(&today_tm, &tt) != 0) return res;
    today_tm.tm_hour = 0;
    today_tm.tm_min = 0;
    today_tm.tm_sec = 0;
    today_tm.tm_isdst = -1;
    const int64_t today_mid = (int64_t)mktime(&today_tm);

    struct tm yest_tm = today_tm;
    yest_tm.tm_mday -= 1;
    yest_tm.tm_isdst = -1;
    const int64_t yest_mid = (int64_t)mktime(&yest_tm);
    if (today_mid <= yest_mid) return res;

    struct ValidPt {
        int64_t t_utc = 0;
        Decimal val{};
    };
    ValidPt before{};
    bool has_before = false;
    std::vector<ValidPt> yest;
    for (const auto& s : b.samples) {
        Decimal d = ParseDecimal(s.total_raw);
        if (!d.valid) continue;
        if (s.t_utc <= yest_mid) {
            if (!has_before || s.t_utc >= before.t_utc) {
                before = {s.t_utc, d};
                has_before = true;
            }
        } else if (s.t_utc <= today_mid) {
            yest.push_back({s.t_utc, d});
        }
    }
    if (yest.empty()) return res;

    std::sort(yest.begin(), yest.end(),
              [](const ValidPt& a, const ValidPt& b) { return a.t_utc < b.t_utc; });

    // 昨日 0 点前最后样本作为日初锚点，前提是距昨日 0 点不超过 36 小时，或期间余额未变
    // （防关机多日后把前几天的跨日消费误算到昨天）
    constexpr int64_t kMaxBeforeGapSec = 36LL * 3600;
    const bool before_usable =
        has_before && ((yest_mid - before.t_utc) <= kMaxBeforeGapSec ||
                       CompareDecimal(before.val, yest.front().val) == 0);

    std::vector<ValidPt> seq;
    if (before_usable) {
        seq.reserve(yest.size() + 1);
        seq.push_back(before);
        seq.insert(seq.end(), yest.begin(), yest.end());
        res.partial = false;
    } else if (yest.size() >= 2) {
        seq = std::move(yest);
        res.partial = true;
        res.coverage_start_utc = seq.front().t_utc;
    } else {
        return res; // 昨日仅 1 个样本且无可靠日初锚点
    }

    Decimal total_spend{};
    total_spend.valid = true;
    Decimal total_recharged{};
    total_recharged.valid = true;

    for (size_t i = 1; i < seq.size(); ++i) {
        const Decimal& prev = seq[i - 1].val;
        const Decimal& cur = seq[i].val;
        Decimal diff = SubSignedDecimal(prev, cur); // prev - cur
        if (!diff.valid || diff.unit == 0) continue;
        if (!spend_counter) {
            if (!diff.neg) {
                total_spend = AddNonNegDecimal(total_spend, diff);
            } else {
                Decimal gain = diff;
                gain.neg = false;
                total_recharged = AddNonNegDecimal(total_recharged, gain);
                res.recharged = true;
            }
        } else {
            if (diff.neg) {
                // 累计消耗单调上升：cur - prev 为本段消耗
                Decimal delta = diff;
                delta.neg = false;
                total_spend = AddNonNegDecimal(total_spend, delta);
            } else {
                // 累计值回落：视为周期重置归零，本段计入重置后的当前值
                if (!cur.neg && cur.unit > 0) {
                    total_spend = AddNonNegDecimal(total_spend, cur);
                }
            }
        }
    }

    res.has_data = true;
    res.spend = total_spend;
    res.recharged_amount = total_recharged;
    return res;
}

bool AccountHasTrend(const UsageHistory& hist, const AccountConfig& acc,
                     const ProviderSnapshot& snap) {
    (void)snap;
    const AccountHistory* h = hist.Find(acc.id);
    if (!h) return false;
    if (ProviderIsMoneyAccount(acc.type)) {
        if (h->balance.samples.size() >= 2) return true;
        for (const auto& w : h->windows)
            if (w.samples.size() >= 2) return true;
        return false;
    }
    for (const auto& w : h->windows)
        if (w.samples.size() >= 2) return true;
    return false;
}

} // namespace qb
