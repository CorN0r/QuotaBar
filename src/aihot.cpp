#include "aihot.hpp"
#include "http.hpp"
#include "json.hpp"
#include "state.hpp"
#include "util.hpp"
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>

namespace qb {
namespace {

std::string BeijingTime(int64_t utc) {
    const FILETIME ft = UnixToFileTime(utc + 8 * 3600);
    SYSTEMTIME beijing{};
    if (!FileTimeToSystemTime(&ft, &beijing)) return {};
    char text[24];
    sprintf_s(text, "%02u-%02u %02u:%02u", (unsigned)beijing.wMonth, (unsigned)beijing.wDay,
              (unsigned)beijing.wHour, (unsigned)beijing.wMinute);
    return text;
}

std::string BeijingTime(std::string_view iso) {
    const auto utc = ParseIso8601Utc(iso);
    return utc ? BeijingTime(*utc) : std::string{};
}

AihotResetStatus ParseStatus(std::string_view status) {
    if (status == "announced") return AihotResetStatus::Announced;
    if (status == "in_progress") return AihotResetStatus::InProgress;
    if (status == "confirmed") return AihotResetStatus::Confirmed;
    if (status == "expired_unconfirmed") return AihotResetStatus::ExpiredUnconfirmed;
    if (status == "likely_completed") return AihotResetStatus::LikelyCompleted;
    return AihotResetStatus::Unknown;
}

struct ResetTiming {
    std::string text;
    int64_t end_utc = 0;
};

ResetTiming ParseResetTiming(const JsonValue& window, std::string_view prefix) {
    const auto from = ParseIso8601Utc(window.Find("from").AsString()).value_or(0);
    const auto through = ParseIso8601Utc(window.Find("through").AsString()).value_or(from);
    std::string label = window.Find("label").AsString();
    if (label.empty() && through > 0) {
        label = "北京时间 ";
        if (from > 0 && from < through) label += BeijingTime(from) + "–";
        label += BeijingTime(through);
        if (window.Find("precision").AsString() == "deadline") label += " 前";
    }
    return {label.empty() ? std::string{} : std::string(prefix) + label, through};
}

ResetTiming ResetTime(const JsonValue& event, AihotResetStatus status) {
    const JsonValue& presentation = event.Find("presentation");
    if (status == AihotResetStatus::Confirmed) {
        const std::string& date = event.Find("occurredOn").AsString();
        if (date.size() == 10 && ParseIso8601Utc(date)) return {"发生日期 " + date};
        const auto confirmed = BeijingTime(event.Find("confirmedAt").AsString());
        return {confirmed.empty() ? "发生时间待核实" : "确认发布 " + confirmed};
    }
    if (status == AihotResetStatus::InProgress) {
        const auto reported = BeijingTime(presentation.Find("reportedAt").AsString());
        if (!reported.empty()) return {"进展发布 " + reported};
    }
    auto schedule = ParseResetTiming(event.Find("schedule"),
                                    presentation.Find("timeInferred").AsBool() ? "时间推算 " : "预告时间 ");
    if (schedule.end_utc > 0) return schedule;
    auto estimate = ParseResetTiming(event.Find("estimate"), "AIHOT 估计 ");
    if (!estimate.text.empty()) return estimate;
    if (!schedule.text.empty()) return schedule;
    const auto announced = BeijingTime(event.Find("createdAt").AsString());
    return {announced.empty() ? "时间待公布" : "预告发布 " + announced};
}

std::string ResetScope(const JsonValue& event) {
    const auto& presentation = event.Find("presentation");
    std::string audience;
    if (presentation.Find("scopeKnown").AsBool(true)) {
        audience = presentation.Find("audienceZh").AsString();
        if (audience.empty()) audience = presentation.Find("scopeLabel").AsString();
        if (audience.empty()) audience = event.Find("scope").AsString();
    }
    if (audience.empty()) audience = "适用范围待公布";
    const auto& products = presentation.Find("productsZh").AsString();
    if (!products.empty() && audience.find(products) == std::string::npos) {
        audience += " · " + products;
    }
    return audience;
}

std::optional<AihotResetSnapshot> ParseSnapshot(std::string_view body) {
    const auto root = JsonParse(body);
    int64_t version = 0;
    if (!root || !root->Find("schemaVersion").AsInt(version) || version != 1 ||
        !root->Find("events").IsArray()) return std::nullopt;

    AihotResetSnapshot result;
    result.verified_at = BeijingTime(root->Find("checkedAt").AsString());
    const auto& health = root->Find("monitor").Find("status").AsString();
    result.verification_delayed = health == "delayed" || health == "attention";

    const auto& events = root->Find("events").AsArray(); // 已按更新时间倒序
    for (const auto& event : events) {
        const auto& type = event.Find("type").AsString();
        if (type != "direct_reset" && type != "reset_credit") continue;
        const auto& presentation_status = event.Find("presentation").Find("status").AsString();
        const auto status = ParseStatus(presentation_status.empty() ? event.Find("status").AsString()
                                                                    : presentation_status);
        auto label = event.Find("displayLabel").AsString();
        if (label.empty()) label = type == "reset_credit" ? "重置卡发放" : "额度重置";
        auto timing = ResetTime(event, status);
        result.events.push_back({status, event.Find("id").AsString(), std::move(label),
                                 std::move(timing.text), ResetScope(event), timing.end_utc});
    }
    if (!events.empty() && result.events.empty()) return std::nullopt;
    return result;
}

bool IsEntityTag(std::string_view value) {
    if (value.starts_with("W/")) value.remove_prefix(2);
    return value.size() >= 2 && value.front() == '"' && value.back() == '"' &&
           std::all_of(value.begin() + 1, value.end() - 1, [](unsigned char ch) {
               return ch == 0x21 || (ch >= 0x23 && ch <= 0x7e);
           });
}

int64_t ParseDelay(std::string_view value) {
    const std::string token = Trim(value);
    int64_t seconds = 0;
    const auto parsed = std::from_chars(token.data(), token.data() + token.size(), seconds);
    if (parsed.ec != std::errc{} || parsed.ptr != token.data() + token.size()) return 0;
    // 以秒计的 HTTP 延时限制在 2^31-1 内，后续乘 1000 不溢出。
    return std::clamp(seconds, int64_t{0}, int64_t{2147483647});
}

int64_t SharedCacheAge(std::string_view header) {
    while (!header.empty()) {
        const auto comma = header.find(',');
        const std::string directive = Trim(header.substr(0, comma));
        const auto equals = directive.find('=');
        if (equals != std::string::npos &&
            _stricmp(Trim(std::string_view(directive).substr(0, equals)).c_str(), "s-maxage") == 0) {
            return ParseDelay(std::string_view(directive).substr(equals + 1));
        }
        if (comma == std::string_view::npos) break;
        header.remove_prefix(comma + 1);
    }
    return 0;
}

std::string NoticeKey(const AihotResetSource& source, const AihotResetEvent& event) {
    return std::string(source.slug) + '/' + event.id;
}

std::string ClipNoticeField(std::string_view text) {
    constexpr size_t kMaxFieldBytes = 512;
    size_t cut = std::min(text.size(), kMaxFieldBytes);
    if (cut < text.size()) {
        while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xc0) == 0x80) --cut;
    }
    std::string field(text.substr(0, cut));
    std::replace_if(field.begin(), field.end(), [](char ch) {
        return ch == '\r' || ch == '\n' || ch == '\t';
    }, ' ');
    if (cut < text.size()) field += "…";
    return field;
}

} // namespace

ProviderRequest BuildAihotResetRequest(const AihotResetSource& source, std::string_view etag) {
    ProviderRequest req;
    req.provider_id = "aihot";
    req.spec.url = std::string("https://aihot.news/api/v1/") + source.slug + "-resets/recent";
    req.accept_gzip = true;
    req.max_body_bytes = 256 * 1024; // /recent 包括原帖线程，展示层仅保留结构化事件
    // 不另设 User-Agent：沿用会话级的 QuotaBar/<版本>（HttpUserAgent）。AIHOT 的 OpenAPI 规定
    // "Keep the client's normal User-Agent"；aihot-api/2.0.0 是它给智能体临时脚本的约定，接口本身
    // 不按 UA 门控（2026-12-03 用 4 种 UA 实测均 200、响应字节数一致）。
    if (IsEntityTag(etag)) req.extra_headers.emplace_back("If-None-Match", etag);
    return req;
}

int64_t UpdateAihotResetFeed(AihotResetFeed& feed, const HttpResponse& response, int64_t now_utc) {
    const int status = response.http_status;
    const int64_t interval = std::max(kAihotPollSeconds, SharedCacheAge(response.cache_control));
    if (!response.network_error && !response.too_large) {
        if (status == 200) {
            if (auto snapshot = ParseSnapshot(response.body)) {
                feed.snapshot = std::move(snapshot); // 更新、撤回和空结果都替换原快照
                feed.etag = IsEntityTag(response.etag) ? response.etag : "";
                feed.status = AihotFetchStatus::Ready;
                return interval;
            }
        } else if (status == 304 && feed.snapshot && !feed.etag.empty()) {
            if (IsEntityTag(response.etag)) feed.etag = response.etag;
            feed.status = AihotFetchStatus::Ready;
            return interval;
        }
    }
    feed.status = AihotFetchStatus::Unavailable;
    if (status == 566 || status == 567) {
        feed.status = AihotFetchStatus::RateLimited;
        return std::max(interval, int64_t{3600});
    }
    if (status == 429 || status == 503) {
        const auto date = ParseHttpDate(response.retry_after);
        const auto retry = date ? *date - now_utc : ParseDelay(response.retry_after);
        if (status == 429) feed.status = AihotFetchStatus::RateLimited;
        return std::max(interval, retry);
    }
    return interval;
}

AihotPendingNotice MakeAihotPendingNotice(const AihotResetSource& source, const AihotResetEvent& event,
                                          std::string_view quota_hint) {
    std::string body = ClipNoticeField(event.label) + "\n" + ClipNoticeField(event.time_text) +
                       "\n" + ClipNoticeField(event.scope);
    const std::string hint = ClipNoticeField(Trim(quota_hint));
    if (!hint.empty()) body += "\n" + hint;
    return {NoticeKey(source, event), WideToUtf8(source.name) + " · AIHOT 重置预告",
            std::move(body)};
}

std::optional<AccountType> AihotSourceAccountType(std::string_view slug) {
    if (slug == "codex") return AccountType::Codex;
    if (slug == "antigravity") return AccountType::Antigravity;
    return std::nullopt;
}

bool ShouldNotifyAihotSource(const AihotResetSource& source, const std::vector<AccountView>& accounts) {
    const auto type = AihotSourceAccountType(source.slug);
    if (!type) return false;
    for (const auto& av : accounts) {
        if (av.cfg && av.cfg->enabled && av.cfg->type == *type) return true;
    }
    return false;
}

std::string FormatAihotAccountQuotaHint(const AihotResetSource& source,
                                        const std::vector<AccountView>& accounts) {
    const auto type = AihotSourceAccountType(source.slug);
    if (!type) return {};

    auto fmt_pct = [](const QuotaWindow& w) -> std::string {
        if (w.remaining_percent == 0 && w.tiny_positive) return "<1%";
        return std::to_string(w.remaining_percent) + "%";
    };
    auto find_known = [](const ProviderSnapshot& snap, const char* key) -> const QuotaWindow* {
        for (const auto& w : snap.windows) {
            if (w.availability == Availability::Known && w.remaining_percent >= 0 &&
                w.stable_key == key) {
                return &w;
            }
        }
        return nullptr;
    };

    for (const auto& av : accounts) {
        if (!av.cfg || !av.snap || !av.cfg->enabled || av.cfg->type != *type) continue;
        const ProviderSnapshot& s = *av.snap;
        if (s.status == FetchStatus::Unconfigured || s.last_success_at_utc == 0) continue;

        if (*type == AccountType::Codex) {
            const QuotaWindow* w7 = find_known(s, "codex_7d");
            const QuotaWindow* w5 = find_known(s, "codex_5h");
            const QuotaWindow* w = w7 ? w7 : w5;
            if (!w) continue;
            const bool is_week = (w == w7);
            const char* wname = is_week ? "周" : "5h ";
            if (w->remaining_percent == 0 && !w->tiny_positive) {
                return std::string("当前") + wname + "额度已耗尽，重置后即可恢复";
            }
            if (w->remaining_percent >= 100) {
                return std::string("当前") + wname + "余 100%，可趁重置前使用";
            }
            return std::string("当前") + wname + "余 " + fmt_pct(*w) + "，可趁重置前用完";
        }

        if (*type == AccountType::Antigravity) {
            const QuotaWindow* wg = find_known(s, "ag_week");
            if (!wg) wg = find_known(s, "ag_5h");
            const QuotaWindow* w3 = find_known(s, "ag_3p_week");
            if (!w3) w3 = find_known(s, "ag_3p_5h");
            if (!wg && !w3) continue;

            const bool wg_exhausted = wg && wg->remaining_percent == 0 && !wg->tiny_positive;
            const bool w3_exhausted = w3 && w3->remaining_percent == 0 && !w3->tiny_positive;
            if (wg && w3) {
                const bool wg_wk = wg->stable_key == "ag_week";
                const bool w3_wk = w3->stable_key == "ag_3p_week";
                std::string out = "当前 Gemini " + std::string(wg_wk ? "周余 " : "5h余 ") +
                                  fmt_pct(*wg) + " · Claude/GPT " +
                                  std::string(w3_wk ? "周余 " : "5h余 ") + fmt_pct(*w3);
                if (wg_exhausted && w3_exhausted) {
                    out += "，重置后即可恢复";
                } else {
                    out += "，可趁重置前用完";
                }
                return out;
            }
            const QuotaWindow* only = wg ? wg : w3;
            const char* pname = wg ? "Gemini " : "Claude/GPT ";
            const bool is_wk =
                only->stable_key == "ag_week" || only->stable_key == "ag_3p_week";
            const char* wname = is_wk ? "周" : "5h ";
            if (only->remaining_percent == 0 && !only->tiny_positive) {
                return std::string("当前 ") + pname + wname + "额度已耗尽，重置后即可恢复";
            }
            if (only->remaining_percent >= 100) {
                return std::string("当前 ") + pname + wname + "余 100%，可趁重置前使用";
            }
            return std::string("当前 ") + pname + wname + "余 " + fmt_pct(*only) +
                   "，可趁重置前用完";
        }
    }
    return {};
}

std::optional<AihotResetEvent> FindActiveAihotAnnouncement(const AihotResetFeeds& feeds,
                                                           AccountType type, int64_t now_utc) {
    for (size_t i = 0; i < kAihotResetSources.size() && i < feeds.size(); ++i) {
        const auto stype = AihotSourceAccountType(kAihotResetSources[i].slug);
        if (!stype || *stype != type) continue;
        const auto& feed = feeds[i];
        if (!feed.snapshot) return std::nullopt;
        const AihotResetEvent* best = nullptr;
        for (const auto& ev : feed.snapshot->events) {
            if (ev.status != AihotResetStatus::Announced || ev.window_end_utc <= now_utc ||
                ev.id.empty()) {
                continue;
            }
            if (!best || ev.window_end_utc < best->window_end_utc) best = &ev;
        }
        if (best) return *best;
        return std::nullopt;
    }
    return std::nullopt;
}

std::vector<AihotResetEvent> TakeNewAihotAnnouncements(const AihotResetSource& source,
                                                      const AihotResetSnapshot& snapshot,
                                                      AihotNotifiedEvents& notified,
                                                      int64_t now_utc) {
    // 覆盖 /recent 的七天回看期，并留出公告改期的余量。
    constexpr int64_t kRetentionAfterWindowSec = 30 * 86400;
    std::erase_if(notified, [now_utc](const auto& entry) { return entry.second <= now_utc; });
    std::vector<AihotResetEvent> result;
    for (const auto& event : snapshot.events) {
        if (event.status != AihotResetStatus::Announced || event.window_end_utc <= now_utc ||
            event.id.empty()) continue;
        const auto expires = event.window_end_utc + kRetentionAfterWindowSec;
        auto [it, first_seen] = notified.try_emplace(NoticeKey(source, event), expires);
        it->second = std::max(it->second, expires);
        if (first_seen) result.push_back(event);
    }
    return result;
}

} // namespace qb
