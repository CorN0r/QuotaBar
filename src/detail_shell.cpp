// detail_shell.cpp — P2 主窗口壳：顶部整合胶囊分段导航（砍掉 224px 左侧栏）、
// 720×580 最小窗、右侧 340 DIP 滑出式账户检查器抽屉、交互趋势图十字准星、
// 原地直操定位模式与实时连接探活命令分发。
#include "tray_ui.hpp"
#include "tray_ui_internal.hpp"
#include "app.hpp"
#include "providers.hpp"
#include "log.hpp"
#include "util.hpp"
#include <shellapi.h>
#include <shellscalingapi.h>
#include <windowsx.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <stdio.h>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "gdiplus.lib")

namespace qb {

using ui::QuotaCardR;
using ui::QuotaLayout;
using ui::DispLayout;

const wchar_t* PageTitle(int page) {
    switch (page) {
        case kPageQuota: return L"额度看板";
        case kPageResetMonitor: return L"重置监控";
        case kPageDisplay: return L"显示与系统";
    }
    return L"";
}

int g_dscroll = 0; // 显示设置页滚动偏移（px；ComputeDisp 钳制后统一应用）
static int64_t g_detail_anim_start = 0;
static bool g_detail_anim_on = false;
static bool g_card_motion_on = false;

static void SetCardMotionTimer(HWND h, bool on) {
    if (!h) {
        g_card_motion_on = false;
        return;
    }
    if (on && !g_card_motion_on) {
        if (SetTimer(h, kTimerCardMotion, 16, nullptr)) g_card_motion_on = true;
    } else if (!on && g_card_motion_on) {
        KillTimer(h, kTimerCardMotion);
        g_card_motion_on = false;
    }
}

static void SyncDetailAnimTimer(HWND h, int page) {
    if (!h) {
        g_detail_anim_on = false;
        return;
    }
    const bool want = page == kPageQuota && IsWindowVisible(h) && !IsIconic(h) &&
                      theme::AnimationsEnabled();
    if (want && !g_detail_anim_on) {
        if (g_detail_anim_start == 0) g_detail_anim_start = NowMono();
        if (SetTimer(h, kTimerDetailAnim, 33, nullptr)) g_detail_anim_on = true;
    } else if (!want && g_detail_anim_on) {
        KillTimer(h, kTimerDetailAnim);
        g_detail_anim_on = false;
    }
}

// 统一工作区拆分：右侧检查器开启时左侧卡片区让出 340 DIP，绘制与 Relayout 单一来源
static void ComputeShellRects(int w, int h, int page, bool insp_open, RECT& content,
                              RECT& drawer) {
    const int top = LS(kTitleDip);
    if (page == kPageQuota && insp_open) {
        const int dw = std::min(LS(ui::kDrawerWDip), std::max(LS(260), w * 46 / 100));
        drawer = RECT{w - dw, top, w, h};
        content = RECT{LS(24), top + LS(18), w - dw - LS(20), h - LS(18)};
    } else {
        drawer = RECT{};
        content = RECT{LS(24), top + LS(18), w - LS(24), h - LS(18)};
    }
}

// =========================================================
// 窗口壳：48 DIP 整合标题栏（左品牌 + 中哑光玻璃分段导航 + 右窗口控制）
// =========================================================
void PaintTitleBar(HDC m, App* app, int client_w, int page) {
    const int th = LS(kTitleDip);
    const bool dark = theme::UiIsDark();
    const COLORREF bar_bg = dark ? RGB(0x10, 0x14, 0x1D) : theme::kSSurfLow;
    const COLORREF bar_div = dark ? RGB(0x22, 0x28, 0x36) : theme::kSCardBorder;
    RECT full{0, 0, client_w, th};
    SetDCBrushColor(m, bar_bg);
    FillRect(m, &full, (HBRUSH)GetStockObject(DC_BRUSH));
    HLinePx(m, 0, client_w, th - 1, bar_div);

    // 左侧：Logo + 无衬线字标 + 版本胶囊 + 异常/定位轻态胶囊
    RECT logo = RC(LS(16), (th - LS(22)) / 2, LS(22), LS(22));
    DrawLogo(m, logo);
    const SIZE title_sz = Measure(m, L"QuotaBar", theme::TypeSize::Head, true, theme::kSOnSurf);
    const int title_l = logo.right + LS(9);
    const int title_r = title_l + (int)title_sz.cx + LS(4);
    Txt(m, RECT{title_l, 0, title_r, th}, L"QuotaBar",
        theme::TypeSize::Head, true, theme::kSOnSurf, 0, 1);
    const std::wstring ver = AppVersionText();
    const int vw = (int)Measure(m, ver.c_str(), theme::TypeSize::Mini, false, theme::kSOutline,
                                theme::kFontMono)
                       .cx +
                   LS(12);
    RECT ver_rc = RC(title_r + LS(6), (th - LS(20)) / 2, vw, LS(20));
    FillRr(m, ver_rc, 6, dark ? RGB(0x19, 0x1E, 0x2A) : theme::kSInset);
    Txt(m, ver_rc, ver.c_str(), theme::TypeSize::Mini, false, theme::kSOutline, 1, 1,
        theme::kFontMono);

    // 居中：哑光磨砂玻璃分段导航（去高饱和纯蓝，选中态为玻璃浮块 + 薄荷光图标）
    const int nav_w = LS(342);
    const int nav_h = LS(34);
    const int nav_x = (client_w - nav_w) / 2;
    const int nav_y = (th - nav_h) / 2;
    RECT nav_box = RC(nav_x, nav_y, nav_w, nav_h);
    FillRr(m, nav_box, 11, dark ? RGB(0x0B, 0x0E, 0x15) : theme::kSInset);
    StrokeRr(m, nav_box, 11, bar_div, 200, 1.0f);
    const int nav_icons[kPageCount] = {IcDonut, IcCalendar, IcTune};
    const int cell_w = (nav_w - LS(6)) / kPageCount;
    for (int i = 0; i < kPageCount; ++i) {
        RECT cr{nav_box.left + LS(3) + i * cell_w, nav_box.top + LS(3),
                i == kPageCount - 1 ? (nav_box.right - LS(3))
                                    : (nav_box.left + LS(3) + (i + 1) * cell_w),
                nav_box.bottom - LS(3)};
        const int id = kWNav0 + i;
        const bool active = i == page;
        if (active) {
            theme::EnsureGdiplus();
            Gdiplus::Graphics g(m);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            const float x = (float)cr.left, y = (float)cr.top;
            const float w = (float)(cr.right - cr.left), h = (float)(cr.bottom - cr.top);
            const float rad = (float)LS(8);
            const float d = rad * 2.0f;
            Gdiplus::GraphicsPath p;
            p.AddArc(x, y, d, d, 180.0f, 90.0f);
            p.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
            p.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
            p.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
            p.CloseFigure();
            Gdiplus::LinearGradientBrush br(
                Gdiplus::PointF(x, y), Gdiplus::PointF(x, y + h),
                dark ? Gdiplus::Color(255, 42, 50, 66) : Gdiplus::Color(255, 255, 255, 255),
                dark ? Gdiplus::Color(255, 29, 35, 48) : Gdiplus::Color(255, 244, 248, 253));
            g.FillPath(&br, &p);
            Gdiplus::Pen rim(dark ? Gdiplus::Color(46, 255, 255, 255)
                                  : Gdiplus::Color(30, 15, 23, 42),
                             1.0f);
            g.DrawPath(&rim, &p);
        } else if (Hot(id)) {
            FillRr(m, cr, 8, dark ? RGB(0x18, 0x1D, 0x29) : theme::kSSurfHigh);
        }
        const COLORREF ic_fg = active ? (dark ? RGB(75, 247, 212) : theme::kSSecondary)
                                      : theme::kSOnSurfVar;
        const COLORREF tx_fg = active ? theme::kSOnSurf : theme::kSOnSurfVar;
        const int ic_sz = LS(13);
        const int ic_x = cr.left + LS(14);
        Icon(m, nav_icons[i], RC(ic_x, (cr.top + cr.bottom - ic_sz) / 2, ic_sz, ic_sz), ic_fg, 255,
             1.65f);
        Txt(m, RECT{ic_x + ic_sz + LS(6), cr.top, cr.right - LS(6), cr.bottom}, PageTitle(i),
            theme::TypeSize::Cap, active, tx_fg, 0, 1);
        AddHit(cr, id);
    }

    // 左侧状态徽标（仅暂停或定位中发声，且不与居中导航碰撞）
    if (app && (app->Cfg().query.pause || app->IsArrangeMode())) {
        const bool arr = app->IsArrangeMode();
        const wchar_t* live = arr ? L"定位中" : L"已暂停";
        const COLORREF lc = arr ? theme::kSPrimary : theme::kSTertiary;
        SIZE ls2 = Measure(m, live, theme::TypeSize::Mini, true, lc);
        const int px = ver_rc.right + LS(8);
        const int pw = ls2.cx + LS(24);
        if (px + pw + LS(10) < nav_box.left) {
            RECT lp = RC(px, (th - LS(22)) / 2, pw, LS(22));
            FillRr(m, lp, 11, Blend(lc, bar_bg, 42));
            StrokeRr(m, lp, 11, Blend(lc, bar_bg, 125), 160, 1.0f);
            Dot(m, lp.left + LS(9), (lp.top + lp.bottom) / 2, 5, lc);
            Txt(m, RECT{lp.left + LS(15), lp.top, lp.right - LS(6), lp.bottom}, live,
                theme::TypeSize::Mini, true, lc, 0, 1);
        }
    }

    // 右侧：最小化 / 最大化 / 关闭
    int right = client_w - LS(8);
    const int wy = (th - LS(28)) / 2;
    DrawIconBtn(m, RC(right - LS(32), wy, LS(32), LS(28)), IcClose, theme::kSOnSurfVar,
                kWClose, RGB(0xE1, 0x1D, 0x48), RGB(255, 255, 255), 14);
    right -= LS(34);
    DrawIconBtn(m, RC(right - LS(32), wy, LS(32), LS(28)),
                g_maximized ? IcRestore : IcMax, theme::kSOnSurfVar, kWMax, theme::kSSurfHigh,
                theme::kSOnSurf, 14);
    right -= LS(34);
    DrawIconBtn(m, RC(right - LS(32), wy, LS(32), LS(28)), IcMin, theme::kSOnSurfVar,
                kWMin, theme::kSSurfHigh, theme::kSOnSurf, 14);
}

// 回显提示条：窗口底部居中的短暂胶囊（瞬时，不注册命中）
void PaintEchoPill(HDC m, int client_w, int client_h) {
    if (g_echo.text.empty()) return;
    const int64_t remain = g_echo.until - NowMono();
    if (remain <= 0) return;
    const int alpha = remain < 300 ? (int)(255 * remain / 300) : 255;
    const COLORREF accent = g_echo.kind == kEchoOk    ? theme::kSSecondary
                            : g_echo.kind == kEchoErr ? theme::kSError
                                                      : theme::kSPrimary;
    SIZE ts = Measure(m, g_echo.text.c_str(), theme::TypeSize::Cap, false, theme::kSOnSurf);
    const int pw = ts.cx + LS(46), ph = LS(34);
    RECT pr{};
    pr.left = (client_w - pw) / 2;
    pr.right = pr.left + pw;
    pr.bottom = client_h - LS(26);
    pr.top = pr.bottom - ph;
    FillRr(m, pr, 17, Blend(theme::kSSurfHigh2, theme::kSbg, 242), alpha);
    StrokeRr(m, pr, 17, Blend(accent, theme::kSbg, 170), alpha, 1.0f);
    Dot(m, pr.left + LS(17), (pr.top + pr.bottom) / 2, 7, accent, alpha);
    Txt(m, RECT{pr.left + LS(29), pr.top, pr.right - LS(12), pr.bottom},
        g_echo.text.c_str(), theme::TypeSize::Cap, false, theme::kSOnSurf, 0, 1, nullptr,
        alpha);
}

void PaintDetail(HWND h, HDC hdc, const TrayUi* self) {
    RECT rc{};
    GetClientRect(h, &rc);
    static HDC mem = nullptr;
    static HBITMAP bmp = nullptr, bmp_old = nullptr;
    static int buf_w = 0, buf_h = 0;
    if (!mem || buf_w != rc.right || buf_h != rc.bottom) {
        if (bmp) {
            SelectObject(mem, bmp_old);
            DeleteObject(bmp);
            bmp = nullptr;
        }
        if (mem) {
            DeleteDC(mem);
            mem = nullptr;
        }
        HDC screen = GetDC(h);
        mem = CreateCompatibleDC(screen);
        bmp = CreateCompatibleBitmap(screen, rc.right, rc.bottom);
        ReleaseDC(h, screen);
        bmp_old = (HBITMAP)SelectObject(mem, bmp);
        buf_w = rc.right;
        buf_h = rc.bottom;
    }
    RECT full{0, 0, buf_w, buf_h};
    const COLORREF canvas_bg = theme::UiIsDark() ? RGB(0x0B, 0x0E, 0x14) : theme::kSbg;
    SetDCBrushColor(mem, canvas_bg);
    FillRect(mem, &full, (HBRUSH)GetStockObject(DC_BRUSH));

    App* app = (App*)GetWindowLongPtrW(GetWindow(h, GW_OWNER), GWLP_USERDATA);
    g_hits.clear();
    g_hit_clip = RECT{};
    g_links.clear();
    g_maximized = IsZoomed(h) != FALSE;
    const int page = self ? self->page() : kPageQuota;
    if (!app) {
        BitBlt(hdc, 0, 0, buf_w, buf_h, mem, 0, 0, SRCCOPY);
        return;
    }
    if (app->Accounts().empty() && g_insp.Open()) g_insp.Close();
    const bool insp_open = page == kPageQuota && g_insp.Open() &&
                           app->FindAccount(g_insp.account_id) != nullptr;
    RECT content{}, drawer{};
    ComputeShellRects(buf_w, buf_h, page, insp_open, content, drawer);

    g_hit_content = content;
    if (page == kPageQuota) {
        g_hit_vp = RECT{content.left, content.top + LS(kQuotaHeadDip), content.right,
                        content.bottom};
        g_hit_extra = RECT{content.left, content.top, content.right,
                           content.top + LS(kQuotaHeadDip)};
    } else if (page == kPageDisplay) {
        g_hit_vp = RECT{content.left, content.top + LS(50), content.right, content.bottom};
        g_hit_extra = RECT{};
    } else {
        g_hit_vp = content;
        g_hit_extra = RECT{};
    }

    PaintTitleBar(mem, app, buf_w, page);

    switch (page) {
        case kPageQuota:
            PaintQuota(mem, app, content, h);
            if (insp_open) PaintInspectorDrawer(mem, app, drawer, h);
            break;
        case kPageResetMonitor:
            PaintResetMonitor(mem, app, content);
            break;
        case kPageDisplay:
            PaintDisplay(mem, app, content, h);
            break;
        default: break;
    }
    PaintEchoPill(mem, buf_w, buf_h);
    BitBlt(hdc, 0, 0, buf_w, buf_h, mem, 0, 0, SRCCOPY);
}

// =========================================================
// 交互辅助
// =========================================================
int SliderValueFrom(const RECT& rc, int vmin, int vmax, int x) {
    return ui::SliderValueFrom(rc, vmin, vmax, x, g_layout_dpi);
}

static RECT CurrentQuotaContent(HWND h, App* app, int page) {
    RECT rc{}, content{}, drawer{};
    if (!h) return content;
    GetClientRect(h, &rc);
    const bool insp_open = page == kPageQuota && app && g_insp.Open() &&
                           app->FindAccount(g_insp.account_id) != nullptr;
    ComputeShellRects(rc.right, rc.bottom, page, insp_open, content, drawer);
    return content;
}

static void BeginCardDrag(HWND h, TrayUi* self, int vi, POINT cur_pt) {
    if (!self || !self->AppPtr()) return;
    App* app = self->AppPtr();
    const int n = (int)g_qlayout.vis_idx.size();
    if (n < 2 || vi < 0 || vi >= n) return;
    const auto& accs = app->Accounts();
    const int ai = g_qlayout.vis_idx[(size_t)vi];
    if (ai < 0 || ai >= (int)accs.size()) return;
    const std::string drag_id = accs[(size_t)ai].cfg.id;

    // 尊重实时呈现矩形（支持归位途中直接再次抓起，零跳变）
    RECT cur_rc = g_qlayout.cards[(size_t)vi];
    if (CardMotionSlot* ms = g_card_drag.FindSlot(drag_id)) {
        cur_rc = RECT{(int)std::round(ms->l), (int)std::round(ms->t), (int)std::round(ms->r),
                      (int)std::round(ms->b)};
    }

    // 为所有邻居卡片保留或播种初始弹簧矩形（按 account_id 绑定）
    std::vector<CardMotionSlot> seeded;
    seeded.reserve((size_t)n);
    for (int i = 0; i < n; ++i) {
        if (i == vi) continue;
        const std::string& aid = accs[(size_t)g_qlayout.vis_idx[(size_t)i]].cfg.id;
        if (CardMotionSlot* prev = g_card_drag.FindSlot(aid)) {
            seeded.push_back(*prev);
        } else {
            const RECT& r = g_qlayout.cards[(size_t)i];
            seeded.push_back({aid, (float)r.left, (float)r.top, (float)r.right, (float)r.bottom,
                              0.0f, 0.0f, 0.0f, 0.0f});
        }
    }
    g_card_drag.slots = std::move(seeded);
    g_card_drag.settling_id.clear();

    g_card_drag.from_vis = vi;
    g_card_drag.target_slot = vi;
    g_card_drag.drag_id = drag_id;
    g_card_drag.orig_w = std::max(1, (int)(cur_rc.right - cur_rc.left));
    g_card_drag.orig_h = std::max(1, (int)(cur_rc.bottom - cur_rc.top));
    g_card_drag.grab_offset = POINT{
        std::clamp((int)(g_card_drag.start_pt.x - cur_rc.left), 0, g_card_drag.orig_w),
        std::clamp((int)(g_card_drag.start_pt.y - cur_rc.top), 0, g_card_drag.orig_h),
    };

    // 起拖瞬间快照固定文档槽位（防不同高度卡片换位时触发往返振荡）
    g_card_drag.base_slots_doc.clear();
    g_card_drag.base_slots_doc.reserve((size_t)n);
    for (const RECT& r : g_qlayout.cards) {
        g_card_drag.base_slots_doc.push_back(
            RECT{r.left, r.top + g_q.scroll, r.right, r.bottom + g_q.scroll});
    }

    const RECT& ph0 = g_qlayout.cards[(size_t)vi];
    g_card_drag.ph_l = (float)ph0.left;
    g_card_drag.ph_t = (float)ph0.top;
    g_card_drag.ph_r = (float)ph0.right;
    g_card_drag.ph_b = (float)ph0.bottom;
    g_card_drag.ph_vl = g_card_drag.ph_vt = g_card_drag.ph_vr = g_card_drag.ph_vb = 0.0f;
    g_card_drag.ph_init = true;

    const int64_t now = NowMono();
    g_card_drag.last_move_pt = cur_pt;
    g_card_drag.last_move_ms = now;
    g_card_drag.last_tick_ms = now;
    g_card_drag.vel_x = g_card_drag.vel_y = 0.0f;
    if (!theme::AnimationsEnabled()) {
        g_card_drag.lift = 1.0f;
        g_card_drag.lift_vel = 0.0f;
    }

    g_card_drag.press_vis = -1;
    g_hover = -1;
    g_pressed = -1;
    g_card_hover = -1;

    RECT content = CurrentQuotaContent(h, app, self->page());
    SyncCardDragMotion(h, app, content);
    SetCardMotionTimer(h, true);
    SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
    InvalidateRect(h, nullptr, FALSE);
}

static void FinishCardDrag(HWND h, TrayUi* self, bool commit) {
    if (!g_card_drag.Dragging()) return;
    // ReleaseCapture 会同步派发 WM_CAPTURECHANGED：必须在 ReleaseCapture 之前快照全部状态
    const int from = g_card_drag.from_vis;
    const int slot = g_card_drag.target_slot;
    const std::string drag_id = g_card_drag.drag_id;
    const int lift_dy = -(int)std::round(LSf(4.0f) * g_card_drag.lift);
    const float fl = g_card_drag.float_x;
    const float ft = g_card_drag.float_y + (float)lift_dy;
    const float fr = fl + (float)g_card_drag.orig_w;
    const float fb = ft + (float)g_card_drag.orig_h;
    const bool recent_move = (NowMono() - g_card_drag.last_move_ms) <= 90;
    const float vx = recent_move ? std::clamp(g_card_drag.vel_x, -1800.0f, 1800.0f) : 0.0f;
    const float vy = recent_move ? std::clamp(g_card_drag.vel_y, -1800.0f, 1800.0f) : 0.0f;

    g_card_drag.ResetDragOnly();
    if (GetCapture() == h) ReleaseCapture();

    App* app = self ? self->AppPtr() : nullptr;
    if (commit && app && slot >= 0 && slot != from && !drag_id.empty()) {
        if (!app->MoveAccountOrder(drag_id, slot))
            UiEcho(h, kEchoErr, L"已排序，但写入失败（密钥对位未更新，请重试）");
        g_draft.cfg = app->Cfg();
        if (self) self->Relayout();
    }

    if (theme::AnimationsEnabled() && !drag_id.empty()) {
        g_card_drag.settling_id = drag_id;
        g_card_drag.last_tick_ms = NowMono();
        if (CardMotionSlot* existing = g_card_drag.FindSlot(drag_id)) {
            existing->l = fl;
            existing->t = ft;
            existing->r = fr;
            existing->b = fb;
            existing->vl = vx;
            existing->vt = vy;
            existing->vr = vx;
            existing->vb = vy;
        } else {
            g_card_drag.slots.push_back({drag_id, fl, ft, fr, fb, vx, vy, vx, vy});
        }
        SetCardMotionTimer(h, true);
    } else {
        g_card_drag.ResetAll();
        SetCardMotionTimer(h, false);
    }
    InvalidateRect(h, nullptr, FALSE);
}

void ApplySlotLive(TrayUi* self, int v) {
    App* app = self->AppPtr();
    if (!app) return;
    g_draft.slot = std::min(std::max(v, -200), 200);
    app->SetSlotOffsetDip(g_draft.slot);
}
void CommitSlot(TrayUi* self) {
    App* app = self->AppPtr();
    if (!app) return;
    g_draft.cfg.display.slot_offset_x_dip = g_draft.slot;
    if (!app->CommitSlotOffsetDip(g_draft.slot))
        UiEcho(self->detail_hwnd(), kEchoErr, L"位置已应用，但写入配置失败");
}
void NudgeSlot(TrayUi* self, int delta) {
    ApplySlotLive(self, g_draft.slot + delta);
    CommitSlot(self);
    if (HWND d = self->detail_hwnd()) InvalidateRect(d, nullptr, FALSE);
}

// 显示页微调滑杆（P2 仅保留水平精细微调 ±200 DIP，彻底告别 0..2000 抽象坐标滑杆）
bool IsSlideId(int id) {
    return id == kWPosSlider || id == kWBarSnapXSlider;
}
void SlideRange(int id, int& vmin, int& vmax) {
    (void)id;
    vmin = -200;
    vmax = 200;
}
void ApplySlideLive(TrayUi* self, int id, int v) {
    App* app = self->AppPtr();
    if (!app) return;
    const DisplayConfig& c = g_draft.cfg.display;
    if (id == kWPosSlider) {
        ApplySlotLive(self, v);
    } else if (id == kWBarSnapXSlider) {
        g_draft.cfg.display.bar_snap_x_dip = v;
        app->SetSnapLive(c.bar_snap, v);
    }
}
void CommitSlide(TrayUi* self, int id) {
    App* app = self->AppPtr();
    if (!app) return;
    const DisplayConfig& c = g_draft.cfg.display;
    if (id == kWPosSlider) {
        CommitSlot(self);
    } else if (id == kWBarSnapXSlider) {
        if (!app->CommitSnap(c.bar_snap, c.bar_snap_x_dip))
            UiEcho(self->detail_hwnd(), kEchoErr, L"位置已应用，但写入配置失败");
    }
}

void OpenUtf8Url(HWND h, const char* url) {
    int wlen = MultiByteToWideChar(CP_UTF8, 0, url, -1, nullptr, 0);
    std::wstring wurl(wlen > 0 ? (size_t)wlen - 1 : 0, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl.data(), wlen);
    ShellExecuteW(h, L"open", wurl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool CopyTextToClipboard(HWND h, const std::wstring& t) {
    if (!OpenClipboard(h)) return false;
    bool ok = false;
    if (EmptyClipboard()) {
        HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (t.size() + 1) * sizeof(wchar_t));
        if (g) {
            void* dst = GlobalLock(g);
            if (dst) {
                memcpy(dst, t.c_str(), (t.size() + 1) * sizeof(wchar_t));
                GlobalUnlock(g);
                if (SetClipboardData(CF_UNICODETEXT, g)) ok = true;
                else GlobalFree(g);
            } else {
                GlobalFree(g);
            }
        }
    }
    CloseClipboard();
    return ok;
}

void SetEditMask(HWND edit, bool masked) {
    if (!edit) return;
    SendMessageW(edit, EM_SETPASSWORDCHAR, masked ? (WPARAM)L'●' : 0, 0);
    InvalidateRect(edit, nullptr, TRUE);
}

// 弹出逐账户低额预警档位菜单（百分比 & 金额账户通用，检查器内即选即存）
static void ShowAccountAlertMenu(HWND h, App* app, const AccountState& st) {
    HMENU m = CreatePopupMenu();
    if (ProviderIsMoneyAccount(st.cfg.type)) {
        enum { kCnInh = 240, kCnOff = 241, kCnBase = 242 };
        const wchar_t* sym = ProviderCurrencySymbol(st.cfg.type);
        wchar_t inh[48];
        swprintf_s(inh, L"继承全局（%ls%.0f）", sym, app->Cfg().notify.deepseek_threshold_cny);
        const bool is_off = st.cfg.alert_cny < 0.0 || st.cfg.alert_pct == 1;
        const bool is_inh = !is_off && st.cfg.alert_cny == 0.0;
        AppendMenuW(m, MF_STRING | (is_inh ? MF_CHECKED : 0), kCnInh, inh);
        AppendMenuW(m, MF_STRING | (is_off ? MF_CHECKED : 0), kCnOff, L"关闭预警");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        static const double kLv[5] = {2.0, 5.0, 10.0, 20.0, 50.0};
        for (int li = 0; li < 5; ++li) {
            wchar_t t[32];
            swprintf_s(t, L"余额 ≤ %ls%.0f", sym, kLv[li]);
            const bool ck = !is_off && std::fabs(st.cfg.alert_cny - kLv[li]) < 0.01;
            AppendMenuW(m, MF_STRING | (ck ? MF_CHECKED : 0), kCnBase + li, t);
        }
        SetForegroundWindow(h);
        POINT mp{};
        GetCursorPos(&mp);
        int cmd = (int)TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, mp.x,
                                      mp.y, 0, h, nullptr);
        DestroyMenu(m);
        PostMessageW(h, WM_NULL, 0, 0);
        double nv = 0.0;
        if (cmd == kCnInh) nv = 0.0;
        else if (cmd == kCnOff) nv = -1.0;
        else if (cmd >= kCnBase && cmd < kCnBase + 5) nv = kLv[cmd - kCnBase];
        else return;
        if (!app->SetAccountAlertCny(st.cfg.id, nv))
            UiEcho(h, kEchoErr, L"已选择，但写入配置失败");
        InvalidateRect(h, nullptr, FALSE);
        return;
    }
    enum { kAlInherit = 200, kAlOff = 201, kAl50 = 202, kAl30, kAl20, kAl10, kAl5 };
    int g = std::min(std::max(app->Cfg().notify.kimi_threshold_pct, 1), 99);
    wchar_t inh[40];
    swprintf_s(inh, L"继承全局（%d%%）", g);
    AppendMenuW(m, MF_STRING | (st.cfg.alert_pct == 0 ? MF_CHECKED : 0), kAlInherit, inh);
    AppendMenuW(m, MF_STRING | (st.cfg.alert_pct == 1 ? MF_CHECKED : 0), kAlOff, L"关闭预警");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    struct AlertLevel { int v; int cmd; };
    const AlertLevel levels[5] = {{50, kAl50}, {30, kAl30}, {20, kAl20}, {10, kAl10}, {5, kAl5}};
    for (const auto& lv : levels) {
        wchar_t t[32];
        swprintf_s(t, L"剩余 ≤ %d%%", lv.v);
        AppendMenuW(m, MF_STRING | (st.cfg.alert_pct == lv.v ? MF_CHECKED : 0), lv.cmd, t);
    }
    SetForegroundWindow(h);
    POINT mp{};
    GetCursorPos(&mp);
    int cmd = (int)TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, mp.x, mp.y,
                                  0, h, nullptr);
    DestroyMenu(m);
    PostMessageW(h, WM_NULL, 0, 0);
    int v = -1;
    switch (cmd) {
        case kAlInherit: v = 0; break;
        case kAlOff: v = 1; break;
        case kAl50: v = 50; break;
        case kAl30: v = 30; break;
        case kAl20: v = 20; break;
        case kAl10: v = 10; break;
        case kAl5: v = 5; break;
        default: return;
    }
    if (!app->SetAccountAlertPct(st.cfg.id, v))
        UiEcho(h, kEchoErr, L"已选择，但写入配置失败");
    InvalidateRect(h, nullptr, FALSE);
}

void HandleAction(TrayUi* self, HWND h, int id) {
    App* app = self->AppPtr();
    if (!app) return;
    if (id >= kWNav0 && id <= kWNav2) {
        self->SetPage(id - kWNav0);
        return;
    }
    if (id >= kWLink0 && id - kWLink0 < (int)g_links.size()) {
        PageLink link = g_links[id - kWLink0];
        if (link.url) OpenUtf8Url(h, link.url);
        return;
    }
    switch (id) {
        case kWRefresh: app->CmdRefreshAll(); return;
        case kWMin: ShowWindow(h, SW_MINIMIZE); return;
        case kWMax:
            ShowWindow(h, IsZoomed(h) ? SW_RESTORE : SW_MAXIMIZE);
            return;
        case kWClose: self->CloseDetail(); return;
        case kWAddCard:
            g_q.add_open = !g_q.add_open;
            g_q.add_error.clear();
            g_q.add_mask = true;
            self->RebuildPage();
            return;
        case kWAddCancel:
            g_q.add_open = false;
            g_q.add_error.clear();
            self->RebuildPage();
            return;
        case kWAddCreate: {
            const AccountType t = kAddTypes[g_q.add_type];
            if (ProviderSingleCard(t) && app->Cfg().HasType(t)) {
                g_q.add_error = t == AccountType::Antigravity
                                    ? L"Antigravity 仅支持一张卡片（本机 hub 唯一）"
                                    : L"Codex 仅支持一张卡片（auth.json 唯一）";
                InvalidateRect(h, nullptr, FALSE);
                return;
            }
            std::wstring alias = EditTextW(GetDlgItem(h, kEditAddAlias));
            std::string key = EditTextUtf8(GetDlgItem(h, kEditAddKey));
            if (ProviderUsesApiKey(t) && Trim(key).empty()) {
                g_q.add_error = L"请输入 API Key（可点击下方控制台链接获取）";
                InvalidateRect(h, nullptr, FALSE);
                return;
            }
            if (!app->AddAccount(t, alias, key)) {
                g_q.add_error = L"创建失败，请重试";
                InvalidateRect(h, nullptr, FALSE);
                return;
            }
            g_q.add_open = false;
            g_q.add_error.clear();
            ResetQuotaUiScroll();
            self->RebuildPage();
            UiEcho(h, kEchoOk, L"已创建卡片并开始同步");
            return;
        }
        // ---- 零配置「环境雷达」冷启动快捷接入 ----
        case kWRadarCodex:
            if (app->AddAccount(AccountType::Codex, L"", "")) {
                ResetQuotaUiScroll();
                self->RebuildPage();
                UiEcho(h, kEchoOk, L"已接入 Codex 订阅监控");
            }
            return;
        case kWRadarAg:
            if (app->AddAccount(AccountType::Antigravity, L"", "")) {
                ResetQuotaUiScroll();
                self->RebuildPage();
                UiEcho(h, kEchoOk, L"已接入 Antigravity 监控");
            }
            return;
        case kWRadarKeyEye:
            g_q.add_mask = !g_q.add_mask;
            SetEditMask(GetDlgItem(h, kEditAddKey), g_q.add_mask);
            InvalidateRect(h, nullptr, FALSE);
            return;
        case kWRadarKeyClear:
            SetWindowTextW(GetDlgItem(h, kEditAddKey), L"");
            return;
        case kWRadarCreate: {
            static const AccountType kApi[ui::kRadarApiCount] = {
                AccountType::Kimi, AccountType::Glm, AccountType::Deepseek,
                AccountType::OpenRouter};
            const AccountType t =
                kApi[std::min(std::max(g_q.radar_type, 0), ui::kRadarApiCount - 1)];
            std::wstring alias = EditTextW(GetDlgItem(h, kEditAddAlias));
            std::string key = EditTextUtf8(GetDlgItem(h, kEditAddKey));
            if (Trim(key).empty()) {
                g_q.add_error = L"请先粘贴 API Key（可点击下方控制台链接获取）";
                InvalidateRect(h, nullptr, FALSE);
                return;
            }
            if (!app->AddAccount(t, alias, key)) {
                g_q.add_error = L"接入失败，请重试";
                InvalidateRect(h, nullptr, FALSE);
                return;
            }
            g_q.add_error.clear();
            ResetQuotaUiScroll();
            self->RebuildPage();
            UiEcho(h, kEchoOk, L"已接入并开始同步");
            return;
        }
        // ---- P2 右侧检查器抽屉动作 ----
        case kWInspClose:
            g_insp.Close();
            self->RebuildPage();
            return;
        case kWInspKeyEye:
            g_insp.key_masked = !g_insp.key_masked;
            SetEditMask(GetDlgItem(h, kEditInspKey), g_insp.key_masked);
            InvalidateRect(h, nullptr, FALSE);
            return;
        case kWInspKeyCopy: {
            std::wstring t = EditTextW(GetDlgItem(h, kEditInspKey));
            if (t.empty()) {
                UiEcho(h, kEchoErr, L"没有可复制的密钥");
                return;
            }
            if (CopyTextToClipboard(h, t)) UiEcho(h, kEchoOk, L"已复制到剪贴板");
            else UiEcho(h, kEchoErr, L"复制失败：剪贴板被其他程序占用");
            return;
        }
        case kWInspKeyClear:
            SetWindowTextW(GetDlgItem(h, kEditInspKey), L"");
            return;
        case kWInspTest: {
            const AccountState* st = app->FindAccount(g_insp.account_id);
            if (!st) return;
            if (!ProviderUsesApiKey(st->cfg.type)) {
                const bool ready = st->cfg.type == AccountType::Antigravity
                                       ? app->AntigravityHubReady()
                                       : app->CodexAuthReady();
                g_insp.probe_kind = ready ? kEchoOk : kEchoErr;
                g_insp.probe_msg =
                    ready ? L"本机服务就绪，已触发刷新" : LocalCredentialStatus(st->cfg.type, false, true);
                app->CmdRefreshAll();
                self->Relayout();
                InvalidateRect(h, nullptr, FALSE);
                return;
            }
            std::string key = EditTextUtf8(GetDlgItem(h, kEditInspKey));
            g_insp.probing = true;
            g_insp.probe_kind = kEchoInfo;
            g_insp.probe_msg = L"正在验证连通性…";
            self->Relayout();
            InvalidateRect(h, nullptr, FALSE);
            const std::string target_id = st->cfg.id;
            app->TestAccountKey(st->cfg.type, key, [h, target_id](bool ok, const std::wstring& msg) {
                if (g_insp.account_id != target_id) return;
                g_insp.probing = false;
                g_insp.probe_kind = ok ? kEchoOk : kEchoErr;
                g_insp.probe_msg = msg;
                if (IsWindow(h)) {
                    auto* s = (TrayUi*)GetWindowLongPtrW(h, GWLP_USERDATA);
                    if (s) s->Relayout();
                    InvalidateRect(h, nullptr, FALSE);
                }
            });
            return;
        }
        case kWInspAlert: {
            const AccountState* st = app->FindAccount(g_insp.account_id);
            if (st) ShowAccountAlertMenu(h, app, *st);
            return;
        }
        case kWInspSave: {
            const AccountState* st = app->FindAccount(g_insp.account_id);
            if (!st) return;
            std::wstring alias = EditTextW(GetDlgItem(h, kEditInspAlias));
            std::string key = EditTextUtf8(GetDlgItem(h, kEditInspKey));
            if (ProviderUsesApiKey(st->cfg.type) && Trim(key).empty() &&
                !app->GetAccountKey(st->cfg.id).empty()) {
                std::wstring disp =
                    alias.empty() ? Utf8ToWide(ProviderDefaultAlias(st->cfg.type)) : alias;
                std::wstring msg = L"检测到 Key 输入框已清空。保存将删除「" + disp +
                                   L"」的密钥，旧密钥不可恢复。确定继续吗？";
                if (MessageBoxW(h, msg.c_str(), L"QuotaBar — 删除密钥",
                                MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
                    return;
            }
            auto rc2 = app->UpdateAccount(st->cfg.id, alias, key);
            if (rc2 == App::AccountCommit::IoError) {
                MessageBoxW(h, L"保存失败：磁盘或 DPAPI 加密写入出错，请重试。", L"QuotaBar",
                            MB_OK | MB_ICONERROR);
            } else if (rc2 == App::AccountCommit::NoChange) {
                UiEcho(h, kEchoInfo, L"没有改动");
            } else {
                self->RebuildPage();
                UiEcho(h, kEchoOk, L"已保存修改");
            }
            return;
        }
        case kWInspDelete: {
            const AccountState* st = app->FindAccount(g_insp.account_id);
            if (!st) return;
            std::wstring alias = Utf8ToWide(
                st->cfg.alias.empty() ? ProviderDefaultAlias(st->cfg.type) : st->cfg.alias);
            std::wstring msg =
                L"将删除账户「" + alias + L"」及其密钥与本地缓存数据。确定继续吗？";
            if (MessageBoxW(h, msg.c_str(), L"QuotaBar — 删除账户",
                            MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
                std::string del_id = st->cfg.id;
                g_insp.Close();
                app->RemoveAccount(del_id);
                ResetQuotaUiScroll();
                self->RebuildPage();
                UiEcho(h, kEchoOk, L"已删除账户");
            }
            return;
        }
        default: break;
    }

    // 检查器三态作用域切换
    if (id >= kWInspScope0 && id <= kWInspScope2) {
        const AccountState* st = app->FindAccount(g_insp.account_id);
        if (!st) return;
        const AccountScope next = id == kWInspScope0
                                      ? AccountScope::Pinned
                                      : (id == kWInspScope1 ? AccountScope::PanelOnly
                                                            : AccountScope::Paused);
        if (st->cfg.Scope() == next) return;
        if (!app->SetAccountScope(st->cfg.id, next)) {
            UiEcho(h, kEchoErr, L"已切换，但写入配置失败");
        } else if (next == AccountScope::Paused) {
            UiEcho(h, kEchoInfo, L"已暂停监控，可在底部一键恢复");
            self->RebuildPage();
            return;
        } else {
            UiEcho(h, kEchoOk,
                   next == AccountScope::Pinned ? L"已钉在任务栏" : L"已设为仅面板监控");
        }
        InvalidateRect(h, nullptr, FALSE);
        return;
    }
    if (id >= kWInspSpan0 && id <= kWInspSpan2) {
        g_insp.span_idx = id - kWInspSpan0;
        InvalidateRect(h, nullptr, FALSE);
        return;
    }
    if (id >= kWInspWin0 && id <= kWInspWin3) {
        g_insp.win_tab = id - kWInspWin0;
        InvalidateRect(h, nullptr, FALSE);
        return;
    }

    if (id >= kWRadarType0 && id < kWRadarType0 + ui::kRadarApiCount) {
        g_q.radar_type = id - kWRadarType0;
        g_q.add_error.clear();
        InvalidateRect(h, nullptr, FALSE);
        return;
    }
    if (id >= kWAddType0 && id < kWAddType0 + ui::kAddTypeCount) {
        g_q.add_type = id - kWAddType0;
        g_q.add_error.clear();
        self->RebuildPage();
        return;
    }
    if (id == kWAddKeyEye) {
        g_q.add_mask = !g_q.add_mask;
        SetEditMask(GetDlgItem(h, kEditAddKey), g_q.add_mask);
        InvalidateRect(h, nullptr, FALSE);
        return;
    }
    if (id == kWAddKeyCopy) {
        std::wstring t = EditTextW(GetDlgItem(h, kEditAddKey));
        if (t.empty()) {
            UiEcho(h, kEchoErr, L"没有可复制的密钥");
            return;
        }
        if (CopyTextToClipboard(h, t)) UiEcho(h, kEchoOk, L"已复制到剪贴板");
        else UiEcho(h, kEchoErr, L"复制失败：剪贴板被其他程序占用");
        return;
    }
    if (id == kWAddKeyClear) {
        SetWindowTextW(GetDlgItem(h, kEditAddKey), L"");
        return;
    }

    // 账户卡片动态控件
    if (id >= kWAccBase && id < kWAccBase + kAccMaxCount * kAccStride) {
        const int rel = id - kWAccBase;
        const int idx = rel / kAccStride;
        const int sub = rel % kAccStride;
        if (sub == kAccResume || sub == kAccPausedDel) {
            if (idx >= 0 && idx < (int)g_qlayout.paused_idx.size()) {
                const auto& accs = app->Accounts();
                int ai = g_qlayout.paused_idx[idx];
                if (ai >= 0 && ai < (int)accs.size()) {
                    const AccountState& pst = accs[ai];
                    if (sub == kAccResume) {
                        if (!app->SetAccountScope(pst.cfg.id, AccountScope::Pinned))
                            UiEcho(h, kEchoErr, L"已恢复，但写入配置失败");
                        else
                            UiEcho(h, kEchoOk, L"已恢复监控并钉回任务栏");
                        self->RebuildPage();
                    } else {
                        std::wstring alias = Utf8ToWide(
                            pst.cfg.alias.empty() ? ProviderDefaultAlias(pst.cfg.type)
                                                  : pst.cfg.alias);
                        std::wstring msg =
                            L"将删除已暂停账户「" + alias + L"」及其密钥与本地缓存。确定继续吗？";
                        if (MessageBoxW(h, msg.c_str(), L"QuotaBar — 删除卡片",
                                        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
                            if (g_insp.account_id == pst.cfg.id) g_insp.Close();
                            app->RemoveAccount(pst.cfg.id);
                            ResetQuotaUiScroll();
                            self->RebuildPage();
                        }
                    }
                }
            }
            return;
        }
        if (idx < 0 || idx >= (int)g_qlayout.vis_idx.size()) return;
        const auto& accs = app->Accounts();
        int ai = g_qlayout.vis_idx[idx];
        if (ai < 0 || ai >= (int)accs.size()) return;
        const AccountState& st = accs[ai];
        if (sub == kAccScope) {
            enum { kScPin = 301, kScPanel = 302, kScPause = 303 };
            const AccountScope cur = st.cfg.Scope();
            HMENU m = CreatePopupMenu();
            AppendMenuW(m, MF_STRING | (cur == AccountScope::Pinned ? MF_CHECKED : 0), kScPin,
                        L"钉在任务栏（监控并常驻显示）");
            AppendMenuW(m, MF_STRING | (cur == AccountScope::PanelOnly ? MF_CHECKED : 0), kScPanel,
                        L"仅面板监控（不占任务栏空间）");
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(m, MF_STRING, kScPause, L"暂停监控（停止查询并收起至底部）");
            SetForegroundWindow(h);
            POINT mp{};
            GetCursorPos(&mp);
            int cmd = (int)TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, mp.x,
                                          mp.y, 0, h, nullptr);
            DestroyMenu(m);
            PostMessageW(h, WM_NULL, 0, 0);
            AccountScope next = cur;
            if (cmd == kScPin) next = AccountScope::Pinned;
            else if (cmd == kScPanel) next = AccountScope::PanelOnly;
            else if (cmd == kScPause) next = AccountScope::Paused;
            else return;
            if (next == cur) return;
            if (!app->SetAccountScope(st.cfg.id, next)) {
                UiEcho(h, kEchoErr, L"已切换，但写入配置失败");
            } else if (next == AccountScope::Paused) {
                if (g_insp.account_id == st.cfg.id) g_insp.Close();
                self->RebuildPage();
                UiEcho(h, kEchoInfo, L"已暂停监控，可在底部一键恢复");
                return;
            } else {
                UiEcho(h, kEchoOk,
                       next == AccountScope::Pinned ? L"已钉在任务栏" : L"已移出任务栏，继续在面板监控");
            }
            InvalidateRect(h, nullptr, FALSE);
            return;
        }
        if (sub == kAccSelect) {
            if (g_insp.account_id != st.cfg.id) {
                g_insp.Select(st.cfg.id);
                self->RebuildPage();
            }
            return;
        }
        return;
    }

    // ---- 显示与系统设置动作 ----
    if (id >= kWPreset0 && id <= kWPreset2) {
        g_draft.cfg = app->Cfg();
        ui::ApplyDensityPreset(g_draft.cfg.display, id - kWPreset0);
        if (!app->ApplyDisplayLive(g_draft.cfg.display))
            UiEcho(h, kEchoErr, L"已应用，但写入配置失败");
        else
            UiEcho(h, kEchoOk, L"已应用密度预设");
        if (self->detail_hwnd()) self->Relayout();
        InvalidateRect(h, nullptr, FALSE);
        return;
    }
    if (id == kWAdvToggle) {
        g_disp_adv_open = !g_disp_adv_open;
        if (self->detail_hwnd()) self->Relayout();
        InvalidateRect(h, nullptr, FALSE);
        return;
    }
    if (id == kWArrangeStart) {
        const bool next = !app->IsArrangeMode();
        app->SetArrangeMode(next);
        UiEcho(h, next ? kEchoInfo : kEchoOk,
               next ? L"定位模式已开启：直接在屏幕上拖动常驻条，松手即存（右键/Esc 退出）"
                    : L"已退出定位模式");
        InvalidateRect(h, nullptr, FALSE);
        return;
    }
    if (id == kWArrangeReset) {
        if (app->ResetDisplayPosition()) UiEcho(h, kEchoOk, L"已重置为默认位置");
        else UiEcho(h, kEchoErr, L"已重置，但写入配置失败");
        g_draft.cfg = app->Cfg();
        g_draft.slot = g_draft.cfg.display.slot_offset_x_dip;
        InvalidateRect(h, nullptr, FALSE);
        return;
    }
    if (id == kWHudToggle) {
        app->CmdToggleTrayOnly();
        g_draft.cfg = app->Cfg();
        if (self->detail_hwnd()) self->Relayout();
        InvalidateRect(h, nullptr, FALSE);
        return;
    }
    if (id >= kWMode0 && id <= kWMode2) {
        g_draft.cfg = app->Cfg();
        g_draft.cfg.display.mode = kHudModes[id - kWMode0].mode;
        if (!app->ApplyDisplayLive(g_draft.cfg.display))
            UiEcho(h, kEchoErr, L"已应用，但写入配置失败");
        if (self->detail_hwnd()) self->Relayout();
        InvalidateRect(h, nullptr, FALSE);
        return;
    }
    if (id >= kWFreq0 && id <= kWFreq3) {
        AppConfig cfg = app->Cfg();
        const int fi = id - kWFreq0;
        cfg.query.interval_sec = kFreqPresets[fi].sec;
        cfg.query.power_save = kFreqPresets[fi].power_save;
        if (!app->CommitConfig(cfg)) UiEcho(h, kEchoErr, L"已切换，但写入配置失败");
        g_draft.cfg = app->Cfg();
        InvalidateRect(h, nullptr, FALSE);
        return;
    }
    if (id >= kWColor0 && id <= kWColor2) {
        g_draft.cfg.display.text_color_mode = id - kWColor0;
        if (!app->ApplyDisplayLive(g_draft.cfg.display))
            UiEcho(h, kEchoErr, L"已应用，但写入配置失败");
        InvalidateRect(h, nullptr, FALSE);
        return;
    }
    if (id >= kWTheme0 && id <= kWTheme2) {
        g_draft.cfg.ui_theme = id - kWTheme0;
        if (!app->SetUiThemeMode(g_draft.cfg.ui_theme))
            UiEcho(h, kEchoErr, L"已应用，但写入配置失败");
        InvalidateRect(h, nullptr, FALSE);
        return;
    }
    switch (id) {
        case kWLayout2:
            g_draft.cfg.display.two_lines = true;
            if (!app->ApplyDisplayLive(g_draft.cfg.display))
                UiEcho(h, kEchoErr, L"已应用，但写入配置失败");
            InvalidateRect(h, nullptr, FALSE);
            return;
        case kWLayout1:
            g_draft.cfg.display.two_lines = false;
            if (!app->ApplyDisplayLive(g_draft.cfg.display))
                UiEcho(h, kEchoErr, L"已应用，但写入配置失败");
            InvalidateRect(h, nullptr, FALSE);
            return;
        case kWFontDec:
            if (g_draft.cfg.display.font_size_pt > 7) --g_draft.cfg.display.font_size_pt;
            if (!app->ApplyDisplayLive(g_draft.cfg.display))
                UiEcho(h, kEchoErr, L"已应用，但写入配置失败");
            InvalidateRect(h, nullptr, FALSE);
            return;
        case kWFontInc:
            if (g_draft.cfg.display.font_size_pt < 18) ++g_draft.cfg.display.font_size_pt;
            if (!app->ApplyDisplayLive(g_draft.cfg.display))
                UiEcho(h, kEchoErr, L"已应用，但写入配置失败");
            InvalidateRect(h, nullptr, FALSE);
            return;
        case kWNotify: {
            AppConfig cfg = app->Cfg();
            cfg.notify.enabled = !cfg.notify.enabled;
            if (!app->CommitConfig(cfg)) UiEcho(h, kEchoErr, L"已切换，但写入配置失败");
            g_draft.cfg = app->Cfg();
            InvalidateRect(h, nullptr, FALSE);
            return;
        }
        case kWResetRem: {
            AppConfig cfg = app->Cfg();
            cfg.notify.reset_reminder = !cfg.notify.reset_reminder;
            if (!app->CommitConfig(cfg)) UiEcho(h, kEchoErr, L"已切换，但写入配置失败");
            g_draft.cfg = app->Cfg();
            InvalidateRect(h, nullptr, FALSE);
            return;
        }
        case kWAihotResetRem:
        case kWResetAlertChip: {
            AppConfig cfg = app->Cfg();
            cfg.notify.aihot_reset_reminder = !cfg.notify.aihot_reset_reminder;
            if (!app->CommitConfig(cfg)) UiEcho(h, kEchoErr, L"已切换，但写入配置失败");
            else
                UiEcho(h, kEchoOk,
                       cfg.notify.aihot_reset_reminder ? L"已开启重置公告弹窗提醒"
                                                       : L"已关闭重置公告弹窗提醒");
            g_draft.cfg = app->Cfg();
            InvalidateRect(h, nullptr, FALSE);
            return;
        }
        case kWResetRefresh: {
            app->StartAihotMonitor();
            UiEcho(h, kEchoInfo, L"已触发平台重置公告检查");
            InvalidateRect(h, nullptr, FALSE);
            return;
        }
        case kWQuotaFreqCycle: {
            AppConfig cfg = app->Cfg();
            const int next = (ActiveFreqPresetIdx(cfg.query) + 1) % 4;
            cfg.query.interval_sec = kFreqPresets[next].sec;
            cfg.query.power_save = kFreqPresets[next].power_save;
            if (!app->CommitConfig(cfg)) {
                UiEcho(h, kEchoErr, L"已切换，但写入配置失败");
            } else {
                std::wstring msg = std::wstring(L"刷新频率已切至每 ") + kFreqPresets[next].label;
                UiEcho(h, kEchoOk, msg.c_str());
            }
            g_draft.cfg = app->Cfg();
            InvalidateRect(h, nullptr, FALSE);
            return;
        }
        case kWResetTest: {
            std::wstring msg = app->CmdTestResetNotify();
            UiEcho(h, kEchoInfo, msg.c_str());
            return;
        }
        case kWAgentPush: {
            AppConfig cfg = app->Cfg();
            cfg.notify.agent_enabled = !cfg.notify.agent_enabled;
            if (!app->CommitConfig(cfg)) UiEcho(h, kEchoErr, L"已切换，但写入配置失败");
            g_draft.cfg = app->Cfg();
            InvalidateRect(h, nullptr, FALSE);
            return;
        }
        case kWAgentTargetDec:
        case kWAgentTargetInc: {
            AppConfig cfg = app->Cfg();
            cfg.notify.agent_target = notify::AgentTargetStep(
                cfg.notify.agent_target, id == kWAgentTargetInc ? 1 : -1);
            if (!app->CommitConfig(cfg)) UiEcho(h, kEchoErr, L"已切换，但写入配置失败");
            g_draft.cfg = app->Cfg();
            InvalidateRect(h, nullptr, FALSE);
            return;
        }
        case kWAgentPrioHigh:
        case kWAgentPrioAll: {
            AppConfig cfg = app->Cfg();
            cfg.notify.agent_priority_only = (id == kWAgentPrioHigh);
            if (!app->CommitConfig(cfg)) UiEcho(h, kEchoErr, L"已切换，但写入配置失败");
            g_draft.cfg = app->Cfg();
            InvalidateRect(h, nullptr, FALSE);
            return;
        }
        case kWAgentTest: {
            // 起不来时 CmdTestAgentPush 的回调已经回显了具体原因，返回空串即不再盖一条
            std::wstring msg = app->CmdTestAgentPush();
            if (!msg.empty()) UiEcho(h, kEchoInfo, msg.c_str());
            return;
        }
        case kWDailyReport: {
            AppConfig cfg = app->Cfg();
            cfg.notify.daily_report_enabled = !cfg.notify.daily_report_enabled;
            if (!app->CommitConfig(cfg)) UiEcho(h, kEchoErr, L"已切换，但写入配置失败");
            g_draft.cfg = app->Cfg();
            InvalidateRect(h, nullptr, FALSE);
            return;
        }
        case kWDailyHourDec:
        case kWDailyHourInc: {
            AppConfig cfg = app->Cfg();
            const int cur = std::min(std::max(cfg.notify.daily_report_hour, 0), 23);
            cfg.notify.daily_report_hour = (cur + (id == kWDailyHourInc ? 1 : 23)) % 24;
            if (!app->CommitConfig(cfg)) UiEcho(h, kEchoErr, L"已修改，但写入配置失败");
            g_draft.cfg = app->Cfg();
            InvalidateRect(h, nullptr, FALSE);
            return;
        }
        case kWDailyReportSend: {
            std::wstring msg = app->CmdSendDailyReportNow();
            if (!msg.empty()) UiEcho(h, kEchoInfo, msg.c_str());
            return;
        }
        case kWResetTrig0:
        case kWResetTrig1:
        case kWResetTrig2:
        case kWResetTrig3: {
            // 与 display_page.cpp 的段序 {3, 2, 1, 0} 保持一致
            static const int kOrder[4] = {3, 2, 1, 0};
            AppConfig cfg = app->Cfg();
            cfg.notify.reset_trigger = kOrder[id - kWResetTrig0];
            if (!app->CommitConfig(cfg)) UiEcho(h, kEchoErr, L"已切换，但写入配置失败");
            g_draft.cfg = app->Cfg();
            InvalidateRect(h, nullptr, FALSE);
            return;
        }
        case kWResetMode0:
        case kWResetMode1:
        case kWResetMode2: {
            AppConfig cfg = app->Cfg();
            cfg.notify.reset_popup_mode = id - kWResetMode0;
            if (!app->CommitConfig(cfg)) UiEcho(h, kEchoErr, L"已切换，但写入配置失败");
            g_draft.cfg = app->Cfg();
            InvalidateRect(h, nullptr, FALSE);
            return;
        }
        case kWThrPctDec:
        case kWThrPctInc: {
            AppConfig cfg = app->Cfg();
            int cur = cfg.notify.kimi_threshold_pct;
            cur = (id == kWThrPctDec) ? std::max(5, cur - 5) : std::min(95, cur + 5);
            cfg.notify.kimi_threshold_pct = cur;
            if (!app->CommitConfig(cfg)) UiEcho(h, kEchoErr, L"已调整，但写入配置失败");
            g_draft.cfg = app->Cfg();
            InvalidateRect(h, nullptr, FALSE);
            return;
        }
        case kWThrCnyDec:
        case kWThrCnyInc: {
            AppConfig cfg = app->Cfg();
            int ci = NearestCnyPresetIdx(cfg.notify.deepseek_threshold_cny);
            ci = (id == kWThrCnyDec) ? std::max(0, ci - 1) : std::min(6, ci + 1);
            cfg.notify.deepseek_threshold_cny = kCnyPresets[ci];
            if (!app->CommitConfig(cfg)) UiEcho(h, kEchoErr, L"已调整，但写入配置失败");
            g_draft.cfg = app->Cfg();
            InvalidateRect(h, nullptr, FALSE);
            return;
        }
        case kWAutoStart: {
            AppConfig cfg = app->Cfg();
            const bool wanted = !cfg.query.autostart;
            cfg.query.autostart = wanted;
            const bool ok = app->CommitConfig(cfg);
            g_draft.cfg = app->Cfg();
            if (g_draft.cfg.query.autostart != wanted)
                UiEcho(h, kEchoErr, L"「开机自启动」写入注册表失败，未生效");
            else if (!ok)
                UiEcho(h, kEchoErr, L"已切换，但写入配置失败");
            InvalidateRect(h, nullptr, FALSE);
            return;
        }
        case kWHotkey: {
            AppConfig cfg = app->Cfg();
            cfg.query.hotkey_enabled = !cfg.query.hotkey_enabled;
            const bool ok = app->CommitConfig(cfg);
            g_draft.cfg = app->Cfg();
            if (cfg.query.hotkey_enabled && !app->HotkeyRegistered())
                UiEcho(h, kEchoErr, L"全局快捷键 Alt+Q 已被其他程序占用");
            else if (!ok)
                UiEcho(h, kEchoErr, L"已切换，但写入配置失败");
            else
                UiEcho(h, kEchoOk,
                       cfg.query.hotkey_enabled ? L"已开启全局快览快捷键 Alt+Q"
                                                : L"已关闭全局快览快捷键");
            InvalidateRect(h, nullptr, FALSE);
            return;
        }
        case kWClearData: {
            int r = MessageBoxW(h, L"将删除 %LOCALAPPDATA%\\QuotaBar 下的配置、DPAPI 密钥、"
                                    L"缓存与日志。开机自启动保持当前状态。确定继续吗？",
                                L"QuotaBar — 清除本地数据",
                                MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
            if (r == IDYES) {
                g_insp.Close();
                app->CmdClearLocalData();
                ResetQuotaUiScroll();
                self->RebuildPage();
                UiEcho(h, kEchoOk, L"已清除本地数据，可在额度看板快速重新接入");
            }
            return;
        }
        case kWPosZero:
            if (g_draft.cfg.display.mode == DisplayMode::Embed) {
                ApplySlotLive(self, 0);
                CommitSlot(self);
            } else {
                g_draft.cfg.display.bar_snap_x_dip = 0;
                if (!app->CommitSnap(g_draft.cfg.display.bar_snap, 0))
                    UiEcho(h, kEchoErr, L"位置已应用，但写入配置失败");
            }
            InvalidateRect(h, nullptr, FALSE);
            return;
        case kWBarSnap:
            g_draft.cfg.display.bar_snap = !g_draft.cfg.display.bar_snap;
            if (!app->ApplyDisplayLive(g_draft.cfg.display))
                UiEcho(h, kEchoErr, L"已应用，但写入配置失败");
            self->Relayout();
            InvalidateRect(h, nullptr, FALSE);
            return;
        case kWLowColor:
            g_draft.cfg.display.low_quota_color = !g_draft.cfg.display.low_quota_color;
            if (!app->ApplyDisplayLive(g_draft.cfg.display))
                UiEcho(h, kEchoErr, L"已应用，但写入配置失败");
            InvalidateRect(h, nullptr, FALSE);
            return;
        case kWBrandName:
            g_draft.cfg.display.brand_color_names = !g_draft.cfg.display.brand_color_names;
            if (!app->ApplyDisplayLive(g_draft.cfg.display))
                UiEcho(h, kEchoErr, L"已应用，但写入配置失败");
            InvalidateRect(h, nullptr, FALSE);
            return;
        case kWEmbNames:
            g_draft.cfg.display.embed_show_names = !g_draft.cfg.display.embed_show_names;
            if (!app->ApplyDisplayLive(g_draft.cfg.display))
                UiEcho(h, kEchoErr, L"已应用，但写入配置失败");
            InvalidateRect(h, nullptr, FALSE);
            return;
        case kWEmbIcons:
            g_draft.cfg.display.embed_brand_icons = !g_draft.cfg.display.embed_brand_icons;
            if (!app->ApplyDisplayLive(g_draft.cfg.display))
                UiEcho(h, kEchoErr, L"已应用，但写入配置失败");
            InvalidateRect(h, nullptr, FALSE);
            return;
        case kWEmbWindows:
            g_draft.cfg.display.embed_show_windows = !g_draft.cfg.display.embed_show_windows;
            if (!app->ApplyDisplayLive(g_draft.cfg.display))
                UiEcho(h, kEchoErr, L"已应用，但写入配置失败");
            InvalidateRect(h, nullptr, FALSE);
            return;
        case kWSlotClick:
            g_draft.cfg.display.slot_interactive = !g_draft.cfg.display.slot_interactive;
            if (!app->ApplyDisplayLive(g_draft.cfg.display))
                UiEcho(h, kEchoErr, L"已应用，但写入配置失败");
            InvalidateRect(h, nullptr, FALSE);
            return;
        default: return;
    }
}

HBRUSH ThemeInputBrush(HBRUSH& cache, int& cache_gen) {
    if (!cache || cache_gen != theme::UiThemeGen()) {
        if (cache) DeleteObject(cache);
        cache = CreateSolidBrush(theme::kSSurfLow2);
        cache_gen = theme::UiThemeGen();
    }
    return cache;
}

LRESULT CALLBACK DetailProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    TrayUi* self = (TrayUi*)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (m) {
        case WM_ERASEBKGND: {
            HDC hdc = (HDC)w;
            RECT rc{};
            GetClientRect(h, &rc);
            SetDCBrushColor(hdc, theme::kSbg);
            FillRect(hdc, &rc, (HBRUSH)GetStockObject(DC_BRUSH));
            return 1;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(h, &ps);
            PaintDetail(h, hdc, self);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_PRINT:
            if (l & PRF_CLIENT) PaintDetail(h, (HDC)w, self);
            break;
        case WM_SIZE:
            g_card_drag.ResetAll();
            SetCardMotionTimer(h, false);
            if (GetDpiForWindow(h) != (UINT)g_layout_dpi) {
                SetLayoutDpi(h);
                ApplyEditFonts(h);
            }
            if (self) self->Relayout();
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_DPICHANGED: {
            g_card_drag.ResetAll();
            SetCardMotionTimer(h, false);
            SetLayoutDpi(h);
            ApplyEditFonts(h);
            LPRECT r = (LPRECT)l;
            SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left,
                         r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            if (self) self->RebuildPage();
            return 0;
        }
        case WM_GETMINMAXINFO: {
            MINMAXINFO* mmi = (MINMAXINFO*)l;
            int minw = LS(kWinMinWDip), minh = LS(kWinMinHDip);
            HMONITOR mon = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(mon, &mi)) {
                minw = std::min(minw, (int)((mi.rcWork.right - mi.rcWork.left) / 2));
                minh = std::min(minh, (int)(mi.rcWork.bottom - mi.rcWork.top));
            }
            mmi->ptMinTrackSize.x = minw;
            mmi->ptMinTrackSize.y = minh;
            return 0;
        }
        case WM_NCCALCSIZE:
            if (!w) break;
            if (IsZoomed(h)) {
                RECT* r = (RECT*)l;
                UINT dpi = GetDpiForWindow(h);
                if (!dpi) dpi = 96;
                int f = GetSystemMetricsForDpi(SM_CXFRAME, dpi) +
                        GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
                r->left += f;
                r->top += f;
                r->right -= f;
                r->bottom -= f;
            }
            return 0;
        case WM_NCHITTEST: {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            RECT wr{};
            GetWindowRect(h, &wr);
            int x = pt.x - wr.left, y = pt.y - wr.top;
            int wpx = wr.right - wr.left, hpx = wr.bottom - wr.top;
            if (!IsZoomed(h)) {
                int b = LS(6);
                bool lft = x < b, rgt = x >= wpx - b, top = y < b, bot = y >= hpx - b;
                if (top && lft) return HTTOPLEFT;
                if (top && rgt) return HTTOPRIGHT;
                if (bot && lft) return HTBOTTOMLEFT;
                if (bot && rgt) return HTBOTTOMRIGHT;
                if (lft) return HTLEFT;
                if (rgt) return HTRIGHT;
                if (top) return HTTOP;
                if (bot) return HTBOTTOM;
            }
            if (y < LS(kTitleDip)) {
                POINT cpt = pt;
                ScreenToClient(h, &cpt);
                if (HitAt(cpt) < 0) return HTCAPTION;
            }
            break;
        }
        case WM_NCACTIVATE:
            return DefWindowProcW(h, m, w, (LPARAM)-1);
        case WM_NCLBUTTONDBLCLK:
            if (w == HTCAPTION) {
                ShowWindow(h, IsZoomed(h) ? SW_RESTORE : SW_MAXIMIZE);
                return 0;
            }
            break;
        case WM_MOUSEMOVE: {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            const bool cursor_moved = pt.x != g_cursor_pt.x || pt.y != g_cursor_pt.y;
            g_cursor_pt = pt;
            if (self && self->page() == kPageQuota) {
                int card_at = -1;
                if (!g_card_drag.Dragging()) {
                    for (size_t ci = 0; ci < g_qlayout.cards.size(); ++ci)
                        if (PtInRect(&g_qlayout.cards[ci], pt)) { card_at = (int)ci; break; }
                }
                if (card_at != g_card_hover) {
                    g_card_hover = card_at;
                    InvalidateRect(h, nullptr, FALSE);
                }
                // 右侧检查器趋势图交互十字准星跟踪
                static bool was_in_plot = false;
                const bool in_plot = !g_card_drag.Dragging() && g_insp.Open() &&
                                     PtInRect(&g_insp.layout.plot, pt) != FALSE;
                if (in_plot || was_in_plot) {
                    was_in_plot = in_plot;
                    InvalidateRect(h, nullptr, FALSE);
                }
            }
            if (cursor_moved && !g_detail_anim_on && pt.y >= LS(kTitleDip)) {
                InvalidateRect(h, nullptr, FALSE); // 非动画页跟随鼠标追光漫射
            }
            if (g_slide_drag) {
                RECT rc = RectOfHit(g_slide_drag);
                int vmin = -200, vmax = 200;
                SlideRange(g_slide_drag, vmin, vmax);
                int v = SliderValueFrom(rc, vmin, vmax, pt.x);
                ApplySlideLive(self, g_slide_drag, v);
                InvalidateRect(h, nullptr, FALSE);
            } else if (g_card_drag.Dragging()) {
                const int64_t now_ms = NowMono();
                const int64_t dt_ms = now_ms - g_card_drag.last_move_ms;
                if (dt_ms > 0 && dt_ms < 120) {
                    const float dt_s = (float)dt_ms / 1000.0f;
                    const float inst_vx = (float)(pt.x - g_card_drag.last_move_pt.x) / dt_s;
                    const float inst_vy = (float)(pt.y - g_card_drag.last_move_pt.y) / dt_s;
                    g_card_drag.vel_x = g_card_drag.vel_x * 0.55f + inst_vx * 0.45f;
                    g_card_drag.vel_y = g_card_drag.vel_y * 0.55f + inst_vy * 0.45f;
                } else if (dt_ms >= 120) {
                    g_card_drag.vel_x = 0.0f;
                    g_card_drag.vel_y = 0.0f;
                }
                g_card_drag.last_move_pt = pt;
                g_card_drag.last_move_ms = now_ms;
                if (self && self->AppPtr()) {
                    RECT content = CurrentQuotaContent(h, self->AppPtr(), self->page());
                    SyncCardDragMotion(h, self->AppPtr(), content);
                }
                SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
                InvalidateRect(h, nullptr, FALSE);
            } else {
                int hv = HitAt(pt);
                if (hv != g_hover) {
                    g_hover = hv;
                    InvalidateRect(h, nullptr, FALSE);
                }
                const bool is_drag_zone =
                    hv >= kWAccBase && (hv - kWAccBase) % kAccStride == kAccDrag &&
                    g_qlayout.vis_idx.size() >= 2;
                SetCursor(LoadCursorW(nullptr, is_drag_zone ? IDC_SIZEALL
                                                            : (hv > kWNone ? IDC_HAND
                                                                           : IDC_ARROW)));
                if (g_card_drag.press_vis >= 0 && g_pressed >= kWAccBase) {
                    int dx = pt.x - g_card_drag.start_pt.x, dy = pt.y - g_card_drag.start_pt.y;
                    if (abs(dx) > LS(6) || abs(dy) > LS(6)) {
                        BeginCardDrag(h, self, g_card_drag.press_vis, pt);
                    }
                }
            }
            if (!g_tracked) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
                if (TrackMouseEvent(&tme)) g_tracked = true;
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            g_tracked = false;
            if (!g_card_drag.Dragging()) g_cursor_pt = POINT{-1, -1};
            if (!g_card_drag.Dragging() && (g_hover != -1 || g_card_hover != -1 || g_insp.Open())) {
                g_hover = -1;
                g_card_hover = -1;
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_MOUSEWHEEL: {
            if (!self) break;
            const int delta = GET_WHEEL_DELTA_WPARAM(w);
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ScreenToClient(h, &pt);
            if (self->page() == kPageQuota) {
                if (g_insp.Open() && PtInRect(&g_insp.layout.panel, pt)) {
                    g_insp.scroll += delta > 0 ? -LS(56) : LS(56);
                } else {
                    const int old_sc = g_q.scroll;
                    g_q.scroll += delta > 0 ? -LS(64) : LS(64);
                    if (g_card_drag.Animating() && self->AppPtr()) {
                        RECT content = CurrentQuotaContent(h, self->AppPtr(), self->page());
                        ComputeQuota(self->AppPtr(), content);
                        const int dsc = g_q.scroll - old_sc;
                        if (dsc != 0) {
                            g_card_drag.ShiftY(-dsc);
                            if (g_card_drag.Dragging())
                                SyncCardDragMotion(h, self->AppPtr(), content);
                        }
                    }
                }
            } else if (self->page() == kPageDisplay) {
                g_dscroll += delta > 0 ? -LS(64) : LS(64);
            } else {
                break;
            }
            self->Relayout();
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            int id = HitAt(pt);
            if (id > kWNone) {
                if (IsSlideId(id)) {
                    g_slide_drag = id;
                    RECT src = RectOfHit(id);
                    int vmin = -200, vmax = 200;
                    SlideRange(id, vmin, vmax);
                    int v = SliderValueFrom(src, vmin, vmax, pt.x);
                    ApplySlideLive(self, id, v);
                } else {
                    g_pressed = id;
                    if (id >= kWAccBase && id < kWAccBase + kAccMaxCount * kAccStride) {
                        const int sub = (id - kWAccBase) % kAccStride;
                        if ((sub == kAccDrag || sub == kAccBody) &&
                            g_qlayout.vis_idx.size() >= 2) {
                            int vi = (id - kWAccBase) / kAccStride;
                            if (vi >= 0 && vi < (int)g_qlayout.vis_idx.size()) {
                                g_card_drag.press_vis = vi;
                                g_card_drag.start_pt = pt;
                            }
                        }
                    }
                }
                SetCapture(h);
                InvalidateRect(h, nullptr, FALSE);
                return 0;
            }
            break;
        }
        case WM_LBUTTONUP: {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            const int drag = g_slide_drag;
            g_slide_drag = 0;
            if (g_card_drag.Dragging()) {
                g_cursor_pt = pt;
                if (self && self->AppPtr()) {
                    RECT content = CurrentQuotaContent(h, self->AppPtr(), self->page());
                    SyncCardDragMotion(h, self->AppPtr(), content);
                }
                FinishCardDrag(h, self, true);
                return 0;
            }
            if (GetCapture() == h) ReleaseCapture();
            if (drag) {
                CommitSlide(self, drag);
                InvalidateRect(h, nullptr, FALSE);
                return 0;
            }
            g_card_drag.press_vis = -1;
            g_pressed = -1;
            int id = HitAt(pt);
            if (id > kWNone) {
                // 在卡片头部或主体点击未拖拽（<=6 DIP）打开该账户检查器
                if (id >= kWAccBase && id < kWAccBase + kAccMaxCount * kAccStride) {
                    const int sub = (id - kWAccBase) % kAccStride;
                    if (sub == kAccDrag || sub == kAccBody) {
                        int vi = (id - kWAccBase) / kAccStride;
                        HandleAction(self, h, kWAccBase + vi * kAccStride + kAccSelect);
                        return 0;
                    }
                }
                HandleAction(self, h, id);
                return 0;
            }
            InvalidateRect(h, nullptr, FALSE);
            break;
        }
        case WM_RBUTTONDOWN:
            if (g_card_drag.Dragging()) {
                FinishCardDrag(h, self, false);
                return 0;
            }
            break;
        case WM_KEYDOWN:
            if (w == VK_ESCAPE && g_card_drag.Dragging()) {
                FinishCardDrag(h, self, false);
                return 0;
            }
            break;
        case WM_CAPTURECHANGED:
            g_pressed = -1;
            g_slide_drag = 0;
            g_card_drag.press_vis = -1;
            if (g_card_drag.Dragging()) {
                FinishCardDrag(h, self, false);
            } else {
                InvalidateRect(h, nullptr, FALSE);
            }
            break;
        case WM_CTLCOLOREDIT: {
            HDC hdc = (HDC)w;
            SetTextColor(hdc, theme::kSOnSurf);
            SetBkColor(hdc, theme::kSSurfLow2);
            static HBRUSH input_br = nullptr;
            static int input_br_gen = -1;
            return (LRESULT)ThemeInputBrush(input_br, input_br_gen);
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = (HDC)w;
            int id = GetDlgCtrlID((HWND)l);
            if (IsQuotaEditId(id)) {
                SetTextColor(hdc, theme::kSOutline);
                SetBkColor(hdc, theme::kSSurfLow2);
                static HBRUSH input_br2 = nullptr;
                static int input_br2_gen = -1;
                return (LRESULT)ThemeInputBrush(input_br2, input_br2_gen);
            }
            LRESULT out = 0;
            if (theme::HandleDialogMessage(h, m, w, l, &out)) return out;
            break;
        }
        case WM_SYSCOMMAND:
            if ((w & 0xFFF0) == SC_CLOSE) {
                if (self) self->CloseDetail();
                return 0;
            }
            break;
        case WM_CLOSE:
            if (self) self->CloseDetail();
            return 0;
        case WM_COMMAND: {
            int id = LOWORD(w), code = HIWORD(w);
            HWND ctl = (HWND)l;
            bool from_own = ctl && GetAncestor(ctl, GA_ROOT) == h;
            if (from_own && IsQuotaEditId(id) &&
                (code == EN_SETFOCUS || code == EN_KILLFOCUS || code == EN_CHANGE)) {
                if (id == kEditAddKey && code == EN_CHANGE) {
                    if (auto guessed = GuessProviderFromKey(EditTextUtf8(ctl))) {
                        App* app = self ? self->AppPtr() : nullptr;
                        if (app && app->Accounts().empty()) {
                            int rt = *guessed == AccountType::Glm ? 1
                                     : (*guessed == AccountType::Deepseek ? 2
                                        : (*guessed == AccountType::OpenRouter ? 3 : 0));
                            if (g_q.radar_type != rt) {
                                g_q.radar_type = rt;
                                UiEcho(h, kEchoInfo,
                                       (std::wstring(L"已自动识别为 ") +
                                        Utf8ToWide(ProviderDefaultAlias(*guessed)))
                                           .c_str());
                            }
                        } else if (g_q.add_open) {
                            for (int ti = 0; ti < ui::kAddTypeCount; ++ti) {
                                if (kAddTypes[ti] == *guessed && g_q.add_type != ti) {
                                    g_q.add_type = ti;
                                    UiEcho(h, kEchoInfo,
                                           (std::wstring(L"已自动识别为 ") + AddTypeLabel(ti))
                                               .c_str());
                                    break;
                                }
                            }
                        }
                    }
                }
                InvalidateRect(h, nullptr, FALSE);
                return 0;
            }
            if (self && self->OnCommand(id, code, h)) return 0;
            break;
        }
        case WM_NCDESTROY:
            if (self) self->OnDetailClosed();
            return 0;
        case WM_TIMER:
            if (w == kTimerEcho) {
                const int64_t now = NowMono();
                if (!g_echo.text.empty() && g_echo.until > now) return 0;
                if (!g_echo.text.empty()) {
                    g_echo.text.clear();
                    InvalidateRect(h, nullptr, FALSE);
                }
                KillTimer(h, kTimerEcho);
                return 0;
            }
            if (w == kTimerDetailAnim) {
                if (self && self->page() == kPageQuota && IsWindowVisible(h) && !IsIconic(h)) {
                    g_detail_anim_sec = (double)(NowMono() - g_detail_anim_start) / 1000.0;
                    if (!g_card_motion_on) InvalidateRect(h, nullptr, FALSE);
                } else {
                    SyncDetailAnimTimer(h, kPageDisplay);
                }
                return 0;
            }
            if (w == kTimerCardMotion) {
                if (self && self->page() == kPageQuota && self->AppPtr() && IsWindowVisible(h) &&
                    !IsIconic(h)) {
                    if (g_detail_anim_start > 0)
                        g_detail_anim_sec = (double)(NowMono() - g_detail_anim_start) / 1000.0;
                    RECT content = CurrentQuotaContent(h, self->AppPtr(), self->page());
                    if (!StepCardDragMotion(h, self->AppPtr(), content))
                        SetCardMotionTimer(h, false);
                    InvalidateRect(h, nullptr, FALSE);
                } else {
                    g_card_drag.ResetAll();
                    SetCardMotionTimer(h, false);
                }
                return 0;
            }
            break;
        default: break;
    }
    return DefWindowProcW(h, m, w, l);
}

// =========================================================
// 主窗口生命周期与页面管理
// =========================================================
void TrayUi::ToggleDetail() {
    if (!detail_) { ShowDetail(); return; }
    if (!IsWindowVisible(detail_) || IsIconic(detail_)) { ShowDetail(); return; }
    if (GetForegroundWindow() == detail_) {
        CloseDetail();
    } else {
        ShowWindow(detail_, SW_SHOW);
        SetForegroundWindow(detail_);
    }
}

void TrayUi::ShowDetail() {
    const bool created = detail_ == nullptr;
    if (!detail_) {
        DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_THICKFRAME | WS_SYSMENU |
                      WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
        if (!EnsureClass(kDetailClass, DetailProc, inst_)) return;
        SetLayoutDpi(msg_wnd_);
        detail_ = CreateWindowExW(0, kDetailClass, L"QuotaBar", style,
                                  CW_USEDEFAULT, CW_USEDEFAULT, LS(kWinWDip), LS(kWinHDip),
                                  msg_wnd_, nullptr, inst_, nullptr);
        if (!detail_) return;
        SetWindowLongPtrW(detail_, GWLP_USERDATA, (LONG_PTR)this);
        {
            UINT dpi = GetDpiForWindow(detail_);
            UINT dpx = 0, dpy = 0;
            if (!dpi) {
                HMONITOR mon0 = MonitorFromWindow(detail_, MONITOR_DEFAULTTONEAREST);
                if (SUCCEEDED(GetDpiForMonitor(mon0, MDT_EFFECTIVE_DPI, &dpx, &dpy)) && dpx)
                    dpi = dpx;
            }
            if (dpi) g_layout_dpi = (int)dpi;
        }
        RebuildPage();
        RECT wr{0, 0, LS(kWinWDip), LS(kWinHDip)};
        AdjustWindowRectEx(&wr, style, FALSE, 0);
        HMONITOR mon = MonitorFromWindow(msg_wnd_, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoW(mon, &mi);
        int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
        ww = std::min(ww, (int)(mi.rcWork.right - mi.rcWork.left) - LS(16));
        wh = std::min(wh, (int)(mi.rcWork.bottom - mi.rcWork.top) - LS(16));
        SetWindowPos(detail_, nullptr,
                     mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - ww) / 2,
                     mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - wh) / 2,
                     ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    UpdateDetailText();
    const bool was_visible = IsWindowVisible(detail_) != FALSE;
    const bool iconic = IsIconic(detail_) != FALSE;
    bool animated = false;
    if (iconic) {
        ShowWindow(detail_, SW_RESTORE);
    } else {
        animated = !was_visible && theme::AnimationsEnabled() &&
                   AnimateWindow(detail_, 140, AW_BLEND);
        if (!animated) ShowWindow(detail_, SW_SHOW);
    }
    InvalidateRect(detail_, nullptr, FALSE);
    SetForegroundWindow(detail_);
    g_detail_anim_start = NowMono();
    SyncDetailAnimTimer(detail_, page_);
    Log::WriteF(LogLevel::Info, "ui", "show detail: created=%d was_vis=%d animated=%d iconic=%d",
                created ? 1 : 0, was_visible ? 1 : 0, animated ? 1 : 0, iconic ? 1 : 0);
}

void TrayUi::ShowQuotaAddPanel() {
    page_ = kPageQuota;
    g_q.add_open = true;
    if (detail_) RebuildPage();
    ShowDetail();
}

void TrayUi::ShowAccountInspector(const std::string& account_id) {
    page_ = kPageQuota;
    g_insp.Select(account_id);
    if (detail_) RebuildPage();
    ShowDetail();
}

void TrayUi::ShowMainAt(int page) {
    if (page < 0 || page >= kPageCount) page = kPageQuota;
    if (detail_) SetPage(page);
    else page_ = page;
    ShowDetail();
}

void TrayUi::SetPage(int page) {
    if (page < 0 || page >= kPageCount) return;
    if (!detail_ || page == page_) return;
    if (page != kPageDisplay && app_ && app_->IsArrangeMode()) app_->SetArrangeMode(false);
    page_ = page;
    RebuildPage();
}

void TrayUi::RebuildPage() {
    if (!detail_) return;
    g_pressed = -1;
    g_hover = -1;
    g_card_hover = -1;
    g_slide_drag = 0;
    g_card_drag.ResetAll();
    SetCardMotionTimer(detail_, false);
    g_links.clear();
    DestroyChildren(detail_);
    g_draft.cfg = app_->Cfg();
    g_draft.slot = app_->Cfg().display.slot_offset_x_dip;
    if (page_ == kPageResetMonitor) app_->StartAihotMonitor();
    CreatePageControls();
    ApplyEditFonts(detail_);
    theme::ModernizeDialog(detail_);
    Relayout();
    UpdateDetailText();
    SyncDetailAnimTimer(detail_, page_);
    InvalidateRect(detail_, nullptr, TRUE);
}

void TrayUi::CloseDetail() {
    if (!detail_) return;
    SyncDetailAnimTimer(detail_, kPageDisplay);
    g_card_drag.ResetAll();
    SetCardMotionTimer(detail_, false);
    if (app_ && app_->IsArrangeMode()) app_->SetArrangeMode(false);
    Log::Write(LogLevel::Info, "ui", "close detail");
    if (theme::AnimationsEnabled() && IsWindowVisible(detail_))
        AnimateWindow(detail_, 140, AW_BLEND | AW_HIDE);
    DestroyWindow(detail_);
}

void TrayUi::Relayout() {
    if (!detail_ || !app_) return;
    RECT rc{};
    GetClientRect(detail_, &rc);
    const bool insp_open = page_ == kPageQuota && g_insp.Open() &&
                           app_->FindAccount(g_insp.account_id) != nullptr;
    RECT content{}, drawer{};
    ComputeShellRects(rc.right, rc.bottom, page_, insp_open, content, drawer);

    if (page_ == kPageQuota) {
        QuotaLayout Lq = ComputeQuota(app_, content);
        const RECT qvp{content.left, content.top + LS(kQuotaHeadDip), content.right,
                       content.bottom};
        auto place_edit = [&](HWND e, const RECT& r, const RECT& clip) {
            if (!e) return;
            if (r.top < clip.top || r.bottom > clip.bottom || r.right <= r.left) {
                ShowWindow(e, SW_HIDE);
                return;
            }
            MoveWindow(e, r.left, r.top, r.right - r.left, r.bottom - r.top, TRUE);
            ShowWindow(e, SW_SHOW);
        };
        HWND aa = GetDlgItem(detail_, kEditAddAlias);
        HWND ak = GetDlgItem(detail_, kEditAddKey);
        if (Lq.empty_state) {
            place_edit(ak, RECT{Lq.radar_key.left + LS(38), Lq.radar_key.top + LS(6),
                                Lq.radar_key.right - LS(74), Lq.radar_key.bottom - LS(6)},
                       qvp);
            place_edit(aa, RECT{Lq.radar_alias.left + LS(10), Lq.radar_alias.top + LS(4),
                                Lq.radar_alias.right - LS(10), Lq.radar_alias.bottom - LS(4)},
                       qvp);
        } else {
            const bool add_key_visible =
                g_q.add_open && ProviderUsesApiKey(kAddTypes[g_q.add_type]);
            if (aa) {
                if (g_q.add_open)
                    place_edit(aa, RECT{Lq.ap_alias.left + LS(10), Lq.ap_alias.top + LS(4),
                                        Lq.ap_alias.right - LS(10), Lq.ap_alias.bottom - LS(4)},
                               qvp);
                else ShowWindow(aa, SW_HIDE);
            }
            if (ak) {
                if (add_key_visible)
                    place_edit(ak, RECT{Lq.ap_key.left + LS(38), Lq.ap_key.top + LS(5),
                                        Lq.ap_key.right - LS(94), Lq.ap_key.bottom - LS(5)},
                               qvp);
                else ShowWindow(ak, SW_HIDE);
            }
        }
        // 右侧检查器抽屉输入框（仅 2 枚单例 EDIT，随抽屉视口严格裁剪）
        if (insp_open) {
            ui::InspectorLayout Li = ComputeInspector(app_, drawer);
            HWND ia = GetDlgItem(detail_, kEditInspAlias);
            HWND ik = GetDlgItem(detail_, kEditInspKey);
            place_edit(ia, RECT{Li.alias_box.left + LS(10), Li.alias_box.top + LS(4),
                                Li.alias_box.right - LS(10), Li.alias_box.bottom - LS(4)},
                       Li.vp);
            place_edit(ik, RECT{Li.key_box.left + LS(32), Li.key_box.top + LS(4),
                                Li.key_box.right - LS(92), Li.key_box.bottom - LS(4)},
                       Li.vp);
        }
    }
}

void TrayUi::OnDetailClosed() {
    SyncDetailAnimTimer(detail_, kPageDisplay);
    SetCardMotionTimer(detail_, false);
    if (app_ && app_->IsArrangeMode()) app_->SetArrangeMode(false);
    g_insp.Close();
    detail_ = nullptr;
    g_hover = -1;
    g_pressed = -1;
    g_card_hover = -1;
    g_slide_drag = 0;
    g_card_drag.ResetAll();
    g_tracked = false;
    g_links.clear();
    g_echo.text.clear();
}

void TrayUi::UpdateDetailText() {
    if (!detail_ || !app_) return;
    std::wstring title = std::wstring(L"QuotaBar — ") + PageTitle(page_);
    SetWindowTextW(detail_, title.c_str());
    InvalidateRect(detail_, nullptr, FALSE);
}

bool TrayUi::PreTranslateMessage(MSG* m) {
    if (!detail_ || !m || !m->hwnd) return false;
    if (m->hwnd != detail_ && !IsChild(detail_, m->hwnd)) return false;
    if ((m->message == WM_KEYDOWN || m->message == WM_SYSKEYDOWN) &&
        page_ == kPageDisplay && (m->wParam == VK_LEFT || m->wParam == VK_RIGHT)) {
        const bool alt = GetKeyState(VK_MENU) < 0;
        const bool shift = GetKeyState(VK_SHIFT) < 0;
        HWND focus = GetFocus();
        wchar_t cls[16]{};
        bool focus_edit = focus && IsChild(detail_, focus) &&
                          GetClassNameW(focus, cls, 16) > 0 && wcscmp(cls, L"Edit") == 0;
        if (alt || (shift && !focus_edit)) {
            if (app_->Cfg().display.mode != DisplayMode::Embed) return false;
            int d = (m->wParam == VK_RIGHT ? 1 : -1) * (shift ? 4 : 1);
            NudgeSlot(this, d);
            return true;
        }
    }
    return IsDialogMessageW(detail_, m) != FALSE;
}

void TrayUi::CreatePageControls() {
    auto mk_edit = [&](int id, bool password, int limit) {
        HWND e = CreateWindowExW(0, L"EDIT", L"",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL |
                                     (password ? ES_PASSWORD : 0),
                                 0, 0, 10, 10, detail_, (HMENU)(INT_PTR)id, nullptr, nullptr);
        SendMessageW(e, EM_SETLIMITTEXT, limit, 0);
        return e;
    };
    if (page_ != kPageQuota || !app_) return;
    if (app_->Accounts().empty()) {
        mk_edit(kEditAddKey, g_q.add_mask, 4096);
        mk_edit(kEditAddAlias, false, 64);
        return;
    }
    if (g_q.add_open) {
        mk_edit(kEditAddAlias, false, 64);
        if (ProviderUsesApiKey(kAddTypes[g_q.add_type]))
            mk_edit(kEditAddKey, g_q.add_mask, 4096);
    }
    if (g_insp.Open()) {
        if (const AccountState* st = app_->FindAccount(g_insp.account_id)) {
            std::wstring alias = Utf8ToWide(
                st->cfg.alias.empty() ? ProviderDefaultAlias(st->cfg.type) : st->cfg.alias);
            SetWindowTextW(mk_edit(kEditInspAlias, false, 64), alias.c_str());
            if (ProviderUsesApiKey(st->cfg.type)) {
                HWND ke = mk_edit(kEditInspKey, g_insp.key_masked, 4096);
                SetWindowTextW(ke, Utf8ToWide(app_->GetAccountKey(st->cfg.id)).c_str());
            }
        } else {
            g_insp.Close();
        }
    }
}

bool TrayUi::OnCommand(int id, int code, HWND h) {
    (void)code;
    switch (id) {
        case IDOK:
            if (page_ == kPageQuota && app_) {
                HWND focus = GetFocus();
                int fid = focus ? GetDlgCtrlID(focus) : 0;
                if (g_insp.Open() && (fid == kEditInspAlias || fid == kEditInspKey)) {
                    HandleAction(this, h, kWInspSave);
                } else if (app_->Accounts().empty()) {
                    HandleAction(this, h, kWRadarCreate);
                } else if (g_q.add_open) {
                    HandleAction(this, h, kWAddCreate);
                }
            }
            return true;
        case IDCANCEL:
            if (g_card_drag.Dragging()) {
                FinishCardDrag(detail_, this, false);
            } else if (app_ && app_->IsArrangeMode()) {
                app_->SetArrangeMode(false);
                UiEcho(h, kEchoOk, L"已退出定位模式");
                InvalidateRect(h, nullptr, FALSE);
            } else if (page_ == kPageQuota && g_insp.Open()) {
                g_insp.Close();
                RebuildPage();
            } else {
                CloseDetail();
            }
            return true;
        default:
            return false;
    }
}

} // namespace qb
