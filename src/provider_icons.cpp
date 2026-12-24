// provider_icons.cpp — 原厂图标加载与两路绘制。
// PNG 从 RCDATA 经 IStream 交给 GDI+ 解码一次：Gdiplus::Bitmap 留作 GDI+ 直绘，
// 同源像素手工预乘成 BGRA 供 D2D（D2D 语义 = PREMULTIPLIED，GDI+ = 直值 alpha）。
#include "provider_icons.hpp"
#include "theme.hpp"
#include <objidl.h> // GDI+ 头的前置要求（IStream）
#include <gdiplus.h>
#include <memory>
#include <vector>

namespace qb {

namespace {

struct IconBuf {
    std::unique_ptr<Gdiplus::Bitmap> bmp;          // GDI+ 直绘（直值 alpha；深底版本）
    std::vector<BYTE> premul;                      // D2D 用预乘 BGRA（含 stride，top-down）
    std::unique_ptr<Gdiplus::Bitmap> bmp_dark_ink; // 浅底用的深色字墨变体（仅单色图标 Codex）
    std::vector<BYTE> premul_dark_ink;             // D2D 浅底预乘 BGRA（仅单色图标 Codex）
    UINT side = 0;
    bool ready = false;
};

IconBuf* Slot(AccountType t) {
    static IconBuf buf[kAccountTypeCount]; // 每个 AccountType 一枚
    if ((int)t < 0 || (int)t >= kAccountTypeCount) return nullptr; // 越界类型：调用方按未就绪处理
    return &buf[(int)t];
}

const wchar_t* ResName(AccountType t) {
    switch (t) {
        case AccountType::Kimi: return L"PVID_KIMI";
        case AccountType::Codex: return L"PVID_CODEX";
        case AccountType::Glm: return L"PVID_GLM";
        case AccountType::Deepseek: return L"PVID_DEEPSEEK";
        case AccountType::Antigravity: return L"PVID_ANTIGRAVITY";
        case AccountType::OpenRouter: return L"PVID_OPENROUTER";
    }
    return nullptr;
}

bool IsMonoLightGlyph(AccountType t) { return t == AccountType::Codex; }

} // namespace

void ProviderIconsInit() {
    static bool done = false;
    if (done) return;
    done = true;
    theme::EnsureGdiplus();
    HINSTANCE inst = GetModuleHandleW(nullptr);
    for (int i = 0; i < kAccountTypeCount; ++i) {
        const auto t = (AccountType)i;
        const wchar_t* name = ResName(t);
        IconBuf* s = Slot(t);
        if (!name || !s) continue;
        HRSRC rc = FindResourceW(inst, name, (LPCWSTR)RT_RCDATA);
        HGLOBAL h = rc ? LoadResource(inst, rc) : nullptr;
        const void* bytes = h ? LockResource(h) : nullptr;
        const DWORD size = h ? SizeofResource(inst, rc) : 0;
        if (!bytes || !size) continue;
        // 资源块不可写，拷到可移动内存再包 IStream（fDeleteOnRelease 托管释放）
        HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, size);
        if (!mem) continue;
        void* p = GlobalLock(mem);
        if (!p) {
            GlobalFree(mem);
            continue;
        }
        memcpy(p, bytes, size);
        GlobalUnlock(mem);
        IStream* stream = nullptr;
        if (FAILED(CreateStreamOnHGlobal(mem, TRUE, &stream))) {
            GlobalFree(mem);
            continue;
        }
        std::unique_ptr<Gdiplus::Bitmap> bmp(Gdiplus::Bitmap::FromStream(stream));
        stream->Release(); // 释放即回收 mem
        if (!bmp || bmp->GetLastStatus() != Gdiplus::Ok) continue;
        Gdiplus::Rect full(0, 0, (INT)bmp->GetWidth(), (INT)bmp->GetHeight());
        Gdiplus::BitmapData bd{};
        if (bmp->LockBits(&full, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB,
                          &bd) != Gdiplus::Ok)
            continue;
        const int w = (int)bd.Width, hgt = (int)bd.Height;
        const int stride = (int)bd.Stride;
        s->premul.assign((size_t)stride * hgt, 0);
        // 单色白图（Codex）同步生成浅底深墨版（#111827），浅色主题徽章与浅色任务栏共用
        const bool build_dark_ink = IsMonoLightGlyph(t);
        std::unique_ptr<Gdiplus::Bitmap> dark_bmp;
        Gdiplus::BitmapData dbd{};
        bool dark_locked = false;
        if (build_dark_ink) {
            s->premul_dark_ink.assign((size_t)stride * hgt, 0);
            dark_bmp = std::make_unique<Gdiplus::Bitmap>(w, hgt, PixelFormat32bppARGB);
            if (dark_bmp && dark_bmp->GetLastStatus() == Gdiplus::Ok &&
                dark_bmp->LockBits(&full, Gdiplus::ImageLockModeWrite, PixelFormat32bppARGB,
                                   &dbd) == Gdiplus::Ok) {
                dark_locked = true;
            }
        }
        for (int y = 0; y < hgt; ++y) {
            const BYTE* src = (const BYTE*)bd.Scan0 + (size_t)y * stride;
            BYTE* dst = s->premul.data() + (size_t)y * stride;
            BYTE* dpre = build_dark_ink ? (s->premul_dark_ink.data() + (size_t)y * stride)
                                        : nullptr;
            BYTE* dgdi =
                dark_locked ? ((BYTE*)dbd.Scan0 + (size_t)y * (size_t)dbd.Stride) : nullptr;
            for (int x = 0; x < w; ++x) {
                const BYTE b = src[x * 4 + 0], g2 = src[x * 4 + 1];
                const BYTE r = src[x * 4 + 2], a = src[x * 4 + 3];
                dst[x * 4 + 0] = (BYTE)((UINT)b * a / 255);
                dst[x * 4 + 1] = (BYTE)((UINT)g2 * a / 255);
                dst[x * 4 + 2] = (BYTE)((UINT)r * a / 255);
                dst[x * 4 + 3] = a;
                if (build_dark_ink) {
                    const BYTE dr = (BYTE)((UINT)r * 0x11 / 255);
                    const BYTE dg = (BYTE)((UINT)g2 * 0x18 / 255);
                    const BYTE db = (BYTE)((UINT)b * 0x27 / 255);
                    if (dgdi) {
                        dgdi[x * 4 + 0] = db;
                        dgdi[x * 4 + 1] = dg;
                        dgdi[x * 4 + 2] = dr;
                        dgdi[x * 4 + 3] = a;
                    }
                    dpre[x * 4 + 0] = (BYTE)((UINT)db * a / 255);
                    dpre[x * 4 + 1] = (BYTE)((UINT)dg * a / 255);
                    dpre[x * 4 + 2] = (BYTE)((UINT)dr * a / 255);
                    dpre[x * 4 + 3] = a;
                }
            }
        }
        if (dark_locked) {
            dark_bmp->UnlockBits(&dbd);
            s->bmp_dark_ink = std::move(dark_bmp);
        }
        bmp->UnlockBits(&bd);
        s->side = (UINT)w;
        s->bmp = std::move(bmp);
        s->ready = true;
    }
}

bool ProviderIconReady(AccountType t) {
    IconBuf* s = Slot(t);
    return s && s->ready;
}

bool ProviderIconIsGlyph(AccountType t) {
    return t == AccountType::Codex || t == AccountType::Antigravity;
}

void DrawProviderIcon(HDC hdc, AccountType t, const RECT& box, bool on_dark) {
    Gdiplus::Bitmap* bmp = ProviderGpBitmap(t, on_dark);
    if (!bmp || box.right <= box.left || box.bottom <= box.top) return;
    Gdiplus::Graphics g(hdc);
    g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    g.DrawImage(bmp, Gdiplus::Rect(box.left, box.top, box.right - box.left,
                                   box.bottom - box.top));
}

const BYTE* ProviderIconPixels(AccountType t, UINT& side, bool on_dark) {
    IconBuf* s = Slot(t);
    if (!s || !s->ready) return nullptr;
    side = s->side;
    if (!on_dark && !s->premul_dark_ink.empty()) return s->premul_dark_ink.data();
    return s->premul.data();
}

Gdiplus::Bitmap* ProviderGpBitmap(AccountType t, bool on_dark) {
    IconBuf* s = Slot(t);
    if (!s || !s->ready) return nullptr;
    if (!on_dark && s->bmp_dark_ink) return s->bmp_dark_ink.get();
    return s->bmp.get();
}

} // namespace qb
