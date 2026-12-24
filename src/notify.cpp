// notify.cpp — Win11 Toast 通知 + QuotaBar 独立置顶轻弹窗 + 逐窗口重置/耗尽恢复判定。
// C++/WinRT 头文件只在本翻译单元展开，避免污染其他模块；
// 全部 Toast 失败路径静默返回 false，行为兜底由 App 层的托盘气球承担。
#include "notify.hpp"
#include "json.hpp"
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
#include <ctime>
#include <memory>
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
    if (w.stable_key == "or_budget") return L"预算限额";
    if (w.stable_key == "or_free_day") return L"免费日额";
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
    if (type == AccountType::OpenRouter) {
        if (w.stable_key == "or_budget") return 1;
        if (w.stable_key == "or_free_day") return 2;
        return -1;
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

// ---------- 逐窗口重置 / 耗尽恢复 & 低额预警检测 ----------

bool IsLongCycleWindow(const QuotaWindow& w) {
    if (w.period_kind == PeriodKind::Weekly || w.period_kind == PeriodKind::Monthly) return true;
    if (w.duration_seconds >= 3LL * 86400) return true;
    const std::string& k = w.stable_key;
    if (k == "kimi_weekly" || k == "codex_7d" || k == "glm_week" || k == "glm_month" ||
        k == "ag_week" || k == "ag_3p_week" || k == "or_budget") {
        return true;
    }
    if (k.find("week") != std::string::npos || k.find("7d") != std::string::npos ||
        k.find("month") != std::string::npos) {
        return true;
    }
    return false;
}

ResetNotifyEvent EvaluateQuotaReset(AccountNotifyTrack& tr, const AccountConfig& acc,
                                    const ProviderSnapshot& snap, const NotifyConfig& ncfg) {
    ResetNotifyEvent ev;
    const int low_thr = EffectiveResetLowPct(acc, ncfg);
    const int trig = std::min(std::max(ncfg.reset_trigger, 0), 3);

    struct RecWin {
        std::wstring label;
        int pct = 0;
        bool was_exhausted = false;
        bool long_cycle = false;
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
        const bool long_cycle = IsLongCycleWindow(w);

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
            if (trig == 0) match_scope = true;                           // 全部已消耗窗口重置
            else if (trig == 1) match_scope = was_exhausted || was_low;  // 低额或耗尽
            else if (trig == 2) match_scope = was_exhausted;             // 仅耗尽(0%)恢复
            else match_scope = was_exhausted || long_cycle;              // 3=周/月长周期重置 + 任意耗尽恢复

            if (match_scope) {
                recovered.push_back(
                    {WindowNotifyLabel(w), (int)w.remaining_percent, was_exhausted, long_cycle,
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
    bool any_long_cycle = false;
    for (const auto& r : recovered) {
        if (r.was_exhausted) any_exhausted = true;
        if (r.long_cycle) any_long_cycle = true;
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
    ev.has_long_cycle = any_long_cycle;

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
        ev.title = any_long_cycle ? L"QuotaBar · 周额度已重置" : L"QuotaBar · 额度已重置";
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

LowQuotaAlertEvent EvaluateLowQuotaAlert(AccountNotifyTrack& tr, const AccountConfig& acc,
                                         const ProviderSnapshot& snap, const NotifyConfig& ncfg,
                                         int64_t now_utc) {
    LowQuotaAlertEvent ev;
    const std::wstring name =
        Utf8ToWide(acc.alias.empty() ? ProviderDefaultAlias(acc.type) : acc.alias);

    if (ProviderAlertCapable(acc.type)) {
        const int thr = acc.alert_pct == 1 ? 0
                        : acc.alert_pct > 0
                            ? acc.alert_pct
                            : std::min(std::max(ncfg.kimi_threshold_pct, 1), 99);
        if (thr <= 0) return ev;

        struct HitWin {
            std::wstring label;
            int pct = 0;
            bool tiny_positive = false;
            int64_t reset_left = 0;
            bool long_cycle = false;
        };
        std::vector<HitWin> hits;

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
            if (!wt) {
                WindowResetTrack nw;
                nw.stable_key = key;
                nw.last_pct = w.remaining_percent;
                nw.last_tiny_positive = w.tiny_positive;
                nw.last_has_reset = w.has_reset;
                nw.last_reset_utc = w.has_reset ? w.reset_at_utc : 0;
                tr.windows.push_back(std::move(nw));
                wt = &tr.windows.back();
            }

            const bool below = w.remaining_percent <= thr;
            const bool rearm = w.remaining_percent > thr + 5;
            if (!below) {
                if (rearm) wt->below_fired = false;
                continue;
            }
            if (wt->below_fired) continue;
            wt->below_fired = true;
            const int64_t left =
                (w.has_reset && now_utc > 0 && w.reset_at_utc > now_utc)
                    ? (w.reset_at_utc - now_utc)
                    : 0;
            hits.push_back({WindowNotifyLabel(w), (int)w.remaining_percent, w.tiny_positive, left,
                            IsLongCycleWindow(w)});
        }

        if (hits.empty()) return ev;
        // 长周期优先排前，便于一眼看到更关键的周窗状态
        std::stable_sort(hits.begin(), hits.end(), [](const HitWin& a, const HitWin& b) {
            if (a.long_cycle != b.long_cycle) return a.long_cycle > b.long_cycle;
            return a.pct < b.pct;
        });

        auto pct_str = [](const HitWin& h) -> std::wstring {
            if (h.pct == 0 && h.tiny_positive) return L"<1%";
            return std::to_wstring(h.pct) + L"%";
        };
        auto reset_str = [](int64_t left) -> std::wstring {
            if (left <= 0) return {};
            return Utf8ToWide(FormatRemainingZh(left, left <= 6LL * 3600)) + L"后重置";
        };

        ev.triggered = true;
        ev.title = L"QuotaBar 额度提醒";
        if (hits.size() == 1) {
            const auto& h = hits[0];
            std::wstring body = name + L"（" + h.label + L"）";
            if (h.pct == 0 && !h.tiny_positive) {
                body += L"已耗尽（0%）";
            } else {
                body += L"剩余 " + pct_str(h) + L"（低于 " + std::to_wstring(thr) + L"%）";
            }
            const std::wstring rs = reset_str(h.reset_left);
            if (!rs.empty()) body += L"，" + rs;
            ev.body = std::move(body);
        } else {
            std::wstring items;
            for (size_t i = 0; i < hits.size(); ++i) {
                if (i) items += L"、";
                items += hits[i].label + L" " + pct_str(hits[i]);
                const std::wstring rs = reset_str(hits[i].reset_left);
                if (!rs.empty()) items += L"·" + rs;
            }
            ev.body = name + L"（" + items + L"）低于 " + std::to_wstring(thr) + L"%";
        }
        return ev;
    }

    if (ProviderIsMoneyAccount(acc.type)) {
        const double eff_cny = EffectiveLowCny(acc, ncfg.deepseek_threshold_cny);
        if (eff_cny <= 0.0) return ev;
        const MoneyBalance* primary = PrimaryBalance(snap.balances);
        // OpenRouter 无上限普通 Key 仅报告已用金额（kind=="spend"），不作为低余额告警
        if (!primary || !primary->has_total || primary->kind == "spend") return ev;
        Decimal d = ParseDecimal(primary->total_raw);
        if (!d.valid) return ev;
        char tb[32];
        sprintf_s(tb, "%.2f", eff_cny);
        Decimal thr = ParseDecimal(tb);
        char rearm_buf[32];
        sprintf_s(rearm_buf, "%.2f", eff_cny + 2.0); // ¥2 滞回
        Decimal rearm = ParseDecimal(rearm_buf);
        const bool below = CompareDecimal(d, thr) <= 0;
        const bool rearmed = CompareDecimal(d, rearm) > 0;
        if (!below) {
            if (rearmed) tr.below_fired = false;
            return ev;
        }
        if (tr.below_fired) return ev;
        tr.below_fired = true;
        ev.triggered = true;
        ev.is_money = true;
        ev.title = L"QuotaBar 余额提醒";
        ev.body = name + L" 余额 " + Utf8ToWide(FormatMoney(d, primary->currency)) + L"，低于 " +
                  Utf8ToWide(FormatMoney(thr, primary->currency));
        return ev;
    }

    return ev;
}

// ---------- Agent 推送：经 `hermes send` 把提醒发到手机 IM ----------

const AgentTargetDef kAgentTargets[12] = {
    {"weixin", L"微信 (weixin)"},       {"feishu", L"飞书 (feishu)"},
    {"telegram", L"Telegram"},          {"discord", L"Discord"},
    {"qqbot", L"QQ (qqbot)"},           {"yuanbao", L"元宝 (yuanbao)"},
    {"wecom", L"企业微信 (wecom)"},     {"dingtalk", L"钉钉 (dingtalk)"},
    {"slack", L"Slack"},                {"signal", L"Signal"},
    {"whatsapp", L"WhatsApp"},          {"matrix", L"Matrix"},
};

int AgentTargetIndex(std::string_view target) {
    for (int i = 0; i < 12; ++i)
        if (target == kAgentTargets[i].id) return i;
    return -1;
}

bool AgentTargetValid(std::string_view target) {
    if (target.empty() || target.size() > 120) return false;
    for (char c : target) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '_' || c == '.' || c == ':' || c == '@' ||
                        c == '#' || c == '+' || c == '-';
        if (!ok) return false;
    }
    return true;
}

std::string AgentTargetStep(std::string_view target, int delta) {
    constexpr int n = 12;
    const int idx = AgentTargetIndex(target);
    if (idx < 0) {
        return delta >= 0 ? std::string(kAgentTargets[0].id)
                          : std::string(kAgentTargets[n - 1].id);
    }
    return std::string(kAgentTargets[((idx + delta) % n + n) % n].id);
}

std::wstring AgentTargetLabel(std::string_view target) {
    const int idx = AgentTargetIndex(target);
    if (idx >= 0) return kAgentTargets[idx].label;
    return Utf8ToWide(target);
}

std::string BuildAgentMessage(const std::wstring& title, const std::wstring& body) {
    std::string out = WideToUtf8(TrimW(title));
    const std::wstring b = TrimW(body);
    if (!b.empty()) {
        if (!out.empty()) out += "\n\n";
        out += WideToUtf8(b);
    }
    return out;
}

std::string JoinAgentMessages(const std::vector<std::string>& messages) {
    std::string out;
    for (const auto& m : messages) {
        if (m.empty()) continue;
        if (!out.empty()) out += "\n\n";
        out += m;
    }
    return out;
}

std::wstring QuoteArg(const std::wstring& arg) {
    std::wstring out;
    out.reserve(arg.size() + 6);
    out += L'"';
    size_t backslashes = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            ++backslashes;
            continue;
        }
        if (ch == L'"') {
            out.append(backslashes * 2 + 1, L'\\'); // 反斜杠加倍后紧跟转义引号的 \"
        } else {
            out.append(backslashes, L'\\');
        }
        backslashes = 0;
        out += ch;
    }
    out.append(backslashes * 2, L'\\'); // 结尾反斜杠：不能让它转义收尾引号
    out += L'"';
    return out;
}

std::wstring BuildHermesCommandLine(const std::wstring& exe, std::string_view target,
                                    const std::wstring& file) {
    if (!AgentTargetValid(target)) return {};
    std::wstring cmd = QuoteArg(exe);
    cmd += L" send --to ";
    cmd += Utf8ToWide(target); // 白名单 ASCII，无需转义
    cmd += L" --json --file ";
    cmd += QuoteArg(file);
    return cmd;
}

namespace {

// 子进程输出 → 界面/日志用的单行片段：保末尾（traceback 的结论在最后）、不切断 UTF-8 序列、
// 控制字符折成空格。
std::wstring ClampProcessText(const std::string& utf8, size_t max_bytes) {
    std::string s = utf8;
    if (s.size() > max_bytes) {
        s = s.substr(s.size() - max_bytes);
        size_t i = 0;
        while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) ++i;
        s.erase(0, i);
    }
    std::wstring w = Utf8ToWide(s);
    std::wstring out;
    out.reserve(w.size());
    for (wchar_t ch : w) out += (ch < 0x20) ? L' ' : ch;
    return TrimW(out);
}

// 大小写不敏感的子串包含（Hermes 的报错是英文，大小写不完全稳定）
bool TextHas(const std::string& text, const char* needle) {
    return ToLower(text).find(needle) != std::string::npos;
}

// stdout 里找出结果 JSON：`hermes send --json` 只打印这一个对象；插件在导入期若往 stdout
// 写了日志行，整段解析会报 trailing garbage——逐个行首 `{` 试解析。
std::unique_ptr<JsonValue> ParseResultJson(const std::string& stdout_text) {
    if (auto whole = JsonParse(stdout_text)) return whole;
    for (size_t i = 0; i < stdout_text.size(); ++i) {
        if (stdout_text[i] != '{' || (i > 0 && stdout_text[i - 1] != '\n')) continue;
        if (auto part = JsonParse(std::string_view(stdout_text).substr(i))) return part;
    }
    return nullptr;
}

} // namespace

std::wstring AgentErrorHint(const std::string& text) {
    if (TextHas(text, "session not ready") ||
        TextHas(text, "the user must send the bot a message first")) {
        // 实测时间线（2026-12-12）：最后一次用户消息 12-11 23:39，其后机器人主动发送到 12-12
        // 22:35 都成功、23:13 起被拒——会话凭证约 24 小时过期（腾讯无公开文档，按现象归纳）
        return L"微信会话已过期（约 24 小时）：在微信里给机器人发一条任意消息即可恢复";
    }
    if (TextHas(text, "rate limited") || TextHas(text, "rate limit")) {
        return L"发送过于频繁，已被平台限频，请稍后再试";
    }
    if (TextHas(text, "token missing") || TextHas(text, "account id missing") ||
        TextHas(text, "not configured") || TextHas(text, "plugin not registered") ||
        TextHas(text, "requirements not met")) {
        return L"Hermes 还没配置这个平台：在终端运行 hermes gateway setup";
    }
    if (TextHas(text, "no targets found") || TextHas(text, "home channel")) {
        return L"这个平台在 Hermes 里没有可用的默认会话：用 hermes send --list 查看";
    }
    return {};
}

AgentSendOutcome ParseAgentResult(DWORD exit_code, const std::string& stdout_text,
                                  const std::string& stderr_text, bool timed_out) {
    AgentSendOutcome out;
    if (timed_out) {
        out.timed_out = true;
        out.detail = L"超时：hermes 在 150 秒内没有结束，已终止";
        return out;
    }
    bool success = false, skipped = false;
    std::string err;
    auto root = ParseResultJson(stdout_text);
    if (root) {
        success = root->Find("success").AsBool(false);
        skipped = root->Find("skipped").AsBool(false);
        const JsonValue& e = root->Find("error");
        if (e.IsString()) err = e.AsString();
    }
    // 退出码是成败的最终口径（hermes send 仅在 success/skipped 且无 error 时返回 0）
    out.ok = exit_code == 0 && err.empty() && (!root || success || skipped);
    if (out.ok) {
        out.detail = skipped ? L"已跳过（Hermes 判定与它的定时投递重复）" : L"已发送";
        return out;
    }
    if (!err.empty()) {
        out.detail = ClampProcessText(err, 300);
    } else if (exit_code == 2) {
        out.detail = L"hermes send 拒绝了参数";
        const std::wstring why = ClampProcessText(stderr_text.empty() ? stdout_text : stderr_text, 240);
        if (!why.empty()) out.detail += L"：" + why;
    } else {
        wchar_t buf[96]{};
        if ((exit_code & 0xF0000000u) == 0xC0000000u) {
            swprintf_s(buf, L"hermes 未能正常运行（异常退出 0x%08lX）",
                       (unsigned long)exit_code);
        } else {
            swprintf_s(buf, L"hermes 异常退出（退出码 %lu）", (unsigned long)exit_code);
        }
        out.detail = buf;
        const std::wstring tail =
            ClampProcessText(stderr_text.empty() ? stdout_text : stderr_text, 240);
        if (!tail.empty()) out.detail += L"：" + tail;
    }
    // 处置办法与报错原文分开带出：界面只放得下一行，必须让「怎么办」排在英文原文前面
    //（原文进日志）。真机上原文 130 多个字符，拼接后中文提示被挤出行尾截断——实测踩坑。
    out.hint = AgentErrorHint(err.empty() ? stderr_text + stdout_text : err);
    return out;
}

std::string AgentOutcomeLogLine(const AgentSendOutcome& r) {
    char head[64]{};
    if (r.ok) {
        sprintf_s(head, "ok %lldms", static_cast<long long>(r.elapsed_ms));
        return head;
    }
    if (r.timed_out) {
        sprintf_s(head, "fail timeout %lldms", static_cast<long long>(r.elapsed_ms));
        return head;
    }
    sprintf_s(head, "fail %lldms: ", static_cast<long long>(r.elapsed_ms));
    std::string line = head + WideToUtf8(ClampProcessText(WideToUtf8(r.detail), 160));
    if (!r.hint.empty()) line += "（" + WideToUtf8(r.hint) + "）";
    return line;
}

std::wstring FindHermesExe(const std::wstring& configured) {
    auto is_file = [](const std::wstring& p) {
        const DWORD attr = GetFileAttributesW(p.c_str());
        return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
    };
    std::wstring want = TrimW(configured);
    if (!want.empty()) {
        if (want.find(L'%') != std::wstring::npos) {
            wchar_t buf[1024]{};
            const DWORD n = ExpandEnvironmentStringsW(want.c_str(), buf, 1024);
            if (n > 0 && n <= 1024) want = buf;
        }
        return is_file(want) ? want : std::wstring();
    }
    PWSTR local = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) {
        std::wstring cand = std::wstring(local) + L"\\hermes\\bin\\hermes.exe";
        CoTaskMemFree(local);
        if (is_file(cand)) return cand;
    }
    wchar_t found[MAX_PATH]{};
    if (SearchPathW(nullptr, L"hermes.exe", nullptr, MAX_PATH, found, nullptr) > 0) return found;
    return {};
}

AgentPusher::~AgentPusher() { Shutdown(); }

void AgentPusher::Init(HWND hwnd, UINT timer_id) {
    hwnd_ = hwnd;
    timer_id_ = timer_id;
}

bool AgentPusher::Spawn(const std::string& text, AgentSendOutcome& fail) {
    fail = AgentSendOutcome{};
    if (!AgentTargetValid(target_)) {
        fail.detail = L"推送目标「" + Utf8ToWide(target_) +
                      L"」无效（只允许字母、数字和 _ . : @ # + -）";
        return false;
    }
    const std::wstring exe = FindHermesExe(exe_);
    if (exe.empty()) {
        fail.detail = TrimW(exe_).empty()
                          ? L"未找到 hermes.exe：请确认已安装 Hermes，或在 config.json 的 "
                            L"notify.hermes_exe 填写它的完整路径"
                          : L"config.json 的 notify.hermes_exe 指向的文件不存在";
        return false;
    }
    // 消息落 UTF-8 临时文件（--file 明确按 UTF-8 读取；不走命令行参数，也不走 stdin——
    // hermes 启动器用隔离模式起 Python，管道编码没有保证）
    wchar_t tmp_dir[MAX_PATH + 2]{};
    const DWORD dn = GetTempPathW(MAX_PATH + 1, tmp_dir);
    if (dn == 0 || dn > MAX_PATH + 1) {
        fail.detail = L"取不到临时目录";
        return false;
    }
    temp_file_ = std::wstring(tmp_dir) + L"QuotaBar-agent-" +
                 std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++seq_) +
                 L".txt";
    {
        HANDLE f = CreateFileW(temp_file_.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) {
            temp_file_.clear();
            fail.detail = L"写临时文件失败";
            return false;
        }
        DWORD wrote = 0;
        const BOOL wok = text.size() < size_t{0x1000000} &&
                         WriteFile(f, text.data(), (DWORD)text.size(), &wrote, nullptr) &&
                         wrote == text.size();
        CloseHandle(f);
        if (!wok) {
            DeleteFileW(temp_file_.c_str());
            temp_file_.clear();
            fail.detail = L"写临时文件失败";
            return false;
        }
    }

    // 子进程 stdout/stderr 各接一根管道；读端不继承、写端经句柄白名单精确继承
    // （bInheritHandles=TRUE 会把进程内一切可继承句柄漏给子进程，白名单是唯一稳妥的做法）
    SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE out_rd = nullptr, out_wr = nullptr, err_rd = nullptr, err_wr = nullptr;
    HANDLE nul = INVALID_HANDLE_VALUE;
    PROCESS_INFORMATION pi{};
    SIZE_T attr_size = 0;
    std::unique_ptr<unsigned char[]> attr_buf;
    LPPROC_THREAD_ATTRIBUTE_LIST attrs = nullptr;
    bool ok = CreatePipe(&out_rd, &out_wr, &sa, 0) != FALSE &&
              CreatePipe(&err_rd, &err_wr, &sa, 0) != FALSE;
    if (ok) {
        SetHandleInformation(out_rd, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(err_rd, HANDLE_FLAG_INHERIT, 0);
        nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                          OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        ok = nul != INVALID_HANDLE_VALUE;
    }
    if (ok) {
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
        ok = attr_size > 0;
    }
    if (ok) {
        attr_buf = std::make_unique<unsigned char[]>(attr_size);
        attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.get());
        HANDLE inherit[3] = {out_wr, err_wr, nul};
        ok = InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size) != FALSE &&
             UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit,
                                       sizeof(inherit), nullptr, nullptr) != FALSE;
    }
    if (ok) {
        STARTUPINFOEXW si{};
        si.StartupInfo.cb = sizeof(si);
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.StartupInfo.wShowWindow = SW_HIDE;
        si.StartupInfo.hStdInput = nul; // 有效但空的 stdin
        si.StartupInfo.hStdOutput = out_wr;
        si.StartupInfo.hStdError = err_wr;
        si.lpAttributeList = attrs;
        std::wstring cmd = BuildHermesCommandLine(exe, target_, temp_file_);
        // CREATE_NO_WINDOW：hermes.exe 是控制台程序，不加会每次弹出黑窗
        ok = cmd.size() < 32000 &&
             CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                            static_cast<DWORD>(EXTENDED_STARTUPINFO_PRESENT) | CREATE_NO_WINDOW,
                            nullptr, nullptr, &si.StartupInfo, &pi) != FALSE;
    }
    if (attrs) DeleteProcThreadAttributeList(attrs);
    if (out_wr) CloseHandle(out_wr); // 父进程的写端必须立刻关掉，否则读端等不到 EOF
    if (err_wr) CloseHandle(err_wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) {
        const DWORD e = GetLastError();
        if (out_rd) CloseHandle(out_rd);
        if (err_rd) CloseHandle(err_rd);
        DeleteFileW(temp_file_.c_str());
        temp_file_.clear();
        wchar_t buf[96]{};
        swprintf_s(buf, L"启动 hermes 失败（错误码 %lu）", (unsigned long)e);
        fail.detail = buf;
        return false;
    }
    CloseHandle(pi.hThread);
    proc_ = pi.hProcess;
    out_pipe_ = out_rd;
    err_pipe_ = err_rd;
    // 作业对象：启动器自己会再拉起 Python，超时/退出时只杀启动器会留下孤儿——关掉作业句柄
    // 即整棵树一起结束。分配失败（如宿主已在受限作业内）不影响发送，只是失去这层兜底。
    if (HANDLE job = CreateJobObjectW(nullptr, nullptr)) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info)) &&
            AssignProcessToJobObject(job, proc_)) {
            job_ = job;
        } else {
            CloseHandle(job);
        }
    }
    out_text_.clear();
    err_text_.clear();
    start_mono_ = NowMono();
    deadline_mono_ = start_mono_ + kTimeoutMs;
    SetTimer(hwnd_, timer_id_, kPollMs, nullptr);
    return true;
}

bool AgentPusher::Enqueue(const std::string& message, const std::wstring& hermes_exe,
                          const std::string& target, DoneFn on_done) {
    if (!hwnd_ || message.empty()) {
        if (on_done) on_done(AgentSendOutcome{false, false, 0, L"推送器未就绪或消息为空"});
        return false;
    }
    // 路由以最新一次入队为准（在途的那一批已经固定）
    exe_ = hermes_exe;
    target_ = target;
    if (Busy()) {
        queue_.push_back(Job{message, std::move(on_done)});
        return true;
    }
    AgentSendOutcome fail;
    if (!Spawn(message, fail)) {
        if (on_done) on_done(fail);
        return false;
    }
    batch_.clear();
    if (on_done) batch_.push_back(std::move(on_done));
    batch_count_ = 1;
    return true;
}

void AgentPusher::Drain(HANDLE pipe, std::string& into) {
    if (!pipe) return;
    constexpr size_t kKeep = 32 * 1024;
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr) || avail == 0) break;
        char buf[4096];
        DWORD got = 0;
        // 只读「已到达」的字节数：同步管道句柄上的 ReadFile 绝不阻塞 UI 线程
        if (!ReadFile(pipe, buf, (std::min)(avail, (DWORD)sizeof(buf)), &got, nullptr) || got == 0)
            break;
        into.append(buf, got);
        if (into.size() > kKeep) into.erase(0, into.size() - kKeep);
    }
}

void AgentPusher::StartNext() {
    while (!queue_.empty() && !Busy()) {
        std::vector<std::string> msgs;
        std::vector<DoneFn> cbs;
        for (auto& j : queue_) {
            if (!j.message.empty()) msgs.push_back(std::move(j.message));
            if (j.on_done) cbs.push_back(std::move(j.on_done));
        }
        queue_.clear();
        AgentSendOutcome fail;
        if (msgs.empty()) fail.detail = L"没有可发送的内容";
        if (msgs.empty() || !Spawn(JoinAgentMessages(msgs), fail)) {
            for (auto& cb : cbs) cb(fail); // 这一批起不来：队列已空，直接了结
        } else {
            batch_ = std::move(cbs);
            batch_count_ = msgs.size();
        }
    }
}

void AgentPusher::Cleanup() {
    if (out_pipe_) { CloseHandle(out_pipe_); out_pipe_ = nullptr; }
    if (err_pipe_) { CloseHandle(err_pipe_); err_pipe_ = nullptr; }
    if (job_) { CloseHandle(job_); job_ = nullptr; } // KILL_ON_JOB_CLOSE：连带结束残留子进程
    if (proc_) { CloseHandle(proc_); proc_ = nullptr; }
    if (!temp_file_.empty()) {
        DeleteFileW(temp_file_.c_str());
        temp_file_.clear();
    }
}

void AgentPusher::Finish(const AgentSendOutcome& outcome) {
    Cleanup();
    std::vector<DoneFn> cbs = std::move(batch_);
    batch_.clear();
    batch_count_ = 0;
    StartNext(); // 排队的下一批接着发
    if (!Busy() && hwnd_) KillTimer(hwnd_, timer_id_);
    for (auto& cb : cbs)
        if (cb) cb(outcome); // 回调放在最后：其中若再入队，看到的是已收敛的状态
}

void AgentPusher::Tick() {
    if (!proc_) return;
    Drain(out_pipe_, out_text_);
    Drain(err_pipe_, err_text_);
    bool exited = WaitForSingleObject(proc_, 0) == WAIT_OBJECT_0;
    bool timed_out = false;
    if (!exited && NowMono() >= deadline_mono_) {
        timed_out = true;
        TerminateProcess(proc_, static_cast<UINT>(-1));
        // 等一小会儿拿干净的退出码；等不到也照样收尾——Cleanup 关闭作业句柄会结束整棵进程树
        WaitForSingleObject(proc_, 3000);
        exited = true;
    }
    if (!exited) return;
    Drain(out_pipe_, out_text_);
    Drain(err_pipe_, err_text_);
    DWORD code = STILL_ACTIVE;
    GetExitCodeProcess(proc_, &code);
    AgentSendOutcome outcome = ParseAgentResult(code, out_text_, err_text_, timed_out);
    outcome.elapsed_ms = NowMono() - start_mono_;
    Finish(outcome);
}

void AgentPusher::Shutdown() {
    if (hwnd_ && timer_id_) KillTimer(hwnd_, timer_id_);
    if (proc_) {
        TerminateProcess(proc_, static_cast<UINT>(-1));
        WaitForSingleObject(proc_, 2000);
    }
    Cleanup();
    queue_.clear();
    batch_.clear();
    batch_count_ = 0;
}

// ---------- 余额类账户每日消费日报（经 Hermes 推送昨日消耗） ----------

namespace {
Decimal AddNonNegDec(const Decimal& a, const Decimal& b) {
    if (!a.valid || !b.valid) return Decimal{};
    const int32_t s = MaxScale(a, b);
    const Decimal x = Rescale(a, s);
    const Decimal y = Rescale(b, s);
    Decimal r;
    r.scale = s;
    r.neg = false;
    r.unit = x.unit + y.unit;
    r.valid = true;
    return r;
}

std::wstring LocalHHMM(int64_t unix_sec) {
    const std::string s = FormatLocalShort(unix_sec); // "YYYY-MM-DD HH:MM"
    if (s.size() >= 5) return Utf8ToWide(s.substr(s.size() - 5));
    return Utf8ToWide(s);
}
} // namespace

std::string LocalDateString(int64_t unix_sec) {
    time_t tt = (time_t)unix_sec;
    struct tm ltm{};
    if (localtime_s(&ltm, &tt) != 0) return {};
    char buf[16]{};
    sprintf_s(buf, "%04d-%02d-%02d", ltm.tm_year + 1900, ltm.tm_mon + 1, ltm.tm_mday);
    return buf;
}

std::string YesterdayLocalDateString(int64_t unix_sec) {
    time_t tt = (time_t)unix_sec;
    struct tm ltm{};
    if (localtime_s(&ltm, &tt) != 0) return {};
    ltm.tm_hour = 0;
    ltm.tm_min = 0;
    ltm.tm_sec = 0;
    ltm.tm_mday -= 1;
    ltm.tm_isdst = -1;
    if (mktime(&ltm) == (time_t)-1) return {};
    char buf[16]{};
    sprintf_s(buf, "%04d-%02d-%02d", ltm.tm_year + 1900, ltm.tm_mon + 1, ltm.tm_mday);
    return buf;
}

int LocalHour(int64_t unix_sec) {
    time_t tt = (time_t)unix_sec;
    struct tm ltm{};
    if (localtime_s(&ltm, &tt) != 0) return -1;
    return ltm.tm_hour;
}

bool ShouldSendDailyReport(int64_t now_utc, int report_hour, std::string_view last_sent_date) {
    const int hour = LocalHour(now_utc);
    if (hour < 0) return false;
    const int target = std::min(std::max(report_hour, 0), 23);
    if (hour < target) return false;
    const std::string today = LocalDateString(now_utc);
    if (today.empty()) return false;
    return last_sent_date != today;
}

DailyBalanceReport BuildDailyBalanceReport(const std::vector<AccountView>& accounts,
                                           const UsageHistory& hist, int64_t now_utc) {
    DailyBalanceReport rep;
    rep.report_date = YesterdayLocalDateString(now_utc);

    struct CurrSum {
        std::string currency;
        int count = 0;
        Decimal total{};
    };
    std::vector<CurrSum> sums;
    std::vector<std::wstring> lines;

    for (const auto& av : accounts) {
        if (!av.cfg || !av.snap) continue;
        if (!av.cfg->enabled || !ProviderIsMoneyAccount(av.cfg->type)) continue;

        const AccountHistory* ah = hist.Find(av.cfg->id);
        const bool has_hist = ah && !ah->balance.samples.empty();
        if (!av.snap->IsConfigured() && !has_hist) continue;

        const MoneyBalance* primary = PrimaryBalance(av.snap->balances);
        const bool spend_counter = primary && primary->kind == "spend";
        std::string currency;
        if (primary && !primary->currency.empty()) {
            currency = primary->currency;
        } else if (ah && !ah->balance.currency.empty()) {
            currency = ah->balance.currency;
        } else {
            currency = (av.cfg->type == AccountType::OpenRouter) ? "USD" : "CNY";
        }

        const YesterdaySpendResult yr =
            has_hist ? ComputeYesterdaySpend(ah->balance, now_utc, spend_counter)
                     : YesterdaySpendResult{};

        const std::wstring name =
            Utf8ToWide(av.cfg->alias.empty() ? ProviderDefaultAlias(av.cfg->type) : av.cfg->alias);

        // 昨日消耗文案
        std::wstring spend_part;
        if (!yr.has_data) {
            spend_part = L"昨日无采样";
        } else {
            if (yr.spend.unit == 0) {
                spend_part = L"昨日无消耗";
            } else {
                spend_part = L"昨日消耗 " + Utf8ToWide(FormatMoney(yr.spend, currency));
            }
            std::wstring notes;
            if (yr.recharged && yr.recharged_amount.valid && yr.recharged_amount.unit > 0) {
                notes += L"期间充值 " + Utf8ToWide(FormatMoney(yr.recharged_amount, currency));
            }
            if (yr.partial && yr.coverage_start_utc > 0) {
                if (!notes.empty()) notes += L"，";
                notes += L"自 " + LocalHHMM(yr.coverage_start_utc) + L" 起";
            }
            if (!notes.empty()) spend_part += L"（" + notes + L"）";

            // 累加同币种合计
            CurrSum* cs = nullptr;
            for (auto& item : sums) {
                if (item.currency == currency) { cs = &item; break; }
            }
            if (!cs) {
                CurrSum nc;
                nc.currency = currency;
                nc.total.valid = true;
                sums.push_back(std::move(nc));
                cs = &sums.back();
            }
            ++cs->count;
            cs->total = AddNonNegDec(cs->total, yr.spend);
        }

        // 当前余额 / 已用文案
        std::wstring cur_part;
        if (primary && primary->has_total && !primary->total_raw.empty()) {
            Decimal dec = ParseDecimal(primary->total_raw);
            std::wstring money = dec.valid ? Utf8ToWide(FormatMoney(dec, currency))
                                           : Utf8ToWide(primary->total_raw);
            if (spend_counter) {
                cur_part = (!primary->spend_monthly_raw.empty() ? L"本月已用 " : L"累计已用 ") +
                           money;
            } else if (primary->kind == "budget") {
                cur_part = L"剩余预算 " + money;
            } else {
                cur_part = L"当前余额 " + money;
            }
            if (av.snap->from_cache) cur_part += L"（缓存）";
        } else if (has_hist) {
            Decimal dec = ParseDecimal(ah->balance.samples.back().total_raw);
            std::wstring money = dec.valid ? Utf8ToWide(FormatMoney(dec, currency))
                                           : Utf8ToWide(ah->balance.samples.back().total_raw);
            cur_part = (spend_counter ? L"最近已用 " : L"最近余额 ") + money + L"（历史）";
        } else {
            cur_part = spend_counter ? L"当前已用 未知" : L"当前余额 未知";
        }

        lines.push_back(L"• " + name + L"：" + spend_part + L" · " + cur_part);
    }

    if (lines.empty()) return rep;

    rep.has_accounts = true;
    rep.title = L"QuotaBar · 余额消耗日报（" + Utf8ToWide(rep.report_date) + L"）";
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i) rep.body += L"\n";
        rep.body += lines[i];
    }

    // 同一币种下有 ≥2 个有效账户时补充币种小计（不跨币种混加）
    bool wrote_sum_sep = false;
    for (const auto& cs : sums) {
        if (cs.count < 2) continue;
        if (!wrote_sum_sep) {
            rep.body += L"\n";
            wrote_sum_sep = true;
        }
        rep.body += L"\n合计（" + Utf8ToWide(cs.currency) + L"）：" +
                    Utf8ToWide(FormatMoney(cs.total, cs.currency));
    }
    return rep;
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

    const auto scope_end = body.find(L'\n', time_end + 1);
    const std::wstring_view raw_scope =
        scope_end == std::wstring_view::npos
            ? body.substr(time_end + 1)
            : body.substr(time_end + 1, scope_end - time_end - 1);
    result.scope = PopupLine(raw_scope);
    constexpr std::wstring_view scope_label = L"适用范围";
    if (result.scope.starts_with(scope_label)) {
        result.scope = PopupLine(std::wstring_view(result.scope).substr(scope_label.size()));
        if (!result.scope.empty() && (result.scope.front() == L'：' || result.scope.front() == L':')) {
            result.scope = TrimW(std::wstring_view(result.scope).substr(1));
        }
    }
    if (result.scope.empty()) result.scope = L"待公布";
    if (scope_end != std::wstring_view::npos) {
        result.quota_hint = PopupLine(body.substr(scope_end + 1));
    }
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
    if (!on_confirm_) return kPopupHDip;
    return kAihotPopupHDip + (aihot_text_.quota_hint.empty() ? 0 : 32);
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
        if (!aihot_text_.quota_hint.empty()) {
            const RECT hint_box{left, LS(164), right, LS(190)};
            theme::FillRoundRectPx(dc, hint_box, LS(7), BlendRgb(confirmation, theme::kSSurf, 26),
                                   255);
            text(RECT{hint_box.left + LS(10), hint_box.top, hint_box.right - LS(10),
                      hint_box.bottom},
                 aihot_text_.quota_hint.c_str(), TypeSize::Cap, confirmation, true);
        }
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
