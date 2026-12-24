// disp_layout.hpp — 显示与系统设置页布局计算器（纯函数，selftest 直接覆盖）。
// P2 重构：顶部实时迷你任务栏沙箱 + 3 档可视化密度预设（极简纯数/图标标准/圆环仪表）+
// 折叠式「高级外观微调」+ 原地直操定位（砍掉浮条 0..2000 / 0..1200 抽象坐标滑杆）。
#pragma once
#include <windows.h>
#include "config.hpp" // DisplayMode / DisplayConfig

namespace qb::ui {

// P2 3 档密度预设匹配与一键应用（纯函数，selftest 覆盖）
// 返回：0=极简纯数 1=图标标准 2=圆环仪表 -1=自定义
int ActiveDensityPresetIdx(const DisplayConfig& d);
void ApplyDensityPreset(DisplayConfig& d, int idx);

struct DispLayout {
    RECT sec[5]{};   // 0=实时预览与形态 / 1=外观与主题 / 2=位置定位 / 3=刷新与提醒 / 4=启动与数据
    RECT card[5]{};
    bool hud_on = true;           // mode != TrayOnly
    bool embed = false;
    bool free = false;
    bool rings = false;
    bool snap = false;
    bool adv_open = false;        // 「高级外观微调」是否展开
    bool pos_visible = false;
    bool fine_slider_visible = false; // Embed / Rings / Free+Snapped 保留 -200..+200 水平微调
    bool reset_opts_visible = false;  // 重置提醒开启时展开「触发条件 / 提醒方式」
    bool thr_visible = false;
    bool show_brand_color = true; // 嵌入+原厂图标时自动隐藏，减少冗余冲突开关

    // ---- 0: 实时预览沙箱 + 3 档密度预设 + 常驻开关/形态 ----
    RECT preview_box{};           // 96 DIP 实时 Win11 迷你任务栏沙箱
    RECT preset[3]{};             // 极简纯数 / 图标标准 / 圆环仪表
    RECT hud_row{}, hud_toggle{};
    RECT mode_row{}, mode_seg{}, mode_desc{};

    // ---- 1: 外观与主题（高级微调默认折叠，降低认知负荷） ----
    RECT theme_label{}, theme_seg{};
    RECT adv_toggle_row{};        // 折叠/展开「高级外观微调」行
    RECT layout_label{}, seg_d{}, seg_s{};           // adv_open && free
    RECT font_label{}, font_dec{}, font_inc{}, font_val{}; // adv_open && free
    RECT color_label{}, color_seg{};                 // adv_open && hud_on && !rings
    RECT lowc_label{}, lowc_toggle{};                // adv_open && hud_on
    RECT embicon_label{}, embicon_toggle{};          // adv_open
    RECT brand_label{}, brand_toggle{};              // adv_open && show_brand_color
    RECT embname_label{}, embname_toggle{};          // adv_open && embed
    RECT embwin_label{}, embwin_toggle{};            // adv_open && embed
    RECT slot_click_label{}, slot_click_toggle{};    // adv_open && embed

    // ---- 2: 位置定位（仅 hud_on 可见；彻底删除 0..2000 / 0..1200 抽象 X/Y 滑杆） ----
    RECT pos_action_row{};
    RECT arrange_btn{};           // 「在屏幕上直接拖动位置」 / 「完成定位」
    RECT arrange_reset_btn{};     // 「重置默认」
    RECT snap_row{}, snap_toggle{}; // 仅浮条可见
    RECT big_val{}, b_zero{};     // 仅 fine_slider_visible 可见（水平偏移微调）
    RECT slider{};                // 仅 fine_slider_visible 可见（-200..+200 DIP）
    RECT pos_hint{};

    // ---- 3: 刷新与提醒 ----
    RECT freq_label{}, freq_seg{};
    RECT row_reset_rem{}, reset_test_btn{}, reset_rem_toggle{};
    RECT row_reset_trig{}, reset_trig_seg{};
    RECT row_reset_mode{}, reset_mode_seg{};
    RECT row_aihot_reset{}, aihot_reset_toggle{};
    RECT row_notify{}, notify_toggle{};
    RECT thr_k{}, thr_k_dec{}, thr_k_val{}, thr_k_inc{};
    RECT thr_d{}, thr_d_dec{}, thr_d_val{}, thr_d_inc{};
    // ---- 3b: 手机推送（经 Hermes 发到手机 IM）----
    bool agent_opts_visible = false;        // 推送开启时展开「推送目标 / 推送级别 / 余额每日日报」与状态行
    bool daily_report_opts_visible = false; // 余额每日日报开启时展开「每日发送时间」步进
    RECT row_agent{}, agent_test_btn{}, agent_toggle{};
    RECT row_agent_target{}, agent_target_dec{}, agent_target_val{}, agent_target_inc{};
    RECT row_agent_prio{}, agent_prio_seg{};
    RECT row_daily_report{}, daily_report_send_btn{}, daily_report_toggle{};
    RECT row_daily_hour{}, daily_hour_dec{}, daily_hour_val{}, daily_hour_inc{};
    RECT agent_hint{};           // 状态行（上次推送结果 / 正在发送 / 引导文案）

    // ---- 4: 启动与数据 ----
    RECT row_auto{}, auto_toggle{};
    RECT row_hotkey{}, hotkey_toggle{};
    RECT row_clear{}, clear_btn{};

    int content_bottom = 0;
    int viewport_bottom = 0;
};

struct DispPageIn {
    DisplayMode mode = DisplayMode::Embed;
    bool notify_enabled = false;
    bool reset_reminder = true;
    bool agent_enabled = false;        // 手机推送开关（展开推送目标步进、日报开关与状态行）
    bool daily_report_enabled = false; // 余额每日日报开关（展开每日发送时间步进）
    bool snap = false;
    bool embed_brand_icons = false;
    bool adv_open = false;        // P2：高级外观微调展开态（默认折叠）
    int scroll = 0;
};

DispLayout ComputeDispLayout(const DispPageIn& in, const RECT& content, int dpi,
                             int& scroll_out);

} // namespace qb::ui
