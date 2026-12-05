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
        const bool has_err = c.status_tone == DetailTone::Bad || c.status_tone == DetailTone::Warn;
        ri.has_runway = has_err || c.runway.verdict != RunwayVerdict::None ||
                        !c.spend_text.empty() || c.rows.empty();
        ri.has_reset = !FormatFlyoutResetText(c).empty();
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

void FlyoutWnd::ShowAt(const RECT& anchor_rc) {
    if (!app_) return;
    last_anchor_ = anchor_rc;
    scroll_ = 0;
    hover_ = -1;
    pressed_ = -1;
    EnsureWindow();
    if (!hwnd_) return;
    theme::ApplyUiThemeToWindow(hwnd_);
    SyncLayoutAndPos(true);
    const bool anim = theme::AnimationsEnabled() &&
                      AnimateWindow(hwnd_, 110, AW_BLEND);
    if (!anim) ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
    InvalidateRect(hwnd_, nullptr, FALSE);
    Log::WriteF(LogLevel::Info, "flyout", "show %dx%d dpi=%d cards=%d", layout_.win_w,
                layout_.win_h, dpi_, (int)cards_.size());
}

void FlyoutWnd::Hide() {
    if (!hwnd_ || hiding_) return;
    if (!IsWindowVisible(hwnd_)) return;
    hiding_ = true;
    DestroyBannerEdit();
    last_hide_mono_ = NowMono();
    hover_ = -1;
    pressed_ = -1;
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
    RECT full{0, 0, W, H};
    SetDCBrushColor(m, theme::kSbg);
    FillRect(m, &full, (HBRUSH)GetStockObject(DC_BRUSH));
    // 外框细描边（深浅主题均清晰分层）
    StrokeRr(m, RECT{0, 0, W - 1, H - 1}, 10, theme::kSCardBorder, 220, 1.0f);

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
                           int idip = 15, const RECT* clip = nullptr) {
        const bool hov = hover_ == id, dwn = pressed_ == id;
        if (dwn) FillRr(m, rc, 6, Blend(hbg, theme::kSSurfLow2, 220));
        else if (hov) FillRr(m, rc, 6, hbg);
        RECT ib{ (rc.left + rc.right - LS(idip)) / 2, (rc.top + rc.bottom - LS(idip)) / 2,
                 (rc.left + rc.right + LS(idip)) / 2, (rc.top + rc.bottom + LS(idip)) / 2 };
        Icon(m, ic, ib, (hov || dwn) ? hfg : fg, 255);
        add_hit(rc, id, clip);
    };
    auto draw_pill_btn = [&](const RECT& rc, const wchar_t* label, int ic, bool primary, int id,
                             const RECT* clip = nullptr) {
        const bool hov = hover_ == id, dwn = pressed_ == id;
        COLORREF bg = primary
                          ? (dwn ? Blend(theme::kSPrimCont, theme::kSbg, 45)
                                 : (hov ? Blend(theme::kSPrimCont, theme::kSOnSurf, 45)
                                        : theme::kSPrimCont))
                          : (dwn ? theme::kSSurfHigh2
                                 : (hov ? theme::kSSurfHigh : theme::kSSurf));
        COLORREF fg = primary ? theme::kSOnPrimCont : theme::kSOnSurfVar;
        FillRr(m, rc, 7, bg);
        if (!primary) StrokeRr(m, rc, 7, theme::kSCardBorder, 190, 1.0f);
        int tx = rc.left + LS(8);
        if (ic != IcNone) {
            int cy = (rc.top + rc.bottom) / 2;
            Icon(m, ic, RECT{tx, cy - LS(6), tx + LS(12), cy + LS(6)}, fg, 255, 1.5f);
            tx += LS(16);
        }
        Txt(m, RECT{tx, rc.top, rc.right - LS(6), rc.bottom}, label, theme::TypeSize::Mini,
            primary, fg, ic == IcNone ? 1 : 0, 1);
        add_hit(rc, id, clip);
    };

    const auto& L = layout_;

    // ---- 1. 固定顶栏 ----
    {
        SetDCBrushColor(m, theme::kSSurfLow);
        FillRect(m, &L.header, (HBRUSH)GetStockObject(DC_BRUSH));
        HLinePx(m, 0, W, L.header.bottom - 1, theme::kSCardBorder);
        RECT logo{LS(12), (L.header.bottom - LS(20)) / 2, LS(32), (L.header.bottom + LS(20)) / 2};
        DrawLogo(m, logo);
        Txt(m, RECT{logo.right + LS(8), 0, LS(120), L.header.bottom}, L"QuotaBar",
            theme::TypeSize::Cap, true, theme::kSOnSurf, 0, 1, theme::kFontMono);

        // 顶栏状态点 + 紧凑结论
        int err_n = 0, warn_n = 0;
        for (const auto& c : cards_) {
            if (c.status_tone == DetailTone::Bad || c.status_tone == DetailTone::Warn) ++err_n;
            if (c.runway.verdict == RunwayVerdict::WillDeplete ||
                c.runway.verdict == RunwayVerdict::Tight)
                ++warn_n;
        }
        const bool paused = app_->Cfg().query.pause;
        COLORREF sc = paused ? theme::kSTertiary
                             : (err_n > 0 ? theme::kSError
                                          : (warn_n > 0 ? theme::kSTertiary : theme::kSSecondary));
        std::wstring stx = paused ? L"已暂停"
                                  : (err_n > 0 ? std::to_wstring(err_n) + L" 异常"
                                               : (warn_n > 0 ? std::to_wstring(warn_n) + L" 紧绷"
                                                             : (cards_.empty() ? L"待接入"
                                                                               : L"全部稳妥")));
        Dot(m, LS(118), L.header.bottom / 2, 6, sc);
        Txt(m, RECT{LS(126), 0, L.btn_refresh.left - LS(6), L.header.bottom}, stx.c_str(),
            theme::TypeSize::Mini, true, sc, 0, 1);

        draw_ic_btn(L.btn_refresh, IcSync, theme::kSOnSurfVar, kFRefresh, theme::kSSurfHigh,
                    theme::kSOnSurf, 14);
        draw_ic_btn(L.btn_pause, IcPause, paused ? theme::kSTertiary : theme::kSOnSurfVar, kFPause,
                    theme::kSSurfHigh, paused ? theme::kSTertiary : theme::kSOnSurf, 14);
        draw_ic_btn(L.btn_studio, IcExternal, theme::kSOnSurfVar, kFOpenStudio, theme::kSSurfHigh,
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

    // ---- 3. 滚动账户快览列表 ----
    SaveDC(m);
    IntersectClipRect(m, L.list_vp.left, L.list_vp.top, L.list_vp.right, L.list_vp.bottom);
    if (cards_.empty() && L.empty_box.bottom > L.empty_box.top) {
        FillRr(m, L.empty_box, 12, theme::kSSurf);
        StrokeRr(m, L.empty_box, 12, theme::kSCardBorder, 180, 1.0f);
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
            const bool rhot = hover_ == base + kFRowBody || hover_ == base + kFRowPin;
            FillRr(m, rr.row, 11, rhot ? theme::kSSurfHigh : theme::kSSurf);
            StrokeRr(m, rr.row, 11,
                     rhot ? Blend(theme::kSCardBorder, theme::kSOnSurf, 40) : theme::kSCardBorder,
                     190, 1.0f);

            // 徽章（28×28）
            RECT badge{rr.row.left + LS(10), rr.row.top + LS(10), rr.row.left + LS(38),
                       rr.row.top + LS(38)};
            COLORREF bbg, bbr, bfg;
            BrandLook(c.badge, bbg, bbr, bfg);
            FillRr(m, badge, 7, bbg);
            StrokeRr(m, badge, 7, bbr, 160, 1.0f);
            AccountType atype = AccountType::Kimi;
            for (const auto& st : accs)
                if (st.cfg.id == c.account_id) { atype = st.cfg.type; break; }
            if (app_->Cfg().display.embed_brand_icons && ProviderIconReady(atype)) {
                const int ins = LS(4);
                DrawProviderIcon(m, atype,
                                 RECT{badge.left + ins, badge.top + ins, badge.right - ins,
                                      badge.bottom - ins});
            } else {
                wchar_t ch[2]{c.badge, 0};
                Txt(m, badge, ch, theme::TypeSize::Body, true, bfg, 1, 1);
            }

            // Pin 快捷按钮（先注册命中，优先于整行点击）
            const bool pinned = c.scope == AccountScope::Pinned;
            draw_ic_btn(rr.pin_btn, pinned ? IcPin : IcMonitor,
                        pinned ? theme::kSPrimary : theme::kSOutline, base + kFRowPin,
                        theme::kSSurfHigh2, theme::kSOnSurf, 13, &L.list_vp);

            // 主值拼装（如 "5h 72% · 7d 84%" 或 "¥21.85"）
            std::wstring val_str;
            DetailTone val_tone = DetailTone::Ok;
            if (!c.rows.empty()) {
                if (c.badge == L'D') {
                    val_str = c.rows[0].value_text;
                    val_tone = c.rows[0].tone == DetailTone::Neutral ? DetailTone::Ok
                                                                     : c.rows[0].tone;
                } else {
                    const size_t n = std::min<size_t>(c.rows.size(), 2);
                    for (size_t k = 0; k < n; ++k) {
                        if (k) val_str += L" · ";
                        val_str += c.rows[k].label + L" " + c.rows[k].value_text;
                        if (c.rows[k].tone == DetailTone::Bad) val_tone = DetailTone::Bad;
                        else if (c.rows[k].tone == DetailTone::Warn && val_tone != DetailTone::Bad)
                            val_tone = DetailTone::Warn;
                    }
                }
            } else {
                val_str = c.status_text;
                if (val_str == L"凭证失效/权限不足") val_str = L"密钥失效";
                else if (val_str == L"接口不支持或已变化") val_str = L"接口变化";
                else if (val_str == L"查询受限") val_str = L"限频中";
                val_tone = c.status_tone;
            }
            const COLORREF vc =
                val_tone == DetailTone::Ok ? theme::kSOnSurf : ToneColor(val_tone);
            const wchar_t* vface = IsAsciiText(val_str) ? theme::kFontMono : nullptr;
            const int vr = rr.pin_btn.left - LS(6);
            SIZE vs = Measure(m, val_str.c_str(), theme::TypeSize::Cap, true, vc, vface);
            const int vx = std::max((int)(badge.right + LS(68)), vr - (int)vs.cx - LS(4));
            Txt(m, RECT{badge.right + LS(10), rr.row.top + LS(8), vx - LS(6), rr.row.top + LS(28)},
                c.title.c_str(), theme::TypeSize::Body, true, theme::kSOnSurf, 0, 1);
            Txt(m, RECT{vx, rr.row.top + LS(8), vr, rr.row.top + LS(28)}, val_str.c_str(),
                theme::TypeSize::Cap, true, vc, 2, 1, vface);

            // 第二行：异常状态优先显式提示（避免旧数据掩盖刷新超时/失败），正常态画续航赛跑条
            if (rr.runway.bottom > rr.runway.top) {
                const bool row_err =
                    c.status_tone == DetailTone::Bad || c.status_tone == DetailTone::Warn;
                if (row_err) {
                    const COLORREF ec = ToneColor(c.status_tone);
                    const int rcy = (rr.runway.top + rr.runway.bottom) / 2;
                    Dot(m, rr.runway.left + LS(4), rcy, 5, ec);
                    std::wstring msg = c.status_text;
                    if (!c.note.empty() && c.note != msg) {
                        if (!msg.empty()) msg += L" · ";
                        msg += c.note;
                    }
                    Txt(m, RECT{rr.runway.left + LS(13), rr.runway.top, rr.runway.right,
                                rr.runway.bottom},
                        msg.c_str(), theme::TypeSize::Mini, true, ec, 0, 1);
                } else if (c.runway.verdict != RunwayVerdict::None) {
                    const COLORREF rc2 = ToneColor(
                        c.runway.tone == DetailTone::Neutral ? DetailTone::Info : c.runway.tone);
                    const int rw_w = rr.runway.right - rr.runway.left;
                    const int bw = std::max(LS(64), rw_w * 46 / 100);
                    const int rcy = (rr.runway.top + rr.runway.bottom) / 2;
                    RECT trk{rr.runway.left, rcy - LS(3), rr.runway.left + bw, rcy + LS(3)};
                    FillRr(m, trk, 3, theme::kSGridLine);
                    if (c.runway.remaining_pct > 0.0f) {
                        int fw = (int)std::round(
                            (double)bw * std::min(c.runway.remaining_pct, 100.0f) / 100.0);
                        fw = std::max(fw, LS(4));
                        FillRr(m, RECT{trk.left, trk.top, std::min<int>((int)trk.left + fw, (int)trk.right),
                                       trk.bottom},
                               3, rc2);
                    }
                    if (c.runway.time_left_pct >= 0.0f) {
                        int tx = trk.left +
                                 (int)std::round(
                                     (double)bw * std::min(c.runway.time_left_pct, 100.0f) / 100.0);
                        tx = std::min<int>(std::max<int>(tx, (int)trk.left + 1), (int)trk.right - 2);
                        RECT tick{tx - 1, trk.top - LS(2), tx + 1, trk.bottom + LS(2)};
                        SetDCBrushColor(m, theme::kSOnSurf);
                        FillRect(m, &tick, (HBRUSH)GetStockObject(DC_BRUSH));
                    }
                    Txt(m, RECT{trk.right + LS(8), rr.runway.top, rr.runway.right, rr.runway.bottom},
                        c.runway.summary.c_str(), theme::TypeSize::Mini, true, rc2, 2, 1);
                } else {
                    std::wstring sub = !c.spend_text.empty() ? c.spend_text
                                                             : (!c.note.empty() ? c.note : c.subtitle);
                    Txt(m, rr.runway, sub.c_str(), theme::TypeSize::Mini, false, theme::kSOutline,
                        0, 1);
                }
            }

            // 第三行：额度重置倒计时（如 "5h 剩余2小时15分重置 · 7d 剩余5天8小时重置"）
            if (rr.reset_row.bottom > rr.reset_row.top) {
                const std::wstring reset_str = FormatFlyoutResetText(c);
                if (!reset_str.empty()) {
                    const int rcy = (rr.reset_row.top + rr.reset_row.bottom) / 2;
                    const int isz = LS(11);
                    RECT ib{rr.reset_row.left, rcy - isz / 2, rr.reset_row.left + isz,
                            rcy - isz / 2 + isz};
                    Icon(m, IcRestart, ib, theme::kSOutline, 220, 1.35f);
                    Txt(m, RECT{ib.right + LS(5), rr.reset_row.top, rr.reset_row.right,
                                rr.reset_row.bottom},
                        reset_str.c_str(), theme::TypeSize::Mini, false, theme::kSOnSurfVar, 0, 1);
                }
            }

            // 第四行：次级池（Antigravity Claude/GPT、GLM 月度 MCP、DeepSeek 构成）
            if (rr.sub_pool.bottom > rr.sub_pool.top && !c.sub_pools.empty()) {
                const DetailSubPool& sp = c.sub_pools[0];
                FillRr(m, rr.sub_pool, 6, theme::kSInset);
                const COLORREF spc =
                    sp.tone == DetailTone::Neutral ? theme::kSOnSurfVar : ToneColor(sp.tone);
                Dot(m, rr.sub_pool.left + LS(9), (rr.sub_pool.top + rr.sub_pool.bottom) / 2, 4,
                    spc);
                Txt(m, RECT{rr.sub_pool.left + LS(17), rr.sub_pool.top,
                            rr.sub_pool.left + LS(112), rr.sub_pool.bottom},
                    sp.name.c_str(), theme::TypeSize::Mini, true, theme::kSOnSurfVar, 0, 1);
                Txt(m, RECT{rr.sub_pool.left + LS(114), rr.sub_pool.top,
                            rr.sub_pool.right - LS(8), rr.sub_pool.bottom},
                    sp.summary.c_str(), theme::TypeSize::Mini, true, spc, 2, 1,
                    IsAsciiText(sp.summary) ? theme::kFontMono : nullptr);
            }

            add_hit(rr.row, base + kFRowBody, &L.list_vp);
        }

        // 已暂停折叠提示行
        if (L.paused_row.bottom > L.paused_row.top) {
            int pn = 0;
            for (const auto& a : accs)
                if (!a.cfg.enabled) ++pn;
            wchar_t pb[64];
            swprintf_s(pb, L"已暂停 %d 项监控 · 点击打开完整工作台管理 →", pn);
            const bool phot = hover_ == kFPausedRow;
            FillRr(m, L.paused_row, 7, phot ? theme::kSSurfHigh : theme::kSSurfLow);
            Txt(m, RECT{L.paused_row.left + LS(10), L.paused_row.top, L.paused_row.right - LS(10),
                        L.paused_row.bottom},
                pb, theme::TypeSize::Mini, false, phot ? theme::kSOnSurf : theme::kSOutline, 1, 1);
            add_hit(L.paused_row, kFPausedRow, &L.list_vp);
        }
    }
    RestoreDC(m, -1);

    // ---- 4. 固定底栏（回显/同步时间 + 添加/外观） ----
    {
        SetDCBrushColor(m, theme::kSSurfLow);
        FillRect(m, &L.footer, (HBRUSH)GetStockObject(DC_BRUSH));
        HLinePx(m, 0, W, L.footer.top, theme::kSCardBorder);
        std::wstring left_t;
        COLORREF left_c = theme::kSOutline;
        if (!echo_text_.empty() && echo_until_ > NowMono()) {
            left_t = echo_text_;
            left_c = echo_kind_ == kEchoOk ? theme::kSSecondary
                                           : (echo_kind_ == kEchoErr ? theme::kSError
                                                                     : theme::kSPrimary);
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
        Txt(m, RECT{LS(12), L.footer.top, L.btn_add.left - LS(8), L.footer.bottom},
            left_t.c_str(), theme::TypeSize::Mini, false, left_c, 0, 1);
        draw_pill_btn(L.btn_add, L"添加", IcPlus, false, kFAdd);
        draw_pill_btn(L.btn_settings, L"外观", IcTune, false, kFSettings);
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
            RECT empty{};
            int hv = ui::HitTestAt(hits_, pt, empty, empty, empty);
            if (hv != hover_) {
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
            if (hover_ != -1) {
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
            break;
        case WM_DESTROY:
            ReleaseBuffer();
            return 0;
        default: break;
    }
    return DefWindowProcW(h, m, w, l);
}

} // namespace qb
