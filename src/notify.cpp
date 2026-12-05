// notify.cpp — Win11 Toast 通知 + QuotaBar 独立置顶轻弹窗 + 逐窗口重置/耗尽恢复判定。
// C++/WinRT 头文件只在本翻译单元展开，避免污染其他模块；
// 全部 Toast 失败路径静默返回 false，行为兜底由 App 层的托盘气球承担。
#include "notify.hpp"
#include "log.hpp"
#include "providers.hpp"
#include "theme.hpp"
#include "ui_icons.hpp"
#include "util.hpp"
#include <shobjidl.h>
#include <propsys.h>
#include <shlobj.h>
#include <algorithm>
#include <cstdio>
#include <string>

// C++/WinRT：/W4 下个别模板可能产生告警，局部关闭（内部实现，不外泄）
#pragma warning(push)
#pragma warning(disable : 4100 4127 4244 4456 4458 4702 5054)
#include <winrt/base.h>
#include <winrt/Windows.Data.Xml.Dom.h>
#include <winrt/Windows.UI.Notifications.h>
#pragma warning(pop)

#pragma comment(lib, "windowsapp.lib") // RoGetActivationFactory / WindowsCreateString
#pragma comment(lib, "shell32.lib")    // SetCurrentProcessExplicitAppUserModelID

namespace qb {
namespace notify {

namespace {

// System.AppUserModel.ID 的 PROPERTYKEY（fmtid 9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3, pid 5；
// 手写常量避免引入 propsys.lib）
constexpr PROPERTYKEY kPkeyAppUserModelId = {
    {0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};

// Toast XML 文本转义（<>&'"；标题/别名可能含用户输入字符）
std::wstring XmlEscape(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) {
        switch (ch) {
            case L'<': out += L"&lt;"; break;
            case L'>': out += L"&gt;"; break;
            case L'&': out += L"&amp;"; break;
            case L'\'': out += L"&apos;"; break;
            case L'"': out += L"&quot;"; break;
            default: out += ch;
        }
    }
    return out;
}

std::wstring ShortcutPath() {
    PWSTR programs = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &programs))) return {};
    std::wstring path = std::wstring(programs) + L"\\QuotaBar.lnk";
    CoTaskMemFree(programs);
    return path;
}

// 校验既有捷径的目标路径与 AUMID 是否均与当前进程一致（exe 迁移目录时能自动更新）
bool ShortcutMatchesCurrentExe(const std::wstring& lnk, const wchar_t* cur_exe) {
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(ShellLink), nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&sl)))) {
        return false;
    }
    bool match = false;
    do {
        IPersistFile* pf = nullptr;
        if (FAILED(sl->QueryInterface(IID_PPV_ARGS(&pf)))) break;
        HRESULT hr = pf->Load(lnk.c_str(), STGM_READ);
        pf->Release();
        if (FAILED(hr)) break;

        wchar_t target[MAX_PATH + 2]{};
        if (FAILED(sl->GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH))) break;
        if (_wcsicmp(target, cur_exe) != 0) break;

        IPropertyStore* ps = nullptr;
        if (FAILED(sl->QueryInterface(IID_PPV_ARGS(&ps)))) break;
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(ps->GetValue(kPkeyAppUserModelId, &v))) {
            if (v.vt == VT_LPWSTR && v.pwszVal && wcscmp(v.pwszVal, kAumid) == 0) {
                match = true;
            }
            CoTaskMemFree(v.vt == VT_LPWSTR ? v.pwszVal : nullptr);
        }
        ps->Release();
    } while (false);
    sl->Release();
    return match;
}

// 通知文本用的窗口简名：区分 Antigravity 双池，去掉尾字「余」让语句更自然
std::wstring WindowNotifyLabel(const QuotaWindow& w) {
    if (w.stable_key == "ag_5h") return L"Gemini 5h";
    if (w.stable_key == "ag_week") return L"Gemini 7d";
    if (w.stable_key == "ag_3p_5h") return L"Claude/GPT 5h";
    if (w.stable_key == "ag_3p_week") return L"Claude/GPT 7d";
    std::string lb = w.label;
    // 去掉 UTF-8 尾字 "余" (\xE4\xBD\x99)
    const char kYu[] = "\xE4\xBD\x99";
    if (lb.size() >= 3 && lb.compare(lb.size() - 3, 3, kYu) == 0) {
        lb.resize(lb.size() - 3);
    }
    if (lb == "月") return L"月度";
    if (lb.empty()) return L"周期";
    return Utf8ToWide(lb);
}

// 窗口所属配额池（用于判断同池是否存在另一窗口仍处于 0% 耗尽态）：
// Antigravity 的 Gemini 与 Claude/GPT 互相独立；其他平台所有窗口同属该账户单池。
int WindowPoolId(const QuotaWindow& w, AccountType type) {
    if (type == AccountType::Antigravity) {
        if (w.stable_key == "ag_5h" || w.stable_key == "ag_week") return 1;
        if (w.stable_key == "ag_3p_5h" || w.stable_key == "ag_3p_week") return 2;
        return -1; // 未映射独立池
    }
    return 0;
}

int EffectiveResetLowPct(const AccountConfig& acc, const NotifyConfig& ncfg) {
    const int global_pct = std::min(std::max(ncfg.kimi_threshold_pct, 1), 99);
    if (ProviderAlertCapable(acc.type) && acc.alert_pct >= 5 && acc.alert_pct <= 95) {
        return acc.alert_pct;
    }
    return global_pct;
}

COLORREF BlendRgb(COLORREF top, COLORREF base, int alpha) {
    int inv = 255 - alpha;
    return RGB((GetRValue(top) * alpha + GetRValue(base) * inv) / 255,
               (GetGValue(top) * alpha + GetGValue(base) * inv) / 255,
               (GetBValue(top) * alpha + GetBValue(base) * inv) / 255);
}

} // namespace

// ---------- Toast XML 构建与发送 ----------

std::wstring BuildToastXml(const std::wstring& title, const std::wstring& body,
                           ToastStyle style) {
    std::wstring xml;
    if (style == ToastStyle::Reminder) {
        xml = L"<toast scenario=\"reminder\" activationType=\"system\">";
    } else if (style == ToastStyle::Standard) {
        xml = L"<toast activationType=\"system\" duration=\"long\">";
    } else {
        xml = L"<toast activationType=\"system\">";
    }
    xml += L"<visual><binding template=\"ToastGeneric\">";
    xml += L"<text>" + XmlEscape(title) + L"</text>";
    if (!body.empty()) xml += L"<text>" + XmlEscape(body) + L"</text>";
    xml += L"</binding></visual>";
    if (style == ToastStyle::Reminder) {
        xml += L"<actions><action content=\"继续工作\" activationType=\"system\" "
               L"arguments=\"dismiss\"/></actions>";
        xml += L"<audio src=\"ms-winsoundevent:Notification.Reminder\"/>";
    } else if (style == ToastStyle::Standard) {
        xml += L"<audio src=\"ms-winsoundevent:Notification.Default\"/>";
    } else {
        xml += L"<audio silent=\"true\"/>";
    }
    xml += L"</toast>";
    return xml;
}

bool EnsureToastShortcut() {
    static bool s_aumid_bound = false;
    if (!s_aumid_bound) {
        SetCurrentProcessExplicitAppUserModelID(kAumid);
        s_aumid_bound = true;
    }
    const std::wstring lnk = ShortcutPath();
    if (lnk.empty()) return false;

    wchar_t exe[MAX_PATH + 2]{};
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return false;

    const bool existed = GetFileAttributesW(lnk.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (existed && ShortcutMatchesCurrentExe(lnk, exe)) return true;

    IShellLinkW* sl = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(ShellLink), nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&sl));
    if (FAILED(hr)) return false;
    bool ok = false;
    do {
        if (FAILED(sl->SetPath(exe))) break;
        sl->SetIconLocation(exe, 0);
        IPropertyStore* ps = nullptr;
        if (FAILED(sl->QueryInterface(IID_PPV_ARGS(&ps)))) break;
        PROPVARIANT v;
        PropVariantInit(&v);
        v.vt = VT_LPWSTR;
        v.pwszVal = const_cast<PWSTR>(kAumid);
        HRESULT hr2 = ps->SetValue(kPkeyAppUserModelId, v);
        if (SUCCEEDED(hr2)) hr2 = ps->Commit();
        ps->Release();
        if (FAILED(hr2)) break;
        IPersistFile* pf = nullptr;
        if (FAILED(sl->QueryInterface(IID_PPV_ARGS(&pf)))) break;
        hr2 = pf->Save(lnk.c_str(), TRUE);
        pf->Release();
        if (FAILED(hr2)) break;
        ok = true;
    } while (false);
    sl->Release();
    if (ok) {
        Log::Write(LogLevel::Info, "notify",
                   existed ? "已更新 Toast AUMID 捷径路径" : "已创建 Toast AUMID 捷径");
    }
    return ok;
}

bool ShowToast(const wchar_t* aumid, const std::wstring& title, const std::wstring& body,
               ToastStyle style) {
    try {
        using namespace winrt;
        using namespace Windows::Data::Xml::Dom;
        using namespace Windows::UI::Notifications;
        auto notifier = ToastNotificationManager::CreateToastNotifier(winrt::hstring(aumid));
        const auto setting = notifier.Setting();
        if (setting != NotificationSetting::Enabled) {
            Log::WriteF(LogLevel::Info, "notify",
                        "系统 Toast 当前未启用 setting=%d（回落气球）", (int)setting);
            return false;
        }
        const std::wstring xml = BuildToastXml(title, body, style);
        XmlDocument doc;
        doc.LoadXml(winrt::hstring(xml));
        ToastNotification toast(doc);
        notifier.Show(toast);
        Log::WriteF(LogLevel::Info, "notify", "已发送 Win11 Toast style=%d", (int)style);
        return true;
    } catch (const winrt::hresult_error& e) {
        Log::WriteF(LogLevel::Info, "notify", "toast 失败 hresult=0x%08X（回落气球）",
                    (unsigned long)e.code());
        return false;
    } catch (...) {
        return false;
    }
}

// ---------- 逐窗口重置 / 耗尽恢复检测 ----------

ResetNotifyEvent EvaluateQuotaReset(AccountNotifyTrack& tr, const AccountConfig& acc,
                                    const ProviderSnapshot& snap, const NotifyConfig& ncfg) {
    ResetNotifyEvent ev;
    const int low_thr = EffectiveResetLowPct(acc, ncfg);
    const int trig = std::min(std::max(ncfg.reset_trigger, 0), 2);

    struct RecWin {
        std::wstring label;
        int pct = 0;
        bool was_exhausted = false;
        int pool = 0;
    };
    std::vector<RecWin> recovered;

    for (const auto& w : snap.windows) {
        if (w.availability != Availability::Known || w.remaining_percent < 0) continue;
        const std::string key = !w.stable_key.empty() ? w.stable_key : w.label;
        WindowResetTrack* wt = nullptr;
        for (auto& existing : tr.windows) {
            if (existing.stable_key == key) {
                wt = &existing;
                break;
            }
        }
        const int64_t cur_reset = w.has_reset ? w.reset_at_utc : 0;
        if (!wt) {
            WindowResetTrack nw;
            nw.stable_key = key;
            nw.last_pct = w.remaining_percent;
            nw.last_tiny_positive = w.tiny_positive;
            nw.last_has_reset = w.has_reset;
            nw.last_reset_utc = cur_reset;
            tr.windows.push_back(std::move(nw));
            continue; // 首次观测只建立基线，不误报
        }

        const bool was_exhausted = (wt->last_pct == 0 && !wt->last_tiny_positive);
        const bool was_low = (wt->last_pct >= 0 && wt->last_pct <= low_thr);
        const bool was_consumed = (wt->last_pct >= 0 && wt->last_pct < 100);
        const bool pct_increased = (w.remaining_percent > wt->last_pct);

        // 三种合法重置信号：
        // 1) 此前耗尽(0%)，现在剩余% > 0（即使服务端未返回或未推进 reset_at）
        // 2) reset_at_utc 推进超过 60s 抖动容差，且剩余%较此前回升
        // 3) 此前有 reset_at_utc，现重置时间消失且回满（Antigravity 未动过的满额桶无 resetTime）
        const bool recovered_from_zero = was_exhausted && w.remaining_percent > 0;
        const bool reset_time_advanced =
            wt->last_has_reset && w.has_reset && (cur_reset > wt->last_reset_utc + 60);
        const bool reset_time_cleared =
            wt->last_has_reset && !w.has_reset && w.remaining_percent >= 95;

        const bool is_reset = recovered_from_zero ||
                              (was_consumed && pct_increased &&
                               (reset_time_advanced || reset_time_cleared));

        if (is_reset) {
            bool match_scope = false;
            if (trig == 0) match_scope = true;                       // 全部已消耗窗口重置
            else if (trig == 1) match_scope = was_exhausted || was_low; // 低额或耗尽
            else match_scope = was_exhausted;                        // 仅耗尽(0%)恢复

            if (match_scope) {
                recovered.push_back(
                    {WindowNotifyLabel(w), (int)w.remaining_percent, was_exhausted,
                     WindowPoolId(w, acc.type)});
            }
        }

        wt->last_pct = w.remaining_percent;
        wt->last_tiny_positive = w.tiny_positive;
        wt->last_has_reset = w.has_reset;
        wt->last_reset_utc = cur_reset;
    }

    if (recovered.empty()) return ev;

    bool any_exhausted = false;
    for (const auto& r : recovered) {
        if (r.was_exhausted) any_exhausted = true;
    }

    // 检查同池是否有其他窗口仍处于 0% 耗尽态（例如 5h 重置但 7d 仍为 0% → 不误报「可继续工作」）
    std::vector<std::wstring> blocked_labels;
    for (const auto& w : snap.windows) {
        if (w.availability != Availability::Known) continue;
        if (w.remaining_percent != 0 || w.tiny_positive) continue;
        const int wpool = WindowPoolId(w, acc.type);
        if (wpool < 0) continue;
        bool same_pool = false;
        for (const auto& r : recovered) {
            if (r.pool == wpool) {
                same_pool = true;
                break;
            }
        }
        if (same_pool) {
            std::wstring bl = WindowNotifyLabel(w);
            if (std::find(blocked_labels.begin(), blocked_labels.end(), bl) ==
                blocked_labels.end()) {
                blocked_labels.push_back(std::move(bl));
            }
        }
    }

    const std::wstring name =
        Utf8ToWide(acc.alias.empty() ? ProviderDefaultAlias(acc.type) : acc.alias);

    ev.triggered = true;
    ev.from_exhausted = any_exhausted;
    ev.still_blocked = !blocked_labels.empty();

    // 拼接窗口清单
    std::wstring win_summary;
    if (recovered.size() == 1) {
        win_summary = recovered[0].label;
    } else {
        for (size_t i = 0; i < recovered.size(); ++i) {
            if (i) win_summary += L"、";
            win_summary += recovered[i].label + L" " + std::to_wstring(recovered[i].pct) + L"%";
        }
    }

    if (any_exhausted && !ev.still_blocked) {
        ev.style = ToastStyle::Reminder;
        ev.title = L"QuotaBar · 额度已恢复，可以继续工作了";
        if (recovered.size() == 1) {
            wchar_t buf[256];
            swprintf_s(buf, L"%s（%s）已从耗尽恢复至 %d%%，现在可以继续使用了",
                       name.c_str(), recovered[0].label.c_str(), recovered[0].pct);
            ev.body = buf;
        } else {
            ev.body = name + L"（" + win_summary + L"）已从耗尽恢复，现在可以继续使用了";
        }
    } else if (ev.still_blocked) {
        ev.style = ToastStyle::Standard;
        ev.title = L"QuotaBar · 额度窗口已重置";
        std::wstring bstr;
        for (size_t i = 0; i < blocked_labels.size(); ++i) {
            if (i) bstr += L"、";
            bstr += blocked_labels[i];
        }
        if (recovered.size() == 1) {
            wchar_t buf[256];
            swprintf_s(buf, L"%s（%s）已重置至 %d%%，但 %s 额度仍已耗尽",
                       name.c_str(), recovered[0].label.c_str(), recovered[0].pct, bstr.c_str());
            ev.body = buf;
        } else {
            ev.body = name + L"（" + win_summary + L"）已重置，但 " + bstr + L" 额度仍已耗尽";
        }
    } else {
        ev.style = ToastStyle::Standard;
        ev.title = L"QuotaBar · 额度已重置";
        if (recovered.size() == 1) {
            wchar_t buf[256];
            swprintf_s(buf, L"%s（%s）已重置，当前剩余 %d%%",
                       name.c_str(), recovered[0].label.c_str(), recovered[0].pct);
            ev.body = buf;
        } else {
            ev.body = name + L"（" + win_summary + L"）已重置";
        }
    }
    return ev;
}

// ---------- QuotaBar 独立置顶轻弹窗（ResetPopupWnd） ----------

namespace {
constexpr wchar_t kPopupClass[] = L"QuotaBarResetPopupWnd";
constexpr UINT_PTR kPopupAutoHideTimer = 1;
constexpr UINT kPopupAutoHideMs = 12000;
constexpr int kPopupWDip = 356;
constexpr int kPopupHDip = 148;
constexpr int kAihotPopupWDip = 372;
constexpr int kAihotPopupHDip = 212;
constexpr int kPopupMarginDip = 16;

std::wstring PopupLine(std::wstring_view text) {
    auto line = TrimW(text);
    std::replace_if(line.begin(), line.end(), [](wchar_t ch) {
        return ch == L'\r' || ch == L'\n' || ch == L'\t';
    }, L' ');
    return line;
}
} // namespace

AihotPopupText BuildAihotPopupText(std::wstring_view title, std::wstring_view body) {
    constexpr std::wstring_view suffix = L" · AIHOT 重置预告";
    if (title.ends_with(suffix)) title.remove_suffix(suffix.size());
    AihotPopupText result;
    result.heading = PopupLine(title);
    const auto label_end = body.find(L'\n');
    const auto time_end = label_end == std::wstring_view::npos ? label_end : body.find(L'\n', label_end + 1);
    if (time_end == std::wstring_view::npos) {
        result.time = PopupLine(body);
        return result;
    }

    const auto event = PopupLine(body.substr(0, label_end));
    if (!event.empty()) result.heading += L" " + event;
    result.time = PopupLine(body.substr(label_end + 1, time_end - label_end - 1));
    result.time_label = L"北京时间";
    for (std::wstring_view label : {L"预告时间", L"时间推算", L"AIHOT 估计"}) {
        if (result.time.starts_with(label)) {
            result.time_label = std::wstring(label) + L" · 北京时间";
            result.time = TrimW(std::wstring_view(result.time).substr(label.size()));
            break;
        }
    }
    constexpr std::wstring_view zone = L"北京时间";
    if (result.time.starts_with(zone)) result.time = TrimW(std::wstring_view(result.time).substr(zone.size()));
    if (result.time.empty()) result.time = L"待公布";

    result.scope = PopupLine(body.substr(time_end + 1));
    constexpr std::wstring_view scope_label = L"适用范围";
    if (result.scope.starts_with(scope_label)) {
        result.scope = TrimW(std::wstring_view(result.scope).substr(scope_label.size()));
        if (!result.scope.empty() && (result.scope.front() == L'：' || result.scope.front() == L':')) {
            result.scope = TrimW(std::wstring_view(result.scope).substr(1));
        }
    }
    if (result.scope.empty()) result.scope = L"待公布";
    return result;
}

ResetPopupWnd::~ResetPopupWnd() { Shutdown(); }

bool ResetPopupWnd::Init(HINSTANCE hinst, std::function<void()> on_open_detail,
                         std::function<void()> on_confirm) {
    inst_ = hinst;
    on_open_detail_ = std::move(on_open_detail);
    on_confirm_ = std::move(on_confirm);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kPopupClass;
    RegisterClassExW(&wc);
    return true;
}

void ResetPopupWnd::Shutdown() {
    if (hwnd_) {
        KillTimer(hwnd_, kPopupAutoHideTimer);
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void ResetPopupWnd::EnsureWindow() {
    if (hwnd_) return;
    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kPopupClass, on_confirm_ ? L"QuotaBar AIHOT 重置预告" : L"QuotaBar 额度提醒", WS_POPUP,
        0, 0, 10, 10, nullptr, nullptr, inst_, this);
    if (!hwnd_) return;
    UINT d = GetDpiForWindow(hwnd_);
    dpi_ = d ? (int)d : 96;
    theme::ApplyWindowChrome(hwnd_);
}

void ResetPopupWnd::PositionBottomRight() {
    if (!hwnd_) return;
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    UINT d = GetDpiForWindow(hwnd_);
    dpi_ = d ? (int)d : 96;
    const int w = LS(WidthDip());
    const int h = LS(HeightDip());
    const int m = LS(kPopupMarginDip);
    const int x = wa.right - w - m;
    const int y = std::max((int)wa.top, (int)wa.bottom - h - m - LS(bottom_inset_dip_));
    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
}

void ResetPopupWnd::Show(const std::wstring& title, const std::wstring& body,
                         bool urgent, bool persistent) {
    EnsureWindow();
    if (!hwnd_) return;
    title_ = title;
    body_ = body;
    if (on_confirm_) aihot_text_ = BuildAihotPopupText(title_, body_);
    urgent_ = urgent;
    persistent_ = persistent || on_confirm_;
    hover_ = kHitNone;
    pressed_ = kHitNone;
    hovering_wnd_ = false;
    PositionBottomRight();
    theme::ApplyWindowChrome(hwnd_);
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    InvalidateRect(hwnd_, nullptr, FALSE);
    UpdateWindow(hwnd_);
    MessageBeep(MB_ICONASTERISK);
    KillTimer(hwnd_, kPopupAutoHideTimer);
    if (!persistent_) {
        SetTimer(hwnd_, kPopupAutoHideTimer, kPopupAutoHideMs, nullptr);
    }
    Log::WriteF(LogLevel::Info, "notify", "已弹出独立提醒窗 urgent=%d persistent=%d",
                urgent ? 1 : 0, persistent ? 1 : 0);
}

void ResetPopupWnd::Hide() {
    if (!hwnd_) return;
    KillTimer(hwnd_, kPopupAutoHideTimer);
    pressed_ = kHitNone;
    if (GetCapture() == hwnd_) ReleaseCapture();
    ShowWindow(hwnd_, SW_HIDE);
}

void ResetPopupWnd::ApplyTheme() {
    if (!hwnd_) return;
    theme::ApplyWindowChrome(hwnd_);
    if (IsWindowVisible(hwnd_)) InvalidateRect(hwnd_, nullptr, FALSE);
}

bool ResetPopupWnd::IsVisible() const {
    return hwnd_ && IsWindowVisible(hwnd_);
}

int ResetPopupWnd::HeightDip() const {
    return on_confirm_ ? kAihotPopupHDip : kPopupHDip;
}

int ResetPopupWnd::WidthDip() const {
    return on_confirm_ ? kAihotPopupWDip : kPopupWDip;
}

void ResetPopupWnd::SetBottomInsetDip(int inset) {
    if (bottom_inset_dip_ == inset) return;
    bottom_inset_dip_ = inset;
    if (IsVisible()) PositionBottomRight();
}

void ResetPopupWnd::SetPendingCount(size_t count) {
    if (pending_count_ == count) return;
    pending_count_ = count;
    if (IsVisible()) InvalidateRect(hwnd_, nullptr, FALSE);
}

void ResetPopupWnd::ComputeButtons(RECT& rc_close, RECT& rc_detail, RECT& rc_primary) const {
    const int w = LS(WidthDip());
    const int h = LS(HeightDip());
    if (on_confirm_) {
        const int y = h - LS(42);
        rc_primary = RECT{w - LS(94), y, w - LS(16), h - LS(12)};
        rc_detail = RECT{LS(12), y, LS(112), h - LS(12)};
        return;
    }
    rc_close = RECT{w - LS(36), LS(10), w - LS(10), LS(36)};
    const int btn_b = h - LS(14);
    const int btn_t = btn_b - LS(32);
    rc_primary = RECT{w - LS(16) - LS(96), btn_t, w - LS(16), btn_b};
    rc_detail = RECT{rc_primary.left - LS(8) - LS(86), btn_t, rc_primary.left - LS(8), btn_b};
}

int ResetPopupWnd::HitTest(POINT pt) const {
    RECT rc_close{}, rc_detail{}, rc_primary{};
    ComputeButtons(rc_close, rc_detail, rc_primary);
    if (PtInRect(&rc_primary, pt)) return kHitPrimary;
    if (PtInRect(&rc_detail, pt)) return kHitDetail;
    if (PtInRect(&rc_close, pt)) return kHitClose;
    return kHitNone;
}

void ResetPopupWnd::Paint(HDC hdc) {
    RECT cr{};
    GetClientRect(hwnd_, &cr);
    const int w = cr.right - cr.left;
    const int h = cr.bottom - cr.top;
    if (w <= 0 || h <= 0) return;

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ old = SelectObject(mem, bmp);
    if (on_confirm_) PaintAihotReminder(mem, cr);
    else PaintQuotaReminder(mem, cr);
    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

void ResetPopupWnd::PaintQuotaReminder(HDC mem, const RECT& cr) {
    const int w = cr.right;
    const int h = cr.bottom;

    // 背景与边框
    SetDCBrushColor(mem, theme::kSSurf);
    FillRect(mem, &cr, (HBRUSH)GetStockObject(DC_BRUSH));
    const COLORREF accent = urgent_ ? theme::kSSecondary : theme::kSPrimary;
    const COLORREF accent_cont = urgent_ ? theme::kSSecCont : theme::kSPrimCont;
    theme::StrokeRoundRectPx(mem, RECT{0, 0, w - 1, h - 1}, LS(8),
                             BlendRgb(accent, theme::kSCardBorder, 120), 230, 1.0f);

    // 左侧语义强调竖条
    theme::FillRoundRectPx(mem, RECT{LS(12), LS(16), LS(16), h - LS(16)}, LS(2), accent, 255);

    RECT rc_close{}, rc_detail{}, rc_primary{};
    ComputeButtons(rc_close, rc_detail, rc_primary);

    // 状态圆点 + 标题
    theme::FillEllipsePx(mem, (float)LS(30), (float)LS(25), (float)LS(8), accent, 255);
    {
        theme::TextStyle ts;
        ts.px = (float)LS(14);
        ts.bold = true;
        ts.color = theme::kSOnSurf;
        ts.valign = 1;
        theme::DrawTextPx(mem, RECT{LS(42), LS(13), rc_close.left - LS(6), LS(37)},
                          title_.c_str(), ts);
    }

    // 右上角关闭 ×
    {
        if (hover_ == kHitClose || pressed_ == kHitClose) {
            theme::FillRoundRectPx(mem, rc_close, LS(6),
                                   pressed_ == kHitClose ? theme::kSSurfHigh2 : theme::kSSurfHigh,
                                   255);
        }
        theme::TextStyle ts;
        ts.px = (float)LS(14);
        ts.color = hover_ == kHitClose ? theme::kSOnSurf : theme::kSOnSurfVar;
        ts.align = 1;
        ts.valign = 1;
        theme::DrawTextPx(mem, rc_close, L"×", ts);
    }

    // 正文（支持 2 行自动换行，框高充足防 GDI+ LineLimit 吞行）
    {
        theme::TextStyle ts;
        ts.px = (float)LS(12);
        ts.color = theme::kSOnSurfVar;
        ts.wrap = true;
        ts.ellipsis = false;
        theme::DrawTextPx(mem, RECT{LS(28), LS(44), w - LS(18), rc_primary.top - LS(8)},
                          body_.c_str(), ts);
    }

    // 左下角轻标签（常驻/自动收起提示）
    {
        theme::TextStyle ts;
        ts.px = (float)LS(10);
        ts.color = theme::kSOutline;
        ts.valign = 1;
        theme::DrawTextPx(mem, RECT{LS(28), rc_primary.top, rc_detail.left - LS(8),
                                    rc_primary.bottom},
                          persistent_ ? L"耗尽恢复 · 常驻提醒" : L"额度周期重置提醒", ts);
    }

    // 「查看详情」次按钮
    {
        const bool hov = hover_ == kHitDetail, dwn = pressed_ == kHitDetail;
        const COLORREF bg = dwn ? theme::kSSurfHigh2
                                : (hov ? theme::kSSurfHigh : theme::kSSurfLow);
        theme::FillRoundRectPx(mem, rc_detail, LS(7), bg, 255);
        theme::StrokeRoundRectPx(mem, rc_detail, LS(7), theme::kSCardBorder, 220, 1.0f);
        theme::TextStyle ts;
        ts.px = (float)LS(12);
        ts.color = theme::kSOnSurf;
        ts.align = 1;
        ts.valign = 1;
        theme::DrawTextPx(mem, rc_detail, L"查看详情", ts);
    }

    // 「继续工作」/「知道了」主按钮
    {
        const bool hov = hover_ == kHitPrimary, dwn = pressed_ == kHitPrimary;
        const COLORREF bg = dwn ? BlendRgb(RGB(0, 0, 0), accent_cont, 45)
                                : (hov ? BlendRgb(RGB(255, 255, 255), accent_cont, 35)
                                       : accent_cont);
        theme::FillRoundRectPx(mem, rc_primary, LS(7), bg, 255);
        theme::TextStyle ts;
        ts.px = (float)LS(12);
        ts.bold = true;
        ts.color = theme::kSOnPrimCont;
        ts.align = 1;
        ts.valign = 1;
        theme::DrawTextPx(mem, rc_primary, urgent_ ? L"继续工作" : L"知道了", ts);
    }
}

void ResetPopupWnd::PaintAihotReminder(HDC dc, const RECT& cr) {
    using theme::TypeSize;
    const bool dark = theme::UiIsDark();
    const COLORREF accent = dark ? RGB(197, 184, 255) : RGB(83, 64, 155);
    const COLORREF confirmation = dark ? RGB(181, 165, 245) : RGB(91, 71, 163);
    const COLORREF on_confirmation = dark ? RGB(26, 19, 47) : RGB(255, 255, 255);
    const int left = LS(16);
    const int right = cr.right - LS(16);
    auto text = [&](const RECT& rc, const wchar_t* label, TypeSize size, COLORREF color,
                    bool bold = false, int alignment = 0) {
        theme::TextStyle style;
        style.px = theme::TypeSizeDip(size) * dpi_ / 96.0f;
        style.color = color;
        style.bold = bold;
        style.align = alignment;
        style.valign = 1;
        theme::DrawTextPx(dc, rc, label, style);
    };

    SetDCBrushColor(dc, theme::kSSurf);
    FillRect(dc, &cr, (HBRUSH)GetStockObject(DC_BRUSH));
    theme::StrokeRoundRectPx(dc, RECT{0, 0, cr.right - 1, cr.bottom - 1}, LS(12),
                             theme::kSCardBorder, 240, 1.0f);

    DrawLogo(dc, RECT{left, LS(14), left + LS(20), LS(34)});
    text(RECT{left + LS(28), LS(12), right - LS(102), LS(36)}, L"AIHOT 重置预告",
         TypeSize::Cap, theme::kSOnSurfVar, true);
    if (pending_count_ > 1) {
        const auto count = std::to_wstring(pending_count_) + L" 条待确认";
        text(RECT{right - LS(96), LS(12), right, LS(36)}, count.c_str(),
             TypeSize::Cap, theme::kSOnSurfVar, false, 2);
    }
    text(RECT{left, LS(40), right, LS(68)}, aihot_text_.heading.c_str(), TypeSize::Num,
         theme::kSOnSurf, true);

    if (!aihot_text_.time_label.empty()) {
        const RECT schedule{left, LS(75), right, LS(129)};
        theme::FillRoundRectPx(dc, schedule, LS(9), BlendRgb(accent, theme::kSSurf, 24), 255);
        const int inner_left = left + LS(12);
        const int inner_right = right - LS(12);
        text(RECT{inner_left, LS(80), inner_right, LS(98)}, aihot_text_.time_label.c_str(),
             TypeSize::Cap, theme::kSOnSurfVar);
        text(RECT{inner_left, LS(98), inner_right, LS(125)}, aihot_text_.time.c_str(),
             TypeSize::Num, accent, true);
        text(RECT{left, LS(136), left + LS(64), LS(158)}, L"适用范围", TypeSize::Cap,
             theme::kSOnSurfVar);
        text(RECT{left + LS(64), LS(136), right, LS(158)}, aihot_text_.scope.c_str(),
             TypeSize::Body, theme::kSOnSurf);
    } else {
        theme::TextStyle style;
        style.px = theme::TypeSizeDip(TypeSize::Body) * dpi_ / 96.0f;
        style.color = theme::kSOnSurfVar;
        style.wrap = true;
        theme::DrawTextPx(dc, RECT{left, LS(76), right, LS(158)}, body_.c_str(), style);
    }

    RECT rc_close{}, rc_detail{}, rc_primary{};
    ComputeButtons(rc_close, rc_detail, rc_primary);
    const int rule_y = rc_primary.top - LS(6);
    RECT rule{left, rule_y, right, rule_y + 1};
    SetDCBrushColor(dc, theme::kSCardBorder);
    FillRect(dc, &rule, (HBRUSH)GetStockObject(DC_BRUSH));

    if (pressed_ == kHitDetail || hover_ == kHitDetail) {
        const COLORREF detail_bg = pressed_ == kHitDetail ? theme::kSSurfHigh2 : theme::kSSurfHigh;
        theme::FillRoundRectPx(dc, rc_detail, LS(7), detail_bg, 255);
    }
    rc_detail.left += LS(4);
    text(rc_detail, L"查看详情 →", TypeSize::Body, theme::kSOnSurfVar, true);

    COLORREF fill = confirmation;
    if (pressed_ == kHitPrimary) fill = BlendRgb(RGB(0, 0, 0), fill, 28);
    else if (hover_ == kHitPrimary) fill = BlendRgb(RGB(255, 255, 255), fill, 27);
    theme::FillRoundRectPx(dc, rc_primary, LS(7), fill, 255);
    text(rc_primary, L"确认", TypeSize::Body, on_confirmation, true, 1);
}

LRESULT CALLBACK ResetPopupWnd::WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    ResetPopupWnd* self = nullptr;
    if (m == WM_NCCREATE) {
        auto* cs = (CREATESTRUCTW*)l;
        self = (ResetPopupWnd*)cs->lpCreateParams;
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
        self->hwnd_ = h;
    } else {
        self = (ResetPopupWnd*)GetWindowLongPtrW(h, GWLP_USERDATA);
    }
    if (self) return self->HandleMsg(h, m, w, l);
    return DefWindowProcW(h, m, w, l);
}

LRESULT ResetPopupWnd::HandleMsg(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE; // 点击不抢前台应用焦点
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(h, &ps);
            Paint(dc);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_TIMER:
            if (w == kPopupAutoHideTimer) {
                if (!persistent_ && !hovering_wnd_) Hide();
            }
            return 0;
        case WM_CLOSE:
            if (on_confirm_) return 0;
            return DefWindowProcW(h, m, w, l);
        case WM_PRINTCLIENT:
            Paint(reinterpret_cast<HDC>(w));
            return 0;
        case WM_DPICHANGED:
            dpi_ = HIWORD(w) ? (int)HIWORD(w) : 96;
            PositionBottomRight();
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        case WM_MOUSEMOVE: {
            if (!tracked_) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, h, 0};
                TrackMouseEvent(&tme);
                tracked_ = true;
            }
            hovering_wnd_ = true;
            POINT pt{(int)(short)LOWORD(l), (int)(short)HIWORD(l)};
            int hit = HitTest(pt);
            if (hit != hover_) {
                hover_ = hit;
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            tracked_ = false;
            hovering_wnd_ = false;
            if (hover_ != kHitNone) {
                hover_ = kHitNone;
                InvalidateRect(h, nullptr, FALSE);
            }
            if (!persistent_ && IsWindowVisible(h)) {
                SetTimer(h, kPopupAutoHideTimer, 4000, nullptr); // 移出后宽限 4s 收起
            }
            return 0;
        case WM_LBUTTONDOWN: {
            POINT pt{(int)(short)LOWORD(l), (int)(short)HIWORD(l)};
            pressed_ = HitTest(pt);
            if (pressed_ != kHitNone) {
                SetCapture(h);
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            const int down = pressed_;
            if (GetCapture() == h) ReleaseCapture();
            POINT pt{(int)(short)LOWORD(l), (int)(short)HIWORD(l)};
            int hit = HitTest(pt);
            pressed_ = kHitNone;
            InvalidateRect(h, nullptr, FALSE);
            if (hit != kHitNone && (hit == down || (!on_confirm_ && down == kHitNone))) {
                if (hit == kHitPrimary || hit == kHitClose) {
                    Hide();
                    if (on_confirm_) on_confirm_();
                } else if (hit == kHitDetail) {
                    if (!on_confirm_) Hide();
                    if (on_open_detail_) on_open_detail_();
                }
            }
            return 0;
        }
        case WM_CAPTURECHANGED:
            if (pressed_ != kHitNone) {
                pressed_ = kHitNone;
                InvalidateRect(h, nullptr, FALSE);
            }
            return 0;
        case WM_NCDESTROY:
            hwnd_ = nullptr;
            return 0;
        default:
            return DefWindowProcW(h, m, w, l);
    }
}

} // namespace notify
} // namespace qb
