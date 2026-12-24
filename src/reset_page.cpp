#include "tray_ui_internal.hpp"
#include "app.hpp"
#include "util.hpp"
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <vector>

namespace qb {
namespace {

using theme::TypeSize;

struct ResetStatusStyle {
    const wchar_t* label;
    COLORREF color;
};

ResetStatusStyle EventStatusStyle(AihotResetStatus status) {
    const bool dark = theme::UiIsDark();
    switch (status) {
        case AihotResetStatus::Announced: return {L"已预告", theme::kSPrimary};
        case AihotResetStatus::InProgress: return {L"进行中", theme::kSPrimary};
        case AihotResetStatus::Confirmed:
            return {L"已确认", dark ? RGB(75, 247, 212) : theme::kSSecondary};
        case AihotResetStatus::ExpiredUnconfirmed: return {L"已过预估", theme::kSTertiary};
        case AihotResetStatus::LikelyCompleted: return {L"可能已完成", theme::kSTertiary};
        case AihotResetStatus::Unknown: return {L"状态未知", theme::kSOnSurfVar};
    }
    return {L"状态未知", theme::kSOnSurfVar};
}

void PaintResetBadge(HDC m, const RECT& rc, const char* slug, bool embed_icons) {
    if (strcmp(slug, "codex") == 0) {
        DrawUnifiedProviderBadge(m, rc, AccountType::Codex, L'C', embed_icons, g_layout_dpi);
        return;
    }
    if (strcmp(slug, "antigravity") == 0) {
        DrawUnifiedProviderBadge(m, rc, AccountType::Antigravity, L'A', embed_icons, g_layout_dpi);
        return;
    }
    const bool dark = theme::UiIsDark();
    if (strcmp(slug, "claude") == 0) {
        const COLORREF bg = dark ? RGB(50, 29, 22) : RGB(253, 236, 228);
        const COLORREF br = dark ? RGB(150, 82, 58) : RGB(224, 150, 122);
        const COLORREF fg = dark ? RGB(242, 155, 123) : RGB(180, 74, 38);
        FillRr(m, rc, 7, bg);
        StrokeRr(m, rc, 7, br, 170, 1.0f);
        Txt(m, rc, L"C", TypeSize::Body, true, fg, 1, 1);
        return;
    }
    const COLORREF bg = dark ? RGB(28, 33, 44) : theme::kSInset;
    const COLORREF br = dark ? RGB(54, 62, 78) : theme::kSCardBorder;
    FillRr(m, rc, 7, bg);
    StrokeRr(m, rc, 7, br, 180, 1.0f);
    Txt(m, rc, L"G", TypeSize::Body, true, theme::kSOnSurfVar, 1, 1);
}

// 从形如 "确认发布 12-06 06:05" 的文案中提取相对天数（今天 / 昨天 / N 天前）
std::wstring FormatRelativeDays(const std::string& time_text) {
    int mm = 0, dd = 0;
    for (size_t i = 0; i + 4 < time_text.size(); ++i) {
        if (time_text[i] >= '0' && time_text[i] <= '9' &&
            time_text[i + 1] >= '0' && time_text[i + 1] <= '9' &&
            time_text[i + 2] == '-' &&
            time_text[i + 3] >= '0' && time_text[i + 3] <= '9' &&
            time_text[i + 4] >= '0' && time_text[i + 4] <= '9') {
            mm = (time_text[i] - '0') * 10 + (time_text[i + 1] - '0');
            dd = (time_text[i + 3] - '0') * 10 + (time_text[i + 4] - '0');
            break;
        }
    }
    if (mm < 1 || mm > 12 || dd < 1 || dd > 31) return {};
    time_t now_t = (time_t)NowUnix();
    struct tm cur{};
    if (localtime_s(&cur, &now_t) != 0) return {};
    struct tm ev = cur;
    ev.tm_mon = mm - 1;
    ev.tm_mday = dd;
    ev.tm_hour = 12;
    ev.tm_min = 0;
    ev.tm_sec = 0;
    ev.tm_isdst = -1;
    // 跨年回推（例如 1 月看 12 月记录）
    if (mm > cur.tm_mon + 1 && (mm - (cur.tm_mon + 1)) > 6) ev.tm_year -= 1;
    time_t ev_t = mktime(&ev);
    if (ev_t == (time_t)-1) return {};
    struct tm today = cur;
    today.tm_hour = 12;
    today.tm_min = 0;
    today.tm_sec = 0;
    today.tm_isdst = -1;
    time_t td_t = mktime(&today);
    if (td_t == (time_t)-1) return {};
    const int days = (int)((td_t - ev_t + 43200) / 86400);
    if (days < 0 || days > 14) return {};
    if (days == 0) return L"今天";
    if (days == 1) return L"昨天";
    wchar_t buf[24];
    swprintf_s(buf, L"%d 天前", days);
    return buf;
}

void PaintTimelineEvent(HDC m, const RECT& row, const AihotResetEvent& ev, bool is_first,
                        bool has_next) {
    const bool dark = theme::UiIsDark();
    const auto status = EventStatusStyle(ev.status);

    // 左侧垂直时间轴线与发光节点
    const int axis_x = row.left + LS(6);
    const int dot_y = row.top + LS(11);
    if (has_next) {
        RECT stem{axis_x, dot_y + LS(5), axis_x + std::max(1, LS(1)), row.bottom + LS(6)};
        SetDCBrushColor(m, dark ? RGB(0x2B, 0x33, 0x45) : theme::kSBorderSoft);
        FillRect(m, &stem, (HBRUSH)GetStockObject(DC_BRUSH));
    }
    const COLORREF node_c = is_first ? status.color : theme::kSOutline;
    if (dark && is_first) Dot(m, axis_x, dot_y, 11, node_c, 55);
    Dot(m, axis_x, dot_y, 6, node_c);

    // 右侧：状态胶囊 + 相对天数（今天 / 昨天 / N 天前）
    const int pill_w = Measure(m, status.label, TypeSize::Mini, true, status.color).cx + LS(16);
    const RECT pill{row.right - pill_w, row.top + LS(2), row.right, row.top + LS(22)};
    FillRr(m, pill, 10, Blend(status.color, dark ? RGB(0x16, 0x1A, 0x24) : theme::kSSurf, 34));
    Txt(m, pill, status.label, TypeSize::Mini, true, status.color, 1, 1);

    int left_limit = pill.left - LS(8);
    const std::wstring rel = FormatRelativeDays(ev.time_text);
    if (!rel.empty()) {
        const int rw = MeasureMixedMono(m, rel, TypeSize::Mini, false) + LS(4);
        if (left_limit - rw > row.left + LS(120)) {
            DrawMixedMono(m, RECT{left_limit - rw, row.top + LS(2), left_limit, row.top + LS(22)},
                          rel, TypeSize::Mini, false, theme::kSOutline, 2);
            left_limit -= rw + LS(8);
        }
    }

    // 反转信息层级：适用范围作主标题，事件类型作轻胶囊，等宽时间戳居副行
    const int tx = row.left + LS(18);
    const std::wstring scope_w = Utf8ToWide(ev.scope);
    const std::wstring label_w = Utf8ToWide(ev.label);
    const std::wstring primary = !scope_w.empty() ? scope_w : label_w;
    const bool show_tag = !scope_w.empty() && !label_w.empty() && scope_w != label_w;

    const int pri_w = (int)Measure(m, primary.c_str(), TypeSize::Body, true, theme::kSOnSurf).cx;
    const int tag_w =
        show_tag ? ((int)Measure(m, label_w.c_str(), TypeSize::Mini, false, theme::kSOutline).cx +
                    LS(12))
                 : 0;
    const int max_pri = std::max(LS(64), left_limit - tx - (show_tag ? tag_w + LS(6) : 0));
    const int draw_pri_w = std::min(pri_w + LS(2), max_pri);
    Txt(m, RECT{tx, row.top + LS(1), tx + draw_pri_w, row.top + LS(22)}, primary.c_str(),
        TypeSize::Body, true, theme::kSOnSurf, 0, 1);
    if (show_tag && tx + draw_pri_w + LS(6) + tag_w <= left_limit) {
        RECT tag_rc{tx + draw_pri_w + LS(6), row.top + LS(3),
                    tx + draw_pri_w + LS(6) + tag_w, row.top + LS(20)};
        FillRr(m, tag_rc, 5, dark ? RGB(0x21, 0x26, 0x33) : theme::kSInset);
        Txt(m, tag_rc, label_w.c_str(), TypeSize::Mini, false, theme::kSOutline, 1, 1);
    }

    DrawMixedMono(m, RECT{tx, row.top + LS(23), row.right, row.top + LS(42)},
                  Utf8ToWide(ev.time_text), TypeSize::Mini, false, theme::kSOnSurfVar, 0);
}

void PaintActiveResetCard(HDC m, const RECT& card, const AihotResetSource& source,
                          const AihotResetFeed& feed, bool embed_icons) {
    const bool dark = theme::UiIsDark();
    const bool hot = PtInRect(&card, g_cursor_pt) != FALSE;
    DrawObsidianCard(m, card, LS(14), dark, hot, 0, false, g_cursor_pt);

    const int left = card.left + LS(16);
    const int right = card.right - LS(16);
    const int hdr_t = card.top + LS(13);
    RECT badge = RC(left, hdr_t, LS(26), LS(26));
    PaintResetBadge(m, badge, source.slug, embed_icons);

    const RECT link{right - LS(72), hdr_t + LS(2), right, hdr_t + LS(24)};
    DrawLink(m, link, L"重置日历 ↗", TypeSize::Mini, false, source.calendar_url);

    int title_r = link.left - LS(8);
    if (feed.status == AihotFetchStatus::RateLimited ||
        feed.status == AihotFetchStatus::Unavailable ||
        (feed.snapshot && feed.snapshot->verification_delayed)) {
        const wchar_t* warn = feed.status == AihotFetchStatus::RateLimited
                                  ? L"限频缓存"
                                  : (feed.status == AihotFetchStatus::Unavailable ? L"更新失败"
                                                                                  : L"核验延迟");
        const int ww = Measure(m, warn, TypeSize::Mini, false, theme::kSTertiary).cx + LS(12);
        if (title_r - ww > badge.right + LS(90)) {
            RECT wr{title_r - ww, hdr_t + LS(4), title_r, hdr_t + LS(22)};
            FillRr(m, wr, 9, Blend(theme::kSTertiary, theme::kSSurf, 32));
            Txt(m, wr, warn, TypeSize::Mini, false, theme::kSTertiary, 1, 1);
            title_r = wr.left - LS(6);
        }
    }

    const int title_l = badge.right + LS(10);
    const int tw = (int)Measure(m, source.name, TypeSize::Head, true, theme::kSOnSurf).cx;
    Txt(m, RECT{title_l, hdr_t, std::min(title_r, title_l + tw + LS(4)), hdr_t + LS(26)},
        source.name, TypeSize::Head, true, theme::kSOnSurf, 0, 1);
    const size_t ev_n = feed.snapshot ? feed.snapshot->events.size() : 0;
    wchar_t cnt_buf[16];
    swprintf_s(cnt_buf, L"%zu 条", ev_n);
    const int cw = MeasureMixedMono(m, cnt_buf, TypeSize::Mini, false) + LS(12);
    if (title_l + tw + LS(10) + cw <= title_r) {
        RECT cr{title_l + tw + LS(10), hdr_t + LS(4), title_l + tw + LS(10) + cw, hdr_t + LS(22)};
        FillRr(m, cr, 9, dark ? RGB(0x21, 0x26, 0x33) : theme::kSInset);
        DrawMixedMono(m, cr, cnt_buf, TypeSize::Mini, false, theme::kSOutline, 1);
    }

    HLinePx(m, left, right, card.top + LS(49),
            dark ? RGB(0x21, 0x27, 0x35) : theme::kSBorderSoft);

    const auto& events = feed.snapshot->events;
    const size_t vis_n = std::min(events.size(), size_t{2});
    int y = card.top + LS(58);
    for (size_t i = 0; i < vis_n; ++i) {
        PaintTimelineEvent(m, RECT{left, y, right, y + LS(48)}, events[i], i == 0,
                           i + 1 < vis_n);
        y += LS(56);
    }
}

void PaintCalmResetCard(HDC m, const RECT& card, const AihotResetSource& source,
                        const AihotResetFeed& feed, bool paused, bool embed_icons) {
    const bool dark = theme::UiIsDark();
    const bool hot = PtInRect(&card, g_cursor_pt) != FALSE;
    DrawObsidianCard(m, card, LS(14), dark, hot, 0, false, g_cursor_pt);

    const int left = card.left + LS(16);
    const int right = card.right - LS(16);
    const int cy = (card.top + card.bottom) / 2;

    RECT badge = RC(left, cy - LS(13), LS(26), LS(26));
    PaintResetBadge(m, badge, source.slug, embed_icons);

    const RECT link{right - LS(46), cy - LS(11), right, cy + LS(11)};
    DrawLink(m, link, L"日历 ↗", TypeSize::Mini, false, source.calendar_url);

    const wchar_t* pill_lbl = L"✓ 平静";
    COLORREF pill_fg = theme::kSOutline;
    const wchar_t* sub = L"近 7 天暂无重置公告或异常波动";
    if (!feed.snapshot) {
        if (paused) {
            pill_lbl = L"已暂停";
            pill_fg = theme::kSTertiary;
            sub = L"自动查询已暂停";
        } else if (feed.status == AihotFetchStatus::Fetching) {
            pill_lbl = L"检查中";
            pill_fg = theme::kSPrimary;
            sub = L"正在获取最新平台公告…";
        } else if (feed.status == AihotFetchStatus::Unavailable) {
            pill_lbl = L"暂不可用";
            pill_fg = theme::kSTertiary;
            sub = L"暂时无法连接数据源";
        } else if (feed.status == AihotFetchStatus::RateLimited) {
            pill_lbl = L"限频中";
            pill_fg = theme::kSTertiary;
            sub = L"AIHOT 限频，稍后自动重试";
        } else {
            pill_lbl = L"等待中";
            sub = L"等待首次拉取公告";
        }
    }
    const int pw = Measure(m, pill_lbl, TypeSize::Mini, false, pill_fg).cx + LS(14);
    RECT pr{link.left - LS(8) - pw, cy - LS(10), link.left - LS(8), cy + LS(10)};
    FillRr(m, pr, 10, dark ? RGB(0x1E, 0x23, 0x30) : theme::kSInset);
    Txt(m, pr, pill_lbl, TypeSize::Mini, false, pill_fg, 1, 1);

    const int tx = badge.right + LS(11);
    const int tr = pr.left - LS(8);
    Txt(m, RECT{tx, card.top + LS(12), tr, card.top + LS(32)}, source.name, TypeSize::Body, true,
        theme::kSOnSurf, 0, 1);
    Txt(m, RECT{tx, card.top + LS(33), tr, card.bottom - LS(10)}, sub, TypeSize::Mini, false,
        theme::kSOutline, 0, 1);
}

} // namespace

void PaintResetMonitor(HDC m, App* app, const RECT& content) {
    const bool dark = theme::UiIsDark();
    const bool paused = app->Cfg().query.pause;
    const bool alert_on = app->Cfg().notify.aihot_reset_reminder;
    const bool embed_icons = app->Cfg().display.embed_brand_icons;
    const auto& feeds = app->AihotFeeds();

    // 汇总最新来源核验时间（收敛至页头，避免 4 张卡底部重复 4 遍）
    std::string latest_ver;
    for (const auto& f : feeds) {
        if (f.snapshot && !f.snapshot->verified_at.empty() &&
            f.snapshot->verified_at > latest_ver) {
            latest_ver = f.snapshot->verified_at;
        }
    }

    // ---- 页头右侧操作：AIHOT ↗ / 立即检查 / 弹窗提醒开关胶囊 ----
    const int hdr_cy = content.top + LS(22);
    const RECT source_link{content.right - LS(64), hdr_cy - LS(12), content.right, hdr_cy + LS(12)};
    DrawLink(m, source_link, L"AIHOT ↗", TypeSize::Cap, false, "https://aihot.news/");

    const RECT chk_btn{source_link.left - LS(10) - LS(64), hdr_cy - LS(13),
                       source_link.left - LS(10), hdr_cy + LS(13)};
    {
        const bool hot = Hot(kWResetRefresh), dwn = Down(kWResetRefresh);
        FillRr(m, chk_btn, 13,
               dwn ? theme::kSSurfHigh2
                   : (hot ? (dark ? RGB(0x25, 0x2C, 0x3B) : theme::kSSurfHigh)
                          : (dark ? RGB(0x18, 0x1D, 0x28) : theme::kSSurf)));
        StrokeRr(m, chk_btn, 13, dark ? RGB(0x2B, 0x33, 0x45) : theme::kSCardBorder, 180, 1.0f);
        const int ic_sz = LS(12), gap = LS(5);
        const int txt_w = (int)Measure(m, L"检查", TypeSize::Mini, false, 0).cx;
        const int sx = (chk_btn.left + chk_btn.right - (ic_sz + gap + txt_w)) / 2;
        Icon(m, IcSync, RC(sx, hdr_cy - ic_sz / 2, ic_sz, ic_sz),
             hot ? theme::kSOnSurf : theme::kSOnSurfVar, 255, 1.5f);
        Txt(m, RECT{sx + ic_sz + gap, chk_btn.top, chk_btn.right - LS(4), chk_btn.bottom},
            L"检查", TypeSize::Mini, false, hot ? theme::kSOnSurf : theme::kSOnSurfVar, 0, 1);
        AddHit(chk_btn, kWResetRefresh);
    }

    const wchar_t* alert_txt = alert_on ? L"弹窗提醒已开启" : L"弹窗提醒已关闭";
    const COLORREF alert_col = alert_on ? (dark ? RGB(75, 247, 212) : theme::kSSecondary)
                                        : theme::kSOutline;
    const int aw = Measure(m, alert_txt, TypeSize::Mini, true, alert_col).cx + LS(28);
    const RECT alert_rc{chk_btn.left - LS(8) - aw, hdr_cy - LS(13), chk_btn.left - LS(8),
                        hdr_cy + LS(13)};
    {
        const bool hot = Hot(kWResetAlertChip);
        FillRr(m, alert_rc, 13,
               alert_on ? Blend(alert_col, dark ? RGB(0x0E, 0x12, 0x1B) : theme::kSbg, hot ? 48 : 30)
                        : (hot ? theme::kSSurfHigh : (dark ? RGB(0x18, 0x1D, 0x28) : theme::kSSurf)));
        StrokeRr(m, alert_rc, 13,
                 alert_on ? Blend(alert_col, dark ? RGB(0x0E, 0x12, 0x1B) : theme::kSbg, 110)
                          : (dark ? RGB(0x2B, 0x33, 0x45) : theme::kSCardBorder),
                 180, 1.0f);
        Dot(m, alert_rc.left + LS(11), hdr_cy, 5, alert_col);
        Txt(m, RECT{alert_rc.left + LS(19), alert_rc.top, alert_rc.right - LS(8), alert_rc.bottom},
            alert_txt, TypeSize::Mini, alert_on, alert_col, 0, 1);
        AddHit(alert_rc, kWResetAlertChip);
    }

    // ---- 页头左侧标题 + 统一核验水位副题 ----
    const int hdr_r = alert_rc.left - LS(12);
    Txt(m, RECT{content.left, content.top, hdr_r, content.top + LS(30)},
        L"平台重置公告", TypeSize::Num, true, theme::kSOnSurf, 0, 1);
    std::wstring sub = paused ? L"北京时间 · 查询已暂停" : L"北京时间 · 每 10 分钟自动检查";
    if (!latest_ver.empty()) sub += L" · 上次核验 " + Utf8ToWide(latest_ver);
    DrawMixedMono(m, RECT{content.left, content.top + LS(32), hdr_r, content.top + LS(50)}, sub,
                  TypeSize::Cap, false, paused ? theme::kSTertiary : theme::kSOutline, 0);

    // ---- 动态分组：有近期记录放顶部时间轴卡，平静平台收紧为底部紧凑状态条 ----
    std::vector<size_t> active_idx, calm_idx;
    for (size_t i = 0; i < feeds.size(); ++i) {
        if (feeds[i].snapshot && !feeds[i].snapshot->events.empty()) active_idx.push_back(i);
        else calm_idx.push_back(i);
    }

    const int gap = LS(14);
    const int split = (content.left + content.right - gap) / 2;
    int y = content.top + LS(64);

    if (!active_idx.empty()) {
        Txt(m, RECT{content.left + LS(2), y, content.right, y + LS(20)},
            L"近期有确认记录（近 7 天）", TypeSize::Mini, true, theme::kSOutline, 0, 1);
        y += LS(24);
        const int card_h = LS(174);
        for (size_t k = 0; k < active_idx.size(); ++k) {
            const int row_y = y + (int)(k / 2) * (card_h + gap);
            const RECT card = (k % 2 == 0) ? RECT{content.left, row_y, split, row_y + card_h}
                                           : RECT{split + gap, row_y, content.right, row_y + card_h};
            const size_t idx = active_idx[k];
            PaintActiveResetCard(m, card, kAihotResetSources[idx], feeds[idx], embed_icons);
        }
        const int rows = (int)((active_idx.size() + 1) / 2);
        y += rows * card_h + (rows - 1) * gap + LS(20);
    }

    if (!calm_idx.empty()) {
        Txt(m, RECT{content.left + LS(2), y, content.right, y + LS(20)},
            active_idx.empty() ? L"监控中的平台（近 7 天）" : L"近 7 天运行平稳（无临时公告）",
            TypeSize::Mini, true, theme::kSOutline, 0, 1);
        y += LS(24);
        const int calm_h = LS(68);
        for (size_t k = 0; k < calm_idx.size(); ++k) {
            const int row_y = y + (int)(k / 2) * (calm_h + gap);
            const RECT card = (k % 2 == 0) ? RECT{content.left, row_y, split, row_y + calm_h}
                                           : RECT{split + gap, row_y, content.right, row_y + calm_h};
            const size_t idx = calm_idx[k];
            PaintCalmResetCard(m, card, kAihotResetSources[idx], feeds[idx], paused, embed_icons);
        }
    }
}

} // namespace qb
