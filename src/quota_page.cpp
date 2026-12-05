// quota_page.cpp — 额度页绘制（P2 紧凑等高卡片 + 续航赛跑条 + 次级模型池 + 环境雷达冷启动 +
// 底部已暂停折叠区；卡片内联设置与交互趋势图已升级至右侧 340 DIP 检查器抽屉）。
#include "tray_ui_internal.hpp"
#include "app.hpp"
#include <objidl.h> // GDI+ 头的前置要求
#include <gdiplus.h>
#include "providers.hpp"
#include "provider_icons.hpp"
#include "util.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace qb {

using ui::QuotaLayout;
using ui::QuotaCardR;

// 续航 vs 重置双轨赛跑条（P0.1）：左侧填充条=剩余额度，白色竖标=距重置剩余周期占比，
// 右侧直接给出零心算决策短语（稳撑至重置 / 安全垫仅剩 X / 预计提前 X 耗尽）。
static void DrawRunwayBar(HDC hdc, const RECT& rc, const RunwayStatus& rw, int alpha) {
    if (rw.verdict == RunwayVerdict::None || rc.bottom <= rc.top) return;
    FillRr(hdc, rc, 8, theme::kSInset);
    StrokeRr(hdc, rc, 8, theme::kSBorderSoft, 180, 1.0f);
    const COLORREF vc = ToneColor(rw.tone == DetailTone::Neutral ? DetailTone::Info : rw.tone);
    const int pad_x = LS(10);
    const int rw_w = rc.right - rc.left - pad_x * 2;
    const int bar_w = std::max(LS(72), rw_w * 48 / 100);
    const int cy = (rc.top + rc.bottom) / 2;
    const int bh = LS(6);
    RECT track{rc.left + pad_x, cy - bh / 2, rc.left + pad_x + bar_w, cy + bh / 2};
    FillRr(hdc, track, 3, theme::kSGridLine, alpha);
    if (rw.remaining_pct > 0.0f) {
        int fw = (int)std::round((double)bar_w * std::min(rw.remaining_pct, 100.0f) / 100.0);
        fw = std::max(fw, LS(4));
        RECT fill{track.left, track.top, std::min(track.left + fw, track.right), track.bottom};
        FillRr(hdc, fill, 3, vc, alpha);
    }
    // 重置时间占比刻度线（白色细竖标：油条超过刻度=余量高于剩余时间比例）
    if (rw.time_left_pct >= 0.0f) {
        int tx = track.left +
                 (int)std::round((double)bar_w * std::min(rw.time_left_pct, 100.0f) / 100.0);
        tx = std::min<int>(std::max<int>(tx, (int)track.left + 1), (int)track.right - 2);
        RECT tick{tx - 1, track.top - LS(3), tx + 1, track.bottom + LS(3)};
        SetDCBrushColor(hdc, theme::kSOnSurf);
        FillRect(hdc, &tick, (HBRUSH)GetStockObject(DC_BRUSH));
    }
    RECT lab{track.right + LS(10), rc.top, rc.right - pad_x, rc.bottom};
    Txt(hdc, lab, rw.summary.c_str(), theme::TypeSize::Mini, true, vc, 2, 1, nullptr, alpha);
}

// 次级池/拆账条（P0.2：Antigravity Claude/GPT 池、GLM 月度 MCP、DeepSeek 赠金/充值）
static void DrawSubPoolRow(HDC hdc, const RECT& rc, const DetailSubPool& sp, int alpha) {
    if (rc.bottom <= rc.top) return;
    FillRr(hdc, rc, 7, Blend(theme::kSInset, theme::kSSurf, 180));
    StrokeRr(hdc, rc, 7, theme::kSBorderSoft, 160, 1.0f);
    const COLORREF tc =
        sp.tone == DetailTone::Neutral ? theme::kSOnSurfVar : ToneColor(sp.tone);
    const int cy = (rc.top + rc.bottom) / 2;
    Dot(hdc, rc.left + LS(11), cy, 5, tc, alpha);
    RECT name_rc{rc.left + LS(20), rc.top, rc.left + LS(120), rc.bottom};
    Txt(hdc, name_rc, sp.name.c_str(), theme::TypeSize::Mini, true, theme::kSOnSurfVar, 0, 1,
        nullptr, alpha);
    RECT val_rc{name_rc.right + LS(4), rc.top, rc.right - LS(10), rc.bottom};
    Txt(hdc, val_rc, sp.summary.c_str(), theme::TypeSize::Mini, false, tc, 2, 1,
        IsAsciiText(sp.summary) ? theme::kFontMono : nullptr, alpha);
}

// 添加面板的类型 chips 序（与 g_q.add_type 对应）
const AccountType kAddTypes[ui::kAddTypeCount] = {AccountType::Kimi, AccountType::Codex,
                                                  AccountType::Glm, AccountType::Deepseek,
                                                  AccountType::Antigravity};
static const AccountType kRadarApiTypes[ui::kRadarApiCount] = {
    AccountType::Kimi, AccountType::Glm, AccountType::Deepseek};

const wchar_t* AddTypeLabel(int i) {
    switch (kAddTypes[i]) {
        case AccountType::Codex: return L"Codex";
        case AccountType::Glm: return L"GLM";
        case AccountType::Deepseek: return L"DeepSeek";
        case AccountType::Antigravity: return L"Antigravity";
        default: return L"Kimi Code";
    }
}
const wchar_t* AddTypeKeyPlaceholder(int i) {
    switch (kAddTypes[i]) {
        case AccountType::Deepseek: return L"请输入 sk-dsk-... 凭据密钥";
        case AccountType::Glm: return L"请输入智谱 bigmodel.cn API Key...";
        case AccountType::Codex: return L"";
        case AccountType::Antigravity: return L"";
        default: return L"请输入 sk-kimi-... 凭证密钥";
    }
}
const wchar_t* LocalCredentialStatus(AccountType t, bool ready, bool compact) {
    const bool ag = t == AccountType::Antigravity;
    if (compact) {
        if (ag) return ready ? L"hub 已就绪" : L"Antigravity 未运行";
        return ready ? L"auth.json 已就绪" : L"未登录 Codex";
    }
    if (ag) return ready ? L"免填 Key · 本机 Antigravity hub 已就绪（只读）"
                         : L"未运行 · 启动 Antigravity 并登录后自动连接";
    return ready ? L"免填 Key · ~/.codex/auth.json 已就绪（只读）"
                 : L"未就绪 · 终端运行 codex auth login 后自动读取";
}

// ComputeQuota：从 App 全量账户与 DetailCards 快照输入（单一来源，Paint 与 Relayout 同口径）
QuotaLayout ComputeQuota(App* app, const RECT& content) {
    ui::QuotaPageIn in;
    in.add_open = g_q.add_open;
    in.scroll = g_q.scroll;
    const auto all_cards = app->DetailCards(false);
    const auto& accs = app->Accounts();
    for (size_t i = 0; i < accs.size(); ++i) {
        const auto& st = accs[i];
        ui::QuotaCardIn c;
        c.active = st.cfg.enabled;
        if (i < all_cards.size()) {
            c.has_runway = all_cards[i].runway.verdict != RunwayVerdict::None;
            c.sub_pool_count = (int)all_cards[i].sub_pools.size();
        }
        in.cards.push_back(c);
    }
    return ui::ComputeQuotaLayout(in, content, g_layout_dpi, g_q.scroll);
}

void PaintQuotaCard(HDC m, App* app, HWND h, const RECT& card, const DetailCard& c,
                    QuotaCardR& r, int vis_i) {
    (void)h;
    const auto& accs = app->Accounts();
    const int ai = g_qlayout.vis_idx[vis_i];
    const AccountState& st = accs[ai];
    const bool selected = g_insp.Open() && g_insp.account_id == st.cfg.id;
    const int base = kWAccBase + vis_i * kAccStride;
    const int p = LS(18);
    const int alpha = c.dimmed ? 155 : 255;

    // ---- 卡体：选中蓝描边 / hover 提亮 ----
    const bool card_hot = PtInRect(&card, g_cursor_pt) != FALSE;
    FillRr(m, card, 14,
           selected ? Blend(theme::kSPrimCont, theme::kSSurf, 28)
                    : (card_hot ? theme::kSSurfHigh : theme::kSSurf));
    StrokeRr(m, card, 14,
             selected ? theme::kSPrimary
                      : (card_hot ? Blend(theme::kSCardBorder, theme::kSOnSurf, 45)
                                  : theme::kSCardBorder),
             selected ? 235 : 200, selected ? 1.5f : 1.0f);

    // ---- 头行：拖拽抓手 + 徽章 + 别名/类型章/副题 + 状态 chip + 单一三态胶囊 ----
    Icon(m, IcGrip, r.grip, card_hot ? theme::kSOnSurfVar : theme::kSOutlineVar,
         card_hot ? 220 : 110, 1.4f);

    RECT badge = RC(card.left + p, card.top + p, LS(40), LS(40));
    COLORREF bbg, bbr, bfg;
    BrandLook(c.badge, bbg, bbr, bfg);
    FillRr(m, badge, 10, bbg);
    StrokeRr(m, badge, 10, bbr, 170, 1.0f);
    if (app->Cfg().display.embed_brand_icons && ProviderIconReady(st.cfg.type)) {
        const int inset = LS(5);
        DrawProviderIcon(m, st.cfg.type,
                         RECT{badge.left + inset, badge.top + inset, badge.right - inset,
                              badge.bottom - inset});
    } else {
        wchar_t letter[2]{c.badge, 0};
        Txt(m, badge, letter, theme::TypeSize::Head, true, bfg, 1, 1);
    }
    int tx = badge.right + LS(12);

    // 单一三态胶囊（替代旧版「👁 + Toggle」双控；先注册命中，优先于拖拽热区）
    {
        const bool pinned = st.cfg.Scope() == AccountScope::Pinned;
        const bool sh = Hot(base + kAccScope), sd = Down(base + kAccScope);
        COLORREF sbg = pinned
                           ? Blend(theme::kSPrimCont, theme::kSSurf, sd ? 90 : (sh ? 65 : 42))
                           : (sd ? theme::kSSurfHigh2
                                 : (sh ? theme::kSSurfHigh : theme::kSSurfLow2));
        COLORREF sbr = pinned ? Blend(theme::kSPrimary, theme::kSSurf, 120) : theme::kSCardBorder;
        COLORREF sfg = pinned ? theme::kSPrimary : theme::kSOnSurfVar;
        FillRr(m, r.scope_btn, 13, sbg);
        StrokeRr(m, r.scope_btn, 13, sbr, 180, 1.0f);
        Icon(m, pinned ? IcPin : IcMonitor,
             RC(r.scope_btn.left + LS(8), (r.scope_btn.top + r.scope_btn.bottom) / 2 - LS(6),
                LS(12), LS(12)),
             sfg, 255, 1.5f);
        Txt(m, RECT{r.scope_btn.left + LS(23), r.scope_btn.top, r.scope_btn.right - LS(6),
                    r.scope_btn.bottom},
            pinned ? L"任务栏 ▾" : L"仅面板 ▾", theme::TypeSize::Mini, true, sfg, 0, 1);
        AddHit(r.scope_btn, base + kAccScope);
    }

    int hdr_right = r.scope_btn.left - LS(8);
    // 状态 chip：异常才发声；长异常文案收紧为紧凑徽章，且保证标题至少保留 108 DIP 不被压成 "Dee..."
    if (!c.status_text.empty() && c.status_tone != DetailTone::Ok) {
        std::wstring short_chip = c.status_text;
        if (st.snap.status == FetchStatus::AuthError) short_chip = L"密钥失效";
        else if (st.snap.status == FetchStatus::ProtocolError) short_chip = L"接口变化";
        else if (st.snap.status == FetchStatus::QueryRateLimited) short_chip = L"限频中";
        COLORREF ctone = ToneColor(c.status_tone);
        SIZE stx = Measure(m, short_chip.c_str(), theme::TypeSize::Mini, true, ctone);
        const int chip_h = LS(22);
        const int chip_w = stx.cx + LS(24);
        RECT chr{hdr_right - chip_w, card.top + p + LS(9), hdr_right,
                 card.top + p + LS(9) + chip_h};
        if (chr.left > tx + LS(108)) {
            FillRr(m, chr, 11, Blend(ctone, theme::kSSurf, 40));
            StrokeRr(m, chr, 11, Blend(ctone, theme::kSSurf, 120), 150, 1.0f);
            Dot(m, chr.left + LS(9), (chr.top + chr.bottom) / 2, 6, ctone, alpha);
            Txt(m, RECT{chr.left + LS(16), chr.top, chr.right - LS(5), chr.bottom},
                short_chip.c_str(), theme::TypeSize::Mini, true, ctone, 0, 1, nullptr, alpha);
            hdr_right = chr.left - LS(8);
        }
    }

    SIZE tsz = Measure(m, c.title.c_str(), theme::TypeSize::Head, true, theme::kSOnSurf);
    Txt(m, RECT{tx, card.top + p - LS(2), std::min<int>((int)(tx + tsz.cx + LS(6)), hdr_right),
                card.top + p + LS(20)},
        c.title.c_str(), theme::TypeSize::Head, true, theme::kSOnSurf, 0, 1, nullptr, alpha);
    {
        const wchar_t* tag = TypeTag(c.badge);
        SIZE gsz = Measure(m, tag, theme::TypeSize::Mini, true, bfg);
        RECT tchr{tx + tsz.cx + LS(8), card.top + p + LS(2),
                  tx + tsz.cx + LS(8) + gsz.cx + LS(14), card.top + p + LS(20)};
        if (tchr.right <= hdr_right) {
            FillRr(m, tchr, 4, bbg);
            StrokeRr(m, tchr, 4, bbr, 150, 1.0f);
            Txt(m, tchr, tag, theme::TypeSize::Mini, true, bfg, 1, 1, nullptr, alpha);
        }
    }
    Txt(m, RECT{tx, card.top + p + LS(20), hdr_right - LS(22), card.top + p + LS(38)},
        c.subtitle.c_str(), theme::TypeSize::Cap, false, theme::kSOutline, 0, 1, nullptr, alpha);
    // ⓘ 口径说明（先注册命中，优先于拖拽热区）
    RECT note_hit = RC(tx + Measure(m, c.subtitle.c_str(), theme::TypeSize::Cap, false,
                                    theme::kSOutline).cx +
                           LS(8),
                       card.top + p + LS(21), LS(18), LS(18));
    if (note_hit.right > hdr_right)
        note_hit = RC(hdr_right - LS(20), card.top + p + LS(21), LS(18), LS(18));
    Icon(m, IcInfo, RC(note_hit.left + LS(2), note_hit.top + LS(2), LS(14), LS(14)),
         Hot(base + kAccNote) ? theme::kSOnSurfVar : theme::kSOutline, alpha);
    AddHit(note_hit, base + kAccNote);
    r.note = note_hit;
    // 头部拖拽排序命中区（后注册：不抢 scope_btn 和 ⓘ 的点击）
    AddHit(r.drag_zone, base + kAccDrag);

    // ---- 核心数值区 ----
    const RECT& stats = r.stats;
    FillRr(m, stats, 12, theme::kSInset);
    StrokeRr(m, stats, 12, theme::kSBorderSoft, 200, 1.0f);
    const int mid = (stats.left + stats.right) / 2;
    if (!c.rows.empty()) {
        RECT vline{mid, stats.top + LS(12), mid + 1, stats.bottom - LS(12)};
        SetDCBrushColor(m, theme::kSBorderSoft);
        FillRect(m, &vline, (HBRUSH)GetStockObject(DC_BRUSH));
    }
    if (c.rows.empty()) {
        std::wstring tip = !c.note.empty() ? c.note : L"暂无额度窗口数据";
        Txt(m, RECT{stats.left + LS(14), stats.top, stats.right - LS(14), stats.bottom},
            tip.c_str(), theme::TypeSize::Cap, false, theme::kSOutline, 0, 1, nullptr, alpha);
    } else if (c.badge == L'D') {
        const DetailWindowRow& rw = c.rows[0];
        COLORREF vc = rw.tone == DetailTone::Neutral ? theme::kSOnSurf : ToneColor(rw.tone);
        Txt(m, RECT{stats.left + LS(14), stats.top + LS(10), mid - LS(10), stats.top + LS(24)},
            L"可用余额", theme::TypeSize::Mini, false, theme::kSOutline, 0, 0, nullptr, alpha);
        RECT cny{stats.left + LS(14) + LS(46), stats.top + LS(9),
                 stats.left + LS(14) + LS(46) + LS(30), stats.top + LS(23)};
        FillRr(m, cny, 3, theme::kSSurfHigh2);
        Txt(m, cny, L"CNY", theme::TypeSize::Mini, false, theme::kSOutline, 1, 1,
            theme::kFontMono, alpha);
        Txt(m, RECT{stats.left + LS(14), stats.top + LS(26), mid - LS(10), stats.bottom - LS(2)},
            rw.value_text.c_str(), theme::TypeSize::Num, true, vc, 0, 0, nullptr, alpha);
        std::wstring spend = c.spend_text;
        std::wstring spend_lab = L"今日消耗", spend_val = L"—";
        if (!spend.empty()) {
            size_t sp = spend.find(L' ');
            if (sp != std::wstring::npos) {
                spend_lab = spend.substr(0, sp);
                spend_val = spend.substr(sp + 1);
            } else {
                spend_val = spend;
            }
        }
        const int row_y[2] = {stats.top + LS(12), stats.top + LS(36)};
        RECT bill_row{mid + LS(16), row_y[0], stats.right - LS(14), row_y[0] + LS(16)};
        Txt(m, bill_row, spend_lab.c_str(), theme::TypeSize::Mini, false, theme::kSOutline, 0,
            0, nullptr, alpha);
        Txt(m, bill_row, spend_val.c_str(), theme::TypeSize::Mini, false, theme::kSOnSurf, 2,
            0, IsAsciiText(spend_val) ? theme::kFontMono : nullptr, alpha);
        RECT stat_row{mid + LS(16), row_y[1], stats.right - LS(14), row_y[1] + LS(16)};
        Txt(m, stat_row, L"账户状态", theme::TypeSize::Mini, false, theme::kSOutline, 0, 0,
            nullptr, alpha);
        const bool bill_ok = st.snap.status == FetchStatus::Ok;
        std::wstring bill_w =
            bill_ok ? std::wstring(L"正常") : Utf8ToWide(FetchStatusText(st.snap.status));
        COLORREF bill_c = bill_ok ? theme::kSSecondary : theme::kSTertiary;
        SIZE bs = Measure(m, bill_w.c_str(), theme::TypeSize::Mini, false, bill_c);
        Dot(m, stat_row.right - bs.cx - LS(12), (stat_row.top + stat_row.bottom) / 2, 6, bill_c,
            alpha);
        Txt(m, RECT{stat_row.right - bs.cx - LS(8), stat_row.top, stat_row.right, stat_row.bottom},
            bill_w.c_str(), theme::TypeSize::Mini, false, bill_c, 0, 0, nullptr, alpha);
    } else {
        const int cells = (int)c.rows.size() > 2 ? 2 : (int)c.rows.size();
        const int cell_w = (stats.right - stats.left) / cells;
        for (int i = 0; i < cells; ++i) {
            const DetailWindowRow& rw = c.rows[i];
            RECT cell{stats.left + i * cell_w, stats.top, stats.left + (i + 1) * cell_w,
                      stats.bottom};
            const int rd = LS(44);
            const int rcx = cell.left + LS(12) + rd / 2;
            const int rcy = (cell.top + cell.bottom) / 2;
            const bool critical =
                rw.tone == DetailTone::Warn && rw.ring_percent >= 0 && rw.ring_percent <= 5.0f;
            const DetailTone vis_tone =
                critical ? DetailTone::Bad
                         : (rw.tone == DetailTone::Neutral ? DetailTone::Ok : rw.tone);
            COLORREF arc = ToneColor(vis_tone);
            theme::DrawRingPx(m, (float)rcx, (float)rcy, (float)rd, LSf(3.5f), rw.ring_percent,
                              theme::kSGridLine, arc, alpha);
            Txt(m, RC(rcx - rd / 2, rcy - LS(9), rd, LS(18)), rw.label.c_str(),
                theme::TypeSize::Mini, false, arc, 1, 1,
                IsAsciiText(rw.label) ? theme::kFontMono : nullptr, alpha);
            const int vx = cell.left + LS(12) + rd + LS(14);
            std::wstring val = rw.value_text;
            std::wstring num = val, pct;
            if (!val.empty() && val.back() == L'%') {
                num = val.substr(0, val.size() - 1);
                pct = L"%";
            }
            SIZE ns = Measure(m, num.c_str(), theme::TypeSize::Num, true, theme::kSOnSurf);
            RECT nr{vx, rcy - LS(18), vx + ns.cx + LS(4), rcy + LS(10)};
            Txt(m, nr, num.c_str(), theme::TypeSize::Num, true, theme::kSOnSurf, 0, 1, nullptr,
                alpha);
            if (!pct.empty()) {
                Txt(m, RECT{nr.right, rcy - LS(16), nr.right + LS(18), rcy + LS(10)}, pct.c_str(),
                    theme::TypeSize::Cap, false, theme::kSOnSurfVar, 0, 1, nullptr, alpha);
            }
            if (critical) {
                RECT low_chip = RC(nr.right + LS(22), rcy - LS(13), LS(38), LS(20));
                FillRr(m, low_chip, 4, Blend(theme::kSError, theme::kSInset, 51));
                Txt(m, low_chip, L"触底", theme::TypeSize::Mini, true, theme::kSError, 1, 1);
            }
            COLORREF reset_c = critical ? theme::kSError : theme::kSOutline;
            std::wstring reset_t = RemainText(rw.reset_text);
            if (critical && reset_t.size() >= 2) reset_t = L"仅剩 " + reset_t.substr(2);
            Txt(m, RECT{vx, rcy + LS(12), cell.right - LS(10), rcy + LS(30)}, reset_t.c_str(),
                theme::TypeSize::Mini, false, reset_c, 0, 0, nullptr, alpha);
        }
    }

    // ---- 续航 vs 重置双轨赛跑条（P0.1） ----
    if (r.runway.bottom > r.runway.top && c.runway.verdict != RunwayVerdict::None)
        DrawRunwayBar(m, r.runway, c.runway, alpha);

    // ---- 次级池/拆账条（P0.2：Claude/GPT、月度 MCP、余额构成） ----
    for (int s = 0; s < r.sub_pool_n && s < (int)c.sub_pools.size(); ++s)
        DrawSubPoolRow(m, r.sub_pool[s], c.sub_pools[s], alpha);

    // ---- P2 紧凑页脚（左：控制台链接；右：「详情与设置 →」或「检查中」）----
    HLinePx(m, card.left + p, card.right - p, r.inspect_btn.top - LS(8), theme::kSBorderSoft);
    if (c.console_url) {
        RECT lr{card.left + p, r.inspect_btn.top, r.inspect_btn.left - LS(10),
                r.inspect_btn.bottom};
        DrawLink(m, lr, L"打开控制台 →", theme::TypeSize::Mini, false, c.console_url);
    } else if (!c.last_update.empty()) {
        Txt(m, RECT{card.left + p, r.inspect_btn.top, r.inspect_btn.left - LS(10),
                    r.inspect_btn.bottom},
            c.last_update.c_str(), theme::TypeSize::Mini, false, theme::kSOutline, 0, 1);
    }
    DrawBtn(m, r.inspect_btn, selected ? L"检查中 ✓" : L"详情与设置 →", IcNone,
            selected ? StylePrimary() : StyleSoft(), base + kAccSelect, theme::TypeSize::Mini,
            selected, 6);
    // 整卡点击热区（最后注册：不抢三态胶囊、ⓘ、拖拽区或外链；点卡身即可滑出右侧检查器）
    AddHit(card, base + kAccSelect);

    // ⓘ 悬停气泡（就地绘制，含口径说明 + 最后同步时间）
    std::wstring tip = c.note;
    if (!c.last_update.empty()) tip = tip.empty() ? c.last_update : tip + L"\n" + c.last_update;
    if (!tip.empty() && Hot(base + kAccNote))
        DrawNoteBubble(m, card, POINT{r.note.right, r.note.bottom}, tip);
}

// 零配置「环境雷达」冷启动空态绘制（P0.5）
static void PaintEnvironmentRadar(HDC m, App* app, const QuotaLayout& L) {
    const RECT& card = L.radar_card;
    const int pad = LS(24);
    FillRr(m, card, 16, theme::kSSurf);
    StrokeRr(m, card, 16, theme::kSCardBorder, 210, 1.0f);

    // 20 DIP Num 字号行高约 27 DIP，框高须 ≥ 30 DIP（防 GDI+ LineLimit 静默跳过）
    Txt(m, RECT{card.left + pad, card.top + pad, card.right - pad, card.top + pad + LS(30)},
        L"快速接入你的 AI 编程额度", theme::TypeSize::Num, true, theme::kSOnSurf, 0, 1);
    Txt(m,
        RECT{card.left + pad, card.top + pad + LS(32), card.right - pad,
             card.top + pad + LS(52)},
        L"自动探测本机免密服务，或直接粘贴任意平台 API Key 即刻上任务栏",
        theme::TypeSize::Cap, false, theme::kSOutline, 0, 1);

    // 区块 1：本机免密服务（Codex CLI & Antigravity）
    Txt(m, RECT{card.left + pad, L.radar_local[0].top - LS(22), card.right - pad,
                L.radar_local[0].top - LS(4)},
        L"本机免密直连 · 自动发现", theme::TypeSize::Cap, true, theme::kSOnSurfVar, 0, 1);

    const bool codex_ok = app->CodexAuthReady();
    const bool ag_ok = app->AntigravityHubReady();
    struct LocalRow {
        AccountType type;
        const wchar_t* title;
        const wchar_t* desc;
        bool ready;
        int btn_id;
    };
    const LocalRow locals[2] = {
        {AccountType::Codex, L"Codex · ChatGPT 订阅",
         codex_ok ? L"已检测到 ~/.codex/auth.json（免填 Key，只读）"
                  : L"未检测到登录态 · 终端运行 codex auth login 后自动读取",
         codex_ok, kWRadarCodex},
        {AccountType::Antigravity, L"Antigravity · Google AI 订阅",
         ag_ok ? L"检测到运行中的本机 hub（免填 Key，支持 Gemini & Claude/GPT 池）"
               : L"未运行 · 启动 Antigravity 并登录后约 1 分钟内自动连接",
         ag_ok, kWRadarAg},
    };
    for (int i = 0; i < 2; ++i) {
        const RECT& row = L.radar_local[i];
        FillRr(m, row, 10, theme::kSInset);
        StrokeRr(m, row, 10,
                 locals[i].ready ? Blend(theme::kSSecondary, theme::kSBorderSoft, 110)
                                 : theme::kSBorderSoft,
                 190, 1.0f);
        RECT badge = RC(row.left + LS(12), row.top + LS(10), LS(32), LS(32));
        COLORREF bbg, bbr, bfg;
        BrandLook(ProviderBadgeOf(locals[i].type), bbg, bbr, bfg);
        FillRr(m, badge, 8, bbg);
        if (ProviderIconReady(locals[i].type)) {
            const int ins = LS(4);
            DrawProviderIcon(m, locals[i].type,
                             RECT{badge.left + ins, badge.top + ins, badge.right - ins,
                                  badge.bottom - ins});
        } else {
            wchar_t ch[2]{ProviderBadgeOf(locals[i].type), 0};
            Txt(m, badge, ch, theme::TypeSize::Body, true, bfg, 1, 1);
        }
        const int tx = badge.right + LS(12);
        const int tr = L.radar_local_btn[i].left - LS(10);
        Txt(m, RECT{tx, row.top + LS(7), tr, row.top + LS(25)}, locals[i].title,
            theme::TypeSize::Body, true, theme::kSOnSurf, 0, 1);
        Dot(m, tx + LS(4), row.top + LS(36), 5,
            locals[i].ready ? theme::kSSecondary : theme::kSOutline);
        Txt(m, RECT{tx + LS(12), row.top + LS(27), tr, row.top + LS(45)}, locals[i].desc,
            theme::TypeSize::Mini, false,
            locals[i].ready ? theme::kSSecondary : theme::kSOutline, 0, 1);
        DrawBtn(m, L.radar_local_btn[i], locals[i].ready ? L"一键接入" : L"仍要添加",
                locals[i].ready ? IcCheck : IcPlus,
                locals[i].ready ? StylePrimary() : StyleGhost(), locals[i].btn_id,
                theme::TypeSize::Cap, locals[i].ready);
    }

    // 区块 2：粘贴 API Key 智能识别
    Txt(m, RECT{card.left + pad, L.radar_key.top - LS(22), card.right - pad,
                L.radar_key.top - LS(4)},
        L"粘贴 API Key · 自动识别平台（sk-kimi-... / 智谱 id.secret / DeepSeek sk-...）",
        theme::TypeSize::Cap, true, theme::kSOnSurfVar, 0, 1);
    FillRr(m, L.radar_key, 8, theme::kSSurfLow2);
    StrokeRr(m, L.radar_key, 8, theme::kSCardBorder, 200, 1.0f);
    Icon(m, IcLock,
         RC(L.radar_key.left + LS(12), (L.radar_key.top + L.radar_key.bottom) / 2 - LS(9),
            LS(18), LS(18)),
         theme::kSOutline, 255);
    DrawIconBtn(m, L.radar_key_eye, g_q.add_mask ? IcEye : IcEyeOff, theme::kSOnSurfVar,
                kWRadarKeyEye, theme::kSSurfHigh, theme::kSOnSurf, 16);
    DrawIconBtn(m, L.radar_key_clear, IcClear, theme::kSOnSurfVar, kWRadarKeyClear,
                theme::kSSurfHigh, theme::kSError, 16);

    static const wchar_t* const kApiLabels[ui::kRadarApiCount] = {L"Kimi Code", L"智谱 GLM",
                                                                  L"DeepSeek"};
    for (int i = 0; i < ui::kRadarApiCount; ++i) {
        const RECT& rc = L.radar_type[i];
        const bool sel = g_q.radar_type == i;
        FillRr(m, rc, 8, sel ? theme::kSPrimCont : theme::kSSurfHigh);
        if (!sel) StrokeRr(m, rc, 8, theme::kSCardBorder, 170, 1.0f);
        Txt(m, rc, kApiLabels[i], theme::TypeSize::Cap, sel,
            sel ? theme::kSOnPrimCont : theme::kSOnSurfVar, 1, 1);
        AddHit(rc, kWRadarType0 + i);
    }

    Txt(m, RECT{card.left + pad, L.radar_alias.top, card.left + pad + LS(48), L.radar_alias.bottom},
        L"别名", theme::TypeSize::Cap, false, theme::kSOnSurfVar, 0, 1);
    FillRr(m, L.radar_alias, 8, theme::kSSurfLow2);
    StrokeRr(m, L.radar_alias, 8, theme::kSBorderSoft, 180, 1.0f);

    if (!g_q.add_error.empty())
        Txt(m, L.radar_error, g_q.add_error.c_str(), theme::TypeSize::Cap, false, theme::kSError,
            0, 1);

    const AccountType rt = kRadarApiTypes[std::min(std::max(g_q.radar_type, 0),
                                                   ui::kRadarApiCount - 1)];
    wchar_t cl[128];
    swprintf_s(cl, L"去控制台获取 Key：%hs →", ProviderConsoleUrl(rt));
    DrawLink(m, L.radar_console, cl, theme::TypeSize::Cap, false, ProviderConsoleUrl(rt));
    DrawBtn(m, L.radar_create, L"接入并监控", IcCheck, StylePrimary(), kWRadarCreate,
            theme::TypeSize::Cap, true, 10);
}

void PaintQuota(HDC m, App* app, const RECT& content, HWND h) {
    g_cards = app->DetailCards(true); // 仅活动账户（enabled=true），与 L.vis_idx 同序
    g_qlayout = ComputeQuota(app, content);
    QuotaLayout& L = g_qlayout;
    const int y0 = content.top;

    // ---- 固定页头：异常优先单行决策摘要 + 刷新 + 添加卡片（页面标题已在顶部导航分段明示） ----
    {
        const auto& q = app->Cfg().query;
        int err_n = 0, warn_n = 0;
        int64_t min_reset = 0;
        for (const auto& c : g_cards) {
            if (c.status_tone == DetailTone::Bad || c.status_tone == DetailTone::Warn) ++err_n;
            if (c.runway.verdict == RunwayVerdict::WillDeplete ||
                c.runway.verdict == RunwayVerdict::Tight)
                ++warn_n;
            if (c.nearest_reset_sec > 0 &&
                (min_reset == 0 || c.nearest_reset_sec < min_reset))
                min_reset = c.nearest_reset_sec;
        }
        std::wstring sum_t;
        COLORREF cc = theme::kSSecondary;
        if (q.pause) {
            sum_t = L"查询已暂停";
            cc = theme::kSTertiary;
        } else if (L.empty_state) {
            sum_t = L"等待接入服务";
            cc = theme::kSPrimary;
        } else if (g_cards.empty()) {
            sum_t = L"全部账户已暂停";
            cc = theme::kSOutline;
        } else if (err_n > 0) {
            sum_t = std::to_wstring(err_n) + L" 项异常需处理";
            if (warn_n > 0) sum_t += L" · " + std::to_wstring(warn_n) + L" 项临近耗尽";
            cc = theme::kSError;
        } else if (warn_n > 0) {
            sum_t = std::to_wstring(warn_n) + L" 项临近耗尽";
            if (min_reset > 0)
                sum_t += L" · 最近重置 " +
                         Utf8ToWide(FormatRemainingZh(min_reset, min_reset <= 86400)) + L"后";
            cc = theme::kSTertiary;
        } else {
            sum_t = std::to_wstring(g_cards.size()) + L" 项监控中";
            if (min_reset > 0)
                sum_t += L" · 最近重置 " +
                         Utf8ToWide(FormatRemainingZh(min_reset, min_reset <= 86400)) + L"后";
            cc = theme::kSSecondary;
        }
        SIZE rs = Measure(m, sum_t.c_str(), theme::TypeSize::Cap, false, cc);
        const int max_chip_w = std::max(LS(100), (int)(L.summary_chip.right - L.summary_chip.left));
        const int cw_chip = std::min((int)rs.cx + LS(32), max_chip_w);
        RECT rchip = RC(L.summary_chip.left, y0 + LS(5), cw_chip, LS(24));
        FillRr(m, rchip, 12, Blend(cc, theme::kSbg, 30));
        StrokeRr(m, rchip, 12, Blend(cc, theme::kSbg, 115), 160, 1.0f);
        Dot(m, rchip.left + LS(11), (rchip.top + rchip.bottom) / 2, 6, cc);
        Txt(m, RECT{rchip.left + LS(20), rchip.top, rchip.right - LS(8), rchip.bottom},
            sum_t.c_str(), theme::TypeSize::Cap, false, cc, 0, 1);

        // 富余空间显示简洁刷新档位胶囊
        if (!L.empty_state && !q.pause) {
            const int fi = ActiveFreqPresetIdx(q);
            std::wstring ftxt = std::wstring(L"每 ") + kFreqPresets[fi].label;
            SIZE fs = Measure(m, ftxt.c_str(), theme::TypeSize::Cap, false, theme::kSOnSurfVar);
            int fx = rchip.right + LS(10);
            if (fx + fs.cx + LS(24) <= L.summary_chip.right) {
                RECT fchip = RC(fx, y0 + LS(5), fs.cx + LS(22), LS(24));
                FillRr(m, fchip, 12, theme::kSBorderSoft);
                StrokeRr(m, fchip, 12, theme::kSCardBorder, 150, 1.0f);
                Txt(m, fchip, ftxt.c_str(), theme::TypeSize::Cap, false, theme::kSOnSurfVar, 1, 1);
            }
        }
    }

    if (!L.empty_state) {
        DrawIconBtn(m, L.refresh_btn, IcSync, theme::kSOnSurfVar, kWRefresh, theme::kSSurfHigh2,
                    theme::kSOnSurf, 16);
        StrokeRr(m, L.refresh_btn, 10, theme::kSCardBorder, 210, 1.0f);
        DrawBtn(m, L.add_btn, L"添加卡片", IcPlus, StylePrimary(), kWAddCard,
                theme::TypeSize::Cap, true, 10);
    }

    // ---- 滚动视口裁剪 ----
    const RECT scroll_vp{content.left, content.top + LS(kQuotaHeadDip), content.right,
                         content.bottom};
    const RECT clip_vp{scroll_vp.left - LS(2), scroll_vp.top - LS(2), scroll_vp.right + LS(2),
                       scroll_vp.bottom + LS(2)};
    SaveDC(m);
    IntersectClipRect(m, clip_vp.left, clip_vp.top, clip_vp.right, clip_vp.bottom);
    g_hit_clip = scroll_vp;

    // 零账户：进入环境雷达零配置引导视图
    if (L.empty_state) {
        PaintEnvironmentRadar(m, app, L);
        g_hit_clip = RECT{};
        RestoreDC(m, -1);
        return;
    }

    // ---- 添加面板 ----
    if (g_q.add_open) {
        FillRr(m, L.add_panel, 16, theme::kSSurf);
        StrokeRr(m, L.add_panel, 16, theme::kSCardBorder, 200, 1.0f);
        Txt(m, RC(L.add_panel.left + LS(20), L.add_panel.top + LS(12), LS(160), LS(24)),
            L"新建账户卡片", theme::TypeSize::Head, true, theme::kSOnSurf, 0, 0);
        Txt(m, RC(L.add_panel.left + LS(148), L.add_panel.top + LS(16), LS(420), LS(18)),
            L"支持粘贴 Key 自动识别平台（Kimi / GLM / DeepSeek）", theme::TypeSize::Cap, false,
            theme::kSOutline, 0, 0);
        for (int i = 0; i < ui::kAddTypeCount; ++i) {
            const RECT& rc = L.ap_type[i];
            const bool taken =
                ProviderSingleCard(kAddTypes[i]) && app->Cfg().HasType(kAddTypes[i]);
            const bool sel = g_q.add_type == i && !taken;
            FillRr(m, rc, 8, taken ? theme::kSSurfLow2
                                   : (sel ? theme::kSPrimCont : theme::kSSurfHigh));
            if (!sel && !taken) StrokeRr(m, rc, 8, theme::kSCardBorder, 170, 1.0f);
            wchar_t lab[32];
            if (taken) swprintf_s(lab, L"%s 已存在", AddTypeLabel(i));
            else wcscpy_s(lab, AddTypeLabel(i));
            Txt(m, rc, lab, theme::TypeSize::Cap, sel,
                taken ? theme::kSOutline : (sel ? theme::kSOnPrimCont : theme::kSOnSurfVar),
                1, 1);
            if (!taken) AddHit(rc, kWAddType0 + i);
        }
        Txt(m, RC(L.add_panel.left + LS(20), L.ap_alias.top + LS(8), LS(52), LS(18)), L"别名",
            theme::TypeSize::Body, false, theme::kSOnSurfVar, 0, 0);
        FillRr(m, L.ap_alias, 8, theme::kSSurfLow2);
        const AccountType add_type = kAddTypes[g_q.add_type];
        if (ProviderUsesApiKey(add_type)) {
            Txt(m, RC(L.add_panel.left + LS(20), L.ap_key.top + LS(9), LS(52), LS(18)),
                L"API Key", theme::TypeSize::Body, false, theme::kSOnSurfVar, 0, 0);
            FillRr(m, L.ap_key, 8, theme::kSSurfLow2);
            Icon(m, IcLock, RC(L.ap_key.left + LS(12),
                               (L.ap_key.top + L.ap_key.bottom) / 2 - LS(9), LS(18), LS(18)),
                 theme::kSOutline, 255);
            DrawIconBtn(m, L.ap_key_eye, g_q.add_mask ? IcEye : IcEyeOff, theme::kSOnSurfVar,
                        kWAddKeyEye, theme::kSSurfHigh, theme::kSOnSurf, 16);
            DrawIconBtn(m, L.ap_key_copy, IcCopy, theme::kSOnSurfVar, kWAddKeyCopy,
                        theme::kSSurfHigh, theme::kSOnSurf, 16);
            DrawIconBtn(m, L.ap_key_clear, IcClear, theme::kSOnSurfVar, kWAddKeyClear,
                        theme::kSSurfHigh, theme::kSError, 16);
        } else {
            Txt(m, RC(L.add_panel.left + LS(20), L.ap_key.top + LS(9), LS(52), LS(18)), L"凭证",
                theme::TypeSize::Body, false, theme::kSOnSurfVar, 0, 0);
            FillRr(m, L.ap_key, 8, theme::kSSurfLow2, 120);
            const bool rd = add_type == AccountType::Antigravity ? app->AntigravityHubReady()
                                                                 : app->CodexAuthReady();
            Txt(m, RECT{L.ap_key.left + LS(12), L.ap_key.top, L.ap_key.right - LS(8),
                        L.ap_key.bottom},
                LocalCredentialStatus(add_type, rd, false), theme::TypeSize::Body, false,
                rd ? theme::kSSecondary : theme::kSTertiary, 0, 1);
        }
        if (!g_q.add_error.empty())
            Txt(m, L.ap_error, g_q.add_error.c_str(), theme::TypeSize::Body, false,
                theme::kSError, 0, 0);
        wchar_t cl[96];
        swprintf_s(cl, L"控制台：%hs →", ProviderConsoleUrl(add_type));
        DrawLink(m, L.ap_console, cl, theme::TypeSize::Body, false,
                 ProviderConsoleUrl(add_type));
        DrawBtn(m, L.ap_cancel, L"取消", IcNone, StyleGhost(), kWAddCancel);
        DrawBtn(m, L.ap_create, L"创建卡片", IcCheck, StylePrimary(), kWAddCreate);
    }

    // ---- 活动卡片网格 ----
    for (size_t i = 0; i < L.vis_idx.size() && i < g_cards.size(); ++i)
        PaintQuotaCard(m, app, h, L.cards[i], g_cards[i], L.cr[i], (int)i);

    // ---- 底部「已暂停监控」紧凑折叠区 ----
    if (!L.paused_idx.empty()) {
        FillRr(m, L.paused_box, 12, Blend(theme::kSSurfLow2, theme::kSbg, 140));
        StrokeRr(m, L.paused_box, 12, theme::kSBorderSoft, 170, 1.0f);
        wchar_t pt[64];
        swprintf_s(pt, L"已暂停监控（%d）· 不轮询、不占任务栏空间", (int)L.paused_idx.size());
        Txt(m, RECT{L.paused_box.left + LS(14), L.paused_box.top + LS(8),
                    L.paused_box.right - LS(14), L.paused_box.top + LS(26)},
            pt, theme::TypeSize::Cap, false, theme::kSOutline, 0, 1);
        const auto& accs = app->Accounts();
        for (size_t j = 0; j < L.paused_idx.size(); ++j) {
            const AccountState& st = accs[L.paused_idx[j]];
            const RECT& row = L.paused_rows[j];
            FillRr(m, row, 8, theme::kSSurf);
            StrokeRr(m, row, 8, theme::kSBorderSoft, 160, 1.0f);
            RECT badge = RC(row.left + LS(10), row.top + LS(8), LS(24), LS(24));
            COLORREF bbg, bbr2, bfg;
            BrandLook(ProviderBadgeOf(st.cfg.type), bbg, bbr2, bfg);
            FillRr(m, badge, 6, bbg, 160);
            wchar_t letter[2]{ProviderBadgeOf(st.cfg.type), 0};
            Txt(m, badge, letter, theme::TypeSize::Cap, true, bfg, 1, 1, nullptr, 180);
            std::wstring alias = Utf8ToWide(st.cfg.alias.empty()
                                                ? ProviderDefaultAlias(st.cfg.type)
                                                : st.cfg.alias);
            Txt(m, RECT{badge.right + LS(10), row.top, L.paused_resume[j].left - LS(10),
                        row.bottom},
                alias.c_str(), theme::TypeSize::Body, false, theme::kSOnSurfVar, 0, 1);
            DrawBtn(m, L.paused_resume[j], L"恢复监控", IcPin, StyleSoft(),
                    kWAccBase + (int)j * kAccStride + kAccResume, theme::TypeSize::Cap);
            DrawIconBtn(m, L.paused_del[j], IcTrash, theme::kSOutline,
                        kWAccBase + (int)j * kAccStride + kAccPausedDel, theme::kSErrCont,
                        theme::kSError, 14);
        }
    }

    // ---- 拖拽排序可视化（F3） ----
    if (g_drag_from >= 0 && g_drag_from < (int)L.vis_idx.size()) {
        StrokeRr(m, L.cards[g_drag_from], 16, theme::kSPrimary, 230, 1.8f);
        std::vector<int> others;
        for (int i2 = 0; i2 < (int)L.vis_idx.size(); ++i2)
            if (i2 != g_drag_from) others.push_back(i2);
        if (!others.empty() && g_drag_target >= 0) {
            int y;
            if (g_drag_target <= 0)
                y = L.cards[others.front()].top - LS(7);
            else if (g_drag_target >= (int)others.size())
                y = L.cards[others.back()].bottom + LS(7);
            else
                y = (L.cards[others[g_drag_target - 1]].bottom +
                     L.cards[others[g_drag_target]].top) /
                    2;
            y = std::max(y, (int)scroll_vp.top);
            RECT bar{content.left, y - LS(2), content.right, y + LS(2)};
            FillRr(m, bar, 2, theme::kSPrimary, 230);
            Dot(m, bar.left + LS(5), y, 8, theme::kSPrimary, 255);
        }
    }

    g_hit_clip = RECT{};
    RestoreDC(m, -1);
}

} // namespace qb
