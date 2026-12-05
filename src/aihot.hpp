#pragma once
#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace qb {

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
AihotPendingNotice MakeAihotPendingNotice(const AihotResetSource& source, const AihotResetEvent& event);

std::vector<AihotResetEvent> TakeNewAihotAnnouncements(const AihotResetSource& source,
                                                      const AihotResetSnapshot& snapshot,
                                                      AihotNotifiedEvents& notified,
                                                      int64_t now_utc);

} // namespace qb
