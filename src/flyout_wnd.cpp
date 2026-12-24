// flyout_wnd.cpp — Layer 1「Quick Peek 战术快览浮层」实现。
// 双缓冲 GDI+ 绘制，复用 theme / ui_icons / provider_icons / ui_layout 原语，
// 独立于 detail_shell 的 g_hits/g_qlayout 全局，零跨窗状态污染。
#include "flyout_wnd.hpp"
#include "app.hpp"
#include "log.hpp"
#include "provider_icons.hpp"
#include "providers.hpp"
#include "theme.hpp"
#include "tray_ui_internal.hpp"
#include "ui_icons.hpp"
#include "util.hpp"
#include <objidl.h>
#include <commctrl.h>
#include <gdiplus.h>
#include <shellscalingapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace qb {

namespace {
constexpr wchar_t kFlyoutClass[] = L"QuotaBarFlyoutWnd";
constexpr int kEditFlyoutKey = 4101;
constexpr UINT_PTR kTimerFlyoutEcho = 11;
constexpr UINT_PTR kTimerFlyoutAnim = 12;
constexpr UINT kFlyoutAnimMs = 33; // ~30fps，仅浮层可见期间运行，收起立即销毁

enum {
    kFNone = 0,
    kFRefresh = 1,
    kFPause = 2,
    kFOpenStudio = 3,
    kFBannerAction = 4,
    kFBannerDismiss = 5,
    kFBannerSubmit = 6,
    kFBannerCancel = 7,
    kFAdd = 8,
    kFSettings = 9,
    kFEmptyCta = 10,
    kFPausedRow = 11,
    kFRowBase = 100, // kFRowBase + i*4 + {0=行体, 1=Pin 开关}
};
constexpr int kFRowStride = 4;
constexpr int kFRowBody = 0;
constexpr int kFRowPin = 1;
} // namespace

bool FlyoutWnd::Init(HINSTANCE hinst, HWND msg_wnd, App* app) {
    inst_ = hinst;
    msg_wnd_ = msg_wnd;
    app_ = app;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &FlyoutWnd::WndProc;
    wc.hInstance = hinst;
    wc.lpszClassName = kFlyoutClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc);
    return true;
}

void FlyoutWnd::Shutdown() {
    StopAnimTimer();
    DestroyBannerEdit();
    if (edit_font_) {
        DeleteObject(edit_font_);
        edit_font_ = nullptr;
    }
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    ReleaseBuffer();
}

void FlyoutWnd::ReleaseBuffer() {
    if (mem_bmp_) {
        SelectObject(mem_dc_, mem_old_);
        DeleteObject(mem_bmp_);
        mem_bmp_ = nullptr;
    }
    if (mem_dc_) {
        DeleteDC(mem_dc_);
        mem_dc_ = nullptr;
    }
    buf_w_ = buf_h_ = 0;
}

bool FlyoutWnd::IsVisible() const {
    return hwnd_ && IsWindow(hwnd_) && IsWindowVisible(hwnd_) != FALSE;
}

void FlyoutWnd::EnsureWindow() {
    if (hwnd_ && IsWindow(hwnd_)) return;
    DWORD style = WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
    DWORD ex = WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
    hwnd_ = CreateWindowExW(ex, kFlyoutClass, L"QuotaBar Quick Peek", style, 0, 0, 100, 100,
                            msg_wnd_, nullptr, inst_, this);
    if (!hwnd_) return;
    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, (LONG_PTR)this);
    theme::ApplyWindowChrome(hwnd_);
}

FlyoutWnd::BannerInfo FlyoutWnd::ResolveBanner() const {
    BannerInfo out;
    if (!app_) return out;
    // 优先级 1：活动 API Key 账户 401/403 凭证失效 → 支持浮层内联更新 Key
    for (const auto& a : app_->Accounts()) {
        if (!a.cfg.enabled || !ProviderUsesApiKey(a.cfg.type)) continue;
        if (a.snap.status == FetchStatus::AuthError) {
            out.kind = BannerKind::AuthError;
            out.account_id = a.cfg.id;
            std::wstring name =
                Utf8ToWide(a.cfg.alias.empty() ? ProviderDefaultAlias(a.cfg.type) : a.cfg.alias);
            out.title = name + L" 密钥失效";
            return out;
        }
    }
    // 优先级 2：本机自动发现尚未接入的免密服务（仅当已有账户时提示；零账户直接进引导）
    if (!app_->Accounts().empty()) {
        if (!dismissed_ag_ && !app_->Cfg().HasType(AccountType::Antigravity) &&
            app_->AntigravityHubReady()) {
            out.kind = BannerKind::LocalAg;
            out.title = L"检测到运行中的 Antigravity";
            return out;
        }
        if (!dismissed_codex_ && !app_->Cfg().HasType(AccountType::Codex) &&
            app_->CodexAuthReady()) {
            out.kind = BannerKind::LocalCodex;
            out.title = L"检测到 Codex CLI 登录态";
            return out;
        }
    }
    return out;
}

void FlyoutWnd::EnsureBannerEdit() {
    if (!hwnd_ || !banner_edit_open_) return;
    if (!edit_key_) {
        edit_key_ = CreateWindowExW(0, L"EDIT", L"",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL |
                                        ES_PASSWORD,
                                    0, 0, 10, 10, hwnd_, (HMENU)(INT_PTR)kEditFlyoutKey, nullptr,
                                    nullptr);
        SendMessageW(edit_key_, EM_SETLIMITTEXT, 4096, 0);
        SendMessageW(edit_key_, EM_SETPASSWORDCHAR, (WPARAM)L'●', 0);
        SendMessageW(edit_key_, EM_SETCUEBANNER, TRUE, (LPARAM)L"粘贴新 API Key，回车保存");
    }
    if (edit_font_dpi_ != dpi_ || !edit_font_) {
        if (edit_font_) DeleteObject(edit_font_);
        int fh = -MulDiv(10, dpi_, 72);
        edit_font_ = CreateFontW(fh, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH | FF_DONTCARE, theme::kFontMono);
        edit_font_dpi_ = dpi_;
    }
    SendMessageW(edit_key_, WM_SETFONT, (LPARAM)edit_font_, TRUE);
    const RECT& er = layout_.banner_edit;
    if (er.right > er.left && er.bottom > er.top) {
        MoveWindow(edit_key_, er.left + LS(8), er.top + LS(5), er.right - er.left - LS(16),
                   er.bottom - er.top - LS(10), TRUE);
        ShowWindow(edit_key_, SW_SHOW);
    }
}

void FlyoutWnd::DestroyBannerEdit() {
    if (edit_key_) {
        DestroyWindow(edit_key_);
        edit_key_ = nullptr;
    }
    banner_edit_open_ = false;
}

void FlyoutWnd::SyncLayoutAndPos(bool reposition) {
    if (!hwnd_ || !app_) return;
    // 取锚点所在显示器 DPI（Per-Monitor V2）
    POINT ref_pt = (last_anchor_.right > last_anchor_.left)
                       ? POINT{(last_anchor_.left + last_anchor_.right) / 2, last_anchor_.top}
                       : POINT{0, 0};
    HMONITOR mon = MonitorFromPoint(ref_pt, MONITOR_DEFAULTTONEAREST);
    UINT dpx = 96, dpy = 96;
    if (SUCCEEDED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dpx, &dpy)) && dpx) dpi_ = (int)dpx;

    cards_ = app_->DetailCards(true);
    BannerInfo bi = ResolveBanner();
    if (bi.kind != BannerKind::AuthError && banner_edit_open_) DestroyBannerEdit();

    int paused_n = 0;
    for (const auto& a : app_->Accounts())
        if (!a.cfg.enabled) ++paused_n;

    ui::FlyoutIn in;
    in.has_banner = bi.kind != BannerKind::None;
    in.banner_inline_edit = banner_edit_open_ && bi.kind == BannerKind::AuthError;
    in.banner_dismissible = (bi.kind == BannerKind::LocalAg || bi.kind == BannerKind::LocalCodex);
    in.paused_count = paused_n;
    in.scroll = scroll_;
    for (const auto& c : cards_) {
        ui::FlyoutRowIn ri;
        ri.has_sub_pool = !c.sub_pools.empty();
        const HeroWindowPick hp = PickHeroWindows(c);
        const bool has_err = c.status_tone == DetailTone::Bad || c.status_tone == DetailTone::Warn;
        ri.has_runway = hp.hero >= 0 || has_err || !c.spend_text.empty() || c.rows.empty() ||
                        (c.status_tone == DetailTone::Muted && !c.status_text.empty());
        // 百分比类主光柱已内嵌倒计时，不再另起冗长第三行
        ri.has_reset = !ri.has_runway && !FormatFlyoutResetText(c).empty();
        in.rows.push_back(ri);
    }
    layout_ = ui::ComputeFlyoutLayout(in, dpi_, scroll_);

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(mon, &mi);
    POINT pos = ui::ComputeFlyoutAnchor(last_anchor_, mi.rcWork,
                                        SIZE{layout_.win_w, layout_.win_h}, dpi_);
    if (reposition) {
        SetWindowPos(hwnd_, HWND_TOPMOST, pos.x, pos.y, layout_.win_w, layout_.win_h,
                     SWP_NOACTIVATE);
    } else {
        RECT cur{};
        GetWindowRect(hwnd_, &cur);
        // 高度变化时保持底缘不动（贴任务栏向上生长，不向下穿进任务栏）
        int ny = cur.bottom - layout_.win_h;
        const int margin = LS(8);
        if (ny < mi.rcWork.top + margin) ny = mi.rcWork.top + margin;
        SetWindowPos(hwnd_, HWND_TOPMOST, cur.left, ny, layout_.win_w, layout_.win_h,
                     SWP_NOACTIVATE);
    }
    if (banner_edit_open_) EnsureBannerEdit();
}

void FlyoutWnd::Toggle(const RECT& anchor_rc) {
    if (IsVisible()) {
        Hide();
        return;
    }
    // 260ms 失焦防反弹：点击任务栏嵌入条/托盘关闭已开的浮层时，WA_INACTIVE 先于 LBUTTONUP 到达
    if (NowMono() - last_hide_mono_ < 260) return;
    ShowAt(anchor_rc);
}

void FlyoutWnd::StartAnimTimer() {
    if (!hwnd_ || anim_timer_on_ || !theme::AnimationsEnabled()) return;
    if (anim_start_mono_ == 0) anim_start_mono_ = NowMono();
    if (SetTimer(hwnd_, kTimerFlyoutAnim, kFlyoutAnimMs, nullptr)) anim_timer_on_ = true;
}

void FlyoutWnd::StopAnimTimer() {
    if (hwnd_ && anim_timer_on_) KillTimer(hwnd_, kTimerFlyoutAnim);
    anim_timer_on_ = false;
}

void FlyoutWnd::ShowAt(const RECT& anchor_rc) {
    if (!app_) return;
    last_anchor_ = anchor_rc;
    scroll_ = 0;
    hover_ = -1;
    pressed_ = -1;
    cursor_pt_ = {-1000, -1000};
    EnsureWindow();
    if (!hwnd_) return;
    theme::ApplyUiThemeToWindow(hwnd_);
    SyncLayoutAndPos(true);
    anim_start_mono_ = NowMono();
    const bool anim = theme::AnimationsEnabled() &&
                      AnimateWindow(hwnd_, 110, AW_BLEND);
    if (!anim) ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
    StartAnimTimer();
    InvalidateRect(hwnd_, nullptr, FALSE);
    Log::WriteF(LogLevel::Info, "flyout", "show %dx%d dpi=%d cards=%d", layout_.win_w,
                layout_.win_h, dpi_, (int)cards_.size());
}

void FlyoutWnd::Hide() {
    if (!hwnd_ || hiding_) return;
    if (!IsWindowVisible(hwnd_)) return;
    hiding_ = true;
    StopAnimTimer();
    DestroyBannerEdit();
    last_hide_mono_ = NowMono();
    hover_ = -1;
    pressed_ = -1;
    cursor_pt_ = {-1000, -1000};
    if (theme::AnimationsEnabled())
        AnimateWindow(hwnd_, 90, AW_BLEND | AW_HIDE);
    else
        ShowWindow(hwnd_, SW_HIDE);
    hiding_ = false;
}

void FlyoutWnd::Refresh() {
    if (!IsVisible()) return;
    SyncLayoutAndPos(false);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void FlyoutWnd::ApplyTheme() {
    if (!hwnd_) return;
    theme::ApplyUiThemeToWindow(hwnd_);
    if (edit_key_) InvalidateRect(edit_key_, nullptr, TRUE);
    if (IsVisible()) InvalidateRect(hwnd_, nullptr, FALSE);
}

void FlyoutWnd::ShowEcho(int kind, const std::wstring& text) {
    if (!IsVisible()) return;
    SetInlineEcho(kind, text);
}

void FlyoutWnd::SetInlineEcho(int kind, const std::wstring& text) {
    echo_kind_ = kind;
    echo_text_ = text;
    echo_until_ = NowMono() + 2400;
    if (hwnd_) {
        SetTimer(hwnd_, kTimerFlyoutEcho, 250, nullptr);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void FlyoutWnd::SubmitInlineKey() {
    BannerInfo bi = ResolveBanner();
    if (bi.kind != BannerKind::AuthError || !edit_key_ || !app_) return;
    std::string key = EditTextUtf8(edit_key_);
    if (Trim(key).empty()) {
        SetInlineEcho(kEchoErr, L"请粘贴有效的 API Key");
        return;
    }
    std::wstring alias;
    if (const AccountState* st = app_->FindAccount(bi.account_id))
        alias = Utf8ToWide(st->cfg.alias);
    auto rc = app_->UpdateAccount(bi.account_id, alias, key);
    if (rc == App::AccountCommit::IoError) {
        SetInlineEcho(kEchoErr, L"密钥写入失败，请重试");
        return;
    }
    DestroyBannerEdit();
    SetInlineEcho(kEchoOk, L"已更新密钥，正在验证…");
    SyncLayoutAndPos(false);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

bool FlyoutWnd::PreTranslateMessage(MSG* m) {
    if (!IsVisible() || !m || !m->hwnd) return false;
    if (m->hwnd != hwnd_ && !IsChild(hwnd_, m->hwnd)) return false;
    if (m->message == WM_KEYDOWN) {
        if (m->wParam == VK_ESCAPE) {
            if (banner_edit_open_) {
                DestroyBannerEdit();
                SyncLayoutAndPos(false);
                InvalidateRect(hwnd_, nullptr, FALSE);
            } else {
                Hide();
            }
            return true;
        }
        if (m->wParam == VK_RETURN && banner_edit_open_) {
            SubmitInlineKey();
            return true;
        }
        if (m->wParam == VK_F5 && !banner_edit_open_) {
            HandleAction(kFRefresh);
            return true;
        }
    }
    return false;
}

void FlyoutWnd::HandleAction(int id) {
    if (!app_) return;
    switch (id) {
        case kFRefresh:
            app_->CmdRefreshAll();
            return;
        case kFPause:
            app_->CmdTogglePause();
            SetInlineEcho(kEchoInfo, app_->Cfg().query.pause ? L"已暂停自动查询" : L"已恢复自动查询");
            Refresh();
            return;
        case kFOpenStudio:
        case kFEmptyCta:
        case kFPausedRow:
            Hide();
            app_->CmdOpenQuota();
            return;
        case kFAdd:
            Hide();
            app_->CmdOpenQuotaAdd();
            return;
        case kFSettings:
            Hide();
            app_->CmdOpenDisplay();
            return;
        case kFBannerAction: {
            BannerInfo bi = ResolveBanner();
            if (bi.kind == BannerKind::AuthError) {
                banner_edit_open_ = true;
                SyncLayoutAndPos(false);
                if (edit_key_) SetFocus(edit_key_);
                InvalidateRect(hwnd_, nullptr, FALSE);
            } else if (bi.kind == BannerKind::LocalAg) {
                if (app_->AddAccount(AccountType::Antigravity, L"", "")) {
                    SetInlineEcho(kEchoOk, L"已接入 Antigravity");
                    Refresh();
                }
            } else if (bi.kind == BannerKind::LocalCodex) {
                if (app_->AddAccount(AccountType::Codex, L"", "")) {
                    SetInlineEcho(kEchoOk, L"已接入 Codex 订阅");
                    Refresh();
                }
            }
            return;
        }
        case kFBannerDismiss: {
            BannerInfo bi = ResolveBanner();
            if (bi.kind == BannerKind::LocalAg) dismissed_ag_ = true;
            if (bi.kind == BannerKind::LocalCodex) dismissed_codex_ = true;
            SyncLayoutAndPos(false);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        case kFBannerSubmit:
            SubmitInlineKey();
            return;
        case kFBannerCancel:
            DestroyBannerEdit();
            SyncLayoutAndPos(false);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        default: break;
    }
    if (id >= kFRowBase) {
        const int idx = (id - kFRowBase) / kFRowStride;
        const int sub = (id - kFRowBase) % kFRowStride;
        if (idx < 0 || idx >= (int)cards_.size()) return;
        const DetailCard& c = cards_[idx];
        if (sub == kFRowPin) {
            const AccountScope next = c.scope == AccountScope::Pinned ? AccountScope::PanelOnly
                                                                      : AccountScope::Pinned;
            if (app_->SetAccountScope(c.account_id, next)) {
                SetInlineEcho(kEchoOk, next == AccountScope::Pinned ? L"已钉在任务栏"
                                                                    : L"已设为仅面板监控");
                Refresh();
            }
            return;
        }
        if (sub == kFRowBody) {
            Hide();
            app_->CmdInspectAccount(c.account_id);
            return;
        }
    }
}

void FlyoutWnd::Paint(HDC hdc) {
    if (!app_ || !hwnd_) return;
    RECT cr{};
    GetClientRect(hwnd_, &cr);
    const int W = cr.right - cr.left, H = cr.bottom - cr.top;
    if (W <= 0 || H <= 0) return;

    if (!mem_dc_ || buf_w_ != W || buf_h_ != H) {
        ReleaseBuffer();
        HDC screen = GetDC(hwnd_);
        mem_dc_ = CreateCompatibleDC(screen);
        mem_bmp_ = CreateCompatibleBitmap(screen, W, H);
        ReleaseDC(hwnd_, screen);
        mem_old_ = SelectObject(mem_dc_, mem_bmp_);
        buf_w_ = W;
        buf_h_ = H;
    }

    // 同步图标 DPI 到当前浮层显示器 DPI（绘制后恢复全局 g_layout_dpi）
    const int prev_dpi = g_layout_dpi;
    g_layout_dpi = dpi_;
    SetIconsDpi(dpi_);

    HDC m = mem_dc_;
    const bool dark = theme::UiIsDark();
    const COLORREF win_bg = dark ? RGB(0x0D, 0x10, 0x16) : theme::kSbg;
    const COLORREF bar_bg = dark ? RGB(0x11, 0x15, 0x1D) : theme::kSSurfLow;
    const COLORREF div_col = dark ? RGB(0x22, 0x28, 0x36) : theme::kSCardBorder;
    const bool anim_on = theme::AnimationsEnabled();
    const double now_sec = anim_start_mono_ > 0 ? (double)(NowMono() - anim_start_mono_) / 1000.0 : 0.0;

    RECT full{0, 0, W, H};
    SetDCBrushColor(m, win_bg);
    FillRect(m, &full, (HBRUSH)GetStockObject(DC_BRUSH));
    // 外框细描边（深浅主题均清晰分层）
    StrokeRr(m, RECT{0, 0, W - 1, H - 1}, 12, div_col, 230, 1.0f);

    hits_.clear();
    auto add_hit = [&](const RECT& rc, int id, const RECT* clip = nullptr) {
        if (clip) {
            RECT v = ui::ClipHitRect(rc, *clip);
            if (v.right <= v.left || v.bottom <= v.top) return;
            hits_.push_back({v, id});
        } else {
            hits_.push_back({rc, id});
        }
    };
    auto draw_ic_btn = [&](const RECT& rc, int ic, COLORREF fg, int id, COLORREF hbg, COLORREF hfg,
                           int idip = 15, const RECT* clip = nullptr, int base_alpha = 255) {
        const bool hov = hover_ == id, dwn = pressed_ == id;
        if (dwn) FillRr(m, rc, 7, Blend(hbg, theme::kSSurfLow2, 220));
        else if (hov) FillRr(m, rc, 7, hbg);
        const int a = (hov || dwn) ? 255 : base_alpha;
        if (a > 0) {
            RECT ib{(rc.left + rc.right - LS(idip)) / 2, (rc.top + rc.bottom - LS(idip)) / 2,
                    (rc.left + rc.right + LS(idip)) / 2, (rc.top + rc.bottom + LS(idip)) / 2};
            Icon(m, ic, ib, (hov || dwn) ? hfg : fg, a);
        }
        add_hit(rc, id, clip);
    };
    auto draw_pill_btn = [&](const RECT& rc, const wchar_t* label, int ic, bool primary, int id,
                             const RECT* clip = nullptr) {
        const bool hov = hover_ == id, dwn = pressed_ == id;
        COLORREF bg = primary
                          ? (dwn ? Blend(theme::kSPrimCont, win_bg, 45)
                                 : (hov ? Blend(theme::kSPrimCont, theme::kSOnSurf, 45)
                                        : theme::kSPrimCont))
                          : (dwn ? theme::kSSurfHigh2
                                 : (hov ? theme::kSSurfHigh
                                        : (dark ? RGB(0x1B, 0x20, 0x2C) : theme::kSSurf)));
        COLORREF fg = primary ? theme::kSOnPrimCont : theme::kSOnSurf;
        FillRr(m, rc, 13, bg);
        if (!primary) StrokeRr(m, rc, 13, div_col, 210, 1.0f);
        const int cy = (rc.top + rc.bottom) / 2;
        if (label && *label) {
            int tx = rc.left + LS(9);
            if (ic != IcNone) {
                Icon(m, ic, RECT{tx, cy - LS(6), tx + LS(12), cy + LS(6)}, fg, 235, 1.5f);
                tx += LS(15);
            }
            Txt(m, RECT{tx, rc.top, rc.right - LS(7), rc.bottom}, label, theme::TypeSize::Mini,
                primary, fg, ic == IcNone ? 1 : 0, 1);
        } else if (ic != IcNone) {
            Icon(m, ic, RECT{(rc.left + rc.right - LS(13)) / 2, cy - LS(6),
                             (rc.left + rc.right + LS(13)) / 2, cy + LS(7)},
                 hov ? theme::kSOnSurf : theme::kSOnSurfVar, 255, 1.5f);
        }
        add_hit(rc, id, clip);
    };

    const auto& L = layout_;

    // ---- 1. 固定顶栏（品牌字标 + 诚实状态汇总 + 刷新 / 工作台） ----
    {
        SetDCBrushColor(m, bar_bg);
        FillRect(m, &L.header, (HBRUSH)GetStockObject(DC_BRUSH));
        HLinePx(m, 0, W, L.header.bottom - 1, div_col);
        RECT logo{LS(12), (L.header.bottom - LS(20)) / 2, LS(32), (L.header.bottom + LS(20)) / 2};
        DrawLogo(m, logo);
        const SIZE title_sz = Measure(m, L"QuotaBar", theme::TypeSize::Body, true, theme::kSOnSurf);
        const int title_l = logo.right + LS(8);
        const int title_r = title_l + (int)title_sz.cx + LS(4);
        Txt(m, RECT{title_l, 0, title_r, L.header.bottom}, L"QuotaBar",
            theme::TypeSize::Body, true, theme::kSOnSurf, 0, 1);

        int err_n = 0, bad_n = 0, warn_n = 0;
        for (const auto& c : cards_) {
            if (c.status_tone == DetailTone::Bad) {
                ++err_n;
                continue;
            }
            if (c.status_tone == DetailTone::Warn) {
                ++warn_n;
                continue;
            }
            const HeroWindowPick hp = PickHeroWindows(c);
            if (hp.hero >= 0) {
                const DetailTone gt = EvalWindowGlowTone(c.rows[hp.hero], c);
                if (gt == DetailTone::Bad) ++bad_n;
                else if (gt == DetailTone::Warn) ++warn_n;
            }
        }
        const bool paused = app_->Cfg().query.pause;
        const COLORREF ok_col = dark ? RGB(75, 247, 212) : theme::kSSecondary;
        COLORREF sc = paused ? theme::kSTertiary
                             : ((err_n + bad_n) > 0 ? theme::kSError
                                                    : (warn_n > 0 ? theme::kSTertiary : ok_col));
        std::wstring stx;
        if (paused) {
            stx = L"同步已暂停";
        } else if (err_n > 0) {
            stx = std::to_wstring(err_n) + L" 异常";
        } else if (bad_n > 0 && warn_n > 0) {
            stx = std::to_wstring(bad_n) + L" 预警 · " + std::to_wstring(warn_n) + L" 偏快";
        } else if (bad_n > 0) {
            stx = std::to_wstring(bad_n) + L" 预警";
        } else if (warn_n > 0) {
            stx = std::to_wstring(warn_n) + L" 偏快";
        } else if (cards_.empty()) {
            stx = L"待接入";
        } else {
            stx = std::to_wstring(cards_.size()) + L" 项稳妥";
        }
        const int dot_x = title_r + LS(8);
        const int dot_y = L.header.bottom / 2;
        if (dark) Dot(m, dot_x, dot_y, 12, sc, 48); // 柔和状态微光
        Dot(m, dot_x, dot_y, 6, sc, 255);
        Txt(m, RECT{dot_x + LS(8), 0, L.btn_refresh.left - LS(6), L.header.bottom}, stx.c_str(),
            theme::TypeSize::Mini, true, sc, 0, 1);

        draw_ic_btn(L.btn_refresh, IcSync, theme::kSOnSurfVar, kFRefresh, theme::kSSurfHigh,
                    theme::kSOnSurf, 14);
        draw_ic_btn(L.btn_studio, IcStudio, theme::kSOnSurfVar, kFOpenStudio, theme::kSSurfHigh,
                    theme::kSOnSurf, 14);
    }

    // ---- 2. 条件行动横幅（401 内联修 Key / 本机服务发现） ----
    BannerInfo bi = ResolveBanner();
    if (bi.kind != BannerKind::None && L.banner.bottom > L.banner.top) {
        const bool is_err = bi.kind == BannerKind::AuthError;
        const COLORREF ac = is_err ? theme::kSError : theme::kSPrimary;
        FillRr(m, L.banner, 10, Blend(ac, theme::kSSurf, 34));
        StrokeRr(m, L.banner, 10, Blend(ac, theme::kSSurf, 115), 180, 1.0f);
        const int top_mid = L.banner.top + LS(19);
        Dot(m, L.banner.left + LS(12), top_mid, 6, ac);
        const int tr = banner_edit_open_ ? (L.banner.right - LS(10))
                                         : (L.banner_action.left - LS(8));
        Txt(m, RECT{L.banner.left + LS(22), L.banner.top + LS(6), tr, L.banner.top + LS(32)},
            bi.title.c_str(), theme::TypeSize::Cap, true, theme::kSOnSurf, 0, 1);
        if (!banner_edit_open_) {
            draw_pill_btn(L.banner_action, is_err ? L"更新 Key" : L"一键接入", IcNone, true,
                          kFBannerAction);
            if (L.banner_dismiss.right > L.banner_dismiss.left) {
                draw_ic_btn(L.banner_dismiss, IcClose, theme::kSOutline, kFBannerDismiss,
                            theme::kSSurfHigh, theme::kSOnSurf, 11);
            }
        } else {
            FillRr(m, L.banner_edit, 6, theme::kSSurfLow2);
            StrokeRr(m, L.banner_edit, 6, theme::kSCardBorder, 200, 1.0f);
            draw_ic_btn(L.banner_cancel, IcClose, theme::kSOutline, kFBannerCancel,
                        theme::kSSurfHigh, theme::kSOnSurf, 12);
            draw_pill_btn(L.banner_submit, L"保存", IcNone, true, kFBannerSubmit);
        }
    }

    // 悬停在光柱上时记录悬浮节奏气泡（在列表裁剪外绘制，避免首卡顶部被裁）
    bool has_hover_tip = false;
    RECT hover_tip_anchor{};
    std::wstring hover_tip_text;

    // ---- 3. 滚动账户快览列表 ----
    SaveDC(m);
    IntersectClipRect(m, L.list_vp.left, L.list_vp.top, L.list_vp.right, L.list_vp.bottom);
    if (cards_.empty() && L.empty_box.bottom > L.empty_box.top) {
        DrawObsidianCard(m, L.empty_box, LS(13), dark, false, 0, false, cursor_pt_);
        Txt(m, RECT{L.empty_box.left + LS(12), L.empty_box.top + LS(16),
                    L.empty_box.right - LS(12), L.empty_box.top + LS(38)},
            L"尚未接入任何 AI 账户", theme::TypeSize::Body, true, theme::kSOnSurf, 1, 1);
        Txt(m, RECT{L.empty_box.left + LS(12), L.empty_box.top + LS(38),
                    L.empty_box.right - LS(12), L.empty_box.top + LS(58)},
            L"支持 Codex / Antigravity 免密直连与 API Key 监控", theme::TypeSize::Mini, false,
            theme::kSOutline, 1, 1);
        draw_pill_btn(L.empty_cta, L"打开引导并接入", IcPlus, true, kFEmptyCta, &L.list_vp);
    } else {
        const auto& accs = app_->Accounts();
        for (size_t i = 0; i < cards_.size() && i < L.rows.size(); ++i) {
            const DetailCard& c = cards_[i];
            const ui::FlyoutRowR& rr = L.rows[i];
            if (rr.row.bottom < L.list_vp.top || rr.row.top > L.list_vp.bottom) continue;
            const int base = kFRowBase + (int)i * kFRowStride;
            const bool rhot = hover_ == base + kFRowBody || hover_ == base + kFRowPin ||
                              PtInRect(&rr.row, cursor_pt_);

            AccountType atype = AccountType::Kimi;
            for (const auto& st : accs)
                if (st.cfg.id == c.account_id) { atype = st.cfg.type; break; }

            const HeroWindowPick hp = PickHeroWindows(c);
            const bool row_err =
                c.status_tone == DetailTone::Bad || c.status_tone == DetailTone::Warn;
            DetailTone hero_tone = DetailTone::Ok;
            if (hp.hero >= 0) hero_tone = EvalWindowGlowTone(c.rows[hp.hero], c);
            else if (row_err) hero_tone = c.status_tone;
            else if (c.status_tone == DetailTone::Muted) hero_tone = DetailTone::Muted;

            const bool has_alert_tint = (hero_tone == DetailTone::Bad || hero_tone == DetailTone::Warn);
            const COLORREF tint_col = GlowAccentColor(hero_tone);

            // 卡片哑光玻璃底 + 鼠标追光 + 异常轻染边框
            DrawObsidianCard(m, rr.row, LS(13), dark, rhot, tint_col, has_alert_tint, cursor_pt_);

            // ---- 卡头行（top + 9 .. top + 35）：统一图标 + 标题 + 静默图钉 | 右侧告警/伴随胶囊 ----
            const int hdr_t = rr.row.top + LS(9);
            const int hdr_b = rr.row.top + LS(35);
            RECT badge{rr.row.left + LS(10), hdr_t, rr.row.left + LS(36), hdr_t + LS(26)};
            DrawUnifiedProviderBadge(m, badge, atype, c.badge,
                                     app_->Cfg().display.embed_brand_icons, dpi_);

            // 右侧元素先测量，严格对齐到 rr.runway.right（即 rr.row.right - LS(10)）
            int right_edge = rr.row.right - LS(10);
            const int pill_t = hdr_t + LS(3);
            const int pill_b = hdr_t + LS(23);

            // 1) 右端伴随胶囊（次周期如 "5h 100% · 4h58m"；金额类展示余额；无行展示状态）
            std::wstring comp_str;
            COLORREF comp_fg = theme::kSOnSurfVar;
            bool comp_is_bold = false;
            if (hp.comp >= 0) {
                const DetailWindowRow& cw = c.rows[hp.comp];
                comp_str = cw.label + L" " + cw.value_text;
                const std::wstring comp_rst = FormatCompanionReset(cw);
                if (!comp_rst.empty()) comp_str += L" · " + comp_rst;
                const DetailTone ct = EvalWindowGlowTone(cw, c);
                if (ct == DetailTone::Bad || ct == DetailTone::Warn) {
                    comp_fg = GlowAccentColor(ct);
                    comp_is_bold = true;
                }
            } else if (hp.hero < 0 && !c.rows.empty()) {
                if (c.rows[0].reset_text == L"本月已用")
                    comp_str = L"月用 " + c.rows[0].value_text;
                else if (c.rows[0].reset_text == L"累计已用")
                    comp_str = L"已用 " + c.rows[0].value_text;
                else
                    comp_str = c.rows[0].value_text;
                comp_fg = c.rows[0].tone == DetailTone::Neutral ? theme::kSOnSurf
                                                                : ToneColor(c.rows[0].tone);
                comp_is_bold = true;
            } else if (hp.hero < 0 && c.rows.empty() && !c.status_text.empty()) {
                comp_str = c.status_text;
                if (comp_str == L"凭证失效/权限不足") comp_str = L"密钥失效";
                else if (comp_str == L"接口不支持或已变化") comp_str = L"接口变化";
                else if (comp_str == L"查询受限") comp_str = L"限频中";
                comp_fg = ToneColor(c.status_tone);
                comp_is_bold = true;
            }
            if (!comp_str.empty()) {
                const int cw = MeasureMixedMono(m, comp_str, theme::TypeSize::Mini, comp_is_bold) +
                               LS(16);
                const int max_cw = std::max(LS(64), (int)(rr.row.right - badge.right - LS(96)));
                const int pill_w = std::min(cw, max_cw);
                RECT cpr{right_edge - pill_w, pill_t, right_edge, pill_b};
                FillRr(m, cpr, 10, dark ? RGB(0x23, 0x28, 0x34) : theme::kSInset);
                StrokeRr(m, cpr, 10, div_col, dark ? 150 : 180, 1.0f);
                DrawMixedMono(m, RECT{cpr.left + LS(8), cpr.top, cpr.right - LS(8), cpr.bottom},
                              comp_str, theme::TypeSize::Mini, comp_is_bold, comp_fg, 1);
                right_edge = cpr.left - LS(6);
            }

            // 2) 异常优先短胶囊（仅在偏快/耗尽/异常时浮现，健康态保持零噪音）
            std::wstring alert_chip;
            COLORREF alert_fg = theme::kSOnSurf;
            if (hp.hero >= 0) {
                const DetailWindowRow& hw = c.rows[hp.hero];
                if (hero_tone == DetailTone::Bad) {
                    alert_chip = hw.ring_percent <= 0.0f ? L"已耗尽" : L"预计耗尽";
                    alert_fg = GlowAccentColor(DetailTone::Bad);
                } else if (hero_tone == DetailTone::Warn) {
                    alert_chip = hw.time_left_pct >= 0.0f ? L"节奏偏快" : L"余量偏紧";
                    alert_fg = GlowAccentColor(DetailTone::Warn);
                }
            }
            if (!alert_chip.empty()) {
                const int aw =
                    (int)Measure(m, alert_chip.c_str(), theme::TypeSize::Mini, true, alert_fg).cx +
                    LS(14);
                if (right_edge - aw > badge.right + LS(88)) {
                    RECT ar{right_edge - aw, pill_t, right_edge, pill_b};
                    FillRr(m, ar, 10, Blend(alert_fg, dark ? RGB(0x18, 0x1C, 0x26) : theme::kSSurf, 42));
                    Txt(m, ar, alert_chip.c_str(), theme::TypeSize::Mini, true, alert_fg, 1, 1);
                    right_edge = ar.left - LS(6);
                }
            }

            // 3) 左侧标题 + Antigravity 主池标「Gemini」+ 静默悬停图钉
            const int title_l = badge.right + LS(9);
            const bool show_pool_tag = (atype == AccountType::Antigravity && !c.sub_pools.empty());
            const int pin_sz = LS(20);
            const int tag_w = show_pool_tag
                                  ? ((int)Measure(m, L"Gemini", theme::TypeSize::Mini, false, 0).cx +
                                     LS(12))
                                  : 0;
            const int title_nat = (int)Measure(m, c.title.c_str(), theme::TypeSize::Body, true,
                                               theme::kSOnSurf)
                                      .cx;
            const int reserve_tail = (show_pool_tag ? tag_w + LS(6) : 0) + pin_sz + LS(6);
            const int max_title_w = std::max(LS(36), right_edge - title_l - reserve_tail);
            const int title_w = std::min(title_nat + LS(2), max_title_w);
            Txt(m, RECT{title_l, hdr_t, title_l + title_w, hdr_b}, c.title.c_str(),
                theme::TypeSize::Body, true, theme::kSOnSurf, 0, 1);
            int cur_x = title_l + title_w + LS(5);

            if (show_pool_tag && cur_x + tag_w <= right_edge - pin_sz - LS(2)) {
                RECT tr{cur_x, hdr_t + LS(4), cur_x + tag_w, hdr_t + LS(22)};
                FillRr(m, tr, 9, dark ? RGB(0x22, 0x27, 0x33) : theme::kSInset);
                Txt(m, tr, L"Gemini", theme::TypeSize::Mini, false, theme::kSOutline, 1, 1);
                cur_x = tr.right + LS(4);
            }

            // 静默图钉（平时低对比弱存在，悬停卡片才亮蓝，彻底不抢主视觉）
            const bool pinned = c.scope == AccountScope::Pinned;
            RECT pin_rc{cur_x, hdr_t + LS(3), std::min(right_edge, cur_x + pin_sz),
                        hdr_t + LS(3) + pin_sz};
            if (pin_rc.right - pin_rc.left >= LS(16)) {
                const bool pin_hov = hover_ == base + kFRowPin;
                const int pin_alpha =
                    pin_hov ? 255 : (rhot ? (pinned ? 225 : 135) : (pinned ? 68 : 0));
                const COLORREF pin_fg =
                    (pinned && (rhot || pin_hov)) ? theme::kSPrimary : theme::kSOutline;
                draw_ic_btn(pin_rc, pinned ? IcPin : IcMonitor, pin_fg, base + kFRowPin,
                            theme::kSSurfHigh2, pinned ? theme::kSPrimary : theme::kSOnSurf, 12,
                            &L.list_vp, pin_alpha);
            }

            // ---- 第二行：24 DIP 全宽体积发光主光柱（或异常/金额信息胶囊） ----
            if (rr.runway.bottom > rr.runway.top) {
                if (hp.hero >= 0 && !(row_err && c.rows.empty())) {
                    const DetailWindowRow& hw = c.rows[hp.hero];
                    std::wstring left_t = hw.label + L" · " + hw.value_text;
                    std::wstring right_t;
                    if (row_err) {
                        right_t = c.status_text;
                    } else if (c.status_tone == DetailTone::Muted && !c.status_text.empty()) {
                        right_t = c.status_text;
                    } else {
                        right_t = FormatPillResetShort(hw);
                    }
                    const double phase = now_sec + (double)i * 0.65;
                    DrawLuminousPill(m, rr.row, rr.runway, hw.ring_percent, hw.time_left_pct,
                                     hero_tone, left_t, right_t, phase, anim_on, dpi_);

                    // 记录光柱悬停节奏解读气泡
                    if (PtInRect(&rr.runway, cursor_pt_) && PtInRect(&L.list_vp, cursor_pt_) &&
                        hw.time_left_pct >= 0.0f) {
                        has_hover_tip = true;
                        hover_tip_anchor = rr.runway;
                        const int qp = (int)std::round(hw.ring_percent);
                        const int tp = (int)std::round(hw.time_left_pct);
                        const int delta = qp - tp;
                        wchar_t tb[96];
                        if (delta >= 0) {
                            swprintf_s(tb, L"%ls · 余量 %d%% vs 剩余时间 %d%%（领先 +%d%%）",
                                       hw.label.c_str(), qp, tp, delta);
                        } else {
                            swprintf_s(tb, L"%ls · 余量 %d%% vs 剩余时间 %d%%（落后 %d%%）",
                                       hw.label.c_str(), qp, tp, delta);
                        }
                        hover_tip_text = tb;
                    }
                } else if (row_err) {
                    const COLORREF ec = ToneColor(c.status_tone);
                    FillRr(m, rr.runway, 12, Blend(ec, dark ? RGB(0x16, 0x1A, 0x24) : theme::kSSurf, 34));
                    StrokeRr(m, rr.runway, 12, ec, 95, 1.0f);
                    const int rcy = (rr.runway.top + rr.runway.bottom) / 2;
                    Dot(m, rr.runway.left + LS(11), rcy, 6, ec);
                    std::wstring msg = c.status_text;
                    if (!c.note.empty() && c.note != msg) {
                        if (!msg.empty()) msg += L" · ";
                        msg += c.note;
                    }
                    Txt(m, RECT{rr.runway.left + LS(20), rr.runway.top, rr.runway.right - LS(10),
                                rr.runway.bottom},
                        msg.c_str(), theme::TypeSize::Mini, true, ec, 0, 1);
                } else {
                    FillRr(m, rr.runway, 12, dark ? RGB(0x1D, 0x22, 0x2F) : theme::kSInset);
                    StrokeRr(m, rr.runway, 12, div_col, 150, 1.0f);
                    std::wstring sub;
                    if (!c.spend_text.empty()) sub = c.spend_text;
                    else if (c.status_tone == DetailTone::Info && c.rows.empty())
                        sub = L"正在获取最新配额…";
                    else if (c.status_tone == DetailTone::Muted && !c.status_text.empty())
                        sub = c.status_text;
                    else
                        sub = !c.note.empty() ? c.note : c.subtitle;
                    DrawMixedMono(m, RECT{rr.runway.left + LS(10), rr.runway.top,
                                          rr.runway.right - LS(10), rr.runway.bottom},
                                  sub, theme::TypeSize::Mini, false, theme::kSOnSurfVar, 0);
                }
            }

            // 备用倒计时行（仅无主光柱时使用）
            if (rr.reset_row.bottom > rr.reset_row.top) {
                const std::wstring reset_str = FormatFlyoutResetText(c);
                if (!reset_str.empty()) {
                    DrawMixedMono(m, rr.reset_row, reset_str, theme::TypeSize::Mini, false,
                                  theme::kSOutline, 0);
                }
            }

            // 次级池内嵌条（Antigravity Claude / GPT、GLM 月度 MCP、DeepSeek 构成）
            if (rr.sub_pool.bottom > rr.sub_pool.top && !c.sub_pools.empty()) {
                const DetailSubPool& sp = c.sub_pools[0];
                FillRr(m, rr.sub_pool, 8, dark ? RGB(0x10, 0x14, 0x1D) : theme::kSInset);
                StrokeRr(m, rr.sub_pool, 8, div_col, dark ? 110 : 140, 1.0f);
                const COLORREF dot_c = sp.tone == DetailTone::Ok
                                           ? (dark ? RGB(75, 247, 212) : theme::kSSecondary)
                                           : (sp.tone == DetailTone::Neutral ? theme::kSOutline
                                                                             : ToneColor(sp.tone));
                const COLORREF sum_c = (sp.tone == DetailTone::Bad || sp.tone == DetailTone::Warn)
                                           ? ToneColor(sp.tone)
                                           : theme::kSOnSurfVar;
                const int sp_cy = (rr.sub_pool.top + rr.sub_pool.bottom) / 2;
                if (dark && sp.tone != DetailTone::Neutral)
                    Dot(m, rr.sub_pool.left + LS(10), sp_cy, 9, dot_c, 50);
                Dot(m, rr.sub_pool.left + LS(10), sp_cy, 5, dot_c);
                Txt(m, RECT{rr.sub_pool.left + LS(19), rr.sub_pool.top,
                            rr.sub_pool.left + LS(126), rr.sub_pool.bottom},
                    sp.name.c_str(), theme::TypeSize::Mini, true, theme::kSOnSurfVar, 0, 1);
                DrawMixedMono(m, RECT{rr.sub_pool.left + LS(128), rr.sub_pool.top,
                                      rr.sub_pool.right - LS(9), rr.sub_pool.bottom},
                              sp.summary, theme::TypeSize::Mini, true, sum_c, 2);
            }

            add_hit(rr.row, base + kFRowBody, &L.list_vp);
        }

        // 已暂停折叠提示行（精简文案，去冗余「点击」）
        if (L.paused_row.bottom > L.paused_row.top) {
            int pn = 0;
            for (const auto& a : accs)
                if (!a.cfg.enabled) ++pn;
            wchar_t pb[48];
            swprintf_s(pb, L"%d 项监控已暂停", pn);
            const bool phot = hover_ == kFPausedRow;
            FillRr(m, L.paused_row, 9,
                   phot ? theme::kSSurfHigh : (dark ? RGB(0x14, 0x18, 0x22) : theme::kSSurfLow));
            StrokeRr(m, L.paused_row, 9, div_col, phot ? 200 : 120, 1.0f);
            Txt(m, RECT{L.paused_row.left + LS(12), L.paused_row.top,
                        L.paused_row.right - LS(64), L.paused_row.bottom},
                pb, theme::TypeSize::Mini, false, theme::kSOutline, 0, 1);
            Txt(m, RECT{L.paused_row.right - LS(64), L.paused_row.top,
                        L.paused_row.right - LS(12), L.paused_row.bottom},
                L"管理 →", theme::TypeSize::Mini, true,
                phot ? theme::kSOnSurf : theme::kSOnSurfVar, 2, 1);
            add_hit(L.paused_row, kFPausedRow, &L.list_vp);
        }
    }
    RestoreDC(m, -1);

    // ---- 3b. 悬浮光柱节奏气泡（在列表裁剪之外渲染，永不被首卡裁断） ----
    if (has_hover_tip && !hover_tip_text.empty()) {
        const int tw = MeasureMixedMono(m, hover_tip_text, theme::TypeSize::Mini, false) + LS(18);
        const int th = LS(22);
        const int cx = (hover_tip_anchor.left + hover_tip_anchor.right) / 2;
        const int tx = std::clamp(cx - tw / 2, LS(8), std::max(LS(8), W - tw - LS(8)));
        int ty = hover_tip_anchor.top - th - LS(5);
        if (ty < L.header.bottom + LS(2)) ty = hover_tip_anchor.bottom + LS(5);
        RECT tip_rc{tx, ty, tx + tw, ty + th};
        FillRr(m, tip_rc, 8, dark ? RGB(0x1E, 0x24, 0x33) : theme::kSSurf, 246);
        StrokeRr(m, tip_rc, 8, div_col, 235, 1.0f);
        DrawMixedMono(m, RECT{tip_rc.left + LS(9), tip_rc.top, tip_rc.right - LS(9), tip_rc.bottom},
                      hover_tip_text, theme::TypeSize::Mini, false, theme::kSOnSurf, 1);
    }

    // ---- 4. 固定底栏（左=同步状态兼自动暂停开关，右=+添加 + 紧凑外观图标键） ----
    {
        SetDCBrushColor(m, bar_bg);
        FillRect(m, &L.footer, (HBRUSH)GetStockObject(DC_BRUSH));
        HLinePx(m, 0, W, L.footer.top, div_col);

        const bool paused = app_->Cfg().query.pause;
        const bool has_echo = !echo_text_.empty() && echo_until_ > NowMono();
        const bool phov = hover_ == kFPause, pdwn = pressed_ == kFPause;
        if (!has_echo) {
            if (pdwn) FillRr(m, L.btn_pause, 7, theme::kSSurfHigh2);
            else if (phov) FillRr(m, L.btn_pause, 7, theme::kSSurfHigh);
        }
        std::wstring left_t;
        COLORREF left_c = paused ? theme::kSTertiary : theme::kSOutline;
        if (has_echo) {
            left_t = echo_text_;
            left_c = echo_kind_ == kEchoOk
                         ? (dark ? RGB(75, 247, 212) : theme::kSSecondary)
                         : (echo_kind_ == kEchoErr ? theme::kSError : theme::kSPrimary);
            Txt(m, RECT{LS(12), L.footer.top, L.btn_add.left - LS(8), L.footer.bottom},
                left_t.c_str(), theme::TypeSize::Mini, true, left_c, 0, 1);
        } else {
            if (paused) {
                left_t = L"自动同步已暂停";
            } else {
                int64_t latest = 0;
                for (const auto& a : app_->Accounts())
                    if (a.cfg.enabled && a.snap.last_success_at_utc > latest)
                        latest = a.snap.last_success_at_utc;
                if (latest > 0) {
                    int64_t age = std::max<int64_t>(0, NowUnix() - latest);
                    if (age < 60) left_t = L"刚刚同步";
                    else left_t = Utf8ToWide(FormatRemainingZh(age, age < 3600)) + L"前同步";
                } else {
                    left_t = app_->Cfg().query.hotkey_enabled ? L"快捷键 Alt+Q" : L"QuotaBar";
                }
            }
            const int pcy = (L.btn_pause.top + L.btn_pause.bottom) / 2;
            const COLORREF ic_fg = (phov || pdwn) ? (paused ? theme::kSTertiary : theme::kSOnSurf)
                                                  : left_c;
            Icon(m, paused ? IcPlay : IcPause,
                 RECT{L.btn_pause.left + LS(5), pcy - LS(6), L.btn_pause.left + LS(17), pcy + LS(6)},
                 ic_fg, 235, 1.5f);
            DrawMixedMono(m, RECT{L.btn_pause.left + LS(21), L.btn_pause.top,
                                  L.btn_pause.right - LS(4), L.btn_pause.bottom},
                          left_t, theme::TypeSize::Mini, paused, ic_fg, 0);
            add_hit(L.btn_pause, kFPause);
        }
        draw_pill_btn(L.btn_add, L"添加", IcPlus, false, kFAdd);
        draw_pill_btn(L.btn_settings, nullptr, IcTune, false, kFSettings);
    }

    BitBlt(hdc, 0, 0, W, H, m, 0, 0, SRCCOPY);

    // 恢复全局 DPI 供主窗口壳继续使用
    g_layout_dpi = prev_dpi;
    SetIconsDpi(prev_dpi);
}

LRESULT CALLBACK FlyoutWnd::WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* self = (FlyoutWnd*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (self) return self->HandleMsg(h, m, w, l);
    return DefWindowProcW(h, m, w, l);
}

LRESULT FlyoutWnd::HandleMsg(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(h, &ps);
            Paint(hdc);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_PRINT:
            if (l & PRF_CLIENT) Paint((HDC)w);
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(w) == WA_INACTIVE) {
                HWND next = (HWND)l;
                if (!next || (next != h && !IsChild(h, next))) Hide();
            }
            return 0;
        case WM_MOUSEMOVE: {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            const bool moved = pt.x != cursor_pt_.x || pt.y != cursor_pt_.y;
            cursor_pt_ = pt;
            RECT empty{};
            int hv = ui::HitTestAt(hits_, pt, empty, empty, empty);
            if (hv != hover_ || (moved && !anim_timer_on_)) {
                hover_ = hv;
                InvalidateRect(h, nullptr, FALSE);
            }
            SetCursor(LoadCursorW(nullptr, hv > 0 ? IDC_HAND : IDC_ARROW));
            if (!tracked_) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
                if (TrackMouseEvent(&tme)) tracked_ = true;
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            tracked_ = false;
            cursor_pt_ = {-1000, -1000};
            if (hover_ != -1 || !anim_timer_on_) {
                hover_ = -1;
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_MOUSEWHEEL: {
            const int delta = GET_WHEEL_DELTA_WPARAM(w);
            scroll_ += delta > 0 ? -LS(48) : LS(48);
            SyncLayoutAndPos(false);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            RECT empty{};
            int id = ui::HitTestAt(hits_, pt, empty, empty, empty);
            if (id > 0) {
                pressed_ = id;
                SetCapture(h);
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            if (GetCapture() == h) ReleaseCapture();
            pressed_ = -1;
            RECT empty{};
            int id = ui::HitTestAt(hits_, pt, empty, empty, empty);
            if (id > 0) HandleAction(id);
            else InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        case WM_CAPTURECHANGED:
            pressed_ = -1;
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_CTLCOLOREDIT: {
            HDC hdc = (HDC)w;
            SetTextColor(hdc, theme::kSOnSurf);
            SetBkColor(hdc, theme::kSSurfLow2);
            static HBRUSH fb = nullptr;
            static int fb_gen = -1;
            if (!fb || fb_gen != theme::UiThemeGen()) {
                if (fb) DeleteObject(fb);
                fb = CreateSolidBrush(theme::kSSurfLow2);
                fb_gen = theme::UiThemeGen();
            }
            return (LRESULT)fb;
        }
        case WM_TIMER:
            if (w == kTimerFlyoutEcho) {
                if (echo_until_ <= NowMono()) {
                    echo_text_.clear();
                    KillTimer(h, kTimerFlyoutEcho);
                    InvalidateRect(h, nullptr, FALSE);
                }
                return 0;
            }
            if (w == kTimerFlyoutAnim) {
                if (IsWindowVisible(h) && !hiding_) InvalidateRect(h, nullptr, FALSE);
                else StopAnimTimer();
                return 0;
            }
            break;
        case WM_DESTROY:
            StopAnimTimer();
            ReleaseBuffer();
            return 0;
        default: break;
    }
    return DefWindowProcW(h, m, w, l);
}

} // namespace qb
