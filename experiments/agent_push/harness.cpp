// harness.cpp — AgentPusher 真机联调小工具：用产品同款代码路径（notify.cpp 的 AgentPusher）
// 经 `hermes send` 发一条消息并打印结果。不触碰 QuotaBar 的数据目录，也不需要退出正在运行的
// QuotaBar 实例（它不是 App，不碰单实例互斥量）。
//
// 构建：python -I build/agentpush/build.py --harness experiments/agent_push/harness.cpp
// 运行：build\agentpush\harness.exe [选项]
//   --target X      推送目标（默认 weixin）
//   --exe PATH      指定 hermes.exe（默认自动探测）
//   --dry           只探测 hermes.exe 并打印，不发消息
//   --bad-target    传非法目标，验证「起不来时同步回调失败」
//   --missing-exe   指一个不存在的 exe 路径，验证「配置了却不存在」的报错
//   --batch N       第 1 条在途时再入队 N 条，验证合并成第 2 条消息（共发 2 条）
//   --abort-ms N    发送在途 N 毫秒后调用 Shutdown()，验证终止子进程与清理
#include "notify.hpp"
#include "util.hpp"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace qb;

namespace {

notify::AgentPusher* g_pusher = nullptr;
constexpr UINT kTimerPoll = 77;   // 推送器用的轮询定时器 id
constexpr UINT kTimerAbort = 98;  // 联调：在途一段时间后中止
constexpr UINT kTimerWatchdog = 99;
int g_done = 0;
int g_want = 1;

void Out(const std::wstring& s) {
    const std::string u = WideToUtf8(s);
    fwrite(u.data(), 1, u.size(), stdout);
    fputc('\n', stdout);
    fflush(stdout);
}

LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER && w == kTimerPoll && g_pusher) {
        g_pusher->Tick();
        return 0;
    }
    if (m == WM_TIMER && w == kTimerAbort && g_pusher) {
        KillTimer(h, kTimerAbort);
        printf("[harness] abort: Shutdown() while busy=%d pending=%zu\n",
               g_pusher->Busy() ? 1 : 0, g_pusher->Pending());
        g_pusher->Shutdown();
        printf("[harness] abort: after Shutdown busy=%d pending=%zu\n",
               g_pusher->Busy() ? 1 : 0, g_pusher->Pending());
        PostQuitMessage(0);
        return 0;
    }
    if (m == WM_TIMER && w == kTimerWatchdog) {
        printf("[harness] watchdog: 推送器始终没有结束 -> exit 3\n");
        PostQuitMessage(3);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

std::string Stamp() {
    const std::string local = FormatLocalShort(NowUnix()); // "YYYY-MM-DD HH:MM"
    return local.size() >= 5 ? local.substr(local.size() - 5) : local;
}

} // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    std::string target = "weixin";
    std::wstring exe;
    bool dry = false, bad_target = false, missing_exe = false;
    int batch = 0, abort_ms = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--target" && i + 1 < argc) target = argv[++i];
        else if (a == "--exe" && i + 1 < argc) exe = Utf8ToWide(argv[++i]);
        else if (a == "--dry") dry = true;
        else if (a == "--bad-target") bad_target = true;
        else if (a == "--missing-exe") missing_exe = true;
        else if (a == "--batch" && i + 1 < argc) batch = std::atoi(argv[++i]);
        else if (a == "--abort-ms" && i + 1 < argc) abort_ms = std::atoi(argv[++i]);
    }
    if (bad_target) target = "weixin;calc";
    if (missing_exe) exe = L"C:\\nope\\hermes.exe";

    const std::wstring found = notify::FindHermesExe(exe);
    printf("[harness] hermes.exe = %s\n", found.empty() ? "<not found>" : WideToUtf8(found).c_str());
    printf("[harness] target = %s\n", target.c_str());
    if (dry) return 0;

    WNDCLASSW wc{};
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"QuotaBarAgentHarnessWnd";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                wc.hInstance, nullptr);
    if (!hwnd) {
        printf("[harness] 窗口创建失败 %lu\n", GetLastError());
        return 2;
    }

    notify::AgentPusher pusher;
    g_pusher = &pusher;
    pusher.Init(hwnd, kTimerPoll);

    const ULONGLONG t0 = GetTickCount64();
    auto on_done = [&](const notify::AgentSendOutcome& r) {
        printf("[harness] +%llums done#%d: ok=%d timed_out=%d elapsed=%lldms\n",
               static_cast<unsigned long long>(GetTickCount64() - t0), g_done + 1, r.ok ? 1 : 0,
               r.timed_out ? 1 : 0, static_cast<long long>(r.elapsed_ms));
        printf("          detail: ");
        Out(r.detail);
        printf("          log: %s\n", notify::AgentOutcomeLogLine(r).c_str());
        ++g_done; // 失败也计数，避免回调永不齐全
        printf("[harness] busy=%d pending=%zu\n", pusher.Busy() ? 1 : 0, pusher.Pending());
        if (g_done >= g_want) PostQuitMessage(0);
    };

    g_want = 1 + (batch > 0 ? batch : 0);
    const std::string msg = notify::BuildAgentMessage(
        L"【测试】QuotaBar 推送器联调",
        L"这是独立联调小工具经产品同款 AgentPusher 发出的消息，收到说明子进程链路正常。\n时间：" +
            Utf8ToWide(Stamp()));
    bool started = pusher.Enqueue(msg, exe, target, on_done);
    printf("[harness] enqueue#1 started=%d busy=%d\n", started ? 1 : 0, pusher.Busy() ? 1 : 0);
    for (int i = 1; i <= batch; ++i) {
        const std::string extra = notify::BuildAgentMessage(
            L"【测试】合并消息 " + std::to_wstring(i) + L"/" + std::to_wstring(batch),
            L"这一条是第 1 条在途时入队的，应当与其余排队消息合并成第 2 条发出。");
        const bool s = pusher.Enqueue(extra, exe, target, on_done);
        printf("[harness] enqueue#%d started=%d busy=%d pending=%zu\n", i + 1, s ? 1 : 0,
               pusher.Busy() ? 1 : 0, pusher.Pending());
    }
    if (abort_ms > 0) SetTimer(hwnd, kTimerAbort, static_cast<UINT>(abort_ms), nullptr);
    SetTimer(hwnd, kTimerWatchdog, 240000, nullptr);

    MSG m{};
    int rc = 0;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    rc = static_cast<int>(m.wParam);
    pusher.Shutdown();
    printf("[harness] exit=%d total=%llums\n", rc,
           static_cast<unsigned long long>(GetTickCount64() - t0));
    return rc;
}
