// tests.cpp — 合成自测（设计文档 §13.1 数据正确性 + 纯逻辑）。
// 运行方式：QuotaBar.exe --selftest；不访问网络、不写 %LOCALAPPDATA%\QuotaBar、
// 不保存真实账户数据。所有夹具均为构造数据。
#include "providers.hpp"
#include "provider_icons.hpp"
#include "aihot.hpp"
#include "scheduler.hpp"
#include "notify.hpp"
#include "taskbar_slot.hpp"
#include "http.hpp"
#include "state.hpp"
#include "storage.hpp"
#include "theme.hpp"
#include "ui_layout.hpp"
#include "quota_layout.hpp"
#include "disp_layout.hpp"
#include "flyout_layout.hpp"
#include "inspector_drawer.hpp"
#include "overlay.hpp" // ResolveBarDrop（拖放落位纯函数）
#include "util.hpp"
#include "json.hpp"
#include <shellapi.h> // CommandLineToArgvW（命令行转义往返的裁决者）
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>

// main.cpp 提供
void SelftestPrint(const char* utf8_line);
void SelftestPrintW(const wchar_t* line);

namespace qb {

namespace {

struct T {
    int pass = 0, fail = 0;
    void check(bool cond, const char* name) {
        char buf[256];
        if (cond) {
            ++pass;
            sprintf_s(buf, "[PASS] %s\n", name);
        } else {
            ++fail;
            sprintf_s(buf, "[FAIL] %s\n", name);
        }
        SelftestPrint(buf);
    }
    void info(const char* s) {
        std::string line = "  -- ";
        line += s;
        line += "\n";
        SelftestPrint(line.c_str());
    }
};

// ---------- 测试夹具 ----------
std::string KimiBody100_38() {
    return R"({"usage":{"limit":100,"remaining":62,"resetTime":"2026-09-08T08:00:00Z"},
              "limits":[{"window":{"duration":300,"timeUnit":"TIME_UNIT_MINUTE"},
                         "detail":{"limit":100,"remaining":81,
                                   "resetTime":"2026-09-05T12:00:00Z"}}]})";
}
std::string KimiBodyOnlyUsage() {
    return R"({"usage":{"limit":50,"used":38}})";
}
std::string DsBodyDoubleCurrency() {
    return R"({"is_available":true,"balance_infos":[
        {"currency":"CNY","total_balance":"110.00","granted_balance":"10.00","topped_up_balance":"100.00"},
        {"currency":"USD","total_balance":"5.50"}]})";
}
// GLM monitor/quota/limit 真机响应（2026-09-12 探针导出,experiments/glm_probe/ 原样锁定）
std::string GlmBodyReal() {
    return R"({"code":200,"msg":"Operation successful","data":{"limits":[
        {"type":"CREDIT_LIMIT","unit":3,"number":5,"usage":12000,"currentValue":4,
         "remaining":11995,"percentage":1,"nextResetTime":1789161139635},
        {"type":"CREDIT_LIMIT","unit":6,"number":1,"usage":60000,"currentValue":4,
         "remaining":59995,"percentage":1,"nextResetTime":1789747459993}],
        "level":"pro"},"success":true})";
}
// 旧社区形态（2026-09 前样本:TOKENS_LIMIT/TIME_LIMIT）,解析器保留兼容分支
std::string GlmBodyLegacy() {
    return R"({"code":200,"msg":"操作成功","success":true,"data":{"level":"pro","limits":[
        {"type":"TIME_LIMIT","percentage":7,"usage":1000,"currentValue":72,"remaining":928},
        {"type":"TOKENS_LIMIT","percentage":44},
        {"type":"TOKENS_LIMIT","percentage":53}]}})";
}
// ParseResult → 展示用快照（详情/显示模型输入）
ProviderSnapshot SnapFromParse(const ParseResult& pr, const char* id) {
    ProviderSnapshot s;
    s.provider_id = id;
    s.account_id = id;
    s.status = FetchStatus::Ok;
    s.last_success_at_utc = NowUnix();
    s.windows = pr.windows;
    s.balances = pr.balances;
    return s;
}

// ---- 账户视图夹具：默认四账户（K/C/D/G 序，默认别名）----
std::vector<AccountConfig> FixtureAccounts() {
    AppConfig c;
    c.accounts = AppConfig::Defaults();
    return c.accounts;
}
std::vector<AccountView> ViewsOf(const std::vector<AccountConfig>& accs,
                                 const ProviderSnapshot* snaps /*4 个，同序*/) {
    std::vector<AccountView> out;
    for (size_t i = 0; i < accs.size(); ++i) out.push_back({&accs[i], &snaps[i]});
    return out;
}
ProviderSnapshot UnconfSnap(AccountType t) {
    ProviderSnapshot s;
    s.provider_id = ProviderIdOf(t);
    s.account_id = ProviderIdOf(t);
    return s;
}

// ---------- 额度计算（§6/§13.1） ----------
void TestComputePercent(T& t) {
    QuotaWindow w;
    // limit=100 used=38 → 剩余 62%，方向不能反转
    ComputePercent(CountTriple{true, true, false, 100, 38, 0}, w);
    t.check(w.availability == Availability::Known && w.remaining_percent == 62,
            "percent: limit100 used38 → 62%");
    // 只给 remaining+limit
    w = QuotaWindow{};
    ComputePercent(CountTriple{true, false, true, 100, 0, 62}, w);
    t.check(w.remaining_percent == 62 && w.availability == Availability::Known,
            "percent: 仅 remaining+limit 可计算");
    // 0 < 剩余 < 1% → tiny_positive（不可显示 0%）
    w = QuotaWindow{};
    ComputePercent(CountTriple{true, false, true, 1000, 0, 3}, w);
    t.check(w.tiny_positive && w.remaining_percent == 0, "percent: 0.3% → <1%");
    // 明确耗尽 → 0%
    w = QuotaWindow{};
    ComputePercent(CountTriple{true, true, false, 100, 100, 0}, w);
    t.check(!w.tiny_positive && w.remaining_percent == 0, "percent: 耗尽 → 0%");
    // limit=0 无业务定义 → Unknown（不当无限/耗尽）
    w = QuotaWindow{};
    ComputePercent(CountTriple{true, true, false, 0, 10, 0}, w);
    t.check(w.availability == Availability::Unknown, "percent: limit=0 → 未知");
    // 矛盾值（used 与 remaining 对不上）→ Invalid
    w = QuotaWindow{};
    ComputePercent(CountTriple{true, true, true, 100, 10, 60}, w);
    t.check(w.availability == Availability::Invalid, "percent: 矛盾值 → 异常");
    // 负 used → Invalid
    w = QuotaWindow{};
    ComputePercent(CountTriple{true, true, false, 100, -5, 0}, w);
    t.check(w.availability == Availability::Invalid, "percent: 负已用 → 异常");
    // 剩余大于上限 → Invalid（不得直接显示正常百分比）
    w = QuotaWindow{};
    ComputePercent(CountTriple{true, false, true, 100, 0, 200}, w);
    t.check(w.availability == Availability::Invalid, "percent: 剩余>上限 → 异常");
    // 使用量略超限 → 显示剩余 0（不显示负数）
    w = QuotaWindow{};
    ComputePercent(CountTriple{true, true, false, 100, 105, 0}, w);
    t.check(w.remaining_percent == 0 && w.availability == Availability::Known,
            "percent: 已用>限(余量 clamp 0)");
}

// ---------- Kimi 解析 ----------
void TestKimiParse(T& t) {
    int64_t now = NowUnix();
    auto r = ParseKimiResponse(KimiBody100_38(), now, NowMono());
    t.check(r.ok && r.windows.size() == 2, "kimi: usage+limits 解析出两个窗口");
    const QuotaWindow* wk = nullptr;
    const QuotaWindow* wr = nullptr;
    for (const auto& w : r.windows) {
        if (w.stable_key == "kimi_weekly") wk = &w;
        if (w.stable_key == "kimi_rolling_18000s") wr = &w;
    }
    t.check(wk && wk->label == "7d余" && wk->period_kind == PeriodKind::Weekly &&
                wk->remaining_percent == 62,
            "kimi: 顶层 usage → 7d余 62%");
    t.check(wk && wk->has_reset, "kimi: 重置时间已解析");
    t.check(wr && wr->label == "5h余" && wr->duration_seconds == 18000 &&
                wr->remaining_percent == 81,
            "kimi: limits[].detail → 5h余 81%");
    t.check(r.completeness == std::string("full"), "kimi: completeness=full");

    // 只有周额度：5h 与月池均不复制/不猜测
    auto r2 = ParseKimiResponse(KimiBodyOnlyUsage(), now, NowMono());
    t.check(r2.ok && r2.windows.size() == 1 &&
                r2.windows[0].stable_key == "kimi_weekly",
            "kimi: 仅 usage → 只返回周窗口");
    t.check(r2.completeness == std::string("partial"), "kimi: completeness=partial");

    // 缺计数/非法值：窗口 Unknown/Invalid 而非崩溃
    auto r3 = ParseKimiResponse(R"({"usage":{"resetTime":"2026-09-08T08:00:00Z"}})", now,
                                NowMono());
    t.check(r3.ok && r3.windows.empty(), "kimi: 无计数 → 空窗口（未知）");
    auto r4 = ParseKimiResponse(
        R"({"usage":{"limit":0,"used":10},"limits":[{"window":{"duration":60,"timeUnit":"TIME_UNIT_MINUTE"},"detail":{"limit":100,"remaining":-1}}]})",
        now, NowMono());
    t.check(r4.ok && r4.windows.size() == 2, "kimi: limit=0/负剩余 不使解析失败");

    // 重置时间过去：不自动恢复 100%（本地不做"到期重算"）
    auto r5 = ParseKimiResponse(
        R"({"usage":{"limit":100,"remaining":62,"resetTime":"2020-01-01T00:00:00Z"}})",
        now, NowMono());
    t.check(r5.ok && r5.windows[0].remaining_percent == 62 &&
                r5.windows[0].has_reset,
            "kimi: 重置已过 → 显示原剩余，不自动变 100%");

    // 未识别的新结构 → 未知周期，不自动套用周/月
    auto r6 = ParseKimiResponse(
        R"({"limits":[{"window":{"duration":7,"timeUnit":"TIME_UNIT_FORTNIGHT"},
                        "detail":{"limit":10,"remaining":3}}]})",
        now, NowMono());
    t.check(r6.ok && !r6.windows.empty() &&
                r6.windows[0].period_kind == PeriodKind::Other &&
                r6.windows[0].label == "未知周期",
            "kimi: 未知时间单位 → 未知周期");

    // 纳秒精度 ISO 8601
    auto ts = ParseIso8601Utc("2026-09-08T08:00:00.123456789Z");
    t.check(ts.has_value() && *ts == ParseIso8601Utc("2026-09-08T08:00:00Z").value_or(0),
            "time: 纳秒精度截断到秒");
    t.check(!ParseIso8601Utc("2026-13-99T00:00:00Z").has_value() &&
                !ParseIso8601Utc("not-a-date").has_value(),
            "time: 非法时间 → nullopt（不使请求失败）");
    // 带时区偏移
    auto tz = ParseIso8601Utc("2026-09-08T16:00:00+08:00");
    t.check(tz.has_value() && *tz == ParseIso8601Utc("2026-09-08T08:00:00Z").value_or(-1),
            "time: +08:00 偏移换算正确");
}

// ---------- DeepSeek ----------
void TestDeepSeekParse(T& t) {
    int64_t now = NowUnix();
    auto r = ParseDeepSeekResponse(DsBodyDoubleCurrency(), now, NowMono());
    t.check(r.ok && r.balances.size() == 2, "ds: 双币种分别列出");
    t.check(r.balances[0].currency == "CNY" && r.balances[1].currency == "USD",
            "ds: 币种保序且不合并");
    // 总额 110 已含赠金 10+充值 100：卡片只出现 110，不出现相加结果 220
    ProviderSnapshot ds_snap = SnapFromParse(r, kProviderDeepSeek);
    auto accs_ds = FixtureAccounts();
    accs_ds[2].type = AccountType::Deepseek; // 卡片序：K/C/D/G → ds 在 [2]
    auto cards_ds = BuildDetailCards({{&accs_ds[2], &ds_snap}}, now, 300);
    std::wstring ds_vals;
    for (const auto& cd : cards_ds)
        for (const auto& rw : cd.rows) ds_vals += rw.value_text + L"|";
    t.check(ds_vals.find(L"¥110.00") != std::wstring::npos &&
                ds_vals.find(L"220") == std::wstring::npos,
            "ds: 总额 110，不把赠金/充值再加一遍");
    // is_available=false：金额保留且标注不可调用，不解析成密钥错误
    auto r2 = ParseDeepSeekResponse(
        R"({"is_available":false,"balance_infos":[{"currency":"CNY","total_balance":"8.00"}]})",
        now, NowMono());
    t.check(r2.ok && r2.balances[0].has_total &&
                r2.balances[0].is_available.has_value() && !*r2.balances[0].is_available,
            "ds: is_available=false 与金额独立保存");
    ProviderSnapshot ds2 = SnapFromParse(r2, kProviderDeepSeek);
    auto cards_ds2 = BuildDetailCards({{&accs_ds[2], &ds2}}, now, 300);
    std::wstring ds2_vals;
    for (const auto& cd : cards_ds2)
        for (const auto& rw : cd.rows) ds2_vals += rw.value_text + L"|";
    std::wstring ds2_note;
    for (const auto& cd : cards_ds2) ds2_note += cd.note + L"|";
    t.check(ds2_vals.find(L"¥8.00") != std::wstring::npos &&
                ds2_note.find(L"不可调用") != std::wstring::npos,
            "ds: 卡片保留金额并标注不可调用");
    // 非法金额（指数/超长）
    auto r3 = ParseDeepSeekResponse(
        R"({"balance_infos":[{"currency":"CNY","total_balance":"1e5"},
                              {"currency":"USD","total_balance":"99999999999999999999999999"}]})",
        now, NowMono());
    t.check(r3.ok && r3.balances.size() == 2 && !r3.balances[0].has_total &&
                r3.balances[0].availability_invalid && !r3.balances[1].has_total,
            "ds: 非法金额 → 标记不可用，不崩溃");
    // 空数组 → ok=partial
    auto r4 = ParseDeepSeekResponse(R"({"is_available":true,"balance_infos":[]})", now,
                                    NowMono());
    t.check(r4.ok && r4.completeness == std::string("partial") && r4.balances.empty(),
            "ds: 空数组 → partial");
    // 缺字段 → 结构不兼容
    auto r5 = ParseDeepSeekResponse(R"({"foo":1})", now, NowMono());
    t.check(!r5.ok && r5.protocol_error, "ds: 结构不兼容 → protocol_error");
}

// ---------- GLM 解析（monitor/quota/limit,2026-09-12 真机锁定） ----------
void TestGlmParse(T& t) {
    int64_t now = NowUnix();
    // 真机样本：两窗 CREDIT_LIMIT,带绝对点数与毫秒重置时间
    auto r = ParseGlmResponse(GlmBodyReal(), now, NowMono());
    t.check(r.ok && !r.protocol_error && r.windows.size() == 2,
            "glm: 真机样本解析两窗口");
    const QuotaWindow* h5 = nullptr;
    const QuotaWindow* week = nullptr;
    for (const auto& w : r.windows) {
        if (w.stable_key == "glm_5h") h5 = &w;
        if (w.stable_key == "glm_week") week = &w;
    }
    // (unit=3,number=5) → 5h 窗：计数 12000/4/11995 → 剩余 99%
    t.check(h5 && h5->label == "5h余" && h5->duration_seconds == 18000 &&
                h5->period_kind == PeriodKind::Rolling && h5->has_limit &&
                h5->limit == 12000 && h5->used == 4 && h5->remaining == 11995 &&
                h5->remaining_percent == 99 && h5->availability == Availability::Known,
            "glm: (3,5) → 5h余 99%（计数口径）");
    // 毫秒 nextResetTime 换算为秒
    t.check(h5 && h5->has_reset && h5->reset_at_utc == 1789161139,
            "glm: 毫秒重置时间 → 秒");
    // (unit=6,number=1) → 周窗：60000/4/59995 → 99%,重置 ≈7 天后
    t.check(week && week->label == "7d余" && week->duration_seconds == 604800 &&
                week->remaining_percent == 99 && week->limit == 60000 &&
                week->reset_at_utc == 1789747459,
            "glm: (6,1) → 7d余 99% + 重置时间");
    t.check(r.completeness == std::string("full"), "glm: 5h+周齐备 → full");

    // 旧社区形态（TOKENS_LIMIT/TIME_LIMIT）保持兼容
    auto legacy = ParseGlmResponse(GlmBodyLegacy(), now, NowMono());
    t.check(legacy.ok && legacy.windows.size() == 3, "glm: 旧形态兼容（TOKENS/TIME_LIMIT）");
    const QuotaWindow* lw = nullptr;
    const QuotaWindow* lm = nullptr;
    for (const auto& w : legacy.windows) {
        if (w.stable_key == "glm_week") lw = &w;
        if (w.stable_key == "glm_month") lm = &w;
    }
    t.check(lw && lw->used_percent_raw == 53 && lw->remaining_percent == 47 && !lw->has_limit,
            "glm: 旧形态 TOKENS_LIMIT → 7d余百分比口径");
    t.check(lm && lm->label == "月余" && lm->period_kind == PeriodKind::Monthly &&
                lm->limit == 1000 && lm->remaining_percent == 92,
            "glm: 旧形态 TIME_LIMIT → 月余（MCP 次数）");
    t.check(legacy.completeness == std::string("full"), "glm: 旧形态双 token 窗口 → full");

    // 未知窗口时长组合 → 仅详情,不猜周期,不计入 full
    auto odd = ParseGlmResponse(
        R"({"code":200,"success":true,"data":{"limits":[
              {"type":"CREDIT_LIMIT","unit":4,"number":2,"usage":100,"currentValue":0,
               "remaining":100,"percentage":0}]}})",
        now, NowMono());
    t.check(odd.ok && odd.windows.size() == 1 &&
                odd.windows[0].label == "未知周期" &&
                odd.windows[0].period_kind == PeriodKind::Other &&
                odd.completeness == std::string("partial"),
            "glm: 未知 unit/number → 未知周期 + partial");

    // 信封失败不是结构问题：带出服务端的 code/msg,并按 code 分性质（鉴权类/瞬态）
    auto bad = ParseGlmResponse(R"({"code":401,"msg":"unauthorized","success":false,"data":{}})",
                                now, NowMono());
    t.check(!bad.ok && !bad.protocol_error && bad.failure == ParseFailure::ServerAuth &&
                bad.server_code == "401" && bad.server_msg == "unauthorized",
            "glm: 信封 code 401 → 鉴权失败（非结构不兼容）,带出 code/msg");
    // 2026-12-03 真机实测（同端点对照请求）：伪造 Key → 1000;不带 Authorization → 1001
    auto badkey = ParseGlmResponse(R"({"code":1000,"msg":"身份验证失败。","success":false})",
                                   now, NowMono());
    auto noauth = ParseGlmResponse(
        R"({"code":1001,"msg":"Header中未收到Authorization参数，无法进行身份验证。","success":false})",
        now, NowMono());
    t.check(!badkey.ok && badkey.failure == ParseFailure::ServerAuth &&
                badkey.server_code == "1000" && badkey.server_msg == "身份验证失败。" &&
                noauth.failure == ParseFailure::ServerAuth && noauth.server_code == "1001",
            "glm: 真机 1000（伪造 Key）/ 1001（缺 Authorization）→ 鉴权失败");
    // 其余 code（限流/内部错误/未知码）→ 瞬态：调度器退避重试而非停机
    auto busy = ParseGlmResponse(
        R"({"code":1302,"msg":"您的账户已达到速率限制，请您控制请求频率","success":false})",
        now, NowMono());
    auto unknown = ParseGlmResponse(R"({"code":987654,"success":false})", now, NowMono());
    auto noflag = ParseGlmResponse(R"({"code":500,"msg":"内部错误"})", now, NowMono());
    t.check(!busy.ok && !busy.protocol_error && busy.failure == ParseFailure::ServerTransient &&
                busy.server_code == "1302" &&
                busy.server_msg.find("速率限制") != std::string::npos && !unknown.ok &&
                unknown.failure == ParseFailure::ServerTransient && unknown.server_msg.empty() &&
                noflag.failure == ParseFailure::ServerTransient && noflag.server_code == "500",
            "glm: 非鉴权 code（含未知码 / 缺 success 字段）→ 瞬态失败");
    // code 为数字串（官方模型 API 错误体的形态）同样按数值分性质
    auto strcode = ParseGlmResponse(
        R"({"code":"1003","msg":"Authentication Token 已过期，请重新生成/获取","success":false})",
        now, NowMono());
    t.check(strcode.failure == ParseFailure::ServerAuth && strcode.server_code == "1003",
            "glm: 数字串 code 按数值分性质");
    // 服务端文案整形：控制字符换空格（日志按行落盘）,超长按 UTF-8 边界截断
    std::string repeat;
    for (int i = 0; i < 120; ++i) repeat += "错"; // 360 字节
    auto dirty = ParseGlmResponse(
        "{\"code\":1305,\"msg\":\"a\\nb\\t" + repeat + "\",\"success\":false}", now, NowMono());
    t.check(dirty.failure == ParseFailure::ServerTransient &&
                dirty.server_msg.starts_with("a b ") &&
                dirty.server_msg.find_first_of("\r\n\t") == std::string::npos &&
                dirty.server_msg.size() <= 200 &&
                WideToUtf8(Utf8ToWide(dirty.server_msg)) == dirty.server_msg,
            "glm: 服务端文案去控制字符、超长按 UTF-8 边界截断");
    // 成功信封但缺 limits / 全窗口越界 → 仍是结构不兼容（protocol_error）
    auto nolimits = ParseGlmResponse(R"({"code":200,"success":true,"data":{}})", now, NowMono());
    t.check(!nolimits.ok && nolimits.protocol_error, "glm: 缺 limits → 结构不兼容");
    auto oob = ParseGlmResponse(
        R"({"code":200,"success":true,"data":{"limits":[{"type":"TOKENS_LIMIT","percentage":144}]}})",
        now, NowMono());
    t.check(!oob.ok && oob.protocol_error, "glm: 全窗口百分比越界 → 结构不兼容");

    // 快照往返：计数与重置时间都保留
    ProviderSnapshot snap = SnapFromParse(r, kProviderGlm);
    std::string j = SnapshotJson::Dump(snap);
    ProviderSnapshot back;
    bool rt = SnapshotJson::Parse(j, back) && back.windows.size() == 2;
    const QuotaWindow* back_week = nullptr;
    const QuotaWindow* back_5h = nullptr;
    if (rt) {
        for (const auto& w : back.windows) {
            if (w.stable_key == "glm_week") back_week = &w;
            if (w.stable_key == "glm_5h") back_5h = &w;
        }
    }
    t.check(rt && back_5h && back_5h->remaining == 11995 && back_5h->reset_at_utc == 1789161139 &&
                back_week && back_week->limit == 60000 && back_week->remaining_percent == 99,
            "glm: 快照序列化往返保留字段");
}

// ---------- JSON 有界拒绝 ----------
void TestJsonBounds(T& t) {
    std::string err;
    t.check(!JsonParse("{", &err), "json: 截断对象拒绝");
    // 嵌套超 16
    std::string deep;
    for (int i = 0; i < 20; ++i) deep += "[";
    deep += "0";
    for (int i = 0; i < 20; ++i) deep += "]";
    t.check(!JsonParse(deep, &err), "json: 深度>16 拒绝");
    t.check(JsonParse("[1,2,[3,[4]]]").get() != nullptr, "json: 浅嵌套正常");
    // 字符串超 32KiB
    std::string huge = "\"";
    huge.append(34 * 1024, 'a');
    huge += "\"";
    t.check(!JsonParse(huge, &err), "json: 34KiB 字符串拒绝");
}

// ---------- 金额十进制 ----------
void TestMoney(T& t) {
    Decimal d = ParseDecimal("123.45");
    t.check(d.valid && d.unit == 12345 && d.scale == 2, "decimal: 123.45");
    Decimal neg = ParseDecimal("-0.001");
    t.check(neg.valid && neg.neg && neg.unit == 1 && neg.scale == 3, "decimal: -0.001");
    t.check(!ParseDecimal("abc").valid && !ParseDecimal("1e5").valid &&
                !ParseDecimal("").valid,
            "decimal: 非法输入 invalid");
    // 精度不丢：0.1+0.2 语义用定点
    Decimal a = ParseDecimal("0.1"), b = ParseDecimal("0.2");
    int32_t s = MaxScale(a, b);
    int64_t sum = Rescale(a, s).unit + Rescale(b, s).unit;
    t.check(sum == 3 && s == 1, "decimal: 0.1+0.2 → 3（无浮点误差）");
    // FormatMoney：0 < 值 < 0.01 → "<¥0.01"
    Decimal tiny = ParseDecimal("0.004");
    t.check(FormatMoney(tiny, "CNY") == "<¥0.01", "money: 0.004 → <¥0.01");
    t.check(FormatMoney(ParseDecimal("23.48"), "CNY") == "¥23.48", "money: ¥23.48");
    t.check(FormatMoney(ParseDecimal("5.5"), "USD") == "$5.50", "money: $5.50");
    t.check(FormatMoney(ParseDecimal("12.3"), "EUR") == "€12.30", "money: €12.30");
    // 未知币种保留代码，不默认人民币
    t.check(FormatMoney(ParseDecimal("7"), "JPY") == "JPY 7.00", "money: 未知币种用代码");
    // 比较：0.004 为正
    Decimal zero{};
    zero.valid = true;
    t.check(CompareDecimal(tiny, zero) > 0, "money: 0.004 > 0（不误判为空）");
}

// ---------- 显示模型 ----------
void TestDisplayModel(T& t) {
    DisplayOptions opt;
    int64_t now = NowUnix(), mono = NowMono();
    auto accs = FixtureAccounts(); // K/C/D/G，默认别名

    // 未配置 → 各别名 + 「待配置」
    ProviderSnapshot snaps_unc[4] = {UnconfSnap(AccountType::Kimi),
                                     UnconfSnap(AccountType::Codex),
                                     UnconfSnap(AccountType::Deepseek),
                                     UnconfSnap(AccountType::Glm)};
    auto m0 = BuildDisplayModel(ViewsOf(accs, snaps_unc), opt, now, mono, 300);
    std::wstring flat0;
    for (const auto& line : m0.lines)
        for (const auto& sg : line) flat0 += sg.text;
    t.check(flat0.find(L"Kimi Code 待配置") != std::wstring::npos &&
                flat0.find(L"DeepSeek 待配置") != std::wstring::npos &&
                flat0.find(L"Codex 待配置") != std::wstring::npos &&
                flat0.find(L"GLM 待配置") != std::wstring::npos,
            "display: 未配置 → 别名 + 待配置");

    // 测试夹具数据 → 周余 62% + 5h余 81%（此前滚动 key 前缀 bug 的回归测试）
    ProviderSnapshot k = MakeKimiTestSnapshot(now);
    ProviderSnapshot d = MakeDeepSeekTestSnapshot(now);
    ProviderSnapshot c = MakeCodexTestSnapshot(now);
    ProviderSnapshot g = MakeGlmTestSnapshot(now);
    k.from_cache = false;
    d.from_cache = false;
    c.from_cache = false;
    g.from_cache = false;
    ProviderSnapshot snaps[4] = {k, c, d, g};
    auto m1 = BuildDisplayModel(ViewsOf(accs, snaps), opt, now, mono, 300);
    std::wstring flat;
    for (const auto& line : m1.lines)
        for (const auto& sg : line) flat += sg.text;
    t.check(flat.find(L"62%") != std::wstring::npos, "display: 7d余 62% 出现");
    t.check(flat.find(L"5h") != std::wstring::npos && flat.find(L"81%") != std::wstring::npos,
            "display: 5h余 81% 出现（rolling 前缀匹配）");
    t.check(flat.find(L"¥23.48") != std::wstring::npos, "display: DeepSeek ¥23.48 出现");
    t.check(flat.find(L"5h余 70%") != std::wstring::npos &&
                flat.find(L"7d余 45%") != std::wstring::npos,
            "display: Codex/GLM 5h/7d 百分比出现");
    t.check(flat.find(L"月余") == std::wstring::npos,
            "display: GLM 月度 MCP 不出现在常驻");

    // 多账户：同类型两张卡（别名区分）各自成行
    auto accs2 = accs;
    AccountConfig extra = accs2[0];
    extra.id = "acc9";
    extra.alias = "备用 Kimi";
    std::vector<AccountView> views2 = ViewsOf(accs2, snaps);
    views2.push_back({&extra, &k});
    auto m3 = BuildDisplayModel(views2, opt, now, mono, 300);
    t.check(m3.lines.size() == 5, "multi: 5 账户 → 5 行");
    std::wstring flat3;
    for (const auto& line : m3.lines)
        for (const auto& sg : line) flat3 += sg.text;
    t.check(flat3.find(L"备用 Kimi") != std::wstring::npos &&
                flat3.find(L"Kimi Code") != std::wstring::npos,
            "multi: 别名作为行名（同类型多卡并存）");

    // 网络异常且有旧值 → †
    auto k2 = k;
    k2.status = FetchStatus::Offline;
    k2.error_text = "网络异常";
    ProviderSnapshot snaps2[4] = {k2, c, d, g};
    auto m2 = BuildDisplayModel(ViewsOf(accs, snaps2), opt, now, mono, 300);
    std::wstring flat2;
    for (const auto& line : m2.lines)
        for (const auto& sg : line) flat2 += sg.text;
    t.check(flat2.find(L"†") != std::wstring::npos, "display: 旧值带 †");

    // ---------- 详情仪表盘卡片（BuildDetailCards） ----------
    auto cards = BuildDetailCards(ViewsOf(accs, snaps), now, 300);
    t.check(cards.size() == 4, "cards: 四账户各一卡");
    t.check(cards[0].badge == L'K' && cards[1].badge == L'C' && cards[2].badge == L'D' &&
                cards[3].badge == L'G',
            "cards: 卡序=视图序（徽章 K/C/D/G）");
    t.check(cards[0].title == L"Kimi Code" && cards[0].account_id == "kimi" &&
                cards[0].uses_api_key && !cards[1].uses_api_key,
            "cards: 标题=别名；uses_api_key 区分 codex 免密");
    t.check(!cards[0].subtitle.empty() && cards[1].subtitle.find(L"ChatGPT") !=
                                              std::wstring::npos,
            "cards: 副标题=类型说明");
    // Kimi 行序：5h 在前、周(7d)在后（与常驻显示同序）
    t.check(cards[0].rows.size() >= 2 && cards[0].rows[0].value_text == L"81%" &&
                cards[0].rows[1].value_text == L"62%",
            "cards: Kimi 5h 行先于 7d 行（值 81%/62%）");
    // Kimi 注解：月池未获取
    t.check(cards[0].note.find(L"会员月额度：未获取") != std::wstring::npos,
            "cards: 月池默认未获取（不宣称完整支持）");
    // Codex 百分比口径：环比例存在
    t.check(cards[1].rows.size() >= 2 && cards[1].rows[0].ring_percent >= 0,
            "cards: Codex 行带状态环比例");
    // DeepSeek 金额行：无比例语义（轨道环），值=FormatMoney
    t.check(cards[2].rows.size() == 1 && cards[2].rows[0].value_text == L"¥23.48" &&
                cards[2].rows[0].ring_percent < 0,
            "cards: DeepSeek 金额行 ¥23.48 无比例环");
    // 到期倒计时：5h 窗分钟粒度（夹具 reset=now+2h → "还有 2小时"）；7d 小时粒度
    t.check(cards[0].rows.size() >= 2 &&
                cards[0].rows[0].reset_text.find(L"还有 2小时") != std::wstring::npos,
            "cards: 5h 窗口到期倒计时（分钟粒度）");
    t.check(cards[0].rows[1].reset_text.find(L"还有 3天") != std::wstring::npos,
            "cards: 7d 窗口到期倒计时（小时粒度）");
    // 未配置卡：显示引导 + 控制台链接
    ProviderSnapshot uncs[4] = {UnconfSnap(AccountType::Kimi), UnconfSnap(AccountType::Codex),
                                UnconfSnap(AccountType::Deepseek),
                                UnconfSnap(AccountType::Glm)};
    auto cards_unc = BuildDetailCards(ViewsOf(accs, uncs), now, 300);
    t.check(cards_unc[0].unconfigured && cards_unc[0].console_url != nullptr,
            "cards: Kimi 未配置 → 引导 + 控制台链接");
    t.check(cards_unc[1].unconfigured && cards_unc[1].console_url != nullptr,
            "cards: Codex 未配置 → 引导（令牌由 CLI 维护）+ 用量面板链接");
    // 凭证失效：状态色 Bad + 状态文本
    auto k_bad = k;
    k_bad.status = FetchStatus::AuthError;
    ProviderSnapshot snaps_bad[4] = {k_bad, c, d, g};
    auto cards_bad = BuildDetailCards(ViewsOf(accs, snaps_bad), now, 300);
    t.check(cards_bad[0].status_tone == DetailTone::Bad &&
                cards_bad[0].status_text == Utf8ToWide(FetchStatusText(FetchStatus::AuthError)),
            "cards: 凭证失效 → Bad 状态");
    // 到期未知（无重置时间）
    auto k_noreset = k;
    for (auto& w : k_noreset.windows) w.has_reset = false;
    ProviderSnapshot snaps_nr[4] = {k_noreset, c, d, g};
    auto cards_nr = BuildDetailCards(ViewsOf(accs, snaps_nr), now, 300);
    t.check(!cards_nr[0].rows.empty() &&
                cards_nr[0].rows[0].reset_text.find(L"到期未知") != std::wstring::npos,
            "cards: 无重置时间 → 到期未知");
}

// ---------- 配置账户模型（v1 迁移 / v2 往返） ----------
void TestConfigAccounts(T& t) {
    // v1 → v2：无 accounts 键时按旧平铺字段迁移（show_* → card_visible，cred_rev_* → 账户）
    std::string v1 =
        R"({"config_version":1,"display":{"mode":3,"two_lines":true,"show_kimi":true,)"
        R"("show_deepseek":false,"show_codex":true,"show_glm":true},)"
        R"("query":{"interval_sec":300},"notify":{"enabled":false},)"
        R"("first_run_done":true,"cred_rev_kimi":3,"cred_rev_deepseek":5,"cred_rev_glm":2})";
    AppConfig c;
    t.check(ConfigIo::Load(v1, c), "config: v1 解析成功");
    t.check(c.accounts.size() == 4, "config: v1 迁移出 4 个默认账户");
    bool ok_order = c.accounts.size() == 4 &&
                    c.accounts[0].id == "kimi" && c.accounts[1].id == "codex" &&
                    c.accounts[2].id == "deepseek" && c.accounts[3].id == "glm";
    t.check(ok_order, "config: 迁移顺序=K/C/D/G");
    t.check(c.accounts[0].cred_rev == 3 && c.accounts[2].cred_rev == 5 &&
                c.accounts[3].cred_rev == 2 && c.accounts[1].cred_rev == 1,
            "config: cred_rev 平铺字段迁移到各账户（codex 恒 1）");
    t.check(c.accounts[0].card_visible && !c.accounts[2].card_visible,
            "config: show_* → card_visible");
    t.check(c.accounts[0].enabled && c.accounts[0].alias == std::string("Kimi Code"),
            "config: 迁移账户默认启用 + 默认别名");

    // v2 往返：账户增删/别名/开关在 Dump→Load 后保留
    c.account_seq = 9;
    AccountConfig a;
    a.id = "acc9";
    a.type = AccountType::Codex;
    a.alias = "某某某的 codex";
    a.enabled = false;
    a.card_visible = false;
    a.cred_rev = 1;
    c.accounts.push_back(a);
    AppConfig back;
    t.check(ConfigIo::Load(ConfigIo::Dump(c), back), "config: v2 往返解析成功");
    t.check(back.accounts.size() == 5 && back.account_seq == 9, "config: 账户列表往返保留");
    const AccountConfig* pa = back.FindAccount("acc9");
    t.check(pa && pa->alias == "某某某的 codex" && !pa->enabled && !pa->card_visible &&
                pa->type == AccountType::Codex && pa->cred_rev == 1,
            "config: 别名/开关/类型往返一致");
    AppConfig back2;
    t.check(ConfigIo::Load(ConfigIo::Dump(back), back2) &&
                back2.FindAccount("acc9") && back2.accounts.size() == 5,
            "config: 重复往返稳定（codex cred_rev 恒 1）");
}

// ---------- ui_layout 纯逻辑（2026-09-18 从 tray_ui 抽出） ----------
void TestUiLayout(T& t) {
    using ui::HitW;
    auto rc = [](int l, int tp, int r, int b) { return RECT{l, tp, r, b}; };

    // 滑杆：端点/中点/越界钳制（rc=10..210，96dpi 内缩 7 → 轨道 17..203）
    RECT slider = rc(10, 0, 210, 20);
    t.check(ui::SliderValueFrom(slider, 60, 3600, 17, 96) == 60 &&
                ui::SliderValueFrom(slider, 60, 3600, 203, 96) == 3600,
            "slider: 端点取 vmin/vmax");
    t.check(ui::SliderValueFrom(slider, 60, 3600, 110, 96) == 1830,
            "slider: 中点对半（93/186 轨道）");
    t.check(ui::SliderValueFrom(slider, -200, 200, 0, 96) == -200 &&
                ui::SliderValueFrom(slider, -200, 200, 500, 96) == 200,
            "slider: 越界钳到端点");
    t.check(ui::SliderValueFrom(rc(0, 0, 8, 20), 60, 3600, 4, 96) == 60,
            "slider: 轨道退化返回 vmin");
    t.check(ui::SliderValueFrom(slider, 60, 3600, 24, 192) == 60 &&
                ui::SliderValueFrom(slider, 60, 3600, 196, 192) == 3600,
            "slider: 高 DPI 内缩换算正确");

    // 动态卡片拖拽排序（F3 升级）：预览排列 / 网格槽位判定 / 间隙滞回 / 临界阻尼弹簧 / 橡皮筋
    {
        auto ord_fwd = ui::BuildDragOrder(4, 0, 2);
        auto ord_bwd = ui::BuildDragOrder(4, 3, 1);
        auto ord_same = ui::BuildDragOrder(3, 1, 1);
        auto ord_clamp = ui::BuildDragOrder(3, 0, 99);
        t.check(ord_fwd == (std::vector<int>{1, 2, 0, 3}),
                "drag: BuildDragOrder 后移（0→2）与 MoveVisibleInVector 同构");
        t.check(ord_bwd == (std::vector<int>{0, 3, 1, 2}),
                "drag: BuildDragOrder 前移（3→1）正确");
        t.check(ord_same == (std::vector<int>{0, 1, 2}) &&
                    ord_clamp == (std::vector<int>{1, 2, 0}),
                "drag: BuildDragOrder 原位不变、越界钳至末位");
    }
    // 2x2 网格（两列 0..200 / 216..416，两行 0..120 / 136..256，间隙 16px）
    std::vector<RECT> grid4 = {rc(0, 0, 200, 120), rc(216, 0, 416, 120),
                               rc(0, 136, 200, 256), rc(216, 136, 416, 256)};
    t.check(ui::ComputeGridDragSlot({100, 60}, 3, grid4) == 0 &&
                ui::ComputeGridDragSlot({300, 60}, 0, grid4) == 1 &&
                ui::ComputeGridDragSlot({80, 200}, 0, grid4) == 2 &&
                ui::ComputeGridDragSlot({320, 200}, 0, grid4) == 3,
            "drag: 2x2 网格落入任意卡片即精确命中对应槽位（含左下卡左半）");
    t.check(ui::ComputeGridDragSlot({208, 60}, 0, grid4) == 0 &&
                ui::ComputeGridDragSlot({208, 60}, 1, grid4) == 1,
            "drag: 同行水平间隙保持当前目标（滞回防抖）");
    t.check(ui::ComputeGridDragSlot({100, 128}, 0, grid4) == 0 &&
                ui::ComputeGridDragSlot({100, 128}, 2, grid4) == 2,
            "drag: 行间垂直间隙保持紧邻当前目标（滞回防抖）");
    t.check(ui::ComputeGridDragSlot({320, -20}, 0, grid4) == 1 &&
                ui::ComputeGridDragSlot({80, 300}, 0, grid4) == 2 &&
                ui::ComputeGridDragSlot({320, 300}, 0, grid4) == 3,
            "drag: 越出网格上下界按就近列归入首/末行");
    // 2 列 3 卡（奇数右下角为空）：拖到右下空位应归入末槽 2
    std::vector<RECT> grid3 = {rc(0, 0, 200, 120), rc(216, 0, 416, 120),
                               rc(0, 136, 200, 256)};
    t.check(ui::ComputeGridDragSlot({320, 200}, 0, grid3) == 2 &&
                ui::ComputeGridDragSlot({320, 300}, 0, grid3) == 2,
            "drag: 2 列奇数卡拖到右下空位归入末槽");
    // 单列三卡（检查器展开/窄窗）：不再受卡内左右半干扰
    std::vector<RECT> col3 = {rc(0, 0, 300, 100), rc(0, 116, 300, 216),
                              rc(0, 232, 300, 332)};
    t.check(ui::ComputeGridDragSlot({30, 150}, 0, col3) == 1 &&
                ui::ComputeGridDragSlot({270, 150}, 0, col3) == 1 &&
                ui::ComputeGridDragSlot({150, 400}, 0, col3) == 2 &&
                ui::ComputeGridDragSlot({150, 108}, 1, col3) == 1,
            "drag: 单列模式左右半一致且间隙滞回");
    t.check(ui::ComputeGridDragSlot({50, 50}, 0, {}) == -1 &&
                ui::ComputeGridDragSlot({50, 50}, 0, {rc(0, 0, 100, 50)}) == 0,
            "drag: 空列表返回 -1、单卡恒返回 0");
    // 临界阻尼弹簧与边界橡皮筋
    {
        float p = 0.0f, v = 0.0f;
        bool mono = true;
        float prev = p;
        for (int s = 0; s < 40; ++s) {
            ui::StepSpring(p, v, 100.0f, 0.22f, 0.016f);
            if (p < prev - 1e-4f || p > 100.01f) mono = false;
            prev = p;
        }
        t.check(mono && p > 99.5f && p <= 100.01f, "spring: 临界阻尼单调收敛至目标无过冲");
        float p2 = 0.0f, v2 = 500.0f;
        ui::StepSpring(p2, v2, 0.0f, 0.20f, 2.0f);
        t.check(std::fabs(p2) < 1e-3f && std::fabs(v2) < 1e-2f,
                "spring: 超大 dt 无条件稳定不发散");
        float rb1 = ui::RubberBand(40.0f, 100.0f, 0.35f);
        float rb2 = ui::RubberBand(400.0f, 100.0f, 0.35f);
        t.check(ui::RubberBand(0.0f, 100.0f) == 0.0f && rb1 > 0.0f && rb1 < 40.0f &&
                    rb2 > rb1 && rb2 < 100.0f &&
                    std::fabs(ui::RubberBand(-40.0f, 100.0f, 0.35f) + rb1) < 1e-4f,
                "rubberband: 零点为零、奇对称、渐进受限增长");
    }

    // 命中测试：无内容区限制 = 纯命中 + 先注册者优先
    RECT empty{};
    std::vector<HitW> hits = {{rc(0, 0, 100, 50), 11}, {rc(50, 0, 150, 50), 12}};
    t.check(ui::HitTestAt(hits, {60, 25}, empty, empty, empty) == 11,
            "hit: 重叠区先注册者胜");
    t.check(ui::HitTestAt(hits, {120, 25}, empty, empty, empty) == 12,
            "hit: 非重叠区命中对应 id");
    t.check(ui::HitTestAt(hits, {200, 25}, empty, empty, empty) == -1,
            "hit: 未命中返回 -1");

    // 滚动视口裁剪：滚出视口的行不可点；chrome（侧栏）恒可点；豁免区可点
    RECT content = rc(200, 0, 600, 800), vp = rc(200, 100, 600, 800);
    std::vector<HitW> scrolled = {
        {rc(0, 0, 180, 800), 21},    // 侧栏 chrome（与内容区无交集）
        {rc(200, 0, 600, 50), 22},   // 已滚出视口上方
        {rc(200, 200, 600, 250), 23} // 视口内
    };
    t.check(ui::HitTestAt(scrolled, {50, 400}, content, vp, empty) == 21,
            "hit: chrome 区恒可点");
    t.check(ui::HitTestAt(scrolled, {300, 25}, content, vp, empty) == -1,
            "hit: 滚出视口的行不可误触");
    t.check(ui::HitTestAt(scrolled, {300, 220}, content, vp, empty) == 23,
            "hit: 视口内正常命中");
    RECT extra = rc(200, 780, 600, 880);
    std::vector<HitW> foot = {{rc(200, 800, 600, 860), 31}}; // 视口外、豁免区内
    t.check(ui::HitTestAt(foot, {300, 820}, content, vp, extra) == 31,
            "hit: 页脚豁免区可点");

    // 命中注册裁剪（2026-09-19 额度页滚动覆盖标题栏事故）：命中区裁到滚动视口内
    // 的可见部分，滚到页头/标题栏底下的卡片不留幽灵点击带
    RECT vp2 = rc(200, 100, 600, 800);
    RECT part = ui::ClipHitRect(rc(200, 40, 600, 160), vp2);
    t.check(part.left == 200 && part.top == 100 && part.right == 600 && part.bottom == 160,
            "hitclip: 越界命中裁到视口上缘（下半保留）");
    t.check(ui::ClipHitRect(rc(200, 0, 600, 50), vp2).right == 0,
            "hitclip: 完全滚出视口 = 空矩形（调用方不注册）");
    t.check(ui::ClipHitRect(rc(0, 0, 100, 50), empty).right == 0,
            "hitclip: 空裁剪 = 不裁（页头/chrome 恒可点路径）");
    // 裁剪后的命中配合视口判定：页头带内不可点、可见部分正常命中
    std::vector<HitW> clipped = {{ui::ClipHitRect(rc(200, 40, 600, 160), vp2), 41}};
    t.check(ui::HitTestAt(clipped, {300, 60}, content, vp2, empty) == -1,
            "hitclip: 裁剪后的命中在页头带内不响应");
    t.check(ui::HitTestAt(clipped, {300, 130}, content, vp2, empty) == 41,
            "hitclip: 裁剪后的命中在可见部分正常响应");
}

// ---------- quota_layout 额度页布局（P0：单一三态、续航赛跑条、次级池、底部已暂停、环境雷达） ----------
void TestQuotaLayout(T& t) {
    using ui::QuotaPageIn;
    const RECT content{240, 90, 1000, 700}; // 760 宽视口
    auto valid = [](const RECT& r) { return r.right > r.left && r.bottom > r.top; };
    auto mk = [](int n) {
        QuotaPageIn in;
        for (int i = 0; i < n; ++i) in.cards.push_back({});
        return in;
    };

    // 四卡全活动：2×2 网格，同行顶对齐/等高，列间/行间不重叠，单三态胶囊有效
    {
        auto in = mk(4);
        int sc = 0;
        auto L = ui::ComputeQuotaLayout(in, content, 96, sc);
        t.check(L.vis_idx.size() == 4 && L.cards.size() == 4 && L.paused_idx.empty() &&
                    !L.empty_state && valid(L.summary_chip),
                "qgrid: 四卡全活动无暂停区且摘要区有效");
        t.check(valid(L.cr[0].scope_btn) && valid(L.cr[0].grip) && valid(L.cr[0].drag_zone),
                "qgrid: 卡片含单一三态胶囊与拖拽抓手热区");
        t.check(L.cards[0].top == L.cards[1].top && L.cards[0].bottom == L.cards[1].bottom &&
                    L.cards[2].top == L.cards[3].top,
                "qgrid: 同行顶对齐且行内等高");
        t.check(L.cards[0].right <= L.cards[1].left && L.cards[1].right <= content.right &&
                    L.cards[2].top >= L.cards[1].bottom,
                "qgrid: 列间/行间不重叠");
        t.check(L.cards[0].right - L.cards[0].left == L.cards[1].right - L.cards[1].left,
                "qgrid: 两列等宽");
        t.check(L.content_bottom > L.cards[3].bottom && sc == 0,
                "qgrid: content_bottom 在末卡之下；内容装得下滚动为 0");
    }

    // 暂停分组：2 列奇数活跃卡时自然填入右下角空位；偶数活跃卡时收至底部全宽区
    {
        auto in = mk(4);
        in.cards[1].active = false; // 3 活跃 + 1 暂停（2 列奇数）→ 填右下角空位
        int sc = 0;
        auto L = ui::ComputeQuotaLayout(in, content, 96, sc);
        t.check(L.paused_idx.size() == 1 && L.paused_idx[0] == 1 &&
                    L.vis_idx == (std::vector<int>{0, 2, 3}) && valid(L.paused_box) &&
                    L.paused_rows.size() == 1 && valid(L.paused_resume[0]) &&
                    valid(L.paused_del[0]),
                "qpaused: 暂停账户归入收纳槽（含恢复与删除按钮）");
        t.check(L.paused_box.left > L.cards.back().right && L.paused_box.top == L.cards.back().top &&
                    L.paused_box.bottom == L.cards.back().bottom,
                "qpaused: 2 列奇数活跃卡时暂停收纳槽自然填平右下角空位并与末卡齐平");

        auto in_even = mk(3);
        in_even.cards[2].active = false; // 2 活跃 + 1 暂停（2 列偶数）→ 居底全宽
        int sc2 = 0;
        auto Le = ui::ComputeQuotaLayout(in_even, content, 96, sc2);
        t.check(Le.paused_box.top >= Le.cards.back().bottom &&
                    Le.paused_box.left == content.left && Le.paused_box.right == content.right,
                "qpaused: 偶数活跃卡时暂停区位于活动卡片墙之下且全宽铺展");
    }

    // 零账户：进入「环境雷达」冷启动布局
    {
        QuotaPageIn in;
        int sc = 0;
        auto L = ui::ComputeQuotaLayout(in, content, 96, sc);
        t.check(L.empty_state && valid(L.radar_card) && valid(L.radar_local[0]) &&
                    valid(L.radar_local[1]) && valid(L.radar_local_btn[0]) &&
                    valid(L.radar_key) && valid(L.radar_type[0]) && valid(L.radar_type[2]) &&
                    valid(L.radar_create),
                "qradar: 空态输出完整环境雷达引导布局");
    }

    // 续航赛跑条 + 次级池行占位
    {
        auto in0 = mk(1);
        int sc = 0;
        auto L0 = ui::ComputeQuotaLayout(in0, content, 96, sc);
        auto in1 = mk(1);
        in1.cards[0].has_runway = true;
        in1.cards[0].sub_pool_count = 1;
        auto L1 = ui::ComputeQuotaLayout(in1, content, 96, sc);
        t.check(valid(L1.cr[0].runway) && L1.cr[0].runway.bottom - L1.cr[0].runway.top == 28 &&
                    valid(L1.cr[0].sub_pool[0]) &&
                    L1.cr[0].sub_pool[0].bottom - L1.cr[0].sub_pool[0].top == 26 &&
                    L1.cards[0].bottom > L0.cards[0].bottom,
                "qrunway: 续航赛跑条(28 DIP)+次级池(26 DIP)正确占位并撑高卡片");
    }

    // P2 紧凑卡 + 自适应 2→1 列重排（右侧 340 DIP 抽屉打开时自动单列，无内联手风琴/大折线图）
    {
        auto in = mk(4);
        int sc = 0;
        // 720 DIP 最小窗全画布（content 宽 672 DIP ≥ 600）：保持 2 列
        const RECT c_min{24, 66, 696, 562};
        auto L2 = ui::ComputeQuotaLayout(in, c_min, 96, sc);
        t.check(L2.cols == 2 && L2.cards.size() == 4 && L2.cards[0].top == L2.cards[1].top &&
                    L2.cards[1].left > L2.cards[0].right && valid(L2.cr[0].inspect_btn),
                "qcols: 720 DIP 最小窗保持 2 列卡片网格且页脚检查按钮有效");
        // 右侧 340 DIP 检查器打开时（左画布 ~500 DIP < 600）：自动退化为 1 列，零挤压
        const RECT c_drawer{24, 66, 520, 662};
        auto L1 = ui::ComputeQuotaLayout(in, c_drawer, 96, sc);
        t.check(L1.cols == 1 && L1.cards[1].top > L1.cards[0].bottom &&
                    L1.cards[0].right == c_drawer.right,
                "qcols: 抽屉滑出左画布 <600 DIP 自动单列满宽重排");
    }

    // 添加面板：面板/chips/输入/创建键有效，首卡下移
    {
        auto in = mk(2);
        int sc = 0;
        auto L0 = ui::ComputeQuotaLayout(in, content, 96, sc);
        in.add_open = true;
        auto L1 = ui::ComputeQuotaLayout(in, content, 96, sc);
        t.check(valid(L1.add_panel) && valid(L1.ap_create) && valid(L1.ap_alias) &&
                    L1.ap_type[0].top < L1.ap_alias.top,
                "qadd: 面板控件有效且 chips 在输入框之上");
        t.check(L1.cards[0].top > L0.cards[0].top, "qadd: 面板展开后首卡下移");
    }

    // 滚动钳制与整体平移
    {
        auto in = mk(40);
        in.scroll = 100000;
        int sc = 0;
        auto L = ui::ComputeQuotaLayout(in, content, 96, sc);
        t.check(sc == L.content_bottom + 8 - L.viewport_bottom && sc < 100000,
                "qscroll: 超大滚动钳到 max_scroll");
        in.scroll = 100;
        int sc100 = 100;
        auto L100 = ui::ComputeQuotaLayout(in, content, 96, sc100);
        in.scroll = 0;
        int sc0 = 0;
        auto L0 = ui::ComputeQuotaLayout(in, content, 96, sc0);
        t.check(sc100 == 100 && L100.cards[0].top == L0.cards[0].top - 100,
                "qscroll: 滚动 100 整体上移 100px");
        auto inf = mk(1);
        inf.scroll = 500;
        int sc1 = inf.scroll;
        ui::ComputeQuotaLayout(inf, content, 96, sc1);
        t.check(sc1 == 0, "qscroll: 内容装得下时钳到 0");
    }

    // DPI：固定 DIP 控件尺寸随 DPI 加倍
    {
        auto in = mk(2);
        int sc = 0;
        auto L96 = ui::ComputeQuotaLayout(in, content, 96, sc);
        auto L192 = ui::ComputeQuotaLayout(in, content, 192, sc);
        t.check(L96.add_btn.right - L96.add_btn.left == 112 &&
                    L192.add_btn.right - L192.add_btn.left == 224,
                "qdpi: 页头按钮宽 112→224");
        t.check(L192.cr[0].scope_btn.bottom - L192.cr[0].scope_btn.top == 52,
                "qdpi: 三态胶囊高 26→52");
    }
}

// ---------- disp_layout 显示与系统设置页布局（P2：迷你沙箱 + 3 预设 + 折叠高级微调 + 直操定位） ----------
void TestDispLayout(T& t) {
    using ui::DispPageIn;
    const RECT content{24, 66, 856, 662};
    auto valid = [](const RECT& r) { return r.right > r.left && r.bottom > r.top; };

    // Embed（高级微调默认折叠）：沙箱 + 3 预设 + 直操定位 + 水平微调；高级开关折叠隐藏，展开后露出
    {
        DispPageIn in; // 默认 Embed、notify off、adv_open=false
        int sc = 0;
        auto L = ui::ComputeDispLayout(in, content, 96, sc);
        t.check(L.hud_on && L.embed && L.pos_visible && L.fine_slider_visible &&
                    valid(L.preview_box) && valid(L.preset[0]) && valid(L.preset[1]) &&
                    valid(L.preset[2]) && valid(L.hud_toggle) && valid(L.mode_seg) &&
                    valid(L.arrange_btn) && valid(L.arrange_reset_btn) && valid(L.slider) &&
                    valid(L.adv_toggle_row) && valid(L.hotkey_toggle) && valid(L.freq_seg),
                "disp: Embed=实时沙箱+3预设+直操定位+水平微调+折叠高级行+快捷键+4档刷新");
        t.check(!L.adv_open && !valid(L.color_seg) && !valid(L.lowc_toggle) &&
                    !valid(L.embname_toggle) && !valid(L.slot_click_toggle),
                "disp: 高级外观微调默认折叠（降低首次认知负荷）");
        in.adv_open = true;
        int sc1 = 0;
        auto La = ui::ComputeDispLayout(in, content, 96, sc1);
        t.check(La.adv_open && valid(La.color_seg) && valid(La.lowc_toggle) &&
                    valid(La.embicon_toggle) && valid(La.brand_toggle) &&
                    valid(La.embname_toggle) && valid(La.embwin_toggle) &&
                    valid(La.slot_click_toggle) && !valid(La.layout_label) && !valid(La.font_val),
                "disp: 展开高级微调露出嵌入适用项（含点击快览），隐藏浮条排版/字号");
        in.embed_brand_icons = true;
        int sc2 = 0;
        auto Li = ui::ComputeDispLayout(in, content, 96, sc2);
        t.check(!Li.show_brand_color && !valid(Li.brand_toggle),
                "disp: Embed+原厂图标开→自动隐藏账户名品牌色冲突行");
    }
    // 浮条（未吸附）：直操定位按钮取代 0..2000 抽象 X/Y 滑杆；吸附开才显示水平微调
    {
        DispPageIn in;
        in.mode = DisplayMode::Free;
        in.notify_enabled = true;
        in.adv_open = true;
        int sc = 0;
        auto L = ui::ComputeDispLayout(in, content, 96, sc);
        t.check(L.free && L.pos_visible && !L.fine_slider_visible && valid(L.arrange_btn) &&
                    valid(L.snap_toggle) && !valid(L.slider) && !valid(L.slot_click_toggle) &&
                    valid(L.layout_label) && valid(L.font_val) && valid(L.color_seg),
                "disp: 浮条自由态用直操定位替代抽象 XY 滑杆，高级展开显示排版/字号/字色");
        t.check(L.thr_visible && valid(L.reset_rem_toggle) && valid(L.reset_test_btn) &&
                    L.reset_opts_visible && valid(L.reset_trig_seg) && valid(L.reset_mode_seg) &&
                    valid(L.thr_k_dec) && valid(L.thr_k_inc) && valid(L.thr_d_dec) &&
                    valid(L.thr_d_inc) && L.row_reset_rem.top < L.thr_k.top &&
                    L.thr_k.top < L.thr_d.top,
                "disp: 重置提醒独立展开（测试按钮+触发范围+提醒方式），预警开→周期%/金额¥步进有序");
        in.reset_reminder = false;
        int sc_nr = 0;
        auto Lnr = ui::ComputeDispLayout(in, content, 96, sc_nr);
        t.check(!Lnr.reset_opts_visible && !valid(Lnr.reset_trig_seg) &&
                    !valid(Lnr.reset_mode_seg) && valid(Lnr.reset_rem_toggle),
                "disp: 关闭重置提醒→收起触发范围/提醒方式行，保留总开关");
        t.check(valid(Lnr.aihot_reset_toggle) && Lnr.row_reset_rem.bottom == Lnr.row_aihot_reset.top &&
                    Lnr.row_aihot_reset.bottom == Lnr.row_notify.top,
                "disp: AIHOT 预告提醒开关始终显示在刷新与提醒分组内");
        in.reset_reminder = true;
        in.snap = true;
        int sc2 = 0;
        auto L2 = ui::ComputeDispLayout(in, content, 96, sc2);
        t.check(L2.snap && L2.fine_slider_visible && valid(L2.slider),
                "disp: 浮条吸附开 → 露出水平吸附微调滑杆");
    }
    // 圆环：直操定位 + 水平微调；隐藏字色/排版/吸附开关
    {
        DispPageIn in;
        in.mode = DisplayMode::Rings;
        in.adv_open = true;
        int sc = 0;
        auto L = ui::ComputeDispLayout(in, content, 96, sc);
        t.check(L.rings && L.pos_visible && L.fine_slider_visible && valid(L.arrange_btn) &&
                    valid(L.slider) && !valid(L.snap_toggle) && !valid(L.color_seg) &&
                    !valid(L.layout_label),
                "disp: 圆环=直操定位+水平微调，隐藏不适用字色/排版");
    }
    // 常驻关闭（仅托盘）：隐藏形态分段与位置区，保留沙箱/预设/主题/快捷键
    {
        DispPageIn in;
        in.mode = DisplayMode::TrayOnly;
        int sc = 0;
        auto L = ui::ComputeDispLayout(in, content, 96, sc);
        DispPageIn ie;
        int sce = 0;
        auto Le = ui::ComputeDispLayout(ie, content, 96, sce);
        t.check(!L.hud_on && !L.pos_visible && !valid(L.mode_seg) && !valid(L.arrange_btn) &&
                    valid(L.preview_box) && valid(L.hotkey_toggle) && valid(L.theme_seg) &&
                    L.content_bottom < Le.content_bottom,
                "disp: 关闭常驻=隐藏形态/位置区，保留实时沙箱/主题/全局快捷键");
    }
    // 设置列 660 DIP 居中 + 滚动钳制 + DPI 192
    {
        DispPageIn in;
        int sc = 0;
        auto L = ui::ComputeDispLayout(in, content, 96, sc);
        t.check(L.hud_row.right - L.hud_row.left == 660 &&
                    L.hud_row.left - content.left == content.right - L.hud_row.right,
                "disp: 设置列 660 DIP 居中");
        in.notify_enabled = true;
        in.adv_open = true;
        in.scroll = 100000;
        int sc2 = 0;
        auto L2 = ui::ComputeDispLayout(in, content, 96, sc2);
        t.check(sc2 == std::max(0, L2.content_bottom + 12 - L2.viewport_bottom) && sc2 < 100000,
                "disp: 滚动钳到 max_scroll");
        DispPageIn in3;
        int sc3 = 0;
        auto L192 = ui::ComputeDispLayout(in3, content, 192, sc3);
        t.check(L192.hud_row.bottom - L192.hud_row.top == 96,
                "disp: DPI 192 行高 48→96");
    }
    // 手机推送（经 Hermes）：默认只留开关行；开启后在阈值行（预警关闭时是预警行）下方
    // 依次展开目标步进、余额每日日报开关（开启后再展开每日发送时间步进）与状态行
    {
        DispPageIn in;
        int sc = 0;
        auto L0 = ui::ComputeDispLayout(in, content, 96, sc);
        t.check(!L0.agent_opts_visible && !L0.daily_report_opts_visible &&
                    valid(L0.row_agent) && valid(L0.agent_test_btn) &&
                    valid(L0.agent_toggle) && !valid(L0.row_agent_target) &&
                    !valid(L0.row_agent_prio) && !valid(L0.agent_prio_seg) &&
                    !valid(L0.row_daily_report) && !valid(L0.row_daily_hour) &&
                    !valid(L0.agent_hint) && L0.row_notify.bottom == L0.row_agent.top,
                "disp: 手机推送默认收起目标/推送级别/日报/状态行，开关行紧随低额度预警行");
        in.notify_enabled = true;
        in.agent_enabled = true;
        int sc2 = 0;
        auto L1 = ui::ComputeDispLayout(in, content, 96, sc2);
        t.check(L1.agent_opts_visible && !L1.daily_report_opts_visible &&
                    valid(L1.row_agent_target) &&
                    valid(L1.agent_target_dec) && valid(L1.agent_target_inc) &&
                    valid(L1.agent_target_val) && valid(L1.row_agent_prio) &&
                    valid(L1.agent_prio_seg) && valid(L1.row_daily_report) &&
                    valid(L1.daily_report_send_btn) && valid(L1.daily_report_toggle) &&
                    !valid(L1.row_daily_hour) && valid(L1.agent_hint) &&
                    L1.thr_d.bottom == L1.row_agent.top &&
                    L1.row_agent.bottom == L1.row_agent_target.top &&
                    L1.row_agent_target.bottom == L1.row_agent_prio.top &&
                    L1.row_agent_prio.bottom == L1.row_daily_report.top &&
                    L1.row_daily_report.bottom == L1.agent_hint.top &&
                    L1.content_bottom > L0.content_bottom,
                "disp: 开启手机推送后目标步进/推送级别/日报行/状态行依次排列，未开日报时收起时间步进");
        in.daily_report_enabled = true;
        int sc_dr = 0;
        auto Ldr = ui::ComputeDispLayout(in, content, 96, sc_dr);
        t.check(Ldr.daily_report_opts_visible && valid(Ldr.row_daily_hour) &&
                    valid(Ldr.daily_hour_dec) && valid(Ldr.daily_hour_val) &&
                    valid(Ldr.daily_hour_inc) &&
                    Ldr.row_daily_report.bottom == Ldr.row_daily_hour.top &&
                    Ldr.row_daily_hour.bottom == Ldr.agent_hint.top &&
                    Ldr.content_bottom > L1.content_bottom,
                "disp: 开启余额每日日报后展开每日发送时间步进行，位于日报行与状态行之间");
        t.check(L1.agent_target_val.right - L1.agent_target_val.left == 130 &&
                    L1.agent_target_dec.right <= L1.agent_target_val.left &&
                    L1.agent_target_val.right <= L1.agent_target_inc.left &&
                    L1.agent_target_inc.right == L1.row_agent_target.right - 16,
                "disp: 目标值区 130 DIP，步进键分列两侧不重叠");
        const int max_scroll = std::max(0, Ldr.content_bottom + 12 - Ldr.viewport_bottom);
        in.scroll = 40;
        int sc3 = 0;
        auto L2 = ui::ComputeDispLayout(in, content, 96, sc3);
        t.check(sc3 == std::min(40, max_scroll) && sc3 > 0 &&
                    L2.row_agent.top == Ldr.row_agent.top - sc3 &&
                    L2.row_agent_target.top == Ldr.row_agent_target.top - sc3 &&
                    L2.row_daily_report.top == Ldr.row_daily_report.top - sc3 &&
                    L2.row_daily_hour.top == Ldr.row_daily_hour.top - sc3 &&
                    L2.agent_hint.top == Ldr.agent_hint.top - sc3,
                "disp: 手机推送与日报各行随滚动同步平移");
    }
}

// ---------- Agent 推送（经 Hermes 发到手机 IM）的纯逻辑 ----------
void TestAgentPush(T& t) {
    using namespace notify;
    // 目标校验：白名单字符集（它最终是命令行参数）
    t.check(AgentTargetValid("weixin") && AgentTargetValid("feishu:oc_abc123") &&
                AgentTargetValid("telegram:-1001234567890:17585") &&
                AgentTargetValid("discord:#ops") && AgentTargetValid("signal:+15551234567") &&
                AgentTargetValid(std::string(120, 'a')),
            "agent: 目标放行 平台名 / platform:chat_id[:thread] / #频道 / E.164");
    t.check(!AgentTargetValid("") && !AgentTargetValid("a b") &&
                !AgentTargetValid("weixin;calc") && !AgentTargetValid("\"x\"") &&
                !AgentTargetValid("a|b") && !AgentTargetValid("wx\n") &&
                !AgentTargetValid(std::string(121, 'a')) &&
                !AgentTargetValid("\xe5\xbe\xae\xe4\xbf\xa1"),
            "agent: 目标拒绝 空串/空白/引号/分号/管道/换行/超长/非 ASCII");

    // 候选表与步进循环
    t.check(AgentTargetIndex("weixin") == 0 && AgentTargetIndex("feishu") == 1 &&
                AgentTargetIndex("nope") == -1,
            "agent: 候选表下标查找，自定义值 -1");
    bool table_ok = true;
    for (int i = 0; i < 12; ++i) {
        table_ok = table_ok && AgentTargetValid(kAgentTargets[i].id) &&
                   kAgentTargets[i].label && *kAgentTargets[i].label;
        // 表内不得重复，否则步进会跳项
        for (int j = 0; j < i; ++j) table_ok = table_ok && std::string(kAgentTargets[j].id) != kAgentTargets[i].id;
    }
    t.check(table_ok, "agent: 候选表 12 项 id 全部合法且不重复");
    t.check(AgentTargetStep("weixin", 1) == "feishu" && AgentTargetStep("weixin", -1) == "matrix" &&
                AgentTargetStep("matrix", 1) == "weixin" &&
                AgentTargetStep("matrix", -1) == "whatsapp" &&
                AgentTargetStep("custom:x", 1) == "weixin" &&
                AgentTargetStep("custom:x", -1) == "matrix" &&
                AgentTargetStep("", 1) == "weixin",
            "agent: 步进循环到头回绕；自定义值 +1 回首项、-1 到末项");
    t.check(AgentTargetLabel("weixin") == L"微信 (weixin)" && AgentTargetLabel("zzz") == L"zzz",
            "agent: 目标显示名（表项用 label，自定义值原样）");

    // 消息合成与合并
    t.check(BuildAgentMessage(L"QuotaBar 额度提醒", L"GLM 剩余额度 18%") ==
                "QuotaBar 额度提醒\n\nGLM 剩余额度 18%",
            "agent: 消息=标题+空行+正文（UTF-8）");
    t.check(BuildAgentMessage(L"标题", L"") == "标题" && BuildAgentMessage(L"", L"正文") == "正文" &&
                BuildAgentMessage(L"T", L"  body \n") == "T\n\nbody",
            "agent: 无正文只留标题 / 无标题只留正文 / 首尾空白裁剪");
    t.check(JoinAgentMessages({}).empty() && JoinAgentMessages({"a"}) == "a" &&
                JoinAgentMessages({"a", "", "b"}) == "a\n\nb",
            "agent: 同批合并以空行分隔，空消息跳过");

    // 命令行拼装：用系统自己的 CommandLineToArgvW 回解做裁决（转义可逆才是真正确）
    {
        t.check(QuoteArg(L"plain") == L"\"plain\"" && QuoteArg(L"") == L"\"\"" &&
                    QuoteArg(L"a b") == L"\"a b\"" && QuoteArg(L"a\"b") == L"\"a\\\"b\"" &&
                    QuoteArg(L"C:\\dir\\") == L"\"C:\\dir\\\\\"",
                "agent: 参数转义遵循 CommandLineToArgvW 规则");
        auto roundtrip = [&t](const char* name, const std::wstring& exe,
                             const std::wstring& file) {
            const std::wstring cmd =
                QuoteArg(exe) + L" send --to weixin --json --file " + QuoteArg(file);
            int n = 0;
            LPWSTR* argv = CommandLineToArgvW(cmd.c_str(), &n);
            const bool ok = argv && n == 7 && argv[0] == exe && wcscmp(argv[1], L"send") == 0 &&
                            wcscmp(argv[2], L"--to") == 0 && wcscmp(argv[3], L"weixin") == 0 &&
                            wcscmp(argv[4], L"--json") == 0 && wcscmp(argv[5], L"--file") == 0 &&
                            argv[6] == file;
            if (argv) LocalFree(argv);
            t.check(ok, name);
        };
        // argv[0]（程序名）由 CommandLineToArgvW 按特殊规则解析：反斜杠是字面量、不做转义。
        // 这里的约束正是真实约束——它是一个文件路径，不会以反斜杠结尾；真正的转义难点
        //（结尾反斜杠 + 内嵌引号）出现在 --file 的文件参数上。
        roundtrip("agent: 空格路径往返", L"C:\\Program Files\\hermes\\hermes.exe", L"C:\\T\\a b.txt");
        roundtrip("agent: 结尾反斜杠与内嵌引号往返", L"C:\\Program Files\\hermes\\hermes.exe",
                  L"C:\\T\\say \"hi\"\\");
        roundtrip("agent: 中文路径往返", L"D:\\工具\\hermes.exe", L"C:\\临时\\消息.txt");
        const std::wstring cmd =
            BuildHermesCommandLine(L"C:\\h\\hermes.exe", "weixin", L"C:\\T\\m.txt");
        t.check(cmd == L"\"C:\\h\\hermes.exe\" send --to weixin --json --file \"C:\\T\\m.txt\"",
                "agent: 命令行=exe send --to <目标> --json --file <UTF-8 文件>");
        t.check(BuildHermesCommandLine(L"x.exe", "bad target", L"f").empty(),
                "agent: 目标非法不产出命令行");
    }

    // 结果解析
    {
        auto ok = ParseAgentResult(
            0,
            R"json({"success": true, "platform": "weixin", "note": "Sent to weixin home channel (chat_id: x)"})json",
            "", false);
        t.check(ok.ok && ok.detail == L"已发送", "agent: 退出码 0 + success → 成功");
        auto skip = ParseAgentResult(
            0, R"json({"success": true, "skipped": true, "reason": "cron_auto_delivery_duplicate_target"})json",
            "", false);
        t.check(skip.ok && skip.detail.find(L"已跳过") == 0, "agent: skipped 视为成功并注明");
        auto fail = ParseAgentResult(
            1,
            R"json({"error": "Weixin send failed: iLink sendmessage session not ready: ret=-2 errcode=-2 errmsg=prepare failed — the user must send the bot a message first (or re-pair)"})json",
            "", false);
        t.check(!fail.ok && fail.detail.find(L"session not ready") != std::wstring::npos &&
                    fail.hint.find(L"微信会话已过期") != std::wstring::npos &&
                    fail.detail.find(L"微信会话已过期") == std::wstring::npos,
                "agent: 结果 JSON 的 error → 失败；处置办法放 hint、报错原文留 detail（不拼接）");
        auto rl = ParseAgentResult(
            1,
            R"json({"error": "Weixin send failed: iLink sendmessage error: ret=0 errcode=-2 errmsg=rate limited"})json",
            "", false);
        t.check(!rl.ok && rl.hint.find(L"限频") != std::wstring::npos, "agent: 限频附提示");
        auto token = ParseAgentResult(
            1,
            R"json({"error": "Weixin token missing. Configure WEIXIN_TOKEN or platforms.weixin.token."})json",
            "", false);
        t.check(!token.ok && token.hint.find(L"hermes gateway setup") != std::wstring::npos,
                "agent: 未登录该平台附提示");
        auto esc = ParseAgentResult(1, R"json({"error": "bad \u4e2d\u6587 target"})json", "", false);
        t.check(!esc.ok && esc.detail.find(L"中文") != std::wstring::npos,
                "agent: error 里的 \\u 转义还原");
        auto noise = ParseAgentResult(0, "INFO plugin loaded\n{\"success\": true}\n", "", false);
        t.check(noise.ok, "agent: stdout 混入日志行时仍能定位结果 JSON");
        auto usage = ParseAgentResult(2, "",
                                      "hermes send: --to PLATFORM[:channel[:thread]] is required",
                                      false);
        t.check(!usage.ok && usage.detail.find(L"拒绝了参数") != std::wstring::npos &&
                    usage.detail.find(L"required") != std::wstring::npos,
                "agent: 用法错误（退出码 2）带出 stderr 原因");
        auto crash = ParseAgentResult(0xC0000135u, "", "", false);
        t.check(!crash.ok && !crash.timed_out &&
                    crash.detail.find(L"0xC0000135") != std::wstring::npos,
                "agent: NTSTATUS 异常退出码按十六进制呈现");
        auto to = ParseAgentResult(STILL_ACTIVE, "", "", true);
        t.check(!to.ok && to.timed_out && to.detail.find(L"150") != std::wstring::npos,
                "agent: 超时 → timed_out");
        auto contra = ParseAgentResult(0, R"json({"error": "x"})json", "", false);
        t.check(!contra.ok, "agent: 退出码 0 但结果 JSON 报错 → 仍按失败");
        auto multi = ParseAgentResult(1, "", "line one\nTraceback:\nRuntimeError: boom", false);
        t.check(!multi.ok && multi.detail.find(L"RuntimeError: boom") != std::wstring::npos &&
                    multi.detail.find(L"\n") == std::wstring::npos,
                "agent: 无结构化错误时带出 stderr 末尾并压成单行");
    }

    // 日志摘要
    {
        AgentSendOutcome r;
        r.ok = true;
        r.elapsed_ms = 11275;
        t.check(AgentOutcomeLogLine(r) == "ok 11275ms", "agent: 日志摘要（成功=耗时）");
        r.ok = false;
        r.timed_out = true;
        t.check(AgentOutcomeLogLine(r).find("fail timeout") == 0, "agent: 日志摘要（超时）");
        r.timed_out = false;
        r.detail = L"a\nb";
        r.hint = L"办法";
        const std::string line = AgentOutcomeLogLine(r);
        t.check(line.find("a b") != std::string::npos && line.find("（办法）") != std::string::npos,
                "agent: 日志摘要含报错原文（换行折空格）与处置办法");
    }

    // 首轮不推送：跟踪项默认「未观测」，App::OnNotifyThreshold 据此跳过启动后第一轮快照的手机推送
    //（below_fired 只在内存里，重启后会把「本来就低于阈值」重新判成刚跌破）
    {
        AccountNotifyTrack tr;
        t.check(!tr.observed, "agent: 新建跟踪项 observed=false（启动后首轮快照不推手机）");
    }

    // 配置往返
    {
        AppConfig c;
        c.notify.agent_enabled = true;
        c.notify.agent_target = "feishu:oc_123";
        c.notify.hermes_exe = "D:\\tools\\hermes.exe";
        AppConfig back;
        t.check(ConfigIo::Load(ConfigIo::Dump(c), back) && back.notify.agent_enabled &&
                    back.notify.agent_target == "feishu:oc_123" &&
                    back.notify.hermes_exe == "D:\\tools\\hermes.exe",
                "config: agent_enabled / agent_target / hermes_exe 往返保留");
        AppConfig def;
        t.check(ConfigIo::Load(R"json({"notify":{"enabled":true}})json", def) &&
                    !def.notify.agent_enabled && def.notify.agent_target == "weixin" &&
                    def.notify.hermes_exe.empty(),
                "config: 缺省 → 推送关闭、目标 weixin、路径自动探测");
        AppConfig bad;
        t.check(ConfigIo::Load(R"json({"notify":{"agent_enabled":true,"agent_target":"weixin;calc"}})json",
                               bad) &&
                    bad.notify.agent_enabled && bad.notify.agent_target == "weixin",
                "config: 非法目标读入时回落默认 weixin（开关保留）");
    }
}

// ---------- ProviderOps 分派表一致性 ----------
void TestProviderOps(T& t) {
    struct Row { AccountType ty; const char* id; wchar_t badge; const char* alias; bool key; };
    const Row rows[] = {
        {AccountType::Kimi, "kimi", L'K', "Kimi Code", true},
        {AccountType::Codex, "codex", L'C', "Codex", false},
        {AccountType::Deepseek, "deepseek", L'D', "DeepSeek", true},
        {AccountType::Glm, "glm", L'G', "GLM", true},
    };
    bool all = true;
    for (const auto& r : rows) {
        const ProviderOps& ops = ProviderOpsOf(r.ty);
        all = all && std::string(ops.id) == r.id && ops.badge == r.badge &&
              std::string(ops.default_alias) == r.alias && ops.uses_api_key == r.key &&
              ops.build_request && ops.parse && ops.contract && *ops.contract;
    }
    t.check(all, "ops: 四平台 id/徽章/别名/用Key/函数指针齐全");
    t.check(ProviderOpsById("glm") && std::string(ProviderOpsById("glm")->id) == "glm" &&
                ProviderOpsById("kimi")->badge == L'K',
            "ops: 按 id 查表命中");
    t.check(ProviderOpsById("unknown") == nullptr, "ops: 未知 id 返回 nullptr");
    bool contracts = true;
    for (const auto& r : rows) {
        const ProviderOps* ops = ProviderOpsById(r.id);
        contracts = contracts && ops && ops->contract == ProviderOpsOf(r.ty).contract;
    }
    t.check(contracts, "ops: 契约版本两种查法一致");
    // 视觉身份单点（品牌色/副题/类型章；2026-09-18 从 theme/state/tray_ui 收敛）
    bool vis = true;
    const COLORREF brand_cols[4] = {RGB(0x56, 0x60, 0x74), RGB(0x10, 0xA3, 0x7F),
                                    RGB(0x4D, 0x6B, 0xFE), RGB(0x7C, 0x5C, 0xFF)};
    const wchar_t* subs[4] = {L"Kimi Code 周期额度", L"Codex · ChatGPT 订阅",
                              L"Pay-as-you-go 结算账户", L"智谱 BigModel 编程订阅"};
    const wchar_t* tags[4] = {L"周期配额", L"免密直连", L"按量付费", L"编码订阅"};
    for (int i = 0; i < 4; ++i) {
        const ProviderOps& ops = ProviderOpsOf(rows[i].ty);
        vis = vis && ops.brand_color == brand_cols[i] &&
              wcscmp(ops.subtitle, subs[i]) == 0 && wcscmp(ops.type_tag, tags[i]) == 0;
    }
    t.check(vis, "ops: 品牌色/副题/类型章与原映射逐字一致");
    t.check(ProviderOpsByBadge(L'G').brand_color == ProviderOpsOf(AccountType::Glm).brand_color &&
                ProviderOpsByBadge(L'一').id == std::string("kimi"),
            "ops: 按徽章查表；未知字母回落 Kimi（与旧 switch 同）");
}

// ---------- 2026-09-18 检视修复回归 ----------
void TestRegressions(T& t) {
    // TrimW 宽字符空白：CJK 低字节 <=0x20（一=U+4E00/三=U+4E09）不得被当空白剪掉
    t.check(TrimW(L" \t一号 GLM \r\n") == L"一号 GLM", "trimW: CJK 别名首尾保留");
    t.check(TrimW(L"三号") == L"三号" && TrimW(L"  x  ") == L"x",
            "trimW: 纯空白仍被剥离");

    // JsonQuote 控制字符转义 → 自家解析器可往返（此前 JStr 漏 \t/\r 会写出不可解析 JSON）
    const std::string nasty = "a\"b\\c\td\re\nf\x01g中";
    std::string quoted = JsonQuote(nasty);
    std::string doc = "{\"v\":" + quoted + "}";
    auto j = JsonParse(doc);
    t.check(j && j->Find("v").IsString() && j->Find("v").AsString() == nasty,
            "json: 控制字符串 Quote→Parse 往返一致");

    // AsInt：溢出拒绝（此前 _strtoui64 静默返回 _UI64_MAX）；负数按有符号解析
    auto big = JsonParse("{\"v\":99999999999999999999}");
    int64_t out = 0;
    t.check(big && !big->Find("v").AsInt(out), "json: 溢出整数 AsInt 拒绝");
    auto neg = JsonParse("{\"v\":-5}");
    int64_t nv = 0;
    t.check(neg && neg->Find("v").AsInt(nv) && nv == -5, "json: 负整数有符号解析");

    // PrimaryBalance：CNY 优先、否则首项、空表 nullptr（通知/显示/历史统一口径）
    std::vector<MoneyBalance> bs(2);
    bs[0].currency = "USD";
    bs[1].currency = "CNY";
    t.check(PrimaryBalance(bs) == &bs[1], "balance: CNY 优先");
    bs[1].currency = "EUR";
    t.check(PrimaryBalance(bs) == &bs[0], "balance: 无 CNY 回落首项");
    t.check(PrimaryBalance({}) == nullptr, "balance: 空表 nullptr");

    // 别名钳制：外部写入的超长别名按宽字符截到 64（与 EM_SETLIMITTEXT 同口径）
    std::string long_alias; // 200 个 U+4000（3 字节/字符的合法 UTF-8）
    for (int i = 0; i < 200; ++i) long_alias += "\xe4\x80\x80";
    std::string v2long = R"({"config_version":2,"display":{},"query":{},"notify":{},)"
                         R"("accounts":[{"id":"x1","type":0,"alias":")" + long_alias +
                         R"(","enabled":true,"card_visible":true,"cred_rev":1}],"account_seq":1})";
    AppConfig cl;
    t.check(ConfigIo::Load(v2long, cl) && cl.accounts.size() == 1 &&
                Utf8ToWide(cl.accounts[0].alias).size() == 64,
            "config: 超长别名钳制到 64 宽字符");

    // SecureFailureText：SECURE_FAILURE 回调标志位（0x80000000 标记）解码
    char sb[80];
    const char* st = SecureFailureText(0x80000006u, sb, sizeof(sb)); // 0x02|0x04
    t.check(st && std::strstr(st, "证书过期") && std::strstr(st, "未知CA"),
            "http: 安全失败位解码 过期|未知CA");
    st = SecureFailureText(0x80000001u, sb, sizeof(sb));
    t.check(st && std::strstr(st, "CN不符"), "http: 安全失败位解码 CN");
    t.check(SecureFailureText(12175u, sb, sizeof(sb)) == nullptr,
            "http: 无标记位的 Win32 码不误判");
    st = SecureFailureText(0x80000000u, sb, sizeof(sb));
    t.check(st && std::strstr(st, "0x0"), "http: 空位回退十六进制显示");
}

// ---------- 嵌入两行（名称行/值行 + 列布局） ----------
void TestEmbedRows(T& t) {
    int64_t now = NowUnix(), mono = NowMono();
    DisplayOptions opt;
    ProviderSnapshot k = MakeKimiTestSnapshot(now);
    ProviderSnapshot d = MakeDeepSeekTestSnapshot(now);
    ProviderSnapshot c = MakeCodexTestSnapshot(now);
    ProviderSnapshot g = MakeGlmTestSnapshot(now);
    auto accs = FixtureAccounts();
    ProviderSnapshot snaps[4] = {k, c, d, g};
    auto rows = BuildEmbedItems(ViewsOf(accs, snaps), opt, now, mono, 300);
    t.check(rows.size() == 4, "embed: 四账户都出现");
    t.check(rows[0].name == L"Kimi Code" && rows[1].name == L"Codex" &&
                rows[2].name == L"DeepSeek" && rows[3].name == L"GLM",
            "embed: 名称行=账户别名（默认平台名）");
    std::wstring v;
    for (const auto& s : rows[0].values) v += s.text;
    t.check(v.find(L"62%") != std::wstring::npos && v.find(L"5h") != std::wstring::npos,
            "embed: Kimi 值行含 62%/5h");
    std::wstring cv;
    for (const auto& s : rows[1].values) cv += s.text;
    t.check(cv.find(L"70%") != std::wstring::npos && cv.find(L"45%") != std::wstring::npos,
            "embed: Codex 值行含 5h/7天 百分比");
    std::wstring dv;
    for (const auto& s : rows[2].values) dv += s.text;
    t.check(dv.find(L"¥23.48") != std::wstring::npos, "embed: DeepSeek 值行含余额");
    std::wstring gv;
    for (const auto& s : rows[3].values) gv += s.text;
    t.check(gv.find(L"70%") != std::wstring::npos && gv.find(L"45%") != std::wstring::npos &&
                gv.find(L"月") == std::wstring::npos,
            "embed: GLM 值行含 5h/7d 百分比（无月度）");
    // 窗口分隔在嵌入条压成紧凑"·"(省宽,浮窗保持" · ")
    t.check(gv.find(L"·") != std::wstring::npos && gv.find(L" · ") == std::wstring::npos,
            "embed: 值行分隔紧凑化");
    // 未配置 → 名称行=别名、值行"待配置"（首段为别名前缀段）
    ProviderSnapshot uncs[4] = {UnconfSnap(AccountType::Kimi), UnconfSnap(AccountType::Codex),
                                UnconfSnap(AccountType::Deepseek),
                                UnconfSnap(AccountType::Glm)};
    auto r2 = BuildEmbedItems(ViewsOf(accs, uncs), opt, now, mono, 300);
    t.check(r2.size() == 4 && !r2[0].values.empty() && r2[0].values[0].text == L"待配置",
            "embed: 未配置 → 值行'待配置'");
    t.check(r2[0].name == L"Kimi Code" && r2[1].name == L"Codex" &&
                r2[2].name == L"DeepSeek" && r2[3].name == L"GLM",
            "embed: 未配置时名称仍按账户别名");
    // 列布局：放得下=自然宽(max(name,value))；超宽=比例收缩占满 avail
    std::vector<float> nw{40.0f, 70.0f, 50.0f, 60.0f}, vw{120.0f, 90.0f, 80.0f, 100.0f};
    std::vector<float> colw;
    float total = 0.0f;
    ComputeEmbedCols(nw, vw, 8.0f, 1e9f, colw, total);
    t.check(colw.size() == 4 && total == 120.0f + 90.0f + 80.0f + 100.0f + 24.0f,
            "embed: 列宽=max(名称,值) 自然排布");
    ComputeEmbedCols(nw, vw, 8.0f, 200.0f, colw, total);
    t.check(total == 200.0f && colw[0] < 120.0f, "embed: 超宽收缩占满 avail");
}

// ---------- 模式合并/颜色开关/拖放落位（2026-09-21 B 迭代） ----------
void TestBarColorsAndModes(T& t) {
    int64_t now = NowUnix(), mono = NowMono();
    auto accs = FixtureAccounts();
    ProviderSnapshot k = MakeKimiTestSnapshot(now);
    // 低额夹具：5h 窗压到 15%（≤默认阈值 20 → 琥珀；周窗 62% 保持基色）
    ProviderSnapshot lowk = k;
    for (auto& w : lowk.windows) {
        if (w.stable_key == "kimi_rolling_18000s") {
            w.has_remaining = true;
            w.remaining = 15;
            w.remaining_percent = 15;
        }
    }
    std::vector<AccountView> v{{&accs[0], &lowk}};
    auto seg_color = [](const DisplayModel& m, const std::wstring& text) {
        for (const auto& line : m.lines)
            for (const auto& s : line)
                if (s.text == text) return s.color;
        return (COLORREF)0;
    };
    const COLORREF amber = RGB(255, 176, 32), base = RGB(255, 255, 255);

    // 低额变色默认开：15% 琥珀
    DisplayOptions opt;
    DisplayModel m = BuildDisplayModel(v, opt, now, mono, 300);
    t.check(seg_color(m, L"15%") == amber, "barcolor: 15% → 琥珀（默认开）");

    // 开关关闭 → 值段基色（状态告警色不受影响，见 WarnColor 单测）
    opt.low_quota_color = false;
    m = BuildDisplayModel(v, opt, now, mono, 300);
    t.check(seg_color(m, L"15%") == base, "barcolor: 变色关 → 值段基色");
    opt = DisplayOptions{};

    // 逐账户阈值（alert_pct）：1=关闭 10=自定义(15%>10 → 基色) 50=自定义(命中) 0=继承
    accs[0].alert_pct = 1;
    m = BuildDisplayModel(v, opt, now, mono, 300);
    t.check(seg_color(m, L"15%") == base, "barcolor: alert_pct=1 → 关闭低额变色");
    accs[0].alert_pct = 10;
    m = BuildDisplayModel(v, opt, now, mono, 300);
    t.check(seg_color(m, L"15%") == base, "barcolor: alert_pct=10 → 15% 不判低");
    accs[0].alert_pct = 50;
    m = BuildDisplayModel(v, opt, now, mono, 300);
    t.check(seg_color(m, L"15%") == amber, "barcolor: alert_pct=50 → 15% 判低");
    accs[0].alert_pct = 0;
    t.check(EffectiveLowPct(accs[0], 20) == 20 && EffectiveLowPct(accs[1], 20) == 20,
            "barcolor: alert_pct=0 → 继承全局");

    // 账户名品牌色开关：别名前缀段用平台品牌色，值段语义色不变
    std::vector<AccountView> vok{{&accs[0], &k}};
    opt.brand_color_names = true;
    m = BuildDisplayModel(vok, opt, now, mono, 300);
    COLORREF brand = ProviderOpsOf(AccountType::Kimi).brand_color;
    t.check(!m.lines.empty() && m.lines[0][0].color == brand &&
                m.lines[0][0].text == L"Kimi Code ",
            "barcolor: 品牌色开 → 别名段品牌色");
    t.check(seg_color(m, L"81%") == base, "barcolor: 品牌色开 → 值段仍基色");
    opt.brand_color_names = false;
    m = BuildDisplayModel(vok, opt, now, mono, 300);
    t.check(!m.lines.empty() && m.lines[0][0].color == base,
            "barcolor: 品牌色关 → 别名段基色");

    // 嵌入条窗口标签开关：关 → 纯标签段丢弃、合并段剥成纯百分比
    DisplayOptions owin;
    ProviderSnapshot karr[4] = {k, k, k, k}; // ViewsOf 需与账户同长的快照数组
    auto rows = BuildEmbedItems(ViewsOf(accs, karr), owin, now, mono, 300);
    std::wstring vk;
    for (const auto& s : rows[0].values) vk += s.text;
    t.check(vk.find(L"5h") != std::wstring::npos && vk.find(L"81%") != std::wstring::npos,
            "embedfmt: 标签默认显示（5h 81%）");
    owin.embed_show_windows = false;
    rows = BuildEmbedItems(ViewsOf(accs, karr), owin, now, mono, 300);
    vk.clear();
    for (const auto& s : rows[0].values) vk += s.text;
    t.check(vk.find(L"5h") == std::wstring::npos && vk.find(L"周") == std::wstring::npos &&
                vk.find(L"余") == std::wstring::npos &&
                vk.find(L"81%") != std::wstring::npos &&
                vk.find(L"62%") != std::wstring::npos,
            "embedfmt: 标签关 → 只剩百分比（81%·62%）");
    // 嵌入名称行品牌色
    DisplayOptions obrand;
    obrand.brand_color_names = true;
    rows = BuildEmbedItems(ViewsOf(accs, karr), obrand, now, mono, 300);
    t.check(rows[0].name_color == brand, "embedfmt: 品牌色开 → 名称行品牌色");

    // ---- 配置迁移：旧 Docked(0) + dock_offset_* → Free + 吸附 ----
    std::string legacy =
        R"({"config_version":2,"display":{"mode":0,"free_pos_x":140,"free_pos_y":60,)"
        R"("dock_offset_x":-77,"dock_offset_y":6,"font_size_pt":9,"text_color_mode":0,)"
        R"("slot_offset_x_dip":0,"two_lines":true},)"
        R"("query":{"interval_sec":300},"notify":{"enabled":false}})";
    AppConfig c;
    t.check(ConfigIo::Load(legacy, c), "migrate: 旧 v2(mode=0) 解析成功");
    t.check(c.display.mode == DisplayMode::Free && c.display.bar_snap,
            "migrate: mode=0 → Free + 吸附任务栏");
    t.check(c.display.bar_snap_x_dip == -77 && c.display.bar_snap_y_dip == 6,
            "migrate: dock_offset_* → bar_snap_*");
    // 新键往返稳定
    AppConfig back;
    t.check(ConfigIo::Load(ConfigIo::Dump(c), back), "migrate: 新键 Dump→Load 成功");
    t.check(back.display.mode == DisplayMode::Free && back.display.bar_snap &&
                back.display.bar_snap_x_dip == -77,
            "migrate: 吸附字段往返保留");
    back.display.low_quota_color = false;
    back.display.brand_color_names = true;
    back.display.embed_brand_icons = true;
    back.display.embed_show_names = false;
    back.display.embed_show_windows = false;
    AppConfig back2;
    t.check(ConfigIo::Load(ConfigIo::Dump(back), back2), "migrate: 外观新键往返成功");
    t.check(!back2.display.low_quota_color && back2.display.brand_color_names &&
                back2.display.embed_brand_icons &&
                !back2.display.embed_show_names && !back2.display.embed_show_windows,
            "migrate: 外观开关往返一致");

    // ---- 拖放落位判定（ResolveBarDrop：吸附/自由互逆于锚定式） ----
    const RECT work{0, 0, 2560, 1392}, mon{0, 0, 2560, 1440}, tb{0, 1392, 2560, 1440};
    RECT far_win{1000, 900, 1300, 940};
    BarDrop d1 = ResolveBarDrop(far_win, work, mon, tb, 96);
    t.check(!d1.snap && d1.free_pos_x_dip == 1000 && d1.free_pos_y_dip == 900,
            "drop: 远离任务栏 → 自由位置（工作区 DIP）");
    RECT near_win{2400, 1340, 2540, 1380}; // 底缘距任务栏上缘 12px
    BarDrop d2 = ResolveBarDrop(near_win, work, mon, tb, 96);
    t.check(d2.snap && d2.snap_x_dip == -20 && d2.snap_y_dip == 8,
            "drop: 近任务栏上缘 → 吸附（右缘 -20 / 间隙 8）");
    // 反演：锚定式按 d2 落位应还原窗口矩形
    int px = mon.right - (near_win.right - near_win.left) + d2.snap_x_dip * 96 / 96;
    int py = tb.top - (near_win.bottom - near_win.top) -
             (4 + d2.snap_y_dip * 96 / 96);
    t.check(px == near_win.left && py == near_win.top,
            "drop: 吸附参数锚定式反演还原落点");
}

// ---------- Codex 解析（wham/usage 样本锁定 2026-09-05） ----------
void TestCodexParse(T& t) {
    int64_t now = NowUnix();
    // 实机响应结构（字段名/数值类型与 2026-09-05 实机样本一致;百分比为数字）
    auto r = ParseCodexResponse(
        R"({"plan_type":"plus","rate_limit":{"allowed":true,"limit_reached":false,
              "primary_window":{"used_percent":56,"limit_window_seconds":18000,
                                "reset_after_seconds":14727,"reset_at":1788637824},
              "secondary_window":{"used_percent":93,"limit_window_seconds":604800,
                                  "reset_after_seconds":134581,"reset_at":1788757679}},
            "credits":{"has_credits":false,"unlimited":false,"balance":0}})",
        now, NowMono());
    t.check(r.ok && !r.protocol_error && r.windows.size() == 2, "codex: 两窗口解析");
    t.check(r.windows[0].stable_key == "codex_5h" && r.windows[0].duration_seconds == 18000 &&
                r.windows[0].remaining_percent == 44 && r.windows[0].used_percent_raw == 56 &&
                !r.windows[0].has_limit && r.windows[0].availability == Availability::Known,
            "codex: 5h 窗口 56% 已用 → 剩余 44%（无绝对额度）");
    t.check(r.windows[1].stable_key == "codex_7d" && r.windows[1].remaining_percent == 7 &&
                r.windows[1].has_reset && r.windows[1].reset_at_utc == 1788757679,
            "codex: 7天窗口 93% → 剩余 7% + 重置时间");
    // 结构不兼容 → protocol_error
    auto bad = ParseCodexResponse(R"({"foo":1})", now, NowMono());
    t.check(!bad.ok && bad.protocol_error, "codex: 缺 rate_limit → 结构不兼容");
    // 单窗口残缺 → partial(有一个窗口可用,不判整体失败)
    auto partial = ParseCodexResponse(
        R"({"plan_type":"plus","rate_limit":{"allowed":true,"primary_window":{"used_percent":56,
              "limit_window_seconds":18000,"reset_at":1788637824},"secondary_window":{}}})",
        now, NowMono());
    t.check(partial.ok && partial.windows.size() == 1 &&
                partial.completeness == std::string("partial"),
            "codex: 单窗口残缺 → partial");
    // 双窗口都不可解析 → 协议错误(无任何已知窗口)
    auto empty = ParseCodexResponse(
        R"({"plan_type":"plus","rate_limit":{"allowed":true,"primary_window":{},
              "secondary_window":{}}})", now, NowMono());
    t.check(empty.protocol_error, "codex: 窗口全不可解析 → 结构不兼容");
    // 快照往返:仅百分比窗口保留 used_percent_raw
    ProviderSnapshot snap = SnapFromParse(r, kProviderCodex);
    std::string j = SnapshotJson::Dump(snap);
    ProviderSnapshot back;
    t.check(SnapshotJson::Parse(j, back) && back.windows.size() == 2 &&
                back.windows[0].used_percent_raw == 56 && back.windows[1].remaining_percent == 7,
            "codex: 快照序列化往返保留百分比字段");
    // 5h 限额耗尽实机形态（allowed=false, limit_reached=true, used_percent=100, 含 upsell 与转义）
    auto lim = ParseCodexResponse(
        R"({"plan_type":"plus","rate_limit":{"allowed":false,"limit_reached":true,
              "primary_window":{"used_percent":100,"limit_window_seconds":18000,
                                "reset_after_seconds":10229,"reset_at":1796040438},
              "secondary_window":{"used_percent":48,"limit_window_seconds":604800,
                                  "reset_after_seconds":317300,"reset_at":1796347510}},
            "rate_limit_upsell":{"title":"You\u0027re out of Codex messages"}})",
        now, NowMono());
    t.check(lim.ok && lim.windows.size() == 2 && lim.windows[0].remaining_percent == 0 &&
                !lim.windows[0].tiny_positive && lim.windows[1].remaining_percent == 52,
            "codex: 5h 限额耗尽（used_percent=100）→ 剩余 0% 且 7d 正常解析");
}

// ---------- Antigravity（本机 hub RetrieveUserQuotaSummary 真机样本锁定 2026-11-27） ----------
// 真机样本 experiments/ag_probe/ag_response.json（文案字段截短;字段名/数值/数组序原样）
std::string AgBodyReal() {
    return R"({"response":{"groups":[
        {"displayName":"Gemini Models","description":"Models within this group: ...","buckets":[
          {"bucketId":"gemini-weekly","displayName":"Weekly Limit Remaining","description":"...",
           "window":"weekly","remainingFraction":0.86472285,"resetTime":"2026-12-03T11:52:46Z"},
          {"bucketId":"gemini-5h","displayName":"Five Hour Limit Remaining","description":"...",
           "window":"5h","remainingFraction":0.48366153,"resetTime":"2026-11-27T08:14:17Z"}]},
        {"displayName":"Claude and GPT models","description":"Models within this group: ...","buckets":[
          {"bucketId":"3p-weekly","displayName":"Weekly Limit Remaining","window":"weekly","remainingFraction":1},
          {"bucketId":"3p-5h","displayName":"Five Hour Limit Remaining","window":"5h","remainingFraction":1}]}],
        "description":"Within each group, models share a weekly limit and a 5-hour limit."}})";
}

void TestAntigravity(T& t) {
    const int64_t now = NowUnix(), mono = NowMono();
    const size_t npos = std::wstring::npos;

    // ---- 请求规格 / 分派表 ----
    const ProviderOps& aops = ProviderOpsOf(AccountType::Antigravity);
    t.check(std::string(aops.id) == "antigravity" && aops.badge == L'A' &&
                !aops.uses_api_key && aops.local_hub &&
                std::string(aops.contract) == kAntigravityContract &&
                std::wstring(aops.type_tag).size() > 1 &&
                std::wstring(aops.subtitle).size() > 1,
            "ag: 分派表行 id/徽章/无 Key/本机 hub/契约/类型章/副题");
    auto spec = BuildAntigravityRequest("http://127.0.0.1:48342");
    t.check(spec.url == "http://127.0.0.1:48342/exa.language_server_pb.LanguageServerService/"
                        "RetrieveUserQuotaSummary" &&
                spec.method == "POST" && spec.body == "{}" && !spec.auth_bearer &&
                std::string(spec.auth_header) == "x-codeium-csrf-token",
            "ag: 请求 = 现场基址 + 固定 RPC 路径,POST {},CSRF 令牌头");
    auto kspec = BuildKimiRequest("http://127.0.0.1:1"); // 基址参数对固定地址 provider 必须无影响
    t.check(kspec.url == "https://api.kimi.com/coding/v1/usages" && kspec.method == "GET" &&
                kspec.body.empty() && std::string(kspec.auth_header) == "Authorization" &&
                !BuildGlmRequest("x").auth_bearer,
            "ag: 既有 provider 请求规格不随基址参数改变（GET/无体/Authorization）");
    t.check(ProviderSingleCard(AccountType::Antigravity) &&
                ProviderSingleCard(AccountType::Codex) &&
                !ProviderSingleCard(AccountType::Kimi) && !ProviderSingleCard(AccountType::Glm) &&
                !ProviderSingleCard(AccountType::Deepseek),
            "ag: 无 Key 类仅一张卡片,其余可多卡");
    t.check(ProviderAlertCapable(AccountType::Antigravity) && ProviderAlertCapable(AccountType::Glm) &&
                ProviderAlertCapable(AccountType::Kimi) &&
                ProviderAlertCapable(AccountType::Codex) &&
                !ProviderAlertCapable(AccountType::Deepseek),
            "ag: 预警资格 = 比例窗口类（含 Codex，金额类 DeepSeek/OpenRouter 单独走余额口径）");
    t.check(std::string(ProviderOpsByBadge(L'A').id) == "antigravity" &&
                std::string(ProviderOpsById("antigravity")->default_alias) == "Antigravity" &&
                ProviderOpsById("antigravity")->local_hub && !ProviderOpsOf(AccountType::Codex).local_hub,
            "ag: 按 id/徽章查表;本机 hub 标志仅 antigravity 置位");

    // ---- 解析器：真机样本 ----
    ParseResult r = ParseAntigravityResponse(AgBodyReal(), now, mono);
    auto find = [](const ParseResult& pr, const char* key) -> const QuotaWindow* {
        for (const auto& w : pr.windows)
            if (w.stable_key == key) return &w;
        return nullptr;
    };
    t.check(r.ok && !r.protocol_error && r.windows.size() == 4 && r.completeness == "full",
            "ag: 真机样本四桶全解析,Gemini 池齐备 = full");
    const QuotaWindow* w5 = find(r, "ag_5h");
    const QuotaWindow* ww = find(r, "ag_week");
    t.check(w5 && w5->remaining_percent == 48 && !w5->tiny_positive && w5->label == "5h余" &&
                w5->duration_seconds == 5 * 3600 && w5->period_kind == PeriodKind::Rolling &&
                !w5->has_limit && w5->availability == Availability::Known && w5->has_reset &&
                std::fabs(w5->used_percent_raw - 51.633847) < 1e-4,
            "ag: gemini-5h 0.4836 → 5h余 48%（向下取整,比例口径）+ 重置时刻");
    t.check(ww && ww->remaining_percent == 86 && ww->label == "7d余" && ww->has_reset &&
                ww->duration_seconds == 7 * 86400,
            "ag: gemini-weekly 0.8647 → 7d余 86%");
    // 服务端数组序原样保留(weekly 在前):显示层必须按 key 取窗,不得按数组序
    t.check(r.windows.size() == 4 && r.windows[0].stable_key == "ag_week" &&
                r.windows[1].stable_key == "ag_5h",
            "ag: 解析保留服务端数组序（weekly 在 5h 之前）");
    const QuotaWindow* p5 = find(r, "ag_3p_5h");
    const QuotaWindow* pw = find(r, "ag_3p_week");
    t.check(p5 && p5->remaining_percent == 100 && !p5->has_reset && pw &&
                pw->remaining_percent == 100 && !pw->has_reset,
            "ag: 未动过的 Claude&GPT 桶 100% 且无 resetTime（到期未知）");

    // ---- 解析器：信封变体 ----
    ParseResult top = ParseAntigravityResponse(
        R"({"groups":[{"buckets":[{"bucketId":"gemini-5h","window":"5h","remainingFraction":0.5}]}]})",
        now, mono);
    t.check(top.ok && top.windows.size() == 1 && top.windows[0].stable_key == "ag_5h" &&
                top.completeness == "partial",
            "ag: 顶层 groups 信封兼容,单窗 = partial");
    ParseResult loose = ParseAntigravityResponse(
        R"({"buckets":[{"bucketId":"gemini-weekly","window":"weekly","remainingFraction":0.25}]})",
        now, mono);
    t.check(loose.ok && loose.windows.size() == 1 &&
                loose.windows[0].stable_key == "ag_week" && loose.windows[0].remaining_percent == 25,
            "ag: 顶层 buckets（未分组）兼容");

    // ---- 解析器：proto3 零值省略 / disabled / 钳制 / 未映射池 ----
    ParseResult zero = ParseAntigravityResponse(
        R"({"response":{"groups":[{"buckets":[
            {"bucketId":"gemini-5h","window":"5h","resetTime":"2999-01-01T00:00:00Z"},
            {"bucketId":"gemini-weekly","window":"weekly","resetTime":"2001-01-01T00:00:00Z"},
            {"bucketId":"3p-5h","window":"5h","disabled":true},
            {"bucketId":"3p-weekly","window":"weekly"}]}]}})",
        now, mono);
    const QuotaWindow* z5 = find(zero, "ag_5h");
    t.check(zero.ok && zero.windows.size() == 2 && z5 && z5->remaining_percent == 0 &&
                !z5->tiny_positive && !find(zero, "ag_week") && find(zero, "ag_3p_5h") &&
                zero.completeness == "partial",
            "ag: 零值省略——未过期 reset 佐证为 0%;reset 已过/无佐证 = 跳过;disabled = 0%");
    ParseResult edge = ParseAntigravityResponse(
        R"({"response":{"groups":[{"buckets":[
            {"bucketId":"gemini-5h","window":"5h","remainingFraction":0.004},
            {"bucketId":"gemini-weekly","window":"weekly","remainingFraction":1.2},
            {"bucketId":"gemini-argon-wtu-weekly","window":"weekly","remainingFraction":0.6},
            {"bucketId":"weird","remainingFraction":0.3},
            {"bucketId":"gemini-5h","window":"5h","remainingFraction":-1}]}]}})",
        now, mono);
    const QuotaWindow* e5 = find(edge, "ag_5h");
    const QuotaWindow* ew = find(edge, "ag_week");
    t.check(edge.ok && edge.windows.size() == 4 && e5 && e5->tiny_positive &&
                e5->remaining_percent == 0 && ew && ew->remaining_percent == 100,
            "ag: 0.4% → <1%（tiny_positive）;>1 钳到 100%;负值 = 无数据跳过");
    t.check(edge.windows.size() == 4 && edge.windows[2].stable_key == "ag_other_0" &&
                edge.windows[2].label == "7d余" &&
                edge.windows[2].duration_seconds == 7 * 86400 &&
                edge.windows[3].stable_key == "ag_other_1" &&
                edge.windows[3].period_kind == PeriodKind::Other &&
                edge.windows[3].label == "未知周期",
            "ag: 未映射池（argon 等）不猜语义——按 window 归周期,仅进详情");

    // ---- 解析器：错误体 ----
    ParseResult err = ParseAntigravityResponse(
        R"({"code":"unauthenticated","message":"unauthenticated: invalid CSRF token"})", now, mono);
    t.check(!err.ok && err.protocol_error, "ag: Connect 错误体（无 groups/buckets）→ 结构不兼容");
    t.check(!ParseAntigravityResponse("not json", now, mono).ok &&
                ParseAntigravityResponse("not json", now, mono).protocol_error,
            "ag: 非 JSON → 结构不兼容");
    t.check(ParseAntigravityResponse(R"({"response":{}})", now, mono).protocol_error,
            "ag: 空响应 → 结构不兼容");

    // ---- 配置：type=4 落盘契约 / 凭证版本恒 1 / 未知类型丢弃 / 默认集不含 ----
    AppConfig c;
    t.check(ConfigIo::Load(
                R"({"config_version":2,"display":{},"query":{},"notify":{},"account_seq":5,"accounts":[)"
                R"({"id":"acc5","type":4,"alias":"AG","enabled":true,"card_visible":false,"cred_rev":0,"alert_pct":10},)"
                R"({"id":"acc6","type":99}]})",
                c) &&
                c.accounts.size() == 1 && c.accounts[0].type == AccountType::Antigravity &&
                c.accounts[0].cred_rev == 1 && c.accounts[0].alert_pct == 10 &&
                !c.accounts[0].card_visible,
            "ag: type=4 读回为 antigravity,凭证版本恒 1;未知 type 条目丢弃");
    AppConfig back;
    t.check(ConfigIo::Load(ConfigIo::Dump(c), back) && back.accounts.size() == 1 &&
                back.accounts[0].type == AccountType::Antigravity && back.accounts[0].cred_rev == 1,
            "ag: 配置往返保留类型");
    bool no_default = true;
    for (const auto& a : AppConfig::Defaults())
        no_default = no_default && a.type != AccountType::Antigravity;
    t.check(no_default && AppConfig::Defaults().size() == 4,
            "ag: 默认账户集不含 antigravity（按需添加,避免「未运行」噪声卡）");

    // ---- 显示模型四路（常驻行/嵌入条/圆环/详情卡） ----
    AccountConfig ag;
    ag.id = "acc5";
    ag.type = AccountType::Antigravity;
    ag.alias = "Antigravity";
    ag.cred_rev = 1;
    ProviderSnapshot snap = MakeAntigravityTestSnapshot(now);
    // 标记为"与本次成功同批"的新鲜数据（否则 observed_mono=0 一律按旧数据打 †）
    for (auto& w : snap.windows) w.observed_mono = mono;
    snap.last_success_mono = mono;
    DisplayOptions opt;
    std::vector<AccountView> views = {{&ag, &snap}};
    auto flat_of = [&](const DisplayModel& m, size_t row) {
        std::wstring s;
        if (row < m.lines.size())
            for (const auto& sg : m.lines[row]) s += sg.text;
        return s;
    };
    std::wstring flat = flat_of(BuildDisplayModel(views, opt, now, mono, 300), 0);
    t.check(flat.find(L"Antigravity ") == 0 && flat.find(L"5h余 48%") != npos &&
                flat.find(L"7d余 86%") != npos &&
                flat.find(L"5h余 48%") < flat.find(L"7d余 86%") && flat.find(L"100%") == npos,
            "ag: 常驻行 = 5h 在前、周在后（与服务端数组序相反）;Claude&GPT 池不进常驻");
    ProviderSnapshot unconf = UnconfSnap(AccountType::Antigravity);
    t.check(flat_of(BuildDisplayModel({{&ag, &unconf}}, opt, now, mono, 300), 0) ==
                L"Antigravity 未运行",
            "ag: hub 未运行 → 「未运行」（不是「待配置」）");
    ProviderSnapshot off = snap;
    off.status = FetchStatus::Offline;
    // "旧值" = 距观测已超过 2× 刷新间隔（新鲜样本离线不打 †,规则同其余平台）
    off.last_success_mono = mono - 900000;
    for (auto& w : off.windows) w.observed_mono = mono - 900000;
    t.check(flat_of(BuildDisplayModel({{&ag, &off}}, opt, now, mono, 300), 0).find(L"†") != npos,
            "ag: 有旧值 + 离线 → 旧数据标注 †");
    ProviderSnapshot auth = unconf;
    auth.status = FetchStatus::AuthError;
    t.check(flat_of(BuildDisplayModel({{&ag, &auth}}, opt, now, mono, 300), 0) ==
                L"Antigravity 连接失效",
            "ag: 无旧值 + 连接失效 → 「连接失效」");

    auto rows = BuildEmbedItems(views, opt, now, mono, 300);
    std::wstring ev;
    if (rows.size() == 1)
        for (const auto& s : rows[0].values) ev += s.text;
    t.check(rows.size() == 1 && rows[0].name == L"Antigravity" &&
                rows[0].type == AccountType::Antigravity && ev.find(L"5h 48%") != npos &&
                ev.find(L"7d 86%") != npos,
            "ag: 嵌入条值行（标签去「余」,5h/7d）");

    auto rings = BuildRingItems(views, opt, now, mono, 300);
    t.check(rings.size() == 1 && rings[0].badge == L'A' && rings[0].arc_percent == 48 &&
                rings[0].center == L"48%" && rings[0].accent == aops.brand_color &&
                !rings[0].stale,
            "ag: 圆环 = Gemini 池 5h 窗,品牌色随分派表");
    auto rings_u = BuildRingItems({{&ag, &unconf}}, opt, now, mono, 300);
    t.check(rings_u.size() == 1 && rings_u[0].unconfigured, "ag: 未运行 → 灰环");

    auto cards = BuildDetailCards(views, now, 300);
    t.check(cards.size() == 1 && cards[0].badge == L'A' && !cards[0].uses_api_key &&
                cards[0].rows.size() == 2 && cards[0].rows[0].label == L"5h" &&
                cards[0].rows[0].value_text == L"48%" && cards[0].rows[1].label == L"7d" &&
                cards[0].rows[1].value_text == L"86%" && cards[0].rows[0].ring_percent == 48.0f,
            "ag: 详情卡两行 = Gemini 池 5h/7d（按 key 排序,非数组序）");
    t.check(cards.size() == 1 && cards[0].note.find(L"Claude/GPT 池") != npos &&
                cards[0].note.find(L"5h 100%") != npos && cards[0].note.find(L"周 100%") != npos &&
                cards[0].note.find(L"其它池") == npos,
            "ag: Claude&GPT 池额度以注解补全（数值区只放主池两窗）;无未映射池不出现「其它池」");
    // 未映射池进注解,不进数值区行
    ProviderSnapshot with_other = snap;
    QuotaWindow other;
    other.stable_key = "ag_other_0";
    other.label = "7d余";
    other.availability = Availability::Known;
    other.remaining_percent = 60;
    other.observed_mono = mono;
    with_other.windows.push_back(other);
    auto cards_o = BuildDetailCards({{&ag, &with_other}}, now, 300);
    t.check(cards_o.size() == 1 && cards_o[0].rows.size() == 2 &&
                cards_o[0].note.find(L"其它池：7d余 60%") != npos,
            "ag: 未映射池 → 注解列出,数值区仍只有 Gemini 池两行");
    auto cards_u = BuildDetailCards({{&ag, &unconf}}, now, 300);
    t.check(cards_u.size() == 1 && cards_u[0].unconfigured &&
                cards_u[0].status_text == L"未运行" && cards_u[0].rows.empty() &&
                cards_u[0].note.find(L"启动 Antigravity") != npos,
            "ag: 未运行卡给出可行动引导");

    // 离线缓存常驻：已有成功快照后关闭 Antigravity（或电脑重启读 cache.json）仍保留数值并标旧数据
    {
        ProviderSnapshot cached_off = snap;
        cached_off.status = FetchStatus::Unconfigured;
        cached_off.http_status = 0;
        cached_off.error_text.clear();

        const std::wstring fl = flat_of(BuildDisplayModel({{&ag, &cached_off}}, opt, now, mono, 300), 0);
        t.check(fl.find(L"Antigravity ") == 0 && fl.find(L"5h余 48%") != npos &&
                    fl.find(L"7d余 86%") != npos && fl.find(L"†") != npos,
                "ag: 关闭 hub 后常驻行保留上次 5h/7d 数值并即刻标 †");

        auto er = BuildEmbedItems({{&ag, &cached_off}}, opt, now, mono, 300);
        std::wstring eev;
        if (er.size() == 1)
            for (const auto& sg : er[0].values) eev += sg.text;
        t.check(er.size() == 1 && eev.find(L"5h 48%") != npos && eev.find(L"7d 86%") != npos &&
                    eev.find(L"†") != npos,
                "ag: 关闭 hub 后嵌入条保留上次 5h/7d 数值并标 †");

        auto rr = BuildRingItems({{&ag, &cached_off}}, opt, now, mono, 300);
        t.check(rr.size() == 1 && !rr[0].unconfigured && rr[0].arc_percent == 48 &&
                    rr[0].center == L"48%" && rr[0].stale,
                "ag: 关闭 hub 后圆环保留 48% 弧并标旧数据（不退回灰环）");

        auto dc = BuildDetailCards({{&ag, &cached_off}}, now, 300);
        t.check(dc.size() == 1 && !dc[0].unconfigured && dc[0].status_text == L"未运行" &&
                    dc[0].status_tone == DetailTone::Muted && dc[0].rows.size() == 2 &&
                    dc[0].rows[0].value_text == L"48%" &&
                    dc[0].rows[0].reset_text.find(L"旧数据") != npos &&
                    dc[0].sub_pools.size() == 1 && dc[0].runway.verdict == RunwayVerdict::None &&
                    dc[0].note.find(L"上次缓存") != npos,
                "ag: 关闭 hub 后详情卡保留主池/次级池与倒计时，状态柔和标「未运行」且不误报异常");

        // 重启场景：cache.json 往返（from_cache=true）+ 离线期间已过重置点也不本地伪造 100%
        ProviderSnapshot to_cache = snap;
        to_cache.account_id = ag.id;
        CacheData cd;
        cd.saved_at_utc = now;
        cd.items.push_back(to_cache);
        CacheData cd_back;
        const bool cache_ok = CacheJson::Parse(CacheJson::Dump(cd), cd_back) &&
                              cd_back.items.size() == 1 &&
                              cd_back.items[0].provider_id == kProviderAntigravity &&
                              cd_back.items[0].from_cache && cd_back.items[0].windows.size() == 4;
        t.check(cache_ok, "ag: CacheJson 往返保留 Antigravity 快照且置 from_cache=true");
        if (cache_ok) {
            ProviderSnapshot rebooted = cd_back.items[0];
            rebooted.status = FetchStatus::Unconfigured; // 模拟重启后未启动 agy 时的状态对齐
            const int64_t after_5h_reset = now + 10 * 3600;
            auto dc_exp = BuildDetailCards({{&ag, &rebooted}}, after_5h_reset, 300);
            t.check(dc_exp.size() == 1 && !dc_exp[0].unconfigured && dc_exp[0].rows.size() == 2 &&
                        dc_exp[0].rows[0].value_text == L"48%" &&
                        dc_exp[0].rows[0].reset_text == L"已到期 · 旧数据" &&
                        dc_exp[0].status_text == L"未运行" &&
                        dc_exp[0].status_tone == DetailTone::Muted,
                    "ag: 重启离线且已过 5h 重置点 → 显示「已到期 · 旧数据」，不本地伪造 100%");
        }
    }

    // 历史采样：四条序列（Gemini/Claude&GPT 各 5h+周）,趋势取主窗 ag_5h
    UsageHistory hist;
    hist.accounts.push_back(AccountHistory{});
    hist.accounts[0].account_id = "acc5";
    RecordSnapshotSamples(hist.accounts[0], ag, snap, now);
    RecordSnapshotSamples(hist.accounts[0], ag, snap, now + 700);
    t.check(AccountHasTrend(hist, ag, snap) && hist.accounts[0].windows.size() == 4,
            "ag: 历史采样四序列,≥2 样本即有趋势");

    // 快照往返（比例字段 + resetTime 有/无）
    ProviderSnapshot sb;
    t.check(SnapshotJson::Parse(SnapshotJson::Dump(snap), sb) && sb.windows.size() == 4 &&
                sb.windows[0].stable_key == "ag_week" && sb.windows[0].has_reset &&
                sb.windows[1].stable_key == "ag_5h" && sb.windows[1].remaining_percent == 48 &&
                sb.windows[1].used_percent_raw == 52 && !sb.windows[2].has_reset &&
                sb.windows[3].stable_key == "ag_3p_5h" && sb.windows[3].remaining_percent == 100,
            "ag: 快照序列化往返保留比例与重置时刻");

    // ---- 布局：P2 检查器抽屉无 Key 类「重新探测」与添加面板五枚 chip ----
    {
        const RECT drawer{540, 48, 880, 680};
        auto valid = [](const RECT& rc) { return rc.right > rc.left && rc.bottom > rc.top; };
        int sc = 0;
        ui::InspectorIn in_local;
        in_local.uses_api_key = false;
        in_local.alert_capable = true;
        in_local.window_tab_count = 4;
        auto Li = ui::ComputeInspectorLayout(in_local, drawer, 96, sc);
        t.check(valid(Li.key_box) && valid(Li.test_btn) && valid(Li.alert_btn) &&
                    !valid(Li.key_eye) && Li.win_btn_n == 4 &&
                    Li.test_btn.right <= drawer.right - 16,
                "ag: 检查器无 Key 类无明文眼图标，探测按钮与 4 窗口切换在抽屉内");
        const RECT content{24, 66, 856, 662};
        ui::QuotaPageIn in3;
        in3.cards.push_back({});
        in3.add_open = true;
        auto L3 = ui::ComputeQuotaLayout(in3, content, 96, sc);
        bool chips = L3.ap_type[0].left >= L3.add_panel.left;
        for (int i = 0; i < ui::kAddTypeCount; ++i) {
            chips = chips && valid(L3.ap_type[i]) && L3.ap_type[i].right <= L3.add_panel.right;
            if (i)
                chips = chips && L3.ap_type[i].left > L3.ap_type[i - 1].right &&
                         L3.ap_type[i].right - L3.ap_type[i].left ==
                             L3.ap_type[i - 1].right - L3.ap_type[i - 1].left;
        }
        t.check(chips, "ag: 添加面板五枚 chip 等宽、不重叠、不出面板");
    }

    // ---- 刷新回显：hub 未运行不谎报「已开始刷新」 ----
    int kind = -1;
    std::wstring text;
    auto sum = SummarizeManualKicks({ManualKick::Started, ManualKick::SourceOffline});
    ManualKickEchoText(sum, &kind, &text);
    t.check(sum.started == 1 && sum.source_offline == 1 && kind == 1 &&
                text.find(L"1 张数据源未运行") != npos,
            "ag: 刷新回显——已启动 + 未运行尾注");
    sum = SummarizeManualKicks({ManualKick::SourceOffline});
    ManualKickEchoText(sum, &kind, &text);
    t.check(kind == 0 && text == L"Antigravity 未运行：启动并登录后自动连接",
            "ag: hub 未运行时刷新回显指引");
}

// ---------- 请求头 User-Agent 与版本资源同源 ----------
// 2026-11-27 修:请求头此前靠从未被构建定义的 APP_VERSION 宏拼版本,实际一直是兜底值
// QuotaBar/1.0.0——各平台访问日志里分不出版本。
void TestUserAgent(T& t) {
    const std::wstring ua = HttpUserAgent();
    t.check(ua.rfind(L"QuotaBar/", 0) == 0 && ua.size() > 9,
            "ua: 以 QuotaBar/ 开头且带版本段");
    const std::wstring& v = ExeVersion();
    if (v.empty()) {
        // --selftest 的 exe 正常都带版本资源（quota_bar.rc 经 build.bat 链入）;资源缺失时
        // 只验兜底不崩溃
        t.check(ua == L"QuotaBar/0.0.0", "ua: 无版本资源 → 明确的 0.0.0 兜底（不冒充 1.0.0）");
        return;
    }
    bool shape = true;
    int dots = 0;
    for (wchar_t c : v) {
        if (c == L'.') ++dots;
        else if (c < L'0' || c > L'9') shape = false;
    }
    t.check(shape && dots == 2, "ua: 版本资源读数为三段数字（取 FileVersion 前三段）");
    // 核心断言:请求头就是 QuotaBar/ + 版本资源,代码里不另写一份版本
    t.check(ua == L"QuotaBar/" + v, "ua: User-Agent = QuotaBar/ + exe 版本资源");
    t.check(ua != L"QuotaBar/1.0.0", "ua: 不再是 2026-11-27 之前的硬编码兜底值 QuotaBar/1.0.0");
}

// ---------- 序列化 roundtrip（内存，不写盘） ----------
void TestSnapshotRoundtrip(T& t) {
    ProviderSnapshot s = MakeKimiTestSnapshot(NowUnix());
    s.error_text = "示例错误";
    ProviderSnapshot s2;
    t.check(SnapshotJson::Parse(SnapshotJson::Dump(s), s2), "snapshot: dump→parse 成功");
    t.check(s2.windows.size() == s.windows.size() &&
                s2.windows[0].stable_key == "kimi_weekly" &&
                s2.windows[0].remaining_percent == 62,
            "snapshot: 窗口内容保留");
    ProviderSnapshot ds = MakeDeepSeekTestSnapshot(NowUnix());
    ProviderSnapshot ds2;
    t.check(SnapshotJson::Parse(SnapshotJson::Dump(ds), ds2) &&
                ds2.balances.size() == 1 && ds2.balances[0].total_raw == "23.48",
            "snapshot: DeepSeek 金额原文保留（不经浮点）");
}

// ---------- 调度纯逻辑 ----------
void TestSchedulerBasics(T& t) {
    t.check(BackoffSeconds(0) == 0 && BackoffSeconds(1) == 300 &&
                BackoffSeconds(2) == 600 && BackoffSeconds(3) == 1200 &&
                BackoffSeconds(4) == 1800 && BackoffSeconds(9) == 1800,
            "sched: 退避 5/10/20/30 后封顶 30 分钟");
    for (int i = 0; i < 200; ++i) {
        int64_t j = JitterSeconds(600, 10);
        if (j < 0 || j > 60) {
            t.check(false, "sched: 抖动 ≤10%");
            return;
        }
    }
    t.check(true, "sched: 抖动范围 0–10%");

    // 本机 hub 类（antigravity）永不停机:401（hub 重启换了 CSRF 令牌）/连接被拒/坏响应都走
    // ~60s 重探,而非通用退避或停机等用户——hub 随 Antigravity 启停,状态必须自愈
    struct HubHost : ISchedulerHost {
        AppConfig cfg;
        ProviderSnapshot snap;
        bool online = true;
        AppConfig& Cfg() override { return cfg; }
        size_t AccountCount() override { return cfg.accounts.size(); }
        const AccountConfig& AccountAt(size_t i) override { return cfg.accounts[i]; }
        ProviderSnapshot* FindSnap(const std::string& id) override {
            return id == "acc9" ? &snap : nullptr;
        }
        std::string GetKey(const AccountConfig&) override { return online ? "csrf-token" : ""; }
        std::string GetAccountId(const AccountConfig&) override { return {}; }
        std::string GetEndpointBase(const AccountConfig&) override {
            return online ? "http://127.0.0.1:48342" : "";
        }
        void OnSnapshotsChanged(bool) override {}
        void OnNotifyThreshold(const AccountConfig&) override {}
        bool IsShuttingDown() const override { return false; }
    } hub;
    AccountConfig hub_acc;
    hub_acc.id = "acc9";
    hub_acc.type = AccountType::Antigravity;
    hub_acc.cred_rev = 1;
    hub.cfg.accounts.push_back(hub_acc);
    auto reset_hub_snap = [&] {
        hub.snap = ProviderSnapshot{};
        hub.snap.provider_id = kProviderAntigravity;
        hub.snap.account_id = "acc9";
        hub.snap.credential_revision = 1;
        hub.snap.status = FetchStatus::Fetching;
    };
    auto reply = [](Scheduler& sch, int status, bool net_err, const char* body) {
        HttpResponse r;
        r.provider_id = kProviderAntigravity;
        r.account_id = "acc9";
        r.credential_revision = 1;
        r.http_status = status;
        r.network_error = net_err;
        if (body) r.body = body;
        sch.OnResponse(std::move(r));
    };
    Scheduler hs;
    hs.Init(&hub, nullptr, nullptr);
    hs.OnSettingsChanged(); // 同步调度表
    auto reprobe_soon = [&] {
        const int64_t ms = hs.NextDeadlineMs();
        return ms >= 50000 && ms <= 70000; // 60s ±10% 抖动（通用退避首档就是 300s）
    };
    reset_hub_snap();
    reply(hs, 401, false, nullptr);
    t.check(hub.snap.status == FetchStatus::AuthError &&
                hub.snap.error_text.find("自动重连") != std::string::npos && reprobe_soon(),
            "sched: hub 401 → 不断言凭证失效、不停机,~60s 重探");
    reset_hub_snap();
    reply(hs, 0, true, nullptr);
    t.check(hub.snap.status == FetchStatus::Offline &&
                hub.snap.error_text.find("无响应") != std::string::npos && reprobe_soon(),
            "sched: hub 连接被拒 → Offline + ~60s 重探（非 5 分钟退避）");
    reset_hub_snap();
    reply(hs, 200, false, "{}");
    t.check(hub.snap.status == FetchStatus::ProtocolError && reprobe_soon(),
            "sched: hub 坏响应 → ProtocolError 但不停机");
    reset_hub_snap();
    std::string real = AgBodyReal();
    reply(hs, 200, false, real.c_str());
    t.check(hub.snap.status == FetchStatus::Ok && hub.snap.windows.size() == 4 &&
                hub.snap.contract_revision == kAntigravityContract &&
                hub.snap.completeness == "full" && hs.NextDeadlineMs() > 70000,
            "sched: hub 成功 → 发布快照 + 契约版本,下次按正常刷新间隔");
    // 成功后再关闭 hub：状态对齐 Unconfigured，但保留上次成功窗口与时间戳，且缩回 ~60s 重探
    hub.online = false;
    const int64_t prev_ok_utc = hub.snap.last_success_at_utc;
    const ManualKick off_kick = hs.RequestManual("acc9");
    t.check(off_kick == ManualKick::SourceOffline &&
                hub.snap.status == FetchStatus::Unconfigured &&
                hub.snap.windows.size() == 4 && hub.snap.last_success_at_utc == prev_ok_utc &&
                reprobe_soon(),
            "sched: hub 退出后保留上次窗口快照，状态转 Unconfigured 且缩回 ~60s 重探");

    // 跨账户隔离：旧凭证版本的响应被丢弃
    struct FakeHost : ISchedulerHost {
        AppConfig cfg;
        ProviderSnapshot snap;
        std::string snap_id = "kimi"; // FindSnap 只认这一个账户（其余账户不存在）
        bool changed = false;
        AppConfig& Cfg() override { return cfg; }
        size_t AccountCount() override { return cfg.accounts.size(); }
        const AccountConfig& AccountAt(size_t i) override { return cfg.accounts[i]; }
        ProviderSnapshot* FindSnap(const std::string& id) override {
            return id == snap_id ? &snap : nullptr;
        }
        std::string GetKey(const AccountConfig&) override { return "test-key"; }
        std::string GetAccountId(const AccountConfig&) override { return {}; }
        std::string GetEndpointBase(const AccountConfig&) override { return {}; }
        void OnSnapshotsChanged(bool /*dirty*/) override { changed = true; }
        void OnNotifyThreshold(const AccountConfig&) override {}
        bool IsShuttingDown() const override { return false; }
    };
    FakeHost host;
    AccountConfig acc;
    acc.id = "kimi";
    acc.type = AccountType::Kimi;
    acc.cred_rev = 7;
    host.cfg.accounts.push_back(acc);
    host.snap.provider_id = kProviderKimi;
    host.snap.account_id = "kimi";
    host.snap.credential_revision = 6;
    host.snap.status = FetchStatus::Fetching; // 已配置 → 查询中
    Scheduler s;
    s.Init(&host, nullptr, nullptr);
    s.OnSettingsChanged(); // 同步账户调度表（此后 changed 复位再断言）
    host.changed = false;
    HttpResponse old;
    old.request_id = 1;
    old.provider_id = kProviderKimi;
    old.account_id = "kimi";
    old.credential_revision = 5; // 旧版本 → 必须丢弃
    old.http_status = 200;
    old.body = KimiBody100_38();
    s.OnResponse(std::move(old));
    t.check(!host.changed && host.snap.status == FetchStatus::Fetching,
            "sched: 旧凭证版本响应被丢弃（不串账户）");

    // 401 → AuthError + 停止自动重试；详情文本反映
    HttpResponse bad;
    bad.request_id = 2;
    bad.provider_id = kProviderKimi;
    bad.account_id = "kimi";
    bad.credential_revision = 7;
    bad.http_status = 401;
    s.OnResponse(std::move(bad));
    t.check(host.snap.status == FetchStatus::AuthError &&
                host.snap.error_text.find("凭证") != std::string::npos,
            "sched: 401 → 凭证错误");
    // 429（无 Retry-After）→ 退避，next_allowed 写回快照
    host.snap = ProviderSnapshot{};
    host.snap.provider_id = kProviderKimi;
    host.snap.account_id = "kimi";
    host.snap.credential_revision = 7;
    HttpResponse lim;
    lim.request_id = 3;
    lim.provider_id = kProviderKimi;
    lim.account_id = "kimi";
    lim.credential_revision = 7;
    lim.http_status = 429;
    s.OnResponse(std::move(lim));
    t.check(host.snap.status == FetchStatus::QueryRateLimited &&
                host.snap.next_allowed_mono > NowMono(),
            "sched: 429 → 受限且详情可显示下次允许时间");
    // 账户删除后的迟到响应：直接丢弃（不崩溃、不复活调度）
    host.snap = ProviderSnapshot{};
    host.snap.account_id = "kimi";
    host.cfg.accounts.clear();
    HttpResponse ghost;
    ghost.request_id = 4;
    ghost.provider_id = kProviderKimi;
    ghost.account_id = "kimi";
    ghost.credential_revision = 7;
    ghost.http_status = 200;
    ghost.body = KimiBody100_38();
    s.OnResponse(std::move(ghost));
    t.check(host.snap.account_id == "kimi" && host.snap.status == FetchStatus::Unconfigured,
            "sched: 账户已删 → 迟到响应丢弃");

    // HTTP 200 信封里的业务失败（GLM 监控端点把错误包在 200 里）按性质分流：鉴权类 ≡ 401
    // （停机,等改 Key）,其余 ≡ 5xx（退避重试,旧值保留）。2026-12-02 真机事故：一次瞬态的
    // success=false 被当成结构不兼容停机,卡片停摆 23 小时,而同 Key 复现完全正常。
    FakeHost gh;
    AccountConfig glm_acc;
    glm_acc.id = "glm";
    glm_acc.type = AccountType::Glm;
    glm_acc.cred_rev = 1;
    gh.snap_id = "glm";
    gh.cfg.query.interval_sec = 1200; // 正常周期与退避档位（300/600s）在数值上区分开
    gh.cfg.accounts.push_back(glm_acc);
    ProviderSnapshot glm_ok = MakeGlmTestSnapshot(NowUnix());
    glm_ok.account_id = "glm";
    glm_ok.credential_revision = 1;
    auto glm_reply = [](Scheduler& sch, const char* body) {
        HttpResponse r;
        r.provider_id = kProviderGlm;
        r.account_id = "glm";
        r.credential_revision = 1;
        r.http_status = 200;
        r.body = body;
        sch.OnResponse(std::move(r));
    };
    // 干净的调度表：同步过账户、但没有任何预排的查询（暂停态下同步,再恢复）
    auto fresh_sched = [&](Scheduler& sch) {
        gh.cfg.query.pause = true;
        sch.OnSettingsChanged();
        gh.cfg.query.pause = false;
        gh.snap = glm_ok;
    };
    auto in_backoff = [](Scheduler& sch, int64_t base_sec) {
        const int64_t ms = sch.NextDeadlineMs();
        return ms >= base_sec * 1000 && ms <= base_sec * 1100; // 退避档位 + 0–10% 抖动
    };
    // 瞬态：ServerError + 退避重排（不停机）,上次成功的窗口保留,文案带服务端明细
    Scheduler gs;
    gs.Init(&gh, nullptr, nullptr);
    fresh_sched(gs);
    glm_reply(gs,
              R"({"code":1302,"msg":"您的账户已达到速率限制，请您控制请求频率","success":false})");
    t.check(gh.snap.status == FetchStatus::ServerError && gh.snap.http_status == 200 &&
                in_backoff(gs, 300) && gh.snap.windows.size() == glm_ok.windows.size() &&
                gh.snap.error_text ==
                    "服务端错误（code=1302 您的账户已达到速率限制，请您控制请求频率）",
            "sched: 200 信封瞬态失败 → 服务端异常 + 退避重试（不停机）,旧窗口保留");
    // 连续失败按 5/10/20/30 分钟递增;服务端文案若回显了密钥,进快照前抹除
    glm_reply(gs, R"({"code":1305,"msg":"bad token test-key, retry later","success":false})");
    t.check(gh.snap.status == FetchStatus::ServerError && in_backoff(gs, 600) &&
                gh.snap.error_text.find("test-key") == std::string::npos &&
                gh.snap.error_text.find("***") != std::string::npos,
            "sched: 信封瞬态失败连续退避递增,文案中的密钥被抹除");
    // 恢复：成功响应照常发布快照并回到正常周期
    glm_reply(gs, GlmBodyReal().c_str());
    t.check(gh.snap.status == FetchStatus::Ok && gh.snap.windows.size() == 2 &&
                gs.NextDeadlineMs() > 1100000,
            "sched: 信封瞬态失败后成功 → 快照恢复,回到正常刷新间隔");
    // 鉴权类：AuthError + 停机（不排重试）——与 HTTP 401 同语义
    Scheduler ga;
    ga.Init(&gh, nullptr, nullptr);
    fresh_sched(ga);
    glm_reply(ga, R"({"code":1000,"msg":"身份验证失败。","success":false})");
    t.check(gh.snap.status == FetchStatus::AuthError && ga.NextDeadlineMs() == -1 &&
                gh.snap.error_text == "凭证无效或权限不足（code=1000 身份验证失败。）",
            "sched: 200 信封鉴权失败 → AuthError + 停机（等改 Key）");
    // 成功信封但结构不兼容：仍然停机（行为不变）
    Scheduler gt;
    gt.Init(&gh, nullptr, nullptr);
    fresh_sched(gt);
    glm_reply(gt, R"({"code":200,"success":true,"data":{}})");
    t.check(gh.snap.status == FetchStatus::ProtocolError && gt.NextDeadlineMs() == -1,
            "sched: 结构不兼容 → ProtocolError + 停机（行为不变）");
    // 真正的 HTTP 5xx 同样归「服务端异常」（文案不带信封明细）
    Scheduler g5;
    g5.Init(&gh, nullptr, nullptr);
    fresh_sched(g5);
    HttpResponse r503;
    r503.provider_id = kProviderGlm;
    r503.account_id = "glm";
    r503.credential_revision = 1;
    r503.http_status = 503;
    g5.OnResponse(std::move(r503));
    t.check(gh.snap.status == FetchStatus::ServerError && in_backoff(g5, 300) &&
                gh.snap.error_text == "服务端错误",
            "sched: HTTP 5xx → 服务端异常 + 退避重试");

    // 「服务端异常」按名落盘可往返;卡片状态章不说「网络异常」,备注显示原因
    ProviderSnapshot se = glm_ok;
    se.status = FetchStatus::ServerError;
    se.error_text = "服务端错误（code=1302 略）";
    ProviderSnapshot se_back;
    t.check(SnapshotJson::Parse(SnapshotJson::Dump(se), se_back) &&
                se_back.status == FetchStatus::ServerError &&
                std::string(FetchStatusText(FetchStatus::ServerError)) == "服务端异常",
            "sched: 服务端异常状态可按名落盘往返,状态文案为「服务端异常」");
    std::vector<DetailCard> se_cards = BuildDetailCards({{&glm_acc, &se}}, NowUnix(), 300);
    t.check(se_cards.size() == 1 && se_cards[0].status_text == L"服务端异常" &&
                se_cards[0].status_tone == DetailTone::Warn &&
                se_cards[0].note == Utf8ToWide(se.error_text) && se_cards[0].rows.size() >= 2,
            "sched: 服务端异常的卡片状态章为「服务端异常」（琥珀）,保留旧数值行");

    // 信封明细：拼 code 与文案;按给定密钥抹除,无密钥则原样
    ParseResult pr;
    pr.failure = ParseFailure::ServerTransient;
    pr.server_code = "1302";
    pr.server_msg = "token test-key rejected";
    t.check(EnvelopeFailureDetail(pr, "test-key") == "code=1302 token *** rejected" &&
                EnvelopeFailureDetail(pr, "") == "code=1302 token test-key rejected" &&
                EnvelopeFailureDetail(ParseResult{}, "test-key").empty(),
            "sched: 信封明细拼接 code 与文案,按给定密钥抹除");
}

// ---------- 任务栏内嵌槽纯逻辑（display.mode=Embed；不建窗口） ----------
// 假测量：宽度 = 字符数 × 10
float FakeSlotWidth(const std::wstring& s, void*) {
    return (float)(s.size() * 10);
}

void TestSlotGeom(T& t) {
    // 底部水平任务栏（主屏 3840×2160 物理，任务栏高 96）：托盘在右端
    const RECT host{0, 2064, 3840, 2160};
    const RECT tray{3400, 2064, 3840, 2160};
    SlotLayout lay = ComputeSlotLayout(host, tray, 200, 20, 6, 40);
    t.check(lay.placement == SlotPlacement::LeftOfTray && lay.rc.left == 3194 &&
                lay.rc.right == 3394 && lay.rc.top == 2102 && lay.rc.bottom == 2122 &&
                lay.avail_w == 3394,
            "slot: 常规左贴托盘（右缘=tray.left-6，垂直居中）");
    // 托盘贴左缘：左侧无空间 → 翻到托盘右侧
    const RECT tray_left{0, 2064, 40, 2160};
    lay = ComputeSlotLayout(host, tray_left, 200, 20, 6, 40);
    t.check(lay.placement == SlotPlacement::RightOfTray && lay.rc.left == 46 &&
                lay.rc.right == 246 && lay.avail_w == 3794,
            "slot: 托盘贴左缘 → 翻到右侧");
    // 两侧都放不下整宽：选可用宽较大侧落位，宽=可用宽
    const RECT host_narrow{0, 2064, 400, 2160};
    const RECT tray_mid{100, 2064, 300, 2160};
    lay = ComputeSlotLayout(host_narrow, tray_mid, 500, 20, 6, 40);
    t.check(lay.placement == SlotPlacement::LeftOfTray && lay.avail_w == 94 &&
                (lay.rc.right - lay.rc.left) == 94,
            "slot: 放不下整宽 → 可用宽侧落位（调用方裁切后复算）");
    // 两侧可用宽都低于最小可用宽 → NoSpace
    lay = ComputeSlotLayout(host_narrow, tray_mid, 30, 20, 6, 200);
    t.check(lay.placement == SlotPlacement::NoSpace, "slot: 两侧均低于最小可用宽 → NoSpace");
    // 垂直任务栏 / 空宿主 / 内容过高 → NoSpace
    const RECT vertical{0, 0, 96, 3840};
    lay = ComputeSlotLayout(vertical, RECT{0, 0, 96, 40}, 200, 20, 6, 40);
    t.check(lay.placement == SlotPlacement::NoSpace, "slot: 垂直任务栏 → NoSpace");
    lay = ComputeSlotLayout(RECT{}, tray, 200, 20, 6, 40);
    t.check(lay.placement == SlotPlacement::NoSpace, "slot: 空宿主 → NoSpace");
    lay = ComputeSlotLayout(host, tray, 200, 200, 6, 40);
    t.check(lay.placement == SlotPlacement::NoSpace, "slot: 内容高于宿主 → NoSpace");
    // 内容贴齐宿主左缘（无溢出）
    lay = ComputeSlotLayout(host, tray, 3394, 20, 6, 40);
    t.check(lay.placement == SlotPlacement::LeftOfTray && lay.rc.left == 0,
            "slot: 整宽贴齐宿主左缘");
    // 可见性：≥ 一半面积在监视器内才可见
    const RECT mon{0, 0, 3840, 2160};
    t.check(HostVisible(RECT{0, 2064, 3840, 2160}, mon), "slot: 宿主完整可见");
    t.check(!HostVisible(RECT{0, 2130, 3840, 2220}, mon), "slot: 宿主大部移出屏外 → 不可见");
    t.check(!HostVisible(RECT{0, 3840, 3840, 4000}, mon), "slot: 宿主完全离屏 → 不可见");
}

void TestSlotText(T& t) {
    const std::wstring ell = L"…";
    std::vector<DisplaySegment> in;
    auto mk = [&](const wchar_t* s) { in.push_back(DisplaySegment{s, RGB(255, 255, 255)}); };
    mk(L"abcd"); // 40
    mk(L"12345678"); // 80
    mk(L"wxyz"); // 40
    auto out = TruncateSlotSegs(in, 1000, 0.0f, ell, FakeSlotWidth, nullptr);
    t.check(out.size() == 3 && out[2].text == L"wxyz", "slottext: 放得下 → 原样返回");
    // 需要丢尾段并对次段截短加省略号
    out = TruncateSlotSegs(in, 100, 0.0f, ell, FakeSlotWidth, nullptr);
    t.check(out.size() == 2 && out[0].text == L"abcd" && out[1].text == L"12345…",
            "slottext: 超宽 → 前缀整段 + 次段截短加省略号");
    // 段间有间隙时截短宽度预算先扣间隙
    out = TruncateSlotSegs(in, 100, 5.0f, ell, FakeSlotWidth, nullptr);
    t.check(out.size() == 2 && out[1].text == L"1234…", "slottext: 间隙计入预算");
    // 首段过宽：只截首段
    std::vector<DisplaySegment> one;
    one.push_back(DisplaySegment{L"abcdefgh", RGB(255, 255, 255)});
    out = TruncateSlotSegs(one, 30, 0.0f, ell, FakeSlotWidth, nullptr);
    t.check(out.size() == 1 && out[0].text == L"ab…", "slottext: 首段超宽截短");
    // 连省略号都放不下 → 空
    out = TruncateSlotSegs(one, 8, 0.0f, ell, FakeSlotWidth, nullptr);
    t.check(out.empty(), "slottext: 放不下省略号 → 空");
    // 空输入
    out = TruncateSlotSegs({}, 100, 0.0f, ell, FakeSlotWidth, nullptr);
    t.check(out.empty(), "slottext: 空输入 → 空");
}

void TestSlotPalette(T& t) {
    t.check(ResolveSlotDarkText(0, true) && !ResolveSlotDarkText(0, false),
            "slotpal: 自动 → 浅色主题黑字/深色主题白字（与浮窗相反）");
    t.check(!ResolveSlotDarkText(1, true) && !ResolveSlotDarkText(1, false),
            "slotpal: 显式白字恒定");
    t.check(ResolveSlotDarkText(2, true) && ResolveSlotDarkText(2, false),
            "slotpal: 显式黑字恒定");
    // 字号约束
    t.check(ClampSlotFontPx(24, 96, 6, 10) == 24, "slotpal: 常规字号不裁剪");
    t.check(ClampSlotFontPx(90, 96, 6, 10) == 76, "slotpal: 超宿主高 → 收到上限");
    t.check(ClampSlotFontPx(24, 20, 6, 10) == 0, "slotpal: 宿主装不下最小字号 → 0");
}

// ---------- 嵌入条文本格式：单行条不得自动换行 ----------
// 2026-12-05 实测:值段按实测宽度绘制,布局框宽 =(px + w) - px 在 float32 下可能短一个 ulp,
// 默认换行的格式据此把「5h 100%」断成两行,第二行落在窗口外(嵌入条只剩「5h」)。
void TestSlotTextNoWrap(T& t) {
    Microsoft::WRL::ComPtr<IDWriteFactory> dwf;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   (IUnknown**)dwf.GetAddressOf()))) {
        t.check(false, "slotnowrap: DWrite 工厂创建失败");
        return;
    }
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt;
    t.check(SUCCEEDED(CreateSlotTextFormat(dwf.Get(), theme::UiFontFamily(), 19.0f, &fmt)) && fmt,
            "slotnowrap: 嵌入条文本格式可创建");
    if (!fmt) return;
    const DWRITE_WORD_WRAPPING wrap = fmt->GetWordWrapping();
    t.check(wrap == DWRITE_WORD_WRAPPING_NO_WRAP, "slotnowrap: 格式已关闭自动换行");
    // 绘制路径同款:实测宽 w(无换行测量盒)→ 布局框宽 =(px + w) - px,高度只容一行
    const wchar_t text[] = L"5h 100%";
    const UINT32 len = (UINT32)wcslen(text);
    Microsoft::WRL::ComPtr<IDWriteTextLayout> lay;
    dwf->CreateTextLayout(text, len, fmt.Get(), 16384.0f, 16384.0f, &lay);
    DWRITE_TEXT_METRICS m{};
    if (lay) lay->GetMetrics(&m);
    const float w = m.width;
    int probed = 0, wrapped = 0;
    for (float px = 0.0f; px < 700.0f; px += 0.037f) {
        const float right = px + w;
        const float box_w = right - px;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> box;
        dwf->CreateTextLayout(text, len, fmt.Get(), box_w, 32.0f, &box);
        DWRITE_TEXT_METRICS bm{};
        if (box) box->GetMetrics(&bm);
        ++probed;
        if (bm.lineCount != 1) ++wrapped;
    }
    char info[96];
    sprintf_s(info, "slotnowrap: 扫描 %d 个横坐标，折行 %d 个", probed, wrapped);
    t.info(info);
    t.check(w > 0.0f && probed > 1000 && wrapped == 0, "slotnowrap: 任意横坐标下值段不折行");
}

// ---------- 圆环条目（Rings 模式） ----------
void TestRingItems(T& t) {
    int64_t now = NowUnix(), mono = NowMono();
    DisplayOptions opt;
    ProviderSnapshot k = MakeKimiTestSnapshot(now);
    ProviderSnapshot d = MakeDeepSeekTestSnapshot(now);
    ProviderSnapshot c = MakeCodexTestSnapshot(now);
    ProviderSnapshot g = MakeGlmTestSnapshot(now);
    auto accs = FixtureAccounts();
    ProviderSnapshot snaps0[4] = {k, c, d, g};
    auto rings = BuildRingItems(ViewsOf(accs, snaps0), opt, now, mono, 300);
    t.check(rings.size() == 4, "rings: 四账户四环");
    t.check(rings[0].badge == L'K' && rings[1].badge == L'C' && rings[2].badge == L'D' &&
                rings[3].badge == L'G',
            "rings: 徽章字母 K/C/D/G（卡序=视图序）");
    // 百分比环:取 5h 窗口(夹具 81%)环心带 %
    t.check(rings[0].arc_percent == 81 && rings[0].center == L"81%" && !rings[0].full_ring,
            "rings: Kimi 环=5h 剩余 81%");
    // 金额环:满环 + 金额文本(≥10 取整数,环内空间有限;精确值看详情)
    t.check(rings[2].full_ring && rings[2].arc_percent == -1 &&
                rings[2].center == L"¥23",
            "rings: DeepSeek 满环 + 金额");
    t.check(rings[1].arc_percent == 70 && rings[3].arc_percent == 70,
            "rings: Codex/GLM 环 70%");
    // 未配置 → 灰环占位
    ProviderSnapshot uncs[4] = {UnconfSnap(AccountType::Kimi), UnconfSnap(AccountType::Codex),
                                UnconfSnap(AccountType::Deepseek),
                                UnconfSnap(AccountType::Glm)};
    auto r2 = BuildRingItems(ViewsOf(accs, uncs), opt, now, mono, 300);
    t.check(r2.size() == 4 && r2[0].unconfigured && r2[0].center == L"—",
            "rings: 未配置 → 灰环");
    // 低额:余额 ≤ 阈值(5) → 琥珀("¥2.07" 5 字符保留两位小数)
    ProviderSnapshot dlow = d;
    dlow.balances[0].total_raw = "2.07";
    ProviderSnapshot snaps_low[4] = {k, c, dlow, g};
    auto r4 = BuildRingItems(ViewsOf(accs, snaps_low), opt, now, mono, 300);
    t.check(r4[2].low && r4[2].value_color == RGB(255, 176, 32),
            "rings: 余额低于阈值 → 琥珀");
    t.check(r4[2].center == L"¥2.07", "rings: <¥10 保留两位小数");
    // 旧数据 → stale 标记(overlay 据此半透明)
    k.from_cache = true;
    ProviderSnapshot snaps_st[4] = {k, c, d, g};
    auto r3 = BuildRingItems(ViewsOf(accs, snaps_st), opt, now, mono, 300);
    t.check(r3[0].stale, "rings: 缓存/离线 → stale");
}

// 字号阶梯约束：档位单调、辅助文字下限 ≥12（视觉规范「文字大小不一」的护栏；
// 主窗口已用 TypeSize 枚举参数编译期禁绝裸字号，这里守 token 本身的取值）
void TestTypeRamp(T& t) {
    const float hero = theme::TypeSizeDip(theme::TypeSize::Hero);
    const float num = theme::TypeSizeDip(theme::TypeSize::Num);
    const float head = theme::TypeSizeDip(theme::TypeSize::Head);
    const float body = theme::TypeSizeDip(theme::TypeSize::Body);
    const float cap = theme::TypeSizeDip(theme::TypeSize::Cap);
    t.check(hero > num && num > head && head > body,
            "ramp: Hero > Num > Head > Body 单调递减");
    t.check(body >= 12.0f && cap >= 12.0f, "ramp: 辅助文字下限 ≥ 12 dip");
    t.check(theme::TypeSizeDip(static_cast<theme::TypeSize>(99)) == body,
            "ramp: 越界枚举回退 Body");
}

// ---------- 用量历史：采样/去重/清理（A 迭代） ----------
void TestHistorySampling(T& t) {
    AccountConfig acc;
    acc.id = "acc1";
    acc.type = AccountType::Kimi;
    ProviderSnapshot s = MakeKimiTestSnapshot(NowUnix());
    s.status = FetchStatus::Ok;
    AccountHistory h;
    RecordSnapshotSamples(h, acc, s, 1000);
    RecordSnapshotSamples(h, acc, s, 1000 + 60); // 同值 10 分钟内 → 去重
    bool deduped = true;
    for (const auto& w : h.windows)
        for (const auto& smp : w.samples)
            if (smp.t_utc == 1000 + 60) deduped = false;
    t.check(!h.windows.empty() && deduped, "hist: 同值 10 分钟内采样去重");
    t.check(h.account_id == "acc1", "hist: 采样归属账户");

    // 值变化 → 记录新样本
    ProviderSnapshot s2 = s;
    for (auto& w : s2.windows)
        if (w.remaining_percent > 0) w.remaining_percent = (int32_t)(w.remaining_percent / 2);
    RecordSnapshotSamples(h, acc, s2, 1000 + 3600);
    int total = 0;
    for (const auto& w : h.windows) total += (int)w.samples.size();
    t.check(total >= 2, "hist: 值变化记录新样本");
    // Purge：保留新鲜样本（含 30 天保留期截断；样本时间 ≈1000s 与 4600s 均属"新鲜"）
    UsageHistory store;
    store.accounts.push_back(h);
    store.Purge(1000 + 3600);
    total = 0;
    for (const auto& w : store.accounts[0].windows) total += (int)w.samples.size();
    t.check(total >= 2, "hist: Purge 保留新鲜样本");
}

void TestDepletionEstimate(T& t) {
    const int64_t now = NowUnix();
    // 线性消耗：80→50 用 1.5h（-20%/h），预计 50/20 = 2.5h = 9000s
    std::vector<UsageSample> drain = {
        {now - 5400, 80}, {now - 3600, 70}, {now - 1800, 60}, {now, 50}};
    auto e = EstimateDepletion(drain, now);
    t.check(e.valid && e.pct_per_hour < -19.0 && e.pct_per_hour > -21.0,
            "eta: 线性消耗速率 ≈ -20%/h");
    t.check(e.eta_seconds > 8900 && e.eta_seconds < 9100, "eta: 预计 2.5 小时用尽");
    // 平稳 → 不估
    std::vector<UsageSample> flat = {{now - 3600, 50}, {now - 1800, 50}, {now, 50}};
    t.check(!EstimateDepletion(flat, now).valid, "eta: 平稳序列不估用尽");
    // 净恢复 → 不估
    std::vector<UsageSample> rise = {{now - 3600, 40}, {now - 1800, 45}, {now, 50}};
    t.check(!EstimateDepletion(rise, now).valid, "eta: 净恢复不估用尽");
    // 样本不足 / 跨度过短 → 不估
    std::vector<UsageSample> few = {{now - 600, 60}, {now, 50}};
    t.check(!EstimateDepletion(few, now).valid, "eta: 样本不足不估");
    std::vector<UsageSample> short_span = {
        {now - 300, 60}, {now - 200, 55}, {now, 50}};
    t.check(!EstimateDepletion(short_span, now).valid, "eta: 跨度 <20 分钟不估");
}

void TestTodaySpend(T& t) {
    // 用「今日本地 0 点」合成时间戳，任何时刻跑测试都成立
    time_t tt = (time_t)NowUnix();
    struct tm ltm{};
    localtime_s(&ltm, &tt);
    ltm.tm_hour = 0;
    ltm.tm_min = 0;
    ltm.tm_sec = 0;
    const int64_t mid = (int64_t)mktime(&ltm);
    BalanceHistory b;
    b.currency = "CNY";
    b.samples = {{mid + 60, "100.00"}, {mid + 3600, "95.50"}, {mid + 7200, "88.00"}};
    std::string spend;
    t.check(TodaySpend(b, mid + 7200, spend) && spend == "12.00",
            "spend: 今日消耗 100.00→88.00 = 12.00");
    // 净增加（充值）→ 不显示
    BalanceHistory b2;
    b2.currency = "CNY";
    b2.samples = {{mid + 60, "50.00"}, {mid + 3600, "80.00"}};
    t.check(!TodaySpend(b2, mid + 3600, spend), "spend: 净增加（充值）不显示");
    // 样本不足 → 不显示
    BalanceHistory b3;
    b3.samples = {{mid + 60, "50.00"}};
    t.check(!TodaySpend(b3, mid + 3600, spend), "spend: 样本不足不显示");
}

void TestDailyBalanceReport(T& t) {
    // 合成今日本地 0 点与昨日本地 0 点，任何时区/任何时刻跑自测均稳定成立
    time_t tt = (time_t)NowUnix();
    struct tm today_tm{};
    localtime_s(&today_tm, &tt);
    today_tm.tm_hour = 0;
    today_tm.tm_min = 0;
    today_tm.tm_sec = 0;
    today_tm.tm_isdst = -1;
    const int64_t today_mid = (int64_t)mktime(&today_tm);
    struct tm yest_tm = today_tm;
    yest_tm.tm_mday -= 1;
    yest_tm.tm_isdst = -1;
    const int64_t yest_mid = (int64_t)mktime(&yest_tm);
    const int64_t now_9am = today_mid + 9 * 3600 + 300; // 今日 09:05

    // 1) 正常昨日多段消耗 + 忽略今日样本
    {
        BalanceHistory b;
        b.currency = "CNY";
        b.samples = {
            {yest_mid - 1800, "100.00"},
            {yest_mid + 3600, "95.50"},
            {yest_mid + 20 * 3600, "88.25"},
            {today_mid + 3600, "80.00"}, // 今日消耗不得算入昨日
        };
        auto r = ComputeYesterdaySpend(b, now_9am);
        t.check(r.has_data && !r.partial && !r.recharged &&
                    FormatMoney(r.spend, "CNY") == "¥11.75",
                "daily: 正常多段消耗 100.00→88.25 = ¥11.75（不含今日样本）");
    }
    // 2) 昨日无变动（消耗 0.00）仍有数据
    {
        BalanceHistory b;
        b.currency = "CNY";
        b.samples = {{yest_mid - 3600, "21.19"}, {yest_mid + 12 * 3600, "21.19"}};
        auto r = ComputeYesterdaySpend(b, now_9am);
        t.check(r.has_data && !r.partial && !r.recharged && r.spend.unit == 0,
                "daily: 昨日余额未变动 → has_data=true, spend=0");
    }
    // 3) 亚美分精度：单笔 0.003 显示 <$0.01；多笔 0.004×3 累加得 $0.01（不逐段截断）
    {
        BalanceHistory b1;
        b1.currency = "USD";
        b1.samples = {{yest_mid - 600, "9.951"}, {yest_mid + 7200, "9.948"}};
        auto r1 = ComputeYesterdaySpend(b1, now_9am);
        t.check(r1.has_data && FormatMoney(r1.spend, "USD") == "<$0.01",
                "daily: 亚美分单笔消耗 0.003 → <$0.01");

        BalanceHistory b2;
        b2.currency = "USD";
        b2.samples = {
            {yest_mid - 600, "10.000"},
            {yest_mid + 3600, "9.996"},
            {yest_mid + 7200, "9.992"},
            {yest_mid + 10800, "9.988"},
        };
        auto r2 = ComputeYesterdaySpend(b2, now_9am);
        t.check(r2.has_data && FormatMoney(r2.spend, "USD") == "$0.01",
                "daily: 亚美分逐段全精度累加 0.004×3 = 0.012 → $0.01");
    }
    // 4) 期间充值：10.00 → 6.50 → 56.50 → 52.30 消耗 ¥7.70，充值 ¥50.00
    {
        BalanceHistory b;
        b.currency = "CNY";
        b.samples = {
            {yest_mid - 600, "10.00"},
            {yest_mid + 4 * 3600, "6.50"},
            {yest_mid + 8 * 3600, "56.50"},
            {yest_mid + 16 * 3600, "52.30"},
        };
        auto r = ComputeYesterdaySpend(b, now_9am);
        t.check(r.has_data && !r.partial && r.recharged &&
                    FormatMoney(r.spend, "CNY") == "¥7.70" &&
                    FormatMoney(r.recharged_amount, "CNY") == "¥50.00",
                "daily: 昨日期间充值不掩盖消耗（¥7.70 + 期间充值 ¥50.00）");
    }
    // 5) OpenRouter 无上限 Key（spend_counter=true）：单调增为消耗，回落视为周期重置
    {
        BalanceHistory b;
        b.currency = "USD";
        b.samples = {
            {yest_mid - 300, "1.00"},
            {yest_mid + 6 * 3600, "2.50"}, // +1.50
            {yest_mid + 12 * 3600, "0.20"}, // 周期重置后再用 0.20
        };
        auto r = ComputeYesterdaySpend(b, now_9am, true);
        t.check(r.has_data && FormatMoney(r.spend, "USD") == "$1.70",
                "daily: spend_counter 模式累加增长并兼容周期重置（$1.70）");
    }
    // 6) 部分覆盖与陈旧前锚（>36h）：不同值降级 partial，相同值仍完整覆盖
    {
        BalanceHistory b_new;
        b_new.currency = "CNY";
        b_new.samples = {{yest_mid + 14 * 3600, "20.00"}, {yest_mid + 22 * 3600, "18.80"}};
        auto rn = ComputeYesterdaySpend(b_new, now_9am);
        t.check(rn.has_data && rn.partial && rn.coverage_start_utc == yest_mid + 14 * 3600 &&
                    FormatMoney(rn.spend, "CNY") == "¥1.20",
                "daily: 无昨日 0 点前样本时按昨日首尾采样并标注 partial");

        BalanceHistory b_stale_diff;
        b_stale_diff.currency = "USD";
        b_stale_diff.samples = {
            {yest_mid - 72 * 3600, "50.00"}, // 3 天前，关机跨日
            {yest_mid + 10 * 3600, "40.00"},
            {yest_mid + 20 * 3600, "38.50"},
        };
        auto rsd = ComputeYesterdaySpend(b_stale_diff, now_9am);
        t.check(rsd.has_data && rsd.partial && FormatMoney(rsd.spend, "USD") == "$1.50",
                "daily: 前锚超 36h 且余额不同时防串日，降级 partial 算 $1.50");

        BalanceHistory b_stale_same;
        b_stale_same.currency = "USD";
        b_stale_same.samples = {
            {yest_mid - 72 * 3600, "40.00"},
            {yest_mid + 10 * 3600, "40.00"},
        };
        auto rss = ComputeYesterdaySpend(b_stale_same, now_9am);
        t.check(rss.has_data && !rss.partial && rss.spend.unit == 0,
                "daily: 前锚超 36h 但余额未变，仍完整覆盖且消耗为 0");

        BalanceHistory b_none;
        b_none.currency = "CNY";
        b_none.samples = {{yest_mid - 3600, "20.00"}, {today_mid + 3600, "19.00"}};
        auto r0 = ComputeYesterdaySpend(b_none, now_9am);
        t.check(!r0.has_data, "daily: 昨日零采样 → has_data=false");
    }
    // 7) 调度判定 ShouldSendDailyReport
    {
        const std::string today_s = notify::LocalDateString(now_9am);
        const std::string yest_s = notify::YesterdayLocalDateString(now_9am);
        t.check(!today_s.empty() && !yest_s.empty() && today_s != yest_s,
                "daily: 今日/昨日本地日期串非空且不相等");
        t.check(!notify::ShouldSendDailyReport(today_mid + 8 * 3600 + 3540, 9, yest_s),
                "daily: 08:59 早于 09:00 不触发");
        t.check(notify::ShouldSendDailyReport(today_mid + 9 * 3600, 9, yest_s),
                "daily: 09:00 且上次日期为昨日 → 触发");
        t.check(notify::ShouldSendDailyReport(today_mid + 15 * 3600, 9, ""),
                "daily: 15:00 晚开机且未发送过 → 自动补发");
        t.check(!notify::ShouldSendDailyReport(today_mid + 15 * 3600, 9, today_s),
                "daily: 今日已发 → 不重复触发");
    }
    // 8) 日报构建 BuildDailyBalanceReport（DeepSeek + OpenRouter + 过滤 Kimi/停用账户 + 同币种合计）
    {
        AccountConfig a_kimi{"kimi", AccountType::Kimi, "Kimi", true, true, true, 1};
        AccountConfig a_ds1{"ds1", AccountType::Deepseek, "DeepSeek", true, true, true, 1};
        AccountConfig a_ds2{"ds2", AccountType::Deepseek, "DeepSeek 备用", true, true, false, 1};
        AccountConfig a_or{"or1", AccountType::OpenRouter, "OpenRouter", true, true, false, 1};
        AccountConfig a_off{"ds_off", AccountType::Deepseek, "已停用", false, true, false, 1};

        ProviderSnapshot s_kimi = MakeKimiTestSnapshot(now_9am);
        ProviderSnapshot s_ds1 = MakeDeepSeekTestSnapshot(now_9am);
        s_ds1.balances[0].total_raw = "17.74";
        ProviderSnapshot s_ds2 = MakeDeepSeekTestSnapshot(now_9am);
        s_ds2.balances[0].total_raw = "48.00";
        ProviderSnapshot s_or = MakeOpenRouterTestSnapshot(now_9am);
        s_or.balances[0].total_raw = "9.951";
        ProviderSnapshot s_off = MakeDeepSeekTestSnapshot(now_9am);

        UsageHistory hist;
        AccountHistory h_ds1;
        h_ds1.account_id = "ds1";
        h_ds1.balance = {"CNY", {{yest_mid - 300, "21.19"}, {yest_mid + 20 * 3600, "17.74"}}};
        AccountHistory h_ds2;
        h_ds2.account_id = "ds2";
        h_ds2.balance = {"CNY", {{yest_mid - 300, "50.00"}, {yest_mid + 20 * 3600, "48.00"}}};
        AccountHistory h_or;
        h_or.account_id = "or1";
        h_or.balance = {"USD", {{yest_mid - 300, "9.951"}, {yest_mid + 20 * 3600, "9.951"}}};
        hist.accounts = {h_ds1, h_ds2, h_or};

        std::vector<AccountView> views = {
            {&a_kimi, &s_kimi}, {&a_ds1, &s_ds1}, {&a_ds2, &s_ds2}, {&a_or, &s_or}, {&a_off, &s_off},
        };
        auto rep = notify::BuildDailyBalanceReport(views, hist, now_9am);
        t.check(rep.has_accounts && rep.title.find(L"余额消耗日报") != std::wstring::npos &&
                    rep.body.find(L"DeepSeek：昨日消耗 ¥3.45 · 当前余额 ¥17.74") != std::wstring::npos &&
                    rep.body.find(L"DeepSeek 备用：昨日消耗 ¥2.00 · 当前余额 ¥48.00") != std::wstring::npos &&
                    rep.body.find(L"OpenRouter：昨日无消耗 · 当前余额 $9.95") != std::wstring::npos &&
                    rep.body.find(L"合计（CNY）：¥5.45") != std::wstring::npos &&
                    rep.body.find(L"Kimi") == std::wstring::npos &&
                    rep.body.find(L"已停用") == std::wstring::npos &&
                    rep.body.find(L"合计（USD）") == std::wstring::npos,
                "daily: 日报汇总 DeepSeek/OpenRouter（含仅面板账户）、过滤周期/停用账户、同币种≥2 才写合计");

        // 无余额类账户时 has_accounts=false
        std::vector<AccountView> only_kimi = {{&a_kimi, &s_kimi}};
        auto rep_empty = notify::BuildDailyBalanceReport(only_kimi, hist, now_9am);
        t.check(!rep_empty.has_accounts, "daily: 无余额类账户 → has_accounts=false");
    }
    // 9) 配置/缓存/单样本历史落盘 roundtrip
    {
        AppConfig c;
        c.notify.agent_enabled = true;
        c.notify.agent_target = "feishu";
        c.notify.daily_report_enabled = true;
        c.notify.daily_report_hour = 8;
        AppConfig c2;
        t.check(ConfigIo::Load(ConfigIo::Dump(c), c2) && c2.notify.daily_report_enabled &&
                    c2.notify.daily_report_hour == 8,
                "daily: config.json 往返保留 daily_report_enabled 与 daily_report_hour");
        // 越界小时钳制
        AppConfig c3;
        t.check(ConfigIo::Load("{\"notify\":{\"daily_report_hour\":99}}", c3) &&
                    c3.notify.daily_report_hour == 23,
                "daily: config.json 越界发送小时钳制到 23");

        CacheData cd;
        cd.saved_at_utc = 12345;
        cd.daily_report_last_date = "2026-12-13";
        CacheData cd2;
        t.check(CacheJson::Parse(CacheJson::Dump(cd), cd2) &&
                    cd2.daily_report_last_date == "2026-12-13",
                "daily: cache.json 往返保留 daily_report_last_date");

        UsageHistory h1;
        AccountHistory a1;
        a1.account_id = "or_new";
        a1.balance = {"USD", {{1000, "10.00"}}};
        h1.accounts.push_back(a1);
        UsageHistory h2;
        int64_t sv = 0;
        t.check(HistoryJson::Parse(HistoryJson::Dump(h1, 2000), h2, sv) &&
                    h2.accounts.size() == 1 && h2.accounts[0].balance.samples.size() == 1 &&
                    h2.accounts[0].balance.samples[0].total_raw == "10.00",
                "daily: history.json 单条余额样本也可持久化（新账户关机不丢日初锚点）");
    }
}

void TestHistoryJsonRoundtrip(T& t) {
    UsageHistory h;
    AccountHistory a;
    a.account_id = "acc9";
    a.windows.push_back({"kimi_rolling_18000s", {{1000, 62}, {5000, 50}}});
    a.balance.currency = "CNY";
    a.balance.samples = {{1000, "23.45"}, {5000, "20.10"}};
    h.accounts.push_back(a);
    AccountHistory cx; // codex 段：身份锚随盘
    cx.account_id = "codex";
    cx.identity_key = "0123456789abcdef";
    cx.windows.push_back({"codex_5h", {{1000, 80}, {5000, 71}}});
    h.accounts.push_back(cx);
    std::string text = HistoryJson::Dump(h, 9999);
    UsageHistory out;
    int64_t saved = 0;
    t.check(HistoryJson::Parse(text, out, saved), "histjson: Dump→Parse 成功");
    t.check(saved == 9999 && out.accounts.size() == 2 &&
                out.accounts[0].account_id == "acc9",
            "histjson: 账户与保存时刻一致");
    t.check(out.accounts[0].windows.size() == 1 &&
                out.accounts[0].windows[0].stable_key == "kimi_rolling_18000s" &&
                out.accounts[0].windows[0].samples.size() == 2 &&
                out.accounts[0].windows[0].samples[1].pct == 50,
            "histjson: 窗口样本 roundtrip 一致");
    t.check(out.accounts[0].balance.currency == "CNY" &&
                out.accounts[0].balance.samples[1].total_raw == "20.10",
            "histjson: 余额样本 roundtrip 一致");
    t.check(out.accounts[1].identity_key == "0123456789abcdef" &&
                out.accounts[1].windows[0].stable_key == "codex_5h" &&
                out.accounts[1].windows[0].samples[1].pct == 71,
            "histjson: codex 身份锚与样本 roundtrip 一致");
    // 旧版文件（无 ik 字段）→ identity_key 为空，可正常加载
    std::string legacy =
        "{\"version\":1,\"saved_at_utc\":1,\"accounts\":[{\"id\":\"codex\","
        "\"windows\":[{\"key\":\"codex_5h\",\"samples\":[[1,90]]}]}]}";
    UsageHistory out2;
    t.check(HistoryJson::Parse(legacy, out2, saved) &&
                out2.accounts.size() == 1 && out2.accounts[0].identity_key.empty() &&
                out2.accounts[0].windows[0].samples[0].pct == 90,
            "histjson: 旧版无 ik 字段 → 空键兼容加载");
}

// ---------- codex 历史身份锚：键建立/一致/换账户清段 ----------
void TestIdentityKeyIsolation(T& t) {
    // Fnv1a64Hex：确定性、可区分、定长 16 hex、空输入 → 空
    t.check(Fnv1a64Hex("acct-a") == Fnv1a64Hex("acct-a") &&
                Fnv1a64Hex("acct-a") != Fnv1a64Hex("acct-b") &&
                Fnv1a64Hex("acct-a").size() == 16 && Fnv1a64Hex("").empty(),
            "idk: 哈希确定性/可区分/定长/空入空出");
    AccountHistory h;
    h.account_id = "codex";
    h.identity_key = Fnv1a64Hex("acct-a");
    h.windows.push_back({"codex_5h", {{1000, 60}, {2000, 55}}});
    h.balance.currency = "CNY"; // codex 不应留余额序列，清段后须为空
    h.balance.samples.push_back({1000, "1.00"});
    t.check(!ApplyIdentityKey(h, h.identity_key), "idk: 键一致不清段");
    t.check(h.windows.size() == 1 && h.windows[0].samples.size() == 2,
            "idk: 键一致数据保留");
    t.check(ApplyIdentityKey(h, "ffffffffffffffff"), "idk: 键变化触发清段");
    t.check(h.identity_key == "ffffffffffffffff" && h.windows.empty() &&
                h.balance.samples.empty() && h.balance.currency.empty(),
            "idk: 换账户后序列清空、新键生效");
    // 空键无操作（调用方在锚不上时不采样，双保险）
    t.check(!ApplyIdentityKey(h, "") && h.identity_key == "ffffffffffffffff",
            "idk: 空 key 无操作");
    // 旧版磁盘段（无键有数据）：首次补锚、数据保留、不算清段
    AccountHistory legacy;
    legacy.account_id = "codex";
    legacy.windows.push_back({"codex_5h", {{1000, 60}}});
    t.check(!ApplyIdentityKey(legacy, "aaaaaaaaaaaaaaaa") &&
                legacy.identity_key == "aaaaaaaaaaaaaaaa" &&
                legacy.windows.size() == 1,
            "idk: 旧段无键 → 补锚且数据保留");
}

// ---------- 卡片拖拽排序（F3）：可见元素移动、隐藏元素原位 ----------
void TestMoveVisible(T& t) {
    auto mk = [](const char* id, bool vis) {
        AccountConfig a;
        a.id = id;
        a.card_visible = vis;
        return a;
    };
    std::vector<AccountConfig> v = {mk("a", true), mk("b", false), mk("c", true),
                                    mk("d", true)};
    // 可见序 [a,c,d]：把第 0 个可见（a）移到可见位 2 → 可见序 [c,d,a]，b 原位
    MoveVisibleInVector(v, 0, 2, [](const AccountConfig& a) { return a.card_visible; });
    t.check(v.size() == 4 && v[0].id == "c" && v[1].id == "b" && v[2].id == "d" &&
                v[3].id == "a",
            "move: 可见位 0→2，隐藏元素原位保留");
    // 相邻移动：[c,b,d,a] 可见序 [c,d,a] 中把 d（位 1）移到 0 → 可见序 [d,c,a]
    MoveVisibleInVector(v, 1, 0, [](const AccountConfig& a) { return a.card_visible; });
    t.check(v[0].id == "d" && v[1].id == "b" && v[2].id == "c" && v[3].id == "a",
            "move: 相邻前移生效");
    // 目标越界钳制到末位：可见序 [d,c,a] 把 d（位 0）移到 99→末位 → 可见序 [c,a,d]
    MoveVisibleInVector(v, 0, 99, [](const AccountConfig& a) { return a.card_visible; });
    t.check(v[0].id == "c" && v[2].id == "a" && v[3].id == "d",
            "move: 目标越界钳制到末位");
}

// ---------- 双主题调色板（F1）：两套 token 可切换且关键色不重合 ----------
void TestThemePalettes(T& t) {
    theme::SetUiTheme(true);
    const COLORREF d_bg = theme::kSbg, d_text = theme::kSOnSurf, d_prim = theme::kSPrimary;
    t.check(theme::UiIsDark(), "palette: 默认深色");
    theme::SetUiTheme(false);
    t.check(!theme::UiIsDark(), "palette: 可切浅色");
    t.check(theme::kSbg != d_bg && theme::kSOnSurf != d_text &&
                theme::kSPrimary != d_prim,
            "palette: 浅色关键 token 与深色不重合");
    // 恢复深色（进程其余部分假定深色基线）
    theme::SetUiTheme(true);
    t.check(theme::UiIsDark() && theme::kSbg == d_bg, "palette: 恢复深色一致");
}

// ---------- 手动刷新回显汇总（第十一轮：刷新被拒不再静默） ----------
void TestRefreshFeedback(T& t) {
    int kind = -1;
    std::wstring text;
    // 全部启动：成功口径；多张附拒绝尾注
    ManualKickSummary s = SummarizeManualKicks(
        {ManualKick::Started, ManualKick::Started, ManualKick::Started});
    ManualKickEchoText(s, &kind, &text);
    t.check(kind == 1 && text == L"已开始刷新 3 张卡片", "kick: 全部启动→成功文案");
    // 启动 + 节流混合：成功为主，尾注提示被跳过的张数
    s = SummarizeManualKicks({ManualKick::Started, ManualKick::Throttled});
    ManualKickEchoText(s, &kind, &text);
    t.check(kind == 1 && text == L"已开始刷新 1 张卡片，1 张刚刷新过",
            "kick: 混合节流→成功+尾注");
    // 全部节流（60s 手动间隔）
    s = SummarizeManualKicks({ManualKick::Throttled, ManualKick::Throttled});
    ManualKickEchoText(s, &kind, &text);
    t.check(kind == 0 && text == L"刚刚已刷新过，请 1 分钟后再试", "kick: 全节流→稍后再试");
    // 限频：Retry-After 剩余秒数取整为分钟
    s = SummarizeManualKicks({ManualKick::RateLimited, ManualKick::Started});
    t.check(s.started == 1 && s.rate_limited == 1 && s.total == 2, "kick: 混合限频计数");
    s.rate_limited = 1;
    s.started = 0;
    s.retry_after_sec = 130;
    ManualKickEchoText(s, &kind, &text);
    t.check(kind == 0 && text == L"平台限频中，约 3 分钟后可再刷新", "kick: 限频→分钟口径");
    s.retry_after_sec = 30;
    ManualKickEchoText(s, &kind, &text);
    t.check(text == L"平台限频中，请稍后再试", "kick: 限频<60s→无分钟");
    // 未配置 Key 优先于「没有可刷新」
    s = SummarizeManualKicks({ManualKick::NotConfigured, ManualKick::Disabled});
    ManualKickEchoText(s, &kind, &text);
    t.check(kind == 0 && text == L"请先在卡片设置中配置 API Key", "kick: 未配置→指引文案");
    // 在途请求：合并触发语义
    s = SummarizeManualKicks({ManualKick::InFlight});
    ManualKickEchoText(s, &kind, &text);
    t.check(kind == 0 && text == L"已在查询中，请稍候", "kick: 在途→等待提示");
    // 空账户/全停用
    s = SummarizeManualKicks({});
    ManualKickEchoText(s, &kind, &text);
    t.check(kind == 0 && text == L"没有可刷新的卡片", "kick: 空账户→无可刷新");
}

// ---------- P0 产品重构纯函数测试（续航赛跑 / Key 识别 / 三态迁移 / 多池提权） ----------
void TestP0Redesign(T& t) {
    const auto npos = std::wstring::npos;
    // 1. ComputeRunwayVerdict：稳撑 / 紧绷 / 提前耗尽 / 已耗尽 / 节奏健康
    {
        DepletionEstimate est;
        est.valid = true;
        est.pct_per_hour = -10.0;
        est.eta_seconds = 4 * 3600;
        auto safe = ComputeRunwayVerdict(42, false, 5 * 3600, 81 * 60, est);
        t.check(safe.verdict == RunwayVerdict::Safe && safe.tone == DetailTone::Ok &&
                    safe.summary == L"稳撑至重置" && safe.time_left_pct > 25.0f &&
                    safe.time_left_pct < 30.0f,
                "p0-runway: ETA 4h > 重置 1h21m → 稳撑至重置");

        est.eta_seconds = 3 * 3600 + 27 * 60;
        auto tight = ComputeRunwayVerdict(68, false, 5 * 3600, 3 * 3600 + 13 * 60, est);
        t.check(tight.verdict == RunwayVerdict::Tight && tight.tone == DetailTone::Warn &&
                    tight.summary.find(L"安全垫仅剩") != npos,
                "p0-runway: 仅余 14 分钟安全垫 → 紧绷预警");

        est.eta_seconds = 3600;
        auto dep = ComputeRunwayVerdict(20, false, 5 * 3600, 2 * 3600, est);
        t.check(dep.verdict == RunwayVerdict::WillDeplete &&
                    dep.summary.find(L"预计提前") != npos,
                "p0-runway: ETA 1h < 重置 2h → 预计提前耗尽");

        DepletionEstimate none;
        auto zero = ComputeRunwayVerdict(0, false, 5 * 3600, 1800, none);
        t.check(zero.verdict == RunwayVerdict::WillDeplete && zero.tone == DetailTone::Bad &&
                    zero.summary.find(L"已耗尽") != npos,
                "p0-runway: 剩余 0% → 已耗尽");

        auto pace = ComputeRunwayVerdict(80, false, 5 * 3600, 2 * 3600, none);
        t.check(pace.verdict == RunwayVerdict::PaceHealthy && pace.tone == DetailTone::Ok,
                "p0-runway: 无消耗速率且剩余% > 剩余时间% → 节奏健康");

        // 兜底分级（无速率）：剩余百分比取整、刚重置的头几分钟只有零点几个百分点的出入，
        // 3 个百分点容差内算同步——不再把刚重置的 5h 窗口（99% vs 99.3%）说成「消耗略快」
        auto fresh = ComputeRunwayVerdict(99, false, 5 * 3600, 4 * 3600 + 58 * 60, none);
        t.check(fresh.verdict == RunwayVerdict::PaceHealthy && fresh.tone == DetailTone::Ok &&
                    fresh.summary == L"余量充裕 · 节奏健康",
                "p0-runway: 刚重置 99% vs 剩余时间 99.3%（容差内）→ 节奏健康");
        const int64_t week = 7 * 86400;
        auto slight = ComputeRunwayVerdict(40, false, week, week * 60 / 100, none);
        t.check(slight.verdict == RunwayVerdict::PaceHealthy && slight.tone == DetailTone::Neutral &&
                    slight.summary == L"消耗略快于周期进度",
                "p0-runway: 消耗进度 ÷ 时间进度 = 1.5 → 略快");
        auto ahead = ComputeRunwayVerdict(35, false, week, week * 60 / 100, none);
        t.check(ahead.verdict == RunwayVerdict::AheadOfPace && ahead.tone == DetailTone::Warn &&
                    ahead.summary == L"消耗明显快于周期进度",
                "p0-runway: 进度比 1.63 → 明显快（琥珀）");
        // 真机场景：周余 20%、周期才过 31.5%，近 2h 无净消耗 → 按周期均速外撑不到重置
        auto severe = ComputeRunwayVerdict(20, false, week, week * 685 / 1000, none);
        t.check(severe.verdict == RunwayVerdict::WillDeplete && severe.tone == DetailTone::Bad &&
                    severe.margin_sec < 0 && severe.summary.find(L"预计提前") != npos &&
                    severe.summary.find(L"耗尽") != npos,
                "p0-runway: 进度比 2.54（周余 20% 才过 31.5%）→ 按周期均速提前耗尽（红）");

        auto inv = ComputeRunwayVerdict(-1, false, 5 * 3600, 1800, none);
        t.check(inv.verdict == RunwayVerdict::None, "p0-runway: 无效百分比 → None");

        // 5h 满额无 resetTime 时回退到 7d 窗口评估续航条（GLM / Antigravity 真机场景）
        const int64_t now = MakeUnixForTest(2026, 11, 28, 12, 0, 0);

        // 速率拟合不跨重置点：重置前的旧样本（42% → 34%）不参与，只用重置后的 99 / 98 / 97
        {
            std::vector<UsageSample> s;
            for (int i = 0; i < 9; ++i) s.push_back({now - 9000 + i * 840, 42 - i}); // now-150m … now-38m
            s.push_back({now - 1500, 99});                                           // 重置在 now-30m
            s.push_back({now - 600, 98});
            s.push_back({now, 97});
            const auto cross = EstimateDepletion(s, now);
            const auto cut = EstimateDepletion(s, now, now - 1800);
            t.check(!cross.valid && cut.valid && cut.pct_per_hour < -4.7 &&
                        cut.pct_per_hour > -4.8 && cut.eta_seconds > 20 * 3600 &&
                        cut.eta_seconds < 21 * 3600,
                    "p0-runway: 跨重置的 2h 拟合斜率为正估不出；限定窗口起点后 -4.7%/h、约 20.5h 用尽");
        }
        // 两窗都评估、取更危急：5h 刚重置（99%，样本跨重置上跳），周窗口按速率撑不到重置 → 条显示周窗口
        {
            AccountConfig ga2;
            ga2.id = "glm_rw";
            ga2.type = AccountType::Glm;
            ProviderSnapshot s2 = MakeGlmTestSnapshot(now);
            s2.windows[0].remaining_percent = 99;
            s2.windows[0].reset_at_utc = now + 5 * 3600 - 120;          // 刚重置 2 分钟
            s2.windows[1].remaining_percent = 18;
            s2.windows[1].reset_at_utc = now + (int64_t)(4.8 * 86400);  // 4.8 天后重置
            UsageHistory hist;
            AccountHistory& ha = hist.accounts.emplace_back();
            ha.account_id = ga2.id;
            WindowHistory& h5 = ha.windows.emplace_back();
            h5.stable_key = "glm_5h";
            for (int i = 0; i < 9; ++i) h5.samples.push_back({now - 6600 + i * 900, 42 - i});
            h5.samples.push_back({now - 60, 99});
            WindowHistory& hw = ha.windows.emplace_back();
            hw.stable_key = "glm_week";
            for (int i = 0; i < 9; ++i) hw.samples.push_back({now - 6600 + i * 900, 26 - i}); // 2h 内 26% → 18%
            auto cards = BuildDetailCards({{&ga2, &s2}}, now, 300, &hist);
            t.check(cards.size() == 1 && cards[0].runway.verdict == RunwayVerdict::WillDeplete &&
                        cards[0].runway.tone == DetailTone::Bad &&
                        cards[0].runway.remaining_pct == 18.0f &&
                        cards[0].runway.time_left_pct > 68.0f && cards[0].runway.time_left_pct < 69.0f,
                "p0-runway: 周窗口更危急时赛跑条改显示周窗口（此前只看 5h，会显示「略快」）");
            // 反过来：两窗都稳时保留主窗口（5h），观感不变
            s2.windows[1].remaining_percent = 80;
            hw.samples.clear();
            for (int i = 0; i < 9; ++i) hw.samples.push_back({now - 6600 + i * 900, 80});  // 周窗口无消耗
            auto cards2 = BuildDetailCards({{&ga2, &s2}}, now, 300, &hist);
            t.check(cards2.size() == 1 && cards2[0].runway.remaining_pct == 99.0f &&
                        cards2[0].runway.verdict == RunwayVerdict::PaceHealthy &&
                        cards2[0].runway.tone == DetailTone::Ok,
                "p0-runway: 两窗都不危急时保留 5h 主窗口（刚重置 → 节奏健康，而非「略快」）");
        }
        AccountConfig ga;
        ga.id = "glm_fb";
        ga.type = AccountType::Glm;
        ProviderSnapshot gs = MakeGlmTestSnapshot(now);
        gs.windows[0].remaining_percent = 100;
        gs.windows[0].has_reset = false;
        gs.windows[0].reset_at_utc = 0;
        gs.windows[1].remaining_percent = 90;
        gs.windows[1].has_reset = true;
        gs.windows[1].reset_at_utc = now + 5 * 86400 + 20 * 3600;
        auto gcards = BuildDetailCards({{&ga, &gs}}, now, 300);
        t.check(gcards.size() == 1 && gcards[0].runway.verdict == RunwayVerdict::PaceHealthy &&
                    gcards[0].runway.remaining_pct == 90.0f &&
                    gcards[0].runway.time_left_pct > 80.0f,
                "p0-runway: 5h 无重置时间时自动回退 7d 窗口绘制续航条");

        // 两窗均 100% 且无 resetTime → 满额可用绿条（无刻度线）
        gs.windows[1].remaining_percent = 100;
        gs.windows[1].has_reset = false;
        gs.windows[1].reset_at_utc = 0;
        auto gcards2 = BuildDetailCards({{&ga, &gs}}, now, 300);
        t.check(gcards2.size() == 1 && gcards2[0].runway.verdict == RunwayVerdict::PaceHealthy &&
                    gcards2[0].runway.remaining_pct == 100.0f &&
                    gcards2[0].runway.time_left_pct < 0.0f &&
                    gcards2[0].runway.tone == DetailTone::Ok,
                "p0-runway: 双窗均满额无重置时间 → 满额可用绿条");
    }

    // 2. GuessProviderFromKey：剪贴板智能平台识别
    {
        auto k = GuessProviderFromKey("  sk-kimi-9f8e7d6c5b4a  \n");
        t.check(k.has_value() && *k == AccountType::Kimi, "p0-key: sk-kimi- → Kimi");
        auto o = GuessProviderFromKey("  sk-or-v1-a1b2c3d4e5f67890  ");
        t.check(o.has_value() && *o == AccountType::OpenRouter, "p0-key: sk-or-v1- → OpenRouter");
        auto g = GuessProviderFromKey("abcdef1234567890.SecretToken9876");
        t.check(g.has_value() && *g == AccountType::Glm, "p0-key: id.secret → GLM");
        auto d = GuessProviderFromKey("sk-1234567890abcdef");
        t.check(d.has_value() && *d == AccountType::Deepseek, "p0-key: sk-... → DeepSeek");
        t.check(!GuessProviderFromKey("short").has_value() &&
                    !GuessProviderFromKey("no-prefix-no-dot-token").has_value(),
                "p0-key: 无特征串 → nullopt");
    }

    // 3. AccountScope 迁移与 alert_cny 往返
    {
        AppConfig c;
        const std::string legacy =
            R"({"config_version":2,"display":{"mode":3},"query":{"interval_sec":300},"notify":{"enabled":false},"accounts":[)"
            R"({"id":"k1","type":0,"alias":"Kimi","enabled":true,"card_visible":false,"cred_rev":0},)"
            R"({"id":"k2","type":0,"alias":"Kimi2","enabled":true,"card_visible":false,"cred_rev":2},)"
            R"({"id":"d1","type":3,"alias":"DS","enabled":true,"hud_pinned":false,"cred_rev":1,"alert_cny":15.0}]})";
        t.check(ConfigIo::Load(legacy, c) && c.accounts.size() == 3, "p0-cfg: 旧配置迁移解析");
        t.check(c.accounts[0].Scope() == AccountScope::Paused,
                "p0-cfg: 旧隐藏未配置 API Key 默认卡自动迁为 Paused");
        t.check(c.accounts[1].Scope() == AccountScope::Pinned,
                "p0-cfg: 旧隐藏但已配置账户保留 Pinned 不丢任务栏监控");
        t.check(c.accounts[2].Scope() == AccountScope::PanelOnly &&
                    std::fabs(EffectiveLowCny(c.accounts[2], 5.0) - 15.0) < 0.01,
                "p0-cfg: PanelOnly 与逐账户 alert_cny 生效");
        AppConfig rt;
        t.check(ConfigIo::Load(ConfigIo::Dump(c), rt) && rt.accounts.size() == 3 &&
                    rt.accounts[2].Scope() == AccountScope::PanelOnly &&
                    std::fabs(rt.accounts[2].alert_cny - 15.0) < 0.01,
                "p0-cfg: hud_pinned / alert_cny 序列化往返一致");
    }

    // 4. 多池提权（Antigravity Claude/GPT 池 + GLM 月度 MCP + DeepSeek 拆账）
    {
        const int64_t now = 1795800000;
        const int64_t mono = NowMono();
        AccountConfig ag;
        ag.id = "ag1";
        ag.type = AccountType::Antigravity;
        ag.cred_rev = 1;
        ProviderSnapshot ags = MakeAntigravityTestSnapshot(now);
        for (auto& w : ags.windows) w.observed_mono = mono;
        ags.last_success_mono = mono;
        auto cards = BuildDetailCards({{&ag, &ags}}, now, 300);
        t.check(cards.size() == 1 && !cards[0].sub_pools.empty() &&
                    cards[0].sub_pools[0].name == L"Claude / GPT" &&
                    cards[0].sub_pools[0].summary.find(L"5h 100%") != npos &&
                    cards[0].sub_pools[0].summary.find(L"7d 100%") != npos &&
                    cards[0].runway.verdict != RunwayVerdict::None &&
                    cards[0].nearest_reset_sec > 0 &&
                    cards[0].rows.size() == 2 && cards[0].rows[0].reset_left_sec > 0 &&
                    cards[0].rows[0].time_left_pct > 0.0f,
                "p0-subpool: Antigravity Claude/GPT 池统一 7d 命名且填充单窗剩余时间比例");

        AccountConfig ds;
        ds.id = "ds1";
        ds.type = AccountType::Deepseek;
        ds.cred_rev = 1;
        ProviderSnapshot dss = MakeDeepSeekTestSnapshot(now);
        auto dcards = BuildDetailCards({{&ds, &dss}}, now, 300);
        t.check(dcards.size() == 1 && !dcards[0].sub_pools.empty() &&
                    dcards[0].sub_pools[0].name == L"余额构成",
                "p0-subpool: DeepSeek 赠金/充值拆账提权至 sub_pools");
    }
}

// ---------- P1 Quick Peek 快览浮层纯布局、锚定与配置往返 ----------
void TestFlyoutLayout(T& t) {
    auto valid = [](const RECT& r) { return r.right > r.left && r.bottom > r.top; };

    // 1. 空态布局与 DPI 缩放
    {
        ui::FlyoutIn in;
        int sc = 0;
        auto L = ui::ComputeFlyoutLayout(in, 96, sc);
        t.check(L.win_w == ui::kFlyoutWDip && L.win_h < ui::kFlyoutMaxHDip && sc == 0 &&
                    valid(L.header) && valid(L.btn_refresh) && valid(L.btn_pause) &&
                    valid(L.btn_studio) && valid(L.empty_box) && valid(L.empty_cta) &&
                    valid(L.footer) && valid(L.btn_add) && valid(L.btn_settings) &&
                    L.btn_pause.top >= L.footer.top && L.btn_pause.bottom <= L.footer.bottom &&
                    !valid(L.banner) && !valid(L.paused_row),
                "p1-flyout: 空态宽 384 DIP、自适应高度、同步暂停归位底栏且控件齐全");
        int sc2 = 0;
        auto L192 = ui::ComputeFlyoutLayout(in, 192, sc2);
        t.check(L192.win_w == ui::kFlyoutWDip * 2 && L192.win_h == L.win_h * 2,
                "p1-flyout: DPI 192 精确 2x 等比缩放");
    }

    // 2. 多账户（含 sub_pool 增高、条件横幅普通/内联修 Key、已暂停折叠行）
    {
        ui::FlyoutIn in;
        in.has_banner = true;
        in.banner_dismissible = true;
        in.paused_count = 2;
        in.rows = {{false, true}, {true, true}};
        int sc = 0;
        auto L = ui::ComputeFlyoutLayout(in, 96, sc);
        t.check(L.rows.size() == 2 && (L.rows[0].row.bottom - L.rows[0].row.top) == 78 &&
                    (L.rows[1].row.bottom - L.rows[1].row.top) == 106 &&
                    (L.rows[0].runway.bottom - L.rows[0].runway.top) == 24 &&
                    !valid(L.rows[0].sub_pool) && valid(L.rows[1].sub_pool) &&
                    valid(L.rows[0].pin_btn) && valid(L.rows[0].runway) &&
                    valid(L.paused_row) && valid(L.banner) && valid(L.banner_action) &&
                    valid(L.banner_dismiss) && (L.banner.bottom - L.banner.top) == 38,
                "p1-flyout: 标准 24 DIP 光柱行 78 / 次级池行 106 / 38 DIP 发现横幅 / 已暂停行");

        // 内联 Key 恢复展开：横幅升高到 86 DIP，露出输入框/保存/取消，隐藏旧按钮
        in.banner_inline_edit = true;
        in.banner_dismissible = false;
        auto Le = ui::ComputeFlyoutLayout(in, 96, sc);
        t.check((Le.banner.bottom - Le.banner.top) == 86 && valid(Le.banner_edit) &&
                    valid(Le.banner_submit) && valid(Le.banner_cancel) &&
                    !valid(Le.banner_action) && Le.win_h == L.win_h + (86 - 38),
                "p1-flyout: 401 内联修 Key 展开至 86 DIP 且整窗同步增长");

        // 带备用倒计时行：纯重置行 98 DIP / 含次级池 126 DIP，且行间严格递增无重叠
        ui::FlyoutIn rin;
        rin.rows = {{false, true, true}, {true, true, true}};
        int rsc = 0;
        auto Lr = ui::ComputeFlyoutLayout(rin, 96, rsc);
        t.check(Lr.rows.size() == 2 && (Lr.rows[0].row.bottom - Lr.rows[0].row.top) == 98 &&
                    (Lr.rows[1].row.bottom - Lr.rows[1].row.top) == 126 &&
                    valid(Lr.rows[0].reset_row) &&
                    Lr.rows[0].reset_row.top >= Lr.rows[0].runway.bottom &&
                    valid(Lr.rows[1].reset_row) && valid(Lr.rows[1].sub_pool) &&
                    Lr.rows[1].sub_pool.top > Lr.rows[1].reset_row.bottom,
                "p1-flyout: 备用重置行 98 DIP / 含次级池 126 DIP 且垂直无重叠");
    }

    // 2b. 快览浮层重置时间文案格式化（纯函数）
    {
        const int64_t now = MakeUnixForTest(2026, 11, 28, 12, 0, 0);
        AccountConfig ac;
        ac.id = "codex";
        ac.type = AccountType::Codex;
        ProviderSnapshot s = MakeCodexTestSnapshot(now);
        // 定制 5h=2小时15分、7d=5天8小时，核对双窗文案与用户预期口径一致
        s.windows[0].reset_at_utc = now + 2 * 3600 + 15 * 60;
        s.windows[1].reset_at_utc = now + 5 * 86400 + 8 * 3600;
        auto cards = BuildDetailCards({{&ac, &s}}, now, 300);
        t.check(cards.size() == 1 &&
                    FormatFlyoutResetText(cards[0]) ==
                        L"5h 剩余2小时15分重置 · 7d 剩余5天8小时重置",
                "p1-flyout-reset: 双窗重置时间格式化为 5h/7d 剩余X重置");

        // 单窗有效（另一窗未动过/到期未知）+ 旧数据尾注剥离
        DetailCard c_one;
        c_one.badge = L'A';
        c_one.rows = {
            {L"5h", L"100%", L"到期未知", DetailTone::Neutral, 100.0f},
            {L"7d", L"86%", L"还有 5天8小时 · 旧数据", DetailTone::Neutral, 86.0f},
        };
        t.check(FormatFlyoutResetText(c_one) == L"7d 剩余5天8小时重置",
                "p1-flyout-reset: 跳过未知窗并剥离旧数据尾注");

        // 不足1分 / 已到期 边界
        DetailCard c_edge;
        c_edge.badge = L'K';
        c_edge.rows = {
            {L"5h", L"40%", L"还有 不足1分", DetailTone::Neutral, 40.0f},
            {L"7d", L"60%", L"已到期", DetailTone::Neutral, 60.0f},
        };
        t.check(FormatFlyoutResetText(c_edge) == L"5h 不足1分后重置 · 7d 已到期",
                "p1-flyout-reset: 不足1分后重置与已到期边界文案");

        // 金额账户（DeepSeek）与全未知账户不生成重置行
        AccountConfig ds;
        ds.id = "ds_1";
        ds.type = AccountType::Deepseek;
        ProviderSnapshot dss = MakeDeepSeekTestSnapshot(now);
        auto dcards = BuildDetailCards({{&ds, &dss}}, now, 300);
        DetailCard c_unk;
        c_unk.badge = L'A';
        c_unk.rows = {{L"5h", L"100%", L"到期未知", DetailTone::Neutral, 100.0f}};
        t.check(dcards.size() == 1 && FormatFlyoutResetText(dcards[0]).empty() &&
                    FormatFlyoutResetText(c_unk).empty(),
                "p1-flyout-reset: 金额账户与未知到期账户返回空串");
    }

    // 3. 超多账户封顶 kFlyoutMaxHDip 并钳制滚动
    {
        ui::FlyoutIn in;
        for (int i = 0; i < 10; ++i) in.rows.push_back({i % 2 == 0, true});
        in.scroll = 99999;
        int sc = 0;
        auto L = ui::ComputeFlyoutLayout(in, 96, sc);
        t.check(L.win_h == ui::kFlyoutMaxHDip && sc > 0 && sc < 99999 &&
                    L.content_bottom - sc == L.list_vp.bottom,
                "p1-flyout: 10 账户封顶 540 DIP 并精确钳制最大滚动量");
    }

    // 4. 屏幕锚定：任务栏上方居中 / 顶边下翻 / 左右安全边距钳制 / 无锚点右下回落
    {
        const RECT work{0, 0, 1920, 1032};
        const SIZE sz{384, 320};
        // 居中在任务栏嵌入条上方 8 DIP
        POINT p1 = ui::ComputeFlyoutAnchor(RECT{1300, 1032, 1540, 1080}, work, sz, 96);
        t.check(p1.x == 1420 - 192 && p1.y == 1032 - 8 - 320,
                "p1-anchor: 常规居中于任务栏锚点上方 8 DIP");
        // 锚点贴近右缘 → 钳制在 work.right - 8 - w
        POINT p2 = ui::ComputeFlyoutAnchor(RECT{1840, 1032, 1900, 1080}, work, sz, 96);
        t.check(p2.x == 1920 - 8 - 384 && p2.y == 1032 - 8 - 320,
                "p1-anchor: 靠右托盘图标右缘钳制留 8 DIP 安全边距");
        // 锚点在屏幕顶边（顶部放不下）→ 翻至锚点下方
        POINT p3 = ui::ComputeFlyoutAnchor(RECT{800, 0, 1000, 48}, work, sz, 96);
        t.check(p3.x == 900 - 192 && p3.y == 48 + 8,
                "p1-anchor: 顶部放不下自动翻转至锚点下方 8 DIP");
        // 无锚点（Alt+Q / 托盘菜单）→ 工作区右下角
        POINT p4 = ui::ComputeFlyoutAnchor(RECT{}, work, sz, 96);
        t.check(p4.x == 1920 - 384 - 12 && p4.y == 1032 - 320 - 8,
                "p1-anchor: 空锚点回落工作区右下角");
    }

    // 5. P1 新增配置项 slot_interactive / hotkey_enabled 序列化往返
    {
        AppConfig c;
        t.check(c.display.slot_interactive && c.query.hotkey_enabled,
                "p1-cfg: 默认开启嵌入条点击快览与 Alt+Q 全局热键");
        c.display.slot_interactive = false;
        c.query.hotkey_enabled = false;
        AppConfig rt;
        t.check(ConfigIo::Load(ConfigIo::Dump(c), rt) && !rt.display.slot_interactive &&
                    !rt.query.hotkey_enabled,
                "p1-cfg: slot_interactive / hotkey_enabled 序列化往返一致");
    }
}

// ---------- P2 工作室单画布、右侧检查器抽屉、交互趋势、密度预设与直操定位 ----------
void TestP2StudioAndArrange(T& t) {
    auto valid = [](const RECT& r) { return r.right > r.left && r.bottom > r.top; };

    // 1. 3 档密度预设匹配与应用
    {
        DisplayConfig d;
        ui::ApplyDensityPreset(d, 0);
        t.check(ui::ActiveDensityPresetIdx(d) == 0 && d.mode == DisplayMode::Embed &&
                    !d.embed_show_names && !d.embed_show_windows,
                "p2-preset: 极简纯数预设应用与回查一致");
        ui::ApplyDensityPreset(d, 1);
        t.check(ui::ActiveDensityPresetIdx(d) == 1 && d.embed_brand_icons &&
                    d.embed_show_names && d.embed_show_windows,
                "p2-preset: 图标标准预设应用与回查一致");
        ui::ApplyDensityPreset(d, 2);
        t.check(ui::ActiveDensityPresetIdx(d) == 2 && d.mode == DisplayMode::Rings,
                "p2-preset: 圆环仪表预设应用与回查一致");
        d.mode = DisplayMode::Free;
        t.check(ui::ActiveDensityPresetIdx(d) == -1, "p2-preset: 浮条模式视为自定义(-1)");
    }

    // 2. 直操定位偏移反推（96/192 DPI 互逆 + [-200, 200] 钳制）
    {
        t.check(ComputeSlotDragOffsetDip(10, 24, 96) == 34 &&
                    ComputeSlotDragOffsetDip(34, -24, 96) == 10,
                "p2-arrange: 96 DPI 拖拽偏移正反互逆");
        t.check(ComputeSlotDragOffsetDip(0, 64, 192) == 32 &&
                    ComputeSlotDragOffsetDip(32, -64, 192) == 0,
                "p2-arrange: 192 DPI 拖拽偏移按 2x 精确反推");
        t.check(ComputeSlotDragOffsetDip(180, 200, 96) == 200 &&
                    ComputeSlotDragOffsetDip(-180, -200, 96) == -200,
                "p2-arrange: 超界拖拽严格钳制在 [-200, 200] DIP");
    }

    // 3. ExtractTrendSeries 多窗口/多跨度抽取 + HitTrendPoint 十字准星命中
    {
        const int64_t now = 1795800000;
        AccountConfig ag;
        ag.id = "ag1";
        ag.type = AccountType::Antigravity;
        ProviderSnapshot snap = MakeAntigravityTestSnapshot(now);
        UsageHistory hist;
        AccountHistory ah;
        ah.account_id = "ag1";
        ah.windows.push_back({"ag_5h", {{now - 10 * 86400, 95}, {now - 3600, 80}, {now - 600, 72}}});
        ah.windows.push_back({"ag_3p_5h", {{now - 3600, 60}, {now - 600, 45}}});
        hist.accounts.push_back(ah);

        // 24h 跨度过滤掉 10 天前的点；4 个窗口标签按 Gemini 5h/7d → Claude 5h/7d 排序
        auto s24 = ui::ExtractTrendSeries(hist, ag, snap, 0, 0, now);
        t.check(s24.tabs.size() == 4 && s24.tabs[0].label == L"Gemini 5h" &&
                    s24.tabs[2].label == L"Claude 5h" && s24.points.size() == 2,
                "p2-trend: Antigravity 4 窗口排序且 24h 跨度准确过滤");
        auto s30 = ui::ExtractTrendSeries(hist, ag, snap, 0, 2, now);
        t.check(s30.points.size() == 3, "p2-trend: 30 天跨度保留 10 天前样本");
        auto s3p = ui::ExtractTrendSeries(hist, ag, snap, 2, 0, now);
        t.check(s3p.active_tab == 2 && s3p.points.size() == 2 &&
                    std::fabs(s3p.points.back().value - 45.0) < 0.01,
                "p2-trend: 切换至 Claude 5h 池返回对应序列");

        const RECT plot{100, 100, 300, 200};
        t.check(ui::HitTrendPoint(plot, 3, POINT{100, 150}) == 0 &&
                    ui::HitTrendPoint(plot, 3, POINT{200, 150}) == 1 &&
                    ui::HitTrendPoint(plot, 3, POINT{299, 150}) == 2 &&
                    ui::HitTrendPoint(plot, 3, POINT{50, 150}) == -1,
                "p2-trend: 十字准星 HitTrendPoint 首/中/尾命中与出界返回 -1");
    }

    // 4. ComputeInspectorLayout：340 DIP 抽屉、短窗滚动钳制、探活提示行与 2x DPI
    {
        const RECT d_min{380, 48, 720, 580}; // 720×580 最小窗下的 340 DIP 抽屉
        ui::InspectorIn in;
        in.uses_api_key = true;
        in.alert_capable = true;
        in.has_console_url = true;
        in.window_tab_count = 3;
        in.has_probe_msg = true;
        in.scroll = 99999;
        int sc = 0;
        auto L = ui::ComputeInspectorLayout(in, d_min, 96, sc);
        t.check(valid(L.header) && valid(L.btn_close) && valid(L.footer) &&
                    valid(L.btn_save) && valid(L.btn_delete) && valid(L.scope_seg) &&
                    valid(L.plot) && valid(L.alias_box) && valid(L.key_box) &&
                    valid(L.key_eye) && valid(L.test_btn) && valid(L.probe_line) &&
                    L.win_btn_n == 3 && sc > 0 && sc < 99999,
                "p2-insp: 720×580 最小窗抽屉顶底栏固定、控件齐全且滚动精确钳制");
        int sc2 = 0;
        const RECT d_2x{760, 96, 1440, 1160};
        auto L2 = ui::ComputeInspectorLayout(in, d_2x, 192, sc2);
        t.check((L2.header.bottom - L2.header.top) == (L.header.bottom - L.header.top) * 2 &&
                    (L2.footer.bottom - L2.footer.top) == (L.footer.bottom - L.footer.top) * 2,
                "p2-insp: DPI 192 抽屉顶底栏精确 2x 等比缩放");
    }
}

void TestResetNotification(T& t) {
    using namespace notify;
    // 1. Toast XML 生成与转义
    {
        std::wstring s = BuildToastXml(L"A<B>&\"C\"", L"body'1'", ToastStyle::Silent);
        t.check(s.find(L"&lt;B&gt;&amp;&quot;C&quot;") != std::wstring::npos &&
                    s.find(L"body&apos;1&apos;") != std::wstring::npos &&
                    s.find(L"silent=\"true\"") != std::wstring::npos,
                "notify: Silent Toast XML 正确转义且静音");
        std::wstring st = BuildToastXml(L"T", L"B", ToastStyle::Standard);
        t.check(st.find(L"duration=\"long\"") != std::wstring::npos &&
                    st.find(L"Notification.Default") != std::wstring::npos,
                "notify: Standard Toast 带长停留与默认提示音");
        std::wstring rm = BuildToastXml(L"T", L"B", ToastStyle::Reminder);
        t.check(rm.find(L"scenario=\"reminder\"") != std::wstring::npos &&
                    rm.find(L"继续工作") != std::wstring::npos &&
                    rm.find(L"Notification.Reminder") != std::wstring::npos,
                "notify: Reminder Toast 常驻提醒 + 「继续工作」按钮 + 提醒音");
    }

    // 2. 配置往返（reset_trigger / reset_popup_mode / agent_priority_only + 越界钳制 + 默认值）
    {
        AppConfig c;
        c.notify.reset_reminder = true;
        c.notify.reset_trigger = 2;
        c.notify.reset_popup_mode = 1;
        c.notify.agent_priority_only = false;
        std::string dump = ConfigIo::Dump(c);
        AppConfig back;
        t.check(ConfigIo::Load(dump, back) && back.notify.reset_reminder &&
                    back.notify.reset_trigger == 2 && back.notify.reset_popup_mode == 1 &&
                    !back.notify.agent_priority_only,
                "notify: config 往返保留 reset_trigger / reset_popup_mode / agent_priority_only");
        AppConfig old_cfg;
        t.check(ConfigIo::Load("{\"notify\":{\"enabled\":true,\"reset_reminder\":true}}", old_cfg) &&
                    old_cfg.notify.reset_trigger == 3 && old_cfg.notify.reset_popup_mode == 0 &&
                    old_cfg.notify.agent_priority_only,
                "notify: 旧版 config 缺新键时默认 3（周重置+耗尽恢复）+ 手机仅高优");
        AppConfig clamp_cfg;
        t.check(ConfigIo::Load("{\"notify\":{\"reset_trigger\":99,\"reset_popup_mode\":-5}}",
                               clamp_cfg) &&
                    clamp_cfg.notify.reset_trigger == 3 && clamp_cfg.notify.reset_popup_mode == 0,
                "notify: 非法枚举值读取时安全钳制在 0..3 / 0..2");
    }

    auto mk_win = [](const char* key, const char* label, int pct, bool has_reset, int64_t reset_utc,
                     bool tiny = false) {
        QuotaWindow w;
        w.stable_key = key;
        w.label = label;
        w.availability = Availability::Known;
        w.remaining_percent = pct;
        w.tiny_positive = tiny;
        w.has_reset = has_reset;
        w.reset_at_utc = reset_utc;
        return w;
    };

    // 3. 5h 窗口耗尽恢复（7d 重置时间未变！修复旧版 primary_reset 取最大值导致 5h 永不提醒的缺陷）
    {
        AccountConfig acc;
        acc.id = "codex";
        acc.type = AccountType::Codex;
        acc.alias = "Codex";
        NotifyConfig nc;
        nc.reset_reminder = true;
        nc.reset_trigger = 0;

        AccountNotifyTrack tr;
        tr.id = acc.id;
        ProviderSnapshot s1;
        s1.windows = {mk_win("codex_5h", "5h余", 0, true, 10000),
                      mk_win("codex_7d", "7d余", 45, true, 500000)};
        auto e1 = EvaluateQuotaReset(tr, acc, s1, nc);
        t.check(!e1.triggered, "notify: 首次快照只建基线，不误报重置");

        // 5h 重置时间轻微抖动 +30s、仍为 0% → 不触发
        ProviderSnapshot s1b;
        s1b.windows = {mk_win("codex_5h", "5h余", 0, true, 10030),
                       mk_win("codex_7d", "7d余", 45, true, 500000)};
        t.check(!EvaluateQuotaReset(tr, acc, s1b, nc).triggered,
                "notify: 重置时间 ±60s 抖动不误报");

        // 5h 恢复至 100%，7d reset_at 保持 500000 不变 → 必须触发耗尽强提醒！
        ProviderSnapshot s2;
        s2.windows = {mk_win("codex_5h", "5h余", 100, true, 28000),
                      mk_win("codex_7d", "7d余", 45, true, 500000)};
        auto e2 = EvaluateQuotaReset(tr, acc, s2, nc);
        t.check(e2.triggered && e2.from_exhausted && !e2.still_blocked &&
                    e2.style == ToastStyle::Reminder &&
                    e2.title.find(L"继续工作") != std::wstring::npos &&
                    e2.body.find(L"5h") != std::wstring::npos &&
                    e2.body.find(L"100%") != std::wstring::npos,
                "notify: 5h 耗尽恢复（7d 未变）→ Reminder 强提醒「可以继续工作了」");

        // 满额 100% 下一轮重置仍 100% → 未消耗过，不打扰
        ProviderSnapshot s3;
        s3.windows = {mk_win("codex_5h", "5h余", 100, true, 46000),
                      mk_win("codex_7d", "7d余", 45, true, 500000)};
        t.check(!EvaluateQuotaReset(tr, acc, s3, nc).triggered,
                "notify: 满额 100% 滚动重置不打扰");
    }

    // 4. 同池阻塞判定：5h 恢复但 7d 仍为 0% → 不误报「可以继续工作了」
    {
        AccountConfig acc;
        acc.id = "glm";
        acc.type = AccountType::Glm;
        acc.alias = "GLM";
        NotifyConfig nc;
        AccountNotifyTrack tr;
        tr.id = acc.id;
        ProviderSnapshot s1;
        s1.windows = {mk_win("glm_5h", "5h余", 0, true, 10000),
                      mk_win("glm_week", "7d余", 0, true, 500000)};
        EvaluateQuotaReset(tr, acc, s1, nc);
        ProviderSnapshot s2;
        s2.windows = {mk_win("glm_5h", "5h余", 100, true, 28000),
                      mk_win("glm_week", "7d余", 0, true, 500000)};
        auto e2 = EvaluateQuotaReset(tr, acc, s2, nc);
        t.check(e2.triggered && e2.from_exhausted && e2.still_blocked &&
                    e2.style == ToastStyle::Standard &&
                    e2.body.find(L"7d") != std::wstring::npos &&
                    e2.body.find(L"耗尽") != std::wstring::npos,
                "notify: 5h 恢复但同池 7d 仍 0% → 降为普通提醒并指出 7d 仍耗尽");
        t.check(!ShouldUseFloatingPopup(2, e2),
                "notify: 耗尽弹窗模式(2)在同池仍阻塞时不强弹「继续工作」独立窗");
    }

        // 5. Antigravity：满额后 resetTime 消失 + 双池互不阻塞
    {
        AccountConfig acc;
        acc.id = "ag";
        acc.type = AccountType::Antigravity;
        acc.alias = "Antigravity";
        NotifyConfig nc;
        nc.reset_trigger = 0;
        AccountNotifyTrack tr;
        tr.id = acc.id;
        ProviderSnapshot s1;
        s1.windows = {mk_win("ag_5h", "5h余", 0, true, 10000),
                      mk_win("ag_week", "7d余", 60, true, 500000),
                      mk_win("ag_3p_5h", "5h余", 0, true, 12000),
                      mk_win("ag_3p_week", "7d余", 50, true, 500000)};
        EvaluateQuotaReset(tr, acc, s1, nc);
        // Gemini 5h 恢复到 100% 且 resetTime 消失（has_reset=false），Claude/GPT 5h 仍 0%
        ProviderSnapshot s2;
        s2.windows = {mk_win("ag_5h", "5h余", 100, false, 0),
                      mk_win("ag_week", "7d余", 60, true, 500000),
                      mk_win("ag_3p_5h", "5h余", 0, true, 12000),
                      mk_win("ag_3p_week", "7d余", 50, true, 500000)};
        auto e2 = EvaluateQuotaReset(tr, acc, s2, nc);
        t.check(e2.triggered && e2.from_exhausted && !e2.still_blocked &&
                    e2.style == ToastStyle::Reminder &&
                    e2.body.find(L"Gemini 5h") != std::wstring::npos,
                "notify: Antigravity 满额后 resetTime 消失仍检出恢复，且 3p 池不阻塞 Gemini 池");
        // 普通消耗（40%→100%，resetTime 消失）也检出普通重置
        ProviderSnapshot s3;
        s3.windows = {mk_win("ag_5h", "5h余", 40, true, 20000)};
        EvaluateQuotaReset(tr, acc, s3, nc);
        ProviderSnapshot s4;
        s4.windows = {mk_win("ag_5h", "5h余", 100, false, 0)};
        auto e4 = EvaluateQuotaReset(tr, acc, s4, nc);
        t.check(e4.triggered && !e4.from_exhausted && e4.style == ToastStyle::Standard,
                "notify: Antigravity 普通消耗 40%→100%（resetTime 消失）检出普通重置");
    }

    // 6. 触发范围过滤（0=全部重置 1=低额/耗尽 2=仅耗尽）+ 弹窗方式判定
    {
        AccountConfig acc;
        acc.id = "kimi";
        acc.type = AccountType::Kimi;
        acc.alias = "Kimi";
        acc.alert_pct = 0; // 继承全局 20%
        NotifyConfig nc;
        nc.kimi_threshold_pct = 20;

        // trigger=1（低额/耗尽）：60%→100% 抑制，15%→100% 放行
        nc.reset_trigger = 1;
        AccountNotifyTrack tr1;
        ProviderSnapshot a1; a1.windows = {mk_win("k5", "5h余", 60, true, 1000)};
        ProviderSnapshot a2; a2.windows = {mk_win("k5", "5h余", 100, true, 19000)};
        EvaluateQuotaReset(tr1, acc, a1, nc);
        t.check(!EvaluateQuotaReset(tr1, acc, a2, nc).triggered,
                "notify: trigger=低额/耗尽 抑制 60%→100% 轻度消耗重置");
        ProviderSnapshot a3; a3.windows = {mk_win("k5", "5h余", 15, true, 19000)};
        ProviderSnapshot a4; a4.windows = {mk_win("k5", "5h余", 100, true, 37000)};
        EvaluateQuotaReset(tr1, acc, a3, nc);
        auto ea4 = EvaluateQuotaReset(tr1, acc, a4, nc);
        t.check(ea4.triggered && !ea4.from_exhausted && ea4.style == ToastStyle::Standard,
                "notify: trigger=低额/耗尽 放行 15%→100% 重置");

        // trigger=2（仅耗尽）：15%→100% 及 <1%(tiny_positive)→100% 抑制，真 0%→100% 放行
        nc.reset_trigger = 2;
        AccountNotifyTrack tr2;
        ProviderSnapshot b1; b1.windows = {mk_win("k5", "5h余", 0, true, 1000, /*tiny=*/true)};
        ProviderSnapshot b2; b2.windows = {mk_win("k5", "5h余", 100, true, 19000)};
        EvaluateQuotaReset(tr2, acc, b1, nc);
        t.check(!EvaluateQuotaReset(tr2, acc, b2, nc).triggered,
                "notify: trigger=仅耗尽 区分 <1%(tiny_positive) 非真耗尽");
        ProviderSnapshot b3; b3.windows = {mk_win("k5", "5h余", 0, true, 19000, false)};
        ProviderSnapshot b4; b4.windows = {mk_win("k5", "5h余", 80, true, 37000)};
        EvaluateQuotaReset(tr2, acc, b3, nc);
        auto eb4 = EvaluateQuotaReset(tr2, acc, b4, nc);
        t.check(eb4.triggered && eb4.from_exhausted && eb4.style == ToastStyle::Reminder,
                "notify: trigger=仅耗尽 放行 0%→80% 耗尽恢复");

        // 弹窗方式矩阵：0=系统通知 1=独立弹窗 2=耗尽弹窗
        t.check(!ShouldUseFloatingPopup(0, eb4) && ShouldUseFloatingPopup(1, ea4) &&
                    !ShouldUseFloatingPopup(2, ea4) && ShouldUseFloatingPopup(2, eb4),
                "notify: reset_popup_mode 0/1/2 分流正确");

        // trigger=3（默认：周重置 + 任意耗尽恢复）：5h 未耗尽重置静默，5h 耗尽恢复放行，7d 留余重置放行！
        nc.reset_trigger = 3;
        AccountConfig codex_acc;
        codex_acc.id = "codex";
        codex_acc.type = AccountType::Codex;
        codex_acc.alias = "Codex";
        AccountNotifyTrack tr3;
        ProviderSnapshot c1;
        c1.windows = {mk_win("codex_5h", "5h余", 40, true, 10000),
                      mk_win("codex_7d", "7d余", 32, true, 500000)};
        EvaluateQuotaReset(tr3, codex_acc, c1, nc);
        // 5h 40%→100% 未耗尽重置 → 抑制！
        ProviderSnapshot c2;
        c2.windows = {mk_win("codex_5h", "5h余", 100, true, 28000),
                      mk_win("codex_7d", "7d余", 32, true, 500000)};
        t.check(!EvaluateQuotaReset(tr3, codex_acc, c2, nc).triggered,
                "notify: trigger=周重置/耗尽 抑制 5h 未耗尽常规重置");
        // 7d 32%→100% 周重置（未打到 0%）→ 放行且标记 has_long_cycle + 高优！
        ProviderSnapshot c3;
        c3.windows = {mk_win("codex_5h", "5h余", 100, true, 28000),
                      mk_win("codex_7d", "7d余", 100, true, 1104800)};
        auto ec3 = EvaluateQuotaReset(tr3, codex_acc, c3, nc);
        t.check(ec3.triggered && !ec3.from_exhausted && ec3.has_long_cycle &&
                    ec3.title.find(L"周额度已重置") != std::wstring::npos &&
                    IsHighPriorityResetEvent(ec3),
                "notify: trigger=周重置/耗尽 放行留余周重置并标为高优");
        // 5h 0%→100% 耗尽恢复 → 放行且高优！
        ProviderSnapshot c4;
        c4.windows = {mk_win("codex_5h", "5h余", 0, true, 46000),
                      mk_win("codex_7d", "7d余", 80, true, 1104800)};
        EvaluateQuotaReset(tr3, codex_acc, c4, nc);
        ProviderSnapshot c5;
        c5.windows = {mk_win("codex_5h", "5h余", 100, true, 64000),
                      mk_win("codex_7d", "7d余", 80, true, 1104800)};
        auto ec5 = EvaluateQuotaReset(tr3, codex_acc, c5, nc);
        t.check(ec5.triggered && ec5.from_exhausted && !ec5.has_long_cycle &&
                    IsHighPriorityResetEvent(ec5),
                "notify: trigger=周重置/耗尽 放行 5h 耗尽恢复并标为高优");

        // 手机推送分级过滤（agent_priority_only）
        NotifyConfig acfg;
        acfg.agent_enabled = true;
        acfg.agent_priority_only = true;
        t.check(ShouldForwardAgentAlert(acfg, true) && !ShouldForwardAgentAlert(acfg, false),
                "notify: 手机推送默认仅高优放行高优事件、抑制常规事件");
        acfg.agent_priority_only = false;
        t.check(ShouldForwardAgentAlert(acfg, false),
                "notify: 手机推送切「全部提醒」后放行常规事件");

        // 低额预警：纳入 Codex + 附带窗口名与重置倒计时 + 逐窗口滞回
        AccountNotifyTrack tr_low;
        NotifyConfig lcfg;
        lcfg.enabled = true;
        lcfg.kimi_threshold_pct = 20;
        const int64_t now_u = 100000;
        ProviderSnapshot l1;
        l1.windows = {mk_win("codex_5h", "5h余", 15, true, now_u + 5400),
                      mk_win("codex_7d", "7d余", 45, true, now_u + 3 * 86400)};
        auto le1 = EvaluateLowQuotaAlert(tr_low, codex_acc, l1, lcfg, now_u);
        t.check(le1.triggered && le1.body.find(L"Codex（5h）") != std::wstring::npos &&
                    le1.body.find(L"15%") != std::wstring::npos &&
                    le1.body.find(L"后重置") != std::wstring::npos,
                "notify: 低额预警纳入 Codex 并附带窗口名与重置倒计时");
        // 同窗持续低额不重复触发；另一窗口(7d)新跌破时仍独立触发！
        ProviderSnapshot l2;
        l2.windows = {mk_win("codex_5h", "5h余", 12, true, now_u + 5000),
                      mk_win("codex_7d", "7d余", 18, true, now_u + 2 * 86400)};
        auto le2 = EvaluateLowQuotaAlert(tr_low, codex_acc, l2, lcfg, now_u);
        t.check(le2.triggered && le2.body.find(L"7d") != std::wstring::npos &&
                    le2.body.find(L"5h") == std::wstring::npos &&
                    le2.body.find(L"后重置") != std::wstring::npos,
                "notify: 逐窗口滞回——5h 已报不重复，7d 新跌破独立提醒");
        // 5h 恢复到 >25% 后再次跌破应重新触发
        ProviderSnapshot l3;
        l3.windows = {mk_win("codex_5h", "5h余", 100, true, now_u + 18000),
                      mk_win("codex_7d", "7d余", 18, true, now_u + 2 * 86400)};
        t.check(!EvaluateLowQuotaAlert(tr_low, codex_acc, l3, lcfg, now_u).triggered,
                "notify: 5h 回满重新武装、7d 仍处滞回不重复");
        ProviderSnapshot l4;
        l4.windows = {mk_win("codex_5h", "5h余", 10, true, now_u + 12000),
                      mk_win("codex_7d", "7d余", 18, true, now_u + 2 * 86400)};
        auto le4 = EvaluateLowQuotaAlert(tr_low, codex_acc, l4, lcfg, now_u);
        t.check(le4.triggered && le4.body.find(L"5h") != std::wstring::npos,
                "notify: 5h 回升超滞回区后再跌破重新触发");
    }

    // 7. 调度器重置边界及时补查（ComputeNextPollDelaySec）
    {
        ResetPollState st;
        ProviderSnapshot s;
        s.windows = {mk_win("codex_5h", "5h余", 0, true, 1090),
                     mk_win("codex_7d", "7d余", 50, true, 500000)};
        // 距 5h 重置 90s，普通间隔 900s → 提前到 90+10=100s 补查
        t.check(ComputeNextPollDelaySec(s, 1000, 900, st) == 100,
                "sched-reset: 距重置 90s（间隔 900s）→ 100s 后及时补查");
        // 距重置 2s → 钳到 15s 最小间隔护栏
        t.check(ComputeNextPollDelaySec(s, 1088, 900, st) == 15,
                "sched-reset: 距重置 2s → 遵守 15s 最小间隔护栏");
        // 距重置 3600s → 保持普通间隔 900s
        s.windows[0].reset_at_utc = 4600;
        t.check(ComputeNextPollDelaySec(s, 1000, 900, st) == 900,
                "sched-reset: 重置尚远 → 保持普通间隔 900s");
        // 满额 100% 窗口不触发提前补查
        s.windows[0].remaining_percent = 100;
        s.windows[0].reset_at_utc = 1040;
        t.check(ComputeNextPollDelaySec(s, 1000, 900, st) == 900,
                "sched-reset: 满额 100% 窗口不提前补查");
        // 重置时刻已过 10s 但仍耗尽 0% → 有限次短重查 30/60/120s，第 4 次退回 900s（不死循环）
        s.windows[0].remaining_percent = 0;
        s.windows[0].reset_at_utc = 990;
        ResetPollState st2;
        int64_t r1 = ComputeNextPollDelaySec(s, 1000, 900, st2);
        int64_t r2 = ComputeNextPollDelaySec(s, 1030, 900, st2);
        int64_t r3 = ComputeNextPollDelaySec(s, 1090, 900, st2);
        int64_t r4 = ComputeNextPollDelaySec(s, 1210, 900, st2);
        t.check(r1 == 30 && r2 == 60 && r3 == 120 && r4 == 900,
                "sched-reset: 过期仍 0% 走 30/60/120s 有限短重查后退回常规周期");
    }
}

void TestAihotResetFeed(T& t) {
    const ProviderRequest request = BuildAihotResetRequest(kAihotResetSources[0], R"(W/"previous")");
    t.check(request.spec.url == "https://aihot.news/api/v1/codex-resets/recent" &&
                request.accept_gzip && request.auth_header.empty() && request.account_id.empty(),
            "aihot: 公开 recent 接口启用 gzip，无账户凭证");
    bool ua_override = false; // 请求头不覆盖会话级 User-Agent（QuotaBar/<版本>）
    for (const auto& kv : request.extra_headers) ua_override |= kv.first == "User-Agent";
    t.check(request.extra_headers.size() == 1 &&
                request.extra_headers.back() == std::pair<std::string, std::string>{
                    "If-None-Match", R"(W/"previous")"} &&
                BuildAihotResetRequest(kAihotResetSources[1], "\"x\"\r\nX: y").extra_headers.empty() &&
                !ua_override,
            "aihot: 只追加合法弱 ETag，不覆盖 User-Agent，忽略无效头值");

    AihotResetFeed feed;
    HttpResponse response;
    response.http_status = 200;
    response.etag = R"(W/"current")";
    response.cache_control = "public, max-age=600, s-maxage=900";
    response.body = R"({"schemaVersion":1,"checkedAt":"2026-12-01T14:30:00.123Z","events":[
        {"type":"direct_reset","status":"announced","label":"全员重置","displayLabel":"额度重置",
         "presentation":{"status":"announced","scopeKnown":true,"audienceZh":"付费用户","productsZh":"Gemini"},
         "schedule":{"label":"北京时间约 12月2日 08:00"}},
        {"type":"reset_credit","status":"confirmed","confirmedAt":"2026-11-26T15:26:00+08:00",
         "presentation":{"scopeKnown":false},"scope":"旧版未核实范围",
         "schedule":{"label":"原预告时间"}}
    ]})";
    const int64_t now = ParseIso8601Utc("2026-12-01T15:00:00Z").value_or(0);
    t.check(UpdateAihotResetFeed(feed, response, now) == 900 &&
                feed.status == AihotFetchStatus::Ready && feed.etag == response.etag &&
                feed.snapshot && feed.snapshot->verified_at == "12-01 22:30",
            "aihot: 解析核验水位为北京时间，遵守共享缓存周期");
    const std::vector<AihotResetEvent> empty_events;
    const auto& events = feed.snapshot ? feed.snapshot->events : empty_events;
    t.check(events.size() == 2 && events[0].status == AihotResetStatus::Announced &&
                events[0].label == "额度重置" && events[0].scope == "付费用户 · Gemini" &&
                events[0].time_text.starts_with("预告时间"),
            "aihot: 预告使用数据源限定的类型与适用范围");
    t.check(events.size() == 2 && events[1].status == AihotResetStatus::Confirmed &&
                events[1].label == "重置卡发放" && events[1].scope == "适用范围待公布" &&
                events[1].time_text == "确认发布 11-26 15:26",
            "aihot: 发卡确认保留时间口径和范围未知状态");

    response = HttpResponse{};
    response.http_status = 304;
    t.check(UpdateAihotResetFeed(feed, response, now) == 600 && feed.snapshot &&
                feed.snapshot->events.size() == 2 && feed.etag == R"(W/"current")",
            "aihot: 304 保留公告快照和 ETag");

    response.http_status = 200;
    response.etag = R"("invalid-payload")";
    response.body = R"({"schemaVersion":2,"events":[]})";
    t.check(UpdateAihotResetFeed(feed, response, now) == 600 && feed.snapshot &&
                feed.snapshot->events.size() == 2 && feed.etag == R"(W/"current")" &&
                feed.status == AihotFetchStatus::Unavailable,
            "aihot: 契约错误保留最后有效结果及其 ETag");

    response.body = R"({"schemaVersion":1,"monitor":{"status":"delayed"},"events":[
        {"type":"reset_credit","status":"announced","presentation":{"status":"likely_completed"},
         "estimate":{"label":"12月2日 08:00–10:00"}}
    ]})";
    UpdateAihotResetFeed(feed, response, now);
    t.check(feed.snapshot && feed.snapshot->verification_delayed && feed.snapshot->events.size() == 1 &&
                feed.snapshot->events[0].status == AihotResetStatus::LikelyCompleted &&
                feed.snapshot->events[0].time_text.starts_with("AIHOT 估计"),
            "aihot: 优先使用带限定的公开状态，显示核验延迟");

    response.body = R"({"schemaVersion":1,"events":[]})";
    UpdateAihotResetFeed(feed, response, now);
    t.check(feed.snapshot && feed.snapshot->events.empty() && feed.status == AihotFetchStatus::Ready,
            "aihot: 有效空结果移除旧公告");

    response.http_status = 429;
    response.retry_after = "900";
    t.check(UpdateAihotResetFeed(feed, response, now) == 900 && feed.snapshot &&
                feed.status == AihotFetchStatus::RateLimited,
            "aihot: 429 按 Retry-After 退避并保留旧结果");
    response.http_status = 503;
    response.retry_after = "Tue, 01 Dec 2026 15:20:00 GMT";
    t.check(UpdateAihotResetFeed(feed, response, now) == 1200 && feed.snapshot &&
                feed.status == AihotFetchStatus::Unavailable,
            "aihot: 503 支持 HTTP 日期格式的 Retry-After");
    response.http_status = 566;
    response.retry_after.clear();
    t.check(UpdateAihotResetFeed(feed, response, now) == 3600,
            "aihot: 小时限额暂停一小时");
}

void TestAihotAnnouncementNotifications(T& t) {
    AppConfig cfg;
    t.check(ConfigIo::Load(R"({"notify":{"reset_reminder":true}})", cfg) &&
                !cfg.notify.aihot_reset_reminder,
            "aihot: 旧版配置默认关闭 AIHOT 预告提醒");
    cfg.notify.aihot_reset_reminder = true;
    cfg.notify.reset_reminder = false;
    AppConfig reopened;
    t.check(ConfigIo::Load(ConfigIo::Dump(cfg), reopened) && reopened.notify.aihot_reset_reminder &&
                !reopened.notify.reset_reminder,
            "aihot: 预告提醒开关单独持久化");

    const int64_t now = ParseIso8601Utc("2026-12-02T01:00:00Z").value_or(0);
    HttpResponse response;
    response.http_status = 200;
    response.etag = R"("announcements")";
    response.body = R"({"schemaVersion":1,"events":[
        {"id":"confirmed","type":"direct_reset","status":"confirmed",
         "schedule":{"from":"2026-12-03T12:00:00+08:00"}},
        {"id":"past","type":"direct_reset","status":"announced",
         "schedule":{"from":"2026-12-02T08:00:00+08:00"},
         "estimate":{"through":"2026-12-02T12:00:00+08:00"}},
        {"id":"upcoming","type":"direct_reset","status":"announced",
         "schedule":{"from":"2026-12-02T10:00:00+08:00","through":"2026-12-02T12:00:00+08:00"}},
        {"id":"credits","type":"reset_credit","status":"announced",
         "estimate":{"through":"2026-12-02T18:30:00+08:00","label":"12月2日 18:30 前"}},
        {"id":"rolling-out","type":"direct_reset","status":"announced",
         "presentation":{"status":"in_progress"},"schedule":{"from":"2026-12-03T00:00:00Z"}},
        {"id":"unknown-time","type":"direct_reset","status":"announced","createdAt":"2026-12-01T00:00:00Z"}
    ]})";
    AihotResetFeed feed;
    UpdateAihotResetFeed(feed, response, now);
    t.check(feed.snapshot && feed.snapshot->events.size() == 6,
            "aihot: 检测覆盖两条界面展示记录之外的预告");
    if (!feed.snapshot) return;

    CacheData cache;
    cache.saved_at_utc = now;
    cache.aihot_notified.emplace("codex/long-expired", now - 1);
    const auto& codex = kAihotResetSources[0];
    const auto notices = TakeNewAihotAnnouncements(codex, *feed.snapshot, cache.aihot_notified, now);
    t.check(notices.size() == 2 && notices[0].id == "upcoming" && notices[1].id == "credits" &&
                notices[0].time_text == "预告时间 北京时间 12-02 10:00–12-02 12:00" &&
                notices[1].time_text.starts_with("AIHOT 估计") && cache.aihot_notified.size() == 2,
            "aihot: 只提醒有未来时间的待发生预告，区分预告时间与估计，清理过期去重记录");

    response.http_status = 304;
    response.body.clear();
    UpdateAihotResetFeed(feed, response, now);
    t.check(feed.snapshot &&
                TakeNewAihotAnnouncements(codex, *feed.snapshot, cache.aihot_notified, now).empty(),
            "aihot: 304 不重复提醒");

    CacheData loaded;
    const bool restored = CacheJson::Parse(CacheJson::Dump(cache), loaded);
    t.check(restored && loaded.items.empty() && loaded.aihot_notified == cache.aihot_notified &&
                feed.snapshot &&
                TakeNewAihotAnnouncements(codex, *feed.snapshot, loaded.aihot_notified, now).empty(),
            "aihot: 零账户缓存重启后继续按公告 ID 去重");

    AihotResetSnapshot revised;
    if (!notices.empty()) {
        revised.events.push_back(notices[0]);
        revised.events.back().time_text = "预告时间已调整";
        revised.events.back().window_end_utc += 2 * 3600;
    }
    t.check(!revised.events.empty() &&
                TakeNewAihotAnnouncements(codex, revised, loaded.aihot_notified, now).empty(),
            "aihot: 更新同一预告不重复提醒");
    t.check(TakeNewAihotAnnouncements(kAihotResetSources[1], revised, loaded.aihot_notified, now).size() == 1,
            "aihot: 平台间的公告去重各自独立");
}

void TestAihotPendingNotices(T& t) {
    AihotResetEvent reset;
    reset.id = "first";
    reset.label = "额度重置";
    reset.time_text = "预告时间 北京时间 12-03 09:30";
    reset.scope = "所有用户";
    AihotResetEvent credits = reset;
    credits.id = "second";
    credits.label = "重置卡发放";

    const auto codex = MakeAihotPendingNotice(kAihotResetSources[0], reset);
    const auto antigravity = MakeAihotPendingNotice(kAihotResetSources[1], credits);
    const auto popup = notify::BuildAihotPopupText(Utf8ToWide(codex.title), Utf8ToWide(codex.body));
    t.check(popup.heading == L"Codex 额度重置" && popup.time_label == L"预告时间 · 北京时间" &&
                popup.time == L"12-03 09:30" && popup.scope == L"所有用户",
            "aihot: 旧缓存的三行正文按平台、时间、范围呈现");

    const auto estimate = notify::BuildAihotPopupText(L"Antigravity · AIHOT 重置预告",
        L"重置卡发放\nAIHOT 估计 北京时间约 12月3日 09:30–11:00\n适用范围：Team 用户");
    t.check(estimate.heading == L"Antigravity 重置卡发放" &&
                estimate.time_label == L"AIHOT 估计 · 北京时间" &&
                estimate.time == L"约 12月3日 09:30–11:00" && estimate.scope == L"Team 用户",
            "aihot: 新排版保留原有时间限定和发卡类型");

    auto multiline = reset;
    multiline.label = "额度\n重置";
    multiline.scope = "Team\r\n用户";
    const auto single_line = MakeAihotPendingNotice(kAihotResetSources[0], multiline);
    t.check(std::count(single_line.body.begin(), single_line.body.end(), '\n') == 2 &&
                notify::BuildAihotPopupText(Utf8ToWide(single_line.title),
                                            Utf8ToWide(single_line.body)).heading == L"Codex 额度 重置",
            "aihot: 字段中的换行不影响弹窗内容分隔");

    CacheData cache;
    cache.aihot_pending = {codex, antigravity};
    CacheData restored;
    t.check(CacheJson::Parse(CacheJson::Dump(cache), restored) && restored.items.empty() &&
                restored.aihot_pending.size() == 2 && restored.aihot_pending.front().key == "codex/first" &&
                restored.aihot_pending.back().key == "antigravity/second" &&
                restored.aihot_pending.front().body == "额度重置\n预告时间 北京时间 12-03 09:30\n所有用户",
            "aihot: 仅有待确认记录的缓存能跨重启恢复，保留顺序和正文");

    // 账户关联：仅提醒已启用平台 + 附带当前周余量（第 4 行正文）+ 任务栏即将重置/预告判定
    {
        AccountConfig c_acc;
        c_acc.id = "codex";
        c_acc.type = AccountType::Codex;
        c_acc.alias = "Codex";
        c_acc.enabled = true;
        ProviderSnapshot c_snap;
        c_snap.status = FetchStatus::Ok;
        c_snap.last_success_at_utc = 10000;
        QuotaWindow w5;
        w5.stable_key = "codex_5h";
        w5.label = "5h余";
        w5.availability = Availability::Known;
        w5.remaining_percent = 60;
        w5.used_percent_raw = 40;
        w5.has_reset = true;
        w5.reset_at_utc = 10000 + 2 * 3600;
        QuotaWindow w7;
        w7.stable_key = "codex_7d";
        w7.label = "7d余";
        w7.period_kind = PeriodKind::Weekly;
        w7.duration_seconds = 7LL * 86400;
        w7.availability = Availability::Known;
        w7.remaining_percent = 28;
        w7.used_percent_raw = 72;
        w7.has_reset = true;
        w7.reset_at_utc = 10000 + 14 * 3600;
        c_snap.windows = {w5, w7};

        AccountConfig ag_paused;
        ag_paused.id = "ag";
        ag_paused.type = AccountType::Antigravity;
        ag_paused.enabled = false;
        ProviderSnapshot ag_snap;

        std::vector<AccountView> views = {{&c_acc, &c_snap}, {&ag_paused, &ag_snap}};
        t.check(ShouldNotifyAihotSource(kAihotResetSources[0], views) &&
                    !ShouldNotifyAihotSource(kAihotResetSources[1], views) &&
                    !ShouldNotifyAihotSource(kAihotResetSources[2], views) &&
                    !ShouldNotifyAihotSource(kAihotResetSources[3], views),
                "aihot: 仅对已添加且未暂停的平台触发自动提醒（暂停/未接入平台不打扰）");

        const std::string hint = FormatAihotAccountQuotaHint(kAihotResetSources[0], views);
        t.check(hint.find("28%") != std::string::npos && hint.find("用完") != std::string::npos,
                "aihot: 自动生成本机账户当前周余量提示");
        const auto with_hint = MakeAihotPendingNotice(kAihotResetSources[0], reset, hint);
        const auto p4 =
            notify::BuildAihotPopupText(Utf8ToWide(with_hint.title), Utf8ToWide(with_hint.body));
        t.check(p4.scope == L"所有用户" && p4.quota_hint.find(L"28%") != std::wstring::npos,
                "aihot: 4 行通知在弹窗中独立解析 quota_hint 而不污染适用范围");

        // BuildEmbedItems：周窗 ≤24h 标记 weekly_reset_soon + reset_soon + 生成悬停倒计时文案
        DisplayOptions dopt;
        const auto emb = BuildEmbedItems({{&c_acc, &c_snap}}, dopt, 10000, 1000, 300);
        t.check(emb.size() == 1 && emb[0].reset_soon && emb[0].weekly_reset_soon &&
                    emb[0].reset_badge == L"即将重置" &&
                    emb[0].reset_tip.find(L"14小时后重置") != std::wstring::npos &&
                    emb[0].reset_tip.find(L"28%") != std::wstring::npos,
                "embed: 周窗 ≤24h 标「即将重置」并产出多行重置倒计时悬停文案");
    }

    cache.aihot_notified.emplace(codex.key, 1798992000);
    cache.aihot_pending.pop_front();
    t.check(CacheJson::Parse(CacheJson::Dump(cache), restored) && restored.aihot_pending.size() == 1 &&
                restored.aihot_pending.front().key == "antigravity/second" &&
                restored.aihot_notified.contains(codex.key),
            "aihot: 确认一条只移除该条，保留后续预告和历史去重");

    cache.aihot_pending.clear();
    t.check(CacheJson::Parse(CacheJson::Dump(cache), restored) && restored.aihot_pending.empty() &&
                restored.aihot_notified.contains(codex.key),
            "aihot: 旧版只有已提醒记录的缓存继续去重");

    for (int i = 0; i < 400; ++i) reset.scope += "中文";
    const auto long_notice = MakeAihotPendingNotice(kAihotResetSources[0], reset);
    t.check(long_notice.body.size() < 600 && long_notice.body.ends_with("…") &&
                WideToUtf8(Utf8ToWide(long_notice.body)) == long_notice.body,
            "aihot: 异常长的弹窗正文有界且保持 UTF-8 完整");
}

void TestProviderIcons(T& t) {
    ProviderIconsInit();
    bool all_ready = true;
    bool all_128 = true;
    for (int i = 0; i < kAccountTypeCount; ++i) {
        const auto at = (AccountType)i;
        if (!ProviderIconReady(at)) all_ready = false;
        UINT side = 0;
        const BYTE* px = ProviderIconPixels(at, side, true);
        if (!px || side != 128) all_128 = false;
    }
    t.check(all_ready && all_128, "icons: 六家原厂图标均从 RCDATA 解码为 128×128");
    t.check(ProviderIconIsGlyph(AccountType::Codex) &&
                ProviderIconIsGlyph(AccountType::Antigravity) &&
                !ProviderIconIsGlyph(AccountType::Kimi) &&
                !ProviderIconIsGlyph(AccountType::Glm) &&
                !ProviderIconIsGlyph(AccountType::Deepseek) &&
                !ProviderIconIsGlyph(AccountType::OpenRouter),
            "icons: 仅 Codex 与 Antigravity 判定为透明底纯图形");

    // Antigravity 新版为透明底彩虹 A（四角与顶边中点全透明，中心不透明）
    UINT ag_side = 0;
    const BYTE* ag = ProviderIconPixels(AccountType::Antigravity, ag_side, true);
    const BYTE ag_corner_a = ag ? ag[3] : 255;
    const BYTE ag_top_a = ag ? ag[(2 * 128 + 64) * 4 + 3] : 255;
    const BYTE ag_mid_a = ag ? ag[(64 * 128 + 64) * 4 + 3] : 0;
    t.check(ag && ag_corner_a == 0 && ag_top_a == 0 && ag_mid_a == 255,
            "icons: Antigravity 为透明底彩虹拱形（无白底方芯片）");

    // Codex 深底取白、浅底取深墨（同一 alpha 掩码，像素明显暗化，GDI+ 位图独立）
    UINT cdx_s1 = 0, cdx_s2 = 0;
    const BYTE* cdx_light = ProviderIconPixels(AccountType::Codex, cdx_s1, true);
    const BYTE* cdx_dark = ProviderIconPixels(AccountType::Codex, cdx_s2, false);
    int opaque_cnt = 0;
    bool alpha_match = true;
    bool ink_ok = true;
    if (cdx_light && cdx_dark && cdx_s1 == 128 && cdx_s2 == 128) {
        for (size_t i = 0; i < 128u * 128u; ++i) {
            const BYTE a1 = cdx_light[i * 4 + 3], a2 = cdx_dark[i * 4 + 3];
            if (a1 != a2) alpha_match = false;
            if (a1 == 255) {
                ++opaque_cnt;
                if (cdx_light[i * 4 + 2] < 240 || cdx_dark[i * 4 + 2] > 48) ink_ok = false;
            }
        }
    }
    t.check(opaque_cnt > 1000 && alpha_match && ink_ok &&
                ProviderGpBitmap(AccountType::Codex, true) !=
                    ProviderGpBitmap(AccountType::Codex, false),
            "icons: Codex 深/浅底自动切换白/深墨且保留完整 alpha 掩码");
}

// ---------- OpenRouter（/api/v1/credits + /api/v1/key 双端点自适应） ----------
void TestOpenRouter(T& t) {
    const int64_t now = MakeUnixForTest(2026, 12, 10, 10, 0, 0);
    const int64_t mono = NowMono();

    // 1. 分派表 / 请求规格 / 辅助判定
    const ProviderOps& ops = ProviderOpsOf(AccountType::OpenRouter);
    t.check(std::string(ops.id) == "openrouter" && ops.badge == L'O' && ops.uses_api_key &&
                !ops.local_hub && std::string(ops.contract) == kOpenRouterContract &&
                ops.build_fallback_request != nullptr &&
                std::string(ops.default_alias) == "OpenRouter",
            "or: ProviderOps 分派表完整（含 403 回退端点）");
    t.check(ProviderOpsById("openrouter") == &ops && ProviderOpsByBadge(L'O').badge == L'O',
            "or: 按 id 与徽章查表一致");
    t.check(!ProviderSingleCard(AccountType::OpenRouter) &&
                !ProviderAlertCapable(AccountType::OpenRouter) &&
                ProviderIsMoneyAccount(AccountType::OpenRouter) &&
                std::wstring(ProviderCurrencySymbol(AccountType::OpenRouter)) == L"$",
            "or: 支持多卡、归属美元金额类账户");
    const auto spec_main = BuildOpenRouterRequest({});
    const auto spec_fb = BuildOpenRouterKeyRequest({});
    t.check(spec_main.url == "https://openrouter.ai/api/v1/credits" && spec_main.auth_bearer &&
                spec_fb.url == "https://openrouter.ai/api/v1/key" && spec_fb.auth_bearer,
            "or: 主端点 /credits 与回退端点 /key 请求规格正确");

    // 2. 解析 /api/v1/credits（Management Key 账户余额）
    {
        const std::string body = R"({"data":{"total_credits":100.5,"total_usage":25.75}})";
        ParseResult r = ParseOpenRouterResponse(body, now, mono);
        t.check(r.ok && !r.protocol_error && r.balances.size() == 1 &&
                    r.balances[0].currency == "USD" && r.balances[0].kind == "credits" &&
                    r.balances[0].total_raw == "74.75" && r.balances[0].topped_raw == "100.50" &&
                    r.balances[0].spend_total_raw == "25.75",
                "or: /credits 精确十进制减法计算剩余余额");

        // 科学计数法微小消耗 + 极小正余额
        ParseResult tiny = ParseOpenRouterResponse(
            R"({"data":{"total_credits":0.005,"total_usage":4.5e-7}})", now, mono);
        t.check(tiny.ok && tiny.balances.size() == 1 &&
                    FormatMoney(ParseDecimal(tiny.balances[0].total_raw), "USD") == "<$0.01",
                "or: /credits 兼容科学计数法与 <$0.01 展示");

        // 超支负余额保留符号
        ParseResult neg = ParseOpenRouterResponse(
            R"({"data":{"total_credits":10.0,"total_usage":10.25}})", now, mono);
        t.check(neg.ok && neg.balances.size() == 1 && neg.balances[0].total_raw == "-0.25",
                "or: /credits 超支负值保留十进制符号");
    }

    // 3. 解析 /api/v1/key（普通 Key：有预算上限 + 免费模型日额）
    {
        const std::string body =
            R"({"data":{"label":"sk-or-v1-au7...890","limit":100,"limit_remaining":74.5,)"
            R"("limit_reset":"monthly","usage":25.5,"usage_daily":1.25,"usage_weekly":8.4,)"
            R"("usage_monthly":25.5,"is_free_tier":false,"is_management_key":false,)"
            R"("effective_budget":{"limit_usd":50,"remaining_usd":17.5,"spend_usd":32.5,)"
            R"("reset_interval":"weekly","resets_at":"2026-12-14T00:00:00.000Z","scope":"member"},)"
            R"("free_model_daily_requests":{"limit":50,"used":12,"remaining":38}}})";
        ParseResult r = ParseOpenRouterResponse(body, now, mono);
        const QuotaWindow* bw = nullptr;
        const QuotaWindow* fw = nullptr;
        for (const auto& w : r.windows) {
            if (w.stable_key == "or_budget") bw = &w;
            if (w.stable_key == "or_free_day") fw = &w;
        }
        t.check(r.ok && r.balances.size() == 1 && r.balances[0].kind == "budget" &&
                    r.balances[0].total_raw == "17.50" && r.balances[0].topped_raw == "50.00" &&
                    r.balances[0].spend_daily_raw == "1.25" &&
                    r.balances[0].spend_weekly_raw == "8.40" &&
                    r.balances[0].spend_monthly_raw == "25.50",
                "or: /key 优先采用 effective_budget 剩余预算并保留日/周/月消耗");
        t.check(bw && bw->remaining_percent == 35 && bw->has_reset &&
                    bw->reset_at_utc == MakeUnixForTest(2026, 12, 14, 0, 0, 0),
                "or: /key or_budget 百分比与 resets_at 正确");
        t.check(fw && fw->remaining_percent == 76 && fw->has_remaining && fw->remaining == 38 &&
                    fw->limit == 50 && fw->has_reset &&
                    fw->reset_at_utc == MakeUnixForTest(2026, 12, 11, 0, 0, 0),
                "or: /key free_model_daily_requests 解析与 UTC 午夜重置正确");

        // 仅有 Key 自身 limit + limit_reset:"monthly"（无 effective_budget）
        const std::string key_lim =
            R"({"data":{"limit":100,"limit_remaining":74.5,"limit_reset":"monthly",)"
            R"("usage":25.5,"usage_daily":0.5,"usage_weekly":5.0,"usage_monthly":25.5}})";
        ParseResult r2 = ParseOpenRouterResponse(key_lim, now, mono);
        t.check(r2.ok && r2.balances.size() == 1 && r2.balances[0].kind == "budget" &&
                    r2.balances[0].total_raw == "74.50" && r2.windows.size() == 1 &&
                    r2.windows[0].stable_key == "or_budget" &&
                    r2.windows[0].remaining_percent == 74 && r2.windows[0].has_reset &&
                    r2.windows[0].reset_at_utc == MakeUnixForTest(2027, 1, 1, 0, 0, 0),
                "or: /key limit_reset=monthly 推算下月 1 日 UTC 重置与剩余 74%");
    }

    // 4. 解析 /api/v1/key（普通 Key：无预算上限 → 主显示本月已用/累计已用）
    {
        const std::string body =
            R"({"data":{"label":"sk-or-v1-unlim","limit":null,"limit_remaining":null,)"
            R"("limit_reset":null,"effective_budget":null,"usage":45.8,"usage_daily":0.45,)"
            R"("usage_weekly":3.2,"usage_monthly":12.4,"is_free_tier":false,)"
            R"("free_model_daily_requests":{"limit":1000,"used":20,"remaining":980}}})";
        ParseResult r = ParseOpenRouterResponse(body, now, mono);
        t.check(r.ok && r.balances.size() == 1 && r.balances[0].kind == "spend" &&
                    r.balances[0].total_raw == "12.40" && r.balances[0].spend_daily_raw == "0.45" &&
                    r.balances[0].spend_total_raw == "45.80" && r.windows.size() == 1 &&
                    r.windows[0].stable_key == "or_free_day",
                "or: /key 无上限时主值取本月已用并附免费模型日额");

        // 缺 usage_monthly 时回退累计 usage
        const std::string body_tot =
            R"({"data":{"limit":null,"limit_remaining":null,"usage":19.25}})";
        ParseResult r2 = ParseOpenRouterResponse(body_tot, now, mono);
        t.check(r2.ok && r2.balances.size() == 1 && r2.balances[0].kind == "spend" &&
                    r2.balances[0].total_raw == "19.25" && r2.balances[0].spend_monthly_raw.empty(),
                "or: /key 无 usage_monthly 时回退累计已用");
    }

    // 5. 解析器错误与信封分类
    {
        t.check(ParseOpenRouterResponse("not json", now, mono).protocol_error &&
                    ParseOpenRouterResponse(R"({"data":{}})", now, mono).protocol_error,
                "or: 非法 JSON 或空 data → protocol_error");
        ParseResult e401 = ParseOpenRouterResponse(
            R"({"error":{"code":401,"message":"Invalid credentials"}})", now, mono);
        t.check(!e401.ok && !e401.protocol_error && e401.failure == ParseFailure::ServerAuth &&
                    e401.server_code == "401",
                "or: error 信封 401 → ServerAuth");
        ParseResult e500 = ParseOpenRouterResponse(
            R"({"error":{"code":500,"message":"Internal error"}})", now, mono);
        t.check(!e500.ok && !e500.protocol_error && e500.failure == ParseFailure::ServerTransient,
                "or: error 信封 500 → ServerTransient");
    }

    // 6. 配置落盘契约（type=5）与 SnapshotJson 往返
    {
        AppConfig cfg;
        t.check(ConfigIo::Load(
                    R"({"config_version":2,"display":{},"query":{},"notify":{},"account_seq":6,"accounts":[)"
                    R"({"id":"acc6","type":5,"alias":"OR","enabled":true,"cred_rev":2,"alert_cny":10.0},)"
                    R"({"id":"acc7","type":99}]})",
                    cfg) &&
                    cfg.accounts.size() == 1 && cfg.accounts[0].type == AccountType::OpenRouter &&
                    cfg.accounts[0].cred_rev == 2 && std::fabs(cfg.accounts[0].alert_cny - 10.0) < 0.01,
                "or: type=5 读回为 OpenRouter 且未知 type 丢弃");
        bool no_default = true;
        for (const auto& a : AppConfig::Defaults())
            no_default = no_default && a.type != AccountType::OpenRouter;
        t.check(no_default, "or: 默认账户集不含 OpenRouter（按需添加）");

        ParseResult pr = ParseOpenRouterResponse(
            R"({"data":{"limit":50,"limit_remaining":17.5,"limit_reset":"weekly",)"
            R"("usage":32.5,"usage_daily":1.25,"usage_weekly":10.0,"usage_monthly":25.0}})",
            now, mono);
        ProviderSnapshot orig;
        orig.provider_id = kProviderOpenRouter;
        orig.account_id = "acc6";
        orig.credential_revision = 2;
        orig.status = FetchStatus::Ok;
        orig.last_success_at_utc = now;
        orig.balances = pr.balances;
        orig.windows = pr.windows;
        ProviderSnapshot back;
        t.check(SnapshotJson::Parse(SnapshotJson::Dump(orig), back) && back.balances.size() == 1 &&
                    back.balances[0].kind == "budget" && back.balances[0].total_raw == "17.50" &&
                    back.balances[0].spend_daily_raw == "1.25" &&
                    back.balances[0].spend_weekly_raw == "10.00" &&
                    back.balances[0].spend_monthly_raw == "25.00" &&
                    back.balances[0].spend_total_raw == "32.50",
                "or: SnapshotJson 往返完整保留 kind 与日/周/月/累计消耗");
    }

    // 7. 显示模型四路（credits / budget / spend）与历史/检查器趋势
    {
        AccountConfig acc;
        acc.id = "or1";
        acc.type = AccountType::OpenRouter;
        acc.alias = "OpenRouter";
        acc.cred_rev = 1;
        DisplayOptions opt;

        auto flat_of = [](const DisplayModel& m) {
            std::wstring s;
            if (!m.lines.empty())
                for (const auto& seg : m.lines[0]) s += seg.text;
            return s;
        };

        // 7a: Credits 模式（余额 $74.75）
        ProviderSnapshot s_cred = MakeOpenRouterTestSnapshot(now);
        s_cred.last_success_mono = mono;
        s_cred.balances[0].observed_mono = mono;
        std::vector<AccountView> v_cred = {{&acc, &s_cred}};
        t.check(flat_of(BuildDisplayModel(v_cred, opt, now, mono, 300)) == L"OpenRouter $74.75",
                "or: credits 常驻行显示美元余额");
        auto rng_cred = BuildRingItems(v_cred, opt, now, mono, 300);
        t.check(rng_cred.size() == 1 && rng_cred[0].center == L"$74" && rng_cred[0].full_ring &&
                    !rng_cred[0].low && !rng_cred[0].empty,
                "or: credits 圆环满环 + 紧凑整数美元");
        auto cards_cred = BuildDetailCards(v_cred, now, 300);
        t.check(cards_cred.size() == 1 && cards_cred[0].rows.size() == 1 &&
                    cards_cred[0].rows[0].label == L"USD" &&
                    cards_cred[0].rows[0].value_text == L"$74.75" &&
                    cards_cred[0].rows[0].reset_text == L"可用余额" &&
                    cards_cred[0].sub_pools.size() == 1 &&
                    cards_cred[0].sub_pools[0].summary.find(L"$100.50") != std::wstring::npos &&
                    FormatFlyoutResetText(cards_cred[0]).empty(),
                "or: credits 卡片展示 USD 余额与总额/已用构成");

        // 7b: Budget 模式（圆环走 or_budget 剩余比例弧）
        ParseResult pr_bud = ParseOpenRouterResponse(
            R"({"data":{"limit":100,"limit_remaining":35.0,"limit_reset":"monthly",)"
            R"("usage":65.0,"usage_daily":2.5,"free_model_daily_requests":{"limit":50,"used":10,"remaining":40}}})",
            now, mono);
        ProviderSnapshot s_bud = MakeOpenRouterTestSnapshot(now);
        s_bud.last_success_mono = mono;
        s_bud.balances = pr_bud.balances;
        s_bud.windows = pr_bud.windows;
        std::vector<AccountView> v_bud = {{&acc, &s_bud}};
        auto rng_bud = BuildRingItems(v_bud, opt, now, mono, 300);
        t.check(rng_bud.size() == 1 && !rng_bud[0].full_ring && rng_bud[0].arc_percent == 35 &&
                    rng_bud[0].center == L"$35",
                "or: budget 圆环弧度反映预算剩余比例");
        auto cards_bud = BuildDetailCards(v_bud, now, 300);
        t.check(cards_bud.size() == 1 && cards_bud[0].rows.size() == 1 &&
                    cards_bud[0].rows[0].reset_text == L"剩余预算" &&
                    cards_bud[0].spend_text == L"今日消耗 $2.50" &&
                    cards_bud[0].sub_pools.size() == 2 &&
                    cards_bud[0].sub_pools[1].name == L"免费模型日额",
                "or: budget 卡片展示剩余预算、今日消耗与免费模型日额");

        // 7c: Spend 模式（无上限 Key：0 已用绝不报低余额/红灯，嵌入隐藏标签剥去"月用 "）
        ParseResult pr_sp = ParseOpenRouterResponse(
            R"({"data":{"limit":null,"limit_remaining":null,"usage":0,"usage_daily":0,)"
            R"("usage_weekly":0,"usage_monthly":0,"free_model_daily_requests":{"limit":50,"used":5,"remaining":45}}})",
            now, mono);
        ProviderSnapshot s_sp = MakeOpenRouterTestSnapshot(now);
        s_sp.last_success_mono = mono;
        s_sp.balances = pr_sp.balances;
        s_sp.windows = pr_sp.windows;
        std::vector<AccountView> v_sp = {{&acc, &s_sp}};
        t.check(flat_of(BuildDisplayModel(v_sp, opt, now, mono, 300)) == L"OpenRouter 月用 $0.00",
                "or: spend 无上限常驻行显示月用金额");
        DisplayOptions opt_nw = opt;
        opt_nw.embed_show_windows = false;
        auto emb_nw = BuildEmbedItems(v_sp, opt_nw, now, mono, 300);
        t.check(emb_nw.size() == 1 && emb_nw[0].values.size() == 1 &&
                    emb_nw[0].values[0].text == L"$0.00",
                "or: spend 嵌入关闭窗口标签后仅保留金额");
        auto rng_sp = BuildRingItems(v_sp, opt, now, mono, 300);
        t.check(rng_sp.size() == 1 && !rng_sp[0].low && !rng_sp[0].empty,
                "or: spend 已用 $0.00 不误报低额或耗尽红灯");
        auto cards_sp = BuildDetailCards(v_sp, now, 300);
        t.check(cards_sp.size() == 1 && cards_sp[0].rows.size() == 1 &&
                    cards_sp[0].rows[0].reset_text == L"本月已用" &&
                    cards_sp[0].rows[0].tone == DetailTone::Neutral &&
                    cards_sp[0].sub_pools.size() == 2 &&
                    cards_sp[0].sub_pools[0].name == L"周期消耗" &&
                    cards_sp[0].sub_pools[1].name == L"免费模型日额",
                "or: spend 卡片主显本月已用，次级条展示周期消耗与免费模型日额");

        // 7d: 历史采样与检查器趋势（USD 单位 + 免费日额切页）
        UsageHistory hist;
        AccountHistory ah;
        ah.account_id = acc.id;
        RecordSnapshotSamples(ah, acc, s_bud, now - 3600);
        s_bud.balances[0].total_raw = "32.00";
        RecordSnapshotSamples(ah, acc, s_bud, now);
        hist.accounts.push_back(std::move(ah));
        t.check(AccountHasTrend(hist, acc, s_bud), "or: 采样 2 点后 AccountHasTrend 为真");
        const auto ts0 = ui::ExtractTrendSeries(hist, acc, s_bud, 0, 1, now);
        const auto ts1 = ui::ExtractTrendSeries(hist, acc, s_bud, 1, 1, now);
        t.check(!ts0.is_percent && ts0.unit == L"$" && ts0.points.size() == 2 &&
                    ts0.tabs.size() >= 2 && ts0.tabs[0].label == L"剩余预算" && ts1.is_percent &&
                    ts1.unit == L"%",
                "or: 检查器趋势首 tab 为 USD 曲线，可切至百分比窗口 tab");
    }

    // 8. 调度器双端点 403 自动回退状态机
    {
        struct OrHost : ISchedulerHost {
            AppConfig cfg;
            ProviderSnapshot snap;
            AppConfig& Cfg() override { return cfg; }
            size_t AccountCount() override { return cfg.accounts.size(); }
            const AccountConfig& AccountAt(size_t i) override { return cfg.accounts[i]; }
            ProviderSnapshot* FindSnap(const std::string& id) override {
                return id == "or_s" ? &snap : nullptr;
            }
            std::string GetKey(const AccountConfig&) override { return "sk-or-v1-testkey1234"; }
            std::string GetAccountId(const AccountConfig&) override { return {}; }
            std::string GetEndpointBase(const AccountConfig&) override { return {}; }
            void OnSnapshotsChanged(bool) override {}
            void OnNotifyThreshold(const AccountConfig&) override {}
            bool IsShuttingDown() const override { return false; }
        } host;
        AccountConfig acc;
        acc.id = "or_s";
        acc.type = AccountType::OpenRouter;
        acc.cred_rev = 1;
        host.cfg.accounts.push_back(acc);
        host.snap.provider_id = kProviderOpenRouter;
        host.snap.account_id = "or_s";
        host.snap.credential_revision = 1;
        host.snap.status = FetchStatus::Fetching;

        Scheduler sch;
        sch.Init(&host, nullptr, nullptr);
        sch.OnSettingsChanged();

        auto reply = [&](int status, const char* body) {
            HttpResponse r;
            r.provider_id = kProviderOpenRouter;
            r.account_id = "or_s";
            r.credential_revision = host.cfg.accounts[0].cred_rev;
            r.http_status = status;
            if (body) r.body = body;
            sch.OnResponse(std::move(r));
        };

        // 首次 403（普通 Key 打 /credits）→ 自动切回退端点，不停机
        t.check(!sch.UsingFallbackEndpoint("or_s"), "or-sched: 初始走主端点 /credits");
        reply(403, R"({"error":{"code":403,"message":"Only management keys"}})");
        t.check(sch.UsingFallbackEndpoint("or_s") && host.snap.status == FetchStatus::Fetching,
                "or-sched: 主端点 403 自动切至回退端点 /key 且不停机");

        // 回退端点返回 200 /key 数据 → 成功发布快照且记住回退端点
        reply(200, R"({"data":{"limit":null,"usage":12.5,"usage_monthly":4.2,"usage_daily":0.3}})");
        t.check(host.snap.status == FetchStatus::Ok &&
                    host.snap.contract_revision == kOpenRouterContract &&
                    host.snap.balances.size() == 1 && host.snap.balances[0].total_raw == "4.20" &&
                    sch.UsingFallbackEndpoint("or_s"),
                "or-sched: 回退端点 200 发布快照并保持记住回退态");

        // 若回退端点本身也 403 → 不死循环，正常停机 AuthError
        reply(403, nullptr);
        t.check(host.snap.status == FetchStatus::AuthError,
                "or-sched: 回退端点再遇 403 停机 AuthError（杜绝循环）");

        // 换 Key（递增 cred_rev + OnAccountChanged）→ 重置回退标志，重新优先试主端点
        host.cfg.accounts[0].cred_rev = 2;
        sch.OnAccountChanged("or_s");
        t.check(!sch.UsingFallbackEndpoint("or_s"), "or-sched: 换 Key 重置回退标志");

        // 主端点 401（无效 Key）→ 直接停机，不触发 403 回退
        reply(401, nullptr);
        t.check(host.snap.status == FetchStatus::AuthError && !sch.UsingFallbackEndpoint("or_s"),
                "or-sched: 401 直接 AuthError 不切回退端点");
    }
}

} // namespace

int RunSelfTests() {
    T t;
    SelftestPrintW(L"QuotaBar --selftest 合成测试（不访问网络）\n");
    TestComputePercent(t);
    TestKimiParse(t);
    TestDeepSeekParse(t);
    TestCodexParse(t);
    TestGlmParse(t);
    TestAntigravity(t);
    TestOpenRouter(t);
    TestUserAgent(t);
    TestJsonBounds(t);
    TestMoney(t);
    TestDisplayModel(t);
    TestConfigAccounts(t);
    TestUiLayout(t);
    TestQuotaLayout(t);
    TestDispLayout(t);
    TestAgentPush(t);
    TestProviderOps(t);
    TestRegressions(t);
    TestEmbedRows(t);
    TestBarColorsAndModes(t);
    TestRingItems(t);
    TestSnapshotRoundtrip(t);
    TestSchedulerBasics(t);
    TestSlotGeom(t);
    TestSlotText(t);
    TestSlotPalette(t);
    TestSlotTextNoWrap(t);
    TestTypeRamp(t);
    TestHistorySampling(t);
    TestDepletionEstimate(t);
    TestTodaySpend(t);
    TestDailyBalanceReport(t);
    TestHistoryJsonRoundtrip(t);
    TestIdentityKeyIsolation(t);
    TestMoveVisible(t);
    TestThemePalettes(t);
    TestRefreshFeedback(t);
    TestP0Redesign(t);
    TestFlyoutLayout(t);
    TestP2StudioAndArrange(t);
    TestResetNotification(t);
    TestAihotResetFeed(t);
    TestAihotAnnouncementNotifications(t);
    TestAihotPendingNotices(t);
    TestProviderIcons(t);
    char buf[160];
    sprintf_s(buf, "---- 共 %d 项：通过 %d，失败 %d ----\n", t.pass + t.fail, t.pass,
              t.fail);
    SelftestPrint(buf);
    return t.fail ? 1 : 0;
}

} // namespace qb
