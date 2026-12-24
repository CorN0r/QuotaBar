#pragma once
#include "config.hpp"
#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace qb {

struct AccountView;
struct ProviderRequest;
struct HttpResponse;

struct AihotResetSource {
    const wchar_t* name;
    const char* slug;
    const char* calendar_url;
};

inline constexpr std::array kAihotResetSources{
    AihotResetSource{L"Codex", "codex", "https://aihot.news/codex-reset"},
    AihotResetSource{L"Antigravity", "antigravity", "https://aihot.news/antigravity-reset"},
    AihotResetSource{L"Claude", "claude", "https://aihot.news/claude-reset"},
    AihotResetSource{L"Grok Bot", "grok-bot", "https://aihot.news/grok-bot-reset"},
};

enum class AihotResetStatus { Announced, InProgress, Confirmed, ExpiredUnconfirmed, LikelyCompleted, Unknown };
enum class AihotFetchStatus { Waiting, Fetching, Ready, Unavailable, RateLimited };

struct AihotResetEvent {
    AihotResetStatus status = AihotResetStatus::Unknown;
    std::string id;
    std::string label;
    std::string time_text;
    std::string scope;
    int64_t window_end_utc = 0;
};

struct AihotResetSnapshot {
    std::string verified_at; // AIHOT 的来源核验水位（北京时间），可能滞后于本次获取
    bool verification_delayed = false;
    std::vector<AihotResetEvent> events;
};

struct AihotResetFeed {
    AihotFetchStatus status = AihotFetchStatus::Waiting;
    std::optional<AihotResetSnapshot> snapshot;
    std::string etag;
    int64_t next_fetch_mono = 0;
};

using AihotResetFeeds = std::array<AihotResetFeed, kAihotResetSources.size()>;
using AihotNotifiedEvents = std::map<std::string, int64_t>; // 平台/公告 ID → 去重记录过期时间（UTC）
struct AihotPendingNotice {
    std::string key;
    std::string title;
    std::string body;
};
using AihotNoticeQueue = std::deque<AihotPendingNotice>;
inline constexpr int64_t kAihotPollSeconds = 600;

// 公开源的请求不带任何账户凭证。解析和退避可用合成响应自测。
ProviderRequest BuildAihotResetRequest(const AihotResetSource& source, std::string_view etag);
int64_t UpdateAihotResetFeed(AihotResetFeed& feed, const HttpResponse& response, int64_t now_utc);
AihotPendingNotice MakeAihotPendingNotice(const AihotResetSource& source, const AihotResetEvent& event,
                                          std::string_view quota_hint = {});

// 将 AIHOT 公开源映射到 QuotaBar 账户类型（未原生接入的平台如 claude/grok-bot 返回空）。
std::optional<AccountType> AihotSourceAccountType(std::string_view slug);
// 仅对本机已添加且未暂停的平台触发 AIHOT 自动弹窗与手机推送。
bool ShouldNotifyAihotSource(const AihotResetSource& source, const std::vector<AccountView>& accounts);
// 生成与该 AIHOT 源关联的本机当前余量提示（如「当前周余 28%，可趁重置前用完」；无有效快照返回空串）。
std::string FormatAihotAccountQuotaHint(const AihotResetSource& source,
                                        const std::vector<AccountView>& accounts);
// 按平台查当前最近的待发生 AIHOT 重置预告（任务栏悬停/轻视觉提示用；无则返回空）。
std::optional<AihotResetEvent> FindActiveAihotAnnouncement(const AihotResetFeeds& feeds,
                                                           AccountType type, int64_t now_utc);

std::vector<AihotResetEvent> TakeNewAihotAnnouncements(const AihotResetSource& source,
                                                      const AihotResetSnapshot& snapshot,
                                                      AihotNotifiedEvents& notified,
                                                      int64_t now_utc);

} // namespace qb
