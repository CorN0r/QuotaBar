// quota_layout.hpp — 额度页布局计算器（纯函数，selftest 直接覆盖）。
// P2 重构：砍掉卡片内联手风琴（ex_*）与卡内常驻趋势图，所有卡片保持轻量紧凑，
// 详情编辑与多窗口交互趋势图收归右侧 340 DIP 检查器抽屉；支持窄视口自动 2→1 列重排。
#pragma once
#include <windows.h>
#include <vector>

namespace qb::ui {

// 「添加卡片」面板的类型 chip 数（kAddTypes 同长，定义在 quota_page.cpp）
inline constexpr int kAddTypeCount = 6;
// 环境雷达 API Key 快捷接入平台数（Kimi / GLM / DeepSeek / OpenRouter）
inline constexpr int kRadarApiCount = 4;
// 卡片最多直接显示的次级模型池/拆账行数
inline constexpr int kMaxSubPools = 2;

// 卡片内控件矩形（含滚动偏移后的最终客户区坐标）
struct QuotaCardR {
    RECT grip{0, 0, 0, 0};          // 拖拽抓手图标
    RECT drag_zone{0, 0, 0, 0};     // 头部拖拽热区
    RECT scope_btn{0, 0, 0, 0};     // 单一三态胶囊（钉任务栏 / 仅面板 / 暂停）
    RECT note{0, 0, 0, 0};          // ⓘ 命中区（paint 按文本宽回填）
    RECT stats{0, 0, 0, 0};         // 核心数值区（内嵌面板：圆环/余额）
    RECT runway{0, 0, 0, 0};        // 续航 vs 重置双轨赛跑条
    RECT sub_pool[kMaxSubPools]{};  // 次级池/拆账条（Antigravity Claude/GPT、GLM MCP、DeepSeek 构成）
    int sub_pool_n = 0;
    RECT inspect_btn{0, 0, 0, 0};   // 页脚右侧「详情与设置 →」/「检查中」按钮
};

// 额度页整页矩形集（活动卡片 1/2 列自适应网格 + 底部已暂停区；空态时提供环境雷达布局）
struct QuotaLayout {
    RECT summary_chip{0, 0, 0, 0};  // 页头异常优先单行摘要位置参考
    RECT add_btn{0, 0, 0, 0};
    RECT refresh_btn{0, 0, 0, 0};
    RECT add_panel{0, 0, 0, 0};     // 添加面板（非空态展开时有效）
    RECT ap_type[kAddTypeCount]{};
    RECT ap_alias{0, 0, 0, 0}, ap_key{0, 0, 0, 0};
    RECT ap_key_eye{0, 0, 0, 0}, ap_key_copy{0, 0, 0, 0}, ap_key_clear{0, 0, 0, 0};
    RECT ap_error{0, 0, 0, 0};
    RECT ap_create{0, 0, 0, 0}, ap_cancel{0, 0, 0, 0};
    RECT ap_console{0, 0, 0, 0};
    // 零配置「环境雷达」冷启动空态矩形（仅 empty_state=true 时有效）
    RECT radar_card{0, 0, 0, 0};
    RECT radar_local[2]{};          // 0=Codex CLI, 1=Antigravity
    RECT radar_local_btn[2]{};
    RECT radar_key{0, 0, 0, 0};
    RECT radar_key_eye{0, 0, 0, 0}, radar_key_clear{0, 0, 0, 0};
    RECT radar_type[kRadarApiCount]{}; // 0=Kimi 1=GLM 2=DeepSeek 3=OpenRouter
    RECT radar_alias{0, 0, 0, 0};
    RECT radar_error{0, 0, 0, 0};
    RECT radar_console{0, 0, 0, 0};
    RECT radar_create{0, 0, 0, 0};
    // 活动卡片（enabled=true）与底部已暂停区（enabled=false）
    int cols = 2;                   // 实际列数（cw >= 600 DIP → 2 列，抽屉打开/窄窗 → 1 列）
    std::vector<int> vis_idx;       // 活动账户在全列表的序
    std::vector<RECT> cards;
    std::vector<QuotaCardR> cr;
    RECT paused_box{0, 0, 0, 0};
    std::vector<int> paused_idx;    // 已暂停账户在全列表的序
    std::vector<RECT> paused_rows;
    std::vector<RECT> paused_resume;
    std::vector<RECT> paused_del;
    int content_bottom = 0;         // 内容流底部（滚动前坐标）
    int viewport_bottom = 0;
    bool empty_state = false;       // 零账户：进入环境雷达冷启动视图
};

// 输入快照：由 tray_ui 包装层从 App 账户状态 + g_q 会话态构造
struct QuotaCardIn {
    bool active = true;         // enabled（true=活动卡片墙，false=底部已暂停折叠区）
    bool has_runway = false;    // 是否有续航赛跑结论条
    int sub_pool_count = 0;     // 次级池/拆账行数（0..2）
};
struct QuotaPageIn {
    bool add_open = false;      // 「添加卡片」面板展开
    int scroll = 0;             // 当前滚动（函数内钳制后经 scroll_out 写回）
    std::vector<QuotaCardIn> cards;
};

QuotaLayout ComputeQuotaLayout(const QuotaPageIn& in, const RECT& content, int dpi,
                               int& scroll_out);

} // namespace qb::ui
