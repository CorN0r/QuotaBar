// ui_draw.cpp — 主窗口共享绘制原语/控件族/交互态全局（2026-09-19 拆分终局：
// tray_ui.cpp 解体为 ui_draw/detail_shell/tray_area 三 TU）。
// 所有权：g_* 共享全局与 Draw*/Blend/Ts 等原语的【唯一定义】在此；
// 页面绘制在 quota_page/display_page；窗口壳在 detail_shell；托盘在 tray_area。
// 默认实参只存在于 tray_ui_internal.hpp（定义处不重复）。
#include "tray_ui_internal.hpp"
#include "util.hpp"
#include "providers.hpp"
#include "provider_icons.hpp"
#include <shellscalingapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <stdio.h>

#pragma comment(lib, "shcore.lib")
#pragma comment(lib, "gdiplus.lib")

namespace qb {

// =========================================================
// 布局 DPI 缩放（Per-Monitor V2 感知进程，系统不会自动缩放窗口）
// =========================================================
int g_layout_dpi = 96;
void SetLayoutDpi(HWND wnd) {
    UINT dpi = GetDpiForWindow(wnd);
    if (dpi) {
        g_layout_dpi = (int)dpi;
        SetIconsDpi(g_layout_dpi); // 图标描边随同一 DPI 缩放（ui_icons 模块注入）
    }
}

HFONT g_edit_mono = nullptr; // 输入框字体：等宽（Key/数值）
static HFONT g_edit_ui = nullptr; // 别名输入框使用界面字体
int g_edit_font_dpi = 0;
void RefreshEditFonts() {
    if (g_edit_font_dpi == g_layout_dpi && g_edit_mono && g_edit_ui) return;
    if (g_edit_mono) DeleteObject(g_edit_mono);
    if (g_edit_ui) DeleteObject(g_edit_ui);
    int h = -MulDiv(10, g_layout_dpi, 72);
    const auto make_font = [h](const wchar_t* face) {
        return CreateFontW(h, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
    };
    g_edit_mono = make_font(theme::kFontMono);
    g_edit_ui = make_font(theme::UiFontFamily());
    g_edit_font_dpi = g_layout_dpi;
}
void ApplyEditFonts(HWND root) {
    RefreshEditFonts();
    EnumChildWindows(root, [](HWND h, LPARAM) -> BOOL {
        int id = GetDlgCtrlID(h);
        HFONT font = (id == kEditAddAlias || id == kEditInspAlias) ? g_edit_ui : g_edit_mono;
        SendMessageW(h, WM_SETFONT, (LPARAM)font, TRUE);
        return TRUE;
    }, 0);
}

// ---- 子控件/文本小工具 ----
std::wstring EditTextW(HWND edit) {
    if (!edit) return std::wstring();
    int n = GetWindowTextLengthW(edit);
    std::wstring s((size_t)n + 1, L'\0');
    GetWindowTextW(edit, s.data(), n + 1);
    s.resize(n);
    return s;
}
std::string EditTextUtf8(HWND edit) { return WideToUtf8(TrimW(EditTextW(edit))); }
int GetEditInt(HWND edit, int def) {
    std::wstring s = TrimW(EditTextW(edit));
    return s.empty() ? def : (int)_wtoi(s.c_str());
}
double GetEditDouble(HWND edit, double def) {
    std::wstring s = TrimW(EditTextW(edit));
    return s.empty() ? def : _wtof(s.c_str());
}
void DestroyChildren(HWND h) {
    HWND c;
    while ((c = FindWindowExW(h, nullptr, nullptr, nullptr)) != nullptr)
        DestroyWindow(c);
}
bool EnsureClass(const wchar_t* cls, WNDPROC proc, HINSTANCE inst) {
    WNDCLASSW wc{};
    if (GetClassInfoW(inst, cls, &wc)) return true;
    wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.lpszClassName = cls;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(102));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    return RegisterClassW(&wc) != 0;
}

// =========================================================
// 设计 token 辅助（stitch 调色板见 theme.hpp 的 kS* 常量）
// =========================================================
COLORREF Blend(COLORREF top, COLORREF base, int alpha) {
    if (alpha < 0) alpha = 0;
    if (alpha > 255) alpha = 255;
    return RGB((GetRValue(top) * alpha + GetRValue(base) * (255 - alpha)) / 255,
               (GetGValue(top) * alpha + GetGValue(base) * (255 - alpha)) / 255,
               (GetBValue(top) * alpha + GetBValue(base) * (255 - alpha)) / 255);
}
theme::TextStyle Ts(theme::TypeSize size, bool bold, COLORREF color, int alpha, int align,
                    int valign, bool wrap, const wchar_t* face) {
    theme::TextStyle t;
    t.px = LSf(theme::TypeSizeDip(size));
    t.bold = bold;
    t.color = color;
    t.alpha = alpha;
    t.align = align;
    t.valign = valign;
    t.wrap = wrap;
    t.face = face;
    return t;
}
SIZE Measure(HDC hdc, const wchar_t* text, theme::TypeSize size, bool bold, COLORREF color,
             const wchar_t* face) {
    return theme::MeasureTextPx(hdc, text, Ts(size, bold, color, 255, 0, 0, false, face));
}
void Txt(HDC hdc, const RECT& rc, const wchar_t* text, theme::TypeSize size, bool bold,
         COLORREF color, int align, int valign, const wchar_t* face, int alpha) {
    theme::DrawTextPx(hdc, rc, text, Ts(size, bold, color, alpha, align, valign, false, face));
}
void FillRr(HDC hdc, const RECT& rc, int radius_dip, COLORREF color, int alpha) {
    theme::FillRoundRectPx(hdc, rc, LS(radius_dip), color, alpha);
}
void StrokeRr(HDC hdc, const RECT& rc, int radius_dip, COLORREF color, int alpha,
              float w_dip) {
    theme::StrokeRoundRectPx(hdc, rc, LS(radius_dip), color, alpha, LSf(w_dip));
}
void HLinePx(HDC hdc, int x1, int x2, int y, COLORREF color) {
    RECT r{x1, y, x2 > x1 ? x2 : x1 + 1, y + 1};
    SetDCBrushColor(hdc, color);
    FillRect(hdc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
}
// 状态点（cx,cy 圆心；d 直径 DIP）
void Dot(HDC hdc, int cx, int cy, int d_dip, COLORREF color, int alpha) {
    theme::FillEllipsePx(hdc, (float)cx, (float)cy, (float)LS(d_dip), color, alpha);
}

// ---- 设计系统：行规格与流式纵向布局 ----
// 流式布局：从 y 起占 h DIP 行高并原地推进 gap DIP（无返回值，y 原地累进）。
// Compute* 与 Paint* 共用同一推进序列，替代固定偏移硬排（修文字重叠的根因）。
void RowDown(int& y, int h, int gap) {
    y += LS(h) + LS(gap);
}



// 额度页与右侧检查器抽屉输入框 id（别名/Key；WM_CTLCOLOREDIT/EN 通知分派用）
bool IsQuotaEditId(int id) {
    return id == kEditAddAlias || id == kEditAddKey ||
           id == kEditInspAlias || id == kEditInspKey;
}

std::vector<PageLink> g_links;

std::vector<ui::HitW> g_hits;
// 命中区域规则：滚动列表项只在列表视口内可点（滚出视口的行不可误触）；
// chrome 区（侧栏/标题栏，位于内容区之外）与页脚动作条恒可点。g_hit_content 为空=不限制。
// g_hit_clip 非空时命中注册裁到可见部分（额度页滚动视口，与 PaintQuota 的 DC 裁剪同矩形）。
// 核心判定在 ui_layout.cpp（纯函数，selftest 覆盖）；此处只喂全局状态。
RECT g_hit_content{};
RECT g_hit_vp{};
RECT g_hit_extra{};
RECT g_hit_clip{};
int HitAt(POINT pt) {
    return ui::HitTestAt(g_hits, pt, g_hit_content, g_hit_vp, g_hit_extra);
}
RECT RectOfHit(int id) {
    for (const auto& h : g_hits)
        if (h.id == id) return h.rc;
    return RECT{0, 0, 0, 0};
}

int g_hover = -1;        // 悬停控件 id
int g_pressed = -1;      // 按下控件 id（down 高亮、up 命中才提交、拖离取消）
POINT g_cursor_pt{-1, -1}; // 最近鼠标客户区坐标（卡片整体 hover 提亮用）
int g_card_hover = -1;   // 光标所在卡片可见序（-1=不在卡上；跨卡进出需单独触发重绘）
int g_slide_drag = 0;    // 正在拖动的滑杆 id（0=无）
bool g_tracked = false;  // TME_LEAVE 已注册
bool g_maximized = false;

// 卡片动态拖拽排序与弹簧归位状态（F3 升级；会话内）
CardDragState g_card_drag;

Draft g_draft;

QuotaUi g_q;

// ---- 动作回显（第十一轮）：单槽消息 + 定时器过期；绘制在 PaintEchoPill ----
EchoState g_echo;
static void EchoArmTimer(HWND w) {
    // 200ms 粒度轮询到期（回显窗口极短、极少并发，开销可忽略；全部过期后停表）
    if (w) SetTimer(w, kTimerEcho, 200, nullptr);
}
void UiEcho(HWND w, int kind, const wchar_t* text) {
    if (!text || !*text) return;
    g_echo.text = text;
    g_echo.kind = kind;
    g_echo.until = NowMono() + (kind == kEchoErr ? 3200 : 2400); // 失败多留 0.8s 阅读
    EchoArmTimer(w);
    InvalidateRect(w, nullptr, FALSE);
}


// =========================================================
// 通用绘制元件
// =========================================================
BtnStyle StyleGhost() {
    // 幽灵键（放弃变更/取消/已隐藏）：低层面 + 细描边，悬浮提亮
    return {theme::kSSurf, theme::kSSurfHigh, theme::kSSurfHigh2, theme::kSOnSurfVar,
            theme::kSCardBorder};
}
BtnStyle StyleSoft() {
    // 柔和键（设置 ▾/显示）：卡面高一层 + 描边
    return {theme::kSSurfHigh, theme::kSSurfHigh2,
            Blend(theme::kSSurfHigh2, theme::kSOnSurf, 30), theme::kSOnSurfVar,
            theme::kSCardBorder};
}
BtnStyle StylePrimary() {
    // 实心强调键（添加卡片/保存设置）：蓝-600 白字，悬浮=偏 亮，按下=偏 暗
    return {theme::kSPrimCont, Blend(theme::kSPrimCont, theme::kSOnSurf, 45),
            Blend(theme::kSPrimCont, theme::kSbg, 45), theme::kSOnPrimCont};
}

// 按钮：图标(可选) + 文本。radius_dip=8。
void DrawBtn(HDC hdc, const RECT& rc, const wchar_t* label, int icon, const BtnStyle& st,
             int id, theme::TypeSize text_size, bool semibold, int radius_dip, int icon_dip,
             int pad_dip) {
    const bool hov = Hot(id), dwn = Down(id);
    COLORREF bg = dwn ? st.bg_down : (hov ? st.bg_hover : st.bg);
    FillRr(hdc, rc, radius_dip, bg);
    if (st.border)
        StrokeRr(hdc, rc, radius_dip,
                 dwn || hov ? Blend(st.border, theme::kSOnSurf, 55) : st.border, 210, 1.0f);
    int pad = LS(pad_dip);
    int cy = (rc.top + rc.bottom) / 2;
    if (icon != IcNone && label && *label) {
        const int ic_w = LS(icon_dip);
        const int gap = LS(5);
        const int tx_w = (int)Measure(hdc, label, text_size, semibold, st.fg).cx;
        const int avail = std::max(0, (int)(rc.right - rc.left) - pad * 2);
        const int tot = std::min(avail, ic_w + gap + tx_w);
        const int sx = rc.left + pad + std::max(0, (avail - tot) / 2);
        RECT ib = RC(sx, cy - ic_w / 2, ic_w, ic_w);
        Icon(hdc, icon, ib, st.fg, 255);
        RECT tr{ib.right + gap, rc.top, rc.right - pad, rc.bottom};
        Txt(hdc, tr, label, text_size, semibold, st.fg, 0, 1);
    } else if (icon != IcNone) {
        const int ic_w = LS(icon_dip);
        RECT ib = RC((rc.left + rc.right - ic_w) / 2, cy - ic_w / 2, ic_w, ic_w);
        Icon(hdc, icon, ib, st.fg, 255);
    } else if (label && *label) {
        RECT tr{rc.left + pad, rc.top, rc.right - pad, rc.bottom};
        Txt(hdc, tr, label, text_size, semibold, st.fg, 1, 1);
    }
    AddHit(rc, id);
}
// 纯图标按钮（min/max/close/输入行图标等）
void DrawIconBtn(HDC hdc, const RECT& rc, int icon, COLORREF fg, int id, COLORREF hover_bg,
                 COLORREF hover_fg, int icon_dip) {
    const bool hov = Hot(id), dwn = Down(id);
    if (dwn) FillRr(hdc, rc, 6, Blend(hover_bg, theme::kSSurfLow2, 220));
    else if (hov) FillRr(hdc, rc, 6, hover_bg);
    RECT ib = RC((rc.left + rc.right - LS(icon_dip)) / 2,
                 (rc.top + rc.bottom - LS(icon_dip)) / 2, LS(icon_dip), LS(icon_dip));
    Icon(hdc, icon, ib, hov || dwn ? hover_fg : fg, 255);
    AddHit(rc, id);
}
// 开关（w-11 h-6）：on_color=选中底色
void DrawToggle(HDC hdc, const RECT& rc, bool on, COLORREF on_color, int id, bool enabled) {
    COLORREF track = on ? on_color : theme::kSSurfHigh2;
    FillRr(hdc, rc, 12, track, enabled ? 255 : 90);
    int d = rc.bottom - rc.top - LS(4);
    int kx = on ? rc.right - LS(2) - d / 2 : rc.left + LS(2) + d / 2;
    theme::FillEllipsePx(hdc, (float)kx, (float)rc.top + LS(2) + (float)d / 2, (float)d,
                         RGB(255, 255, 255), enabled ? 255 : 140);
    AddHit(rc, id);
}
// 滑杆：rc 为整个命中区（含上下留白），轨道居中
void DrawSlider(HDC hdc, const RECT& rc, int vmin, int vmax, int val, COLORREF accent, int id,
                bool enabled) {
    RECT track{rc.left + LS(7), (rc.top + rc.bottom) / 2 - LS(3),
               rc.right - LS(7), (rc.top + rc.bottom) / 2 + LS(3)};
    FillRr(hdc, track, 3, theme::kSSurfHigh2, enabled ? 255 : 90);
    float t = (vmax > vmin) ? (float)(val - vmin) / (float)(vmax - vmin) : 0.f;
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    int fx = track.left + (int)((track.right - track.left) * t);
    if (fx > track.left) {
        RECT fill{track.left, track.top, fx, track.bottom};
        FillRr(hdc, fill, 3, accent, enabled ? 255 : 90);
    }
    int d = LS(14);
    // FillEllipsePx 取圆心坐标：圆球压在轨道中心线上(曾误按左上角语义减 d/2,
    // 圆球整体抬高/左移半个直径,实测与轨道脱开)
    theme::FillEllipsePx(hdc, (float)fx, (float)(rc.top + rc.bottom) / 2, (float)d, accent,
                         enabled ? 255 : 120);
    AddHit(rc, id);
}
// 文本链接（下划线交互色）；注册命中。悬停/按下色随主题 token 派生（F1）
void DrawLink(HDC hdc, const RECT& rc, const wchar_t* text, theme::TypeSize size, bool accounts,
              const char* url) {
    const int idx = (int)g_links.size();
    COLORREF color = theme::kSPrimary;
    if (g_pressed == kWLink0 + idx) color = theme::kSOnSurf;
    else if (g_hover == kWLink0 + idx) color = Blend(theme::kSPrimary, theme::kSOnSurf, 150);
    Txt(hdc, rc, text, size, false, color);
    AddHit(rc, kWLink0 + idx);
    g_links.push_back({rc, accounts, url});
}

// ---- 卡片 ⓘ 说明的悬停气泡（口径说明不再长显；气泡在卡片绘制内就地画出，
//      与命中判定同帧同坐标系——延迟到 PaintQuota 末尾统一画曾因跨布局命中
//      错位把气泡画到页头，实测废弃） ----

// 气泡文字按像素宽换行：优先空格断词（保住 API/Key 等英文词），无空格逐字断
std::vector<std::wstring> WrapNoteText(HDC hdc, const std::wstring& text, int max_px) {
    std::vector<std::wstring> out;
    std::wstring cur;
    for (wchar_t ch : text) {
        if (ch == L'\n') {
            out.push_back(cur);
            cur.clear();
            continue;
        }
        std::wstring cand = cur + ch;
        if (!cur.empty() &&
            Measure(hdc, cand.c_str(), theme::TypeSize::Cap, false, 0).cx > max_px) {
            size_t sp = cur.find_last_of(L' ');
            if (sp != std::wstring::npos && sp > 0) {
                out.push_back(cur.substr(0, sp));
                cur = cur.substr(sp + 1) + ch;
            } else {
                out.push_back(cur);
                cur.assign(1, ch);
            }
        } else {
            cur = std::move(cand);
        }
    }
    if (!cur.empty()) out.push_back(cur);
    if (out.empty()) out.push_back(text);
    return out;
}

// 悬停气泡：anchor=ⓘ 右下角；水平钳在卡片内，底部放不下翻到图标上方
void DrawNoteBubble(HDC m, const RECT& card, const POINT& anchor, const std::wstring& text) {
    const int pad = LS(8), line_h = LS(18), maxw = LS(280);
    std::vector<std::wstring> lines;
    int bw;
    SIZE one = Measure(m, text.c_str(), theme::TypeSize::Cap, false, 0);
    if (one.cx + pad * 2 <= maxw) {
        lines.push_back(text);
        bw = one.cx + pad * 2;
    } else {
        lines = WrapNoteText(m, text, maxw - pad * 2);
        int lw = 0;
        for (const auto& l : lines)
            lw = std::max(lw,
                          (int)Measure(m, l.c_str(), theme::TypeSize::Cap, false, 0).cx);
        bw = std::min(lw + pad * 2, maxw);
    }
    int bh = (int)lines.size() * line_h + LS(10);
    int bx = std::min(std::max((int)anchor.x - LS(8), (int)card.left + LS(8)),
                      (int)card.right - bw - LS(8));
    int by = anchor.y + LS(6);
    if (by + bh > (int)card.bottom - LS(8)) by = anchor.y - bh - LS(6);
    RECT br{bx, by, bx + bw, by + bh};
    FillRr(m, br, 8, theme::kSSurfHigh);
    StrokeRr(m, br, 8, theme::kSOutlineVar, 170, 1.0f);
    int ty = by + LS(5);
    for (const auto& l : lines) {
        Txt(m, RECT{br.left + pad, ty, br.right - pad, ty + line_h}, l.c_str(),
            theme::TypeSize::Cap, false, theme::kSOnSurf);
        ty += line_h;
    }
}

// =========================================================
// 数据辅助
// =========================================================
// "还有 3小时25分" → "余 3小时25分"（设计稿口径）
std::wstring RemainText(const std::wstring& s) {
    const wchar_t* p = L"还有 ";
    size_t n = wcslen(p);
    if (s.compare(0, n, p) == 0) return L"余 " + s.substr(n);
    return s;
}
// 语义 tone → stitch 色
COLORREF ToneColor(DetailTone t) {
    switch (t) {
        case DetailTone::Ok: return theme::kSSecondary;
        case DetailTone::Info: return theme::kSPrimary;
        case DetailTone::Warn: return theme::kSTertiary;
        case DetailTone::Bad: return theme::kSError;
        case DetailTone::Muted: return theme::kSOutline;
        case DetailTone::Neutral: return theme::kSOnSurf;
    }
    return theme::kSOnSurf;
}
using ui::QuotaLayout;

// 最近一次布局与卡片数据（Paint 产出；点击处理/Relayout 按同坐标消费）
QuotaLayout g_qlayout;
std::vector<DetailCard> g_cards;



// 品牌三件套：徽章底（品牌色低透明叠卡面）、描边、字色（按主题取可读变体）。
// 深色主题字色取品牌色向白靠 51%（近似 tailwind 300/400 章）；浅色主题向黑靠 24%。
void BrandLook(wchar_t badge, COLORREF& bg, COLORREF& border, COLORREF& fg) {
    COLORREF base = ProviderOpsByBadge(badge).brand_color; // 品牌色单点在 providers 分派表
    const COLORREF card = theme::kSSurf;
    bg = Blend(base, card, theme::UiIsDark() ? 46 : 36);
    border = Blend(base, card, theme::UiIsDark() ? 150 : 130);
    fg = theme::UiIsDark() ? Blend(base, RGB(255, 255, 255), 130)
                           : Blend(base, RGB(0, 0, 0), 60);
}

// 类型章文案（stitch 卡头 tag；按平台字母派生，单点在 providers 分派表）
const wchar_t* TypeTag(wchar_t badge) {
    return ProviderOpsByBadge(badge).type_tag;
}

// 侧栏页脚版本号：读 exe 版本资源（assets/quota_bar.rc 为单一来源；失败回退 v1.0）。
// 读数实现在 util::ExeVersion（HTTP 请求头 User-Agent 同源），这里只加 "v" 前缀。
std::wstring AppVersionText() {
    static const std::wstring cached = [] {
        const std::wstring& v = ExeVersion();
        return v.empty() ? std::wstring(L"v1.0") : L"v" + v;
    }();
    return cached;
}

// 纯 ASCII 文本才允许等宽字体（Cascadia Mono 无 CJK 字形，Measure/Draw 回退宽度不同）
bool IsAsciiText(const std::wstring& s) {
    for (wchar_t ch : s)
        if (ch > 0x7F) return false;
    return true;
}


int g_dscroll = 0; // 显示设置页滚动偏移（px；ComputeDisp 钳制后统一应用）
double g_detail_anim_sec = 0.0; // 主窗口光感动效当前相位（秒）

// =========================================================
// 共享体积光感原语（Quick Peek 浮层与主窗口三页同源）
// =========================================================

std::wstring FormatCompactDur(int64_t sec) {
    if (sec <= 0) return {};
    if (sec < 60) return L"<1m";
    wchar_t buf[32];
    if (sec < 3600) {
        swprintf_s(buf, L"%lldm", (long long)(sec / 60));
        return buf;
    }
    if (sec < 86400) {
        const long long h = (long long)(sec / 3600);
        const long long m = (long long)((sec % 3600) / 60);
        if (m > 0) swprintf_s(buf, L"%lldh%lldm", h, m);
        else swprintf_s(buf, L"%lldh", h);
        return buf;
    }
    const long long d = (long long)(sec / 86400);
    const long long h = (long long)((sec % 86400) / 3600);
    if (h > 0) swprintf_s(buf, L"%lldd%lldh", d, h);
    else swprintf_s(buf, L"%lldd", d);
    return buf;
}

std::wstring FormatPillResetShort(const DetailWindowRow& rw) {
    if (rw.reset_left_sec > 0) return FormatCompactDur(rw.reset_left_sec) + L" 后重置";
    if (rw.reset_text.rfind(L"已到期", 0) == 0) return L"已到期";
    return {};
}

std::wstring FormatCompanionReset(const DetailWindowRow& rw) {
    if (rw.reset_left_sec > 0) return FormatCompactDur(rw.reset_left_sec);
    if (rw.reset_text.rfind(L"已到期", 0) == 0) return L"已到期";
    return {};
}

DetailTone EvalWindowGlowTone(const DetailWindowRow& rw, const DetailCard& c) {
    if (c.status_tone == DetailTone::Muted) return DetailTone::Muted;
    if (rw.tone == DetailTone::Bad || (rw.ring_percent >= 0.0f && rw.ring_percent <= 18.0f))
        return DetailTone::Bad;
    DetailTone t = (rw.tone == DetailTone::Warn) ? DetailTone::Warn : DetailTone::Ok;
    // 若该窗口正是历史速率拟合认定的续航告警窗，直接承接其精确语义分级（琥珀/绯红）
    if ((c.runway.verdict == RunwayVerdict::WillDeplete ||
         c.runway.verdict == RunwayVerdict::Tight ||
         c.runway.verdict == RunwayVerdict::AheadOfPace) &&
        rw.ring_percent >= 0.0f &&
        std::fabs(rw.ring_percent - c.runway.remaining_pct) < 1.0f &&
        (c.runway.reset_left_sec <= 0 ||
         std::llabs(rw.reset_left_sec - c.runway.reset_left_sec) <= 180)) {
        if (c.runway.tone == DetailTone::Bad) return DetailTone::Bad;
        if (c.runway.tone == DetailTone::Warn) t = DetailTone::Warn;
    }
    if (rw.ring_percent >= 0.0f && rw.time_left_pct > 0.0f) {
        const float deficit = rw.time_left_pct - rw.ring_percent;
        if (rw.ring_percent <= 25.0f && deficit >= 18.0f) return DetailTone::Bad;
        if (rw.ring_percent <= 75.0f && deficit >= 12.0f && t == DetailTone::Ok)
            t = DetailTone::Warn;
    }
    return t;
}

HeroWindowPick PickHeroWindows(const DetailCard& c) {
    HeroWindowPick out;
    if (c.badge == L'D' || c.badge == L'O' || c.rows.empty()) return out;
    const int n = std::min<int>((int)c.rows.size(), 2);
    auto score = [&](int idx) -> int {
        const DetailWindowRow& r = c.rows[idx];
        if (r.ring_percent < 0.0f) return -1;
        const DetailTone t = EvalWindowGlowTone(r, c);
        if (t == DetailTone::Bad) return 3;
        if (t == DetailTone::Warn) return 2;
        return 1;
    };
    int best = -1;
    for (int i = 0; i < n; ++i) {
        const int sc = score(i);
        if (sc < 0) continue;
        if (best < 0) {
            best = i;
            continue;
        }
        const int bsc = score(best);
        if (sc > bsc) {
            best = i;
        } else if (sc == bsc) {
            if (c.rows[i].ring_percent < c.rows[best].ring_percent - 0.1f) {
                best = i;
            } else if (std::fabs(c.rows[i].ring_percent - c.rows[best].ring_percent) <= 0.1f &&
                       c.rows[i].reset_left_sec > 0 && c.rows[best].reset_left_sec <= 0) {
                best = i;
            }
        }
    }
    out.hero = best;
    if (best >= 0 && n == 2) {
        const int other = 1 - best;
        if (c.rows[other].ring_percent >= 0.0f) out.comp = other;
    }
    return out;
}

namespace {

struct TextRun {
    std::wstring text;
    bool ascii = false;
    bool is_space = false;
};

std::vector<TextRun> SplitMonoRuns(const std::wstring& s) {
    std::vector<TextRun> runs;
    for (wchar_t ch : s) {
        const bool is_sp = (ch == L' ');
        const bool is_a = !is_sp && (ch <= 0x7F);
        if (runs.empty() || runs.back().is_space != is_sp || runs.back().ascii != is_a) {
            runs.push_back({std::wstring(1, ch), is_a, is_sp});
        } else {
            runs.back().text.push_back(ch);
        }
    }
    return runs;
}

void AddRoundRectPath(Gdiplus::GraphicsPath& p, float x, float y, float w, float h, float r) {
    if (w <= 0.0f || h <= 0.0f) return;
    r = std::min(r, std::min(w, h) * 0.5f);
    if (r < 0.5f) {
        p.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    const float d = r * 2.0f;
    p.AddArc(x, y, d, d, 180.0f, 90.0f);
    p.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    p.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    p.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    p.CloseFigure();
}

struct GlowRecipe {
    COLORREF c0, c1, c2;
    COLORREF edge;
    COLORREF ink;
    COLORREF accent;
    bool bloom = true;
};

GlowRecipe GlowRecipeFor(DetailTone tone) {
    switch (tone) {
        case DetailTone::Bad:
            return {RGB(255, 158, 109), RGB(251, 100, 123), RGB(244, 63, 94),
                    RGB(255, 228, 230), RGB(42, 6, 11), RGB(251, 113, 133), true};
        case DetailTone::Warn:
            return {RGB(253, 224, 71), RGB(251, 191, 36), RGB(251, 146, 60),
                    RGB(254, 249, 195), RGB(38, 20, 2), RGB(251, 191, 36), true};
        case DetailTone::Muted:
            return {RGB(100, 116, 139), RGB(125, 141, 165), RGB(148, 163, 184),
                    RGB(203, 213, 225), RGB(15, 23, 42), theme::kSOutline, false};
        default:
            return {RGB(199, 255, 90), RGB(109, 248, 165), RGB(75, 247, 212),
                    RGB(230, 255, 249), RGB(7, 26, 20),
                    theme::UiIsDark() ? RGB(75, 247, 212) : RGB(5, 150, 105), true};
    }
}

} // namespace

COLORREF GlowAccentColor(DetailTone tone) {
    return GlowRecipeFor(tone).accent;
}

int MeasureMixedMono(HDC m, const std::wstring& s, theme::TypeSize sz, bool bold) {
    const int sp_w = std::max(2, (int)std::round(
                                     Measure(m, L"0", sz, bold, 0, theme::kFontMono).cx * 0.56));
    int total = 0;
    for (const auto& run : SplitMonoRuns(s)) {
        if (run.is_space) {
            total += sp_w * (int)run.text.size();
        } else {
            const SIZE z = Measure(m, run.text.c_str(), sz, bold, 0,
                                   run.ascii ? theme::kFontMono : nullptr);
            total += (int)z.cx;
        }
    }
    return total;
}

void DrawMixedMono(HDC m, const RECT& rc, const std::wstring& s, theme::TypeSize sz, bool bold,
                   COLORREF color, int align, int alpha) {
    if (s.empty() || rc.right <= rc.left || rc.bottom <= rc.top) return;
    const auto runs = SplitMonoRuns(s);
    const int sp_w = std::max(2, (int)std::round(
                                     Measure(m, L"0", sz, bold, color, theme::kFontMono).cx * 0.56));
    int total = 0;
    std::vector<int> widths;
    widths.reserve(runs.size());
    for (const auto& run : runs) {
        int w = 0;
        if (run.is_space) {
            w = sp_w * (int)run.text.size();
        } else {
            w = (int)Measure(m, run.text.c_str(), sz, bold, color,
                             run.ascii ? theme::kFontMono : nullptr)
                    .cx;
        }
        widths.push_back(w);
        total += w;
    }
    int x = rc.left;
    if (align == 2) x = std::max((int)rc.left, (int)rc.right - total);
    else if (align == 1) x = rc.left + std::max(0, ((int)(rc.right - rc.left) - total) / 2);
    for (size_t i = 0; i < runs.size(); ++i) {
        if (!runs[i].is_space) {
            const int r = std::min((int)rc.right, x + widths[i] + 2);
            if (r > x) {
                Txt(m, RECT{x, rc.top, r, rc.bottom}, runs[i].text.c_str(), sz, bold, color, 0, 1,
                    runs[i].ascii ? theme::kFontMono : nullptr, alpha);
            }
        }
        x += widths[i];
        if (x >= rc.right) break;
    }
}

void DrawObsidianCard(HDC m, const RECT& rc, int rad_px, bool dark, bool hot,
                      COLORREF border_tint, bool has_tint, POINT cursor_pt) {
    theme::EnsureGdiplus();
    Gdiplus::Graphics g(m);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    const float x = (float)rc.left, y = (float)rc.top;
    const float w = (float)(rc.right - rc.left), h = (float)(rc.bottom - rc.top);
    if (w <= 1.0f || h <= 1.0f) return;

    Gdiplus::GraphicsPath path;
    AddRoundRectPath(path, x, y, w, h, (float)rad_px);

    const Gdiplus::Color top_c = dark ? (hot ? Gdiplus::Color(255, 34, 40, 52)
                                             : Gdiplus::Color(255, 28, 33, 43))
                                      : (hot ? Gdiplus::Color(255, 250, 252, 255)
                                             : Gdiplus::Color(255, 255, 255, 255));
    const Gdiplus::Color bot_c = dark ? (hot ? Gdiplus::Color(255, 22, 27, 36)
                                             : Gdiplus::Color(255, 19, 23, 32))
                                      : Gdiplus::Color(255, 246, 249, 253);
    Gdiplus::LinearGradientBrush bg(Gdiplus::PointF(x, y), Gdiplus::PointF(x, y + h), top_c, bot_c);
    g.FillPath(&bg, &path);

    if (PtInRect(&rc, cursor_pt)) {
        Gdiplus::GraphicsState st = g.Save();
        g.SetClip(&path, Gdiplus::CombineModeIntersect);
        const float sr = (float)std::max<int>(90, (int)w * 52 / 100);
        Gdiplus::GraphicsPath sp;
        sp.AddEllipse((float)cursor_pt.x - sr, (float)cursor_pt.y - sr, sr * 2.0f, sr * 2.0f);
        Gdiplus::PathGradientBrush pgb(&sp);
        pgb.SetCenterPoint(Gdiplus::PointF((float)cursor_pt.x, (float)cursor_pt.y));
        pgb.SetCenterColor(dark ? Gdiplus::Color(22, 255, 255, 255)
                                : Gdiplus::Color(18, 56, 189, 248));
        Gdiplus::Color surround = dark ? Gdiplus::Color(0, 255, 255, 255)
                                       : Gdiplus::Color(0, 56, 189, 248);
        int cnt = 1;
        pgb.SetSurroundColors(&surround, &cnt);
        g.FillPath(&pgb, &sp);
        g.Restore(st);
    }

    if (dark) {
        Gdiplus::GraphicsState st = g.Save();
        g.SetClip(Gdiplus::RectF(x, y, w, (float)rad_px + 2.0f));
        Gdiplus::GraphicsPath rim;
        AddRoundRectPath(rim, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, (float)rad_px);
        Gdiplus::Pen rp(Gdiplus::Color(hot ? 46 : 32, 255, 255, 255), 1.0f);
        g.DrawPath(&rp, &rim);
        g.Restore(st);
    }

    Gdiplus::Color br_c;
    if (has_tint) {
        br_c = Gdiplus::Color(dark ? 115 : 135, GetRValue(border_tint), GetGValue(border_tint),
                              GetBValue(border_tint));
    } else if (dark) {
        br_c = hot ? Gdiplus::Color(48, 255, 255, 255) : Gdiplus::Color(22, 255, 255, 255);
    } else {
        br_c = hot ? Gdiplus::Color(46, 15, 23, 42) : Gdiplus::Color(24, 15, 23, 42);
    }
    Gdiplus::GraphicsPath bp;
    AddRoundRectPath(bp, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, (float)rad_px);
    Gdiplus::Pen pen(br_c, 1.0f);
    g.DrawPath(&pen, &bp);
}

void DrawCardElevationShadow(HDC m, const RECT& rc, int rad_px, float lift, bool dark, int dpi) {
    if (lift <= 0.01f) return;
    const float w = (float)(rc.right - rc.left);
    const float h = (float)(rc.bottom - rc.top);
    if (w <= 2.0f || h <= 2.0f) return;
    theme::EnsureGdiplus();
    Gdiplus::Graphics g(m);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    const float sc = (float)std::max(dpi, 96) / 96.0f;
    const float cl = std::clamp(lift, 0.0f, 1.0f);
    const float x = (float)rc.left;
    const float y = (float)rc.top;

    // 剔除不透明卡体内部，避免 CPU GDI+ 重复填充百万像素（实测高 DPI 下帧率提升数倍）
    Gdiplus::GraphicsState st = g.Save();
    Gdiplus::GraphicsPath card_inner;
    AddRoundRectPath(card_inner, x + 1.0f, y + 1.0f, std::max(1.0f, w - 2.0f),
                     std::max(1.0f, h - 2.0f), std::max(1.0f, (float)rad_px - 1.0f));
    g.SetClip(&card_inner, Gdiplus::CombineModeExclude);

    // 4 层柔和扩散投影（由外及内叠加，在亮/暗双主题下清晰拉开悬浮纵深）
    static const float kSpread[4] = {16.0f, 10.5f, 6.0f, 2.4f};
    static const float kDy[4] = {16.0f, 11.0f, 6.5f, 2.5f};
    static const float kDarkA[4] = {24.0f, 40.0f, 62.0f, 92.0f};
    static const float kLightA[4] = {9.0f, 15.0f, 24.0f, 36.0f};
    for (int i = 0; i < 4; ++i) {
        const float sp = kSpread[i] * sc * cl;
        const float dy = kDy[i] * sc * cl;
        const BYTE a = (BYTE)std::clamp(
            (int)std::round((dark ? kDarkA[i] : kLightA[i]) * cl), 1, 160);
        Gdiplus::GraphicsPath spath;
        AddRoundRectPath(spath, x - sp, y - sp * 0.35f + dy, w + sp * 2.0f, h + sp * 1.55f,
                         (float)rad_px + sp * 0.55f);
        Gdiplus::SolidBrush sb(dark ? Gdiplus::Color(a, 0, 0, 0)
                                    : Gdiplus::Color(a, 15, 23, 42));
        g.FillPath(&sb, &spath);
    }

    // 深色主题下补一圈克制的主题色微光晕，使悬浮黑玻璃卡片在暗底上清晰剥离
    if (dark) {
        const COLORREF ac = theme::kSPrimary;
        const float glow_sp = 3.5f * sc * cl;
        const BYTE ga = (BYTE)std::clamp((int)std::round(34.0f * cl), 1, 70);
        Gdiplus::GraphicsPath gp;
        AddRoundRectPath(gp, x - glow_sp, y - glow_sp, w + glow_sp * 2.0f, h + glow_sp * 2.0f,
                         (float)rad_px + glow_sp * 0.7f);
        Gdiplus::SolidBrush gbr(
            Gdiplus::Color(ga, GetRValue(ac), GetGValue(ac), GetBValue(ac)));
        g.FillPath(&gbr, &gp);
    }
    g.Restore(st);
}

void DrawLuminousPill(HDC m, const RECT& card_rc, const RECT& pill, float pct, float time_left_pct,
                      DetailTone tone, const std::wstring& left_text,
                      const std::wstring& right_text, double anim_sec, bool animate, int dpi) {
    auto ls = [dpi](float v) { return v * (float)dpi / 96.0f; };
    const float x = (float)pill.left, y = (float)pill.top;
    const float w = (float)(pill.right - pill.left), h = (float)(pill.bottom - pill.top);
    if (w <= 4.0f || h <= 4.0f) return;

    const bool dark = theme::UiIsDark();
    const GlowRecipe r = GlowRecipeFor(tone);
    const float clamped_pct = std::clamp(pct, 0.0f, 100.0f);
    const int fill_w = clamped_pct > 0.0f
                           ? std::min<int>((int)w, std::max<int>((int)std::round(w * clamped_pct / 100.0f),
                                                                  (int)ls(8.0f)))
                           : 0;
    const float rad = h * 0.5f;
    const bool show_pace = time_left_pct > 4.0f && time_left_pct < 94.0f;
    const float pace_x = x + w * std::clamp(time_left_pct, 0.0f, 100.0f) / 100.0f;

    const double two_pi = 6.28318530718;
    const float breath =
        animate ? (0.76f + 0.24f * (float)(0.5 + 0.5 * std::sin(anim_sec * two_pi / 4.6)))
                : 0.88f;

    {
        theme::EnsureGdiplus();
        Gdiplus::Graphics g(m);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

        if (r.bloom && fill_w > 0) {
            Gdiplus::GraphicsState st = g.Save();
            Gdiplus::GraphicsPath card_clip;
            AddRoundRectPath(card_clip, (float)card_rc.left + 1.0f, (float)card_rc.top + 1.0f,
                             (float)(card_rc.right - card_rc.left) - 2.0f,
                             (float)(card_rc.bottom - card_rc.top) - 2.0f, ls(12.0f));
            g.SetClip(&card_clip, Gdiplus::CombineModeIntersect);

            const float inflates[5] = {ls(11.0f), ls(8.0f), ls(5.5f), ls(3.5f), ls(1.8f)};
            const float alphas[5] = {6.0f, 11.0f, 18.0f, 26.0f, 36.0f};
            const float theme_mul = dark ? 1.0f : 0.42f;
            for (int k = 0; k < 5; ++k) {
                const float inf = inflates[k];
                const BYTE a = (BYTE)std::clamp((int)std::round(alphas[k] * breath * theme_mul), 1, 90);
                Gdiplus::GraphicsPath bp;
                AddRoundRectPath(bp, x - inf * 0.35f, y - inf * 0.85f,
                                 (float)fill_w + inf * 0.95f, h + inf * 1.7f,
                                 (h + inf * 1.7f) * 0.5f);
                Gdiplus::LinearGradientBrush br(
                    Gdiplus::PointF(x - inf, y), Gdiplus::PointF(x + (float)fill_w + inf, y),
                    Gdiplus::Color(a, GetRValue(r.c0), GetGValue(r.c0), GetBValue(r.c0)),
                    Gdiplus::Color(a, GetRValue(r.c2), GetGValue(r.c2), GetBValue(r.c2)));
                g.FillPath(&br, &bp);
            }
            g.Restore(st);
        }

        Gdiplus::GraphicsPath track_path;
        AddRoundRectPath(track_path, x, y, w, h, rad);
        Gdiplus::SolidBrush track_br(dark ? Gdiplus::Color(28, 255, 255, 255)
                                          : Gdiplus::Color(22, 15, 23, 42));
        g.FillPath(&track_br, &track_path);
        {
            Gdiplus::GraphicsState st = g.Save();
            g.SetClip(&track_path, Gdiplus::CombineModeIntersect);
            Gdiplus::Pen in_pen(dark ? Gdiplus::Color(90, 0, 0, 0) : Gdiplus::Color(26, 15, 23, 42),
                                ls(1.5f));
            g.DrawLine(&in_pen, x, y + 0.7f, x + w, y + 0.7f);
            g.Restore(st);
        }
        Gdiplus::Pen track_pen(dark ? Gdiplus::Color(24, 255, 255, 255)
                                    : Gdiplus::Color(22, 15, 23, 42),
                               1.0f);
        g.DrawPath(&track_pen, &track_path);

        if (show_pace) {
            Gdiplus::Pen pp(dark ? Gdiplus::Color(115, 255, 255, 255)
                                 : Gdiplus::Color(88, 15, 23, 42),
                            std::max(1.2f, ls(1.4f)));
            pp.SetStartCap(Gdiplus::LineCapRound);
            pp.SetEndCap(Gdiplus::LineCapRound);
            g.DrawLine(&pp, pace_x, y + ls(4.0f), pace_x, y + h - ls(4.0f));
        }
    }

    const int pad_x = (int)ls(10.0f);
    const RECT text_rc{pill.left + pad_x, pill.top, pill.right - pad_x, pill.bottom};
    const COLORREF unlit_fg = dark ? RGB(230, 236, 246) : RGB(24, 33, 48);
    if (!left_text.empty())
        DrawMixedMono(m, text_rc, left_text, theme::TypeSize::Mini, true, unlit_fg, 0, 225);
    if (!right_text.empty())
        DrawMixedMono(m, text_rc, right_text, theme::TypeSize::Mini, true, unlit_fg, 2, 205);

    if (fill_w <= 0) return;

    {
        theme::EnsureGdiplus();
        Gdiplus::Graphics g(m);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

        Gdiplus::GraphicsPath track_path;
        AddRoundRectPath(track_path, x, y, w, h, rad);
        g.SetClip(&track_path, Gdiplus::CombineModeIntersect);

        Gdiplus::GraphicsPath fill_path;
        AddRoundRectPath(fill_path, x, y, (float)fill_w, h, std::min(rad, (float)fill_w * 0.5f));

        const float mid_pos =
            animate ? (0.48f + 0.08f * (float)std::sin(anim_sec * two_pi / 9.0)) : 0.48f;
        Gdiplus::LinearGradientBrush fbr(Gdiplus::PointF(x, y),
                                         Gdiplus::PointF(x + (float)fill_w + 1.0f, y),
                                         Gdiplus::Color(255, GetRValue(r.c0), GetGValue(r.c0),
                                                        GetBValue(r.c0)),
                                         Gdiplus::Color(255, GetRValue(r.c2), GetGValue(r.c2),
                                                        GetBValue(r.c2)));
        Gdiplus::Color stops[3] = {
            Gdiplus::Color(255, GetRValue(r.c0), GetGValue(r.c0), GetBValue(r.c0)),
            Gdiplus::Color(255, GetRValue(r.c1), GetGValue(r.c1), GetBValue(r.c1)),
            Gdiplus::Color(255, GetRValue(r.c2), GetGValue(r.c2), GetBValue(r.c2)),
        };
        Gdiplus::REAL pos[3] = {0.0f, mid_pos, 1.0f};
        fbr.SetInterpolationColors(stops, pos, 3);
        g.FillPath(&fbr, &fill_path);

        g.SetClip(&fill_path, Gdiplus::CombineModeIntersect);

        {
            Gdiplus::GraphicsState st = g.Save();
            g.SetClip(Gdiplus::RectF(x, y, (float)fill_w, h * 0.48f), Gdiplus::CombineModeIntersect);
            Gdiplus::Pen rim(Gdiplus::Color(150, 255, 255, 255), std::max(1.0f, ls(1.1f)));
            Gdiplus::GraphicsPath rp;
            AddRoundRectPath(rp, x + 0.5f, y + 0.8f, (float)fill_w - 1.0f, h - 1.6f,
                             std::min(rad, (float)fill_w * 0.5f));
            g.DrawPath(&rim, &rp);
            g.Restore(st);
        }

        if (animate && r.bloom && fill_w > (int)ls(28.0f)) {
            const double cyc = std::fmod(anim_sec, 4.8) / 4.8;
            if (cyc < 0.42) {
                float t = (float)(cyc / 0.42);
                t = t * t * (3.0f - 2.0f * t);
                const float sw = std::max(ls(42.0f), (float)fill_w * 0.38f);
                const float sx = x - sw + t * ((float)fill_w + sw * 2.0f);
                const float skew = h * 0.55f;
                const float fade = (float)std::sin(t * 3.14159265f);
                const BYTE peak = (BYTE)std::clamp((int)std::round(96.0f * fade), 0, 120);
                if (peak > 2) {
                    Gdiplus::PointF quad[4] = {
                        {sx + skew, y - 1.0f},
                        {sx + sw + skew, y - 1.0f},
                        {sx + sw, y + h + 1.0f},
                        {sx, y + h + 1.0f},
                    };
                    Gdiplus::LinearGradientBrush sbr(
                        Gdiplus::PointF(sx, y), Gdiplus::PointF(sx + sw + skew, y),
                        Gdiplus::Color(0, 255, 255, 255), Gdiplus::Color(0, 255, 255, 255));
                    Gdiplus::Color sc[3] = {
                        Gdiplus::Color(0, 255, 255, 255),
                        Gdiplus::Color(peak, 255, 255, 255),
                        Gdiplus::Color(0, 255, 255, 255),
                    };
                    Gdiplus::REAL sp[3] = {0.0f, 0.5f, 1.0f};
                    sbr.SetInterpolationColors(sc, sp, 3);
                    g.FillPolygon(&sbr, quad, 4);
                }
            }
        }

        if (r.bloom && fill_w > (int)ls(14.0f)) {
            const float mw = std::min(ls(14.0f), (float)fill_w * 0.35f);
            const float mx = x + (float)fill_w - mw;
            const BYTE ma = (BYTE)std::clamp((int)std::round(140.0f * breath), 40, 170);
            Gdiplus::LinearGradientBrush mbr(
                Gdiplus::PointF(mx, y), Gdiplus::PointF(x + (float)fill_w + 1.0f, y),
                Gdiplus::Color(0, GetRValue(r.edge), GetGValue(r.edge), GetBValue(r.edge)),
                Gdiplus::Color(ma, GetRValue(r.edge), GetGValue(r.edge), GetBValue(r.edge)));
            g.FillRectangle(&mbr, mx, y, mw + 1.0f, h);
        }

        if (show_pace && pace_x < x + (float)fill_w - 2.0f) {
            Gdiplus::Pen dpp(Gdiplus::Color(92, GetRValue(r.ink), GetGValue(r.ink), GetBValue(r.ink)),
                             std::max(1.2f, ls(1.4f)));
            dpp.SetStartCap(Gdiplus::LineCapRound);
            dpp.SetEndCap(Gdiplus::LineCapRound);
            g.DrawLine(&dpp, pace_x, y + ls(4.0f), pace_x, y + h - ls(4.0f));
        }
    }

    {
        SaveDC(m);
        IntersectClipRect(m, pill.left, pill.top, pill.left + fill_w, pill.bottom);
        if (!left_text.empty())
            DrawMixedMono(m, text_rc, left_text, theme::TypeSize::Mini, true, r.ink, 0, 250);
        if (!right_text.empty())
            DrawMixedMono(m, text_rc, right_text, theme::TypeSize::Mini, true, r.ink, 2, 235);
        RestoreDC(m, -1);
    }
}

void DrawGlowRing(HDC m, float cx, float cy, float diameter, float stroke, float pct,
                  DetailTone tone, int alpha) {
    if (diameter <= 2.0f) return;
    theme::EnsureGdiplus();
    Gdiplus::Graphics g(m);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    const bool dark = theme::UiIsDark();
    const float r = (diameter - stroke) * 0.5f;
    const float x = cx - r, y = cy - r, d = r * 2.0f;

    // 轨道
    Gdiplus::Pen trk(dark ? Gdiplus::Color((BYTE)(alpha * 26 / 255), 255, 255, 255)
                          : Gdiplus::Color((BYTE)(alpha * 26 / 255), 15, 23, 42),
                     stroke);
    g.DrawEllipse(&trk, x, y, d, d);

    if (pct <= 0.0f) return;
    const float sweep = std::clamp(pct, 0.0f, 100.0f) * 3.6f;
    const GlowRecipe rec = GlowRecipeFor(tone);
    Gdiplus::LinearGradientBrush grad(
        Gdiplus::PointF(x, y), Gdiplus::PointF(x + d, y + d),
        Gdiplus::Color((BYTE)alpha, GetRValue(rec.c0), GetGValue(rec.c0), GetBValue(rec.c0)),
        Gdiplus::Color((BYTE)alpha, GetRValue(rec.c2), GetGValue(rec.c2), GetBValue(rec.c2)));
    // 柔和外溢微光（深色主题下增加通透感）
    if (dark && rec.bloom) {
        Gdiplus::LinearGradientBrush gbr(
            Gdiplus::PointF(x, y), Gdiplus::PointF(x + d, y + d),
            Gdiplus::Color((BYTE)(alpha * 42 / 255), GetRValue(rec.c0), GetGValue(rec.c0),
                           GetBValue(rec.c0)),
            Gdiplus::Color((BYTE)(alpha * 48 / 255), GetRValue(rec.c2), GetGValue(rec.c2),
                           GetBValue(rec.c2)));
        Gdiplus::Pen gp(&gbr, stroke * 2.1f);
        gp.SetStartCap(Gdiplus::LineCapRound);
        gp.SetEndCap(Gdiplus::LineCapRound);
        if (sweep >= 359.5f) g.DrawEllipse(&gp, x, y, d, d);
        else g.DrawArc(&gp, x, y, d, d, -90.0f, sweep);
    }
    Gdiplus::Pen pen(&grad, stroke);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    if (sweep >= 359.5f) g.DrawEllipse(&pen, x, y, d, d);
    else g.DrawArc(&pen, x, y, d, d, -90.0f, sweep);
}

void DrawUnifiedProviderBadge(HDC m, const RECT& badge, AccountType atype, wchar_t fallback_ch,
                              bool embed_icons, int dpi) {
    auto ls = [dpi](int v) { return v * dpi / 96; };
    const bool dark = theme::UiIsDark();
    const int side = std::min((int)(badge.right - badge.left), (int)(badge.bottom - badge.top));
    const int rad = std::max(4, side / 4);
    if (embed_icons && ProviderIconReady(atype)) {
        if (Gdiplus::Bitmap* bmp = ProviderGpBitmap(atype, dark)) {
            theme::EnsureGdiplus();
            Gdiplus::Graphics g(m);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
            const float x = (float)badge.left, y = (float)badge.top;
            const float w = (float)(badge.right - badge.left);
            const float h = (float)(badge.bottom - badge.top);
            Gdiplus::GraphicsPath clip;
            AddRoundRectPath(clip, x, y, w, h, (float)rad);
            if (ProviderIconIsGlyph(atype)) {
                // 透明底纯图形（Codex 结环 / Antigravity 彩虹 A）：随主题适配中性底章
                // （深色深灰底、浅色白底），不染绿/蓝；等比内缩 ~14%，与其余芯片内图形大小统一。
                Gdiplus::SolidBrush bg(dark ? Gdiplus::Color(255, 0x12, 0x16, 0x20)
                                            : Gdiplus::Color(255, 0xFF, 0xFF, 0xFF));
                g.FillPath(&bg, &clip);
                const float ins = std::max(1.0f, (float)side * 0.14f);
                g.DrawImage(bmp, Gdiplus::RectF(x + ins, y + ins, w - ins * 2.0f,
                                                h - ins * 2.0f));
            } else {
                Gdiplus::GraphicsState st = g.Save();
                g.SetClip(&clip, Gdiplus::CombineModeIntersect);
                g.DrawImage(bmp, Gdiplus::RectF(x, y, w, h));
                g.Restore(st);
            }
            Gdiplus::Pen rim(dark ? Gdiplus::Color(36, 255, 255, 255)
                                  : Gdiplus::Color(28, 15, 23, 42),
                             1.0f);
            Gdiplus::GraphicsPath rp;
            AddRoundRectPath(rp, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, (float)rad);
            g.DrawPath(&rim, &rp);
            return;
        }
    }
    COLORREF bbg, bbr, bfg;
    BrandLook(fallback_ch, bbg, bbr, bfg);
    theme::FillRoundRectPx(m, badge, rad, bbg, 255);
    theme::StrokeRoundRectPx(m, badge, rad, bbr, 150, 1.0f);
    wchar_t ch[2]{fallback_ch, 0};
    Txt(m, badge, ch, side >= ls(32) ? theme::TypeSize::Head : theme::TypeSize::Body, true, bfg,
        1, 1);
}

void DrawFrostedSeg(HDC m, const RECT& box, int cells, int sel, int id_base,
                    const wchar_t* const* names) {
    if (cells <= 0 || box.right <= box.left || box.bottom <= box.top) return;
    const bool dark = theme::UiIsDark();
    FillRr(m, box, 9, dark ? RGB(0x0E, 0x12, 0x1B) : theme::kSInset);
    StrokeRr(m, box, 9, dark ? RGB(0x23, 0x29, 0x38) : theme::kSCardBorder, 180, 1.0f);
    const int bw = (box.right - box.left - LS(4)) / cells;
    for (int i = 0; i < cells; ++i) {
        RECT cell{box.left + LS(2) + i * bw, box.top + LS(2),
                  box.left + LS(2) + (i + 1) * bw, box.bottom - LS(2)};
        if (i == cells - 1) cell.right = box.right - LS(2);
        const bool on = i == sel;
        const bool hov = Hot(id_base + i);
        if (on) {
            theme::EnsureGdiplus();
            Gdiplus::Graphics g(m);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            const float x = (float)cell.left, y = (float)cell.top;
            const float w = (float)(cell.right - cell.left), h = (float)(cell.bottom - cell.top);
            Gdiplus::GraphicsPath p;
            AddRoundRectPath(p, x, y, w, h, (float)LS(7));
            Gdiplus::LinearGradientBrush br(
                Gdiplus::PointF(x, y), Gdiplus::PointF(x, y + h),
                dark ? Gdiplus::Color(255, 44, 52, 68) : Gdiplus::Color(255, 255, 255, 255),
                dark ? Gdiplus::Color(255, 31, 37, 50) : Gdiplus::Color(255, 245, 248, 253));
            g.FillPath(&br, &p);
            Gdiplus::Pen rim(dark ? Gdiplus::Color(44, 255, 255, 255)
                                  : Gdiplus::Color(32, 15, 23, 42),
                             1.0f);
            Gdiplus::GraphicsPath rp;
            AddRoundRectPath(rp, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, (float)LS(7));
            g.DrawPath(&rim, &rp);
        } else if (hov) {
            FillRr(m, cell, 7, dark ? RGB(0x1B, 0x20, 0x2E) : theme::kSSurfHigh);
        }
        Txt(m, cell, names[i], theme::TypeSize::Cap, on,
            on ? theme::kSOnSurf : theme::kSOnSurfVar, 1, 1);
        AddHit(cell, id_base + i);
    }
}

} // namespace qb