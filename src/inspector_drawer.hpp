// inspector_drawer.hpp — P2 右侧滑出式账户检查器抽屉（340 DIP）纯布局、趋势采样与绘制。
// 彻底取代卡片内联手风琴设置表单与卡内常驻 122px 趋势带：
// 点击任意卡片打开抽屉，支持多窗口/多跨度（24h/7天/30天）交互十字准星趋势图、
// 实时「测试连接」异步探活、逐账户预警与凭证管理。
#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>
#include "config.hpp"
#include "state.hpp"

namespace qb {

class App;

namespace ui {

inline constexpr int kDrawerWDip = 340;
inline constexpr int kInspMaxWins = 4;

struct TrendPoint {
    int64_t t_utc = 0;
    double value = 0.0;
};

struct TrendWindowTab {
    std::string key;
    std::wstring label;
    bool is_percent = true;
};

struct TrendSeries {
    std::vector<TrendWindowTab> tabs;
    int active_tab = 0;
    int active_span = 1; // 0=24h, 1=7天, 2=30天
    bool is_percent = true;
    std::wstring unit;   // L"%" 或 L"¥"
    std::vector<TrendPoint> points;
    double y_min = 0.0;
    double y_max = 100.0;
    std::wstring span_label;
};

// 从账户历史中抽取可切换窗口列表与指定时间跨度的趋势序列（纯函数，selftest 直接覆盖）
TrendSeries ExtractTrendSeries(const UsageHistory& hist, const AccountConfig& acc,
                               const ProviderSnapshot& snap, int want_tab, int want_span,
                               int64_t now_utc);

// 光标落点在趋势图 plot 矩形内时返回最近样本点序（0..count-1），否则 -1（纯函数）
int HitTrendPoint(const RECT& plot, int point_count, POINT cursor);

struct InspectorIn {
    bool uses_api_key = true;
    bool alert_capable = true;
    bool has_console_url = true;
    int window_tab_count = 0; // 0..kInspMaxWins（>1 时在图上方显示窗口切换胶囊）
    bool has_probe_msg = false;
    int scroll = 0;
};

struct InspectorLayout {
    RECT panel{};
    RECT header{};
    RECT btn_close{};
    RECT vp{};
    RECT scope_seg{};
    RECT trend_card{};
    RECT span_btn[3]{};
    RECT win_btn[kInspMaxWins]{};
    int win_btn_n = 0;
    RECT plot{};
    RECT trend_foot{};
    RECT cred_card{};
    RECT alias_box{};
    RECT key_box{};
    RECT key_eye{}, key_copy{}, key_clear{};
    RECT test_btn{};
    RECT probe_line{};
    RECT alert_btn{};
    RECT console_link{};
    RECT footer{};
    RECT btn_delete{};
    RECT btn_save{};
    int content_bottom = 0;
};

// 计算右侧检查器抽屉内全部矩形（固定顶栏 52 DIP + 可滚主体 + 固定底栏 52 DIP）
InspectorLayout ComputeInspectorLayout(const InspectorIn& in, const RECT& drawer_rc, int dpi,
                                       int& scroll_out);

} // namespace ui

// 会话内检查器状态（由 detail_shell 与 inspector_drawer 共享）
struct InspectorUi {
    std::string account_id;       // 空 = 抽屉关闭
    int win_tab = 0;              // 当前选中的趋势窗口序
    int span_idx = 1;             // 0=24h 1=7天 2=30天（默认 7天）
    int scroll = 0;               // 抽屉主体滚动偏移（px）
    bool key_masked = true;
    bool probing = false;         // 正在执行「测试连接」异步探活
    int probe_kind = 0;           // 0=info 1=ok 2=err
    std::wstring probe_msg;       // 最近一次探活反馈
    ui::InspectorLayout layout{}; // 最近一次绘制产出的抽屉布局
    ui::TrendSeries series{};     // 最近一次绘制产出的趋势序列（供悬停十字准星使用）

    bool Open() const { return !account_id.empty(); }
    void Close() {
        account_id.clear();
        scroll = 0;
        probing = false;
        probe_msg.clear();
    }
    void Select(const std::string& id) {
        if (account_id != id) {
            account_id = id;
            win_tab = 0;
            scroll = 0;
            key_masked = true;
            probing = false;
            probe_msg.clear();
        }
    }
};

extern InspectorUi g_insp;

// 计算当前打开账户的抽屉布局（Paint 与 Relayout 共用单一来源）
ui::InspectorLayout ComputeInspector(App* app, const RECT& drawer_rc);

// 绘制右侧滑出式账户检查器抽屉（独立裁剪，不干扰左侧卡片墙）
void PaintInspectorDrawer(HDC m, App* app, const RECT& drawer_rc, HWND h);

} // namespace qb
