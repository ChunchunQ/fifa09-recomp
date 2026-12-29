// [fifa09boot] FIFA 09: the first-start screens from the player's own title screen picture (NEW_PORT.md section 5).
// - Host::bootScreen: the screen ReGPU shows while it searches / compiles the game's shaders and builds the seed's
//   pipelines on the first start. 1280x720 RGBA8 drawn with GDI.
// - mk9_regpu_boot_art: the same picture for the pre-game window.
// The picture: data1.big, data/ui/game/screens/bootflow/03_pressstart.big (RefPack), entry "12": one DXT5 picture of 2384x724, tiled, with the title
// screen's parts beside each other: the cloth behind everything (from x 294) and Ronaldinho cut out (from x 1576, drawn 472 further left than there).
// Read once on a thread of its own, from the game folder or in place from a disc image. Nothing of the game is shipped or saved. Unreadable: a plain
// dark screen (no error shown).
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "mk9_iso.h"

std::wstring FifaGameFolder(); // fifa09_iso.cpp
std::wstring Mk9GameImage();  // fifa09_iso.cpp

namespace
{
constexpr int kW = 1280, kH = 720;

// ---------------------------------------------------------------- the movie's frames (decoded once)
struct Frames
{
    std::mutex mutex;
    std::vector<uint8_t> beam, logo; // top-down BGRA, kW x kH (the movie is 1280x720)
    int w = 0, h = 0;
    std::atomic<bool> started{ false }, done{ false };
} g_frames;

uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

// RefPack (EA's LZ77, 10 FB), bounds-checked.
bool RefPack(const std::vector<uint8_t>& src, std::vector<uint8_t>& out)
{
    const size_t n = src.size();
    if (n < 5 || src[1] != 0xFB)
        return false;
    const unsigned hdr = unsigned(src[0]) << 8 | src[1];
    const size_t w = (hdr & 0x8000) ? 4 : 3;
    size_t p = 2 + ((hdr & 0x0100) ? w : 0), size = 0;
    if (p + w > n)
        return false;
    for (size_t k = 0; k < w; k++)
        size = size << 8 | src[p + k];
    p += w;
    if (!size || size > 0x4000000)
        return false;
    out.clear();
    out.reserve(size);
    auto lit = [&](size_t c) {
        if (p + c > n || out.size() + c > size)
            return false;
        out.insert(out.end(), src.begin() + p, src.begin() + p + c);
        p += c;
        return true;
    };
    while (p < n)
    {
        const uint8_t b0 = src[p];
        size_t l, len, off;
        if (b0 < 0x80)
        {
            if (p + 2 > n) return false;
            const uint8_t b1 = src[p + 1];
            p += 2; l = b0 & 3; len = ((b0 & 0x1C) >> 2) + 3; off = (size_t(b0 & 0x60) << 3) + b1 + 1;
        }
        else if (b0 < 0xC0)
        {
            if (p + 3 > n) return false;
            const uint8_t b1 = src[p + 1], b2 = src[p + 2];
            p += 3; l = (b1 >> 6) & 3; len = (b0 & 0x3F) + 4; off = (size_t(b1 & 0x3F) << 8) + b2 + 1;
        }
        else if (b0 < 0xE0)
        {
            if (p + 4 > n) return false;
            const uint8_t b1 = src[p + 1], b2 = src[p + 2], b3 = src[p + 3];
            p += 4; l = b0 & 3; len = (size_t(b0 & 0x0C) << 6) + b3 + 5; off = (size_t(b0 & 0x10) << 12) + (size_t(b1) << 8) + b2 + 1;
        }
        else if (b0 < 0xFC)
        {
            p += 1;
            if (!lit(((b0 & 0x1F) << 2) + 4)) return false;
            continue;
        }
        else
        {
            p += 1;
            if (!lit(b0 & 3)) return false;
            break;
        }
        if (!lit(l) || off > out.size() || out.size() + len > size)
            return false;
        for (size_t k = 0; k < len; k++)
            out.push_back(out[out.size() - off]);
    }
    return out.size() == size;
}

// A named file of a BIG4 / BIGF directory at the start of `t`: offset and size in the archive.
bool BigEntry(const std::vector<uint8_t>& t, const char* want, uint32_t& off, uint32_t& size)
{
    if (t.size() < 16 || std::memcmp(t.data(), "BIG", 3) != 0)
        return false;
    const uint32_t count = Be32(&t[8]);
    size_t o = 16;
    for (uint32_t i = 0; i < count && o + 9 <= t.size(); i++)
    {
        const char* name = reinterpret_cast<const char*>(&t[o + 8]);
        const size_t len = strnlen(name, t.size() - o - 8);
        if (len == std::strlen(want) && std::memcmp(name, want, len) == 0)
        {
            off = Be32(&t[o]);
            size = Be32(&t[o + 4]);
            return true;
        }
        o += 8 + len + 1;
    }
    return false;
}

bool ReadTitleTexture(std::vector<uint8_t>& tex)
{
    FILE* f = nullptr;
    uint64_t base = 0;
    if (const std::wstring folder = FifaGameFolder(); !folder.empty())
        f = _wfopen((std::filesystem::path(folder) / "data1.big").c_str(), L"rb");
    else if (const std::wstring image = Mk9GameImage(); !image.empty())
    {
        std::vector<Mk9IsoFile> files;
        if (!Mk9IsoFiles(image, files))
            return false;
        const auto it = std::find_if(files.begin(), files.end(), [](const Mk9IsoFile& x) { return x.name == "data1.big"; });
        if (it == files.end())
            return false;
        base = it->offset;
        f = _wfopen(image.c_str(), L"rb");
    }
    if (!f)
        return false;
    auto read = [&](uint64_t at, size_t n, std::vector<uint8_t>& d) {
        d.resize(n);
        for (int tries = 0; tries < 3; tries++) // reads through a share can come back short now and then
            if (_fseeki64(f, int64_t(base + at), SEEK_SET) == 0 && fread(d.data(), 1, n, f) == n)
                return true;
        return false;
    };
    std::vector<uint8_t> head, packed, plain;
    uint32_t off = 0, size = 0;
    bool ok = read(0, 16, head) && std::memcmp(head.data(), "BIG4", 4) == 0;
    const uint32_t header = ok ? Be32(&head[12]) : 0;
    ok = ok && header >= 16 && header < 0x1000000 && read(0, header, head) &&
         BigEntry(head, "data/ui/game/screens/bootflow/03_pressstart.big", off, size) && size < (16u << 20) && read(off, size, packed);
    fclose(f);
    if (!ok || !RefPack(packed, plain) || !BigEntry(plain, "12", off, size) || uint64_t(off) + size > plain.size())
        return false;
    tex.assign(plain.begin() + off, plain.begin() + off + size);
    return true;
}

void DecodeThread()
{
    std::vector<uint8_t> t;
    constexpr uint32_t kTexW = 2384, kTexH = 724, kPitch = 608; // DXT5, pitch in blocks (32-block tiles)
    if (ReadTitleTexture(t) && t.size() >= 0x1000 + size_t(kPitch) * 192 * 16 && (Be32(&t[0x180]) & 63) == 20 &&
        (Be32(&t[0x184]) & 0x1FFF) + 1 == kTexW && ((Be32(&t[0x184]) >> 13) & 0x1FFF) + 1 == kTexH)
    {
        std::vector<uint8_t> tex(size_t(kTexW) * kTexH * 4); // BGRA
        const uint8_t* src = t.data() + 0x1000;
        for (uint32_t by = 0; by < kTexH / 4; by++)
            for (uint32_t bx = 0; bx < kTexW / 4; bx++)
            {
                // the Xenos' 2D tiling, 16 bytes a block; the 16-bit words are big-endian
                const uint32_t macro = ((bx >> 5) + (by >> 5) * (kPitch >> 5)) << 11;
                const uint32_t micro = ((bx & 7) + ((by & 6) << 2)) << 4;
                const uint32_t o = macro + ((micro & ~15u) << 1) + (micro & 15) + ((by & 8) << 7) + ((by & 1) << 4);
                const uint32_t at = ((o & ~511u) << 3) + ((o & 448) << 2) + (o & 63) + ((by & 16) << 7) +
                                    (((((by & 8) >> 2) + (bx >> 3)) & 3) << 6);
                if (at + 16 > t.size() - 0x1000)
                    continue;
                uint8_t q[16];
                for (int k = 0; k < 16; k++)
                    q[k] = src[at + (k ^ 1)];
                int a[8] = { q[0], q[1] };
                for (int k = 1; k < 7; k++)
                    a[k + 1] = a[0] > a[1] ? ((7 - k) * a[0] + k * a[1]) / 7 : k < 5 ? ((5 - k) * a[0] + k * a[1]) / 5 : k == 5 ? 0 : 255;
                uint64_t abits = 0;
                for (int k = 0; k < 6; k++)
                    abits |= uint64_t(q[2 + k]) << (8 * k);
                const uint32_t bits = uint32_t(q[12]) | uint32_t(q[13]) << 8 | uint32_t(q[14]) << 16 | uint32_t(q[15]) << 24;
                int c[4][3];
                for (int k = 0; k < 2; k++)
                {
                    const uint32_t v = uint32_t(q[8 + 2 * k]) | uint32_t(q[9 + 2 * k]) << 8;
                    c[k][0] = int((v & 31) * 255 / 31), c[k][1] = int(((v >> 5) & 63) * 255 / 63), c[k][2] = int((v >> 11) * 255 / 31);
                }
                for (int i = 0; i < 3; i++)
                    c[2][i] = (2 * c[0][i] + c[1][i]) / 3, c[3][i] = (c[0][i] + 2 * c[1][i]) / 3;
                for (uint32_t i = 0; i < 16; i++)
                {
                    uint8_t* d = &tex[(size_t(by * 4 + i / 4) * kTexW + bx * 4 + i % 4) * 4];
                    for (int k = 0; k < 3; k++)
                        d[k] = uint8_t(c[(bits >> (2 * i)) & 3][k]);
                    d[3] = uint8_t(a[(abits >> (3 * i)) & 7]);
                }
            }
        // the cloth fades into the dark towards its right end (x 992), Ronaldinho stands in front of it
        std::vector<uint8_t> bgra(size_t(kW) * kH * 4);
        for (int y = 0; y < kH; y++)
            for (int x = 0; x < kW; x++)
            {
                const uint8_t* b = &tex[(size_t(y) * kTexW + 294 + std::min(x, 985)) * 4];
                const float f = std::clamp((985.0f - x) / 420.0f, 0.0f, 1.0f);
                float v[3] = { 9 + (b[0] - 9) * f, 7 + (b[1] - 7) * f, 34 + (b[2] - 34) * f };
                if (x >= 474)
                {
                    const uint8_t* m = &tex[(size_t(y) * kTexW + x - 472 + 1576) * 4];
                    const float a = std::clamp((m[3] - 40) / 200.0f, 0.0f, 1.0f); // the cut-out's faint noise stays out
                    for (int k = 0; k < 3; k++)
                        v[k] = v[k] * (1 - a) + m[k] * a;
                }
                uint8_t* d = &bgra[(size_t(y) * kW + x) * 4];
                for (int k = 0; k < 3; k++)
                    d[k] = uint8_t(std::clamp(v[k] + 0.5f, 0.0f, 255.0f));
                d[3] = 255;
            }
        std::lock_guard lock(g_frames.mutex);
        g_frames.beam = bgra;
        g_frames.logo = std::move(bgra);
        g_frames.w = kW;
        g_frames.h = kH;
    }
    g_frames.done = true;
}

void StartDecode()
{
    if (!g_frames.started.exchange(true))
        std::thread(DecodeThread).detach();
}

// ---------------------------------------------------------------- drawing
void LoadFonts()
{
    static std::once_flag once;
    std::call_once(once, [] {
        wchar_t exe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        const std::filesystem::path root = std::filesystem::path(exe).parent_path();
        std::error_code ec;
        const std::filesystem::path dir =
            std::filesystem::is_directory(root / "resources" / "fonts", ec) ? root / "resources" / "fonts" : root / "fonts";
        for (const wchar_t* f : { L"SairaCondensed-Bold.ttf", L"SairaCondensed-Medium.ttf" })
            AddFontResourceExW((dir / f).c_str(), FR_PRIVATE, nullptr);
    });
}

HFONT Font(int px, int weight)
{
    // GDI's family names of the two files (name ID 1); Saira's capitals are small, so sizes are scaled up a fifth.
    const bool bold = weight >= FW_BOLD;
    return CreateFontW(-(px * 6 / 5), 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH,
                       bold ? L"Saira Condensed Condensed" : L"Saira Condensed Medium");
}

void Text(HDC dc, const std::wstring& s, RECT r, int px, int weight, COLORREF c, UINT align)
{
    HFONT f = Font(px, weight);
    HGDIOBJ old = SelectObject(dc, f);
    SetTextColor(dc, c);
    DrawTextW(dc, s.c_str(), int(s.size()), &r, align | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, old);
    DeleteObject(f);
}

// Darkens rows of the picture towards black (8, 8, 6): `top` .. `bottom`, strength a0 at top to a1 at bottom.
void Veil(uint8_t* px, int y0, int y1, float a0, float a1)
{
    for (int y = std::max(0, y0); y < std::min(kH, y1); y++)
    {
        const float t = y1 > y0 ? float(y - y0) / float(y1 - y0) : 0.f;
        const float a = a0 + (a1 - a0) * t;
        uint8_t* row = px + size_t(y) * kW * 4;
        for (int x = 0; x < kW; x++)
        {
            uint8_t* p = row + x * 4;
            p[0] = uint8_t(p[0] * (1 - a) + 6 * a);
            p[1] = uint8_t(p[1] * (1 - a) + 8 * a);
            p[2] = uint8_t(p[2] * (1 - a) + 8 * a);
        }
    }
}

std::wstring Thousands(uint32_t v)
{
    std::wstring s = std::to_wstring(v), out;
    for (size_t i = 0; i < s.size(); i++)
    {
        if (i && (s.size() - i) % 3 == 0)
            out += L',';
        out += s[i];
    }
    return out;
}

bool Draw(const wchar_t* title, uint32_t done, uint32_t total, std::vector<uint8_t>& rgba)
{
    LoadFonts();
    StartDecode();
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = kW;
    bi.bmiHeader.biHeight = -kH; // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dc || !bmp || !bits)
    {
        if (bmp)
            DeleteObject(bmp);
        if (dc)
            DeleteDC(dc);
        return false;
    }
    HGDIOBJ oldBmp = SelectObject(dc, bmp);
    uint8_t* px = static_cast<uint8_t*>(bits);
    bool art = false;
    {
        std::lock_guard lock(g_frames.mutex);
        if (g_frames.beam.size() == size_t(kW) * kH * 4)
        {
            std::memcpy(px, g_frames.beam.data(), g_frames.beam.size());
            art = true;
        }
    }
    if (art)
    {
        Veil(px, 430, kH, 0.0f, 0.88f);  // the texts and the bar at the bottom stay readable
    }
    else // the plain screen: near black, a red light at the bottom
        for (int y = 0; y < kH; y++)
            for (int x = 0; x < kW; x++)
            {
                const float dx = (x - kW * 0.5f) / (kW * 0.6f), dy = (y - kH * 1.0f) / (kH * 0.7f);
                const float g = std::clamp(1.0f - std::sqrt(dx * dx + dy * dy), 0.0f, 1.0f);
                uint8_t* p = px + (size_t(y) * kW + x) * 4;
                p[0] = uint8_t(6 + 14 * g);
                p[1] = uint8_t(6 + 8 * g);
                p[2] = uint8_t(10 + 100 * g);
            }
    SetBkMode(dc, TRANSPARENT);
    Text(dc, L"FIFA 09 PC", RECT{ 36, 24, 600, 56 }, 22, FW_BOLD, RGB(255, 255, 255), DT_LEFT | DT_VCENTER);
    Text(dc, L"PREPARING THE GAME", RECT{ 0, 494, kW, 542 }, 40, FW_BOLD, RGB(255, 255, 255), DT_CENTER | DT_VCENTER);
    Text(dc, L"First start only: the game's shaders are built once for your graphics card.", RECT{ 0, 544, kW, 572 }, 19,
         FW_MEDIUM, RGB(214, 220, 214), DT_CENTER | DT_VCENTER);

    // The work and its count, the bar (slanted ends like the game's menu bars), the note.
    std::wstring work = title ? title : L"";
    std::wstring count;
    float frac = 0.f;
    if (total)
    {
        frac = std::clamp(float(done) / float(total), 0.f, 1.f);
        count = Thousands(done) + L" / " + Thousands(total) + L"  \x00B7  " + std::to_wstring(int(frac * 100.f + 0.5f)) + L"%";
    }
    const int bx0 = 240, bx1 = kW - 240, by = kH - 96, bh = 10;
    Text(dc, work, RECT{ bx0, by - 40, bx1, by - 8 }, 22, FW_BOLD, RGB(255, 255, 255), DT_LEFT | DT_VCENTER);
    Text(dc, count, RECT{ bx0, by - 40, bx1, by - 8 }, 22, FW_BOLD, RGB(255, 255, 255), DT_RIGHT | DT_VCENTER);
    auto Bar = [&](int x0, int x1, COLORREF c) {
        if (x1 <= x0)
            return;
        POINT pts[4] = { { x0 + 6, by }, { x1, by }, { x1 - 6, by + bh }, { x0, by + bh } };
        HBRUSH b = CreateSolidBrush(c);
        HPEN pen = CreatePen(PS_SOLID, 1, c);
        HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, pen);
        Polygon(dc, pts, 4);
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(b);
        DeleteObject(pen);
    };
    Bar(bx0, bx1, RGB(62, 58, 58));
    if (total)
        Bar(bx0, bx0 + int((bx1 - bx0) * frac), RGB(206, 22, 28));
    else // searching: a short piece moving along
    {
        const int span = (bx1 - bx0) / 5;
        const int at = int((GetTickCount64() / 6) % uint64_t(bx1 - bx0 - span));
        Bar(bx0 + at, bx0 + at + span, RGB(206, 22, 28));
    }
    Text(dc, L"Next starts take under a second.", RECT{ 0, by + 22, kW, by + 48 }, 17, FW_MEDIUM, RGB(160, 170, 162),
         DT_CENTER | DT_VCENTER);
    GdiFlush();

    rgba.resize(size_t(kW) * kH * 4);
    for (size_t i = 0; i < size_t(kW) * kH; i++)
    {
        rgba[i * 4 + 0] = px[i * 4 + 2];
        rgba[i * 4 + 1] = px[i * 4 + 1];
        rgba[i * 4 + 2] = px[i * 4 + 0];
        rgba[i * 4 + 3] = 255;
    }
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
    return true;
}
} // namespace

// Called when the renderer is set up, so the picture is ready by the time the first-start screen shows (decoding to
// the logo shot takes ~4 s on one core; with the shader compiles running beside it a low-priority thread was too late).
void FifaBootArtStart() { StartDecode(); }

// Host::bootScreen (regpu_graphics_system.cpp).
bool FifaBootScreen(const wchar_t* title, uint32_t done, uint32_t total, std::vector<uint8_t>& rgba)
{
    return Draw(title, done, total, rgba);
}

// The pre-game window's art: the movie's logo shot, top-down BGRA. False until decoded.
extern "C" __declspec(dllexport) bool mk9_regpu_boot_art(const uint8_t** px, int* w, int* h)
{
    StartDecode();
    std::lock_guard lock(g_frames.mutex);
    if (g_frames.logo.empty())
        return false;
    *px = g_frames.logo.data();
    *w = g_frames.w;
    *h = g_frames.h;
    return true;
}

// No music in FIFA 09's screens.
extern "C" __declspec(dllexport) int mk9_regpu_boot_music(int) { return 0; }
