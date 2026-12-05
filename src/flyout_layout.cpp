// flyout_layout.cpp — Quick Peek 战术快览浮层纯布局与屏幕锚定实现。
#include "flyout_layout.hpp"
#include <algorithm>

namespace qb::ui {

namespace {
inline RECT RC(int x, int y, int w, int h) { return RECT{x, y, x + w, y + h}; }
} // namespace

FlyoutLayout ComputeFlyoutLayout(const FlyoutIn& in, int dpi, int& scroll_out) {
    if (dpi <= 0) dpi = 96;
    auto LS = [dpi](int v) { return v * dpi / 96; };
    FlyoutLayout L{};
    const int W = LS(kFlyoutWDip);
    const int pad = LS(12);
    L.win_w = W;

    // ---- 固定顶栏（44 DIP） ----
    const int head_h = LS(kFlyoutHeadDip);
    L.header = RECT{0, 0, W, head_h};
    const int bsz = LS(28);
    const int by = (head_h - bsz) / 2;
    L.btn_studio = RC(W - pad - bsz, by, bsz, bsz);
    L.btn_pause = RC(L.btn_studio.left - LS(4) - bsz, by, bsz, bsz);
    L.btn_refresh = RC(L.btn_pause.left - LS(4) - bsz, by, bsz, bsz);

    int y = head_h + LS(8);

    // ---- 条件行动横幅（不随列表滚动，异常/新服务一眼可见） ----
    if (in.has_banner) {
        const int bh = in.banner_inline_edit ? LS(86) : LS(38);
        L.banner = RECT{pad, y, W - pad, y + bh};
        const int top_y = y + LS(6);
        int right_x = L.banner.right - LS(8);
        if (in.banner_dismissible && !in.banner_inline_edit) {
            L.banner_dismiss = RC(right_x - LS(24), top_y + LS(1), LS(24), LS(24));
            right_x = L.banner_dismiss.left - LS(4);
        }
        if (!in.banner_inline_edit) {
            L.banner_action = RC(right_x - LS(72), top_y, LS(72), LS(26));
        } else {
            const int ey = y + LS(42);
            L.banner_submit = RC(L.banner.right - LS(8) - LS(56), ey, LS(56), LS(32));
            L.banner_cancel = RC(L.banner_submit.left - LS(6) - LS(28), ey + LS(2), LS(28), LS(28));
            L.banner_edit = RECT{L.banner.left + LS(10), ey, L.banner_cancel.left - LS(6),
                                 ey + LS(32)};
        }
        y = L.banner.bottom + LS(8);
    }

    const int vp_top = y;
    const int foot_h = LS(kFlyoutFootDip);

    // ---- 列表自然内容流 ----
    int cy = vp_top;
    if (in.rows.empty() && in.paused_count == 0) {
        L.empty_box = RECT{pad, cy, W - pad, cy + LS(112)};
        L.empty_cta = RC((W - LS(136)) / 2, L.empty_box.bottom - LS(42), LS(136), LS(30));
        cy = L.empty_box.bottom + LS(8);
    } else {
        L.rows.resize(in.rows.size());
        for (size_t i = 0; i < in.rows.size(); ++i) {
            const FlyoutRowIn& ri = in.rows[i];
            int iy = cy + LS(34);
            FlyoutRowR rr{};
            if (ri.has_runway) {
                rr.runway = RECT{pad + LS(48), iy, W - pad - LS(10), iy + LS(20)};
                iy += LS(20);
            }
            if (ri.has_reset) {
                if (ri.has_runway) iy += LS(2);
                rr.reset_row = RECT{pad + LS(48), iy, W - pad - LS(10), iy + LS(18)};
                iy += LS(18);
            }
            if (ri.has_sub_pool) {
                iy += ri.has_reset ? LS(4) : LS(6);
                rr.sub_pool = RECT{pad + LS(10), iy, W - pad - LS(10), iy + LS(20)};
                iy += LS(20) + LS(6);
            } else {
                iy += ri.has_reset ? LS(6) : LS(8);
            }
            const int rh = std::max(LS(62), iy - cy);
            RECT r{pad, cy, W - pad, cy + rh};
            rr.row = r;
            rr.pin_btn = RC(r.right - LS(8) - LS(24), r.top + LS(8), LS(24), LS(24));
            L.rows[i] = rr;
            cy += rh + LS(6);
        }
        if (in.paused_count > 0) {
            L.paused_row = RECT{pad, cy, W - pad, cy + LS(28)};
            cy += LS(28) + LS(6);
        }
    }

    L.content_bottom = cy;
    const int natural_h = L.content_bottom + LS(4) + foot_h;
    const int max_h = LS(kFlyoutMaxHDip);
    L.win_h = std::min(natural_h, max_h);
    const int vp_bottom = L.win_h - foot_h - LS(4);
    L.list_vp = RECT{0, vp_top, W, std::max(vp_top, vp_bottom)};

    // 滚动钳制 + 列表项平移
    const int max_scroll = std::max<int>(0, L.content_bottom - (int)L.list_vp.bottom);
    scroll_out = std::min(std::max(0, in.scroll), max_scroll);
    const int dy = -scroll_out;
    auto shift = [dy](RECT& r) {
        if (r.right > r.left || r.bottom > r.top) { r.top += dy; r.bottom += dy; }
    };
    shift(L.empty_box);
    shift(L.empty_cta);
    for (auto& rr : L.rows) {
        shift(rr.row);
        shift(rr.pin_btn);
        shift(rr.runway);
        shift(rr.reset_row);
        shift(rr.sub_pool);
    }
    shift(L.paused_row);

    // ---- 固定底栏（38 DIP） ----
    L.footer = RECT{0, L.win_h - foot_h, W, L.win_h};
    const int fby = L.footer.top + (foot_h - LS(26)) / 2;
    L.btn_settings = RC(W - pad - LS(68), fby, LS(68), LS(26));
    L.btn_add = RC(L.btn_settings.left - LS(6) - LS(68), fby, LS(68), LS(26));
    return L;
}

POINT ComputeFlyoutAnchor(const RECT& anchor_rc, const RECT& work_rc, SIZE flyout_sz, int dpi) {
    if (dpi <= 0) dpi = 96;
    auto LS = [dpi](int v) { return v * dpi / 96; };
    const int margin = LS(8);
    int x = 0, y = 0;
    const bool has_anchor = anchor_rc.right > anchor_rc.left && anchor_rc.bottom > anchor_rc.top;
    if (has_anchor) {
        const int cx = (anchor_rc.left + anchor_rc.right) / 2;
        x = cx - flyout_sz.cx / 2;
        // 优先弹在锚点上方 8 DIP；顶部放不下则翻转到锚点下方
        y = anchor_rc.top - margin - flyout_sz.cy;
        if (y < work_rc.top + margin) {
            int yb = anchor_rc.bottom + margin;
            if (yb + flyout_sz.cy <= work_rc.bottom - margin) y = yb;
        }
    } else {
        x = work_rc.right - flyout_sz.cx - LS(12);
        y = work_rc.bottom - flyout_sz.cy - margin;
    }
    const int min_x = work_rc.left + margin;
    const int max_x = std::max(min_x, (int)(work_rc.right - margin - flyout_sz.cx));
    const int min_y = work_rc.top + margin;
    const int max_y = std::max(min_y, (int)(work_rc.bottom - margin - flyout_sz.cy));
    x = std::min(std::max(x, min_x), max_x);
    y = std::min(std::max(y, min_y), max_y);
    return POINT{x, y};
}

} // namespace qb::ui
