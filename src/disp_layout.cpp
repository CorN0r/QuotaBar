// disp_layout.cpp — 显示与系统设置页布局实现（纯函数，selftest 直接覆盖）。
// P2：迷你任务栏实时沙箱 + 3 档密度预设 + 折叠高级微调 + 原地直操定位（零抽象 X/Y 滑杆）。
#include "disp_layout.hpp"
#include <algorithm>

namespace qb::ui {

int ActiveDensityPresetIdx(const DisplayConfig& d) {
    if (d.mode == DisplayMode::Rings) return 2;
    if (d.mode == DisplayMode::Embed) {
        if (!d.embed_show_names && !d.embed_show_windows) return 0;
        if (d.embed_brand_icons && d.embed_show_names && d.embed_show_windows) return 1;
    }
    return -1;
}

void ApplyDensityPreset(DisplayConfig& d, int idx) {
    if (idx == 0) {
        // 极简纯数：嵌入任务栏单行，仅数值 + 低额变色
        d.mode = DisplayMode::Embed;
        d.last_hud_mode = DisplayMode::Embed;
        d.embed_brand_icons = false;
        d.embed_show_names = false;
        d.embed_show_windows = false;
        d.low_quota_color = true;
    } else if (idx == 1) {
        // 图标标准（推荐）：嵌入任务栏原厂图标 + 清晰窗口标签
        d.mode = DisplayMode::Embed;
        d.last_hud_mode = DisplayMode::Embed;
        d.embed_brand_icons = true;
        d.embed_show_names = true;
        d.embed_show_windows = true;
        d.low_quota_color = true;
    } else if (idx == 2) {
        // 圆环仪表：任务栏上方高对比度环形仪表
        d.mode = DisplayMode::Rings;
        d.last_hud_mode = DisplayMode::Rings;
        d.embed_brand_icons = true;
        d.low_quota_color = true;
    }
}

DispLayout ComputeDispLayout(const DispPageIn& in, const RECT& content, int dpi,
                             int& scroll_out) {
    if (dpi <= 0) dpi = 96;
    auto LS = [dpi](int v) { return v * dpi / 96; };
    DispLayout L{};
    L.hud_on = in.mode != DisplayMode::TrayOnly;
    L.embed = in.mode == DisplayMode::Embed;
    L.free = in.mode == DisplayMode::Free;
    L.rings = in.mode == DisplayMode::Rings;
    L.snap = in.snap;
    L.adv_open = in.adv_open;
    L.reset_opts_visible = in.reset_reminder;
    L.thr_visible = in.notify_enabled;
    L.agent_opts_visible = in.agent_enabled;
    L.daily_report_opts_visible = in.agent_enabled && in.daily_report_enabled;
    L.pos_visible = L.hud_on;
    L.fine_slider_visible = L.embed || L.rings || (L.free && L.snap);
    L.show_brand_color = L.hud_on && !(L.embed && in.embed_brand_icons);

    const int cw_full = content.right - content.left;
    const int col_w = std::min(cw_full - LS(4), LS(660));
    const int cx = content.left + std::max(0, (cw_full - col_w) / 2);
    const int vp_top = content.top + LS(50);
    const int vp_bottom = content.bottom;
    const int rx = cx + col_w - LS(16);

    int y = 0;
    int sec_i = 0;
    int card_top = 0;
    auto row = [&](int h) {
        RECT r{cx, vp_top + LS(y), cx + col_w, vp_top + LS(y + h)};
        y += h;
        return r;
    };
    auto begin_card = [&]() {
        L.sec[sec_i] = RECT{cx + LS(4), vp_top + LS(y), cx + col_w, vp_top + LS(y + 20)};
        y += 20 + 8;
        card_top = y;
    };
    auto end_card = [&]() {
        L.card[sec_i] = RECT{cx, vp_top + LS(card_top), cx + col_w, vp_top + LS(y)};
        y += 20;
        ++sec_i;
    };
    auto mk_stepper = [&](const RECT& r, RECT& dec, RECT& val, RECT& inc) {
        inc = RECT{rx - LS(28), r.top + LS(10), rx, r.top + LS(38)};
        val = RECT{rx - LS(28) - LS(4) - LS(56), r.top, rx - LS(32), r.bottom};
        dec = RECT{rx - LS(120), r.top + LS(10), rx - LS(92), r.top + LS(38)};
    };

    // ---- 0: 实时预览沙箱 + 3 档密度预设 + 常驻开关与形态 ----
    begin_card();
    {
        y += 14;
        L.preview_box = RECT{cx + LS(16), vp_top + LS(y), rx, vp_top + LS(y + 92)};
        y += 92 + 12;
        const int inner_w = col_w - LS(32);
        const int pgap = LS(10);
        const int pw = (inner_w - pgap * 2) / 3;
        for (int i = 0; i < 3; ++i) {
            const int px = cx + LS(16) + i * (pw + pgap);
            const int pr = i == 2 ? rx : (px + pw);
            L.preset[i] = RECT{px, vp_top + LS(y), pr, vp_top + LS(y + 66)};
        }
        y += 66 + 12;
    }
    {
        RECT r = row(48);
        L.hud_row = r;
        L.hud_toggle = RECT{rx - LS(44), r.top + LS(12), rx, r.top + LS(36)};
    }
    if (L.hud_on) {
        RECT r = row(48);
        L.mode_row = r;
        L.mode_seg = RECT{rx - LS(276), r.top + LS(10), rx, r.top + LS(38)};
        L.mode_desc = row(28);
    }
    end_card();

    // ---- 1: 外观与主题（常用直达，高级微调默认折叠） ----
    begin_card();
    {
        RECT r = row(48);
        L.theme_label = r;
        L.theme_seg = RECT{rx - LS(240), r.top + LS(10), rx, r.top + LS(38)};
    }
    {
        L.adv_toggle_row = row(44);
    }
    if (L.adv_open) {
        if (L.free) {
            RECT r = row(48);
            L.layout_label = r;
            L.seg_d = RECT{rx - LS(240), r.top + LS(10), rx - LS(122), r.top + LS(38)};
            L.seg_s = RECT{rx - LS(118), r.top + LS(10), rx, r.top + LS(38)};
            r = row(48);
            L.font_label = r;
            mk_stepper(r, L.font_dec, L.font_val, L.font_inc);
        }
        if (L.hud_on && !L.rings) {
            RECT r = row(48);
            L.color_label = r;
            L.color_seg = RECT{rx - LS(240), r.top + LS(10), rx, r.top + LS(38)};
        }
        if (L.hud_on) {
            RECT r = row(48);
            L.lowc_label = r;
            L.lowc_toggle = RECT{rx - LS(44), r.top + LS(12), rx, r.top + LS(36)};
        }
        {
            RECT r = row(48);
            L.embicon_label = r;
            L.embicon_toggle = RECT{rx - LS(44), r.top + LS(12), rx, r.top + LS(36)};
        }
        if (L.show_brand_color) {
            RECT r = row(48);
            L.brand_label = r;
            L.brand_toggle = RECT{rx - LS(44), r.top + LS(12), rx, r.top + LS(36)};
        }
        if (L.embed) {
            RECT r = row(48);
            L.embname_label = r;
            L.embname_toggle = RECT{rx - LS(44), r.top + LS(12), rx, r.top + LS(36)};
            r = row(48);
            L.embwin_label = r;
            L.embwin_toggle = RECT{rx - LS(44), r.top + LS(12), rx, r.top + LS(36)};
            r = row(48);
            L.slot_click_label = r;
            L.slot_click_toggle = RECT{rx - LS(44), r.top + LS(12), rx, r.top + LS(36)};
        }
    }
    end_card();

    // ---- 2: 位置定位（原地直操拖动，彻底移除 0..2000 / 0..1200 X/Y 抽象滑杆） ----
    if (L.pos_visible) {
        begin_card();
        {
            RECT r = row(56);
            L.pos_action_row = r;
            L.arrange_reset_btn = RECT{rx - LS(86), r.top + LS(12), rx, r.top + LS(44)};
            L.arrange_btn = RECT{L.arrange_reset_btn.left - LS(8) - LS(178), r.top + LS(12),
                                 L.arrange_reset_btn.left - LS(8), r.top + LS(44)};
        }
        if (L.free) {
            RECT r = row(48);
            L.snap_row = r;
            L.snap_toggle = RECT{rx - LS(44), r.top + LS(12), rx, r.top + LS(36)};
        }
        if (L.fine_slider_visible) {
            RECT r = row(46);
            L.big_val = r;
            L.b_zero = RECT{rx - LS(62), r.top + LS(9), rx, r.top + LS(37)};
            L.slider = row(36);
        }
        L.pos_hint = RECT{cx + LS(18), vp_top + LS(y), rx, vp_top + LS(y + 24)};
        y += 24 + 8;
        end_card();
    }

    // ---- 3: 刷新与提醒 ----
    begin_card();
    {
        RECT r = row(48);
        L.freq_label = r;
        L.freq_seg = RECT{rx - LS(292), r.top + LS(10), rx, r.top + LS(38)};
    }
    {
        RECT r = row(48);
        L.row_reset_rem = r;
        L.reset_rem_toggle = RECT{rx - LS(44), r.top + LS(12), rx, r.top + LS(36)};
        L.reset_test_btn = RECT{L.reset_rem_toggle.left - LS(12) - LS(76), r.top + LS(10),
                                L.reset_rem_toggle.left - LS(12), r.top + LS(38)};
    }
    if (L.reset_opts_visible) {
        RECT r = row(48);
        L.row_reset_trig = r;
        L.reset_trig_seg = RECT{rx - LS(304), r.top + LS(10), rx, r.top + LS(38)};
        r = row(48);
        L.row_reset_mode = r;
        L.reset_mode_seg = RECT{rx - LS(264), r.top + LS(10), rx, r.top + LS(38)};
    }
    {
        RECT r = row(48);
        L.row_aihot_reset = r;
        L.aihot_reset_toggle = RECT{rx - LS(44), r.top + LS(12), rx, r.top + LS(36)};
    }
    {
        RECT r = row(48);
        L.row_notify = r;
        L.notify_toggle = RECT{rx - LS(44), r.top + LS(12), rx, r.top + LS(36)};
    }
    if (L.thr_visible) {
        RECT r = row(48);
        L.thr_k = r;
        mk_stepper(r, L.thr_k_dec, L.thr_k_val, L.thr_k_inc);
        r = row(48);
        L.thr_d = r;
        mk_stepper(r, L.thr_d_dec, L.thr_d_val, L.thr_d_inc);
    }
    {
        RECT r = row(48);
        L.row_agent = r;
        L.agent_toggle = RECT{rx - LS(44), r.top + LS(12), rx, r.top + LS(36)};
        L.agent_test_btn = RECT{L.agent_toggle.left - LS(12) - LS(76), r.top + LS(10),
                                L.agent_toggle.left - LS(12), r.top + LS(38)};
    }
    if (L.agent_opts_visible) {
        RECT r = row(48);
        L.row_agent_target = r;
        // 目标名比数值宽（「企业微信 (wecom)」）：值区放宽到 130 DIP，步进键相应左移
        L.agent_target_inc = RECT{rx - LS(28), r.top + LS(10), rx, r.top + LS(38)};
        L.agent_target_dec = RECT{rx - LS(196), r.top + LS(10), rx - LS(168), r.top + LS(38)};
        L.agent_target_val = RECT{rx - LS(164), r.top, rx - LS(34), r.bottom};
        r = row(48);
        L.row_agent_prio = r;
        L.agent_prio_seg = RECT{rx - LS(180), r.top + LS(10), rx, r.top + LS(38)};
        r = row(48);
        L.row_daily_report = r;
        L.daily_report_toggle = RECT{rx - LS(44), r.top + LS(12), rx, r.top + LS(36)};
        L.daily_report_send_btn = RECT{L.daily_report_toggle.left - LS(12) - LS(76), r.top + LS(10),
                                       L.daily_report_toggle.left - LS(12), r.top + LS(38)};
        if (L.daily_report_opts_visible) {
            r = row(48);
            L.row_daily_hour = r;
            mk_stepper(r, L.daily_hour_dec, L.daily_hour_val, L.daily_hour_inc);
        }
        L.agent_hint = row(22);
    }
    end_card();

    // ---- 4: 启动与数据 ----
    begin_card();
    {
        RECT r = row(48);
        L.row_auto = r;
        L.auto_toggle = RECT{rx - LS(44), r.top + LS(12), rx, r.top + LS(36)};
    }
    {
        RECT r = row(48);
        L.row_hotkey = r;
        L.hotkey_toggle = RECT{rx - LS(44), r.top + LS(12), rx, r.top + LS(36)};
    }
    {
        RECT r = row(48);
        L.row_clear = r;
        L.clear_btn = RECT{rx - LS(112), r.top + LS(9), rx, r.top + LS(39)};
    }
    end_card();

    L.content_bottom = vp_top + LS(y);
    L.viewport_bottom = vp_bottom;
    const int max_scroll = std::max(0, L.content_bottom + LS(12) - L.viewport_bottom);
    scroll_out = std::min(std::max(0, in.scroll), max_scroll);
    const int dy = -scroll_out;
    auto shift = [dy](RECT& r) {
        if (r.right > r.left || r.bottom > r.top) { r.top += dy; r.bottom += dy; }
    };
    for (int i = 0; i < 5; ++i) { shift(L.sec[i]); shift(L.card[i]); }
    shift(L.preview_box);
    for (int i = 0; i < 3; ++i) shift(L.preset[i]);
    shift(L.hud_row); shift(L.hud_toggle);
    shift(L.mode_row); shift(L.mode_seg); shift(L.mode_desc);
    shift(L.theme_label); shift(L.theme_seg);
    shift(L.adv_toggle_row);
    shift(L.layout_label); shift(L.seg_d); shift(L.seg_s);
    shift(L.font_label); shift(L.font_dec); shift(L.font_inc); shift(L.font_val);
    shift(L.color_label); shift(L.color_seg);
    shift(L.lowc_label); shift(L.lowc_toggle);
    shift(L.embicon_label); shift(L.embicon_toggle);
    shift(L.brand_label); shift(L.brand_toggle);
    shift(L.embname_label); shift(L.embname_toggle);
    shift(L.embwin_label); shift(L.embwin_toggle);
    shift(L.slot_click_label); shift(L.slot_click_toggle);
    shift(L.pos_action_row); shift(L.arrange_btn); shift(L.arrange_reset_btn);
    shift(L.snap_row); shift(L.snap_toggle);
    shift(L.big_val); shift(L.b_zero); shift(L.slider); shift(L.pos_hint);
    shift(L.freq_label); shift(L.freq_seg);
    shift(L.row_reset_rem); shift(L.reset_test_btn); shift(L.reset_rem_toggle);
    shift(L.row_reset_trig); shift(L.reset_trig_seg);
    shift(L.row_reset_mode); shift(L.reset_mode_seg);
    shift(L.row_aihot_reset); shift(L.aihot_reset_toggle);
    shift(L.row_notify); shift(L.notify_toggle);
    shift(L.thr_k); shift(L.thr_k_dec); shift(L.thr_k_val); shift(L.thr_k_inc);
    shift(L.thr_d); shift(L.thr_d_dec); shift(L.thr_d_val); shift(L.thr_d_inc);
    shift(L.row_agent); shift(L.agent_test_btn); shift(L.agent_toggle);
    shift(L.row_agent_target); shift(L.agent_target_dec); shift(L.agent_target_val);
    shift(L.agent_target_inc);
    shift(L.row_agent_prio); shift(L.agent_prio_seg);
    shift(L.row_daily_report); shift(L.daily_report_send_btn); shift(L.daily_report_toggle);
    shift(L.row_daily_hour); shift(L.daily_hour_dec); shift(L.daily_hour_val);
    shift(L.daily_hour_inc);
    shift(L.agent_hint);
    shift(L.row_auto); shift(L.auto_toggle);
    shift(L.row_hotkey); shift(L.hotkey_toggle);
    shift(L.row_clear); shift(L.clear_btn);
    return L;
}

} // namespace qb::ui
