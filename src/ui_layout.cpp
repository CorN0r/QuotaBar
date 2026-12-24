// ui_layout.cpp — 纯布局/命中测试实现（与 tray_ui 抽出前逐行为等价；改动需带回归依据）。
#include "ui_layout.hpp"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <climits>

namespace qb::ui {

int SliderValueFrom(const RECT& rc, int vmin, int vmax, int x, int dpi) {
    int inset = 7 * dpi / 96;
    int track_l = rc.left + inset, track_r = rc.right - inset;
    if (track_r <= track_l) return vmin;
    int t = (x - track_l) * (vmax - vmin) / (track_r - track_l);
    return std::min(std::max(vmin, vmin + t), vmax);
}

std::vector<int> BuildDragOrder(int count, int from, int target) {
    std::vector<int> order;
    if (count <= 0) return order;
    order.reserve((size_t)count);
    for (int i = 0; i < count; ++i) order.push_back(i);
    if (from < 0 || from >= count) return order;
    int dst = std::min(std::max(target, 0), count - 1);
    if (dst == from) return order;
    int moved = order[(size_t)from];
    order.erase(order.begin() + from);
    order.insert(order.begin() + dst, moved);
    return order;
}

int ComputeGridDragSlot(POINT pt, int current_target, const std::vector<RECT>& slots) {
    const int n = (int)slots.size();
    if (n <= 0) return -1;
    if (n == 1) return 0;

    // 1. 精确落入某槽位：直接命中
    for (int i = 0; i < n; ++i) {
        if (PtInRect(&slots[(size_t)i], pt)) return i;
    }

    auto closest_x = [&](const std::vector<int>& row) {
        int best = row[0];
        int best_d = INT_MAX;
        for (int idx : row) {
            int cx = (slots[(size_t)idx].left + slots[(size_t)idx].right) / 2;
            int d = std::abs(pt.x - cx);
            if (d < best_d) {
                best_d = d;
                best = idx;
            }
        }
        return best;
    };

    int min_top = slots[0].top;
    int max_bot = slots[0].bottom;
    for (int i = 1; i < n; ++i) {
        min_top = std::min(min_top, (int)slots[(size_t)i].top);
        max_bot = std::max(max_bot, (int)slots[(size_t)i].bottom);
    }

    // 2. 越出网格上界 → 首行最近列
    if (pt.y < min_top) {
        std::vector<int> top_row;
        for (int i = 0; i < n; ++i)
            if (slots[(size_t)i].top == min_top) top_row.push_back(i);
        return closest_x(top_row);
    }

    // 3. 越出网格下界 → 末行最近列
    if (pt.y >= max_bot) {
        const int last_top = slots.back().top;
        std::vector<int> bot_row;
        for (int i = 0; i < n; ++i)
            if (slots[(size_t)i].top == last_top) bot_row.push_back(i);
        return closest_x(bot_row);
    }

    // 4. 位于某行的纵带内（列间隙或左右外侧，含双列奇数卡右下空槽）
    std::vector<int> in_row;
    for (int i = 0; i < n; ++i) {
        if (pt.y >= slots[(size_t)i].top && pt.y < slots[(size_t)i].bottom)
            in_row.push_back(i);
    }
    if (!in_row.empty()) {
        if (pt.x < slots[(size_t)in_row.front()].left) return in_row.front();
        if (pt.x >= slots[(size_t)in_row.back()].right) return in_row.back();
        // 严格处于同行两卡的水平间隙内：保持当前目标（滞回防抖）
        if (std::find(in_row.begin(), in_row.end(), current_target) != in_row.end())
            return current_target;
        return closest_x(in_row);
    }

    // 5. 处于两行之间的垂直间隙内：若当前目标紧邻该间隙则保持，否则选最近槽位
    int above_bot = INT_MIN, below_top = INT_MAX;
    for (int i = 0; i < n; ++i) {
        if (slots[(size_t)i].bottom <= pt.y)
            above_bot = std::max(above_bot, (int)slots[(size_t)i].bottom);
        if (slots[(size_t)i].top > pt.y)
            below_top = std::min(below_top, (int)slots[(size_t)i].top);
    }
    if (current_target >= 0 && current_target < n) {
        const RECT& cr = slots[(size_t)current_target];
        if (cr.bottom == above_bot || cr.top == below_top) return current_target;
    }

    int best = 0;
    long long best_d2 = LLONG_MAX;
    for (int i = 0; i < n; ++i) {
        long long cx = (slots[(size_t)i].left + slots[(size_t)i].right) / 2;
        long long cy = (slots[(size_t)i].top + slots[(size_t)i].bottom) / 2;
        long long dx = pt.x - cx;
        long long dy = pt.y - cy;
        long long d2 = dx * dx + dy * dy;
        if (d2 < best_d2) {
            best_d2 = d2;
            best = i;
        }
    }
    return best;
}

void StepSpring(float& pos, float& vel, float target, float response_sec, float dt_sec) {
    if (dt_sec <= 0.0f) return;
    if (response_sec <= 0.001f) {
        pos = target;
        vel = 0.0f;
        return;
    }
    const float w = 6.28318530718f / response_sec;
    const float x0 = pos - target;
    const float v0 = vel;
    const float e = std::exp(-w * dt_sec);
    const float c2 = v0 + w * x0;
    pos = target + (x0 + c2 * dt_sec) * e;
    vel = (v0 - w * c2 * dt_sec) * e;
}

float RubberBand(float overshoot, float dimension, float coeff) {
    if (overshoot == 0.0f || dimension <= 1.0f || coeff <= 0.0f) return 0.0f;
    const float a = std::fabs(overshoot);
    const float mag = (a * dimension * coeff) / (dimension + coeff * a);
    return overshoot > 0.0f ? mag : -mag;
}

int HitTestAt(const std::vector<HitW>& hits, POINT pt, const RECT& content,
              const RECT& vp, const RECT& extra) {
    for (const auto& h : hits) {
        if (!PtInRect(&h.rc, pt)) continue;
        if (content.right > content.left) {
            RECT ix{};
            if (IntersectRect(&ix, &h.rc, &content) != FALSE) {
                const RECT& clip = vp.right > vp.left ? vp : content;
                bool in_vp = IntersectRect(&ix, &h.rc, &clip) != FALSE;
                bool in_extra = extra.right > extra.left &&
                                IntersectRect(&ix, &h.rc, &extra) != FALSE;
                if (!in_vp && !in_extra) continue; // 已滚出视口的列表项不可点
            }
            // 与内容区无交集 = 侧栏/标题栏 chrome，恒可点
        }
        return h.id;
    }
    return -1;
}

RECT ClipHitRect(const RECT& rc, const RECT& clip) {
    RECT ix{};
    if (clip.right <= clip.left || clip.bottom <= clip.top) return ix;
    IntersectRect(&ix, &rc, &clip); // 无交集时 IntersectRect 置空矩形并返回 FALSE
    return ix;
}

} // namespace qb::ui
