// app.cpp — 装配与生命周期（§5/§9/§10.3）。实现见 app.hpp。
#include "app.hpp"
#include "http.hpp"
#include "json.hpp"
#include "log.hpp"
#include "notify.hpp"
#include "overlay.hpp"
#include "provider_icons.hpp"
#include "providers.hpp"
#include "taskbar_slot.hpp"
#include "state.hpp"
#include "storage.hpp"
#include "theme.hpp"
#include "tray_ui.hpp"
#include "flyout_wnd.hpp"
#include "tray_ui_internal.hpp" // SyncDraftDisplay（浮条拖放落位后同步页面草稿）
#include "util.hpp"
#include <netlistmgr.h>
#include <wtsapi32.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <fstream>
#include <iterator>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "wtsapi32.lib")

namespace qb {

namespace {
// Codex CLI 登录凭证：%USERPROFILE%\.codex\auth.json。QuotaBar 只读不写（令牌由 Codex CLI
// 自己刷新维护）；仅支持 auth_mode=chatgpt（订阅账户）；读取失败 → 空（"未配置"语义）。
// 令牌绝不写入日志/配置/缓存/详情文本。
bool ReadCodexAuth(std::string& token, std::string& account_id) {
    token.clear();
    account_id.clear();
    wchar_t prof[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"USERPROFILE", prof, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;
    std::ifstream f(std::wstring(prof) + L"\\.codex\\auth.json", std::ios::binary);
    if (!f) return false;
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    auto root = JsonParse(text);
    if (!root || !root->IsObject()) return false;
    if (root->Find("auth_mode").AsString() != "chatgpt") return false; // 仅订阅账户模式
    const JsonValue& t = root->Find("tokens");
    const JsonValue& at = t.Find("access_token");
    if (!at.IsString() || at.AsString().empty()) return false;
    if (t.Find("account_id").IsString()) account_id = t.Find("account_id").AsString();
    token = at.AsString();
    return true;
}

// Antigravity 本机 hub（Language Server）描述文件：
//   ~/.gemini/<product>/daemon/hub_<httpPort>.json = {pid,httpsPort,httpPort,lsVersion,csrfToken}
//（Antigravity 44.9.1 / LS 2.35.2 真机确认）。额度经它的本地 RPC 查询,Google 侧认证由 hub
// 代劳——QuotaBar 全程不接触 OAuth 令牌。hub 每次启动写一份新文件、退出不清理（本机实测
// 残留 6 份历史文件）→ 必须按 pid 存活筛选、再取 mtime 最新。基目录可被 ANTIGRAVITY_GEMINI_DIR
// 覆盖（与官方插件生态同约定）。CSRF 令牌只在内存里组请求头:绝不写日志/配置/缓存/详情文本。
struct AntigravityHub {
    DWORD pid = 0;
    int http_port = 0;
    std::string csrf_token;
    std::string ls_version;
};

bool ProcessAlive(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return false;
    DWORD code = 0;
    const BOOL ok = GetExitCodeProcess(h, &code);
    CloseHandle(h);
    return ok && code == STILL_ACTIVE;
}

bool ReadHubDescriptor(const std::wstring& path, AntigravityHub& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false; // 正在被替换/无权限:当作不存在
    char buf[2048];
    std::string text;
    while (f) {
        f.read(buf, sizeof(buf));
        text.append(buf, (size_t)f.gcount());
        if (text.size() > 64 * 1024) return false;
    }
    auto root = JsonParse(text);
    if (!root || !root->IsObject()) return false;
    int64_t pid = 0, port = 0;
    root->Find("pid").AsInt(pid);
    root->Find("httpPort").AsInt(port);
    if (port <= 0) root->Find("port").AsInt(port); // 旧字段名兜底
    std::string tok = root->Find("csrfToken").AsString();
    if (tok.empty()) tok = root->Find("csrf_token").AsString();
    out.pid = (DWORD)pid;
    out.http_port = (int)port;
    out.csrf_token = Trim(tok);
    out.ls_version = root->Find("lsVersion").AsString();
    return !out.csrf_token.empty() && out.http_port > 0 && out.http_port <= 65535;
}

bool FindAntigravityHub(AntigravityHub& out) {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"ANTIGRAVITY_GEMINI_DIR", buf, MAX_PATH);
    std::wstring base;
    if (n && n < MAX_PATH) {
        base = buf;
    } else {
        n = GetEnvironmentVariableW(L"USERPROFILE", buf, MAX_PATH);
        if (!n || n >= MAX_PATH) return false;
        base = std::wstring(buf) + L"\\.gemini";
    }
    // 产品根目录序同官方插件生态（antigravity-cli 的 hub 优先探测,但最终按 mtime 取最新）
    static const wchar_t* kProducts[] = {L"antigravity-cli", L"antigravity", L"antigravity-ide",
                                         L"antigravity-idea"};
    bool found = false;
    FILETIME newest{};
    for (const wchar_t* product : kProducts) {
        const std::wstring daemon = base + L"\\" + product + L"\\daemon\\";
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((daemon + L"hub_*.json").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            // 只看比已采纳者更新的文件（旧文件全是残留,读了也是白读）
            if (found && CompareFileTime(&fd.ftLastWriteTime, &newest) <= 0) continue;
            AntigravityHub cand;
            // pid 缺失时放行（与官方插件生态同语义）:错文件至多换来一次连接被拒,下轮重探自愈
            if (ReadHubDescriptor(daemon + fd.cFileName, cand) &&
                (cand.pid == 0 || ProcessAlive(cand.pid))) {
                out = std::move(cand);
                newest = fd.ftLastWriteTime;
                found = true;
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return found;
}
} // namespace

// 本文件内部实现（内部链接）：单实例常量、网络监视、WinEvent 钩子、主题读取。
constexpr wchar_t kMainClassName[] = L"QuotaBarHiddenWnd";
constexpr wchar_t kSingleInstName[] = L"QuotaBar_SingleInstance";

// ---------- 网络状态监视（Network List Manager，轻量且仅接收变化事件） ----------
// NetWatch/NetNotifySink 具名于 qb 作用域：与 app.hpp 前向声明保持一致。
class NetNotifySink : public INetworkListManagerEvents {
public:
    NetNotifySink(HWND wnd) : wnd_(wnd) {}
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_INetworkListManagerEvents) {
            *ppv = static_cast<INetworkListManagerEvents*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&ref_); }
    STDMETHODIMP_(ULONG) Release() override {
        ULONG r = InterlockedDecrement(&ref_);
        if (r == 0) delete this;
        return r;
    }
    // 可能来自 COM 工作线程：只投递到 UI 线程（风暴由 Scheduler 合并）
    STDMETHODIMP ConnectivityChanged(NLM_CONNECTIVITY) override {
        PostMessage(wnd_, kMsgNetChange, 0, 0);
        return S_OK;
    }
private:
    HWND wnd_ = nullptr;
    LONG ref_ = 1;
};

class NetWatch {
public:
    bool Start(HWND wnd) {
        INetworkListManager* nlm = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL,
                                      IID_PPV_ARGS(&nlm));
        if (FAILED(hr)) return false;
        IConnectionPointContainer* cpc = nullptr;
        hr = nlm->QueryInterface(IID_PPV_ARGS(&cpc));
        nlm->Release();
        if (FAILED(hr)) return false;
        hr = cpc->FindConnectionPoint(IID_INetworkListManagerEvents, &cp_);
        cpc->Release();
        if (FAILED(hr)) return false;
        sink_ = new NetNotifySink(wnd);
        hr = cp_->Advise(sink_, &cookie_);
        if (FAILED(hr)) {
            sink_->Release();
            sink_ = nullptr;
            cp_->Release();
            cp_ = nullptr;
            return false;
        }
        return true;
    }
    ~NetWatch() {
        if (cp_) {
            if (sink_) cp_->Unadvise(cookie_);
            cp_->Release();
        }
        if (sink_) sink_->Release();
    }
private:
    IConnectionPoint* cp_ = nullptr;
    INetworkListManagerEvents* sink_ = nullptr;
    DWORD cookie_ = 0;
};

// ---------- WinEvent 全屏钩子（§10.3：有限范围、OUTOFCONTEXT、只筛选前台切换） ----------
static HWND g_win_event_wnd = nullptr; // 投递目标（InitHiddenWindow 设置）

static void CALLBACK OnWinEvent(HWINEVENTHOOK, DWORD, HWND hwnd, LONG, LONG, DWORD,
                                DWORD) {
    if (!hwnd) return;
    // 只投递 UI 线程；App 负责复查（含定时复查覆盖 F11 无前台切换的场景）
    static HWND s_last{};
    if (s_last == hwnd) return;
    s_last = hwnd;
    if (g_win_event_wnd) PostMessage(g_win_event_wnd, kMsgFullscreen, 0, 0);
}

// 主题（浅/深）读取：文字颜色"自动"模式依据
static bool AppsUseLightTheme() {
    HKEY hk;
    DWORD v = 1, sz = sizeof(v), type = REG_DWORD;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &hk) == ERROR_SUCCESS) {
        RegQueryValueExW(hk, L"AppsUseLightTheme", nullptr, &type, (BYTE*)&v, &sz);
        RegCloseKey(hk);
    }
    return v != 0;
}

App::App() = default;

App::~App() {
    if (single_mutex_) CloseHandle(single_mutex_);
    if (com_inited_) CoUninitialize();
}

bool App::Init(HINSTANCE hinst) {
    inst_ = hinst;
    SeedRng();
    Log::Init(GetDataDir());
    Log::Write(LogLevel::Info, "app", "QuotaBar 启动");

    // ---- 单实例：命名互斥 + 隐藏窗查找（唤醒已有实例） ----
    HANDLE hmut = CreateMutexW(nullptr, FALSE, kSingleInstName);
    bool already = hmut && GetLastError() == ERROR_ALREADY_EXISTS;
    if (already) {
        // FindWindow 对隐藏顶层窗口不可靠，改用 EnumWindows 按类名匹配；
        // 老实例可能正处于窗口创建前，短时重试覆盖该竞态窗口。
        HWND peer = nullptr;
        for (int attempt = 0; attempt < 10 && !peer; ++attempt) {
            EnumWindows([](HWND h, LPARAM lp) -> BOOL {
                wchar_t cls[64]{};
                GetClassNameW(h, cls, 64);
                if (wcscmp(cls, kMainClassName) == 0) {
                    *(HWND*)lp = h;
                    return FALSE; // 找到即停止
                }
                return TRUE;
            }, (LPARAM)&peer);
            if (!peer) Sleep(100);
        }
        if (peer) PostMessageW(peer, kMsgShowDetail, 0, 0);
        if (hmut) CloseHandle(hmut);
        return false; // main 直接退出，不弹窗
    }
    single_mutex_ = hmut;

    // ---- 配置 / 凭证 / 缓存 ----
    LoadConfig(cfg_);
    // ---- 主题（F1 双主题；ui_theme 支持 0=跟随系统 1=深色 2=浅色 手动覆盖）----
    ApplySystemTheme_();
    last_text_mode_ = cfg_.display.mode != DisplayMode::TrayOnly
                          ? cfg_.display.mode
                          : cfg_.display.last_hud_mode;
    if (last_text_mode_ == DisplayMode::TrayOnly || last_text_mode_ == DisplayMode::Docked)
        last_text_mode_ = DisplayMode::Embed;
    if (cfg_.display.mode != DisplayMode::TrayOnly)
        cfg_.display.last_hud_mode = cfg_.display.mode;
    {
        // secrets 迁移/对齐到账户列表（v1 三段自动映射到同类型账户）
        std::vector<std::string> keys;
        LoadSecrets(cfg_.accounts, keys);
        accounts_.clear();
        for (size_t i = 0; i < cfg_.accounts.size(); ++i) {
            AccountState st;
            st.cfg = cfg_.accounts[i];
            st.key = std::move(keys[i]);
            accounts_.push_back(std::move(st));
        }
    }
    if (GetAutostart() != cfg_.query.autostart) {
        // 注册表与配置漂移：以注册表为准并回写（卸载/被杀都可能留下差异）
        cfg_.query.autostart = GetAutostart();
        config_dirty_ = true;
    }

    // ---- COM（Network List Manager 事件） ----
    if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) com_inited_ = true;

    ProviderIconsInit(); // 原厂图标解码（COM/GDI+ 就绪后；幂等，嵌入条与徽章共用）

    if (!InitHiddenWindow(hinst)) return false;
    LoadStartupState();

    http_ = std::make_unique<HttpClient>();
    if (!http_->Init(hwnd_, kMsgHttpDone, [this](HttpResponse&& r) {
            if (r.account_id == "__probe__") {
                OnProbeResponse_(std::move(r));
                return;
            }
            sched_->OnResponse(std::move(r));
        })) {
        Log::Write(LogLevel::Error, "app", "HTTP 初始化失败");
    }
    sched_ = std::make_unique<Scheduler>();
    sched_->Init(this, http_.get(), hwnd_);

    overlay_ = std::make_unique<Overlay>();
    if (!overlay_->Create(hinst, hwnd_)) {
        Log::Write(LogLevel::Error, "app", "覆盖层窗口创建失败");
    }
    overlay_->SetAdjustEndCallback([this](bool save, const std::optional<DisplayConfig>& next) {
        if (save && next) {
            cfg_.display = *next;
            config_dirty_ = true;
            SaveConfigIfDirty_();
            SyncDraftDisplay(*next); // 显示页草稿同步：防「保存设置」用旧快照拽回位置
            RefreshDisplay();
        }
        tray_->RefreshMenuState();
    });
    overlay_->SetArrangeExitCallback([this]() { SetArrangeMode(false); });

    // 任务栏内嵌槽(display.mode=Embed 时启用;窗口/设备懒建,失败不阻塞其他模式)
    slot_ = std::make_unique<TaskbarSlot>();
    if (!slot_->Create(hinst)) {
        Log::Write(LogLevel::Warn, "app", "任务栏内嵌槽注册失败(嵌入模式不可用)");
    }
    slot_->SetStatusCallback([this](bool degraded, const char* why) {
        if (!tray_) return;
        if (degraded) {
            std::string m = std::string("任务栏内嵌不可用（") + why + "），恢复后自动显示";
            tray_->ShowBubble(L"QuotaBar", Utf8ToWide(m));
        }
        tray_->RefreshMenuState();
    });
    slot_->SetClickCallback([this](bool right_click, const RECT& rc) {
        if (right_click) {
            POINT pt{};
            GetCursorPos(&pt);
            CmdShowContextMenu(pt);
        } else {
            CmdToggleFlyout(rc);
        }
    });
    slot_->SetArrangeCallbacks(
        [this](int dip) {
            cfg_.display.slot_offset_x_dip = std::min(std::max(dip, -200), 200);
            SyncDraftDisplay(cfg_.display);
            if (tray_) tray_->UpdateDetailText();
        },
        [this](int dip) {
            CommitSlotOffsetDip(dip);
            SyncDraftDisplay(cfg_.display);
            if (tray_) tray_->UpdateDetailText();
        },
        [this]() { SetArrangeMode(false); });

    tray_ = std::make_unique<TrayUi>();
    tray_->Init(hinst, hwnd_, this);
    tray_->UpdateTip(TipText_());

    flyout_ = std::make_unique<FlyoutWnd>();
    flyout_->Init(hinst, hwnd_, this);
    reset_popup_ = std::make_unique<notify::ResetPopupWnd>();
    reset_popup_->Init(hinst, [this]() { CmdOpenQuota(); });
    aihot_popup_ = std::make_unique<notify::ResetPopupWnd>();
    aihot_popup_->Init(hinst, [this]() {
        if (flyout_) flyout_->Hide();
        if (tray_) tray_->ShowMainAt(kPageResetMonitor);
    }, [this]() { ConfirmAihotNotice(); });
    SyncGlobalHotkey();

    // Agent 推送（经 `hermes send` 发到手机 IM）：默认关闭，打开后提醒触发点旁路转发
    agent_ = std::make_unique<notify::AgentPusher>();
    agent_->Init(hwnd_, kTimerAgentPoll);
    app_start_mono_ = NowMono();
    SetTimer(hwnd_, kTimerDailyReport, 60 * 1000, nullptr);

    // 网络监视失败静默降级：退避机制兜底（§9.1"没有通知时按退避调度"）
    net_ = std::make_unique<NetWatch>();
    if (!net_->Start(hwnd_)) {
        net_.reset();
        Log::Write(LogLevel::Info, "app", "网络监视不可用，依赖退避调度");
    }

    fs_hook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
                               OnWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
    if (!fs_hook_) Log::Write(LogLevel::Warn, "app", "WinEvent 前台钩子注册失败");

    RefreshDisplay();
    sched_->Start();
    UpdateAihotPopup();

    // 首次运行：打开主窗口额度页（零账户时自动呈现「环境雷达」零配置引导视图）
    if (!cfg_.first_run_done) {
        cfg_.first_run_done = true;
        config_dirty_ = true;
        SaveConfigIfDirty_();
        tray_->ShowMainAt(kPageQuota);
    } else {
        SaveConfigIfDirty_(); // autostart 漂移等任何未落盘变更
    }
    Log::Write(LogLevel::Info, "app", "初始化完成");
    return true;
}

int App::Run() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) { // -1=错误：读未初始化 wParam 无意义，直接退出
        // 浮层或主窗口打开时优先走其按键预翻译（Esc/Enter/Tab/方向键）
        if (flyout_ && flyout_->PreTranslateMessage(&msg)) continue;
        if (tray_ && tray_->PreTranslateMessage(&msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}

// ---------- 隐藏消息中枢窗口 ----------
bool App::InitHiddenWindow(HINSTANCE hinst) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
        App* self = (App*)GetWindowLongPtrW(h, GWLP_USERDATA);
        if (self) return self->HandleMessage(m, w, l);
        return DefWindowProcW(h, m, w, l);
    };
    wc.hInstance = hinst;
    wc.lpszClassName = kMainClassName;
    if (!RegisterClassExW(&wc)) return false;
    hwnd_ = CreateWindowExW(0, kMainClassName, L"QuotaBar", WS_OVERLAPPED,
                            CW_USEDEFAULT, CW_USEDEFAULT, 0, 0,
                            nullptr, nullptr, hinst, nullptr);
    if (!hwnd_) return false;
    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, (LONG_PTR)this);
    g_win_event_wnd = hwnd_;
    taskbar_created_msg_ = RegisterWindowMessageW(L"TaskbarCreated");
    WTSRegisterSessionNotification(hwnd_, NOTIFY_FOR_THIS_SESSION);
    return true;
}

// ---------- 消息处理 ----------
LRESULT App::HandleMessage(UINT m, WPARAM w, LPARAM l) {
    if (m == taskbar_created_msg_) {
        // Explorer 重启：重建托盘图标并重新定位（不重置查询退避，§10.3）
        if (tray_) tray_->RecreateIcon();
        if (overlay_) overlay_->OnTaskbarCreated();
        if (slot_) slot_->OnTaskbarCreated(); // 嵌入槽整窗重建(detach→rebuild→attach)
        return 0;
    }
    switch (m) {
        case WM_TIMER: {
            UINT_PTR id = w;
            if (id == kTimerSched) {
                if (sched_) sched_->OnTimer();
            } else if (id == kTimerFsCheck) {
                KillTimer(hwnd_, id);
                if (overlay_) overlay_->OnFullscreenCheck();
            } else if (id == kTimerSlotPoll) {
                if (slot_) slot_->Poll();
            } else if (id == kTimerAgentPoll) {
                // Agent 推送子进程轮询：排水/查退出/超时（仅发送在途时由推送器自管起停）
                if (agent_) agent_->Tick();
            } else if (id == kTimerDailyReport) {
                CheckDailyReport_();
            } else if (id == kExitDrainTimer) {
                // 退出收尾：等待在途 HTTP 取消回调清空（Pump 负责释放事件体）
                if (http_ && http_->Pending() && NowMono() < exit_deadline_mono_) {
                    // 继续等待
                } else {
                    KillTimer(hwnd_, kExitDrainTimer);
                    if (http_) http_->Finalize(); // 对象保留到进程退出，残余消息由 Pump 安全处理
                    DestroyWindow(hwnd_);
                }
            } else if (id >= 1000 && http_) {
                http_->OnTimer(id);
            }
            return 0;
        }
        case kMsgHttpDone:
            if (http_) http_->Pump((void*)l); // Pump 负责释放（http_ 保持存活至进程退出）
            return 0;
        case kMsgTrayNotify:
            if (tray_) tray_->OnNotify((WORD)w, l);
            return 0;
        case kMsgFullscreen:
            FullscreenEvent();
            return 0;
        case kMsgNetChange:
            if (sched_) sched_->OnNetworkChange();
            return 0;
        case kMsgShowDetail:
            // 第二实例请求：显示详情并置前
            if (tray_) {
                tray_->ShowDetail();
                HWND dh = tray_->detail_hwnd();
                if (dh) {
                    ShowWindow(dh, SW_SHOW);
                    SetForegroundWindow(dh);
                }
            }
            return 0;
        case kMsgToggleFlyout:
            CmdToggleFlyoutAuto();
            return 0;
        case WM_HOTKEY:
            if (w == kHotkeyPeek) {
                CmdToggleFlyoutAuto();
                return 0;
            }
            return DefWindowProcW(hwnd_, m, w, l);

        case WM_WTSSESSION_CHANGE:
            if (w == WTS_SESSION_LOCK) {
                if (sched_) sched_->OnSessionLock();
            } else if (w == WTS_SESSION_UNLOCK) {
                if (sched_) sched_->OnSessionUnlock();
                RefreshDisplay();
            }
            return 0;
        case WM_POWERBROADCAST:
            if (w == PBT_APMSUSPEND) {
                if (sched_) sched_->OnSuspend();
                return TRUE;
            }
            if (w == PBT_APMRESUMEAUTOMATIC || w == PBT_APMRESUMECRITICAL) {
                if (sched_) sched_->OnResume();
                RefreshDisplay();
                return TRUE;
            }
            return TRUE;
        case WM_DISPLAYCHANGE:
            if (overlay_) overlay_->OnDisplayChange();
            if (overlay_) overlay_->OnFullscreenCheck();
            if (slot_) slot_->OnDisplayChange();
            return 0;
        case WM_THEMECHANGED:
            ApplySystemTheme_(); // 颜色自动模式随主题重建
            RefreshDisplay();
            return 0;
        case WM_SETTINGCHANGE:
            // 主题色/个性化变化（Appearance 变化也可能带 ImmersiveColorSet）
            if (l && wcscmp((const wchar_t*)l, L"ImmersiveColorSet") == 0) {
                ApplySystemTheme_();
                RefreshDisplay();
            }
            return 0;

        case WM_CLOSE:
            if (!shutting_down_) BeginShutdown();
            return 0;
        case WM_ENDSESSION:
            if (w && !shutting_down_) BeginShutdown();
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            return DefWindowProcW(hwnd_, m, w, l);
    }
}

// ---------- 生命周期收尾 ----------
void App::BeginShutdown() {
    shutting_down_ = true;
    Log::Write(LogLevel::Info, "app", "退出中");
    KillTimer(hwnd_, kTimerSched);
    KillTimer(hwnd_, kTimerFsCheck);
    KillTimer(hwnd_, kTimerSlotPoll);
    KillTimer(hwnd_, kTimerDailyReport);
    if (agent_) { agent_->Shutdown(); agent_.reset(); } // 终止在途的推送子进程
    if (fs_hook_) { UnhookWinEvent(fs_hook_); fs_hook_ = nullptr; }
    if (hotkey_registered_) {
        UnregisterHotKey(hwnd_, kHotkeyPeek);
        hotkey_registered_ = false;
    }
    WTSUnRegisterSessionNotification(hwnd_);
    if (net_) { net_.reset(); }
    if (reset_popup_) { reset_popup_->Shutdown(); reset_popup_.reset(); }
    if (aihot_popup_) { aihot_popup_->Shutdown(); aihot_popup_.reset(); }
    if (flyout_) { flyout_->Shutdown(); flyout_.reset(); }
    if (slot_) { slot_->Destroy(); slot_.reset(); }
    if (tray_) tray_->Shutdown();
    if (overlay_) overlay_->Destroy();
    SaveCacheNow(true);
    SaveHistoryNow(true);
    if (config_dirty_) {
        SaveConfig(cfg_);
        config_dirty_ = false;
    }
    Log::Shutdown();
    if (http_) {
        http_->Shutdown();          // 取消在途请求；回调仍会入队
        exit_deadline_mono_ = NowMono() + 2000;
        SetTimer(hwnd_, kExitDrainTimer, 30, nullptr); // 短轮询收尾（一次性）
    } else {
        DestroyWindow(hwnd_);
    }
}

// ---------- 快照与启动加载 ----------
ProviderSnapshot* App::FindSnap(const std::string& account_id) {
    for (auto& a : accounts_)
        if (a.cfg.id == account_id) return &a.snap;
    return nullptr;
}
std::string App::GetKey(const AccountConfig& acc) {
    if (acc.type == AccountType::Codex) {
        // codex 免密直连：令牌只读 ~/.codex/auth.json（Codex CLI 维护刷新）
        std::string tok, acc_id;
        return ReadCodexAuth(tok, acc_id) ? tok : "";
    }
    if (ProviderOpsOf(acc.type).local_hub) {
        // antigravity 本机直连：CSRF 令牌即请求凭证,每次现场读 hub 描述文件（未运行 → 空）
        AntigravityHub hub;
        return FindAntigravityHub(hub) ? hub.csrf_token : "";
    }
    for (const auto& a : accounts_)
        if (a.cfg.id == acc.id) return a.key;
    return {};
}
std::string App::GetEndpointBase(const AccountConfig& acc) {
    if (!ProviderOpsOf(acc.type).local_hub) return {};
    AntigravityHub hub;
    if (!FindAntigravityHub(hub)) return {};
    return "http://127.0.0.1:" + std::to_string(hub.http_port);
}
std::string App::GetAccountId(const AccountConfig& acc) {
    if (acc.type != AccountType::Codex) return {};
    std::string tok, acc_id;
    ReadCodexAuth(tok, acc_id);
    return acc_id;
}
bool App::CodexAuthReady() const {
    std::string tok, acc_id;
    return ReadCodexAuth(tok, acc_id) && !tok.empty();
}
bool App::AntigravityHubReady() const {
    AntigravityHub hub;
    return FindAntigravityHub(hub);
}

void App::LoadStartupState() {
    // 快照初始化：配置了 Key → 查询中；未配置 → 待配置
    auto seed = [&](AccountState& st) {
        const bool local_hub = ProviderOpsOf(st.cfg.type).local_hub;
        // 无 Key 类（codex/antigravity）的凭证现场读本机凭证源,不取存储密钥
        std::string key = ProviderUsesApiKey(st.cfg.type) ? st.key : GetKey(st.cfg);
        st.snap.provider_id = ProviderIdOf(st.cfg.type);
        st.snap.account_id = st.cfg.id;
        // 无 Key 类凭证版本固定 1（无换 Key 语义）。antigravity 恒视为已配置:hub 未运行
        // 也要进入调度,由 StartFetch 的缺源分支短周期重探（否则启动后才开 Antigravity
        // 的用户永远等不到数据）
        st.snap.credential_revision = key.empty() && !local_hub ? 0 : st.cfg.cred_rev;
        st.snap.status = key.empty() ? FetchStatus::Unconfigured : FetchStatus::Fetching;
        st.snap.error_text.clear();
    };
    for (auto& st : accounts_) seed(st);

    // 用量历史（A 迭代）：磁盘加载 + 按保留期截断（账户隔离沿用 account_id 键）
    UsageHistory hist;
    if (LoadHistory(hist)) {
        hist.Purge(NowUnix());
        history_ = std::move(hist);
    }
    // codex 历史身份校验：进程关闭期间切换过 ChatGPT 账户 → 旧段立即丢弃，
    // 不等首次采样才切段（否则旧账户曲线会在 UI 里多停留一个查询周期）
    for (const auto& st : accounts_) {
        if (st.cfg.type != AccountType::Codex) continue;
        std::string idk = Fnv1a64Hex(GetAccountId(st.cfg));
        if (idk.empty()) continue;
        auto it = std::find_if(history_.accounts.begin(), history_.accounts.end(),
                               [&](const AccountHistory& h) {
                                   return h.account_id == st.cfg.id &&
                                          !h.identity_key.empty() &&
                                          h.identity_key != idk;
                               });
        if (it != history_.accounts.end()) {
            history_.accounts.erase(it);
            history_dirty_ = true;
            Log::Write(LogLevel::Info, "history",
                       "codex 历史身份与 auth.json 不一致，丢弃旧段");
        }
    }

    CacheData cache;
    if (!LoadCache(cache)) return;
    aihot_notified_ = std::move(cache.aihot_notified);
    aihot_pending_ = std::move(cache.aihot_pending);
    daily_report_last_date_ = std::move(cache.daily_report_last_date);
    // 凭证版本匹配才采用缓存（跨账户隔离：换 Key 后旧数据不得出现）
    for (auto& cs : cache.items) {
        if (cs.account_id.empty()) continue;
        for (auto& st : accounts_) {
            if (st.cfg.id != cs.account_id) continue;
            if (st.snap.credential_revision == 0) break; // 未配置：不进旧缓存
            if (cs.credential_revision != st.cfg.cred_rev) break;
            if (cs.provider_id != ProviderIdOf(st.cfg.type)) break;
            const FetchStatus initial_status = st.snap.status;
            st.snap = cs; // from_cache=true → 显示 †（§9.3）
            // 本机 hub（antigravity）启动时若 hub 未运行：缓存里可能是上次退出前的 Ok，
            // 立即对齐为 Unconfigured（「未运行」）或 Paused，避免开机头几秒误显「正常」绿灯，
            // 同时保留 windows / last_success_at_utc 与 from_cache=true 供离线展示旧值
            if (ProviderOpsOf(st.cfg.type).local_hub &&
                initial_status == FetchStatus::Unconfigured) {
                st.snap.status =
                    cfg_.query.pause ? FetchStatus::Paused : FetchStatus::Unconfigured;
                st.snap.http_status = 0;
                st.snap.error_text.clear();
            }
            break;
        }
    }
}

// ---------- 账户管理 ----------
AccountState* App::FindAccount(const std::string& id) {
    for (auto& a : accounts_)
        if (a.cfg.id == id) return &a;
    return nullptr;
}
std::string App::GetAccountKey(const std::string& id) const {
    for (const auto& a : accounts_)
        if (a.cfg.id == id) return a.key;
    return {};
}
bool App::AddAccount(AccountType type, const std::wstring& alias_w, const std::string& key) {
    if (ProviderSingleCard(type) && cfg_.HasType(type)) return false; // 凭证源全机唯一
    AccountState st;
    st.cfg.id = "acc" + std::to_string(++cfg_.account_seq);
    st.cfg.type = type;
    st.cfg.alias = WideToUtf8(TrimW(alias_w));
    if (st.cfg.alias.empty()) st.cfg.alias = ProviderDefaultAlias(type);
    st.cfg.enabled = true;
    st.cfg.card_visible = true;
    st.cfg.hud_pinned = true;
    st.cfg.cred_rev = 1; // 新建账户 = v1 凭证
    if (ProviderUsesApiKey(type)) st.key = Trim(key);
    st.snap.provider_id = ProviderIdOf(type);
    st.snap.account_id = st.cfg.id;
    accounts_.push_back(std::move(st));
    SyncCfgAccounts_();
    config_dirty_ = true;
    if (!SaveConfigIfDirty_()) config_dirty_ = true;
    SaveSecretsNow();
    sched_->OnAccountChanged(accounts_.back().cfg.id);
    SaveCacheNow(true); // 清掉可能残留的旧缓存语义
    RefreshDisplay();
    Log::Write(LogLevel::Info, "accounts", "新增账户 " + accounts_.back().cfg.id);
    return true;
}
bool App::RemoveAccount(const std::string& id) {
    auto it = std::find_if(accounts_.begin(), accounts_.end(),
                           [&](const AccountState& a) { return a.cfg.id == id; });
    if (it == accounts_.end()) return false;
    accounts_.erase(it);
    // 通知跟踪与历史一并丢弃（id 永不复用，历史无回归价值）
    notify_.erase(std::remove_if(notify_.begin(), notify_.end(),
                                 [&](const notify::AccountNotifyTrack& t) { return t.id == id; }),
                  notify_.end());
    history_.accounts.erase(std::remove_if(history_.accounts.begin(),
                                           history_.accounts.end(),
                                           [&](const AccountHistory& h) {
                                               return h.account_id == id;
                                           }),
                            history_.accounts.end());
    history_dirty_ = true;
    cfg_.accounts.clear();
    for (const auto& a : accounts_) cfg_.accounts.push_back(a.cfg);
    config_dirty_ = true;
    SaveConfigIfDirty_();
    SaveSecretsNow();
    SaveCacheNow(true); // 旧账户缓存立即移除
    sched_->OnSettingsChanged();
    RefreshDisplay();
    Log::Write(LogLevel::Info, "accounts", "删除账户 " + id);
    return true;
}
App::AccountCommit App::UpdateAccount(const std::string& id, const std::wstring& alias_w,
                                      const std::string& key) {
    AccountState* st = FindAccount(id);
    if (!st) return AccountCommit::NoChange;
    std::string alias = WideToUtf8(TrimW(alias_w));
    if (!ProviderUsesApiKey(st->cfg.type)) {
        // 无 Key 类（codex/antigravity）：只改别名（凭证由本机凭证源提供）
        if (alias == st->cfg.alias) return AccountCommit::NoChange;
        st->cfg.alias = alias;
        config_dirty_ = true;
        if (!SaveConfigIfDirty_()) return AccountCommit::IoError; // 别名未持久化，如实上报
        RefreshDisplay();
        return AccountCommit::Ok;
    }
    bool key_changed = Trim(key) != st->key;
    bool alias_changed = !alias.empty() && alias != st->cfg.alias;
    if (!key_changed && !alias_changed) return AccountCommit::NoChange;
    if (key_changed) ++st->cfg.cred_rev;
    if (!alias.empty()) st->cfg.alias = alias;
    if (key_changed) {
        st->key = Trim(key);
        // 凭证版本隔离：换 Key 后清空旧账户历史与重置跟踪，防止新 Key 首次查询误报「额度已恢复」
        notify_.erase(std::remove_if(notify_.begin(), notify_.end(),
                                     [&](const notify::AccountNotifyTrack& t) {
                                         return t.id == id;
                                     }),
                      notify_.end());
        history_.accounts.erase(std::remove_if(history_.accounts.begin(),
                                               history_.accounts.end(),
                                               [&](const AccountHistory& h) {
                                                   return h.account_id == id;
                                               }),
                                history_.accounts.end());
        history_dirty_ = true;
    }
    SyncCfgAccounts_();
    config_dirty_ = true;
    bool cfg_ok = SaveConfigIfDirty_();
    if (!SaveSecretsNow() || !cfg_ok) return AccountCommit::IoError;
    if (key_changed) sched_->OnAccountChanged(id);
    SaveCacheNow(true);
    RefreshDisplay();
    return AccountCommit::Ok;
}
bool App::SetAccountEnabled(const std::string& id, bool on) {
    AccountState* st = FindAccount(id);
    if (!st || st->cfg.enabled == on) return true;
    st->cfg.enabled = on;
    SyncCfgAccounts_();
    config_dirty_ = true;
    bool ok = SaveConfigIfDirty_();
    sched_->OnSettingsChanged();
    RefreshDisplay();
    return ok;
}
bool App::SetAccountVisible(const std::string& id, bool on) {
    AccountState* st = FindAccount(id);
    if (!st || st->cfg.card_visible == on) return true;
    st->cfg.card_visible = on;
    SyncCfgAccounts_();
    config_dirty_ = true;
    bool ok = SaveConfigIfDirty_();
    RefreshDisplay();
    return ok;
}
bool App::SetAccountScope(const std::string& id, AccountScope scope) {
    AccountState* st = FindAccount(id);
    if (!st || st->cfg.Scope() == scope) return true;
    const bool was_enabled = st->cfg.enabled;
    st->cfg.SetScope(scope);
    SyncCfgAccounts_();
    config_dirty_ = true;
    bool ok = SaveConfigIfDirty_();
    if (was_enabled != st->cfg.enabled) {
        sched_->OnSettingsChanged();
        UpdateAihotPopup();
    }
    RefreshDisplay();
    return ok;
}
bool App::SetAccountAlertPct(const std::string& id, int pct) {
    AccountState* st = FindAccount(id);
    if (!st) return true;
    if (pct != 0 && pct != 1 && (pct < 5 || pct > 95)) return true; // 口径外值拒绝
    if (st->cfg.alert_pct == pct) return true;
    st->cfg.alert_pct = pct;
    // 换阈值即重置滞回：新阈值下允许立刻按新口径判断
    notify::AccountNotifyTrack* tr = FindTrack_(id);
    if (tr) {
        tr->below_fired = false;
        for (auto& wt : tr->windows) wt.below_fired = false;
    }
    SyncCfgAccounts_();
    config_dirty_ = true;
    bool ok = SaveConfigIfDirty_();
    RefreshDisplay();
    Log::WriteF(LogLevel::Info, "notify", "%s 阈值改为 %d", id.c_str(), pct);
    return ok;
}
bool App::SetAccountAlertCny(const std::string& id, double cny) {
    AccountState* st = FindAccount(id);
    if (!st) return true;
    double norm = cny < 0.0 ? -1.0 : (cny == 0.0 ? 0.0 : std::min(std::max(cny, 0.5), 99999.0));
    if (std::fabs(st->cfg.alert_cny - norm) < 0.005) return true;
    st->cfg.alert_cny = norm;
    if (norm >= 0.0 && st->cfg.alert_pct == 1) st->cfg.alert_pct = 0; // 清理旧关闭位
    notify::AccountNotifyTrack* tr = FindTrack_(id);
    if (tr) tr->below_fired = false;
    SyncCfgAccounts_();
    config_dirty_ = true;
    bool ok = SaveConfigIfDirty_();
    RefreshDisplay();
    Log::WriteF(LogLevel::Info, "notify", "%s 金额阈值改为 %.2f", id.c_str(), norm);
    return ok;
}
bool App::MoveAccountOrder(const std::string& id, int vis_to) {
    // 找到该账户在活动序列（enabled）中的当前位置，再按目标位整体重排（暂停卡原位保留）
    std::vector<size_t> vis;
    size_t from_pos = SIZE_MAX;
    for (size_t i = 0; i < accounts_.size(); ++i) {
        if (!accounts_[i].cfg.enabled) continue;
        if (accounts_[i].cfg.id == id) from_pos = vis.size();
        vis.push_back(i);
    }
    if (from_pos == SIZE_MAX || vis.size() < 2) return true;
    // secrets.dat v2 按 accounts 序逐段存取——重排后必须立即按"账户↔密钥"原关联
    // 重写，否则下次启动按新顺序映射会张冠李戴（实测排序→重启后密钥错位）
    std::vector<std::pair<std::string, std::string>> key_by_id;
    for (const auto& a : accounts_) key_by_id.push_back({a.cfg.id, a.key});
    MoveVisibleInVector(accounts_, from_pos, vis_to,
                        [](const AccountState& a) { return a.cfg.enabled; });
    for (auto& a : accounts_)
        for (const auto& kv : key_by_id)
            if (kv.first == a.cfg.id) a.key = kv.second;
    SyncCfgAccounts_();
    config_dirty_ = true;
    bool ok = SaveConfigIfDirty_();
    // 与新账户序对齐重写（密钥按 id 关联不变）；失败时密钥对位未落盘，UI 必须回显
    if (!SaveSecretsNow()) ok = false;
    RefreshDisplay();
    Log::WriteF(LogLevel::Info, "accounts", "%s 排序移至可见位 %d（secrets 已按新序重写）",
                id.c_str(), vis_to);
    return ok;
}
void App::SyncCfgAccounts_() {
    cfg_.accounts.clear();
    for (const auto& a : accounts_) cfg_.accounts.push_back(a.cfg);
}

// ---------- 数据变化 → 界面 ----------
void App::OnSnapshotsChanged(bool cache_dirty) {
    if (cache_dirty) {
        cache_dirty_ = true;
        SaveCacheNow(false); // 内部按 ≥15 分钟合并
        RecordHistoryNewData(); // 成功快照 → 历史采样（内部按 ≥5 分钟合并落盘）
    }
    RefreshDisplay();
    // 每次成功/失败也会更新托盘提示
    if (tray_) tray_->UpdateTip(TipText_());
    if (cache_dirty) CheckDailyReport_();
}

// ---------- 用量历史（A 迭代 2026-09-15；codex 身份锚入盘 2026-09-22） ----------
void App::RecordHistoryNewData() {
    int64_t now_utc = NowUnix();
    bool any = false;
    for (auto& a : accounts_) {
        if (a.snap.status != FetchStatus::Ok || a.snap.from_cache ||
            a.snap.last_success_at_utc == 0)
            continue;
        // codex 身份锚：ChatGPT Account Id 哈希（读取 auth.json，与本次查询同一账户）。
        // 锚不上（auth_mode 非 chatgpt/缺 account_id）→ 不采样，沿用旧的保守口径；
        // 锚上但与已存键不同 → 整段清空重记（cred_rev 隔离的同口径延伸）。
        std::string idk;
        if (a.cfg.type == AccountType::Codex) {
            idk = Fnv1a64Hex(GetAccountId(a.cfg));
            if (idk.empty()) continue;
        }
        AccountHistory* h = history_.Find(a.cfg.id);
        if (!h) {
            AccountHistory nh;
            nh.account_id = a.cfg.id;
            history_.accounts.push_back(std::move(nh));
            h = &history_.accounts.back();
        }
        if (!idk.empty() && ApplyIdentityKey(*h, idk))
            Log::Write(LogLevel::Info, "history",
                       "codex 账户身份变化，历史序列已重置");
        RecordSnapshotSamples(*h, a.cfg, a.snap, now_utc);
        any = true;
    }
    if (any) {
        history_.Purge(now_utc);
        history_dirty_ = true;
        SaveHistoryNow(false); // ≥5 分钟合并
    }
}
void App::SaveHistoryNow(bool force) {
    if (!history_dirty_ && !force) return;
    int64_t now = NowMono();
    if (!force && now - last_history_save_mono_ < 5 * 60 * 1000) return; // ≥5 分钟合并
    if (SaveHistory(history_)) {
        history_dirty_ = false;
        last_history_save_mono_ = now;
    }
}
void App::ApplySystemTheme_() {
    // ui_theme:0=跟随系统 1=深色 2=浅色（手动覆盖时系统切换不再倒戈）
    const bool dark = cfg_.ui_theme == 1 ? true
                      : cfg_.ui_theme == 2 ? false
                                           : !AppsUseLightTheme();
    theme::SetUiTheme(dark);
    theme::EnableDarkSystemChrome();
    if (tray_ && tray_->detail_hwnd()) {
        HWND dh = tray_->detail_hwnd();
        theme::ApplyUiThemeToWindow(dh);
        InvalidateRect(dh, nullptr, FALSE);
        // EDIT 子控件只在自身失效时才重新发 WM_CTLCOLOR* 查询背景刷，
        // 主题切换后必须逐个强制重绘，否则输入框残留旧主题底色（实测）
        EnumChildWindows(dh, [](HWND h, LPARAM) -> BOOL {
            InvalidateRect(h, nullptr, TRUE);
            return TRUE;
        }, 0);
    }
    if (flyout_) flyout_->ApplyTheme();
    if (reset_popup_) reset_popup_->ApplyTheme();
    if (aihot_popup_) aihot_popup_->ApplyTheme();
}
bool App::SetUiThemeMode(int mode) {
    if (mode < 0 || mode > 2) return true;
    if (cfg_.ui_theme == mode) return true;
    cfg_.ui_theme = mode;
    config_dirty_ = true;
    bool ok = SaveConfigIfDirty_();
    ApplySystemTheme_();
    Log::WriteF(LogLevel::Info, "app", "ui theme mode -> %d", mode);
    return ok;
}
bool App::Notify_(const wchar_t* title, const std::wstring& body, notify::ToastStyle style) {
    // Toast 优先（Win11 原生通知中心）；AUMID 捷径缺失/系统关闭通知 → 托盘气球兜底
    if (notify::EnsureToastShortcut() &&
        notify::ShowToast(notify::kAumid, title, body, style)) {
        return true;
    }
    const bool audible = style != notify::ToastStyle::Silent;
    if (tray_) tray_->ShowBubble(title, body, audible);
    return false;
}
notify::AccountNotifyTrack* App::FindTrack_(const std::string& id) {
    for (auto& t : notify_)
        if (t.id == id) return &t;
    notify::AccountNotifyTrack t;
    t.id = id;
    notify_.push_back(std::move(t));
    return &notify_.back();
}

void App::SaveCacheNow(bool force) {
    if (!cache_dirty_ && !force) return;
    int64_t now = NowMono();
    if (!force && last_cache_save_mono_ > 0 && now - last_cache_save_mono_ < 15 * 60 * 1000)
        return; // 首次立即落盘，此后合并 ≥15 分钟
    CacheData c;
    c.saved_at_utc = NowUnix();
    std::erase_if(aihot_notified_, [&](const auto& entry) { return entry.second <= c.saved_at_utc; });
    c.aihot_notified = aihot_notified_;
    c.aihot_pending = aihot_pending_;
    c.daily_report_last_date = daily_report_last_date_;
    // 未配置/无成功数据的快照不落盘（避免把"待配置"当缓存）。Codex 不入盘（免密直连云端，
    // 启动即可刷新且换 ChatGPT 账户时旧快照不得冒充）；Antigravity（local_hub）允许落盘——
    // 电脑重启或关闭 Antigravity 后仍可显示上次额度并标 †（旧数据），启动 hub 后 ~60s 自动刷新。
    for (const auto& a : accounts_) {
        if (!ProviderUsesApiKey(a.cfg.type) && !ProviderOpsOf(a.cfg.type).local_hub) continue;
        if (a.snap.last_success_at_utc > 0) c.items.push_back(a.snap);
    }
    if (!c.items.empty() || !c.aihot_notified.empty() || !c.aihot_pending.empty() ||
        !c.daily_report_last_date.empty() || cache_dirty_) {
        if (SaveCache(c)) {
            cache_dirty_ = false;
            last_cache_save_mono_ = now;
        }
    }
}

bool App::SaveSecretsNow() {
    std::vector<AccountConfig> accs;
    std::vector<std::string> keys;
    for (const auto& a : accounts_) {
        accs.push_back(a.cfg);
        keys.push_back(a.key);
    }
    if (!SaveSecrets(accs, keys)) {
        Log::Write(LogLevel::Error, "secrets", "密钥保存失败");
        return false;
    }
    return true;
}

std::vector<DetailCard> App::DetailCards(bool active_only) const {
    return BuildDetailCards(AccountViews(active_only, false), NowUnix(),
                            cfg_.EffectiveIntervalSec(), &history_);
}

std::vector<AccountView> App::AccountViews(bool enabled_only, bool visible_only) const {
    std::vector<AccountView> out;
    for (const auto& a : accounts_) {
        if (enabled_only && !a.cfg.enabled) continue;
        if (visible_only && !a.cfg.card_visible) continue;
        out.push_back({&a.cfg, &a.snap});
    }
    return out;
}

std::vector<AccountView> App::HudAccountViews() const {
    std::vector<AccountView> out;
    for (const auto& a : accounts_) {
        if (a.cfg.enabled && a.cfg.hud_pinned) out.push_back({&a.cfg, &a.snap});
    }
    return out;
}

bool App::AccountHasTrendFor(const std::string& id) const {
    const AccountState* st = nullptr;
    for (const auto& a : accounts_)
        if (a.cfg.id == id) { st = &a; break; }
    if (!st) return false;
    return AccountHasTrend(history_, st->cfg, st->snap);
}

// ---------- 显示刷新 ----------
void App::RefreshDisplay() {
    if (!overlay_ && !slot_) return;
    const bool embed = cfg_.display.mode == DisplayMode::Embed;
    DisplayOptions opt;
    // 内嵌条固定单行（运行时强制，不改持久 two_lines 配置）
    opt.two_lines = embed ? false : cfg_.display.two_lines;
    // 自动字色:内嵌文字底色是任务栏主题表面(深色任务栏→白字),与浮窗(壁纸底色)相反
    opt.dark_text = cfg_.display.text_color_mode == 2 ||
                    (cfg_.display.text_color_mode == 0 &&
                     (embed ? AppsUseLightTheme() : !AppsUseLightTheme()));
    opt.low_percent_threshold = cfg_.notify.kimi_threshold_pct;
    opt.low_money_cny = cfg_.notify.deepseek_threshold_cny;
    opt.low_quota_color = cfg_.display.low_quota_color;
    opt.brand_color_names = cfg_.display.brand_color_names;
    opt.embed_show_windows = cfg_.display.embed_show_windows;
    // 常驻条/圆环成员 = 钉在任务栏的活动账户（仅面板/暂停不占常驻条）
    std::vector<AccountView> live = HudAccountViews();
    DisplayModel model = BuildDisplayModel(live, opt, NowUnix(), NowMono(),
                                           cfg_.EffectiveIntervalSec());
    if (embed) {
        // 嵌入期浮窗整体抑制：TaskbarCreated/DisplayChange/DPI 等事件路径的
        // Relayout 不得再点亮浮窗（每次都 Hide：即使状态失配也按窗口实际可见性纠正）
        if (overlay_) {
            overlay_->SetSuppressed(true);
            overlay_->Hide();
        }
        if (slot_) {
            // 嵌入两行：第一行账户别名，第二行额度（列对齐）；叠加待发生 AIHOT 平台重置预告
            const int64_t now_u = NowUnix();
            std::vector<EmbedRowItem> rows =
                BuildEmbedItems(live, opt, now_u, NowMono(), cfg_.EffectiveIntervalSec());
            if (sched_) {
                for (auto& r : rows) {
                    if (auto ev = FindActiveAihotAnnouncement(sched_->AihotFeeds(), r.type, now_u)) {
                        r.reset_soon = true;
                        r.weekly_reset_soon = true;
                        r.reset_badge = L"有重置预告";
                        std::wstring line_s = L"AIHOT · " + Utf8ToWide(ev->label);
                        if (!ev->time_text.empty())
                            line_s += L"（" + Utf8ToWide(ev->time_text) + L"）";
                        if (!r.reset_tip.empty()) r.reset_tip += L"\n";
                        r.reset_tip += line_s;
                    }
                }
            }
            slot_->Update(rows, cfg_.display, opt.dark_text);
        }
        SetTimer(hwnd_, kTimerSlotPoll, 1000, nullptr); // 幂等：嵌入期常开
    } else if (cfg_.display.mode == DisplayMode::Rings) {
        if (overlay_) overlay_->SetSuppressed(false);
        KillTimer(hwnd_, kTimerSlotPoll);
        if (slot_) slot_->Deactivate();
        std::vector<RingItem> rings =
            BuildRingItems(live, opt, NowUnix(), NowMono(), cfg_.EffectiveIntervalSec());
        overlay_->UpdateRings(rings, cfg_.display, false);
    } else {
        if (overlay_) overlay_->SetSuppressed(false);
        KillTimer(hwnd_, kTimerSlotPoll);
        if (slot_) slot_->Deactivate();
        if (overlay_) overlay_->Update(model, cfg_.display);
    }
    if (tray_) {
        tray_->UpdateTip(TipText_());
        tray_->UpdateDetailText();
    }
    if (flyout_) flyout_->Refresh();
}

// ---------- 托盘提示（单行摘要） ----------
std::wstring App::TipText_() const {
    // 由显示模型文本直接拼接：与常驻一致、不含颜色
    DisplayOptions opt;
    opt.two_lines = false;
    opt.dark_text = false;
    DisplayModel m = BuildDisplayModel(HudAccountViews(), opt, NowUnix(), NowMono(),
                                       cfg_.EffectiveIntervalSec());
    std::wstring tip;
    for (const auto& line : m.lines) {
        if (!tip.empty()) tip += L" | ";
        for (const auto& seg : line) tip += seg.text;
    }
    if (tip.empty()) tip = L"QuotaBar";
    return tip;
}

// ---------- 全屏事件 ----------
void App::FullscreenEvent() {
    if (overlay_) overlay_->OnFullscreenCheck();
    // F11 等切换不产生前台事件：一次性复查覆盖（§10.3）
    SetTimer(hwnd_, kTimerFsCheck, 2000, nullptr);
}

// ---------- 命令实现 ----------
void App::CmdRefreshAll() {
    // 逐账户触发并汇总拒绝原因：刷新被节流/限频/未配置时不再静默（第十一轮用户
    // 反馈"点了没反应"）。窗口开着走窗内回显条；窗口关着回落托盘气泡。
    std::vector<ManualKick> kicks;
    kicks.reserve(accounts_.size());
    int retry_max = 0;
    for (const auto& a : accounts_) {
        int ra = 0;
        kicks.push_back(sched_->RequestManual(a.cfg.id, &ra));
        retry_max = std::max(retry_max, ra);
    }
    ManualKickSummary sum = SummarizeManualKicks(kicks);
    sum.retry_after_sec = retry_max;
    int kind = 0;
    std::wstring text;
    ManualKickEchoText(sum, &kind, &text);
    if (tray_) tray_->ShowEcho(kind, text);
    if (flyout_) flyout_->ShowEcho(kind ? kEchoOk : kEchoInfo, text);
    if (tray_) tray_->RefreshMenuState();
}
void App::CmdToggleFlyout(const RECT& anchor_rc) {
    if (flyout_) flyout_->Toggle(anchor_rc);
}
void App::CmdToggleFlyoutAuto() {
    RECT anchor{};
    if (slot_ && slot_->ScreenRect(anchor)) {
        CmdToggleFlyout(anchor);
        return;
    }
    CmdToggleFlyout(RECT{});
}
void App::CmdShowContextMenu(POINT screen_pt) {
    if (flyout_) flyout_->Hide();
    if (tray_) tray_->ShowContextMenu(screen_pt);
}
void App::SyncGlobalHotkey() {
    if (!hwnd_) return;
    if (hotkey_registered_) {
        UnregisterHotKey(hwnd_, kHotkeyPeek);
        hotkey_registered_ = false;
    }
    if (!cfg_.query.hotkey_enabled) return;
    hotkey_registered_ = RegisterHotKey(hwnd_, kHotkeyPeek, MOD_ALT | MOD_NOREPEAT, 'Q') != FALSE;
    if (!hotkey_registered_) {
        Log::Write(LogLevel::Warn, "app", "全局热键 Alt+Q 注册失败（可能已被其他程序占用）");
    }
}
void App::CmdToggleDetail() {
    if (flyout_) flyout_->Hide();
    if (tray_) tray_->ToggleDetail();
}
void App::OnAihotMonitorChanged(const AihotResetSource& source, const AihotResetFeed& feed) {
    if (tray_ && tray_->page() == kPageResetMonitor) tray_->UpdateDetailText();
    if (feed.status == AihotFetchStatus::Ready) RefreshDisplay();
    if (!cfg_.notify.aihot_reset_reminder || cfg_.query.pause ||
        feed.status != AihotFetchStatus::Ready || !feed.snapshot) return;

    const auto active_views = AccountViews(true, false);
    if (!ShouldNotifyAihotSource(source, active_views)) return;

    const auto announcements = TakeNewAihotAnnouncements(source, *feed.snapshot, aihot_notified_,
                                                         NowUnix());
    if (announcements.empty()) return;
    const std::string quota_hint = FormatAihotAccountQuotaHint(source, active_views);
    for (const auto& event : announcements) {
        auto notice = MakeAihotPendingNotice(source, event, quota_hint);
        if (std::any_of(aihot_pending_.begin(), aihot_pending_.end(),
                        [&](const AihotPendingNotice& old) { return old.key == notice.key; })) continue;
        AgentNotify_(Utf8ToWide(notice.title).c_str(), Utf8ToWide(notice.body),
                     /*high_priority=*/true);
        aihot_pending_.push_back(std::move(notice));
    }
    cache_dirty_ = true;
    SaveCacheNow(true);
    UpdateAihotPopup();
}

void App::UpdateAihotPopup() {
    if (!aihot_popup_) return;
    if (!cfg_.notify.aihot_reset_reminder) {
        aihot_popup_->Hide();
    } else {
        // 过滤掉未启用或未添加平台的旧待确认预告（如旧缓存中的 Claude / Grok Bot）
        const auto active_views = AccountViews(true, false);
        auto notice_active = [&](const AihotPendingNotice& n) {
            const size_t slash = n.key.find('/');
            const std::string_view slug =
                slash == std::string::npos ? std::string_view(n.key)
                                           : std::string_view(n.key).substr(0, slash);
            for (const auto& src : kAihotResetSources) {
                if (slug == src.slug) return ShouldNotifyAihotSource(src, active_views);
            }
            return false;
        };
        const size_t before = aihot_pending_.size();
        aihot_pending_.erase(
            std::remove_if(aihot_pending_.begin(), aihot_pending_.end(),
                           [&](const AihotPendingNotice& n) { return !notice_active(n); }),
            aihot_pending_.end());
        if (aihot_pending_.size() != before) {
            cache_dirty_ = true;
            SaveCacheNow(false);
        }
        if (aihot_pending_.empty()) {
            aihot_popup_->Hide();
        } else {
            aihot_popup_->SetPendingCount(aihot_pending_.size());
            if (!aihot_popup_->IsVisible()) {
                const auto& next = aihot_pending_.front();
                aihot_popup_->Show(Utf8ToWide(next.title), Utf8ToWide(next.body), false, true);
            }
        }
    }
    if (reset_popup_) {
        const int inset = aihot_popup_->IsVisible() ? aihot_popup_->HeightDip() + 8 : 0;
        reset_popup_->SetBottomInsetDip(inset);
    }
}

void App::ConfirmAihotNotice() {
    if (aihot_pending_.empty()) return;
    aihot_pending_.pop_front();
    cache_dirty_ = true;
    SaveCacheNow(true);
    UpdateAihotPopup();
}

void App::CmdOpenQuota() {
    if (flyout_) flyout_->Hide();
    if (tray_) tray_->ShowMainAt(kPageQuota);
}
void App::CmdOpenQuotaAdd() {
    if (flyout_) flyout_->Hide();
    if (!tray_) return;
    if (accounts_.empty()) tray_->ShowMainAt(kPageQuota);
    else tray_->ShowQuotaAddPanel();
}
void App::CmdInspectAccount(const std::string& account_id) {
    if (flyout_) flyout_->Hide();
    if (tray_) tray_->ShowAccountInspector(account_id);
}
void App::CmdOpenDisplay() {
    if (flyout_) flyout_->Hide();
    if (tray_) tray_->ShowMainAt(kPageDisplay);
}

bool App::TestAccountKey(AccountType type, const std::string& key, ProbeFn cb) {
    if (!http_ || !cb) return false;
    std::string k = Trim(key);
    if (ProviderUsesApiKey(type) && k.empty()) {
        cb(false, L"请先输入 API Key");
        return false;
    }
    if (probe_req_id_ > 0) {
        http_->Cancel(probe_req_id_);
        probe_req_id_ = 0;
    }
    const ProviderOps& ops = ProviderOpsOf(type);
    ProviderRequest req;
    req.spec = ops.build_request({});
    req.provider_id = ops.id;
    req.account_id = "__probe__";
    req.auth_header = req.spec.auth_bearer ? ("Bearer " + k) : k;
    probe_type_ = type;
    probe_key_ = k;
    probe_used_fallback_ = false;
    probe_cb_ = std::move(cb);
    probe_req_id_ = http_->Start(std::move(req));
    if (probe_req_id_ <= 0) {
        probe_key_.clear();
        probe_used_fallback_ = false;
        auto fn = std::move(probe_cb_);
        probe_cb_ = nullptr;
        if (fn) fn(false, L"探活请求启动失败");
        return false;
    }
    return true;
}

void App::OnProbeResponse_(HttpResponse&& r) {
    if (r.cancelled || (probe_req_id_ > 0 && r.request_id != probe_req_id_)) return;
    probe_req_id_ = 0;
    const ProviderOps& ops = ProviderOpsOf(probe_type_);
    // OpenRouter 主端点（/api/v1/credits）对普通 API Key 返回 403：探活同步自动回退至 /api/v1/key
    if (!r.network_error && r.http_status == 403 && !probe_used_fallback_ &&
        ops.build_fallback_request && http_ && !probe_key_.empty()) {
        ProviderRequest req;
        req.spec = ops.build_fallback_request({});
        req.provider_id = ops.id;
        req.account_id = "__probe__";
        req.auth_header = req.spec.auth_bearer ? ("Bearer " + probe_key_) : probe_key_;
        probe_used_fallback_ = true;
        probe_req_id_ = http_->Start(std::move(req));
        if (probe_req_id_ > 0) return;
    }
    probe_key_.clear();
    probe_used_fallback_ = false;
    auto cb = std::move(probe_cb_);
    probe_cb_ = nullptr;
    if (!cb) return;
    if (r.network_error) {
        cb(false, L"网络连接失败或超时");
        return;
    }
    if (r.http_status == 401 || r.http_status == 403) {
        cb(false, L"HTTP 401/403：密钥无效或权限不足");
        return;
    }
    if (r.http_status == 429) {
        cb(false, L"HTTP 429：平台限频，请稍后再试");
        return;
    }
    if (r.http_status != 200) {
        wchar_t b[64];
        swprintf_s(b, L"HTTP %d：服务端返回错误", r.http_status);
        cb(false, b);
        return;
    }
    ParseResult pr = ops.parse(r.body, NowUnix(), NowMono());
    if (!pr.ok) {
        cb(false, pr.error.empty() ? L"响应结构无法识别" : Utf8ToWide(pr.error));
        return;
    }
    std::wstring summary = L"连接正常";
    if (!pr.balances.empty()) {
        if (const MoneyBalance* mb = PrimaryBalance(pr.balances)) {
            Decimal dec = ParseDecimal(mb->total_raw);
            std::wstring money = dec.valid ? Utf8ToWide(FormatMoney(dec, mb->currency))
                                           : Utf8ToWide(mb->currency + " " + mb->total_raw);
            if (mb->kind == "spend") {
                summary += (!mb->spend_monthly_raw.empty() ? L" · 本月已用 " : L" · 已用 ") + money;
            } else if (mb->kind == "budget") {
                summary += L" · 剩余预算 " + money;
            } else {
                summary += L" · 余额 " + money;
            }
        }
    } else if (!pr.windows.empty()) {
        for (const auto& w : pr.windows) {
            if (w.remaining_percent >= 0) {
                summary += L" · " + Utf8ToWide(w.label) + L" " +
                           std::to_wstring(w.remaining_percent) + L"%";
                break;
            }
        }
    }
    cb(true, summary);
}

void App::SetArrangeMode(bool on) {
    if (cfg_.display.mode == DisplayMode::TrayOnly) on = false;
    if (arrange_mode_ == on) return;
    arrange_mode_ = on;
    if (slot_) slot_->SetArrangeMode(on && cfg_.display.mode == DisplayMode::Embed);
    if (overlay_)
        overlay_->SetArrangeMode(on && (cfg_.display.mode == DisplayMode::Free ||
                                        cfg_.display.mode == DisplayMode::Rings));
    if (tray_) tray_->UpdateDetailText();
}

bool App::ResetDisplayPosition() {
    if (cfg_.display.mode == DisplayMode::Embed) {
        return CommitSlotOffsetDip(0);
    }
    cfg_.display.bar_snap = true;
    cfg_.display.bar_snap_x_dip = -40;
    cfg_.display.bar_snap_y_dip = 0;
    cfg_.display.free_pos_x_dip = 120;
    cfg_.display.free_pos_y_dip = 40;
    SyncDraftDisplay(cfg_.display);
    config_dirty_ = true;
    bool ok = SaveConfigIfDirty_();
    RefreshDisplay();
    return ok;
}

void App::CmdTogglePause() {
    cfg_.query.pause = !cfg_.query.pause;
    CommitConfig(cfg_);
}
void App::CmdToggleTrayOnly() {
    // 「仅托盘 / 关闭常驻显示」往返记忆：回到上次非托盘形态（内嵌/浮条/圆环）
    if (cfg_.display.mode == DisplayMode::TrayOnly) {
        DisplayMode back = cfg_.display.last_hud_mode;
        if (back == DisplayMode::TrayOnly || back == DisplayMode::Docked) back = last_text_mode_;
        if (back == DisplayMode::TrayOnly || back == DisplayMode::Docked) back = DisplayMode::Embed;
        cfg_.display.mode = back;
    } else {
        last_text_mode_ = cfg_.display.mode;
        cfg_.display.last_hud_mode = cfg_.display.mode;
        cfg_.display.mode = DisplayMode::TrayOnly;
    }
    config_dirty_ = true;
    SaveConfigIfDirty_();
    RefreshDisplay();
    if (tray_) tray_->RefreshMenuState();
}
void App::CmdExit() { RequestExit(); }

std::wstring App::CmdTestResetNotify() {
    notify::ResetNotifyEvent sample;
    sample.triggered = true;
    sample.from_exhausted = true;
    sample.still_blocked = false;
    sample.style = notify::ToastStyle::Reminder;
    sample.title = L"QuotaBar · 额度已恢复，可以继续工作了";
    sample.body = L"测试提醒：示例账户（5h）已从耗尽恢复至 100%，现在可以继续使用了";
    if (notify::ShouldUseFloatingPopup(cfg_.notify.reset_popup_mode, sample) && reset_popup_) {
        reset_popup_->Show(sample.title, sample.body, true, true);
        return L"已弹出独立恢复提醒窗（右下角，点「继续工作」关闭）";
    }
    const bool toast_ok = Notify_(sample.title.c_str(), sample.body, sample.style);
    return toast_ok ? L"已发送 Windows 系统提醒通知（若未弹出请检查勿扰模式，或切换独立弹窗）"
                    : L"系统通知未启用，已回落托盘气泡（可切换「独立弹窗」绕过系统勿扰）";
}

// ---------- Agent 推送（经 Hermes 发到手机 IM） ----------
void App::AgentNotify_(const wchar_t* title, const std::wstring& body, bool high_priority) {
    if (!agent_ || !notify::ShouldForwardAgentAlert(cfg_.notify, high_priority)) return;
    agent_->Enqueue(notify::BuildAgentMessage(title, body), Utf8ToWide(cfg_.notify.hermes_exe),
                    cfg_.notify.agent_target, [this](const notify::AgentSendOutcome& r) {
                        OnAgentPushDone_(r, AgentPushKind::Alert);
                    });
}

void App::OnAgentPushDone_(const notify::AgentSendOutcome& r, AgentPushKind kind) {
    // 界面上只放得下一行：已知故障显示中文处置办法，其余显示报错原文（原文无论哪种都进日志）
    const std::wstring why = r.hint.empty() ? r.detail : r.hint;
    agent_status_.has_result = true;
    agent_status_.ok = r.ok;
    agent_status_.detail = why;
    agent_status_.at_unix = NowUnix();
    // 日志只记结果与原因（单行、限长），不记消息正文
    Log::WriteF(r.ok ? LogLevel::Info : LogLevel::Warn, "agent", "push %s",
                notify::AgentOutcomeLogLine(r).c_str());
    if (!tray_) return;
    tray_->UpdateDetailText(); // 设置页状态行
    if (kind == AgentPushKind::Test) {
        tray_->ShowEcho(r.ok ? kEchoOk : kEchoErr,
                        (r.ok ? std::wstring(L"测试消息已发送，请查看手机")
                              : L"测试消息发送失败：" + why)
                            .c_str());
        return;
    }
    if (kind == AgentPushKind::DailyManual) {
        tray_->ShowEcho(r.ok ? kEchoOk : kEchoErr,
                        (r.ok ? std::wstring(L"昨日余额日报已发送，请查看手机")
                              : L"余额日报发送失败：" + why)
                            .c_str());
        return;
    }
    if (r.ok) {
        agent_fail_echoed_.clear();
        return;
    }
    // 普通提醒/自动日报推送失败：同一原因 1 小时内只打扰一次（否则每条提醒都弹一个失败气泡）
    const int64_t now = NowMono();
    if (agent_fail_echoed_ == why && now - agent_fail_echo_mono_ < 3600 * 1000) return;
    agent_fail_echoed_ = why;
    agent_fail_echo_mono_ = now;
    const wchar_t* prefix = (kind == AgentPushKind::DailyAuto) ? L"余额日报推送失败："
                                                               : L"手机推送失败：";
    tray_->ShowEcho(kEchoErr, (std::wstring(prefix) + why).c_str());
}

void App::OnDailyReportDone_(const notify::AgentSendOutcome& r, const std::string& today_date,
                             bool manual) {
    if (!manual) daily_report_in_flight_ = false;
    if (r.ok) {
        const int hour = notify::LocalHour(NowUnix());
        // 自动发送成功，或手动发送时已过今日预定发送点：记录今日已发，避免 60s 后自动补发重推
        if (!manual || hour >= cfg_.notify.daily_report_hour) {
            daily_report_last_date_ = today_date;
            cache_dirty_ = true;
            SaveCacheNow(true);
        }
        daily_report_fail_date_.clear();
        daily_report_fail_count_ = 0;
        daily_report_next_retry_mono_ = 0;
        Log::WriteF(LogLevel::Info, "agent", "余额每日日报已发送（date=%s, manual=%d）",
                    today_date.c_str(), manual ? 1 : 0);
    } else if (!manual) {
        if (daily_report_fail_date_ != today_date) {
            daily_report_fail_date_ = today_date;
            daily_report_fail_count_ = 0;
        }
        ++daily_report_fail_count_;
        daily_report_next_retry_mono_ = NowMono() + 15LL * 60 * 1000;
    }
    OnAgentPushDone_(r, manual ? AgentPushKind::DailyManual : AgentPushKind::DailyAuto);
}

void App::CheckDailyReport_() {
    if (shutting_down_ || !agent_ || cfg_.query.pause) return;
    if (!cfg_.notify.agent_enabled || !cfg_.notify.daily_report_enabled) return;
    if (daily_report_in_flight_) return;

    const int64_t now_utc = NowUnix();
    if (!notify::ShouldSendDailyReport(now_utc, cfg_.notify.daily_report_hour,
                                       daily_report_last_date_)) {
        return;
    }

    const std::string today_date = notify::LocalDateString(now_utc);
    const int64_t now_mono = NowMono();
    if (daily_report_fail_date_ == today_date) {
        if (daily_report_fail_count_ >= 4 || now_mono < daily_report_next_retry_mono_) return;
    } else {
        daily_report_fail_date_.clear();
        daily_report_fail_count_ = 0;
        daily_report_next_retry_mono_ = 0;
    }

    // 启动头 25 秒内等待余额账户首轮刷新完成，尽量携带实时最新余额而非缓存旧值；
    // 若离线或超时，25 秒后仍按缓存/历史正常发出。
    if (app_start_mono_ > 0 && now_mono - app_start_mono_ < 25LL * 1000) {
        bool all_live = true;
        for (const auto& a : accounts_) {
            if (!a.cfg.enabled || !ProviderIsMoneyAccount(a.cfg.type)) continue;
            if (!a.snap.IsConfigured()) continue;
            if (a.snap.status != FetchStatus::Ok || a.snap.from_cache) {
                all_live = false;
                break;
            }
        }
        if (!all_live) return;
    }

    const std::vector<AccountView> views = AccountViews(true, false);
    const notify::DailyBalanceReport rep =
        notify::BuildDailyBalanceReport(views, history_, now_utc);
    if (!rep.has_accounts) return;

    const std::string msg = notify::BuildAgentMessage(rep.title, rep.body);
    daily_report_in_flight_ = true;
    const bool started = agent_->Enqueue(
        msg, Utf8ToWide(cfg_.notify.hermes_exe), cfg_.notify.agent_target,
        [this, today_date](const notify::AgentSendOutcome& r) {
            OnDailyReportDone_(r, today_date, false);
        });
    if (!started) daily_report_in_flight_ = false;
    if (tray_) tray_->UpdateDetailText();
}

std::wstring App::CmdSendDailyReportNow() {
    if (!agent_) return L"推送器未就绪";
    const int64_t now_utc = NowUnix();
    const std::vector<AccountView> views = AccountViews(true, false);
    const notify::DailyBalanceReport rep =
        notify::BuildDailyBalanceReport(views, history_, now_utc);
    if (!rep.has_accounts) {
        return L"当前没有已启用的余额类账户（DeepSeek / OpenRouter）";
    }
    const std::string today_date = notify::LocalDateString(now_utc);
    const std::string msg = notify::BuildAgentMessage(rep.title, rep.body);
    const bool started = agent_->Enqueue(
        msg, Utf8ToWide(cfg_.notify.hermes_exe), cfg_.notify.agent_target,
        [this, today_date](const notify::AgentSendOutcome& r) {
            OnDailyReportDone_(r, today_date, true);
        });
    if (tray_) tray_->UpdateDetailText();
    return started ? L"正在发送昨日余额日报（约 10 秒，结果见下方状态行）" : L"";
}

std::wstring App::CmdTestAgentPush() {
    if (!agent_) return L"推送器未就绪";
    // 与真实提醒走同一条路径（同一个推送器、同一条命令行），只是文本换成测试内容
    const std::string local = FormatLocalShort(NowUnix()); // "YYYY-MM-DD HH:MM"
    const std::wstring stamp = local.size() >= 5 ? Utf8ToWide(local.substr(local.size() - 5))
                                                 : Utf8ToWide(local);
    const std::string msg = notify::BuildAgentMessage(
        L"【测试】QuotaBar 手机推送通道验证",
        L"这是「发送测试」按钮发出的消息，收到说明通道正常。\n时间：" + stamp);
    // 起不来时（目标非法/找不到 hermes.exe）回调已同步执行并回显了具体原因——这里返回空串，
    // 免得一句笼统的「未能发出」把那条回显盖掉
    const bool started = agent_->Enqueue(
        msg, Utf8ToWide(cfg_.notify.hermes_exe), cfg_.notify.agent_target,
        [this](const notify::AgentSendOutcome& r) {
            OnAgentPushDone_(r, AgentPushKind::Test);
        });
    if (tray_) tray_->UpdateDetailText(); // 状态行切到「正在发送…」
    return started ? L"正在发送测试消息（约 10 秒，结果见下方状态行）" : L"";
}

std::wstring App::AgentStatusText(bool* sending, bool* failed) const {
    if (sending) *sending = false;
    if (failed) *failed = false;
    if (!agent_) return {};
    if (agent_->Busy() || agent_->Pending() > 0) {
        if (sending) *sending = true;
        const size_t n = agent_->Pending();
        return n ? L"正在发送…（另有 " + std::to_wstring(n) + L" 条排队，将合并成一条）"
                 : L"正在发送…";
    }
    if (!agent_status_.has_result) {
        return L"提醒触发时自动推送 · 点「发送测试」验证通道（约 10 秒）";
    }
    std::wstring stamp;
    if (agent_status_.at_unix > 0) {
        const std::string local = FormatLocalShort(agent_status_.at_unix);
        stamp = local.size() >= 5 ? Utf8ToWide(local.substr(local.size() - 5)) : Utf8ToWide(local);
    }
    if (agent_status_.ok) return L"上次推送 " + stamp + L" · " + agent_status_.detail;
    if (failed) *failed = true;
    return L"上次推送 " + stamp + L" 失败 · " + agent_status_.detail;
}

void App::CmdClearLocalData() {
    // 调用方已确认；清空数据并回到零配置「环境雷达」空态（不再强塞 4 张未配置默认卡）
    WipeLocalData();
    cfg_ = AppConfig{};
    cfg_.first_run_done = true;
    cfg_.accounts.clear();
    accounts_.clear();
    cache_dirty_ = false;
    config_dirty_ = true;
    SaveConfigIfDirty_();
    history_ = UsageHistory{}; // 历史随本地数据一并清除
    history_dirty_ = false;
    notify_.clear();           // 通知滞回/重置跟踪复位
    agent_status_ = {};        // 推送状态行与失败提示去重一并复位
    agent_fail_echoed_.clear();
    daily_report_last_date_.clear();
    daily_report_in_flight_ = false;
    daily_report_fail_date_.clear();
    daily_report_fail_count_ = 0;
    daily_report_next_retry_mono_ = 0;
    aihot_notified_.clear();
    aihot_pending_.clear();
    UpdateAihotPopup();
    if (sched_) sched_->OnSettingsChanged();
    if (tray_) tray_->RefreshMenuState();
    RefreshDisplay();
    Log::Write(LogLevel::Info, "app", "本地数据已清除");
}

// 显示设置即调即存：只替换 display 分组并立即刷新常驻条/圆环/嵌入槽。
bool App::ApplyDisplayLive(const DisplayConfig& disp) {
    cfg_.display = disp;
    if (cfg_.display.mode != DisplayMode::TrayOnly) {
        cfg_.display.last_hud_mode = cfg_.display.mode;
        last_text_mode_ = cfg_.display.mode;
    }
    if (arrange_mode_) {
        if (cfg_.display.mode == DisplayMode::TrayOnly) {
            SetArrangeMode(false);
        } else {
            if (slot_) slot_->SetArrangeMode(cfg_.display.mode == DisplayMode::Embed);
            if (overlay_)
                overlay_->SetArrangeMode(cfg_.display.mode == DisplayMode::Free ||
                                         cfg_.display.mode == DisplayMode::Rings);
        }
    }
    config_dirty_ = true;
    bool ok = SaveConfigIfDirty_();
    RefreshDisplay();
    if (tray_) tray_->RefreshMenuState();
    return ok;
}

// 嵌入条偏移落盘（±200 DIP 钳制与「调整位置」对话框一致；滑杆抬起/± 按钮路径）
bool App::CommitSlotOffsetDip(int dip) {
    cfg_.display.slot_offset_x_dip = std::min(std::max(dip, -200), 200);
    config_dirty_ = true;
    bool ok = SaveConfigIfDirty_();
    RefreshDisplay();
    return ok;
}

// 浮条自由位置落盘（滑杆抬起路径；ApplyPosition 落位时还会按工作区可见性二次钳制）
bool App::CommitFreePos(int x_dip, int y_dip) {
    cfg_.display.free_pos_x_dip = std::min(std::max(x_dip, 0), 4000);
    cfg_.display.free_pos_y_dip = std::min(std::max(y_dip, 0), 4000);
    config_dirty_ = true;
    bool ok = SaveConfigIfDirty_();
    RefreshDisplay();
    return ok;
}

// 吸附开关/水平偏移落盘（吸附偏移 Free 吸附态与 Rings 共用）
bool App::CommitSnap(bool snap, int snap_x_dip) {
    cfg_.display.bar_snap = snap;
    cfg_.display.bar_snap_x_dip = std::min(std::max(snap_x_dip, -200), 200);
    config_dirty_ = true;
    bool ok = SaveConfigIfDirty_();
    RefreshDisplay();
    return ok;
}

bool App::CommitConfig(const AppConfig& next) {
    bool autostart_changed = next.query.autostart != cfg_.query.autostart;
    bool hotkey_changed = next.query.hotkey_enabled != cfg_.query.hotkey_enabled;
    bool pause_changed = next.query.pause != cfg_.query.pause;
    // account_seq/first_run_done 单调字段以运行值为准：next 常来自 RebuildPage 的
    // 草稿快照，若其间发生过 AddAccount，草稿里的旧 seq 会回退——下一次新增账户
    // 生成与现存账户相同的 id，cache/secrets/调度按 id 路由全部错乱
    const int64_t seq = std::max(next.account_seq, cfg_.account_seq);
    const bool first_run = next.first_run_done || cfg_.first_run_done;
    cfg_ = next;
    cfg_.account_seq = seq;
    cfg_.first_run_done = first_run;
    // 显示页草稿不含账户（账户开关即调即存），但防御性保持 accounts_ 为准
    SyncCfgAccounts_();
    if (autostart_changed) {
        // 注册表写入独立设置项；失败时回拍真实开关态（UI 不得显示假成功，
        // 调用方比对 cfg 与提交前的期望值即可发现并回显），重试留在下次保存
        if (!SetAutostart(cfg_.query.autostart)) {
            Log::Write(LogLevel::Error, "config", "自启动写入失败");
            cfg_.query.autostart = !cfg_.query.autostart;
        }
    }
    if (hotkey_changed) SyncGlobalHotkey();
    config_dirty_ = true;
    bool ok = SaveConfigIfDirty_();
    if (sched_) sched_->OnSettingsChanged(); // 暂停/间隔/账户变化后重算
    UpdateAihotPopup();
    RefreshDisplay();
    if (tray_) tray_->RefreshMenuState();
    (void)pause_changed;
    return ok;
}

// ---------- 阈值通知与逐窗口重置/耗尽恢复提醒 ----------
// 跟踪恒续（无论提醒开关），保证关闭再开启后不误报陈旧状态；提醒按各自开关发出：
//  - 重置/耗尽恢复提醒由 cfg_.notify.reset_reminder 独立控制（触发范围 reset_trigger，
//    弹窗方式 reset_popup_mode：系统 Toast / 独立置顶轻弹窗 / 耗尽独立弹窗）；
//  - 低额阈值预警由 cfg_.notify.enabled 控制：百分比账户（含 Codex）按逐窗口滞回 + 窗口名与
//    重置倒计时提醒，金额账户按 EffectiveLowCny + ¥2 滞回。
void App::OnNotifyThreshold(const AccountConfig& acc) {
    const ProviderSnapshot* snap = FindSnap(acc.id);
    if (!snap) return;
    notify::AccountNotifyTrack* tr = FindTrack_(acc.id);
    // 首轮快照只建基线、不推手机（见 AccountNotifyTrack::observed）；本机弹窗不受影响
    const bool first_look = !tr->observed;

    // ---- 1) 逐窗口重置 / 耗尽恢复检测（不依赖低额预警开关） ----
    const notify::ResetNotifyEvent rev =
        notify::EvaluateQuotaReset(*tr, acc, *snap, cfg_.notify);
    tr->observed = true;
    if (rev.triggered && cfg_.notify.reset_reminder) {
        Log::WriteF(LogLevel::Info, "notify",
                    "%s 触发重置提醒 exhausted=%d blocked=%d long_cycle=%d popup_mode=%d",
                    acc.id.c_str(), rev.from_exhausted ? 1 : 0, rev.still_blocked ? 1 : 0,
                    rev.has_long_cycle ? 1 : 0, cfg_.notify.reset_popup_mode);
        if (notify::ShouldUseFloatingPopup(cfg_.notify.reset_popup_mode, rev) && reset_popup_) {
            const bool urgent = rev.from_exhausted && !rev.still_blocked;
            reset_popup_->Show(rev.title, rev.body, urgent, urgent);
        } else {
            Notify_(rev.title.c_str(), rev.body, rev.style);
        }
        if (!first_look) {
            AgentNotify_(rev.title.c_str(), rev.body, notify::IsHighPriorityResetEvent(rev));
        }
    }

    // ---- 2) 低额阈值预警（由 cfg_.notify.enabled 独立控制） ----
    if (!cfg_.notify.enabled) return;
    const notify::LowQuotaAlertEvent lev =
        notify::EvaluateLowQuotaAlert(*tr, acc, *snap, cfg_.notify, NowUnix());
    if (!lev.triggered) return;
    Notify_(lev.title.c_str(), lev.body, notify::ToastStyle::Silent);
    if (!first_look) AgentNotify_(lev.title.c_str(), lev.body, /*high_priority=*/false);
}

bool App::SaveConfigIfDirty_() {
    if (!config_dirty_) return true;
    bool ok = SaveConfig(cfg_);
    if (ok) config_dirty_ = false;
    return ok;
}

} // namespace qb
