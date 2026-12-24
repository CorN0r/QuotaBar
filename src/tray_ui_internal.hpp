// tray_ui_internal.hpp — tray_ui 系内部共享契约（2026-09-18 拆分立，2026-09-19 终局更新）。
// 消费方：ui_draw.cpp / detail_shell.cpp / tray_area.cpp / quota_page.cpp / display_page.cpp。
// 所有权：共享全局与控件原语的【定义】在 ui_draw.cpp；窗口壳与命令分发在 detail_shell.cpp；
// 托盘段在 tray_area.cpp；页面绘制在其各自 TU；默认参数只在此头声明（定义处不再重复）。
// 托盘图标资源/ id 常量（kTrayIconId/kIconResId）定义在 tray_area.cpp。
#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include <algorithm>
#include "config.hpp"
#include "state.hpp"       // DetailCard/DisplayMode 等
#include "theme.hpp"
#include "ui_icons.hpp"    // Ic/Icon/DrawLogo
#include "ui_layout.hpp"   // ui::HitW
#include "quota_layout.hpp"
#include "disp_layout.hpp"
#include "inspector_drawer.hpp"

namespace qb {

class App;
class TrayUi;

// ---- 布局常量（DIP；编译期护栏：与 theme.hpp TypeSize 同源审校） ----
constexpr int kRowH = 40;      // 标签+说明+控件 标准行高
constexpr int kRowGap = 8;     // 行距
constexpr int kSecGap = 16;    // 分区间距
constexpr int kTitleDip = 48;  // P2：顶部整合胶囊分段导航标题栏（砍掉 224px 左侧栏）
constexpr int kQuotaHeadDip = 52; // 额度页固定页头高（quota_layout after_head 同源）；
                                  // 滚动内容视口顶=content.top+此值（绘制/命中/EDIT 三处同规）
constexpr int kWinWDip = 880, kWinHDip = 680;
constexpr int kWinMinWDip = 720, kWinMinHDip = 580;

// 主窗口类名（tray_area 注册/创建，DetailProc 在 detail_shell）
constexpr wchar_t kDetailClass[] = L"QuotaBarDetailWnd";
LRESULT CALLBACK DetailProc(HWND h, UINT m, WPARAM w, LPARAM l);

// ---- DPI 缩放（Per-Monitor V2；进程不被系统自动缩放） ----
extern int g_layout_dpi;
inline int LS(int v) { return v * g_layout_dpi / 96; }
inline float LSf(float v) { return v * g_layout_dpi / 96.0f; }
void SetLayoutDpi(HWND wnd); // 内部会同步 SetIconsDpi

// ---- 设计 token 辅助（stitch 调色板见 theme.hpp 的 kS*） ----
COLORREF Blend(COLORREF top, COLORREF base, int alpha);
theme::TextStyle Ts(theme::TypeSize size, bool bold, COLORREF color, int alpha = 255,
                    int align = 0, int valign = 0, bool wrap = false,
                    const wchar_t* face = nullptr);
SIZE Measure(HDC hdc, const wchar_t* text, theme::TypeSize size, bool bold, COLORREF color,
             const wchar_t* face = nullptr);
void Txt(HDC hdc, const RECT& rc, const wchar_t* text, theme::TypeSize size, bool bold,
         COLORREF color, int align = 0, int valign = 1, const wchar_t* face = nullptr,
         int alpha = 255);
void FillRr(HDC hdc, const RECT& rc, int radius_dip, COLORREF color, int alpha = 255);
void StrokeRr(HDC hdc, const RECT& rc, int radius_dip, COLORREF color, int alpha,
              float w_dip = 1.0f);
void HLinePx(HDC hdc, int x1, int x2, int y, COLORREF color);
void Dot(HDC hdc, int cx, int cy, int d_dip, COLORREF color, int alpha = 255);
inline RECT RC(int x, int y, int w, int h) { return RECT{x, y, x + w, y + h}; }
void RowDown(int& y, int h, int gap = kRowGap); // 流式纵向布局（无返回值，y 原地累进）

// ---- 交互 id（g_hits 注册；导航/按钮/滑杆统一） ----
enum {
    kWNone = 0,
    kWMin, kWMax, kWClose, kWRefresh,
    kWNav0, kWNav1, kWNav2,
    kWAddCard,        // 页头「添加卡片」按钮（展开/收起新建面板）
    kWQuotaFreqCycle, // 额度页头刷新频率胶囊快捷切换
    kWResetRefresh,   // 重置监控页「立即检查」按钮
    kWResetAlertChip, // 重置监控页「弹窗提醒已开启」快捷切换胶囊
    // 添加面板
    kWAddType0, kWAddType1, kWAddType2, kWAddType3, kWAddType4, kWAddType5, // 连续,与 kAddTypes 同序
    kWAddCreate, kWAddCancel, kWAddKeyEye, kWAddKeyCopy, kWAddKeyClear,
    // 零配置「环境雷达」冷启动引导控件（空态）
    kWRadarCodex, kWRadarAg,
    kWRadarType0, kWRadarType1, kWRadarType2, kWRadarType3, // Kimi / GLM / DeepSeek / OpenRouter
    kWRadarCreate, kWRadarKeyEye, kWRadarKeyClear,
    // P2 右侧账户检查器抽屉（340 DIP）
    kWInspClose,
    kWInspScope0, kWInspScope1, kWInspScope2, // 钉任务栏 / 仅面板 / 已暂停
    kWInspSpan0, kWInspSpan1, kWInspSpan2,    // 24h / 7天 / 30天
    kWInspWin0, kWInspWin1, kWInspWin2, kWInspWin3,
    kWInspKeyEye, kWInspKeyCopy, kWInspKeyClear,
    kWInspTest, kWInspAlert, kWInspSave, kWInspDelete,
    // 显示页（P2：实时任务栏沙箱 + 3 档密度预设 + 折叠高级微调 + 直操定位）
    kWPreset0, kWPreset1, kWPreset2,          // 极简纯数 / 图标标准 / 圆环仪表
    kWAdvToggle,                              // 折叠/展开「高级外观微调」
    kWHudToggle,
    kWMode0, kWMode1, kWMode2,                // 嵌入 / 浮条 / 圆环
    kWLayout2, kWLayout1, kWFontDec, kWFontInc,
    kWColor0, kWColor1, kWColor2,
    kWTheme0, kWTheme1, kWTheme2,
    kWLowColor, kWBrandName, kWEmbIcons, kWEmbNames, kWEmbWindows, kWSlotClick,
    kWFreq0, kWFreq1, kWFreq2, kWFreq3,       // 刷新频率 4 档（1m/3m/5m/15m节能）
    kWNotify, kWResetRem, kWResetTest, kWAihotResetRem,
    kWResetTrig0, kWResetTrig1, kWResetTrig2, kWResetTrig3, // 重置触发范围：周/耗尽(3) / 仅耗尽(2) / 低额·耗尽(1) / 全部(0)
    kWResetMode0, kWResetMode1, kWResetMode2, // 重置弹窗方式：系统通知 / 独立弹窗 / 耗尽弹窗
    kWThrPctDec, kWThrPctInc, kWThrCnyDec, kWThrCnyInc,
    kWAutoStart, kWHotkey, kWClearData,
    // 显示页·位置定位区（P2：原地直操拖动 + 重置 + 精细微调滑杆；砍掉 0..2000 抽象 X/Y 滑杆）
    kWArrangeStart, kWArrangeReset,
    kWPosZero, kWPosSlider, kWBarSnap, kWBarSnapXSlider,
    // 显示页·刷新与提醒「手机推送」（经 Hermes 发到手机 IM）：开关 / 发送测试 / 目标步进 / 推送级别 / 余额每日日报
    kWAgentPush, kWAgentTest, kWAgentTargetDec, kWAgentTargetInc,
    kWAgentPrioHigh, kWAgentPrioAll,
    kWDailyReport, kWDailyReportSend, kWDailyHourDec, kWDailyHourInc,
    // 额度卡片页脚/行内链接（放在 500 独立区间，杜绝与任何页面控件碰撞）
    kWLink0 = 500,
};

// 账户卡片动态控件 id：kWAccBase + 账户序 * kAccStride + 子 id。
// 大偏移避开 kWLink0+i 的链接区间与上方固定枚举。
constexpr int kWAccBase = 2000;
constexpr int kAccMaxCount = 100;
constexpr int kAccStride = 20;
constexpr int kAccScope = 0;    // 单一三态胶囊（钉任务栏 / 仅面板 / 暂停监控）
constexpr int kAccSelect = 2;   // P2：点击卡片主体或「详情与设置 →」打开右侧检查器抽屉
constexpr int kAccNote = 10;    // ⓘ 口径说明悬停命中区
constexpr int kAccResume = 12;  // 底部「已暂停」行「恢复」按钮
constexpr int kAccDrag = 13;    // 卡片头部拖拽排序命中区（F3；按下拖离阈值 6px 起拖）
constexpr int kAccPausedDel = 14; // 底部「已暂停」行「删除」按钮
constexpr int kAccBody = 15;    // 卡片主体（点击开检查器，拖离 >6px 亦可直接起拖排序）

// 原生 EDIT 控件 id（P2：卡片内联输入框已收归右侧检查器单例，整窗最多 4 枚 EDIT）
enum { kEditAddAlias = 1301, kEditAddKey = 1302,
       kEditInspAlias = 1400, kEditInspKey = 1500 };
bool IsQuotaEditId(int id);

// ---- 命中系统（滚动列表项只在视口内可点；chrome 恒可点） ----
extern std::vector<ui::HitW> g_hits;
extern RECT g_hit_content, g_hit_vp, g_hit_extra;
// 命中注册裁剪（额度页滚动视口）：非空时 AddHit 把命中区裁到可见部分——滚到页头/
// 标题栏底下的卡片不再留下不可见却可点的幽灵命中带（与 DC 裁剪同矩形，见 PaintQuota）。
extern RECT g_hit_clip;
inline void AddHit(const RECT& rc, int id) {
    if (g_hit_clip.right > g_hit_clip.left) {
        RECT vis = ui::ClipHitRect(rc, g_hit_clip);
        if (vis.right <= vis.left || vis.bottom <= vis.top) return; // 完全滚出：不注册
        g_hits.push_back({vis, id});
        return;
    }
    g_hits.push_back({rc, id});
}
int HitAt(POINT pt);
RECT RectOfHit(int id);

// ---- 交互态（会话内） ----
extern int g_hover;         // 悬停控件 id
extern int g_pressed;       // 按下控件 id
extern POINT g_cursor_pt;   // 最近鼠标客户区坐标
extern int g_card_hover;    // 光标所在卡片可见序（-1=不在卡上；卡级 hover 提亮重绘判定）
extern int g_slide_drag;    // 正在拖动的滑杆 id（0=无）
extern bool g_tracked;
extern bool g_maximized;
inline bool Hot(int id) { return g_hover == id; }
inline bool Down(int id) { return g_pressed == id; }
// 卡片动态拖拽排序与弹簧归位状态（F3 升级：悬浮跟手 + 邻居实时让位 + 落位归位）
struct CardMotionSlot {
    std::string id;
    float l = 0, t = 0, r = 0, b = 0;
    float vl = 0, vt = 0, vr = 0, vb = 0;
};
struct CardDragState {
    int press_vis = -1;       // 按下待起拖的可见序（未超过 6 DIP 阈值时只是普通按压）
    int from_vis = -1;        // 拖拽中的源可见序（<0 = 未在拖拽）
    int target_slot = -1;     // 当前目标插入槽位 0..n-1
    std::string drag_id;      // 拖拽中的账户 id
    POINT start_pt{};         // 按下起点（客户区）
    POINT grab_offset{};      // 光标相对被拖卡左上角的抓点偏移（1:1 跟手不跳心）
    int orig_w = 0, orig_h = 0;
    std::vector<RECT> base_slots_doc; // 起拖快照的固定文档槽位（防变高往返抖动）

    float float_x = 0, float_y = 0; // 悬浮卡当前客户区左上角
    float vel_x = 0, vel_y = 0;     // 拖动速度平滑估计（松手速度交接）
    POINT last_move_pt{};
    int64_t last_move_ms = 0;

    float lift = 0.0f, lift_vel = 0.0f; // 抬起度 0..1（阴影深度与高光边框）

    bool ph_init = false;
    float ph_l = 0, ph_t = 0, ph_r = 0, ph_b = 0;
    float ph_vl = 0, ph_vt = 0, ph_vr = 0, ph_vb = 0;

    std::string settling_id; // 刚松手/取消正在归位的账户 id（置顶绘制直到归位）
    int64_t last_tick_ms = 0;
    std::vector<CardMotionSlot> slots; // 各卡片实时动画矩形（按 account_id 索引）

    bool Dragging() const { return from_vis >= 0; }
    bool Animating() const { return from_vis >= 0 || !settling_id.empty() || !slots.empty(); }
    CardMotionSlot* FindSlot(const std::string& id) {
        for (auto& s : slots)
            if (s.id == id) return &s;
        return nullptr;
    }
    void ShiftY(int dy) {
        if (dy == 0) return;
        for (auto& s : slots) {
            s.t += (float)dy;
            s.b += (float)dy;
        }
        if (ph_init) {
            ph_t += (float)dy;
            ph_b += (float)dy;
        }
    }
    void ResetDragOnly() {
        press_vis = -1;
        from_vis = -1;
        target_slot = -1;
        drag_id.clear();
        base_slots_doc.clear();
        ph_init = false;
        vel_x = vel_y = 0.0f;
    }
    void ResetAll() {
        ResetDragOnly();
        settling_id.clear();
        slots.clear();
        lift = lift_vel = 0.0f;
        last_tick_ms = 0;
    }
};
extern CardDragState g_card_drag;

// ---- 页脚/行内链接（kWLink0+i ↔ g_links[i]） ----
struct PageLink {
    RECT rc;
    bool accounts;        // true=切到账户设置页；false=打开 url
    const char* url;
};
extern std::vector<PageLink> g_links;

// ---- 页面草稿与状态 ----
struct Draft {
    AppConfig cfg;
    int slot = 0;
};
extern Draft g_draft;

// ---- 动作回显（2026-09-19 第十一轮，用户反馈「保存设置无回显」举一反三） ----
// 单槽轻量回显：窗口底部居中的短暂提示条（复制结果/刷新节流/清除数据/落盘失败等）。
// 新消息覆盖旧消息；kTimerEcho 定时器驱动过期与淡出（绘制在 PaintEchoPill，壳层末尾
// 最上层叠加，不注册命中——2~3s 的瞬时提示不应劫持其下控件的点击）。
enum { kEchoInfo = 0, kEchoOk = 1, kEchoErr = 2 };
struct EchoState {
    std::wstring text;
    int kind = kEchoInfo;
    int64_t until = 0; // 单调钟到期时刻（NowMono 毫秒）
};
extern EchoState g_echo;
constexpr int kTimerEcho = 3;       // 详情窗回显定时器 id
constexpr int kTimerDetailAnim = 4; // 详情窗光感动效定时器 id（仅额度页可见期运行，隐藏/切页即销毁）
constexpr int kTimerCardMotion = 5; // 卡片拖拽让位与落位弹簧定时器（仅动画期间 60fps 运行，静止即停）
extern double g_detail_anim_sec;    // 详情窗动画相位（秒）
void UiEcho(HWND w, int kind, const wchar_t* text);    // 定义 ui_draw.cpp
void PaintEchoPill(HDC m, int client_w, int client_h); // 定义 detail_shell.cpp

struct QuotaUi {
    bool add_open = false;          // 「添加卡片」面板展开
    int add_type = 0;               // 0=Kimi 1=Codex 2=GLM 3=Deepseek 4=Antigravity 5=OpenRouter（chips 序）
    int radar_type = 0;             // 环境雷达页 API 平台选型：0=Kimi 1=GLM 2=DeepSeek 3=OpenRouter
    bool add_mask = true;           // 面板 Key 输入掩码态
    std::wstring add_error;         // 面板内联错误
    std::vector<std::string> expanded; // 展开设置区的账户 id
    std::vector<std::pair<std::string, bool>> mask; // 每账户 Key 掩码态
    int scroll = 0;                 // 卡片区滚动偏移（px，0=顶部）
    bool IsExpanded(const std::string& id) const {
        return std::find(expanded.begin(), expanded.end(), id) != expanded.end();
    }
    void SetExpanded(const std::string& id, bool on) {
        auto it = std::find(expanded.begin(), expanded.end(), id);
        if (on && it == expanded.end()) expanded.push_back(id);
        if (!on && it != expanded.end()) expanded.erase(it);
    }
    bool IsMasked(const std::string& id) const {
        for (const auto& m : mask)
            if (m.first == id) return m.second;
        return true;
    }
    void SetMask(const std::string& id, bool masked) {
        for (auto& m : mask)
            if (m.first == id) { m.second = masked; return; }
        mask.push_back({id, masked});
    }
};
extern QuotaUi g_q;
inline void ResetQuotaUiScroll() { g_q.scroll = 0; }
extern int g_dscroll; // 显示设置页滚动偏移（ComputeDisp 钳制后统一应用）
extern bool g_disp_adv_open; // 显示设置页「高级外观微调」折叠展开态（P2 默认折叠）

// 最近一次布局与卡片数据（Paint 产出；点击处理/Relayout 按同坐标消费）
extern ui::QuotaLayout g_qlayout;
extern std::vector<DetailCard> g_cards;

// ---- 控件原语（定义在 ui_draw.cpp；Draw* 注册命中并消费 Hot/Down） ----
struct BtnStyle {
    COLORREF bg, bg_hover, bg_down, fg;
    COLORREF border = 0; // 0=无边框；非 0=细描边（stitch ghost 键）
};
BtnStyle StyleGhost();
BtnStyle StyleSoft();
BtnStyle StylePrimary();
inline BtnStyle StyleSave() { return StylePrimary(); }
void DrawBtn(HDC hdc, const RECT& rc, const wchar_t* label, int icon, const BtnStyle& st,
             int id, theme::TypeSize text_size = theme::TypeSize::Body, bool semibold = false,
             int radius_dip = 8, int icon_dip = 16, int pad_dip = 10);
void DrawIconBtn(HDC hdc, const RECT& rc, int icon, COLORREF fg, int id,
                 COLORREF hover_bg = theme::kSSurf, COLORREF hover_fg = theme::kSOnSurf,
                 int icon_dip = 18);
void DrawToggle(HDC hdc, const RECT& rc, bool on, COLORREF on_color, int id,
                bool enabled = true);
void DrawSlider(HDC hdc, const RECT& rc, int vmin, int vmax, int val, COLORREF accent, int id,
                bool enabled = true);
void DrawLink(HDC hdc, const RECT& rc, const wchar_t* text, theme::TypeSize size,
              bool accounts, const char* url);
void BrandLook(wchar_t badge, COLORREF& bg, COLORREF& border, COLORREF& fg);
const wchar_t* TypeTag(wchar_t badge);
std::wstring AppVersionText(); // 版本资源读取（ui_draw 定义；侧栏消费）
void SetEditMask(HWND edit, bool masked);
// 额度卡片文本辅助（定义在 ui_draw.cpp）
COLORREF ToneColor(DetailTone t);
std::wstring RemainText(const std::wstring& s);
bool IsAsciiText(const std::wstring& s);
void DrawNoteBubble(HDC m, const RECT& card, const POINT& anchor, const std::wstring& text);

// ---- 共享体积光感原语（Quick Peek 浮层与主窗口三页同源，定义在 ui_draw.cpp） ----
struct HeroWindowPick {
    int hero = -1; // 主光柱绑定窗口索引
    int comp = -1; // 伴随次窗口索引
};
std::wstring FormatCompactDur(int64_t sec);
std::wstring FormatPillResetShort(const DetailWindowRow& rw);
std::wstring FormatCompanionReset(const DetailWindowRow& rw);
DetailTone EvalWindowGlowTone(const DetailWindowRow& rw, const DetailCard& c);
HeroWindowPick PickHeroWindows(const DetailCard& c);
COLORREF GlowAccentColor(DetailTone tone);
int MeasureMixedMono(HDC m, const std::wstring& s, theme::TypeSize sz, bool bold);
void DrawMixedMono(HDC m, const RECT& rc, const std::wstring& s, theme::TypeSize sz, bool bold,
                   COLORREF color, int align, int alpha = 255);
void DrawObsidianCard(HDC m, const RECT& rc, int rad_px, bool dark, bool hot,
                      COLORREF border_tint, bool has_tint, POINT cursor_pt);
void DrawCardElevationShadow(HDC m, const RECT& rc, int rad_px, float lift, bool dark, int dpi);
void DrawLuminousPill(HDC m, const RECT& card_rc, const RECT& pill, float pct, float time_left_pct,
                      DetailTone tone, const std::wstring& left_text,
                      const std::wstring& right_text, double anim_sec, bool animate, int dpi);
void DrawGlowRing(HDC m, float cx, float cy, float diameter, float stroke, float pct,
                  DetailTone tone, int alpha = 255);
void DrawUnifiedProviderBadge(HDC m, const RECT& badge, AccountType atype, wchar_t fallback_ch,
                              bool embed_icons, int dpi);
void DrawFrostedSeg(HDC m, const RECT& box, int cells, int sel, int id_base,
                    const wchar_t* const* names);
// 返回 false=剪贴板打开/写入失败（被其他程序占用等），调用方负责回显
bool CopyTextToClipboard(HWND h, const std::wstring& t);
std::wstring EditTextW(HWND edit);
std::string EditTextUtf8(HWND edit);
int GetEditInt(HWND edit, int def);
double GetEditDouble(HWND edit, double def);
void DestroyChildren(HWND h);
bool EnsureClass(const wchar_t* cls, WNDPROC proc, HINSTANCE inst);
void RefreshEditFonts();
void ApplyEditFonts(HWND root);
extern HFONT g_edit_mono;

// 显示形态表（常驻显示开启后 3 形态分段选择：任务栏内嵌 / 桌面浮条 / 圆环仪表；定义在 display_page.cpp）。
struct ModeDef {
    DisplayMode mode;
    const wchar_t* t;
    const wchar_t* d;
    bool rec;
};
extern const ModeDef kHudModes[3];

// 刷新频率 4 档预设（定义在 display_page.cpp）
struct FreqPreset {
    int sec;
    bool power_save;
    const wchar_t* label;
};
extern const FreqPreset kFreqPresets[4];
int ActiveFreqPresetIdx(const QueryConfig& q);

// 金额预警全局档位（定义在 display_page.cpp）
extern const double kCnyPresets[7];
int NearestCnyPresetIdx(double v);

// 越屏改动（浮条 Ctrl+拖动落位/嵌入槽实时微调）后同步页面草稿快照，防止
// 「保存设置」用进页旧快照把已落盘的位置拽回去。
void SyncDraftDisplay(const DisplayConfig& disp);

// 添加面板类型序（与 g_q.add_type 对应；定义在 quota_page.cpp,长度 = ui::kAddTypeCount）
extern const AccountType kAddTypes[ui::kAddTypeCount];
// 无 Key 类凭证行的状态文案（添加面板与卡片展开区共用）：ready = 本机凭证源是否就绪;
// compact = 卡片展开区用（状态框要给「重新读取」按钮让位,窄窗下只放得下结论）
const wchar_t* LocalCredentialStatus(AccountType t, bool ready, bool compact);
const wchar_t* AddTypeLabel(int i);
const wchar_t* AddTypeKeyPlaceholder(int i);

// ---- 页面绘制入口（定义在页面 TU） ----
void PaintQuota(HDC m, App* app, const RECT& content, HWND h);
void PaintResetMonitor(HDC m, App* app, const RECT& content);
void PaintDisplay(HDC m, App* app, const RECT& content, HWND h);

// ---- 布局入口（包装在页面 TU；纯计算在 quota_layout/disp_layout） ----
ui::QuotaLayout ComputeQuota(App* app, const RECT& content);
ui::QuotaLayout ComputeQuotaPreview(App* app, const RECT& content, int from_vis, int target_slot);
ui::DispLayout ComputeDisp(const RECT& content);
int SliderValueFrom(const RECT& rc, int vmin, int vmax, int x);
void SyncCardDragMotion(HWND h, App* app, const RECT& content);
bool StepCardDragMotion(HWND h, App* app, const RECT& content);
int HitAt_(POINT pt); // 兼容别名（勿用，见 HitAt）

} // namespace qb
