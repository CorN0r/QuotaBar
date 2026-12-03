#include "tray_ui_internal.hpp"
#include "app.hpp"
#include "util.hpp"
#include <algorithm>

namespace qb {
namespace {

using theme::TypeSize;

struct ResetStatusStyle {
    const wchar_t* label;
    COLORREF color;
};

ResetStatusStyle EventStatusStyle(AihotResetStatus status) {
    switch (status) {
        case AihotResetStatus::Announced: return {L"已预告", theme::kSPrimary};
        case AihotResetStatus::InProgress: return {L"进行中", theme::kSPrimary};
        case AihotResetStatus::Confirmed: return {L"已确认", theme::kSSecondary};
        case AihotResetStatus::ExpiredUnconfirmed: return {L"已过预估", theme::kSTertiary};
        case AihotResetStatus::LikelyCompleted: return {L"可能已完成", theme::kSTertiary};
        case AihotResetStatus::Unknown: return {L"状态未知", theme::kSOnSurfVar};
    }
    return {L"状态未知", theme::kSOnSurfVar};
}

void PaintResetEvent(HDC dc, const RECT& row, const AihotResetEvent& event) {
    const auto status = EventStatusStyle(event.status);
    const int pill_width = Measure(dc, status.label, TypeSize::Cap, true, status.color).cx + LS(18);
    const RECT pill{row.right - pill_width, row.top, row.right, row.top + LS(22)};
    FillRr(dc, pill, 10, Blend(status.color, theme::kSSurf, 30));
    Txt(dc, pill, status.label, TypeSize::Cap, true, status.color, 1);
    Txt(dc, RECT{row.left, row.top, pill.left - LS(8), pill.bottom},
        Utf8ToWide(event.label).c_str(), TypeSize::Body, true, theme::kSOnSurf);
    Txt(dc, RECT{row.left, row.top + LS(22), row.right, row.top + LS(40)},
        Utf8ToWide(event.time_text).c_str(), TypeSize::Cap, false, theme::kSOnSurfVar);
    Txt(dc, RECT{row.left, row.top + LS(39), row.right, row.bottom},
        Utf8ToWide(event.scope).c_str(), TypeSize::Cap, false, theme::kSOnSurfVar);
}

void PaintResetSource(HDC dc, const RECT& card, const AihotResetSource& source,
                      const AihotResetFeed& feed, bool paused) {
    FillRr(dc, card, 12, theme::kSSurf);
    StrokeRr(dc, card, 12, theme::kSCardBorder, 255);
    const int left = card.left + LS(16);
    const int right = card.right - LS(16);
    const RECT link{right - LS(74), card.top + LS(8), right, card.top + LS(36)};
    Txt(dc, RECT{left, link.top, link.left - LS(12), link.bottom},
        source.name, TypeSize::Head, true, theme::kSOnSurf);
    DrawLink(dc, link, L"重置日历 ↗", TypeSize::Cap, false, source.calendar_url);
    HLinePx(dc, left, right, card.top + LS(39), theme::kSCardBorder);

    const int event_top = card.top + LS(46);
    const int footer_top = card.bottom - LS(28);
    if (feed.snapshot && !feed.snapshot->events.empty()) {
        int y = event_top;
        const auto& events = feed.snapshot->events;
        const size_t visible_count = std::min(events.size(), size_t{2});
        for (size_t i = 0; i < visible_count; ++i) {
            if (y != event_top) HLinePx(dc, left, right, y - LS(3), theme::kSBorderSoft);
            PaintResetEvent(dc, RECT{left, y, right, y + LS(57)}, events[i]);
            y += LS(59);
        }
    } else {
        const wchar_t* message = L"等待获取公告";
        if (feed.snapshot) message = L"近 7 天暂无公告或确认记录";
        else if (paused) message = L"查询已暂停";
        else if (feed.status == AihotFetchStatus::Fetching) message = L"正在获取公告…";
        else if (feed.status == AihotFetchStatus::Unavailable) message = L"暂时无法获取公告";
        else if (feed.status == AihotFetchStatus::RateLimited) message = L"AIHOT 限频，稍后重试";
        Txt(dc, RECT{left, event_top, right, footer_top}, message, TypeSize::Body,
            false, theme::kSOnSurfVar, 1);
    }

    if (feed.snapshot) {
        std::wstring verified;
        if (!feed.snapshot->verified_at.empty()) {
            verified = L"来源核验 " + Utf8ToWide(feed.snapshot->verified_at);
        }
        const RECT footer{left, footer_top, right, card.bottom - LS(4)};
        const bool limited = feed.status == AihotFetchStatus::RateLimited;
        const bool failed = feed.status == AihotFetchStatus::Unavailable;
        const wchar_t* state = nullptr;
        if (limited) state = L"限频 · 上次结果";
        else if (failed) state = L"更新失败 · 上次结果";
        else if (feed.snapshot->verification_delayed) state = L"核验延迟";
        const int state_width = state ? Measure(dc, state, TypeSize::Cap, false, theme::kSTertiary).cx : 0;
        Txt(dc, RECT{footer.left, footer.top, footer.right - state_width - LS(8), footer.bottom},
            verified.c_str(), TypeSize::Cap, false, theme::kSOnSurfVar);
        if (state) Txt(dc, footer, state, TypeSize::Cap, false, theme::kSTertiary, 2);
    }
}

} // namespace

void PaintResetMonitor(HDC dc, App* app, const RECT& content) {
    const bool paused = app->Cfg().query.pause;
    const RECT source_link{content.right - LS(112), content.top + LS(8), content.right,
                           content.top + LS(36)};
    Txt(dc, RECT{content.left, content.top, source_link.left - LS(12), content.top + LS(32)},
        L"平台重置公告", TypeSize::Num, true, theme::kSOnSurf);
    Txt(dc, RECT{content.left, content.top + LS(32), source_link.left - LS(12), content.top + LS(52)},
        paused ? L"北京时间 · 查询已暂停" : L"北京时间 · 每 10 分钟检查",
        TypeSize::Cap, false, paused ? theme::kSTertiary : theme::kSOnSurfVar);
    DrawLink(dc, source_link, L"数据来源 AIHOT ↗", TypeSize::Cap, false, "https://aihot.news/");

    const int top = content.top + LS(64);
    const int gap = LS(12);
    const int split = (content.left + content.right - gap) / 2;
    const int height = LS(194);
    const auto& feeds = app->AihotFeeds();
    for (size_t i = 0; i < feeds.size(); ++i) {
        const int y = top + (int)(i / 2) * (height + gap);
        const RECT card = i % 2 == 0 ? RECT{content.left, y, split, y + height}
                                     : RECT{split + gap, y, content.right, y + height};
        PaintResetSource(dc, card, kAihotResetSources[i], feeds[i], paused);
    }
}

} // namespace qb
