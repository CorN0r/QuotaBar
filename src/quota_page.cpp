// quota_page.cpp — 额度页绘制（P2 紧凑等高卡片 + 续航赛跑条 + 次级模型池 + 环境雷达冷启动 +
// 底部已暂停折叠区；卡片内联设置与交互趋势图已升级至右侧 340 DIP 检查器抽屉）。
#include "tray_ui_internal.hpp"
#include "app.hpp"
#include <objidl.h> // GDI+ 头的前置要求
#include <gdiplus.h>
#include "providers.hpp"
#include "provider_icons.hpp"
#include "util.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace qb {

using ui::QuotaLayout;
using ui::QuotaCardR;

// 次级池/拆账条（P0.2：Antigravity Claude/GPT 池、GLM 月度 MCP、DeepSeek 赠金/充值）
static void DrawSubPoolRow(HDC hdc, const RECT& rc, const DetailSubPool& sp, int alpha) {
    if (rc.bottom <= rc.top) return;
    const bool dark = theme::UiIsDark();
    FillRr(hdc, rc, 8, dark ? RGB(0x0E, 0x12, 0x1B) : theme::kSInset);
    StrokeRr(hdc, rc, 8, dark ? RGB(0x21, 0x27, 0x35) : theme::kSBorderSoft, 150, 1.0f);
    const COLORREF dot_c = sp.tone == DetailTone::Ok
                               ? (dark ? RGB(75, 247, 212) : theme::kSSecondary)
                               : (sp.tone == DetailTone::Neutral ? theme::kSOutline
                                                                 : ToneColor(sp.tone));
    const COLORREF val_c = (sp.tone == DetailTone::Bad || sp.tone == DetailTone::Warn)
                               ? ToneColor(sp.tone)
                               : theme::kSOnSurfVar;
    const int cy = (rc.top + rc.bottom) / 2;
    if (dark && sp.tone != DetailTone::Neutral) Dot(hdc, rc.left + LS(11), cy, 9, dot_c, 50);
    Dot(hdc, rc.left + LS(11), cy, 5, dot_c, alpha);
    RECT name_rc{rc.left + LS(20), rc.top, rc.left + LS(128), rc.bottom};
    Txt(hdc, name_rc, sp.name.c_str(), theme::TypeSize::Mini, true, theme::kSOnSurfVar, 0, 1,
        nullptr, alpha);
    RECT val_rc{name_rc.right + LS(4), rc.top, rc.right - LS(10), rc.bottom};
    DrawMixedMono(hdc, val_rc, sp.summary, theme::TypeSize::Mini, true, val_c, 2, alpha);
}

static void DrawDashedRoundRect(HDC hdc, const RECT& rc, int rad_dip, COLORREF color, int alpha,
                                float stroke_dip = 1.0f) {
    theme::EnsureGdiplus();
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    const float x = (float)rc.left + 0.5f, y = (float)rc.top + 0.5f;
    const float w = (float)(rc.right - rc.left) - 1.0f, h = (float)(rc.bottom - rc.top) - 1.0f;
    if (w <= 2.0f || h <= 2.0f) return;
    const float r = std::min((float)LS(rad_dip), std::min(w, h) * 0.5f);
    const float d = r * 2.0f;
    Gdiplus::GraphicsPath p;
    p.AddArc(x, y, d, d, 180.0f, 90.0f);
    p.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    p.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    p.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    p.CloseFigure();
    const float pen_w = std::max(1.0f, LSf(stroke_dip));
    Gdiplus::Pen pen(Gdiplus::Color((BYTE)std::clamp(alpha, 0, 255), GetRValue(color),
                                    GetGValue(color), GetBValue(color)),
                     pen_w);
    Gdiplus::REAL dash[2] = {5.5f / std::max(1.0f, stroke_dip), 4.0f / std::max(1.0f, stroke_dip)};
    pen.SetDashPattern(dash, 2);
    g.DrawPath(&pen, &p);
}

static QuotaCardR OffsetCardR(QuotaCardR r, int dx, int dy) {
    auto mv = [dx, dy](RECT& rc) {
        if (rc.right > rc.left || rc.bottom > rc.top) OffsetRect(&rc, dx, dy);
    };
    mv(r.grip);
    mv(r.drag_zone);
    mv(r.scope_btn);
    mv(r.note);
    mv(r.stats);
    mv(r.runway);
    for (int s = 0; s < ui::kMaxSubPools; ++s) mv(r.sub_pool[s]);
    mv(r.inspect_btn);
    return r;
}

static RECT RoundRectF(float l, float t, float r, float b) {
    return RECT{(int)std::round(l), (int)std::round(t), (int)std::round(r), (int)std::round(b)};
}

static void DrawDropPlaceholder(HDC m, const RECT& rc, int target_slot, int from_vis, bool dark,
                                float lift) {
    if (rc.right <= rc.left + LS(24) || rc.bottom <= rc.top + LS(24)) return;
    const float al = std::clamp(0.45f + 0.55f * lift, 0.45f, 1.0f);
    const bool same_slot = (target_slot == from_vis);
    const COLORREF accent = same_slot ? theme::kSOutline : theme::kSPrimary;
    const COLORREF base_bg = dark ? RGB(0x0D, 0x11, 0x1B) : theme::kSInset;
    const COLORREF fill_c = Blend(accent, base_bg, same_slot ? 14 : (dark ? 32 : 24));
    FillRr(m, rc, 14, fill_c, (int)std::round(225.0f * al));
    DrawDashedRoundRect(m, rc, 14, accent, (int)std::round((same_slot ? 145.0f : 235.0f) * al),
                        same_slot ? 1.25f : 1.65f);

    wchar_t label[40];
    if (same_slot) wcscpy_s(label, L"原位置 · 松手保持不变");
    else swprintf_s(label, L"松手放到第 %d 位", target_slot + 1);
    const SIZE ts = Measure(m, label, theme::TypeSize::Cap, !same_slot, accent);
    const int pw = std::min<int>((int)(rc.right - rc.left) - LS(24), (int)ts.cx + LS(34));
    const int ph = LS(28);
    const int cx = (rc.left + rc.right) / 2;
    const int cy = (rc.top + rc.bottom) / 2;
    if (pw > LS(40)) {
        RECT pill{cx - pw / 2, cy - ph / 2, cx + pw / 2, cy + ph / 2};
        FillRr(m, pill, 14, Blend(accent, base_bg, same_slot ? 24 : (dark ? 48 : 30)),
               (int)std::round(235.0f * al));
        StrokeRr(m, pill, 14, accent, (int)std::round((same_slot ? 115.0f : 195.0f) * al), 1.0f);
        Dot(m, pill.left + LS(12), cy, 6, accent, (int)std::round(240.0f * al));
        Txt(m, RECT{pill.left + LS(21), pill.top, pill.right - LS(10), pill.bottom}, label,
            theme::TypeSize::Cap, !same_slot, same_slot ? theme::kSOnSurfVar : accent, 0, 1,
            nullptr, (int)std::round(245.0f * al));
    }
}

// 添加面板的类型 chips 序（与 g_q.add_type 对应）
const AccountType kAddTypes[ui::kAddTypeCount] = {AccountType::Kimi,        AccountType::Codex,
                                                  AccountType::Glm,         AccountType::Deepseek,
                                                  AccountType::Antigravity, AccountType::OpenRouter};
static const AccountType kRadarApiTypes[ui::kRadarApiCount] = {
    AccountType::Kimi, AccountType::Glm, AccountType::Deepseek, AccountType::OpenRouter};

const wchar_t* AddTypeLabel(int i) {
    switch (kAddTypes[i]) {
        case AccountType::Codex: return L"Codex";
        case AccountType::Glm: return L"GLM";
        case AccountType::Deepseek: return L"DeepSeek";
        case AccountType::Antigravity: return L"Antigravity";
        case AccountType::OpenRouter: return L"OpenRouter";
        default: return L"Kimi Code";
    }
}
const wchar_t* AddTypeKeyPlaceholder(int i) {
    switch (kAddTypes[i]) {
        case AccountType::Deepseek: return L"请输入 sk-dsk-... 凭据密钥";
        case AccountType::Glm: return L"请输入智谱 bigmodel.cn API Key...";
        case AccountType::OpenRouter: return L"请输入 sk-or-v1-...（普通 Key / Management Key 均可）";
        case AccountType::Codex: return L"";
        case AccountType::Antigravity: return L"";
        default: return L"请输入 sk-kimi-... 凭证密钥";
    }
}
const wchar_t* LocalCredentialStatus(AccountType t, bool ready, bool compact) {
    const bool ag = t == AccountType::Antigravity;
    if (compact) {
        if (ag) return ready ? L"hub 已就绪" : L"Antigravity 未运行";
        return ready ? L"auth.json 已就绪" : L"未登录 Codex";
    }
    if (ag) return ready ? L"免填 Key · 本机 Antigravity hub 已就绪（只读）"
                         : L"未运行 · 启动 Antigravity 并登录后自动连接";
    return ready ? L"免填 Key · ~/.codex/auth.json 已就绪（只读）"
                 : L"未就绪 · 终端运行 codex auth login 后自动读取";
}

// ComputeQuota：从 App 全量账户与 DetailCards 快照输入（单一来源，Paint 与 Relayout 同口径）
static ui::QuotaPageIn BuildQuotaPageInFromActive(const std::vector<AccountState>& accs,
                                                  const std::vector<DetailCard>& active_cards) {
    ui::QuotaPageIn in;
    in.add_open = g_q.add_open;
    in.scroll = g_q.scroll;
    size_t ai = 0;
    for (size_t i = 0; i < accs.size(); ++i) {
        ui::QuotaCardIn c;
        c.active = accs[i].cfg.enabled;
        if (c.active) {
            if (ai < active_cards.size()) {
                const HeroWindowPick hp = PickHeroWindows(active_cards[ai]);
                c.has_runway =
                    hp.hero >= 0 || active_cards[ai].runway.verdict != RunwayVerdict::None;
                c.sub_pool_count = (int)active_cards[ai].sub_pools.size();
            }
            ++ai;
        }
        in.cards.push_back(c);
    }
    return in;
}

static QuotaLayout ComputeQuotaPreviewFromIn(ui::QuotaPageIn in, const RECT& content, int from_vis,
                                             int target_slot) {
    std::vector<size_t> active_pos;
    for (size_t i = 0; i < in.cards.size(); ++i)
        if (in.cards[i].active) active_pos.push_back(i);
    const int n = (int)active_pos.size();
    if (n >= 2 && from_vis >= 0 && from_vis < n) {
        const auto perm = ui::BuildDragOrder(n, from_vis, target_slot);
        std::vector<ui::QuotaCardIn> orig = in.cards;
        for (int s = 0; s < n; ++s)
            in.cards[active_pos[(size_t)s]] = orig[active_pos[(size_t)perm[(size_t)s]]];
    }
    int sc = g_q.scroll;
    return ui::ComputeQuotaLayout(in, content, g_layout_dpi, sc);
}

QuotaLayout ComputeQuota(App* app, const RECT& content) {
    const auto active_cards = app->DetailCards(true);
    ui::QuotaPageIn in = BuildQuotaPageInFromActive(app->Accounts(), active_cards);
    return ui::ComputeQuotaLayout(in, content, g_layout_dpi, g_q.scroll);
}

QuotaLayout ComputeQuotaPreview(App* app, const RECT& content, int from_vis, int target_slot) {
    const auto active_cards = app->DetailCards(true);
    ui::QuotaPageIn in = BuildQuotaPageInFromActive(app->Accounts(), active_cards);
    return ComputeQuotaPreviewFromIn(std::move(in), content, from_vis, target_slot);
}

// 将拖拽悬浮卡坐标按边界橡皮筋软钳制，并实时重算目标槽位（1:1 零延迟响应）
void SyncCardDragMotion(HWND h, App* app, const RECT& content) {
    (void)h;
    if (!app || !g_card_drag.Dragging()) return;
    const int raw_x = g_cursor_pt.x - g_card_drag.grab_offset.x;
    const int raw_y = g_cursor_pt.y - g_card_drag.grab_offset.y;
    const float min_x = (float)(content.left - LS(8));
    const float max_x = std::max(min_x, (float)(content.right - g_card_drag.orig_w + LS(8)));
    const float min_y = (float)(content.top + LS(kQuotaHeadDip) - LS(6));
    const float max_y = std::max(min_y, (float)(content.bottom - g_card_drag.orig_h + LS(14)));

    auto clamp_rb = [](float v, float lo, float hi, float dim) {
        if (v < lo) return lo + ui::RubberBand(v - lo, dim, 0.35f);
        if (v > hi) return hi + ui::RubberBand(v - hi, dim, 0.35f);
        return v;
    };
    g_card_drag.float_x = clamp_rb((float)raw_x, min_x, max_x, (float)LS(90));
    g_card_drag.float_y = clamp_rb((float)raw_y, min_y, max_y, (float)LS(100));

    POINT center_doc{(int)std::round(g_card_drag.float_x + g_card_drag.orig_w * 0.5f),
                     (int)std::round(g_card_drag.float_y + g_card_drag.orig_h * 0.5f) + g_q.scroll};
    g_card_drag.target_slot =
        ui::ComputeGridDragSlot(center_doc, g_card_drag.target_slot, g_card_drag.base_slots_doc);
    if (!theme::AnimationsEnabled()) {
        g_card_drag.slots.clear();
        g_card_drag.ph_init = false;
    }
}

// 按已构好的 QuotaPageIn 驱动自动滚屏与弹簧步进（可在 WM_TIMER 与 PaintQuota 双路径调用，
// 解析闭式弹簧无条件稳定，彻底消除高 DPI 下 WM_MOUSEMOVE 饿死 WM_TIMER 造成的卡滞）
static bool StepCardDragMotionWithIn(HWND h, App* app, const RECT& content, ui::QuotaPageIn& in) {
    if (!app || !g_card_drag.Animating()) return false;
    const int64_t now = NowMono();
    float dt = 0.016f;
    if (g_card_drag.last_tick_ms > 0) {
        const int64_t elapsed = now - g_card_drag.last_tick_ms;
        if (elapsed <= 0) return true; // 同一毫秒内已步进过（Paint 紧随 Timer），不重复扣算
        dt = std::clamp((float)elapsed / 1000.0f, 0.001f, 0.250f);
    }
    g_card_drag.last_tick_ms = now;

    in.scroll = g_q.scroll;
    QuotaLayout base_L = ui::ComputeQuotaLayout(in, content, g_layout_dpi, g_q.scroll);
    const int n = (int)base_L.vis_idx.size();
    const auto& accs = app->Accounts();
    if (g_card_drag.Dragging() && (g_card_drag.from_vis >= n || n < 2)) {
        g_card_drag.ResetAll();
        return false;
    }

    // 拖拽贴近视口上下缘时平滑自动滚屏（仅当内容可滚时触发）
    if (g_card_drag.Dragging()) {
        const int max_sc = std::max(0, base_L.content_bottom + LS(8) - base_L.viewport_bottom);
        if (max_sc > 0) {
            const int vp_top = content.top + LS(kQuotaHeadDip);
            const int vp_bot = content.bottom;
            const int zone = LS(44);
            int dsc = 0;
            if (g_cursor_pt.y >= vp_top - LS(24) && g_cursor_pt.y < vp_top + zone && g_q.scroll > 0) {
                float r = std::clamp((float)(vp_top + zone - g_cursor_pt.y) / (float)zone, 0.0f, 1.0f);
                dsc = -(int)std::round(LSf(540.0f) * r * dt);
            } else if (g_cursor_pt.y > vp_bot - zone && g_cursor_pt.y <= vp_bot + LS(36) &&
                       g_q.scroll < max_sc) {
                float r = std::clamp((float)(g_cursor_pt.y - (vp_bot - zone)) / (float)zone, 0.0f, 1.0f);
                dsc = (int)std::round(LSf(540.0f) * r * dt);
            }
            if (dsc != 0) {
                const int old_sc = g_q.scroll;
                g_q.scroll += dsc;
                in.scroll = g_q.scroll;
                base_L = ui::ComputeQuotaLayout(in, content, g_layout_dpi, g_q.scroll);
                const int actual = g_q.scroll - old_sc;
                if (actual != 0) {
                    g_card_drag.ShiftY(-actual);
                    SyncCardDragMotion(h, app, content);
                }
            }
        }
    }

    const bool anim_on = theme::AnimationsEnabled();
    const float lift_tgt = g_card_drag.Dragging() ? 1.0f : 0.0f;
    if (anim_on) {
        ui::StepSpring(g_card_drag.lift, g_card_drag.lift_vel, lift_tgt,
                       g_card_drag.Dragging() ? 0.11f : 0.16f, dt);
    } else {
        g_card_drag.lift = lift_tgt;
        g_card_drag.lift_vel = 0.0f;
    }

    // 构造各活动卡目标矩形（拖拽中按预览排列，归位期按实际排列）
    std::vector<RECT> targets((size_t)n);
    if (g_card_drag.Dragging()) {
        const auto perm = ui::BuildDragOrder(n, g_card_drag.from_vis, g_card_drag.target_slot);
        const QuotaLayout prev_L =
            ComputeQuotaPreviewFromIn(in, content, g_card_drag.from_vis, g_card_drag.target_slot);
        for (int s = 0; s < n; ++s) {
            const int vi = perm[(size_t)s];
            if (vi >= 0 && vi < n) targets[(size_t)vi] = prev_L.cards[(size_t)s];
        }
        const int tgt_s = std::clamp(g_card_drag.target_slot, 0, n - 1);
        const RECT& ph_tgt = prev_L.cards[(size_t)tgt_s];
        if (!g_card_drag.ph_init || !anim_on) {
            g_card_drag.ph_l = (float)ph_tgt.left;
            g_card_drag.ph_t = (float)ph_tgt.top;
            g_card_drag.ph_r = (float)ph_tgt.right;
            g_card_drag.ph_b = (float)ph_tgt.bottom;
            g_card_drag.ph_vl = g_card_drag.ph_vt = g_card_drag.ph_vr = g_card_drag.ph_vb = 0.0f;
            g_card_drag.ph_init = true;
        } else {
            ui::StepSpring(g_card_drag.ph_l, g_card_drag.ph_vl, (float)ph_tgt.left, 0.16f, dt);
            ui::StepSpring(g_card_drag.ph_t, g_card_drag.ph_vt, (float)ph_tgt.top, 0.16f, dt);
            ui::StepSpring(g_card_drag.ph_r, g_card_drag.ph_vr, (float)ph_tgt.right, 0.16f, dt);
            ui::StepSpring(g_card_drag.ph_b, g_card_drag.ph_vb, (float)ph_tgt.bottom, 0.16f, dt);
        }
    } else {
        for (int i = 0; i < n; ++i) targets[(size_t)i] = base_L.cards[(size_t)i];
    }

    // 同步/步进每张卡片的弹簧位置（按 account_id 绑定，跨重排零跳变）
    std::vector<CardMotionSlot> next_slots;
    next_slots.reserve((size_t)n);
    float max_err = 0.0f;
    float max_vel = 0.0f;
    for (int i = 0; i < n; ++i) {
        if (g_card_drag.Dragging() && i == g_card_drag.from_vis) continue;
        const std::string& id = accs[(size_t)base_L.vis_idx[(size_t)i]].cfg.id;
        const RECT& tgt = targets[(size_t)i];
        CardMotionSlot slot;
        if (CardMotionSlot* prev = g_card_drag.FindSlot(id)) {
            slot = *prev;
        } else {
            slot.id = id;
            slot.l = (float)base_L.cards[(size_t)i].left;
            slot.t = (float)base_L.cards[(size_t)i].top;
            slot.r = (float)base_L.cards[(size_t)i].right;
            slot.b = (float)base_L.cards[(size_t)i].bottom;
        }
        const float resp =
            (!g_card_drag.Dragging() && id == g_card_drag.settling_id) ? 0.19f : 0.18f;
        if (anim_on) {
            ui::StepSpring(slot.l, slot.vl, (float)tgt.left, resp, dt);
            ui::StepSpring(slot.t, slot.vt, (float)tgt.top, resp, dt);
            ui::StepSpring(slot.r, slot.vr, (float)tgt.right, resp, dt);
            ui::StepSpring(slot.b, slot.vb, (float)tgt.bottom, resp, dt);
        } else {
            slot.l = (float)tgt.left;
            slot.t = (float)tgt.top;
            slot.r = (float)tgt.right;
            slot.b = (float)tgt.bottom;
            slot.vl = slot.vt = slot.vr = slot.vb = 0.0f;
        }
        max_err = std::max(max_err, std::fabs(slot.l - (float)tgt.left));
        max_err = std::max(max_err, std::fabs(slot.t - (float)tgt.top));
        max_err = std::max(max_err, std::fabs(slot.r - (float)tgt.right));
        max_err = std::max(max_err, std::fabs(slot.b - (float)tgt.bottom));
        max_vel = std::max(max_vel, std::fabs(slot.vl));
        max_vel = std::max(max_vel, std::fabs(slot.vt));
        max_vel = std::max(max_vel, std::fabs(slot.vr));
        max_vel = std::max(max_vel, std::fabs(slot.vb));
        next_slots.push_back(std::move(slot));
    }
    g_card_drag.slots = std::move(next_slots);

    if (!g_card_drag.Dragging()) {
        if (!anim_on || (max_err < 0.45f && max_vel < 2.0f && g_card_drag.lift < 0.01f &&
                         std::fabs(g_card_drag.lift_vel) < 0.05f)) {
            g_card_drag.ResetAll();
            return false;
        }
    }
    return true;
}

bool StepCardDragMotion(HWND h, App* app, const RECT& content) {
    if (!app || !g_card_drag.Animating()) return false;
    const auto active_cards = app->DetailCards(true);
    ui::QuotaPageIn in = BuildQuotaPageInFromActive(app->Accounts(), active_cards);
    return StepCardDragMotionWithIn(h, app, content, in);
}

struct QuotaHoverTip {
    bool active = false;
    RECT anchor{};
    std::wstring text;
};

struct CardPaintOpts {
    bool interactive = true; // 拖拽中为 false：不注册干扰悬停追光与节奏气泡
    bool floating = false;   // 悬浮拖拽中或松手归位中的置顶卡
    bool pressing = false;   // 按下待起拖的瞬时响应态
    float lift = 0.0f;       // 0..1 抬起强度（控制柔和阴影与微光边框）
};

void PaintQuotaCard(HDC m, App* app, HWND h, const RECT& card, const DetailCard& c,
                    QuotaCardR& r, int vis_i, QuotaHoverTip& hover_tip,
                    const CardPaintOpts& opts = CardPaintOpts{}) {
    (void)h;
    const auto& accs = app->Accounts();
    const int ai = g_qlayout.vis_idx[vis_i];
    const AccountState& st = accs[ai];
    const bool selected = g_insp.Open() && g_insp.account_id == st.cfg.id;
    const bool dark = theme::UiIsDark();
    const int base = kWAccBase + vis_i * kAccStride;
    const int p = LS(18);
    const int alpha = c.dimmed ? 155 : 255;

    const HeroWindowPick hp = PickHeroWindows(c);
    DetailTone card_tone = DetailTone::Ok;
    if (c.status_tone == DetailTone::Bad || c.status_tone == DetailTone::Warn) {
        card_tone = c.status_tone;
    } else if (hp.hero >= 0) {
        card_tone = EvalWindowGlowTone(c.rows[hp.hero], c);
    } else if (c.runway.tone == DetailTone::Bad || c.runway.tone == DetailTone::Warn) {
        card_tone = c.runway.tone;
    }

    // ---- 卡体：抬起柔和投影 + 哑光暗玻璃 + 鼠标追光 + 异常/选中/浮起柔染边框 ----
    if (opts.floating && opts.lift > 0.01f) {
        DrawCardElevationShadow(m, card, LS(14), opts.lift, dark, g_layout_dpi);
    }
    const bool card_hot =
        opts.floating || opts.pressing || (opts.interactive && PtInRect(&card, g_cursor_pt) != FALSE);
    const bool has_tint =
        opts.floating || selected || card_tone == DetailTone::Bad || card_tone == DetailTone::Warn;
    const COLORREF tint_col =
        (opts.floating || selected) ? theme::kSPrimary : GlowAccentColor(card_tone);
    const POINT spot_pt = opts.interactive ? g_cursor_pt : POINT{-1, -1};
    DrawObsidianCard(m, card, LS(14), dark, card_hot, tint_col, has_tint, spot_pt);
    if (opts.floating && opts.lift > 0.01f) {
        StrokeRr(m, card, 14, theme::kSPrimary,
                 (int)std::round(225.0f * std::clamp(opts.lift, 0.0f, 1.0f)), 1.6f);
    } else if (opts.pressing) {
        StrokeRr(m, card, 14, theme::kSPrimary, 145, 1.25f);
    } else if (selected) {
        StrokeRr(m, card, 14, theme::kSPrimary, 210, 1.5f);
    }

    // ---- 头行：拖拽抓手 + 去套娃统一图标 + 别名/标签/去重副题 + 低调玻璃三态胶囊 ----
    const COLORREF grip_col =
        (opts.floating || opts.pressing) ? theme::kSPrimary
                                         : (card_hot ? theme::kSOnSurfVar : theme::kSOutlineVar);
    const int grip_alpha = (opts.floating || opts.pressing) ? 245 : (card_hot ? 215 : 88);
    Icon(m, IcGrip, r.grip, grip_col, grip_alpha, (opts.floating || opts.pressing) ? 1.65f : 1.4f);

    RECT badge = RC(card.left + p, card.top + p + LS(1), LS(38), LS(38));
    DrawUnifiedProviderBadge(m, badge, st.cfg.type, c.badge,
                             app->Cfg().display.embed_brand_icons, g_layout_dpi);
    int tx = badge.right + LS(12);

    // 单一三态胶囊（降噪为哑光玻璃胶囊，仅图钉图标点蓝；先注册命中优先于拖拽热区）
    {
        const bool pinned = st.cfg.Scope() == AccountScope::Pinned;
        const bool sh = Hot(base + kAccScope), sd = Down(base + kAccScope);
        COLORREF sbg = sd ? theme::kSSurfHigh2
                          : (sh ? (dark ? RGB(0x27, 0x2E, 0x3D) : theme::kSSurfHigh)
                                : (dark ? RGB(0x1D, 0x22, 0x2F) : theme::kSInset));
        COLORREF sbr = (sh || sd) ? theme::kSOutline : (dark ? RGB(0x2B, 0x33, 0x45) : theme::kSCardBorder);
        COLORREF ic_c = pinned ? theme::kSPrimary : theme::kSOutline;
        COLORREF tx_c = (sh || sd) ? theme::kSOnSurf : theme::kSOnSurfVar;
        FillRr(m, r.scope_btn, 13, sbg);
        StrokeRr(m, r.scope_btn, 13, sbr, 180, 1.0f);
        Icon(m, pinned ? IcPin : IcMonitor,
             RC(r.scope_btn.left + LS(8), (r.scope_btn.top + r.scope_btn.bottom) / 2 - LS(6),
                LS(12), LS(12)),
             ic_c, 255, 1.5f);
        Txt(m, RECT{r.scope_btn.left + LS(23), r.scope_btn.top, r.scope_btn.right - LS(6),
                    r.scope_btn.bottom},
            pinned ? L"任务栏 ▾" : L"仅面板 ▾", theme::TypeSize::Mini, false, tx_c, 0, 1);
        AddHit(r.scope_btn, base + kAccScope);
    }

    int hdr_right = r.scope_btn.left - LS(8);
    if (!c.status_text.empty() && c.status_tone != DetailTone::Ok) {
        std::wstring short_chip = c.status_text;
        if (st.snap.status == FetchStatus::AuthError) short_chip = L"密钥失效";
        else if (st.snap.status == FetchStatus::ProtocolError) short_chip = L"接口变化";
        else if (st.snap.status == FetchStatus::QueryRateLimited) short_chip = L"限频中";
        COLORREF ctone = ToneColor(c.status_tone);
        SIZE stx = Measure(m, short_chip.c_str(), theme::TypeSize::Mini, true, ctone);
        const int chip_h = LS(22);
        const int chip_w = stx.cx + LS(24);
        RECT chr{hdr_right - chip_w, card.top + p + LS(9), hdr_right,
                 card.top + p + LS(9) + chip_h};
        if (chr.left > tx + LS(108)) {
            FillRr(m, chr, 11, Blend(ctone, theme::kSSurf, 40));
            StrokeRr(m, chr, 11, Blend(ctone, theme::kSSurf, 120), 150, 1.0f);
            Dot(m, chr.left + LS(9), (chr.top + chr.bottom) / 2, 6, ctone, alpha);
            Txt(m, RECT{chr.left + LS(16), chr.top, chr.right - LS(5), chr.bottom},
                short_chip.c_str(), theme::TypeSize::Mini, true, ctone, 0, 1, nullptr, alpha);
            hdr_right = chr.left - LS(8);
        }
    }

    SIZE tsz = Measure(m, c.title.c_str(), theme::TypeSize::Head, true, theme::kSOnSurf);
    Txt(m, RECT{tx, card.top + p - LS(2), std::min<int>((int)(tx + tsz.cx + LS(6)), hdr_right),
                card.top + p + LS(20)},
        c.title.c_str(), theme::TypeSize::Head, true, theme::kSOnSurf, 0, 1, nullptr, alpha);
    int tag_x = tx + tsz.cx + LS(8);
    {
        const wchar_t* tag = TypeTag(c.badge);
        SIZE gsz = Measure(m, tag, theme::TypeSize::Mini, false, theme::kSOnSurfVar);
        RECT tchr{tag_x, card.top + p + LS(2), tag_x + gsz.cx + LS(12), card.top + p + LS(20)};
        if (tchr.right <= hdr_right) {
            FillRr(m, tchr, 6, dark ? RGB(0x21, 0x26, 0x33) : theme::kSInset);
            StrokeRr(m, tchr, 6, dark ? RGB(0x2D, 0x34, 0x45) : theme::kSBorderSoft, 150, 1.0f);
            Txt(m, tchr, tag, theme::TypeSize::Mini, false, theme::kSOnSurfVar, 1, 1, nullptr,
                alpha);
            tag_x = tchr.right + LS(5);
        }
    }
    if (st.cfg.type == AccountType::Antigravity && !c.sub_pools.empty()) {
        const int gw = Measure(m, L"Gemini", theme::TypeSize::Mini, false, 0).cx + LS(12);
        RECT gr{tag_x, card.top + p + LS(2), tag_x + gw, card.top + p + LS(20)};
        if (gr.right <= hdr_right) {
            FillRr(m, gr, 6, dark ? RGB(0x1C, 0x22, 0x30) : theme::kSInset);
            Txt(m, gr, L"Gemini", theme::TypeSize::Mini, false, theme::kSOutline, 1, 1, nullptr,
                alpha);
        }
    }

    // 副标题去重（如「Codex · ChatGPT 订阅」→「ChatGPT 订阅」）
    std::wstring clean_sub = c.subtitle;
    const std::wstring dup_pref = c.title + L" · ";
    if (clean_sub.rfind(dup_pref, 0) == 0 && clean_sub.size() > dup_pref.size())
        clean_sub = clean_sub.substr(dup_pref.size());
    Txt(m, RECT{tx, card.top + p + LS(20), hdr_right - LS(22), card.top + p + LS(38)},
        clean_sub.c_str(), theme::TypeSize::Cap, false, theme::kSOutline, 0, 1, nullptr, alpha);
    RECT note_hit = RC(tx + Measure(m, clean_sub.c_str(), theme::TypeSize::Cap, false,
                                    theme::kSOutline)
                                .cx +
                           LS(8),
                       card.top + p + LS(21), LS(18), LS(18));
    if (note_hit.right > hdr_right)
        note_hit = RC(hdr_right - LS(20), card.top + p + LS(21), LS(18), LS(18));
    Icon(m, IcInfo, RC(note_hit.left + LS(2), note_hit.top + LS(2), LS(14), LS(14)),
         Hot(base + kAccNote) ? theme::kSOnSurfVar : theme::kSOutline, alpha);
    AddHit(note_hit, base + kAccNote);
    r.note = note_hit;
    AddHit(r.drag_zone, base + kAccDrag);

    // ---- 核心数值区（微发光渐变圆环 + 紧凑 % 排版 + 混排等宽倒计时） ----
    const RECT& stats = r.stats;
    FillRr(m, stats, 12, dark ? RGB(0x0E, 0x12, 0x1B) : theme::kSInset);
    StrokeRr(m, stats, 12, dark ? RGB(0x21, 0x27, 0x36) : theme::kSBorderSoft, 180, 1.0f);
    const int mid = (stats.left + stats.right) / 2;
    if (!c.rows.empty()) {
        RECT vline{mid, stats.top + LS(12), mid + 1, stats.bottom - LS(12)};
        SetDCBrushColor(m, dark ? RGB(0x21, 0x27, 0x36) : theme::kSBorderSoft);
        FillRect(m, &vline, (HBRUSH)GetStockObject(DC_BRUSH));
    }
    if (c.rows.empty()) {
        std::wstring tip = (c.status_tone == DetailTone::Info)
                               ? L"正在获取最新配额…"
                               : (!c.note.empty() ? c.note : L"暂无额度窗口数据");
        Txt(m, RECT{stats.left + LS(14), stats.top, stats.right - LS(14), stats.bottom},
            tip.c_str(), theme::TypeSize::Cap, false, theme::kSOutline, 0, 1, nullptr, alpha);
    } else if (ProviderIsMoneyAccount(st.cfg.type)) {
        const DetailWindowRow& rw = c.rows[0];
        COLORREF vc = rw.tone == DetailTone::Neutral ? theme::kSOnSurf : ToneColor(rw.tone);
        const std::wstring left_lab = rw.reset_text.empty() ? std::wstring(L"可用余额") : rw.reset_text;
        const std::wstring cur_tag = rw.label.empty() ? std::wstring(L"CNY") : rw.label;
        const SIZE lsz = Measure(m, left_lab.c_str(), theme::TypeSize::Mini, false, theme::kSOutline);
        const SIZE csz = Measure(m, cur_tag.c_str(), theme::TypeSize::Mini, false, theme::kSOutline,
                                 theme::kFontMono);
        Txt(m, RECT{stats.left + LS(14), stats.top + LS(10), mid - LS(10), stats.top + LS(24)},
            left_lab.c_str(), theme::TypeSize::Mini, false, theme::kSOutline, 0, 0, nullptr, alpha);
        const int cur_x = stats.left + LS(14) + lsz.cx + LS(6);
        const int cur_w = std::max(LS(28), (int)csz.cx + LS(10));
        if (cur_x + cur_w <= mid - LS(6)) {
            RECT cur_rc{cur_x, stats.top + LS(9), cur_x + cur_w, stats.top + LS(23)};
            FillRr(m, cur_rc, 3, theme::kSSurfHigh2);
            Txt(m, cur_rc, cur_tag.c_str(), theme::TypeSize::Mini, false, theme::kSOutline, 1, 1,
                theme::kFontMono, alpha);
        }
        Txt(m, RECT{stats.left + LS(14), stats.top + LS(26), mid - LS(10), stats.bottom - LS(2)},
            rw.value_text.c_str(), theme::TypeSize::Num, true, vc, 0, 0, nullptr, alpha);
        std::wstring spend = c.spend_text;
        std::wstring spend_lab = L"今日消耗", spend_val = L"—";
        if (!spend.empty()) {
            size_t sp = spend.find(L' ');
            if (sp != std::wstring::npos) {
                spend_lab = spend.substr(0, sp);
                spend_val = spend.substr(sp + 1);
            } else {
                spend_val = spend;
            }
        }
        const int row_y[2] = {stats.top + LS(12), stats.top + LS(36)};
        RECT bill_row{mid + LS(16), row_y[0], stats.right - LS(14), row_y[0] + LS(16)};
        Txt(m, bill_row, spend_lab.c_str(), theme::TypeSize::Mini, false, theme::kSOutline, 0,
            0, nullptr, alpha);
        DrawMixedMono(m, bill_row, spend_val, theme::TypeSize::Mini, false, theme::kSOnSurf, 2,
                      alpha);
        RECT stat_row{mid + LS(16), row_y[1], stats.right - LS(14), row_y[1] + LS(16)};
        Txt(m, stat_row, L"账户状态", theme::TypeSize::Mini, false, theme::kSOutline, 0, 0,
            nullptr, alpha);
        const bool bill_ok = st.snap.status == FetchStatus::Ok;
        std::wstring bill_w =
            bill_ok ? std::wstring(L"正常") : Utf8ToWide(FetchStatusText(st.snap.status));
        COLORREF bill_c = bill_ok ? (dark ? RGB(75, 247, 212) : theme::kSSecondary)
                                  : theme::kSTertiary;
        SIZE bs = Measure(m, bill_w.c_str(), theme::TypeSize::Mini, false, bill_c);
        Dot(m, stat_row.right - bs.cx - LS(12), (stat_row.top + stat_row.bottom) / 2, 6, bill_c,
            alpha);
        Txt(m, RECT{stat_row.right - bs.cx - LS(8), stat_row.top, stat_row.right, stat_row.bottom},
            bill_w.c_str(), theme::TypeSize::Mini, false, bill_c, 0, 0, nullptr, alpha);
    } else {
        const int cells = (int)c.rows.size() > 2 ? 2 : (int)c.rows.size();
        const int cell_w = (stats.right - stats.left) / cells;
        for (int i = 0; i < cells; ++i) {
            const DetailWindowRow& rw = c.rows[i];
            RECT cell{stats.left + i * cell_w, stats.top, stats.left + (i + 1) * cell_w,
                      stats.bottom};
            const int rd = LS(42);
            const int rcx = cell.left + LS(12) + rd / 2;
            const int rcy = (cell.top + cell.bottom) / 2;
            const bool critical =
                rw.tone == DetailTone::Warn && rw.ring_percent >= 0 && rw.ring_percent <= 5.0f;
            DetailTone vis_tone = critical ? DetailTone::Bad : EvalWindowGlowTone(rw, c);
            if (i == hp.hero && card_tone == DetailTone::Warn && vis_tone == DetailTone::Ok)
                vis_tone = DetailTone::Warn;
            if (i == hp.hero && card_tone == DetailTone::Bad) vis_tone = DetailTone::Bad;

            DrawGlowRing(m, (float)rcx, (float)rcy, (float)rd, LSf(3.2f), rw.ring_percent,
                         vis_tone, alpha);
            const COLORREF lab_c = GlowAccentColor(vis_tone);
            Txt(m, RC(rcx - rd / 2, rcy - LS(9), rd, LS(18)), rw.label.c_str(),
                theme::TypeSize::Mini, true, lab_c, 1, 1,
                IsAsciiText(rw.label) ? theme::kFontMono : nullptr, alpha);

            const int vx = cell.left + LS(12) + rd + LS(12);
            std::wstring val = rw.value_text;
            std::wstring num = val, pct;
            if (!val.empty() && val.back() == L'%') {
                num = val.substr(0, val.size() - 1);
                pct = L"%";
            }
            const COLORREF num_c = (vis_tone == DetailTone::Bad || vis_tone == DetailTone::Warn)
                                       ? lab_c
                                       : theme::kSOnSurf;
            const SIZE ns = Measure(m, num.c_str(), theme::TypeSize::Num, true, num_c,
                                    IsAsciiText(num) ? theme::kFontMono : nullptr);
            RECT nr{vx, rcy - LS(18), vx + ns.cx + LS(1), rcy + LS(10)};
            Txt(m, nr, num.c_str(), theme::TypeSize::Num, true, num_c, 0, 1,
                IsAsciiText(num) ? theme::kFontMono : nullptr, alpha);
            if (!pct.empty()) {
                // 紧贴主数字、降灰提精致感（参考图 65% 比例）
                Txt(m, RECT{nr.right + LS(1), rcy - LS(14), nr.right + LS(18), rcy + LS(10)},
                    pct.c_str(), theme::TypeSize::Cap, false, theme::kSOutline, 0, 1,
                    theme::kFontMono, alpha);
            }
            if (critical) {
                RECT low_chip = RC(nr.right + LS(20), rcy - LS(13), LS(38), LS(20));
                FillRr(m, low_chip, 4, Blend(theme::kSError, theme::kSInset, 51));
                Txt(m, low_chip, L"触底", theme::TypeSize::Mini, true, theme::kSError, 1, 1);
            }
            COLORREF reset_c = critical ? theme::kSError : theme::kSOutline;
            std::wstring reset_t = FormatPillResetShort(rw);
            if (reset_t.empty()) reset_t = RemainText(rw.reset_text);
            DrawMixedMono(m, RECT{vx, rcy + LS(11), cell.right - LS(8), rcy + LS(29)}, reset_t,
                          theme::TypeSize::Mini, false, reset_c, 0, alpha);
        }
    }

    // ---- 24 DIP 体积发光主光柱（居中落入 28 DIP runway 槽，与 Quick Peek 同源） ----
    if (r.runway.bottom > r.runway.top) {
        RECT pill{r.runway.left, r.runway.top + LS(2), r.runway.right, r.runway.bottom - LS(2)};
        if (hp.hero >= 0) {
            const DetailWindowRow& hw = c.rows[hp.hero];
            DetailTone pill_tone = EvalWindowGlowTone(hw, c);
            std::wstring left_t = hw.label + L" · " + hw.value_text;
            std::wstring right_t;
            const bool runway_matches_hero =
                (c.runway.verdict == RunwayVerdict::WillDeplete ||
                 c.runway.verdict == RunwayVerdict::Tight ||
                 c.runway.verdict == RunwayVerdict::AheadOfPace) &&
                !c.runway.summary.empty() &&
                std::fabs(hw.ring_percent - c.runway.remaining_pct) < 1.0f;
            if (runway_matches_hero) {
                right_t = c.runway.summary;
            } else {
                right_t = FormatPillResetShort(hw);
            }
            DrawLuminousPill(m, card, pill, hw.ring_percent, hw.time_left_pct, pill_tone, left_t,
                             right_t, g_detail_anim_sec + (double)vis_i * 0.65,
                             theme::AnimationsEnabled(), g_layout_dpi);
            if (opts.interactive && PtInRect(&pill, g_cursor_pt) && hw.time_left_pct >= 0.0f) {
                hover_tip.active = true;
                hover_tip.anchor = pill;
                const int qp = (int)std::round(hw.ring_percent);
                const int tp = (int)std::round(hw.time_left_pct);
                const int delta = qp - tp;
                wchar_t tb[96];
                if (delta >= 0) {
                    swprintf_s(tb, L"%ls · 余量 %d%% vs 剩余时间 %d%%（领先 +%d%%）",
                               hw.label.c_str(), qp, tp, delta);
                } else {
                    swprintf_s(tb, L"%ls · 余量 %d%% vs 剩余时间 %d%%（落后 %d%%）",
                               hw.label.c_str(), qp, tp, delta);
                }
                hover_tip.text = tb;
            }
        } else if (c.runway.verdict != RunwayVerdict::None) {
            DetailTone pt = c.runway.tone == DetailTone::Neutral ? DetailTone::Ok : c.runway.tone;
            DrawLuminousPill(m, card, pill, c.runway.remaining_pct, c.runway.time_left_pct, pt,
                             L"", c.runway.summary, g_detail_anim_sec + (double)vis_i * 0.65,
                             theme::AnimationsEnabled(), g_layout_dpi);
        }
    }

    // ---- 次级池/拆账条（Claude/GPT 统一 7d、GLM MCP、DeepSeek 构成） ----
    for (int s = 0; s < r.sub_pool_n && s < (int)c.sub_pools.size(); ++s)
        DrawSubPoolRow(m, r.sub_pool[s], c.sub_pools[s], alpha);

    // ---- 紧凑页脚（外链改为 ↗，应用内检查器保持 →） ----
    HLinePx(m, card.left + p, card.right - p, r.inspect_btn.top - LS(8),
            dark ? RGB(0x21, 0x27, 0x35) : theme::kSBorderSoft);
    if (c.console_url) {
        RECT lr{card.left + p, r.inspect_btn.top, r.inspect_btn.left - LS(10),
                r.inspect_btn.bottom};
        DrawLink(m, lr, L"打开控制台 ↗", theme::TypeSize::Mini, false, c.console_url);
    } else if (!c.last_update.empty()) {
        Txt(m, RECT{card.left + p, r.inspect_btn.top, r.inspect_btn.left - LS(10),
                    r.inspect_btn.bottom},
            c.last_update.c_str(), theme::TypeSize::Mini, false, theme::kSOutline, 0, 1);
    }
    DrawBtn(m, r.inspect_btn, selected ? L"检查中 ✓" : L"详情与设置 →", IcNone,
            selected ? StylePrimary() : StyleSoft(), base + kAccSelect, theme::TypeSize::Mini,
            selected, 8);
    AddHit(card, base + kAccBody);

    std::wstring tip = c.note;
    if (!c.last_update.empty()) tip = tip.empty() ? c.last_update : tip + L"\n" + c.last_update;
    if (opts.interactive && !tip.empty() && Hot(base + kAccNote))
        DrawNoteBubble(m, card, POINT{r.note.right, r.note.bottom}, tip);
}

// 零配置「环境雷达」冷启动空态绘制（P0.5）
static void PaintEnvironmentRadar(HDC m, App* app, const QuotaLayout& L) {
    const RECT& card = L.radar_card;
    const int pad = LS(24);
    FillRr(m, card, 16, theme::kSSurf);
    StrokeRr(m, card, 16, theme::kSCardBorder, 210, 1.0f);

    // 20 DIP Num 字号行高约 27 DIP，框高须 ≥ 30 DIP（防 GDI+ LineLimit 静默跳过）
    Txt(m, RECT{card.left + pad, card.top + pad, card.right - pad, card.top + pad + LS(30)},
        L"快速接入你的 AI 编程额度", theme::TypeSize::Num, true, theme::kSOnSurf, 0, 1);
    Txt(m,
        RECT{card.left + pad, card.top + pad + LS(32), card.right - pad,
             card.top + pad + LS(52)},
        L"自动探测本机免密服务，或直接粘贴任意平台 API Key 即刻上任务栏",
        theme::TypeSize::Cap, false, theme::kSOutline, 0, 1);

    // 区块 1：本机免密服务（Codex CLI & Antigravity）
    Txt(m, RECT{card.left + pad, L.radar_local[0].top - LS(22), card.right - pad,
                L.radar_local[0].top - LS(4)},
        L"本机免密直连 · 自动发现", theme::TypeSize::Cap, true, theme::kSOnSurfVar, 0, 1);

    const bool codex_ok = app->CodexAuthReady();
    const bool ag_ok = app->AntigravityHubReady();
    struct LocalRow {
        AccountType type;
        const wchar_t* title;
        const wchar_t* desc;
        bool ready;
        int btn_id;
    };
    const LocalRow locals[2] = {
        {AccountType::Codex, L"Codex · ChatGPT 订阅",
         codex_ok ? L"已检测到 ~/.codex/auth.json（免填 Key，只读）"
                  : L"未检测到登录态 · 终端运行 codex auth login 后自动读取",
         codex_ok, kWRadarCodex},
        {AccountType::Antigravity, L"Antigravity · Google AI 订阅",
         ag_ok ? L"检测到运行中的本机 hub（免填 Key，支持 Gemini & Claude/GPT 池）"
               : L"未运行 · 启动 Antigravity 并登录后约 1 分钟内自动连接",
         ag_ok, kWRadarAg},
    };
    for (int i = 0; i < 2; ++i) {
        const RECT& row = L.radar_local[i];
        FillRr(m, row, 10, theme::kSInset);
        StrokeRr(m, row, 10,
                 locals[i].ready ? Blend(theme::kSSecondary, theme::kSBorderSoft, 110)
                                 : theme::kSBorderSoft,
                 190, 1.0f);
        RECT badge = RC(row.left + LS(12), row.top + LS(10), LS(32), LS(32));
        DrawUnifiedProviderBadge(m, badge, locals[i].type, ProviderBadgeOf(locals[i].type), true,
                                 g_layout_dpi);
        const int tx = badge.right + LS(12);
        const int tr = L.radar_local_btn[i].left - LS(10);
        Txt(m, RECT{tx, row.top + LS(7), tr, row.top + LS(25)}, locals[i].title,
            theme::TypeSize::Body, true, theme::kSOnSurf, 0, 1);
        Dot(m, tx + LS(4), row.top + LS(36), 5,
            locals[i].ready ? theme::kSSecondary : theme::kSOutline);
        Txt(m, RECT{tx + LS(12), row.top + LS(27), tr, row.top + LS(45)}, locals[i].desc,
            theme::TypeSize::Mini, false,
            locals[i].ready ? theme::kSSecondary : theme::kSOutline, 0, 1);
        DrawBtn(m, L.radar_local_btn[i], locals[i].ready ? L"一键接入" : L"仍要添加",
                locals[i].ready ? IcCheck : IcPlus,
                locals[i].ready ? StylePrimary() : StyleGhost(), locals[i].btn_id,
                theme::TypeSize::Cap, locals[i].ready);
    }

    // 区块 2：粘贴 API Key 智能识别
    Txt(m, RECT{card.left + pad, L.radar_key.top - LS(22), card.right - pad,
                L.radar_key.top - LS(4)},
        L"粘贴 API Key · 自动识别平台（sk-kimi-... / sk-or-... / 智谱 id.secret / DeepSeek sk-...）",
        theme::TypeSize::Cap, true, theme::kSOnSurfVar, 0, 1);
    FillRr(m, L.radar_key, 8, theme::kSSurfLow2);
    StrokeRr(m, L.radar_key, 8, theme::kSCardBorder, 200, 1.0f);
    Icon(m, IcLock,
         RC(L.radar_key.left + LS(12), (L.radar_key.top + L.radar_key.bottom) / 2 - LS(9),
            LS(18), LS(18)),
         theme::kSOutline, 255);
    DrawIconBtn(m, L.radar_key_eye, g_q.add_mask ? IcEye : IcEyeOff, theme::kSOnSurfVar,
                kWRadarKeyEye, theme::kSSurfHigh, theme::kSOnSurf, 16);
    DrawIconBtn(m, L.radar_key_clear, IcClear, theme::kSOnSurfVar, kWRadarKeyClear,
                theme::kSSurfHigh, theme::kSError, 16);

    static const wchar_t* const kApiLabels[ui::kRadarApiCount] = {L"Kimi Code", L"智谱 GLM",
                                                                  L"DeepSeek", L"OpenRouter"};
    for (int i = 0; i < ui::kRadarApiCount; ++i) {
        const RECT& rc = L.radar_type[i];
        const bool sel = g_q.radar_type == i;
        FillRr(m, rc, 8, sel ? theme::kSPrimCont : theme::kSSurfHigh);
        if (!sel) StrokeRr(m, rc, 8, theme::kSCardBorder, 170, 1.0f);
        Txt(m, rc, kApiLabels[i], theme::TypeSize::Cap, sel,
            sel ? theme::kSOnPrimCont : theme::kSOnSurfVar, 1, 1);
        AddHit(rc, kWRadarType0 + i);
    }

    Txt(m, RECT{card.left + pad, L.radar_alias.top, card.left + pad + LS(48), L.radar_alias.bottom},
        L"别名", theme::TypeSize::Cap, false, theme::kSOnSurfVar, 0, 1);
    FillRr(m, L.radar_alias, 8, theme::kSSurfLow2);
    StrokeRr(m, L.radar_alias, 8, theme::kSBorderSoft, 180, 1.0f);

    if (!g_q.add_error.empty())
        Txt(m, L.radar_error, g_q.add_error.c_str(), theme::TypeSize::Cap, false, theme::kSError,
            0, 1);

    const AccountType rt = kRadarApiTypes[std::min(std::max(g_q.radar_type, 0),
                                                   ui::kRadarApiCount - 1)];
    wchar_t cl[128];
    swprintf_s(cl, L"去控制台获取 Key：%hs →", ProviderConsoleUrl(rt));
    DrawLink(m, L.radar_console, cl, theme::TypeSize::Cap, false, ProviderConsoleUrl(rt));
    DrawBtn(m, L.radar_create, L"接入并监控", IcCheck, StylePrimary(), kWRadarCreate,
            theme::TypeSize::Cap, true, 10);
}

void PaintQuota(HDC m, App* app, const RECT& content, HWND h) {
    g_cards = app->DetailCards(true); // 仅活动账户（enabled=true），与 L.vis_idx 同序
    ui::QuotaPageIn page_in = BuildQuotaPageInFromActive(app->Accounts(), g_cards);
    // 每次绘制前按真实经过时间推进弹簧：即使高速拖动时 WM_MOUSEMOVE 饿死低优先级 WM_TIMER，
    // 邻居卡片让位与占位槽滑移依然保持实时顺滑，无慢动作滞后
    if (g_card_drag.Animating()) {
        StepCardDragMotionWithIn(h, app, content, page_in);
    }
    page_in.scroll = g_q.scroll;
    g_qlayout = ui::ComputeQuotaLayout(page_in, content, g_layout_dpi, g_q.scroll);
    QuotaLayout& L = g_qlayout;
    const int y0 = content.top;

    // ---- 固定页头：异常优先单行决策摘要 + 刷新 + 添加卡片（页面标题已在顶部导航分段明示） ----
    {
        const auto& q = app->Cfg().query;
        int err_n = 0, warn_n = 0;
        int64_t min_reset = 0;
        for (const auto& c : g_cards) {
            if (c.status_tone == DetailTone::Bad || c.status_tone == DetailTone::Warn) ++err_n;
            if (c.runway.verdict == RunwayVerdict::WillDeplete ||
                c.runway.verdict == RunwayVerdict::Tight)
                ++warn_n;
            if (c.nearest_reset_sec > 0 &&
                (min_reset == 0 || c.nearest_reset_sec < min_reset))
                min_reset = c.nearest_reset_sec;
        }
        std::wstring sum_t;
        COLORREF cc = theme::kSSecondary;
        if (q.pause) {
            sum_t = L"查询已暂停";
            cc = theme::kSTertiary;
        } else if (L.empty_state) {
            sum_t = L"等待接入服务";
            cc = theme::kSPrimary;
        } else if (g_cards.empty()) {
            sum_t = L"全部账户已暂停";
            cc = theme::kSOutline;
        } else if (err_n > 0) {
            sum_t = std::to_wstring(err_n) + L" 项异常需处理";
            if (warn_n > 0) sum_t += L" · " + std::to_wstring(warn_n) + L" 项临近耗尽";
            cc = theme::kSError;
        } else if (warn_n > 0) {
            sum_t = std::to_wstring(warn_n) + L" 项临近耗尽";
            if (min_reset > 0)
                sum_t += L" · 最近重置 " +
                         Utf8ToWide(FormatRemainingZh(min_reset, min_reset <= 86400)) + L"后";
            cc = theme::kSTertiary;
        } else {
            sum_t = std::to_wstring(g_cards.size()) + L" 项监控中";
            if (min_reset > 0)
                sum_t += L" · 最近重置 " +
                         Utf8ToWide(FormatRemainingZh(min_reset, min_reset <= 86400)) + L"后";
            cc = theme::kSSecondary;
        }
        const bool dark = theme::UiIsDark();
        const int rs_w = MeasureMixedMono(m, sum_t, theme::TypeSize::Cap, false);
        const int max_chip_w = std::max(LS(100), (int)(L.summary_chip.right - L.summary_chip.left));
        const int cw_chip = std::min(rs_w + LS(34), max_chip_w);
        RECT rchip = RC(L.summary_chip.left, y0 + LS(5), cw_chip, LS(26));
        FillRr(m, rchip, 13, Blend(cc, dark ? RGB(0x0D, 0x10, 0x17) : theme::kSbg, 32));
        StrokeRr(m, rchip, 13, Blend(cc, dark ? RGB(0x0D, 0x10, 0x17) : theme::kSbg, 115), 170,
                 1.0f);
        const int rcy = (rchip.top + rchip.bottom) / 2;
        if (dark) Dot(m, rchip.left + LS(12), rcy, 11, cc, 50);
        Dot(m, rchip.left + LS(12), rcy, 6, cc);
        DrawMixedMono(m, RECT{rchip.left + LS(22), rchip.top, rchip.right - LS(10), rchip.bottom},
                      sum_t, theme::TypeSize::Cap, false, cc, 0);

        // 可点击切换的刷新档位胶囊（带 ▾ 交互暗示）
        if (!L.empty_state && !q.pause) {
            const int fi = ActiveFreqPresetIdx(q);
            std::wstring ftxt = std::wstring(L"每 ") + kFreqPresets[fi].label + L" ▾";
            const int fw = MeasureMixedMono(m, ftxt, theme::TypeSize::Cap, false) + LS(22);
            int fx = rchip.right + LS(10);
            if (fx + fw <= L.summary_chip.right) {
                RECT fchip = RC(fx, y0 + LS(5), fw, LS(26));
                const bool fhot = Hot(kWQuotaFreqCycle);
                FillRr(m, fchip, 13,
                       fhot ? (dark ? RGB(0x25, 0x2C, 0x3B) : theme::kSSurfHigh)
                            : (dark ? RGB(0x18, 0x1D, 0x28) : theme::kSBorderSoft));
                StrokeRr(m, fchip, 13, dark ? RGB(0x2B, 0x33, 0x45) : theme::kSCardBorder,
                         fhot ? 220 : 160, 1.0f);
                DrawMixedMono(m, RECT{fchip.left + LS(10), fchip.top, fchip.right - LS(10),
                                      fchip.bottom},
                              ftxt, theme::TypeSize::Cap, false,
                              fhot ? theme::kSOnSurf : theme::kSOnSurfVar, 1);
                AddHit(fchip, kWQuotaFreqCycle);
            }
        }
    }

    if (!L.empty_state) {
        DrawIconBtn(m, L.refresh_btn, IcSync, theme::kSOnSurfVar, kWRefresh, theme::kSSurfHigh2,
                    theme::kSOnSurf, 16);
        StrokeRr(m, L.refresh_btn, 10, theme::kSCardBorder, 210, 1.0f);
        DrawBtn(m, L.add_btn, L"添加卡片", IcPlus, StylePrimary(), kWAddCard,
                theme::TypeSize::Cap, true, 10);
    }

    // ---- 滚动视口裁剪 ----
    const RECT scroll_vp{content.left, content.top + LS(kQuotaHeadDip), content.right,
                         content.bottom};
    const RECT clip_vp{scroll_vp.left - LS(2), scroll_vp.top - LS(2), scroll_vp.right + LS(2),
                       scroll_vp.bottom + LS(2)};
    SaveDC(m);
    IntersectClipRect(m, clip_vp.left, clip_vp.top, clip_vp.right, clip_vp.bottom);
    g_hit_clip = scroll_vp;

    // 零账户：进入环境雷达零配置引导视图
    if (L.empty_state) {
        PaintEnvironmentRadar(m, app, L);
        g_hit_clip = RECT{};
        RestoreDC(m, -1);
        return;
    }

    // ---- 添加面板 ----
    if (g_q.add_open) {
        FillRr(m, L.add_panel, 16, theme::kSSurf);
        StrokeRr(m, L.add_panel, 16, theme::kSCardBorder, 200, 1.0f);
        Txt(m, RC(L.add_panel.left + LS(20), L.add_panel.top + LS(12), LS(160), LS(24)),
            L"新建账户卡片", theme::TypeSize::Head, true, theme::kSOnSurf, 0, 0);
        Txt(m, RC(L.add_panel.left + LS(148), L.add_panel.top + LS(16), LS(460), LS(18)),
            L"支持粘贴 Key 自动识别平台（Kimi / GLM / DeepSeek / OpenRouter）", theme::TypeSize::Cap,
            false, theme::kSOutline, 0, 0);
        for (int i = 0; i < ui::kAddTypeCount; ++i) {
            const RECT& rc = L.ap_type[i];
            const bool taken =
                ProviderSingleCard(kAddTypes[i]) && app->Cfg().HasType(kAddTypes[i]);
            const bool sel = g_q.add_type == i && !taken;
            FillRr(m, rc, 8, taken ? theme::kSSurfLow2
                                   : (sel ? theme::kSPrimCont : theme::kSSurfHigh));
            if (!sel && !taken) StrokeRr(m, rc, 8, theme::kSCardBorder, 170, 1.0f);
            wchar_t lab[32];
            if (taken) swprintf_s(lab, L"%s 已存在", AddTypeLabel(i));
            else wcscpy_s(lab, AddTypeLabel(i));
            Txt(m, rc, lab, theme::TypeSize::Cap, sel,
                taken ? theme::kSOutline : (sel ? theme::kSOnPrimCont : theme::kSOnSurfVar),
                1, 1);
            if (!taken) AddHit(rc, kWAddType0 + i);
        }
        Txt(m, RC(L.add_panel.left + LS(20), L.ap_alias.top + LS(8), LS(52), LS(18)), L"别名",
            theme::TypeSize::Body, false, theme::kSOnSurfVar, 0, 0);
        FillRr(m, L.ap_alias, 8, theme::kSSurfLow2);
        const AccountType add_type = kAddTypes[g_q.add_type];
        if (ProviderUsesApiKey(add_type)) {
            Txt(m, RC(L.add_panel.left + LS(20), L.ap_key.top + LS(9), LS(52), LS(18)),
                L"API Key", theme::TypeSize::Body, false, theme::kSOnSurfVar, 0, 0);
            FillRr(m, L.ap_key, 8, theme::kSSurfLow2);
            Icon(m, IcLock, RC(L.ap_key.left + LS(12),
                               (L.ap_key.top + L.ap_key.bottom) / 2 - LS(9), LS(18), LS(18)),
                 theme::kSOutline, 255);
            DrawIconBtn(m, L.ap_key_eye, g_q.add_mask ? IcEye : IcEyeOff, theme::kSOnSurfVar,
                        kWAddKeyEye, theme::kSSurfHigh, theme::kSOnSurf, 16);
            DrawIconBtn(m, L.ap_key_copy, IcCopy, theme::kSOnSurfVar, kWAddKeyCopy,
                        theme::kSSurfHigh, theme::kSOnSurf, 16);
            DrawIconBtn(m, L.ap_key_clear, IcClear, theme::kSOnSurfVar, kWAddKeyClear,
                        theme::kSSurfHigh, theme::kSError, 16);
        } else {
            Txt(m, RC(L.add_panel.left + LS(20), L.ap_key.top + LS(9), LS(52), LS(18)), L"凭证",
                theme::TypeSize::Body, false, theme::kSOnSurfVar, 0, 0);
            FillRr(m, L.ap_key, 8, theme::kSSurfLow2, 120);
            const bool rd = add_type == AccountType::Antigravity ? app->AntigravityHubReady()
                                                                 : app->CodexAuthReady();
            Txt(m, RECT{L.ap_key.left + LS(12), L.ap_key.top, L.ap_key.right - LS(8),
                        L.ap_key.bottom},
                LocalCredentialStatus(add_type, rd, false), theme::TypeSize::Body, false,
                rd ? theme::kSSecondary : theme::kSTertiary, 0, 1);
        }
        if (!g_q.add_error.empty())
            Txt(m, L.ap_error, g_q.add_error.c_str(), theme::TypeSize::Body, false,
                theme::kSError, 0, 0);
        wchar_t cl[96];
        swprintf_s(cl, L"控制台：%hs →", ProviderConsoleUrl(add_type));
        DrawLink(m, L.ap_console, cl, theme::TypeSize::Body, false,
                 ProviderConsoleUrl(add_type));
        DrawBtn(m, L.ap_cancel, L"取消", IcNone, StyleGhost(), kWAddCancel);
        DrawBtn(m, L.ap_create, L"创建卡片", IcCheck, StylePrimary(), kWAddCreate);
    }

    // ---- 活动卡片网格（支持动态卡片拖拽让位、柔和占位槽与悬浮归位动画） ----
    const auto& accs_all = app->Accounts();
    const bool dragging =
        g_card_drag.Dragging() && g_card_drag.from_vis < (int)L.vis_idx.size() &&
        g_card_drag.from_vis < (int)g_cards.size() && L.vis_idx.size() >= 2;
    const bool settling = !dragging && g_card_drag.Animating() && !L.vis_idx.empty();
    QuotaLayout preview_L;
    std::vector<int> slot_of_vis;
    if (dragging) {
        const int n_vis = (int)L.vis_idx.size();
        const int tgt = std::clamp(g_card_drag.target_slot, 0, n_vis - 1);
        preview_L = ComputeQuotaPreviewFromIn(page_in, content, g_card_drag.from_vis, tgt);
        const auto perm = ui::BuildDragOrder(n_vis, g_card_drag.from_vis, tgt);
        slot_of_vis.assign((size_t)n_vis, 0);
        for (int s = 0; s < n_vis; ++s) slot_of_vis[(size_t)perm[(size_t)s]] = s;

        RECT ph_rc = preview_L.cards[(size_t)tgt];
        if (g_card_drag.ph_init) {
            ph_rc = RoundRectF(g_card_drag.ph_l, g_card_drag.ph_t, g_card_drag.ph_r,
                               g_card_drag.ph_b);
        }
        DrawDropPlaceholder(m, ph_rc, tgt, g_card_drag.from_vis, theme::UiIsDark(),
                            g_card_drag.lift);
    }

    QuotaHoverTip hover_tip;
    int top_settle_vis = -1;
    RECT top_settle_rc{};
    for (size_t i = 0; i < L.vis_idx.size() && i < g_cards.size(); ++i) {
        if (dragging && (int)i == g_card_drag.from_vis) continue;
        const std::string& aid = accs_all[(size_t)L.vis_idx[i]].cfg.id;
        RECT draw_rc = L.cards[i];
        if (dragging) {
            if (CardMotionSlot* ms = g_card_drag.FindSlot(aid)) {
                draw_rc = RoundRectF(ms->l, ms->t, ms->r, ms->b);
            } else {
                draw_rc = preview_L.cards[(size_t)slot_of_vis[i]];
            }
        } else if (settling) {
            if (CardMotionSlot* ms = g_card_drag.FindSlot(aid)) {
                draw_rc = RoundRectF(ms->l, ms->t, ms->r, ms->b);
            }
            if (aid == g_card_drag.settling_id) {
                top_settle_vis = (int)i;
                top_settle_rc = draw_rc;
                continue; // 刚落位的卡最后在扩展裁剪层置顶绘制（保留阴影过渡）
            }
        }
        QuotaCardR draw_cr =
            OffsetCardR(L.cr[i], draw_rc.left - L.cards[i].left, draw_rc.top - L.cards[i].top);
        CardPaintOpts opts;
        opts.interactive = !dragging;
        opts.pressing = !dragging && !settling && g_card_drag.press_vis == (int)i &&
                        g_pressed >= kWAccBase;
        PaintQuotaCard(m, app, h, draw_rc, g_cards[i], draw_cr, (int)i, hover_tip, opts);
        if (!dragging && !settling) L.cr[i].note = draw_cr.note;
    }

    // ---- 「已暂停监控」虚线收纳卡（2 列奇数卡填右下角空位，偶数/单列居底） ----
    const QuotaLayout& PL = dragging ? preview_L : L;
    if (!PL.paused_idx.empty()) {
        const bool dark = theme::UiIsDark();
        const bool in_slot = (PL.cols == 2 && (PL.vis_idx.size() % 2 == 1));
        FillRr(m, PL.paused_box, 14, dark ? RGB(0x13, 0x17, 0x20) : theme::kSSurfLow);
        DrawDashedRoundRect(m, PL.paused_box, 14,
                            dark ? RGB(0x3B, 0x45, 0x5A) : theme::kSOutlineVar, 190);
        wchar_t pt[48];
        swprintf_s(pt, L"已暂停监控（%d）", (int)PL.paused_idx.size());
        if (in_slot) {
            Txt(m, RECT{PL.paused_box.left + LS(16), PL.paused_box.top + LS(12),
                        PL.paused_box.right - LS(70), PL.paused_box.top + LS(30)},
                pt, theme::TypeSize::Body, true, theme::kSOnSurfVar, 0, 1);
            Txt(m, RECT{PL.paused_box.left + LS(16), PL.paused_box.top + LS(30),
                        PL.paused_box.right - LS(16), PL.paused_box.top + LS(46)},
                L"不消耗轮询 · 不占任务栏空间", theme::TypeSize::Mini, false, theme::kSOutline, 0,
                1);
            RECT tag_rc = RC(PL.paused_box.right - LS(62), PL.paused_box.top + LS(12), LS(48), LS(20));
            FillRr(m, tag_rc, 10, dark ? RGB(0x0E, 0x12, 0x1B) : theme::kSInset);
            Txt(m, tag_rc, L"收纳槽", theme::TypeSize::Mini, false, theme::kSOutline, 1, 1);
        } else {
            std::wstring full_pt = std::wstring(pt) + L" · 不轮询、不占任务栏空间";
            Txt(m, RECT{PL.paused_box.left + LS(14), PL.paused_box.top + LS(10),
                        PL.paused_box.right - LS(14), PL.paused_box.top + LS(28)},
                full_pt.c_str(), theme::TypeSize::Cap, false, theme::kSOutline, 0, 1);
        }
        const auto& accs = app->Accounts();
        for (size_t j = 0; j < PL.paused_idx.size(); ++j) {
            const AccountState& st = accs[PL.paused_idx[j]];
            const RECT& row = PL.paused_rows[j];
            FillRr(m, row, 10, dark ? RGB(0x0E, 0x12, 0x1B) : theme::kSSurf);
            StrokeRr(m, row, 10, dark ? RGB(0x21, 0x27, 0x35) : theme::kSBorderSoft, 160, 1.0f);
            RECT badge = RC(row.left + LS(10), row.top + LS(8), LS(24), LS(24));
            DrawUnifiedProviderBadge(m, badge, st.cfg.type, ProviderBadgeOf(st.cfg.type),
                                     app->Cfg().display.embed_brand_icons, g_layout_dpi);
            std::wstring alias = Utf8ToWide(st.cfg.alias.empty()
                                                ? ProviderDefaultAlias(st.cfg.type)
                                                : st.cfg.alias);
            Txt(m, RECT{badge.right + LS(10), row.top, PL.paused_resume[j].left - LS(8),
                        row.bottom},
                alias.c_str(), theme::TypeSize::Body, false, theme::kSOnSurfVar, 0, 1);
            DrawBtn(m, PL.paused_resume[j], in_slot ? L"恢复" : L"恢复监控",
                    in_slot ? IcNone : IcPin, StyleSoft(),
                    kWAccBase + (int)j * kAccStride + kAccResume, theme::TypeSize::Mini, false, 8);
            DrawIconBtn(m, PL.paused_del[j], IcTrash, theme::kSOutline,
                        kWAccBase + (int)j * kAccStride + kAccPausedDel, theme::kSErrCont,
                        theme::kSError, 14);
        }
    }

    RestoreDC(m, -1);

    // ---- 顶层悬浮卡片层（扩展裁剪范围，确保多层浮起投影在卡片左右缘不被裁切） ----
    if (dragging || top_settle_vis >= 0) {
        const RECT float_clip{content.left - LS(18), content.top + LS(38), content.right + LS(18),
                              content.bottom + LS(16)};
        SaveDC(m);
        IntersectClipRect(m, float_clip.left, float_clip.top, float_clip.right, float_clip.bottom);
        if (dragging) {
            const int vi = g_card_drag.from_vis;
            g_card_drag.orig_h =
                std::max(g_card_drag.orig_h, (int)(L.cards[(size_t)vi].bottom - L.cards[(size_t)vi].top));
            const int lift_dy = -(int)std::round(LSf(4.0f) * g_card_drag.lift);
            const int fx = (int)std::round(g_card_drag.float_x);
            const int fy = (int)std::round(g_card_drag.float_y) + lift_dy;
            RECT float_rc{fx, fy, fx + g_card_drag.orig_w, fy + g_card_drag.orig_h};
            QuotaCardR float_cr =
                OffsetCardR(L.cr[(size_t)vi], fx - L.cards[(size_t)vi].left,
                            fy - L.cards[(size_t)vi].top);
            CardPaintOpts fopts;
            fopts.interactive = false;
            fopts.floating = true;
            fopts.lift = g_card_drag.lift;
            PaintQuotaCard(m, app, h, float_rc, g_cards[(size_t)vi], float_cr, vi, hover_tip, fopts);
        } else if (top_settle_vis >= 0 && top_settle_vis < (int)L.vis_idx.size() &&
                   top_settle_vis < (int)g_cards.size()) {
            const int vi = top_settle_vis;
            QuotaCardR settle_cr =
                OffsetCardR(L.cr[(size_t)vi], top_settle_rc.left - L.cards[(size_t)vi].left,
                            top_settle_rc.top - L.cards[(size_t)vi].top);
            CardPaintOpts sopts;
            sopts.interactive = true;
            sopts.floating = true;
            sopts.lift = g_card_drag.lift;
            PaintQuotaCard(m, app, h, top_settle_rc, g_cards[(size_t)vi], settle_cr, vi, hover_tip,
                           sopts);
        }
        RestoreDC(m, -1);
    }

    g_hit_clip = RECT{};

    // 光柱悬停节奏气泡（在滚动裁剪外层绘制，避免首卡顶部被截断）
    if (hover_tip.active && !hover_tip.text.empty()) {
        const bool dark = theme::UiIsDark();
        const int tw = MeasureMixedMono(m, hover_tip.text, theme::TypeSize::Mini, false) + LS(20);
        const int th = LS(24);
        const int cx = (hover_tip.anchor.left + hover_tip.anchor.right) / 2;
        const int tx = std::clamp(cx - tw / 2, (int)content.left + LS(6),
                                  std::max((int)content.left + LS(6), (int)content.right - tw - LS(6)));
        int ty = hover_tip.anchor.top - th - LS(6);
        if (ty < content.top + LS(38)) ty = hover_tip.anchor.bottom + LS(6);
        RECT tr{tx, ty, tx + tw, ty + th};
        FillRr(m, tr, 9, dark ? RGB(0x1E, 0x24, 0x33) : theme::kSSurf, 248);
        StrokeRr(m, tr, 9, dark ? RGB(0x32, 0x3B, 0x4E) : theme::kSCardBorder, 235, 1.0f);
        DrawMixedMono(m, RECT{tr.left + LS(10), tr.top, tr.right - LS(10), tr.bottom},
                      hover_tip.text, theme::TypeSize::Mini, false, theme::kSOnSurf, 1);
    }
}

} // namespace qb
