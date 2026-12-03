#include "http.hpp"
#include "providers.hpp"
#include "util.hpp"
#include "log.hpp"
#include <winhttp.h>
#include <atomic>
#include <map>
#include <mutex>
#include <vector>

#pragma comment(lib, "winhttp.lib")

namespace qb {

// 请求头 User-Agent = "QuotaBar/" + exe 版本资源。2026-11-27 前这里靠 APP_VERSION 宏拼版本,
// 而该宏从未被任何构建脚本定义（build.bat / CMakeLists 都没有）,实际发出去的一直是兜底值
// QuotaBar/1.0.0——各平台访问日志里分不出版本。现在与侧栏页脚同读 util::ExeVersion。
std::wstring HttpUserAgent() {
    const std::wstring& v = ExeVersion();
    return v.empty() ? std::wstring(L"QuotaBar/0.0.0") : L"QuotaBar/" + v;
}

static std::string ReadHeader(HINTERNET request, DWORD query) {
    wchar_t value[512]{};
    DWORD size = sizeof(value);
    if (!WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX, value, &size,
                             WINHTTP_NO_HEADER_INDEX)) return {};
    return WideToUtf8(value);
}

// UI 消息体：携带事件与 ctx 的 shared_ptr（跨线程保活）
struct HttpEventMsg {
    std::shared_ptr<void> ctx;   // 保持存活
    DWORD event = 0;
    DWORD_PTR value = 0;         // REQUEST_ERROR: dwError；DATA_AVAILABLE: 可用字节数；READ_COMPLETE: 读取字节数
};

struct HttpClient::Impl {
    HWND wnd = nullptr;
    UINT msg = 0;
    DoneFn on_done;
    HINTERNET session = nullptr;
    std::atomic<bool> dead{false};

    std::atomic<int64_t> next_id{1};
    std::atomic<LONG> timer_seq{1000};

    struct Ctx {
        int64_t id = 0;
        std::string provider;
        std::string account;
        int64_t cred_rev = 0;
        HINTERNET connect = nullptr;
        HINTERNET request = nullptr;
        std::atomic<LONG> finished{0};     // 已生成最终响应
        bool cancelled = false;
        bool too_large = false;
        DWORD err = 0;
        int status = 0;
        std::string retry_after;
        std::string etag;
        std::string cache_control;
        std::string send_body;              // 请求体副本：异步发送期间必须存活
        std::string body;
        size_t max_body_bytes = 0;          // 解压后的正文上限
        size_t read_offset = 0;            // 本次 ReadData 写入位置
        int64_t start_mono = 0;
        UINT_PTR timer = 0;
        std::shared_ptr<Impl> owner;
    };

    // raw 指针 → shared_ptr 映射（回调线程查找）；HANDLE_CLOSING 时移除
    std::mutex mu;
    std::map<Ctx*, std::shared_ptr<Ctx>> raw_map;

    static void CALLBACK StatusCallback(HINTERNET, DWORD_PTR ctx_ptr, DWORD status,
                                        LPVOID info, DWORD info_len) {
        auto* raw = (Ctx*)ctx_ptr;
        if (!raw) return;
        const auto self = raw->owner;
        std::shared_ptr<Ctx> ctx;
        HWND wnd = nullptr;
        UINT msg = 0;
        {
            // 最后一条回调解除请求上下文的保活。即使窗口已退出，仍清理表项。
            std::lock_guard<std::mutex> lk(self->mu);
            auto it = self->raw_map.find(raw);
            if (it == self->raw_map.end()) return; // 句柄已关闭
            ctx = it->second;
            if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) self->raw_map.erase(it);
            if (self->dead) return;
            wnd = self->wnd;
            msg = self->msg;
        }
        auto* m = new HttpEventMsg();
        m->ctx = ctx;
        m->event = status;
        if (status == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR && info) {
            WINHTTP_ASYNC_RESULT* res = (WINHTTP_ASYNC_RESULT*)info;
            m->value = res ? (DWORD_PTR)res->dwError : 0;
        } else if ((status == WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE ||
                    status == WINHTTP_CALLBACK_STATUS_SECURE_FAILURE) && info &&
                   info_len >= sizeof(DWORD)) {
            m->value = *(const DWORD*)info;
        } else if (status == WINHTTP_CALLBACK_STATUS_READ_COMPLETE) {
            m->value = (DWORD_PTR)info_len;
        }
        if (!PostMessage(wnd, msg, 0, (LPARAM)m)) {
            delete m; // 队列满/窗口已销毁：Pump 不会再接手，必须就地释放
        }
    }

    void ClearTimer(Ctx* ctx) {
        if (ctx->timer) {
            KillTimer(wnd, ctx->timer);
            ctx->timer = 0;
        }
    }
    void CloseRequestHandle(Ctx* ctx) {
        if (ctx->request) {
            HINTERNET h = ctx->request;
            ctx->request = nullptr;
            WinHttpCloseHandle(h);
        }
    }
    void CloseHandles(Ctx* ctx) {
        CloseRequestHandle(ctx);
        if (ctx->connect) {
            HINTERNET h = ctx->connect;
            ctx->connect = nullptr;
            WinHttpCloseHandle(h);
        }
    }
    void Finish(std::shared_ptr<Ctx> ctx, bool network_error) {
        if (ctx->finished.exchange(1)) return;
        ClearTimer(ctx.get());
        CloseHandles(ctx.get());
        HttpResponse r;
        r.request_id = ctx->id;
        r.provider_id = ctx->provider;
        r.account_id = ctx->account;
        r.credential_revision = ctx->cred_rev;
        r.error_code = ctx->err;
        r.http_status = ctx->status;
        r.retry_after = std::move(ctx->retry_after);
        r.etag = std::move(ctx->etag);
        r.cache_control = std::move(ctx->cache_control);
        r.body = std::move(ctx->body);
        r.too_large = ctx->too_large;
        r.cancelled = ctx->cancelled;
        r.elapsed_ms = NowMono() - ctx->start_mono;
        r.network_error = network_error;
        if (!dead && on_done) on_done(std::move(r));
    }
};

bool HttpClient::Init(HWND notify_wnd, UINT msg, DoneFn on_done) {
    impl_ = std::make_shared<Impl>();
    impl_->wnd = notify_wnd;
    impl_->msg = msg;
    impl_->on_done = std::move(on_done);

    impl_->session = WinHttpOpen(HttpUserAgent().c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                 WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS,
                                 WINHTTP_FLAG_ASYNC);
    if (!impl_->session) {
        impl_->session = WinHttpOpen(HttpUserAgent().c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS,
                                     WINHTTP_FLAG_ASYNC);
    }
    if (!impl_->session) {
        Log::Write(LogLevel::Error, "http", "WinHttpOpen 失败");
        return false;
    }
    // 阶段超时（总期限另由 kHttpTotalTimeoutMs 定时器强制）
    WinHttpSetTimeouts(impl_->session, (int)kHttpPhaseTimeoutMs, (int)kHttpPhaseTimeoutMs,
                       (int)kHttpPhaseTimeoutMs, (int)kHttpPhaseTimeoutMs);
    WinHttpSetStatusCallback(impl_->session, Impl::StatusCallback,
                             WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS |
                                 WINHTTP_CALLBACK_STATUS_SECURE_FAILURE |
                                 WINHTTP_CALLBACK_STATUS_REDIRECT,
                             0);
    return true;
}

void HttpClient::Shutdown() {
    if (!impl_) return;
    impl_->dead = true;               // 新事件不再入队
    // 取消全部在途请求
    std::vector<std::shared_ptr<Impl::Ctx>> all;
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        for (auto& kv : impl_->raw_map) {
            if (kv.second->finished.load() == 0) {
                kv.second->cancelled = true;
            }
            all.push_back(kv.second);
        }
    }
    for (auto& c : all) {
        impl_->ClearTimer(c.get());
        impl_->CloseHandles(c.get());
    }
}

bool HttpClient::Pending() const {
    if (!impl_) return false;
    std::lock_guard<std::mutex> lk(impl_->mu);
    return !impl_->raw_map.empty();
}

void HttpClient::Finalize() {
    if (!impl_) return;
    if (impl_->session) {
        WinHttpCloseHandle(impl_->session);
        impl_->session = nullptr;
    }
    impl_.reset();
}

int64_t HttpClient::Start(ProviderRequest&& req) {
    if (!impl_ || !impl_->session || impl_->dead) return 0;
    URL_COMPONENTSW uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {}, path[1024] = {};
    uc.lpszHostName = host; uc.dwHostNameLength = 255;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 1023;
    std::wstring url = Utf8ToWide(req.spec.url);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc) || uc.dwHostNameLength == 0) {
        Log::Write(LogLevel::Error, "http", "URL 解析失败");
        return 0;
    }

    auto ctx = std::make_shared<Impl::Ctx>();
    ctx->id = impl_->next_id++;
    ctx->provider = req.provider_id;
    ctx->account = req.account_id;
    ctx->cred_rev = req.credential_revision;
    ctx->owner = impl_;
    ctx->start_mono = NowMono();
    ctx->max_body_bytes = req.max_body_bytes;

    ctx->connect = WinHttpConnect(impl_->session, host, uc.nPort, 0);
    if (!ctx->connect) {
        Log::WriteF(LogLevel::Error, "http", "连接失败 provider=%s", req.provider_id.c_str());
        return 0;
    }
    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    const std::wstring verb = Utf8ToWide(req.spec.method.empty() ? "GET" : req.spec.method);
    ctx->request = WinHttpOpenRequest(ctx->connect, verb.c_str(), path, nullptr,
                                      WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!ctx->request) {
        Log::WriteF(LogLevel::Error, "http", "OpenRequest 失败 provider=%s",
                    req.provider_id.c_str());
        HINTERNET h = ctx->connect;
        ctx->connect = nullptr;
        WinHttpCloseHandle(h);
        return 0;
    }
    // 禁用自动重定向：携带密钥的请求不跟随跨域（§9.2）
    DWORD disable = WINHTTP_DISABLE_REDIRECTS;
    WinHttpSetOption(ctx->request, WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof(disable));
    if (req.accept_gzip) {
        DWORD decompress = WINHTTP_DECOMPRESSION_FLAG_GZIP;
        if (!WinHttpSetOption(ctx->request, WINHTTP_OPTION_DECOMPRESSION, &decompress,
                              sizeof(decompress))) {
            Log::WriteF(LogLevel::Error, "http", "开启 gzip 解压失败 provider=%s",
                        req.provider_id.c_str());
            impl_->CloseHandles(ctx.get());
            return 0;
        }
    }
    const auto previous = WinHttpSetStatusCallback(
        ctx->request, Impl::StatusCallback, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS |
            WINHTTP_CALLBACK_FLAG_HANDLES | WINHTTP_CALLBACK_STATUS_SECURE_FAILURE |
            WINHTTP_CALLBACK_STATUS_REDIRECT, 0);
    DWORD_PTR context = reinterpret_cast<DWORD_PTR>(ctx.get());
    if (previous == WINHTTP_INVALID_STATUS_CALLBACK ||
        !WinHttpSetOption(ctx->request, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context))) {
        Log::WriteF(LogLevel::Error, "http", "设置异步请求回调失败 provider=%s",
                    req.provider_id.c_str());
        impl_->CloseHandles(ctx.get());
        return 0;
    }

    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        impl_->raw_map[ctx.get()] = ctx;
    }
    std::wstring headers = L"Accept: application/json\r\n";
    if (!req.accept_gzip) headers += L"Accept-Encoding: identity\r\n";
    // 认证头名随 provider（Authorization / x-codeium-csrf-token）；值为空则整个头不发
    if (!req.auth_header.empty()) {
        headers += Utf8ToWide(req.spec.auth_header ? req.spec.auth_header : "Authorization") +
                   L": " + Utf8ToWide(req.auth_header) + L"\r\n";
    }
    for (const auto& kv : req.extra_headers) {
        headers += Utf8ToWide(kv.first) + L": " + Utf8ToWide(kv.second) + L"\r\n";
    }
    // 请求体：非空即随请求发送（Content-Length 由 dwTotalLength 推得,WinHTTP 自动补头）
    ctx->send_body = req.spec.body;
    const bool has_body = !ctx->send_body.empty();
    if (has_body) headers += L"Content-Type: application/json\r\n";
    if (!WinHttpSendRequest(ctx->request, headers.c_str(), (DWORD)headers.size(),
                            has_body ? (LPVOID)ctx->send_body.data() : WINHTTP_NO_REQUEST_DATA,
                            has_body ? (DWORD)ctx->send_body.size() : 0,
                            has_body ? (DWORD)ctx->send_body.size() : 0,
                            context)) {
        Log::WriteF(LogLevel::Error, "http", "发送失败 provider=%s", req.provider_id.c_str());
        ctx->finished = 1; // 启动失败由调用方处理，上下文仍等 HANDLE_CLOSING 后释放
        impl_->CloseHandles(ctx.get());
        return 0;
    }
    // 总期限（海外代理冷连接如 chatgpt.com 常见 10~15s）
    UINT_PTR timer = (UINT_PTR)impl_->timer_seq++;
    ctx->timer = timer;
    SetTimer(impl_->wnd, timer, kHttpTotalTimeoutMs, nullptr);
    return ctx->id;
}

void HttpClient::Cancel(int64_t request_id) {
    if (!impl_) return;
    std::shared_ptr<Impl::Ctx> ctx;
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        for (auto& kv : impl_->raw_map) {
            if (kv.second->id == request_id) { ctx = kv.second; break; }
        }
    }
    if (!ctx || ctx->finished.load()) return;
    ctx->cancelled = true;
    impl_->CloseRequestHandle(ctx.get()); // → HANDLE_CLOSING → Finish
}

size_t HttpClient::InFlightCount() const {
    if (!impl_) return 0;
    std::lock_guard<std::mutex> lk(impl_->mu);
    size_t n = 0;
    for (auto& kv : impl_->raw_map) {
        if (kv.second->finished.load() == 0) ++n;
    }
    return n;
}

void HttpClient::OnTimer(UINT_PTR timer_id) {
    if (!impl_) return;
    // timer_id 即 ctx->timer；找到并取消
    std::shared_ptr<Impl::Ctx> ctx;
    {
        std::lock_guard<std::mutex> lk(impl_->mu);
        for (auto& kv : impl_->raw_map) {
            if (kv.second->timer == timer_id) { ctx = kv.second; break; }
        }
    }
    if (ctx && ctx->finished.load() == 0) {
        ctx->cancelled = true;   // 超时 → 取消
        impl_->CloseRequestHandle(ctx.get());
    }
}

void HttpClient::Pump(void* msg_ptr) {
    if (!impl_) {
        delete (HttpEventMsg*)msg_ptr;
        return;
    }
    std::unique_ptr<HttpEventMsg> m((HttpEventMsg*)msg_ptr);
    auto ctx = std::static_pointer_cast<Impl::Ctx>(m->ctx);
    if (!ctx) return;
    if (ctx->finished.load()) return;

    DWORD event = m->event;
    switch (event) {
        case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
            if (!WinHttpReceiveResponse(ctx->request, nullptr)) {
                ctx->err = GetLastError();
                impl_->Finish(ctx, true);
            }
            break;

        case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE: {
            DWORD status = 0, size = sizeof(status);
            if (WinHttpQueryHeaders(ctx->request,
                                    WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                                    WINHTTP_NO_HEADER_INDEX)) {
                ctx->status = (int)status;
            }
            // 诊断:内容长度/编码(不落内容)
            DWORD cl = 0, clsz = sizeof(cl);
            wchar_t ce[32] = {};
            DWORD cesz = sizeof(ce);
            bool has_cl = WinHttpQueryHeaders(
                ctx->request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX, &cl, &clsz, WINHTTP_NO_HEADER_INDEX);
            bool has_ce = WinHttpQueryHeaders(ctx->request, WINHTTP_QUERY_CONTENT_ENCODING,
                                              WINHTTP_HEADER_NAME_BY_INDEX, ce, &cesz,
                                              WINHTTP_NO_HEADER_INDEX);
            Log::WriteF(LogLevel::Info, "http", "%s headers status=%d cl=%s%zu enc=%s",
                        ctx->provider.c_str(), ctx->status,
                        has_cl ? "" : "?", has_cl ? (size_t)cl : 0,
                        has_ce ? WideToUtf8(ce).c_str() : "-");
            ctx->retry_after = ReadHeader(ctx->request, WINHTTP_QUERY_RETRY_AFTER);
            ctx->etag = ReadHeader(ctx->request, WINHTTP_QUERY_ETAG);
            ctx->cache_control = ReadHeader(ctx->request, WINHTTP_QUERY_CACHE_CONTROL);
            if (ctx->status == 304) {
                impl_->Finish(ctx, false);
                break;
            }
            // 标准异步模式：HEADERS 后必须 QueryDataAvailable 一次以推动首个 DATA_AVAILABLE
            if (!WinHttpQueryDataAvailable(ctx->request, nullptr)) {
                ctx->err = GetLastError();
                impl_->Finish(ctx, true);
            }
            break;
        }

        case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE: {
            DWORD avail = (DWORD)m->value;
            if (avail == 0) {
                impl_->Finish(ctx, false); // 结束帧（仅此单点判流结束）
                break;
            }
            if (avail > ctx->max_body_bytes - ctx->body.size()) {
                ctx->too_large = true;
                impl_->Finish(ctx, false);
                break;
            }
            ctx->read_offset = ctx->body.size();
            ctx->body.resize(ctx->read_offset + avail);
            // 只读一次：按 DATA_AVAILABLE 帧尺寸
            if (!WinHttpReadData(ctx->request, ctx->body.data() + ctx->read_offset, avail, 0)) {
                ctx->body.resize(ctx->read_offset);
                ctx->err = GetLastError();
                impl_->Finish(ctx, true);
            }
            break;
        }

        case WINHTTP_CALLBACK_STATUS_READ_COMPLETE: {
            size_t read = (size_t)m->value;
            if (ctx->body.size() > ctx->read_offset + read) {
                ctx->body.resize(ctx->read_offset + read); // 实际读取量修正
            }
            // 推动下一块：QueryDataAvailable（异步回调触发 DATA_AVAILABLE）→ 在事件中读
            if (!WinHttpQueryDataAvailable(ctx->request, nullptr)) {
                ctx->err = GetLastError();
                impl_->Finish(ctx, true);
            }
            break;
        }

        case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
            // 取消与真实错误都按 network_error 收尾（cancelled 标志在 Finish 里
            // 决定调度器是否计入退避），两路终点一致
            ctx->err = (DWORD)m->value;
            impl_->Finish(ctx, true);
            break;

        case WINHTTP_CALLBACK_STATUS_SECURE_FAILURE: {
            // lpvStatusInformation 指向 WINHTTP_CALLBACK_SECURE_FLAG_* 标志位 DWORD
            // （不是错误码本身）；置 0x80000000 标记位与 Win32 错误码区分，
            // SecureFailureText() 据此解码人类可读原因
            const DWORD bits = (DWORD)m->value;
            ctx->err = bits ? (0x80000000u | bits) : (DWORD)ERROR_WINHTTP_SECURE_FAILURE;
            impl_->Finish(ctx, true);
            break;
        }

        case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
            // 未完成即关闭（主动取消或超时）→ 通知调度器按失败退避
            ctx->cancelled = true;
            impl_->Finish(ctx, true);
            break;

        default:
            break;
    }
}

const char* SecureFailureText(DWORD error_code, char* buf, size_t cap) {
    if (!(error_code & 0x80000000u)) return nullptr;
    const DWORD bits = error_code & 0x7FFFFFFFu;
    // WINHTTP_CALLBACK_SECURE_FLAG_*（winhttp.h 值固定，显式列出避免依赖头版本）
    struct { DWORD bit; const char* text; } tab[] = {
        {0x01, "CN不符"}, {0x02, "证书过期"}, {0x04, "未知CA"},
        {0x08, "CN不符(忽略)"}, {0x10, "日期无效(忽略)"}, {0x20, "用途错误"},
        {0x40, "吊销检查失败"}, {0x80, "证书已吊销"},
    };
    std::string out = "TLS校验失败";
    bool any = false;
    for (const auto& e : tab) {
        if (bits & e.bit) {
            out += any ? "|" : ":";
            out += e.text;
            any = true;
        }
    }
    if (!any) {
        char hex[16];
        snprintf(hex, sizeof(hex), "%lx", (unsigned long)bits);
        out += std::string(":未知位0x") + hex;
    }
    snprintf(buf, cap, "%s", out.c_str());
    return buf;
}

} // namespace qb
