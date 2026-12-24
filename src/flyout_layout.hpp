// flyout_layout.hpp — Layer 1「Quick Peek 战术快览浮层」纯布局与锚定计算器（selftest 直接覆盖）。
// 零 HWND / 零全局状态，所有输出矩形为浮层客户区物理像素（DIP × dpi / 96）。
#pragma once
#include <windows.h>
#include <vector>

namespace qb::ui {

inline constexpr int kFlyoutWDip = 384;
inline constexpr int kFlyoutMaxHDip = 540;
inline constexpr int kFlyoutHeadDip = 44;
inline constexpr int kFlyoutFootDip = 38;

struct FlyoutRowIn {
    bool has_sub_pool = false; // Antigravity Claude/GPT 池 / GLM 月度 MCP / DeepSeek 构成
    bool has_runway = false;   // 是否有续航赛跑条
    bool has_reset = false;    // 是否有窗口重置倒计时行
};

struct FlyoutIn {
    bool has_banner = false;         // 顶部条件行动横幅（401 恢复 或 本机服务发现）
    bool banner_inline_edit = false; // 横幅内联 Key 粘贴框展开
    bool banner_dismissible = false; // 是否显示关闭 [×]（发现横幅用）
    int paused_count = 0;            // 已暂停账户数（>0 时在列表末显示折叠提示行）
    int scroll = 0;                  // 列表滚动偏移（函数内钳制后经 scroll_out 写回）
    std::vector<FlyoutRowIn> rows;
};

struct FlyoutRowR {
    RECT row{0, 0, 0, 0};       // 整行卡片
    RECT pin_btn{0, 0, 0, 0};   // 标题旁快捷钉任务栏切换按钮（Paint 可按标题宽度微调）
    RECT runway{0, 0, 0, 0};    // 24 DIP 全宽体积发光主光柱（内嵌倒计时与节奏基线）
    RECT reset_row{0, 0, 0, 0}; // 备用倒计时行（无主光柱或补充展示时使用）
    RECT sub_pool{0, 0, 0, 0};  // 次级池内嵌条
};

struct FlyoutLayout {
    int win_w = 0;
    int win_h = 0;
    RECT header{0, 0, 0, 0};
    RECT btn_refresh{0, 0, 0, 0};
    RECT btn_pause{0, 0, 0, 0}; // 位于底栏左侧，与「X分前同步」合一控制自动查询暂停/恢复
    RECT btn_studio{0, 0, 0, 0};
    RECT banner{0, 0, 0, 0};
    RECT banner_action{0, 0, 0, 0};
    RECT banner_dismiss{0, 0, 0, 0};
    RECT banner_edit{0, 0, 0, 0};
    RECT banner_submit{0, 0, 0, 0};
    RECT banner_cancel{0, 0, 0, 0};
    RECT list_vp{0, 0, 0, 0};
    std::vector<FlyoutRowR> rows;
    RECT empty_box{0, 0, 0, 0};
    RECT empty_cta{0, 0, 0, 0};
    RECT paused_row{0, 0, 0, 0};
    RECT footer{0, 0, 0, 0};
    RECT btn_add{0, 0, 0, 0};
    RECT btn_settings{0, 0, 0, 0};
    int content_bottom = 0;
};

// 计算浮层内部所有矩形与自适应窗口尺寸（超出 kFlyoutMaxHDip 时启用列表滚动）
FlyoutLayout ComputeFlyoutLayout(const FlyoutIn& in, int dpi, int& scroll_out);

// 计算浮层屏幕落点（物理像素）：优先水平居中于触发源上方 8 DIP，顶部放不下翻至下方，
// 无锚点时回落主屏工作区右下角，四边严格钳制在 work_rc 内留 8 DIP 安全边距。
POINT ComputeFlyoutAnchor(const RECT& anchor_rc, const RECT& work_rc, SIZE flyout_sz, int dpi);

} // namespace qb::ui
