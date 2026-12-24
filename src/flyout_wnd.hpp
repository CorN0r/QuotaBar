// flyout_wnd.hpp — Layer 1「Quick Peek 战术快览浮层」原生 Win32 无边框浮窗。
// 锚定在任务栏嵌入条/托盘正上方弹出，失焦或 Esc 自动隐退，90% 日常查询与单行 Key 修复在此闭环。
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "flyout_layout.hpp"
#include "state.hpp"
#include "ui_layout.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace qb {

class App;

class FlyoutWnd {
public:
    bool Init(HINSTANCE hinst, HWND msg_wnd, App* app);
    void Shutdown();

    // 切换浮层显隐（带 260ms 失焦去抖：点击任务栏条/托盘关闭时不反弹重开）
    void Toggle(const RECT& anchor_rc);
    void ShowAt(const RECT& anchor_rc);
    void Hide();
    void Refresh();       // 数据或配置变更时实时重绘（仅可见时动作）
    void ApplyTheme();    // 系统/手动深浅主题切换后同步 DWM 边框与子控件
    void ShowEcho(int kind, const std::wstring& text); // 底栏回显（仅可见时更新）

    bool IsVisible() const;
    HWND hwnd() const { return hwnd_; }
    bool PreTranslateMessage(MSG* m);

    // 窗口过程内部入口
    LRESULT HandleMsg(HWND h, UINT m, WPARAM w, LPARAM l);

private:
    enum class BannerKind { None, AuthError, LocalAg, LocalCodex };
    struct BannerInfo {
        BannerKind kind = BannerKind::None;
        std::string account_id;
        std::wstring title;
    };

    int LS(int dip) const { return dip * dpi_ / 96; }
    float LSf(float dip) const { return dip * dpi_ / 96.0f; }
    void EnsureWindow();
    void SyncLayoutAndPos(bool reposition);
    void Paint(HDC hdc);
    void HandleAction(int id);
    BannerInfo ResolveBanner() const;
    void EnsureBannerEdit();
    void DestroyBannerEdit();
    void SubmitInlineKey();
    void SetInlineEcho(int kind, const std::wstring& text);
    void StartAnimTimer();
    void StopAnimTimer();
    void ReleaseBuffer();
    static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l);

    HINSTANCE inst_ = nullptr;
    HWND msg_wnd_ = nullptr;
    App* app_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND edit_key_ = nullptr;
    HFONT edit_font_ = nullptr;
    int edit_font_dpi_ = 0;

    int dpi_ = 96;
    RECT last_anchor_{};
    ui::FlyoutLayout layout_{};
    std::vector<DetailCard> cards_;
    std::vector<ui::HitW> hits_;
    int scroll_ = 0;
    int hover_ = -1;
    int pressed_ = -1;
    POINT cursor_pt_{-1000, -1000};
    bool tracked_ = false;
    bool anim_timer_on_ = false;
    int64_t anim_start_mono_ = 0;
    bool banner_edit_open_ = false;
    bool dismissed_ag_ = false;
    bool dismissed_codex_ = false;
    bool hiding_ = false;
    int64_t last_hide_mono_ = 0;

    // 浮层底栏轻量回显（独立于主窗口 g_echo）
    std::wstring echo_text_;
    int echo_kind_ = 0;
    int64_t echo_until_ = 0;

    // 双缓冲位图
    HDC mem_dc_ = nullptr;
    HBITMAP mem_bmp_ = nullptr;
    HGDIOBJ mem_old_ = nullptr;
    int buf_w_ = 0, buf_h_ = 0;
};

} // namespace qb
