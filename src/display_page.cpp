// display_page.cpp — 显示与系统设置页绘制（P2：所见即所得迷你任务栏沙箱 + 3 档密度预设 +
// 折叠式高级外观微调 + 原地直操定位模式；100% 即改即存、零抽象 X/Y 滑杆）。
#include "tray_ui_internal.hpp"
#include "app.hpp"
#include "provider_icons.hpp"
#include "providers.hpp"
#include "util.hpp"
#include <cmath>
#include <cstdio>
#include <ctime>

namespace qb {

using ui::DispLayout;

bool g_disp_adv_open = false; // 默认折叠高级外观微调，首次进入页面零压迫感

// 常驻显示开启后的 3 形态表（绘制与点击分发共用防漂移）
const ModeDef kHudModes[3] = {
    {DisplayMode::Embed, L"任务栏内嵌",
     L"直接融入 Windows 11 任务栏，支持单行/双行、原厂图标与点击快览", true},
    {DisplayMode::Free, L"桌面浮条",
     L"悬浮文字条 · 可吸附任务栏上缘 · 支持原地直操拖动定位", false},
    {DisplayMode::Rings, L"圆环仪表",
     L"任务栏上方高对比度环形仪表 · 剩余比例一眼可辨", false},
};

// 刷新频率 4 档
const FreqPreset kFreqPresets[4] = {
    {60, false, L"1分钟"},
    {180, false, L"3分钟"},
    {300, false, L"5分钟"},
    {900, true, L"15分·节能"},
};

int ActiveFreqPresetIdx(const QueryConfig& q) {
    if (q.power_save || q.interval_sec >= 600) return 3;
    if (q.interval_sec <= 90) return 0;
    if (q.interval_sec <= 240) return 1;
    return 2;
}

// 金额类全局预警档位（CNY）
const double kCnyPresets[7] = {1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0};

int NearestCnyPresetIdx(double v) {
    int best = 2;
    double best_d = 1e9;
    for (int i = 0; i < 7; ++i) {
        double d = std::fabs(v - kCnyPresets[i]);
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    return best;
}

DispLayout ComputeDisp(const RECT& content) {
    ui::DispPageIn in;
    in.mode = g_draft.cfg.display.mode;
    in.notify_enabled = g_draft.cfg.notify.enabled;
    in.reset_reminder = g_draft.cfg.notify.reset_reminder;
    in.snap = g_draft.cfg.display.bar_snap;
    in.embed_brand_icons = g_draft.cfg.display.embed_brand_icons;
    in.adv_open = g_disp_adv_open;
    in.scroll = g_dscroll;
    return ui::ComputeDispLayout(in, content, g_layout_dpi, g_dscroll);
}

void SyncDraftDisplay(const DisplayConfig& disp) { g_draft.cfg.display = disp; }

// ---------- 所见即所得迷你 Win11 任务栏实时沙箱预览 ----------
static void PaintMiniTaskbarSandbox(HDC m, App* app, const RECT& box, const DisplayConfig& dc) {
    // 背景：柔和桌面壁纸渐变感（按文字色模式或当前主题自动衬托反差）
    const bool dark_bar = dc.text_color_mode == 1
                              ? true
                              : (dc.text_color_mode == 2 ? false : theme::UiIsDark());
    const COLORREF desk_bg = dark_bar ? RGB(0x0D, 0x15, 0x26) : RGB(0xD8, 0xE5, 0xF5);
    const COLORREF bar_bg = dark_bar ? RGB(0x16, 0x1D, 0x2B) : RGB(0xEE, 0xF3, 0xFA);
    const COLORREF bar_bd = dark_bar ? RGB(0x2C, 0x36, 0x4A) : RGB(0xC5, 0xD2, 0xE4);
    const COLORREF bar_fg = dark_bar ? RGB(0xF1, 0xF5, 0xF9) : RGB(0x18, 0x20, 0x2E);
    const COLORREF bar_mut = dark_bar ? RGB(0x8A, 0x97, 0xAD) : RGB(0x5E, 0x6B, 0x80);

    FillRr(m, box, 12, desk_bg);
    StrokeRr(m, box, 12, theme::kSCardBorder, 200, 1.0f);

    // 左上角轻标签：实时效果预览
    Txt(m, RECT{box.left + LS(12), box.top + LS(6), box.left + LS(180), box.top + LS(22)},
        L"实时桌面 / 任务栏预览", theme::TypeSize::Mini, true, bar_mut, 0, 1);

    // 底部 38 DIP Win11 模拟任务栏条
    const int bar_h = LS(38);
    RECT bar{box.left + LS(1), box.bottom - bar_h, box.right - LS(1), box.bottom - LS(1)};
    SetDCBrushColor(m, bar_bg);
    FillRect(m, &bar, (HBRUSH)GetStockObject(DC_BRUSH));
    HLinePx(m, bar.left, bar.right, bar.top, bar_bd);

    // 模拟 Win11 开始按钮（四宫格蓝块）+ 几个居中应用图标占位
    const int mid_x = (bar.left + bar.right) / 2;
    const int ic_y = bar.top + (bar_h - LS(18)) / 2;
    {
        // 开始四宫格
        const int sx = mid_x - LS(46);
        const int sq = LS(7), sg = LS(2);
        COLORREF wblue = RGB(0x3B, 0x9E, 0xFF);
        FillRr(m, RC(sx, ic_y, sq, sq), 1, wblue);
        FillRr(m, RC(sx + sq + sg, ic_y, sq, sq), 1, wblue);
        FillRr(m, RC(sx, ic_y + sq + sg, sq, sq), 1, wblue);
        FillRr(m, RC(sx + sq + sg, ic_y + sq + sg, sq, sq), 1, wblue);
        // 3 个中性系统应用占位方块
        for (int k = 0; k < 3; ++k) {
            int ax = mid_x - LS(16) + k * LS(26);
            FillRr(m, RC(ax, ic_y + LS(1), LS(16), LS(16)), 4,
                   Blend(bar_mut, bar_bg, 90));
        }
    }
    // 右侧模拟托盘 + 实时本地时钟
    wchar_t clk[16] = L"12:00";
    {
        time_t now_t = (time_t)NowUnix();
        struct tm ltm{};
        if (localtime_s(&ltm, &now_t) == 0)
            swprintf_s(clk, L"%02d:%02d", ltm.tm_hour, ltm.tm_min);
    }
    Txt(m, RECT{bar.right - LS(56), bar.top, bar.right - LS(10), bar.bottom}, clk,
        theme::TypeSize::Mini, false, bar_fg, 2, 1, theme::kFontMono);
    RECT tray_ic = RC(bar.right - LS(76), bar.top + (bar_h - LS(16)) / 2, LS(16), LS(16));
    DrawLogo(m, tray_ic);

    // 采集实时预览数据（优先真实钉在任务栏的账户；零账户时用拟真示例）
    struct DemoSlot {
        AccountType type;
        wchar_t badge;
        std::wstring name;
        std::wstring val_win;
        std::wstring ring_center;
        COLORREF val_color;
        int pct;
    };
    std::vector<DemoSlot> slots;
    if (app) {
        const auto views = app->HudAccountViews();
        DisplayOptions opt;
        opt.dark_text = !dark_bar;
        opt.low_quota_color = dc.low_quota_color;
        opt.brand_color_names = dc.brand_color_names;
        opt.embed_show_windows = dc.embed_show_windows;
        opt.low_percent_threshold = app->Cfg().notify.kimi_threshold_pct;
        opt.low_money_cny = app->Cfg().notify.deepseek_threshold_cny;
        const auto emb = BuildEmbedItems(views, opt, NowUnix(), NowMono(),
                                         app->Cfg().EffectiveIntervalSec());
        const auto rng = BuildRingItems(views, opt, NowUnix(), NowMono(),
                                        app->Cfg().EffectiveIntervalSec());
        for (size_t i = 0; i < emb.size() && i < 3; ++i) {
            DemoSlot ds;
            ds.type = emb[i].type;
            ds.badge = i < rng.size() ? rng[i].badge : ProviderBadgeOf(ds.type);
            ds.name = emb[i].name;
            for (size_t k = 0; k < emb[i].values.size(); ++k) {
                if (k) ds.val_win += L" ";
                ds.val_win += emb[i].values[k].text;
            }
            ds.ring_center = i < rng.size() ? rng[i].center : L"—";
            ds.val_color = !emb[i].values.empty() ? emb[i].values[0].color : bar_fg;
            ds.pct = i < rng.size() ? rng[i].arc_percent : 72;
            slots.push_back(std::move(ds));
        }
    }
    if (slots.empty()) {
        COLORREF c_ok = bar_fg;
        COLORREF c_low = dc.low_quota_color ? RGB(0xFB, 0xBF, 0x24) : bar_fg;
        slots.push_back({AccountType::Antigravity, L'A', L"Antigravity",
                         dc.embed_show_windows ? L"5h 72%" : L"72%", L"72%", c_ok, 72});
        slots.push_back({AccountType::Glm, L'G', L"GLM",
                         dc.embed_show_windows ? L"5h 18%" : L"18%", L"18%", c_low, 18});
        slots.push_back({AccountType::Deepseek, L'D', L"DeepSeek", L"¥21.8", L"¥21", c_ok, -1});
    }

    if (dc.mode == DisplayMode::TrayOnly) {
        // 仅托盘：在托盘图标旁画高亮焦点圈与说明胶囊
        StrokeRr(m, RECT{tray_ic.left - LS(3), tray_ic.top - LS(3), tray_ic.right + LS(3),
                         tray_ic.bottom + LS(3)},
                 6, theme::kSPrimary, 230, 1.4f);
        RECT tip = RC(bar.right - LS(216), box.top + LS(16), LS(196), LS(24));
        FillRr(m, tip, 12, Blend(theme::kSPrimary, desk_bg, 45));
        StrokeRr(m, tip, 12, theme::kSPrimary, 170, 1.0f);
        Txt(m, tip, L"仅系统托盘 · 单击或按 Alt+Q 快览", theme::TypeSize::Mini, true,
            dark_bar ? theme::kSOnSurf : theme::kSPrimary, 1, 1);
        return;
    }

    if (dc.mode == DisplayMode::Rings) {
        // 圆环仪表：悬停在模拟任务栏右上角上方
        const int rd = LS(30);
        const int gap = LS(8);
        const int n = (int)slots.size();
        const int total_w = n * rd + (n - 1) * gap + LS(16);
        RECT pill{bar.right - LS(18) - total_w, bar.top - LS(6) - (rd + LS(10)),
                  bar.right - LS(18), bar.top - LS(6)};
        FillRr(m, pill, 10, RGB(0x12, 0x17, 0x24), 230);
        StrokeRr(m, pill, 10, theme::kSCardBorder, 190, 1.0f);
        for (int i = 0; i < n; ++i) {
            const float cx = (float)(pill.left + LS(8) + i * (rd + gap) + rd / 2);
            const float cy = (float)((pill.top + pill.bottom) / 2);
            const COLORREF ac = slots[i].pct >= 0 && slots[i].pct <= 20 && dc.low_quota_color
                                    ? RGB(0xFB, 0xBF, 0x24)
                                    : ProviderOpsOf(slots[i].type).brand_color;
            theme::DrawRingPx(m, cx, cy, (float)rd, LSf(3.0f),
                              slots[i].pct < 0 ? 100.0f : (float)slots[i].pct,
                              RGB(0x2B, 0x33, 0x44), ac, 255);
            const std::wstring& ctr = slots[i].ring_center;
            Txt(m, RC((int)cx - rd / 2, (int)cy - LS(8), rd, LS(16)), ctr.c_str(),
                theme::TypeSize::Mini, true, RGB(0xF1, 0xF5, 0xF9), 1, 1);
        }
        return;
    }

    if (dc.mode == DisplayMode::Free) {
        // 桌面浮条：悬浮在模拟任务栏上方（单行/双行实时联动）
        const int bh = dc.two_lines ? LS(34) : LS(24);
        const int bw = LS(250);
        RECT fl{dc.bar_snap ? (bar.right - LS(18) - bw) : (box.left + LS(180)),
                bar.top - LS(8) - bh, 0, bar.top - LS(8)};
        fl.right = fl.left + bw;
        FillRr(m, fl, 7, Blend(bar_bg, desk_bg, 160), 210);
        StrokeRr(m, fl, 7, Blend(theme::kSPrimary, bar_bd, 120), 170, 1.0f);
        std::wstring l1 = slots[0].name + L" " + slots[0].val_win;
        std::wstring l2 = slots.size() > 1 ? (slots[1].name + L" " + slots[1].val_win) : L"";
        if (dc.two_lines && !l2.empty()) {
            Txt(m, RECT{fl.left + LS(8), fl.top + LS(2), fl.right - LS(8), fl.top + bh / 2},
                l1.c_str(), theme::TypeSize::Mini, false, bar_fg, 0, 1);
            Txt(m, RECT{fl.left + LS(8), fl.top + bh / 2, fl.right - LS(8), fl.bottom - LS(2)},
                l2.c_str(), theme::TypeSize::Mini, false, slots[1].val_color, 0, 1);
        } else {
            std::wstring flat = l2.empty() ? l1 : (l1 + L"   " + l2);
            Txt(m, RECT{fl.left + LS(8), fl.top, fl.right - LS(8), fl.bottom}, flat.c_str(),
                theme::TypeSize::Mini, false, bar_fg, 0, 1);
        }
        return;
    }

    // 任务栏内嵌模式：嵌入在开始按钮左侧（动态按文本宽分列，不截断 5h/7d）
    const int n = (int)slots.size();
    int sx = bar.left + LS(16);
    const int max_r = mid_x - LS(54);
    std::vector<int> col_ws;
    int total_w = 0;
    for (int i = 0; i < n; ++i) {
        SIZE vs = Measure(m, slots[i].val_win.c_str(), theme::TypeSize::Mini, true, bar_fg);
        SIZE ns = dc.embed_show_names && !dc.embed_brand_icons
                      ? Measure(m, slots[i].name.c_str(), theme::TypeSize::Mini, false, bar_fg)
                      : SIZE{LS(18), 0};
        int cw = std::max<int>(LS(42), (int)std::max(vs.cx, ns.cx) + LS(12));
        if (sx + total_w + cw > max_r) break;
        col_ws.push_back(cw);
        total_w += cw + LS(4);
    }
    if (dc.slot_interactive && total_w > 0) {
        FillRr(m, RECT{sx - LS(4), bar.top + LS(4), sx + total_w, bar.bottom - LS(4)}, 6,
               Blend(bar_fg, bar_bg, 22));
    }
    for (size_t i = 0; i < col_ws.size(); ++i) {
        const int cw = col_ws[i];
        RECT col{sx, bar.top + LS(3), sx + cw, bar.bottom - LS(3)};
        if (dc.embed_show_names) {
            if (dc.embed_brand_icons && ProviderIconReady(slots[i].type)) {
                const int isz = LS(13);
                DrawProviderIcon(m, slots[i].type,
                                 RC((col.left + col.right - isz) / 2, col.top + LS(1), isz, isz));
            } else {
                COLORREF nc = dc.brand_color_names ? ProviderOpsOf(slots[i].type).brand_color
                                                   : bar_fg;
                Txt(m, RECT{col.left, col.top, col.right, col.top + LS(15)}, slots[i].name.c_str(),
                    theme::TypeSize::Mini, false, nc, 1, 1);
            }
            Txt(m, RECT{col.left, col.top + LS(15), col.right, col.bottom},
                slots[i].val_win.c_str(), theme::TypeSize::Mini, true, slots[i].val_color, 1, 1);
        } else {
            Txt(m, col, slots[i].val_win.c_str(), theme::TypeSize::Mini, true, slots[i].val_color,
                1, 1);
        }
        sx += cw + LS(4);
    }
}

void PaintDisplay(HDC m, App* app, const RECT& content, HWND h) {
    (void)h;
    if (app) {
        g_draft.cfg = app->Cfg();
        g_draft.slot = app->Cfg().display.slot_offset_x_dip;
    }
    const DispLayout L = ComputeDisp(content);
    const AppConfig& d = g_draft.cfg;
    const int slot = g_draft.slot;
    const bool arranging = app && app->IsArrangeMode();

    // 页头（固定）
    int x0 = content.left, y0 = content.top;
    Txt(m, RC(x0, y0, LS(300), LS(28)), L"显示与系统", theme::TypeSize::Num, true,
        theme::kSOnSurf, 0, 0);
    Txt(m, RC(x0, y0 + LS(28), LS(500), LS(16)), L"所见即所得 · 所有更改实时生效并自动保存",
        theme::TypeSize::Cap, false, theme::kSOnSurfVar, 0, 0);

    const RECT vp{content.left, content.top + LS(50), content.right, content.bottom};
    SaveDC(m);
    IntersectClipRect(m, vp.left, vp.top, vp.right, vp.bottom);

    auto SecTitle = [&](const RECT& rc, const wchar_t* t) {
        if (rc.bottom <= rc.top) return;
        Txt(m, rc, t, theme::TypeSize::Body, true, theme::kSOnSurfVar, 0, 1);
    };
    auto CardBg = [&](const RECT& card) {
        if (card.bottom <= card.top) return;
        FillRr(m, card, 12, theme::kSSurf);
        StrokeRr(m, card, 12, theme::kSCardBorder, 180, 1.0f);
    };
    auto RowLabel = [&](const RECT& row, const wchar_t* t, bool dim = false) {
        Txt(m, RECT{row.left + LS(18), row.top, row.right - LS(16), row.bottom}, t,
            theme::TypeSize::Body, false, dim ? theme::kSOutline : theme::kSOnSurf, 0, 1);
    };
    auto Sep = [&](const RECT& prev_row, int left_inset = 18) {
        HLinePx(m, prev_row.left + LS(left_inset), prev_row.right - LS(16), prev_row.bottom,
                Blend(theme::kSOutlineVar, theme::kSSurf, 120));
    };
    auto Seg = [&](const RECT& box, int cells, int sel, int id_base,
                   const wchar_t* const* names) {
        FillRr(m, box, 8, theme::kSSurfLow2);
        const int bw = (box.right - box.left - LS(4)) / cells;
        for (int i = 0; i < cells; ++i) {
            RECT cell{box.left + LS(2) + i * bw, box.top + LS(2),
                      box.left + LS(2) + (i + 1) * bw, box.bottom - LS(2)};
            if (i == cells - 1) cell.right = box.right - LS(2);
            const bool on = i == sel;
            if (on) FillRr(m, cell, 6, theme::kSPrimCont);
            Txt(m, cell, names[i], theme::TypeSize::Cap, on,
                on ? theme::kSOnPrimCont : theme::kSOnSurfVar, 1, 1);
            AddHit(cell, id_base + i);
        }
    };

    int sec_i = 0;

    // ---- 0: 实时预览与形态预设 ----
    SecTitle(L.sec[sec_i], L"实时预览与密度预设");
    CardBg(L.card[sec_i]);
    ++sec_i;
    PaintMiniTaskbarSandbox(m, app, L.preview_box, d.display);

    // 3 档密度预设卡片
    {
        struct PresetInfo {
            const wchar_t* name;
            const wchar_t* desc;
            bool rec;
        };
        static const PresetInfo kP[3] = {
            {L"极简纯数", L"单行纯数字 · 极省宽度", false},
            {L"图标标准", L"原厂图标 + 5h/周标签", true},
            {L"圆环仪表", L"任务栏上方高对比环", false},
        };
        const int active_p = ui::ActiveDensityPresetIdx(d.display);
        for (int i = 0; i < 3; ++i) {
            const RECT& pr = L.preset[i];
            const bool sel = active_p == i;
            const bool hot = Hot(kWPreset0 + i);
            FillRr(m, pr, 10,
                   sel ? Blend(theme::kSPrimCont, theme::kSSurfLow2, 48)
                       : (hot ? theme::kSSurfHigh : theme::kSInset));
            StrokeRr(m, pr, 10, sel ? theme::kSPrimary : theme::kSCardBorder, sel ? 230 : 170,
                     sel ? 1.4f : 1.0f);
            Txt(m, RECT{pr.left + LS(12), pr.top + LS(12), pr.right - LS(36), pr.top + LS(32)},
                kP[i].name, theme::TypeSize::Body, true, sel ? theme::kSPrimary : theme::kSOnSurf,
                0, 1);
            if (sel) {
                Icon(m, IcCheck, RC(pr.right - LS(26), pr.top + LS(14), LS(14), LS(14)),
                     theme::kSPrimary, 255, 1.8f);
            } else if (kP[i].rec) {
                RECT rb = RC(pr.right - LS(44), pr.top + LS(13), LS(34), LS(17));
                FillRr(m, rb, 4, Blend(theme::kSPrimary, theme::kSSurf, 45));
                Txt(m, rb, L"推荐", theme::TypeSize::Mini, true, theme::kSPrimary, 1, 1);
            }
            Txt(m, RECT{pr.left + LS(12), pr.top + LS(36), pr.right - LS(10), pr.bottom - LS(8)},
                kP[i].desc, theme::TypeSize::Mini, false, theme::kSOutline, 0, 1);
            AddHit(pr, kWPreset0 + i);
        }
    }
    HLinePx(m, L.hud_row.left + LS(18), L.hud_row.right - LS(16), L.hud_row.top,
            Blend(theme::kSOutlineVar, theme::kSSurf, 120));
    RowLabel(L.hud_row, L"桌面 / 任务栏常驻显示 · 关闭后仅保留系统托盘");
    DrawToggle(m, L.hud_toggle, L.hud_on, theme::kSPrimCont, kWHudToggle);
    if (L.hud_on) {
        Sep(L.hud_row);
        RowLabel(L.mode_row, L"显示形态");
        static const wchar_t* const mnames[3] = {kHudModes[0].t, kHudModes[1].t, kHudModes[2].t};
        int msel = L.free ? 1 : (L.rings ? 2 : 0);
        Seg(L.mode_seg, 3, msel, kWMode0, mnames);
        Txt(m, RECT{L.mode_desc.left + LS(18), L.mode_desc.top, L.mode_desc.right - LS(16),
                    L.mode_desc.bottom - LS(4)},
            kHudModes[msel].d, theme::TypeSize::Cap, false, theme::kSOutline, 0, 1);
    }

    // ---- 1: 外观与主题（高级微调默认折叠） ----
    SecTitle(L.sec[sec_i], L"外观与主题");
    CardBg(L.card[sec_i]);
    ++sec_i;
    RowLabel(L.theme_label, L"主窗口主题");
    {
        static const wchar_t* const names[3] = {L"跟随系统", L"深色", L"浅色"};
        Seg(L.theme_seg, 3, d.ui_theme == 2 ? 2 : (d.ui_theme == 1 ? 1 : 0), kWTheme0, names);
    }
    Sep(L.theme_label);
    {
        const bool hot = Hot(kWAdvToggle);
        if (hot) FillRr(m, RECT{L.adv_toggle_row.left + LS(6), L.adv_toggle_row.top + LS(4),
                                L.adv_toggle_row.right - LS(6), L.adv_toggle_row.bottom - LS(4)},
                        8, theme::kSSurfHigh);
        const int cy = (L.adv_toggle_row.top + L.adv_toggle_row.bottom) / 2;
        Icon(m, L.adv_open ? IcChevronD : IcChevronR,
             RC(L.adv_toggle_row.left + LS(16), cy - LS(7), LS(14), LS(14)), theme::kSPrimary,
             255, 1.8f);
        Txt(m, RECT{L.adv_toggle_row.left + LS(36), L.adv_toggle_row.top,
                    L.adv_toggle_row.right - LS(110), L.adv_toggle_row.bottom},
            L"高级外观微调", theme::TypeSize::Body, true, theme::kSOnSurf, 0, 1);
        Txt(m, RECT{L.adv_toggle_row.right - LS(140), L.adv_toggle_row.top,
                    L.adv_toggle_row.right - LS(16), L.adv_toggle_row.bottom},
            L.adv_open ? L"收起细项" : L"字色 / 图标 / 点击穿透", theme::TypeSize::Mini, false,
            theme::kSOutline, 2, 1);
        AddHit(L.adv_toggle_row, kWAdvToggle);
    }
    if (L.adv_open) {
        RECT prev = L.adv_toggle_row;
        if (L.free) {
            Sep(prev);
            RowLabel(L.layout_label, L"浮条排版");
            {
                RECT box{L.seg_d.left - LS(2), L.seg_d.top - LS(2), L.seg_s.right + LS(2),
                         L.seg_s.bottom + LS(2)};
                static const wchar_t* const names[2] = {L"双行堆叠", L"单行紧凑"};
                Seg(box, 2, d.display.two_lines ? 0 : 1, kWLayout2, names);
            }
            Sep(L.layout_label);
            RowLabel(L.font_label, L"浮条字号");
            wchar_t fv[24];
            swprintf_s(fv, L"%d pt", d.display.font_size_pt);
            Txt(m, L.font_val, fv, theme::TypeSize::Body, false, theme::kSOnSurfVar, 1, 1);
            DrawIconBtn(m, L.font_dec, IcMinus, theme::kSOnSurf, kWFontDec, theme::kSSurfHigh,
                        theme::kSOnSurf, 16);
            DrawIconBtn(m, L.font_inc, IcPlus, theme::kSOnSurf, kWFontInc, theme::kSSurfHigh,
                        theme::kSOnSurf, 16);
            prev = L.font_label;
        }
        if (L.hud_on && !L.rings) {
            Sep(prev);
            RowLabel(L.color_label, L"常驻文字色");
            static const wchar_t* const names[3] = {L"自动感知", L"纯白高反差", L"深墨极简"};
            int sel_color = d.display.text_color_mode == 2 ? 2
                            : (d.display.text_color_mode == 1 ? 1 : 0);
            Seg(L.color_seg, 3, sel_color, kWColor0, names);
            prev = L.color_label;
        }
        if (L.hud_on) {
            Sep(prev);
            RowLabel(L.lowc_label, L"低额度变色 · 剩余不足变琥珀，耗尽变红");
            DrawToggle(m, L.lowc_toggle, d.display.low_quota_color, theme::kSTertCont, kWLowColor);
            prev = L.lowc_label;
        }
        Sep(prev);
        RowLabel(L.embicon_label, L"原厂图标 · 任务栏与卡片徽章改用厂商图标");
        DrawToggle(m, L.embicon_toggle, d.display.embed_brand_icons, theme::kSPrimCont, kWEmbIcons);
        prev = L.embicon_label;
        if (L.show_brand_color) {
            Sep(prev);
            RowLabel(L.brand_label, L"账户名品牌色 · 各平台专属品牌色");
            DrawToggle(m, L.brand_toggle, d.display.brand_color_names, theme::kSPrimCont,
                       kWBrandName);
            prev = L.brand_label;
        }
        if (L.embed) {
            Sep(prev);
            RowLabel(L.embname_label, L"嵌入条显示名称行 · 关闭后单行仅显示数值");
            DrawToggle(m, L.embname_toggle, d.display.embed_show_names, theme::kSSecondary,
                       kWEmbNames);
            Sep(L.embname_label);
            RowLabel(L.embwin_label, L"嵌入条窗口标签 · 5h / 周");
            DrawToggle(m, L.embwin_toggle, d.display.embed_show_windows, theme::kSSecondary,
                       kWEmbWindows);
            Sep(L.embwin_label);
            RowLabel(L.slot_click_label, L"嵌入条点击快览 · 点击任务栏条弹出浮层（关=纯穿透）");
            DrawToggle(m, L.slot_click_toggle, d.display.slot_interactive, theme::kSPrimCont,
                       kWSlotClick);
        }
    }

    // ---- 2: 位置定位（原地直操拖动，告别 0..2000 抽象坐标滑杆） ----
    if (L.pos_visible) {
        SecTitle(L.sec[sec_i], L"位置定位");
        CardBg(L.card[sec_i]);
        ++sec_i;
        {
            wchar_t summary[64];
            if (L.embed) swprintf_s(summary, L"当前偏移 %+d DIP", slot);
            else if (L.rings) swprintf_s(summary, L"任务栏上方 · 偏移 %+d DIP", d.display.bar_snap_x_dip);
            else if (d.display.bar_snap) swprintf_s(summary, L"已吸附任务栏 · 偏移 %+d DIP", d.display.bar_snap_x_dip);
            else swprintf_s(summary, L"桌面自由定位 (%d, %d)", d.display.free_pos_x_dip, d.display.free_pos_y_dip);
            Txt(m, RECT{L.pos_action_row.left + LS(18), L.pos_action_row.top + LS(8),
                        L.arrange_btn.left - LS(10), L.pos_action_row.top + LS(28)},
                arranging ? L"正在屏幕上拖动定位…" : L"屏幕直觉定位", theme::TypeSize::Body, true,
                arranging ? theme::kSPrimary : theme::kSOnSurf, 0, 1);
            Txt(m, RECT{L.pos_action_row.left + LS(18), L.pos_action_row.top + LS(28),
                        L.arrange_btn.left - LS(10), L.pos_action_row.bottom - LS(6)},
                summary, theme::TypeSize::Mini, false, theme::kSOutline, 0, 1, theme::kFontMono);
            DrawBtn(m, L.arrange_btn, arranging ? L"完成定位" : L"在屏幕上直接拖动位置",
                    arranging ? IcCheck : IcMove, arranging ? StylePrimary() : StyleSoft(),
                    kWArrangeStart, theme::TypeSize::Cap, arranging, 8, 14, 10);
            DrawBtn(m, L.arrange_reset_btn, L"重置默认", IcNone, StyleGhost(), kWArrangeReset,
                    theme::TypeSize::Cap);
        }
        RECT prev = L.pos_action_row;
        if (L.free) {
            Sep(prev);
            RowLabel(L.snap_row, L"吸附任务栏 · 靠近任务栏上缘自动磁吸");
            DrawToggle(m, L.snap_toggle, d.display.bar_snap, theme::kSPrimCont, kWBarSnap);
            prev = L.snap_row;
        }
        if (L.fine_slider_visible) {
            Sep(prev);
            RowLabel(L.big_val, L.embed ? L"水平精细微调" : L"吸附水平微调");
            const int cur_v = L.embed ? slot : d.display.bar_snap_x_dip;
            wchar_t bigv[24];
            swprintf_s(bigv, L"%+d DIP", cur_v);
            SIZE bv = Measure(m, bigv, theme::TypeSize::Body, true, theme::kSPrimary,
                              theme::kFontMono);
            Txt(m, RECT{L.b_zero.left - LS(14) - bv.cx - LS(8), L.big_val.top,
                        L.b_zero.left - LS(12), L.big_val.bottom},
                bigv, theme::TypeSize::Body, true, theme::kSPrimary, 2, 1, theme::kFontMono);
            DrawBtn(m, L.b_zero, L"置零", IcNone, StyleGhost(), kWPosZero, theme::TypeSize::Cap);
            DrawSlider(m, RECT{L.slider.left + LS(18), L.slider.top + LS(5),
                               L.slider.right - LS(16), L.slider.top + LS(31)},
                       -200, 200, cur_v, theme::kSPrimary,
                       L.embed ? kWPosSlider : kWBarSnapXSlider);
        }
        Icon(m, IcKeyboard, RC(L.pos_hint.left, L.pos_hint.top + LS(5), LS(14), LS(14)),
             theme::kSOutline, 255);
        Txt(m, RECT{L.pos_hint.left + LS(22), L.pos_hint.top, L.pos_hint.right, L.pos_hint.bottom},
            arranging ? L"蓝色虚线框已解锁：直接拖拽，松手即存；右键或按 Esc 退出定位模式"
                      : (L.embed ? L"点击「直接拖动位置」或用 Alt+←/→ 像素微移 · 即调即存"
                                 : L"点击「直接拖动位置」免按键拖拽，或按住 Ctrl 悬停随时拖动"),
            theme::TypeSize::Mini, false, arranging ? theme::kSPrimary : theme::kSOutline, 0, 1);
    }

    // ---- 3: 刷新与提醒 ----
    SecTitle(L.sec[sec_i], L"刷新与提醒");
    CardBg(L.card[sec_i]);
    ++sec_i;
    RowLabel(L.freq_label, L"账户额度刷新频率");
    {
        static const wchar_t* const fnames[4] = {kFreqPresets[0].label, kFreqPresets[1].label,
                                                 kFreqPresets[2].label, kFreqPresets[3].label};
        Seg(L.freq_seg, 4, ActiveFreqPresetIdx(d.query), kWFreq0, fnames);
    }
    Sep(L.freq_label);
    Txt(m, RECT{L.row_reset_rem.left + LS(18), L.row_reset_rem.top,
                L.reset_test_btn.left - LS(10), L.row_reset_rem.bottom},
        L"额度重置提醒 · 重置或耗尽恢复时弹窗通知", theme::TypeSize::Body, false,
        theme::kSOnSurf, 0, 1);
    DrawBtn(m, L.reset_test_btn, L"测试提醒", IcNone, StyleGhost(), kWResetTest,
            theme::TypeSize::Cap);
    DrawToggle(m, L.reset_rem_toggle, d.notify.reset_reminder, theme::kSSecondary, kWResetRem);
    if (L.reset_opts_visible) {
        Sep(L.row_reset_rem);
        {
            wchar_t trig_lbl[64];
            if (d.notify.reset_trigger == 1) {
                swprintf_s(trig_lbl, L"重置触发条件 · 低额按当前阈值（≤%d%%）判定",
                           d.notify.kimi_threshold_pct);
            } else {
                wcscpy_s(trig_lbl, L"重置触发条件");
            }
            Txt(m, RECT{L.row_reset_trig.left + LS(18), L.row_reset_trig.top,
                        L.reset_trig_seg.left - LS(10), L.row_reset_trig.bottom},
                trig_lbl, theme::TypeSize::Body, false, theme::kSOnSurf, 0, 1);
            static const wchar_t* const tnames[3] = {L"全部重置", L"低额/耗尽", L"仅耗尽"};
            Seg(L.reset_trig_seg, 3, std::min(std::max(d.notify.reset_trigger, 0), 2),
                kWResetTrig0, tnames);
        }
        Sep(L.row_reset_trig);
        {
            Txt(m, RECT{L.row_reset_mode.left + LS(18), L.row_reset_mode.top,
                        L.reset_mode_seg.left - LS(10), L.row_reset_mode.bottom},
                L"重置提醒方式 · 独立弹窗不受勿扰拦截", theme::TypeSize::Body, false,
                theme::kSOnSurf, 0, 1);
            static const wchar_t* const pnames[3] = {L"系统通知", L"独立弹窗", L"耗尽弹窗"};
            Seg(L.reset_mode_seg, 3, std::min(std::max(d.notify.reset_popup_mode, 0), 2),
                kWResetMode0, pnames);
        }
        Sep(L.row_reset_mode);
    } else {
        Sep(L.row_reset_rem);
    }
    RowLabel(L.row_aihot_reset, L"AIHOT 重置预告提醒 · 每 10 分钟检查，确认后收起");
    DrawToggle(m, L.aihot_reset_toggle, d.notify.aihot_reset_reminder, theme::kSSecondary,
               kWAihotResetRem);
    Sep(L.row_aihot_reset);
    RowLabel(L.row_notify, L"低额度预警 · 剩余不足时推送系统通知");
    DrawToggle(m, L.notify_toggle, d.notify.enabled, theme::kSTertCont, kWNotify);
    if (L.thr_visible) {
        Sep(L.row_notify);
        RowLabel(L.thr_k, L"周期类账户剩余 ≤（全局默认）");
        {
            wchar_t pv[20];
            swprintf_s(pv, L"%d%%", d.notify.kimi_threshold_pct);
            Txt(m, L.thr_k_val, pv, theme::TypeSize::Body, true, theme::kSTertiary, 1, 1,
                theme::kFontMono);
            DrawIconBtn(m, L.thr_k_dec, IcMinus, theme::kSOnSurf, kWThrPctDec, theme::kSSurfHigh,
                        theme::kSOnSurf, 16);
            DrawIconBtn(m, L.thr_k_inc, IcPlus, theme::kSOnSurf, kWThrPctInc, theme::kSSurfHigh,
                        theme::kSOnSurf, 16);
        }
        Sep(L.thr_k);
        RowLabel(L.thr_d, L"金额类账户余额 ≤（全局默认）");
        {
            wchar_t cv[24];
            swprintf_s(cv, L"¥%.0f", d.notify.deepseek_threshold_cny);
            Txt(m, L.thr_d_val, cv, theme::TypeSize::Body, true, theme::kSTertiary, 1, 1);
            DrawIconBtn(m, L.thr_d_dec, IcMinus, theme::kSOnSurf, kWThrCnyDec, theme::kSSurfHigh,
                        theme::kSOnSurf, 16);
            DrawIconBtn(m, L.thr_d_inc, IcPlus, theme::kSOnSurf, kWThrCnyInc, theme::kSSurfHigh,
                        theme::kSOnSurf, 16);
        }
    }

    // ---- 4: 启动与数据 ----
    SecTitle(L.sec[sec_i], L"启动与数据");
    CardBg(L.card[sec_i]);
    RowLabel(L.row_auto, L"开机自启动");
    DrawToggle(m, L.auto_toggle, d.query.autostart, theme::kSPrimCont, kWAutoStart);
    Sep(L.row_auto);
    {
        const bool hk_conflict = d.query.hotkey_enabled && app && !app->HotkeyRegistered();
        RowLabel(L.row_hotkey,
                 hk_conflict ? L"全局快览快捷键 · Alt+Q 已被其他程序占用"
                             : L"全局快览快捷键 · Alt+Q 随时呼出快览浮层");
        DrawToggle(m, L.hotkey_toggle, d.query.hotkey_enabled,
                   hk_conflict ? theme::kSTertCont : theme::kSPrimCont, kWHotkey);
    }
    Sep(L.row_hotkey);
    RowLabel(L.row_clear, L"清除本机配置 / 密钥 / 缓存 / 历史");
    {
        const bool hov = Hot(kWClearData), dwn = Down(kWClearData);
        if (hov || dwn)
            FillRr(m, L.clear_btn, 8,
                   Blend(theme::kSErrCont, theme::kSSurfLow, dwn ? 90 : 60));
        else
            StrokeRr(m, L.clear_btn, 8, Blend(theme::kSErrCont, theme::kSSurfLow, 150), 200,
                     1.0f);
        Icon(m, IcTrash,
             RC(L.clear_btn.left + LS(10),
                (L.clear_btn.top + L.clear_btn.bottom) / 2 - LS(7), LS(14), LS(14)),
             theme::kSError, 255);
        Txt(m, RECT{L.clear_btn.left + LS(28), L.clear_btn.top, L.clear_btn.right - LS(4),
                    L.clear_btn.bottom},
            L"清除数据", theme::TypeSize::Body, false, theme::kSError, 1, 1);
        AddHit(L.clear_btn, kWClearData);
    }

    RestoreDC(m, -1);
}

} // namespace qb
