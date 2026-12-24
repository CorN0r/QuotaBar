// inspector_drawer.cpp — P2 右侧滑出式账户检查器抽屉实现（纯布局 + 趋势抽取 + 交互绘制）。
#include "inspector_drawer.hpp"
#include "tray_ui_internal.hpp"
#include "app.hpp"
#include "providers.hpp"
#include "provider_icons.hpp"
#include "util.hpp"
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>

namespace qb {

InspectorUi g_insp;

namespace ui {

namespace {
inline RECT RC(int x, int y, int w, int h) { return RECT{x, y, x + w, y + h}; }

std::wstring HumanWindowTabLabel(AccountType type, const std::string& key,
                                 const std::string& fallback_label) {
    if (type == AccountType::Antigravity) {
        if (key == "ag_5h") return L"Gemini 5h";
        if (key == "ag_week") return L"Gemini 7d";
        if (key == "ag_3p_5h") return L"Claude 5h";
        if (key == "ag_3p_week") return L"Claude 7d";
    }
    if (type == AccountType::OpenRouter) {
        if (key == "or_budget") return L"预算限额";
        if (key == "or_free_day") return L"免费日额";
    }
    if (key.find("5h") != std::string::npos || key.find("18000") != std::string::npos)
        return L"5h 窗口";
    if (key.find("week") != std::string::npos || key.find("7d") != std::string::npos)
        return L"7天窗口";
    if (key.find("month") != std::string::npos) return L"月度 MCP";
    if (!fallback_label.empty()) return Utf8ToWide(fallback_label);
    return Utf8ToWide(key);
}

int WindowOrderRank(AccountType type, const std::string& key) {
    if (type == AccountType::Antigravity) {
        if (key == "ag_5h") return 0;
        if (key == "ag_week") return 1;
        if (key == "ag_3p_5h") return 2;
        if (key == "ag_3p_week") return 3;
        return 4;
    }
    if (type == AccountType::OpenRouter) {
        if (key == "or_budget") return 0;
        if (key == "or_free_day") return 1;
        return 2;
    }
    if (key.find("5h") != std::string::npos || key.find("18000") != std::string::npos) return 0;
    if (key.find("week") != std::string::npos || key.find("7d") != std::string::npos) return 1;
    if (key.find("month") != std::string::npos) return 2;
    return 3;
}
} // namespace

TrendSeries ExtractTrendSeries(const UsageHistory& hist, const AccountConfig& acc,
                               const ProviderSnapshot& snap, int want_tab, int want_span,
                               int64_t now_utc) {
    TrendSeries out;
    out.active_span = std::min(std::max(want_span, 0), 2);
    static const int64_t kSpanSec[3] = {86400, 7 * 86400, 30 * 86400};
    static const wchar_t* const kSpanLab[3] = {L"近 24 小时", L"近 7 天", L"近 30 天"};
    out.span_label = kSpanLab[out.active_span];
    const int64_t cutoff = now_utc - kSpanSec[out.active_span];
    const AccountHistory* ah = hist.Find(acc.id);

    if (ProviderIsMoneyAccount(acc.type)) {
        const MoneyBalance* mb = PrimaryBalance(snap.balances);
        std::wstring bal_label = L"可用余额";
        if (mb && mb->kind == "budget") bal_label = L"剩余预算";
        else if (mb && mb->kind == "spend")
            bal_label = !mb->spend_monthly_raw.empty() ? L"本月已用" : L"累计已用";
        out.tabs.push_back({"balance", bal_label, false});
        // OpenRouter 普通 Key 兼有预算比例/免费日额窗口时，支持在检查器中切换查看比例趋势
        auto add_extra = [&](const std::string& key, const std::string& fb) {
            if (key.empty()) return;
            for (const auto& t : out.tabs)
                if (t.key == key) return;
            out.tabs.push_back({key, HumanWindowTabLabel(acc.type, key, fb), true});
        };
        for (const auto& w : snap.windows) add_extra(w.stable_key, w.label);
        if (ah) {
            for (const auto& wh : ah->windows) add_extra(wh.stable_key, wh.stable_key);
        }
        if ((int)out.tabs.size() > kInspMaxWins) out.tabs.resize(kInspMaxWins);
        out.active_tab = std::min(std::max(want_tab, 0), (int)out.tabs.size() - 1);
        if (out.active_tab == 0) {
            out.is_percent = false;
            std::string cur = (ah && !ah->balance.currency.empty())
                                  ? ah->balance.currency
                                  : (mb ? mb->currency : std::string());
            if (cur == "USD") out.unit = L"$";
            else if (cur == "CNY" || cur == "RMB") out.unit = L"¥";
            else if (cur == "EUR") out.unit = L"€";
            else {
                const wchar_t* def_sym = ProviderCurrencySymbol(acc.type);
                out.unit = (def_sym && *def_sym) ? std::wstring(def_sym) : L"¥";
            }
            if (ah) {
                for (const auto& s : ah->balance.samples) {
                    if (s.t_utc < cutoff) continue;
                    char* end = nullptr;
                    double v = std::strtod(s.total_raw.c_str(), &end);
                    if (end && end != s.total_raw.c_str() && std::isfinite(v))
                        out.points.push_back({s.t_utc, v});
                }
            }
            if (!out.points.empty()) {
                double mn = out.points[0].value, mx = out.points[0].value;
                for (const auto& p : out.points) {
                    mn = std::min(mn, p.value);
                    mx = std::max(mx, p.value);
                }
                double pad = std::max((mx - mn) * 0.15, 0.5);
                out.y_min = std::max(0.0, mn - pad);
                out.y_max = mx + pad;
            } else {
                out.y_min = 0.0;
                out.y_max = 100.0;
            }
            return out;
        }
        out.is_percent = true;
        out.unit = L"%";
        out.y_min = 0.0;
        out.y_max = 100.0;
        const std::string& sel_key = out.tabs[out.active_tab].key;
        if (ah) {
            for (const auto& wh : ah->windows) {
                if (wh.stable_key != sel_key) continue;
                for (const auto& s : wh.samples) {
                    if (s.t_utc < cutoff || s.pct < 0) continue;
                    out.points.push_back({s.t_utc, (double)s.pct});
                }
                break;
            }
        }
        return out;
    }

    // 百分比平台：收集快照与历史中的全部窗口键（最多 kInspMaxWins 个，按优先级排序）
    auto add_tab = [&](const std::string& key, const std::string& fb) {
        if (key.empty()) return;
        for (const auto& t : out.tabs)
            if (t.key == key) return;
        out.tabs.push_back({key, HumanWindowTabLabel(acc.type, key, fb), true});
    };
    for (const auto& w : snap.windows) add_tab(w.stable_key, w.label);
    if (ah) {
        for (const auto& wh : ah->windows) add_tab(wh.stable_key, wh.stable_key);
    }
    std::stable_sort(out.tabs.begin(), out.tabs.end(), [&](const TrendWindowTab& a,
                                                           const TrendWindowTab& b) {
        return WindowOrderRank(acc.type, a.key) < WindowOrderRank(acc.type, b.key);
    });
    if ((int)out.tabs.size() > kInspMaxWins) out.tabs.resize(kInspMaxWins);

    out.is_percent = true;
    out.unit = L"%";
    out.y_min = 0.0;
    out.y_max = 100.0;
    if (out.tabs.empty()) return out;

    out.active_tab = std::min(std::max(want_tab, 0), (int)out.tabs.size() - 1);
    const std::string& sel_key = out.tabs[out.active_tab].key;
    if (ah) {
        for (const auto& wh : ah->windows) {
            if (wh.stable_key != sel_key) continue;
            for (const auto& s : wh.samples) {
                if (s.t_utc < cutoff || s.pct < 0) continue;
                out.points.push_back({s.t_utc, (double)s.pct});
            }
            break;
        }
    }
    return out;
}

int HitTrendPoint(const RECT& plot, int point_count, POINT cursor) {
    if (point_count < 2 || plot.right <= plot.left || plot.bottom <= plot.top) return -1;
    if (!PtInRect(&plot, cursor)) return -1;
    const double t = (double)(cursor.x - plot.left) / (double)(plot.right - plot.left);
    int idx = (int)std::lround(t * (double)(point_count - 1));
    return std::min(std::max(idx, 0), point_count - 1);
}

InspectorLayout ComputeInspectorLayout(const InspectorIn& in, const RECT& drawer_rc, int dpi,
                                       int& scroll_out) {
    if (dpi <= 0) dpi = 96;
    auto LS = [dpi](int v) { return v * dpi / 96; };
    InspectorLayout L{};
    L.panel = drawer_rc;
    const int x0 = drawer_rc.left;
    const int x1 = drawer_rc.right;
    const int pad = LS(16);
    const int head_h = LS(52);
    const int foot_h = LS(54);

    // 固定顶栏
    L.header = RECT{x0, drawer_rc.top, x1, drawer_rc.top + head_h};
    L.btn_close = RC(x1 - pad - LS(28), drawer_rc.top + (head_h - LS(28)) / 2, LS(28), LS(28));

    // 固定底栏
    L.footer = RECT{x0, drawer_rc.bottom - foot_h, x1, drawer_rc.bottom};
    const int fby = L.footer.top + (foot_h - LS(34)) / 2;
    L.btn_delete = RC(x0 + pad, fby, LS(96), LS(34));
    L.btn_save = RC(x1 - pad - LS(106), fby, LS(106), LS(34));

    // 中间可滚视口
    L.vp = RECT{x0, L.header.bottom, x1, std::max<int>(L.header.bottom, L.footer.top)};
    const int ix0 = x0 + pad;
    const int ix1 = x1 - pad;
    const int iw = std::max(LS(180), ix1 - ix0);

    int y = L.vp.top + LS(12);

    // 1. 三态分段栏（任务栏 | 仅面板 | 暂停）
    L.scope_seg = RECT{ix0, y, ix1, y + LS(32)};
    y += LS(32) + LS(12);

    // 2. 趋势分析卡片（跨度胶囊 + 窗口切换 + 132 DIP 交互曲线 + 摘要脚）
    const int ttop = y;
    const int tp = LS(12);
    int ty = ttop + tp;
    // 标题行 + 右侧 [24h | 7天 | 30天]
    const int spw = LS(38);
    for (int i = 2; i >= 0; --i) {
        const int rx = ix1 - tp - (2 - i) * (spw + LS(4));
        L.span_btn[i] = RC(rx - spw, ty, spw, LS(22));
    }
    ty += LS(22) + LS(8);
    // 多窗口切换胶囊（>1 窗口时出现）
    const int wn = std::min(std::max(in.window_tab_count, 0), kInspMaxWins);
    if (wn > 1) {
        L.win_btn_n = wn;
        const int inner = iw - tp * 2;
        const int bw = (inner - LS(4) * (wn - 1)) / wn;
        for (int i = 0; i < wn; ++i)
            L.win_btn[i] = RC(ix0 + tp + i * (bw + LS(4)), ty, bw, LS(24));
        ty += LS(24) + LS(8);
    }
    L.plot = RECT{ix0 + tp, ty, ix1 - tp, ty + LS(132)};
    ty += LS(132) + LS(8);
    L.trend_foot = RECT{ix0 + tp, ty, ix1 - tp, ty + LS(18)};
    ty += LS(18) + tp;
    L.trend_card = RECT{ix0, ttop, ix1, ty};
    y = ty + LS(12);

    // 3. 凭证与预警卡片
    const int ctop = y;
    int cy = ctop + tp;
    cy += LS(20) + LS(8); // 小节标题
    // 别名
    cy += LS(18);
    L.alias_box = RECT{ix0 + tp, cy, ix1 - tp, cy + LS(34)};
    cy += LS(34) + LS(10);
    // 密钥 / 本机凭证源
    cy += LS(18);
    L.key_box = RECT{ix0 + tp, cy, ix1 - tp, cy + LS(34)};
    if (in.uses_api_key) {
        L.key_eye = RC(L.key_box.right - LS(6) - LS(26), cy + LS(4), LS(26), LS(26));
        L.key_copy = RC(L.key_eye.left - LS(2) - LS(26), cy + LS(4), LS(26), LS(26));
        L.key_clear = RC(L.key_copy.left - LS(2) - LS(26), cy + LS(4), LS(26), LS(26));
    }
    cy += LS(34) + LS(8);
    // 「测试连接」/「重新探测」按钮
    L.test_btn = RECT{ix0 + tp, cy, ix1 - tp, cy + LS(30)};
    cy += LS(30) + LS(6);
    if (in.has_probe_msg) {
        L.probe_line = RECT{ix0 + tp, cy, ix1 - tp, cy + LS(20)};
        cy += LS(20) + LS(6);
    }
    // 逐账户低额预警
    if (in.alert_capable) {
        cy += LS(18);
        L.alert_btn = RECT{ix0 + tp, cy, ix1 - tp, cy + LS(30)};
        cy += LS(30) + LS(8);
    }
    // 控制台外链
    if (in.has_console_url) {
        L.console_link = RECT{ix0 + tp, cy, ix1 - tp, cy + LS(22)};
        cy += LS(22) + LS(4);
    }
    cy += tp;
    L.cred_card = RECT{ix0, ctop, ix1, cy};
    y = cy + LS(12);

    L.content_bottom = y;
    const int max_scroll = std::max<int>(0, L.content_bottom - (int)L.vp.bottom);
    scroll_out = std::min(std::max(0, in.scroll), max_scroll);
    const int dy = -scroll_out;
    auto shift = [dy](RECT& r) {
        if (r.right > r.left || r.bottom > r.top) { r.top += dy; r.bottom += dy; }
    };
    shift(L.scope_seg);
    shift(L.trend_card);
    for (int i = 0; i < 3; ++i) shift(L.span_btn[i]);
    for (int i = 0; i < L.win_btn_n; ++i) shift(L.win_btn[i]);
    shift(L.plot);
    shift(L.trend_foot);
    shift(L.cred_card);
    shift(L.alias_box);
    shift(L.key_box);
    shift(L.key_eye);
    shift(L.key_copy);
    shift(L.key_clear);
    shift(L.test_btn);
    shift(L.probe_line);
    shift(L.alert_btn);
    shift(L.console_link);
    return L;
}

} // namespace ui

// ---------- 交互式趋势图（带悬停十字准星与精确时间/数值浮标） ----------
static void DrawInteractiveTrendChart(HDC hdc, const RECT& rc, const ui::TrendSeries& ts,
                                      COLORREF color) {
    FillRr(hdc, rc, 10, theme::kSInset);
    StrokeRr(hdc, rc, 10, theme::kSBorderSoft, 180, 1.0f);
    if (ts.points.size() < 2 || rc.right - rc.left < LS(100) || rc.bottom - rc.top < LS(60)) {
        Txt(hdc, RECT{rc.left + LS(12), rc.top, rc.right - LS(12), rc.bottom},
            L"当前时间范围样本不足（积累 ≥2 个采样点后绘制曲线）", theme::TypeSize::Mini, false,
            theme::kSOutline, 1, 1);
        return;
    }

    const int pad = LS(8);
    const int gutter = LS(36);
    RECT plot{rc.left + pad + gutter, rc.top + LS(10), rc.right - pad, rc.bottom - LS(18)};
    const double y0 = ts.y_min, y1 = std::max(ts.y_max, ts.y_min + 1e-6);
    auto fy = [&](double val) {
        double t = (val - y0) / (y1 - y0);
        t = std::min(std::max(t, 0.0), 1.0);
        return (int)std::lround(plot.bottom - (plot.bottom - plot.top) * t);
    };

    const double ticks[3] = {y1, (y0 + y1) * 0.5, y0};
    for (int i = 0; i < 3; ++i) {
        wchar_t tl[20];
        if (ts.is_percent) swprintf_s(tl, L"%.0f%%", ticks[i]);
        else if (y1 - y0 < 10.0) swprintf_s(tl, L"%.1f", ticks[i]);
        else swprintf_s(tl, L"%.0f", ticks[i]);
        int ty = fy(ticks[i]);
        Txt(hdc, RECT{rc.left + LS(3), ty - LS(8), plot.left - LS(4), ty + LS(8)}, tl,
            theme::TypeSize::Mini, false, theme::kSOutline, 2, 1, theme::kFontMono);
    }

    // 底部起止时刻标注
    auto fmt_time = [](int64_t t_utc, wchar_t* buf, size_t cap) {
        time_t tt = (time_t)t_utc;
        struct tm ltm{};
        localtime_s(&ltm, &tt);
        swprintf_s(buf, cap, L"%02d-%02d %02d:%02d", ltm.tm_mon + 1, ltm.tm_mday, ltm.tm_hour,
                   ltm.tm_min);
    };
    wchar_t t_start[24], t_end[24];
    fmt_time(ts.points.front().t_utc, t_start, 24);
    fmt_time(ts.points.back().t_utc, t_end, 24);
    Txt(hdc, RECT{plot.left, plot.bottom + LS(2), (plot.left + plot.right) / 2, rc.bottom - LS(2)},
        t_start, theme::TypeSize::Mini, false, theme::kSOutline, 0, 1, theme::kFontMono);
    Txt(hdc, RECT{(plot.left + plot.right) / 2, plot.bottom + LS(2), plot.right, rc.bottom - LS(2)},
        t_end, theme::TypeSize::Mini, false, theme::kSOutline, 2, 1, theme::kFontMono);

    theme::EnsureGdiplus();
    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    auto Gc = [](COLORREF c, int a) {
        return Gdiplus::Color((BYTE)a, GetRValue(c), GetGValue(c), GetBValue(c));
    };

    Gdiplus::Pen grid(Gc(theme::kSGridLine, 255), 1.0f);
    grid.SetDashStyle(Gdiplus::DashStyleDash);
    for (int i = 0; i < 3; ++i) {
        float gy = (float)fy(ticks[i]);
        g.DrawLine(&grid, (float)plot.left, gy, (float)plot.right, gy);
    }

    const size_t n = ts.points.size();
    const float pw = (float)(plot.right - plot.left);
    auto fx = [&](size_t i) { return (float)plot.left + pw * (float)i / (float)(n - 1); };
    auto fyp = [&](double val) { return (float)fy(val); };

    std::vector<Gdiplus::PointF> poly;
    poly.reserve(n + 2);
    for (size_t i = 0; i < n; ++i) poly.emplace_back(fx(i), fyp(ts.points[i].value));
    poly.emplace_back((float)plot.right, (float)plot.bottom);
    poly.emplace_back((float)plot.left, (float)plot.bottom);
    Gdiplus::RectF gr((float)plot.left, (float)plot.top, pw,
                      (float)std::max<int>(1, plot.bottom - plot.top));
    Gdiplus::LinearGradientBrush fill(gr, Gc(color, 76), Gc(color, 0), 90.0f, FALSE);
    g.FillPolygon(&fill, poly.data(), (INT)poly.size());

    Gdiplus::Pen pen(Gc(color, 240), std::max(LSf(2.0f), 1.0f));
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    for (size_t i = 1; i < n; ++i)
        g.DrawLine(&pen, fx(i - 1), fyp(ts.points[i - 1].value), fx(i), fyp(ts.points[i].value));

    // 悬停十字准星（若光标在 plot 内）或 末端高亮点
    const int hidx = ui::HitTrendPoint(plot, (int)n, g_cursor_pt);
    const size_t focus_i = hidx >= 0 ? (size_t)hidx : (n - 1);
    const float ex = fx(focus_i), ey = fyp(ts.points[focus_i].value);
    if (hidx >= 0) {
        Gdiplus::Pen cross(Gc(theme::kSOnSurfVar, 150), 1.0f);
        cross.SetDashStyle(Gdiplus::DashStyleDot);
        g.DrawLine(&cross, ex, (float)plot.top, ex, (float)plot.bottom);
    }
    Gdiplus::SolidBrush dotb(Gc(theme::kSbg, 255));
    g.FillEllipse(&dotb, ex - LSf(4.0f), ey - LSf(4.0f), LSf(8.0f), LSf(8.0f));
    Gdiplus::Pen dotp(Gc(color, 255), std::max(LSf(2.0f), 1.2f));
    g.DrawEllipse(&dotp, ex - LSf(4.0f), ey - LSf(4.0f), LSf(8.0f), LSf(8.0f));

    if (hidx >= 0) {
        wchar_t tbuf[24], tip[64];
        fmt_time(ts.points[focus_i].t_utc, tbuf, 24);
        if (ts.is_percent) swprintf_s(tip, L"%s · %.0f%%", tbuf, ts.points[focus_i].value);
        else swprintf_s(tip, L"%s · %ls%.2f", tbuf, ts.unit.empty() ? L"¥" : ts.unit.c_str(),
                        ts.points[focus_i].value);
        SIZE sz = Measure(hdc, tip, theme::TypeSize::Mini, true, theme::kSOnSurf, theme::kFontMono);
        int bw = sz.cx + LS(14), bh = LS(20);
        int bx = (int)ex - bw / 2;
        bx = std::min<int>(std::max<int>(bx, (int)plot.left), (int)plot.right - bw);
        int by = (int)ey - bh - LS(8);
        if (by < rc.top + LS(3)) by = (int)ey + LS(8);
        RECT pill{bx, by, bx + bw, by + bh};
        FillRr(hdc, pill, 6, theme::kSSurfHigh2, 245);
        StrokeRr(hdc, pill, 6, color, 200, 1.0f);
        Txt(hdc, pill, tip, theme::TypeSize::Mini, true, theme::kSOnSurf, 1, 1, theme::kFontMono);
    }
}

ui::InspectorLayout ComputeInspector(App* app, const RECT& drawer_rc) {
    ui::InspectorIn in;
    const AccountState* st = (app && g_insp.Open()) ? app->FindAccount(g_insp.account_id) : nullptr;
    if (st) {
        in.uses_api_key = ProviderUsesApiKey(st->cfg.type);
        in.alert_capable =
            ProviderAlertCapable(st->cfg.type) || ProviderIsMoneyAccount(st->cfg.type);
        in.has_console_url = ProviderConsoleUrl(st->cfg.type) != nullptr;
        in.has_probe_msg = !g_insp.probe_msg.empty();
        g_insp.series = ui::ExtractTrendSeries(app->History(), st->cfg, st->snap, g_insp.win_tab,
                                               g_insp.span_idx, NowUnix());
        in.window_tab_count = (int)g_insp.series.tabs.size();
    }
    in.scroll = g_insp.scroll;
    g_insp.layout = ui::ComputeInspectorLayout(in, drawer_rc, g_layout_dpi, g_insp.scroll);
    return g_insp.layout;
}

void PaintInspectorDrawer(HDC m, App* app, const RECT& drawer_rc, HWND h) {
    (void)h;
    if (!app || !g_insp.Open()) return;
    const AccountState* st = app->FindAccount(g_insp.account_id);
    if (!st) {
        g_insp.Close();
        return;
    }

    const ui::InspectorLayout L = ComputeInspector(app, drawer_rc);
    const auto all_cards = app->DetailCards(false);
    const DetailCard* card = nullptr;
    for (const auto& c : all_cards)
        if (c.account_id == st->cfg.id) { card = &c; break; }

    // 抽屉底板 + 左侧分隔线
    SetDCBrushColor(m, theme::kSSurfLow);
    FillRect(m, &L.panel, (HBRUSH)GetStockObject(DC_BRUSH));
    RECT vsep{L.panel.left, L.panel.top, L.panel.left + 1, L.panel.bottom};
    SetDCBrushColor(m, theme::kSCardBorder);
    FillRect(m, &vsep, (HBRUSH)GetStockObject(DC_BRUSH));

    // ---- 1. 固定顶栏 ----
    HLinePx(m, L.panel.left + 1, L.panel.right, L.header.bottom - 1, theme::kSBorderSoft);
    const wchar_t badge_ch = ProviderBadgeOf(st->cfg.type);
    RECT badge{L.panel.left + LS(16), L.header.top + LS(10), L.panel.left + LS(48),
               L.header.top + LS(42)};
    DrawUnifiedProviderBadge(m, badge, st->cfg.type, badge_ch,
                             app->Cfg().display.embed_brand_icons, g_layout_dpi);
    std::wstring title = Utf8ToWide(
        st->cfg.alias.empty() ? ProviderDefaultAlias(st->cfg.type) : st->cfg.alias);
    Txt(m, RECT{badge.right + LS(10), L.header.top + LS(8), L.btn_close.left - LS(8),
                L.header.top + LS(28)},
        title.c_str(), theme::TypeSize::Body, true, theme::kSOnSurf, 0, 1);
    Txt(m, RECT{badge.right + LS(10), L.header.top + LS(28), L.btn_close.left - LS(8),
                L.header.bottom - LS(4)},
        ProviderOpsOf(st->cfg.type).subtitle, theme::TypeSize::Mini, false, theme::kSOutline, 0, 1);
    DrawIconBtn(m, L.btn_close, IcClose, theme::kSOnSurfVar, kWInspClose, theme::kSSurfHigh,
                theme::kSOnSurf, 14);

    // ---- 2. 可滚动主体 ----
    SaveDC(m);
    IntersectClipRect(m, L.vp.left + 1, L.vp.top, L.vp.right, L.vp.bottom);
    g_hit_clip = L.vp;

    // 2.1 三态作用域分段器（钉任务栏 | 仅面板 | 暂停）
    {
        FillRr(m, L.scope_seg, 8, theme::kSSurfLow2);
        StrokeRr(m, L.scope_seg, 8, theme::kSBorderSoft, 180, 1.0f);
        static const wchar_t* const snames[3] = {L"钉任务栏", L"仅面板", L"已暂停"};
        const AccountScope sc = st->cfg.Scope();
        const int sel = sc == AccountScope::Pinned ? 0 : (sc == AccountScope::PanelOnly ? 1 : 2);
        const int bw = (L.scope_seg.right - L.scope_seg.left - LS(4)) / 3;
        for (int i = 0; i < 3; ++i) {
            RECT cell{L.scope_seg.left + LS(2) + i * bw, L.scope_seg.top + LS(2),
                      i == 2 ? (L.scope_seg.right - LS(2))
                             : (L.scope_seg.left + LS(2) + (i + 1) * bw),
                      L.scope_seg.bottom - LS(2)};
            const bool on = i == sel;
            if (on) FillRr(m, cell, 6, i == 2 ? theme::kSTertCont : theme::kSPrimCont);
            Txt(m, cell, snames[i], theme::TypeSize::Mini, on,
                on ? theme::kSOnPrimCont : theme::kSOnSurfVar, 1, 1);
            AddHit(cell, kWInspScope0 + i);
        }
    }

    // 2.2 交互趋势分析卡
    {
        FillRr(m, L.trend_card, 12, theme::kSSurf);
        StrokeRr(m, L.trend_card, 12, theme::kSCardBorder, 185, 1.0f);
        Txt(m, RECT{L.trend_card.left + LS(12), L.span_btn[0].top, L.span_btn[0].left - LS(6),
                    L.span_btn[0].bottom},
            L"用量趋势", theme::TypeSize::Cap, true, theme::kSOnSurf, 0, 1);
        static const wchar_t* const sp_lab[3] = {L"24h", L"7天", L"30天"};
        for (int i = 0; i < 3; ++i) {
            const bool on = g_insp.span_idx == i;
            FillRr(m, L.span_btn[i], 6, on ? theme::kSPrimCont : theme::kSSurfLow2);
            Txt(m, L.span_btn[i], sp_lab[i], theme::TypeSize::Mini, on,
                on ? theme::kSOnPrimCont : theme::kSOnSurfVar, 1, 1);
            AddHit(L.span_btn[i], kWInspSpan0 + i);
        }
        for (int i = 0; i < L.win_btn_n && i < (int)g_insp.series.tabs.size(); ++i) {
            const bool on = g_insp.series.active_tab == i;
            FillRr(m, L.win_btn[i], 6,
                   on ? Blend(theme::kSPrimary, theme::kSSurfLow2, 65) : theme::kSSurfLow2);
            if (on) StrokeRr(m, L.win_btn[i], 6, theme::kSPrimary, 160, 1.0f);
            Txt(m, L.win_btn[i], g_insp.series.tabs[i].label.c_str(), theme::TypeSize::Mini, on,
                on ? theme::kSPrimary : theme::kSOnSurfVar, 1, 1);
            AddHit(L.win_btn[i], kWInspWin0 + i);
        }
        DrawInteractiveTrendChart(
            m, L.plot, g_insp.series,
            g_insp.series.is_percent ? theme::kSSecondary : theme::kSPrimary);

        // 趋势底行：续航结论或今日消耗 + 最后同步时间
        std::wstring fleft;
        COLORREF flc = theme::kSOutline;
        if (card && card->runway.verdict != RunwayVerdict::None) {
            fleft = card->runway.summary;
            flc = ToneColor(card->runway.tone == DetailTone::Neutral ? DetailTone::Info
                                                                     : card->runway.tone);
        } else if (card && !card->spend_text.empty()) {
            fleft = card->spend_text;
            flc = theme::kSOnSurfVar;
        } else if (card && !card->last_update.empty()) {
            fleft = card->last_update;
        } else {
            fleft = g_insp.series.span_label;
        }
        Txt(m, L.trend_foot, fleft.c_str(), theme::TypeSize::Mini, true, flc, 0, 1);
        if (card && !card->last_update.empty() && fleft != card->last_update) {
            Txt(m, L.trend_foot, card->last_update.c_str(), theme::TypeSize::Mini, false,
                theme::kSOutline, 2, 1);
        }
    }

    // 2.3 凭证、连通性探活与预警卡
    {
        const bool uses_key = ProviderUsesApiKey(st->cfg.type);
        FillRr(m, L.cred_card, 12, theme::kSSurf);
        StrokeRr(m, L.cred_card, 12, theme::kSCardBorder, 185, 1.0f);
        const int lx = L.cred_card.left + LS(12);
        const int rx = L.cred_card.right - LS(12);
        Txt(m, RECT{lx, L.cred_card.top + LS(12), rx, L.cred_card.top + LS(30)},
            L"账户配置与连接", theme::TypeSize::Cap, true, theme::kSOnSurf, 0, 1);

        Txt(m, RECT{lx, L.alias_box.top - LS(18), rx, L.alias_box.top - LS(2)}, L"显示别名",
            theme::TypeSize::Mini, false, theme::kSOutline, 0, 1);
        FillRr(m, L.alias_box, 8, theme::kSSurfLow2);
        StrokeRr(m, L.alias_box, 8, theme::kSBorderSoft, 190, 1.0f);

        Txt(m, RECT{lx, L.key_box.top - LS(18), rx, L.key_box.top - LS(2)},
            uses_key ? L"API Key（DPAPI 加密存本机）" : L"本机免密凭证源（只读）",
            theme::TypeSize::Mini, false, theme::kSOutline, 0, 1);
        FillRr(m, L.key_box, 8, theme::kSSurfLow2, uses_key ? 255 : 150);
        StrokeRr(m, L.key_box, 8, theme::kSBorderSoft, 190, 1.0f);
        if (uses_key) {
            Icon(m, IcLock,
                 RC(L.key_box.left + LS(10), (L.key_box.top + L.key_box.bottom) / 2 - LS(8),
                    LS(16), LS(16)),
                 theme::kSOutline, 255);
            DrawIconBtn(m, L.key_eye, g_insp.key_masked ? IcEye : IcEyeOff, theme::kSOnSurfVar,
                        kWInspKeyEye, theme::kSSurfHigh, theme::kSOnSurf, 15);
            DrawIconBtn(m, L.key_copy, IcCopy, theme::kSOnSurfVar, kWInspKeyCopy,
                        theme::kSSurfHigh, theme::kSOnSurf, 15);
            DrawIconBtn(m, L.key_clear, IcClear, theme::kSOnSurfVar, kWInspKeyClear,
                        theme::kSSurfHigh, theme::kSError, 15);
        } else {
            const bool ready = st->cfg.type == AccountType::Antigravity
                                   ? app->AntigravityHubReady()
                                   : app->CodexAuthReady();
            Txt(m, RECT{L.key_box.left + LS(10), L.key_box.top, L.key_box.right - LS(10),
                        L.key_box.bottom},
                LocalCredentialStatus(st->cfg.type, ready, false), theme::TypeSize::Mini, false,
                ready ? theme::kSSecondary : theme::kSTertiary, 0, 1);
        }

        const wchar_t* tlab = g_insp.probing
                                  ? L"正在测试连接…"
                                  : (uses_key ? L"测试当前 Key 连接" : L"重新探测本机服务");
        DrawBtn(m, L.test_btn, tlab, uses_key ? IcBolt : IcRestart, StyleSoft(), kWInspTest,
                theme::TypeSize::Cap, false, 8, 14, 10);

        if (L.probe_line.bottom > L.probe_line.top && !g_insp.probe_msg.empty()) {
            COLORREF pc = g_insp.probe_kind == kEchoOk
                              ? theme::kSSecondary
                              : (g_insp.probe_kind == kEchoErr ? theme::kSError : theme::kSPrimary);
            Dot(m, L.probe_line.left + LS(5), (L.probe_line.top + L.probe_line.bottom) / 2, 5, pc);
            Txt(m, RECT{L.probe_line.left + LS(14), L.probe_line.top, L.probe_line.right,
                        L.probe_line.bottom},
                g_insp.probe_msg.c_str(), theme::TypeSize::Mini, true, pc, 0, 1);
        }

        if (L.alert_btn.bottom > L.alert_btn.top) {
            Txt(m, RECT{lx, L.alert_btn.top - LS(18), rx, L.alert_btn.top - LS(2)},
                L"低额预警阈值（即选即存）", theme::TypeSize::Mini, false, theme::kSOutline, 0, 1);
            std::wstring lab;
            if (ProviderIsMoneyAccount(st->cfg.type)) {
                const wchar_t* sym = ProviderCurrencySymbol(st->cfg.type);
                if (st->cfg.alert_cny < 0.0 || st->cfg.alert_pct == 1) {
                    lab = L"已关闭预警";
                } else if (st->cfg.alert_cny > 0.0) {
                    wchar_t b[32];
                    swprintf_s(b, L"余额 ≤ %ls%.0f", sym, st->cfg.alert_cny);
                    lab = b;
                } else {
                    wchar_t b[40];
                    swprintf_s(b, L"继承全局（%ls%.0f）", sym,
                               app->Cfg().notify.deepseek_threshold_cny);
                    lab = b;
                }
            } else {
                if (st->cfg.alert_pct == 0) {
                    int g = std::min(std::max(app->Cfg().notify.kimi_threshold_pct, 1), 99);
                    lab = L"继承全局（" + std::to_wstring(g) + L"%）";
                } else if (st->cfg.alert_pct == 1) {
                    lab = L"已关闭预警";
                } else {
                    lab = L"剩余 ≤ " + std::to_wstring(st->cfg.alert_pct) + L"%";
                }
            }
            DrawBtn(m, L.alert_btn, lab.c_str(), IcBell, StyleGhost(), kWInspAlert,
                    theme::TypeSize::Cap, false, 8, 14, 10);
        }

        if (L.console_link.bottom > L.console_link.top && ProviderConsoleUrl(st->cfg.type)) {
            DrawLink(m, L.console_link, L"打开平台控制台获取 Key →", theme::TypeSize::Cap, false,
                     ProviderConsoleUrl(st->cfg.type));
        }
    }

    g_hit_clip = RECT{};
    RestoreDC(m, -1);

    // ---- 3. 固定底栏（删除账户 / 保存修改） ----
    HLinePx(m, L.panel.left + 1, L.panel.right, L.footer.top, theme::kSBorderSoft);
    {
        const bool dh = Hot(kWInspDelete), dd = Down(kWInspDelete);
        FillRr(m, L.btn_delete, 8,
               Blend(theme::kSErrCont, theme::kSSurfLow, dd ? 95 : (dh ? 72 : 45)),
               dd || dh ? 255 : 220);
        StrokeRr(m, L.btn_delete, 8, Blend(theme::kSError, theme::kSSurfLow, 90), 160, 1.0f);
        Txt(m, L.btn_delete, L"删除账户", theme::TypeSize::Cap, false, theme::kSError, 1, 1);
        AddHit(L.btn_delete, kWInspDelete);
    }
    DrawBtn(m, L.btn_save, L"保存修改", IcCheck, StylePrimary(), kWInspSave, theme::TypeSize::Cap,
            true, 8, 14, 10);
}

} // namespace qb
