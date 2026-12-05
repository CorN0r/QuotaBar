// notify.hpp — 提醒通道：Win11 原生 Toast 通知 + QuotaBar 独立置顶轻弹窗 + 逐窗口重置/耗尽恢复判定。
// Toast 走 C++/WinRT（Windows.UI.Notifications），免打包应用需一个带 AUMID 属性的
// 开始菜单捷径做应用标识——首用时自动创建并在 exe 路径变化时自动更新。
// 任何 Toast 失败（系统关闭通知/COM 错误）静默返回 false，由调用方回落托盘气球。
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "config.hpp"
#include "state.hpp"
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace qb {
namespace notify {

// 应用的 AUMID（与开始菜单捷径的 System.AppUserModel.ID 一致）
inline constexpr const wchar_t* kAumid = L"QuotaBar.QuotaBar";

// Toast 提醒样式档位
enum class ToastStyle {
    Silent,    // 静音（低额预警）
    Standard,  // 系统默认提示音 + 较长停留（普通额度重置）
    Reminder,  // Win11 常驻提醒（scenario="reminder" + 提醒音 + 「继续工作」按钮；耗尽恢复）
};

// 纯函数（selftest 覆盖）：组装 Toast XML（含 XML 转义与样式属性）
std::wstring BuildToastXml(const std::wstring& title, const std::wstring& body,
                           ToastStyle style);

// 确保带 AUMID 且指向当前 exe 的开始菜单捷径存在（幂等；路径漂移时自动修复）。
// 需在已初始化 COM 的线程调用。
bool EnsureToastShortcut();

// 发送一条 Win11 Toast。成功返回 true；通知关闭或任何 COM 失败 → false（由调用方回落气球）。
bool ShowToast(const wchar_t* aumid, const std::wstring& title, const std::wstring& body,
               ToastStyle style = ToastStyle::Silent);

// ---------- 逐窗口重置 / 耗尽恢复检测（纯逻辑，selftest 覆盖） ----------
struct WindowResetTrack {
    std::string stable_key;
    int32_t last_pct = -1;           // 上次已知剩余%（-1=未知）
    bool last_tiny_positive = false; // 0 < 剩余 < 1%（非真耗尽）
    bool last_has_reset = false;
    int64_t last_reset_utc = 0;      // 上次观测到的 reset_at_utc（UTC 秒）
};

struct AccountNotifyTrack {
    std::string id;
    bool below_fired = false;               // 低额阈值滞回：已提醒、未回升
    std::vector<WindowResetTrack> windows;  // 逐窗口跟踪（解决多窗口只盯 7d 忽略 5h 的问题）
};

struct ResetNotifyEvent {
    bool triggered = false;          // 是否命中当前触发范围并应提醒
    bool from_exhausted = false;     // 至少一个恢复窗口此前已耗尽（0%）
    bool still_blocked = false;      // 同池仍有另一窗口处于 0% 耗尽态（不误报「可继续工作」）
    ToastStyle style = ToastStyle::Standard;
    std::wstring title;
    std::wstring body;
};

// 按逐窗口状态评估本次成功快照是否发生额度重置/耗尽恢复，并原地更新跟踪状态。
// 跟踪恒续（即使 reset_reminder=false 或未命中触发范围），保证开关切换后不误报陈旧状态。
ResetNotifyEvent EvaluateQuotaReset(AccountNotifyTrack& tr, const AccountConfig& acc,
                                    const ProviderSnapshot& snap, const NotifyConfig& ncfg);

// 判定本次重置事件是否应走 QuotaBar 独立置顶轻弹窗（按 NotifyConfig::reset_popup_mode）：
//   0=系统通知  1=全部独立弹窗  2=仅耗尽恢复(未阻塞)走独立弹窗
inline bool ShouldUseFloatingPopup(int reset_popup_mode, const ResetNotifyEvent& ev) {
    if (reset_popup_mode == 1) return true;
    if (reset_popup_mode == 2) return ev.from_exhausted && !ev.still_blocked;
    return false;
}

struct AihotPopupText {
    std::wstring heading;
    std::wstring time_label;
    std::wstring time;
    std::wstring scope;
};

// 待确认记录沿用缓存中的标题和三行正文，显示时提取为各自的字段。
AihotPopupText BuildAihotPopupText(std::wstring_view title, std::wstring_view body);

// ---------- QuotaBar 原生置顶轻弹窗（右下角浮现、不抢焦点、不受 Windows 勿扰拦截） ----------
class ResetPopupWnd {
public:
    ResetPopupWnd() = default;
    ~ResetPopupWnd();

    bool Init(HINSTANCE hinst, std::function<void()> on_open_detail,
              std::function<void()> on_confirm = {});
    void Shutdown();
    // 展示提醒弹窗：persistent=true（耗尽恢复）常驻直到手动关闭；false=12 秒后自动收起（悬停暂停）
    void Show(const std::wstring& title, const std::wstring& body, bool urgent, bool persistent);
    void Hide();
    void ApplyTheme();
    bool IsVisible() const;
    int HeightDip() const;
    void SetBottomInsetDip(int inset);
    void SetPendingCount(size_t count);

private:
    enum { kHitNone = 0, kHitClose, kHitPrimary, kHitDetail };
    static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l);
    LRESULT HandleMsg(HWND h, UINT m, WPARAM w, LPARAM l);
    void EnsureWindow();
    void PositionBottomRight();
    void ComputeButtons(RECT& rc_close, RECT& rc_detail, RECT& rc_primary) const;
    int HitTest(POINT pt) const;
    void Paint(HDC hdc);
    void PaintQuotaReminder(HDC dc, const RECT& client);
    void PaintAihotReminder(HDC dc, const RECT& client);
    int WidthDip() const;
    int LS(int dip) const { return dip * dpi_ / 96; }

    HINSTANCE inst_ = nullptr;
    HWND hwnd_ = nullptr;
    std::function<void()> on_open_detail_;
    std::function<void()> on_confirm_;
    int dpi_ = 96;
    int bottom_inset_dip_ = 0;
    size_t pending_count_ = 0;
    std::wstring title_;
    std::wstring body_;
    AihotPopupText aihot_text_;
    bool urgent_ = false;
    bool persistent_ = false;
    int hover_ = kHitNone;
    int pressed_ = kHitNone;
    bool tracked_ = false;
    bool hovering_wnd_ = false;
};

} // namespace notify
} // namespace qb
