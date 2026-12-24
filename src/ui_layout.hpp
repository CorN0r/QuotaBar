// ui_layout.hpp — tray_ui 的纯布局/命中测试逻辑（无窗口依赖、无全局状态）。
// 2026-09-18 从 tray_ui.cpp 抽出：滑杆取值/拖拽落位/命中测试核心是事故高发区
// （CLAUDE.md 记录的滑杆落盘竞态、kWLink0 判界、滚动误触均在此），抽成无副作用
// 纯函数后 selftest 可直接覆盖，也为 tray_ui God Module 后续拆分打测试地基。
// tray_ui 侧保留同名薄包装（喂入 g_layout_dpi / g_qlayout / g_hits），调用点零改动。
#pragma once
#include <windows.h>
#include <vector>

namespace qb::ui {

// 命中区域项（tray_ui 的 g_hits 元素类型）
struct HitW {
    RECT rc;
    int id;
};

// 滑杆：客户区 x → [vmin, vmax]。轨道左右各内缩 7 DIP（把手半径），dpi 参与换算；
// 轨道退化（宽 ≤ 内缩）返回 vmin。越界 x 钳到端点。
int SliderValueFrom(const RECT& rc, int vmin, int vmax, int x, int dpi);

// 拖拽预览排序（F3）：把原有序 [0..count-1] 中的 from 移至 target 位，返回各槽位对应的原序。
// 与 MoveVisibleInVector 逐位同构：order[slot] = 原可见序。
std::vector<int> BuildDragOrder(int count, int from, int target);

// 网格卡片拖拽目标槽位（F3 动态卡片重排）：
//  - card_center：悬浮拖拽卡的中心点（与 slots 同坐标系，支持文档坐标防滚屏偏移）
//  - slots：起拖时快照的固定槽位矩形（单列或双列网格，避免高度变化引起往返抖动）
//  - current_target：当前目标槽位（用于在卡片间隙 gutter 内做滞回防抖）
// 落入某槽位即选该槽；位于相邻槽间隙保当前槽；双列奇数卡拖到右下空位归入末槽；
// 越出网格上下界按就近列归入首/末行。空列表返回 -1。
int ComputeGridDragSlot(POINT card_center, int current_target, const std::vector<RECT>& slots);

// 临界阻尼弹簧解析步进（无条件稳定，不随 dt 抖动/发散，无过冲、支持速度连续与中途打断）。
// response_sec 为响应时间（秒，越小越跟手）；dt_sec 为步进时间（秒）。
void StepSpring(float& pos, float& vel, float target, float response_sec, float dt_sec);

// 边界橡皮筋阻尼（超出边界后渐进减速，避免生硬撞墙）。
float RubberBand(float overshoot, float dimension, float coeff = 0.35f);

// 命中测试核心（tray_ui::HitAt 的无全局版）：
//  - 命中列表顺序即优先级：先注册者胜（重叠区域由注册次序决定）
//  - content 非空时：与内容区有交集的命中须同时与视口 vp（或豁免区 extra）相交，
//    已滚出视口的列表项不可误触；与内容区无交集 = 侧栏/标题栏 chrome，恒可点
//  - content 为空（right<=left）= 不限制，一切命中恒可点
//  - 未命中返回 -1
int HitTestAt(const std::vector<HitW>& hits, POINT pt, const RECT& content,
              const RECT& vp, const RECT& extra);

// 命中注册裁剪（2026-09-19 额度页滚动覆盖标题栏事故）：返回 rc ∩ clip，
// 使命中区与 DC 裁剪后的可见部分一致（滚到页头/标题栏底下的卡片不再留幽灵点击带）。
// clip 为空（right<=left）或无交集返回空矩形——调用方据此跳过注册。
RECT ClipHitRect(const RECT& rc, const RECT& clip);

} // namespace qb::ui
