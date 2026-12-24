// quota_layout.cpp — 额度页布局实现（纯函数，selftest 直接覆盖）。
// P2：紧凑等高卡片（取消内联手风琴与卡内大折线图）+ 600 DIP 自适应 2→1 列重排，
// 右侧检查器抽屉滑出时不挤压卡片内容。
#include "quota_layout.hpp"
#include <algorithm>

namespace qb::ui {

namespace {
inline RECT RC(int x, int y, int w, int h) { return RECT{x, y, x + w, y + h}; }
} // namespace

QuotaLayout ComputeQuotaLayout(const QuotaPageIn& in, const RECT& content, int dpi,
                               int& scroll_out) {
    if (dpi <= 0) dpi = 96;
    auto LS = [dpi](int v) { return v * dpi / 96; };
    QuotaLayout L;
    const int x0 = content.left, cw = content.right - content.left;
    const int y0 = content.top;
    const auto& accs = in.cards;
    L.empty_state = accs.empty();

    // 页头固定控件
    L.add_btn = RC(content.right - LS(112), y0 + LS(2), LS(112), LS(34));
    L.refresh_btn = RC(L.add_btn.left - LS(8) - LS(34), y0 + LS(2), LS(34), LS(34));
    L.summary_chip = RECT{x0, y0 + LS(6), std::max<int>(x0 + LS(120), (int)L.refresh_btn.left - LS(10)),
                          y0 + LS(30)};

    // 活动 / 已暂停分组
    for (size_t i = 0; i < accs.size(); ++i) {
        if (accs[i].active) L.vis_idx.push_back((int)i);
        else L.paused_idx.push_back((int)i);
    }

    int after_head = y0 + LS(52); // 与 kQuotaHeadDip 同源

    // ---- 零配置「环境雷达」冷启动视图 ----
    if (L.empty_state) {
        const int rw = std::min(cw, LS(680));
        const int rx = x0 + std::max(0, (cw - rw) / 2);
        const int pad = LS(24);
        int py = after_head + LS(8);
        const int card_top = py;
        py += pad;
        py += LS(60);
        py += LS(22);
        for (int i = 0; i < 2; ++i) {
            RECT row{rx + pad, py, rx + rw - pad, py + LS(52)};
            L.radar_local[i] = row;
            L.radar_local_btn[i] = RC(row.right - LS(14) - LS(96), row.top + LS(11), LS(96), LS(30));
            py += LS(52) + LS(8);
        }
        py += LS(12);
        py += LS(22);
        L.radar_key = RECT{rx + pad, py, rx + rw - pad, py + LS(38)};
        L.radar_key_eye = RC(L.radar_key.right - LS(8) - LS(28), py + LS(5), LS(28), LS(28));
        L.radar_key_clear = RC(L.radar_key_eye.left - LS(4) - LS(28), py + LS(5), LS(28), LS(28));
        py += LS(38) + LS(10);
        const int inner_w = rw - pad * 2;
        const int chip_w = (inner_w - LS(8) * (kRadarApiCount - 1)) / kRadarApiCount;
        for (int i = 0; i < kRadarApiCount; ++i)
            L.radar_type[i] = RC(rx + pad + i * (chip_w + LS(8)), py, chip_w, LS(32));
        py += LS(32) + LS(10);
        L.radar_alias = RECT{rx + pad + LS(52), py, rx + rw - pad, py + LS(34)};
        py += LS(34) + LS(8);
        L.radar_error = RECT{rx + pad, py, rx + rw - pad, py + LS(18)};
        py += LS(18) + LS(10);
        L.radar_create = RC(rx + rw - pad - LS(116), py, LS(116), LS(36));
        L.radar_console = RECT{rx + pad, py + LS(8),
                               std::max<int>(rx + pad + LS(100), (int)L.radar_create.left - LS(12)),
                               py + LS(28)};
        py += LS(36) + pad;
        L.radar_card = RECT{rx, card_top, rx + rw, py};
        L.content_bottom = py;
        L.viewport_bottom = content.bottom;
        const int max_scroll = std::max(0, L.content_bottom + LS(8) - L.viewport_bottom);
        scroll_out = std::min(std::max(0, in.scroll), max_scroll);
        const int dy = -scroll_out;
        auto shift = [dy](RECT& r) {
            if (r.right > r.left || r.bottom > r.top) { r.top += dy; r.bottom += dy; }
        };
        shift(L.radar_card);
        for (int i = 0; i < 2; ++i) { shift(L.radar_local[i]); shift(L.radar_local_btn[i]); }
        shift(L.radar_key); shift(L.radar_key_eye); shift(L.radar_key_clear);
        for (int i = 0; i < kRadarApiCount; ++i) shift(L.radar_type[i]);
        shift(L.radar_alias); shift(L.radar_error); shift(L.radar_console); shift(L.radar_create);
        return L;
    }

    // ---- 添加面板 ----
    if (in.add_open) {
        L.add_panel = RC(x0, after_head, cw, 0);
        const int px = L.add_panel.left + LS(18);
        const int pw = cw - LS(36);
        int py = L.add_panel.top + LS(14);
        py += LS(26) + LS(10);
        const int chip_w = (pw - LS(6) * (kAddTypeCount - 1)) / kAddTypeCount;
        for (int i = 0; i < kAddTypeCount; ++i)
            L.ap_type[i] = RC(px + i * (chip_w + LS(6)), py, chip_w, LS(32));
        py += LS(32) + LS(10);
        L.ap_alias = RECT{px + LS(54), py, px + pw, py + LS(34)};
        py += LS(34) + LS(8);
        L.ap_key = RECT{px + LS(54), py, px + pw, py + LS(34)};
        L.ap_key_eye = RC(L.ap_key.right - LS(8) - LS(26), py + LS(4), LS(26), LS(26));
        L.ap_key_copy = RC(L.ap_key_eye.left - LS(2) - LS(26), py + LS(4), LS(26), LS(26));
        L.ap_key_clear = RC(L.ap_key_copy.left - LS(2) - LS(26), py + LS(4), LS(26), LS(26));
        py += LS(34) + LS(8);
        L.ap_error = RECT{px + LS(54), py, px + pw, py + LS(18)};
        py += LS(18) + LS(8);
        const int foot_h = LS(32);
        L.ap_create = RC(px + pw - LS(94), py, LS(94), foot_h);
        L.ap_cancel = RC(L.ap_create.left - LS(8) - LS(72), py, LS(72), foot_h);
        L.ap_console = RECT{px, py + LS(7),
                            std::max<int>(px + LS(100), (int)L.ap_cancel.left - LS(12)),
                            py + LS(25)};
        py += foot_h + LS(14);
        L.add_panel.bottom = py;
        after_head = L.add_panel.bottom + LS(14);
    }

    // ---- 活动卡片网格（P2：≥600 DIP 2 列，<600 DIP 或右侧检查器打开时优雅退化为 1 列）----
    L.cols = (cw >= LS(600)) ? 2 : 1;
    const int gap = LS(16);
    const int card_w = L.cols == 2 ? (cw - gap) / 2 : cw;
    const size_t n = L.vis_idx.size();
    L.cards.resize(n);
    L.cr.resize(n);
    int ry = after_head;
    for (size_t i = 0; i < n;) {
        const size_t j = (L.cols == 2 && i + 1 < n) ? i + 1 : i;
        const int p = LS(18);
        for (size_t k = i; k <= j; ++k) {
            const int col_i = L.cols == 2 ? (int)(k - i) : 0;
            const int cx0 = x0 + col_i * (card_w + gap);
            const int cright = cx0 + card_w;
            QuotaCardR& r = L.cr[k];
            const int ai = L.vis_idx[k];
            const QuotaCardIn& ci = accs[ai];
            const int sp_n = std::min(std::max(ci.sub_pool_count, 0), kMaxSubPools);
            r.sub_pool_n = sp_n;

            int cy = ry + p;
            // 头部：拖拽抓手 + 徽章 + 别名 + 单一三态胶囊（86×26）
            r.grip = RC(cx0 + LS(4), cy + LS(12), LS(12), LS(16));
            r.scope_btn = RC(cright - p - LS(86), cy + LS(7), LS(86), LS(26));
            r.drag_zone = RECT{cx0 + LS(4), ry + LS(6), r.scope_btn.left - LS(6), cy + LS(40)};
            cy += LS(40) + LS(12);

            // 核心数值区（64 DIP）
            r.stats = RECT{cx0 + p, cy, cright - p, cy + LS(64)};
            cy += LS(64);

            // 续航 vs 重置双轨赛跑条（28 DIP）
            if (ci.has_runway) {
                cy += LS(8);
                r.runway = RECT{cx0 + p, cy, cright - p, cy + LS(28)};
                cy += LS(28);
            }

            // 次级池/拆账条
            for (int s = 0; s < sp_n; ++s) {
                cy += LS(s == 0 ? 8 : 6);
                r.sub_pool[s] = RECT{cx0 + p, cy, cright - p, cy + LS(26)};
                cy += LS(26);
            }

            // 紧凑页脚（左：控制台链接；右：「详情与设置 →」或「检查中」）
            const int foot_top = cy + LS(10);
            r.inspect_btn = RC(cright - p - LS(100), foot_top + LS(8), LS(100), LS(24));
            const int base_h = (r.inspect_btn.bottom - ry) + LS(14);
            L.cards[k] = RECT{cx0, ry, cright, ry + base_h};
        }
        const int row_h = std::max(L.cards[i].bottom, L.cards[j].bottom) - ry;
        for (size_t k = i; k <= j; ++k) L.cards[k].bottom = ry + row_h;
        ry += row_h + gap;
        i = j + 1;
    }

    // ---- 「已暂停监控」区：2 列奇数活跃卡时自然填入右下角空位，彻底消除网格黑洞 ----
    if (!L.paused_idx.empty()) {
        const bool slot_right_bottom = (L.cols == 2 && (n % 2 == 1));
        if (slot_right_bottom) {
            const int pleft = x0 + card_w + gap;
            const int pright = content.right;
            const int ptop = L.cards.back().top;
            int py = ptop + LS(50);
            for (size_t j = 0; j < L.paused_idx.size(); ++j) {
                RECT row{pleft + LS(14), py, pright - LS(14), py + LS(40)};
                L.paused_rows.push_back(row);
                RECT del = RC(row.right - LS(8) - LS(26), row.top + LS(7), LS(26), LS(26));
                RECT res = RC(del.left - LS(6) - LS(64), row.top + LS(7), LS(64), LS(26));
                L.paused_del.push_back(del);
                L.paused_resume.push_back(res);
                py += LS(40) + LS(8);
            }
            const int pbot = std::max((int)L.cards.back().bottom, py + LS(8));
            L.paused_box = RECT{pleft, ptop, pright, pbot};
            L.cards.back().bottom = pbot;
            ry = pbot + LS(12);
        } else {
            if (n > 0) ry += LS(2);
            const int ptop = ry;
            int py = ptop + LS(36);
            for (size_t j = 0; j < L.paused_idx.size(); ++j) {
                RECT row{x0 + LS(12), py, content.right - LS(12), py + LS(40)};
                L.paused_rows.push_back(row);
                RECT del = RC(row.right - LS(10) - LS(28), row.top + LS(6), LS(28), LS(28));
                RECT res = RC(del.left - LS(8) - LS(88), row.top + LS(6), LS(88), LS(28));
                L.paused_del.push_back(del);
                L.paused_resume.push_back(res);
                py += LS(40) + LS(6);
            }
            L.paused_box = RECT{x0, ptop, content.right, py + LS(8)};
            ry = L.paused_box.bottom + LS(12);
        }
    }

    L.content_bottom = ry;
    L.viewport_bottom = content.bottom;
    const int max_scroll = std::max(0, L.content_bottom + LS(8) - L.viewport_bottom);
    scroll_out = std::min(std::max(0, in.scroll), max_scroll);
    const int dy = -scroll_out;
    auto shift = [dy](RECT& r) {
        if (r.right > r.left || r.bottom > r.top) { r.top += dy; r.bottom += dy; }
    };
    shift(L.add_panel);
    for (int i = 0; i < kAddTypeCount; ++i) shift(L.ap_type[i]);
    shift(L.ap_alias); shift(L.ap_key);
    shift(L.ap_key_eye); shift(L.ap_key_copy); shift(L.ap_key_clear);
    shift(L.ap_error); shift(L.ap_create); shift(L.ap_cancel); shift(L.ap_console);
    for (auto& c : L.cards) shift(c);
    for (auto& r : L.cr) {
        shift(r.grip); shift(r.drag_zone); shift(r.scope_btn); shift(r.note);
        shift(r.stats); shift(r.runway);
        for (int s = 0; s < kMaxSubPools; ++s) shift(r.sub_pool[s]);
        shift(r.inspect_btn);
    }
    shift(L.paused_box);
    for (auto& r : L.paused_rows) shift(r);
    for (auto& r : L.paused_resume) shift(r);
    for (auto& r : L.paused_del) shift(r);
    return L;
}

} // namespace qb::ui
