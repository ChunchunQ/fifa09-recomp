// FIFA 09: PlayStation buttons and keyboard keys in the game's own button pictures. [psicons] (22 Dec 2026)
// Every button is one small picture (data0.big data/ui/external/ion_sports07/platform/proxy/art/*.big, the same in data1.big's
// platform/xenon/art): A B X Y a coloured disc, the others a light and a dark copy side by side, some of them turned.
// ReGPU hands us the decoded picture when it uploads it (Mk9ButtonAtlas, Mk9PaintButtons): the
// letters are wiped inside their boxes (fifa09_button_table.h) and ours are drawn, the button's own shape stays.
// MK9_BUTTON_ICONS (offline_setup.cpp, the "Button icons" setting), live:
//   "ps"                     cross circle square triangle, L1 R1 L2 R2 L3 R3, options, L / R sticks
//   "kb:a=J;b=K;x=L;...;"    the player's keys
//   anything else            the game's own letters
// The console's logo (the guide button) becomes a house in every mode: no console signs in the PC version.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <map>
#include <string>
#include <vector>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "fifa09_button_table.h"

namespace
{
std::string IconsEnv()
{
    char v[1024] = {};
    const DWORD n = GetEnvironmentVariableA("MK9_BUTTON_ICONS", v, sizeof(v));
    return n && n < sizeof(v) ? std::string(v, n) : std::string();
}
bool IsKeyboard(const std::string& e) { return e.compare(0, 3, "kb:") == 0; }

std::map<std::string, std::string> ParseKeys(const std::string& e) // "kb:a=J;b=K;" -> {"a": "J", ...}
{
    std::map<std::string, std::string> keys;
    for (size_t p = 3; p < e.size();)
    {
        const size_t end = e.find(';', p), eq = e.find('=', p);
        if (end == std::string::npos || eq == std::string::npos || eq > end)
            break;
        keys[e.substr(p, eq - p)] = e.substr(eq + 1, end - eq - 1);
        p = end + 1;
    }
    return keys;
}

std::wstring KeyLabel(const std::string& key) // the SDK's key name, short enough for a small picture
{
    static const std::map<std::string, const wchar_t*> names = {
        { "Return", L"Ent" }, { "NumpadEnter", L"Ent" }, { "Backspace", L"Bksp" }, { "Escape", L"Esc" }, { "Space", L"Spc" }, { "Delete", L"Del" },
        { "Insert", L"Ins" }, { "PageUp", L"PgU" }, { "PageDown", L"PgD" }, { "Shift", L"Shft" }, { "Control", L"Ctrl" },
        { "Up", L"\u2191" }, { "Down", L"\u2193" }, { "Left", L"\u2190" }, { "Right", L"\u2192" }, { "CapsLock", L"Caps" },
        { "Quote", L"'" }, { "Comma", L"," }, { "Minus", L"-" }, { "Period", L"." }, { "Slash", L"/" }, { "Semicolon", L";" }, { "Plus", L"=" },
        { "LBracket", L"[" }, { "RBracket", L"]" }, { "Backslash", L"\\" }, { "Backtick", L"`" }, { "NumpadPlus", L"+" }, { "NumpadMinus", L"-" },
        { "NumpadStar", L"*" }, { "NumpadSlash", L"/" },
    };
    if (const auto it = names.find(key); it != names.end())
        return it->second;
    if (key.compare(0, 6, "Numpad") == 0 && key.size() == 7)
        return { L'N', wchar_t(key[6]) };
    return std::wstring(key.begin(), key.begin() + std::min<size_t>(key.size(), 4));
}

// Coverage (0..255) of `text` in a w x h box, middle, as large as fits up to `size` pixels.
std::vector<uint8_t> TextCoverage(const std::wstring& text, int w, int h, int size)
{
    constexpr int S = 4; // drawn four times as large, then averaged: clean edges at 10-14 pixels
    std::vector<uint8_t> out(size_t(w) * h, 0);
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc)
        return out;
    BITMAPINFO bi{};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), w * S, -h * S, 1, 32, BI_RGB };
    void* bits = nullptr;
    if (HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0))
    {
        HGDIOBJ oldBmp = SelectObject(dc, bmp), oldFont = nullptr;
        memset(bits, 0, size_t(w) * h * S * S * 4);
        HFONT font = nullptr;
        for (int px = size * S; px >= 5 * S; px -= 2)
        {
            HFONT next = CreateFontW(-px, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                DEFAULT_PITCH, L"Arial Narrow");
            HGDIOBJ prev = SelectObject(dc, next);
            if (!oldFont)
                oldFont = prev;
            if (font)
                DeleteObject(font);
            font = next;
            SIZE ts{};
            GetTextExtentPoint32W(dc, text.c_str(), int(text.size()), &ts);
            if (ts.cx <= w * S)
                break;
        }
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        TEXTMETRICW tm{};
        GetTextMetricsW(dc, &tm);
        SIZE ts{};
        GetTextExtentPoint32W(dc, text.c_str(), int(text.size()), &ts);
        // capitals sit in the middle: their height is about 0.72 of the em, above the baseline
        const int cap = int((tm.tmHeight - tm.tmInternalLeading) * 0.72f);
        TextOutW(dc, (w * S - ts.cx) / 2, (h * S + cap) / 2 - tm.tmAscent, text.c_str(), int(text.size()));
        GdiFlush();
        const uint8_t* b = static_cast<const uint8_t*>(bits);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
            {
                int sum = 0;
                for (int j = 0; j < S; j++)
                    for (int i = 0; i < S; i++)
                        sum += b[((size_t(y) * S + j) * w * S + x * S + i) * 4 + 1];
                out[size_t(y) * w + x] = uint8_t(sum / (S * S));
            }
        SelectObject(dc, oldBmp);
        if (oldFont)
            SelectObject(dc, oldFont);
        if (font)
            DeleteObject(font);
        DeleteObject(bmp);
    }
    DeleteDC(dc);
    return out;
}

struct Canvas
{
    uint8_t* p;
    int kW, kH;
    const uint8_t* colour = nullptr; // RGB instead of the grey `v`
    void Blend(int x, int y, float a, uint8_t v)
    {
        if (x < 0 || y < 0 || x >= kW || y >= kH || a <= 0)
            return;
        uint8_t* d = p + (size_t(y) * kW + x) * 4;
        a = std::min(a, 1.0f);
        for (int c = 0; c < 3; c++)
            d[c] = uint8_t(d[c] + ((colour ? colour[c] : v) - d[c]) * a + 0.5f);
        d[3] = uint8_t(d[3] + (255 - d[3]) * a + 0.5f);
    }
    void Clear(int x0, int y0, int x1, int y1, uint8_t v)
    {
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++)
            {
                uint8_t* d = p + (size_t(y) * kW + x) * 4;
                d[0] = d[1] = d[2] = v;
                d[3] = 0;
            }
    }
    // f(px, py): distance to the edge in pixels, below 0 inside
    template <class F> void Fill(float cx, float cy, float r, uint8_t v, F f)
    {
        for (int y = int(cy - r - 1); y <= int(cy + r + 1); y++)
            for (int x = int(cx - r - 1); x <= int(cx + r + 1); x++)
                Blend(x, y, std::clamp(0.5f - f(x + 0.5f - cx, y + 0.5f - cy), 0.0f, 1.0f), v);
    }
    void Text(const std::wstring& t, float cx, float cy, int w, int h, int size, uint8_t v, bool transposed = false)
    {
        const std::vector<uint8_t> c = TextCoverage(t, w, h, size);
        const int bw = transposed ? h : w, bh = transposed ? w : h, x0 = int(std::lround(cx - bw * 0.5f)), y0 = int(std::lround(cy - bh * 0.5f));
        for (int y = 0; y < bh; y++)
            for (int x = 0; x < bw; x++)
                Blend(x0 + x, y0 + y, c[transposed ? size_t(x) * w + y : size_t(y) * w + x] / 255.0f, v);
    }
};

float Segment(float x, float y, float ax, float ay, float bx, float by, float r)
{
    const float dx = bx - ax, dy = by - ay, t = std::clamp(((x - ax) * dx + (y - ay) * dy) / (dx * dx + dy * dy), 0.0f, 1.0f);
    return std::hypot(x - ax - t * dx, y - ay - t * dy) - r;
}
float Box(float x, float y, float hx, float hy, float r)
{
    const float qx = std::fabs(x) - (hx - r), qy = std::fabs(y) - (hy - r);
    return std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f)) + std::min(std::max(qx, qy), 0.0f) - r;
}

void PaintSymbol(Canvas& c, const std::string& s, float x, float y, uint8_t ink, bool turned = false)
{
    constexpr float r = 0.95f; // half the line
    if (s == "cross")
        c.Fill(x, y, 7, ink, [](float px, float py) {
            return std::min(Segment(px, py, -4, -4, 4, 4, r), Segment(px, py, 4, -4, -4, 4, r)); });
    else if (s == "circle")
        c.Fill(x, y, 7, ink, [](float px, float py) { return std::fabs(std::hypot(px, py) - 5.0f) - r; });
    else if (s == "square")
        c.Fill(x, y, 7, ink, [](float px, float py) { return std::fabs(Box(px, py, 4.3f, 4.3f, 0.3f)) - r; });
    else if (s == "triangle")
        c.Fill(x, y, 8, ink, [](float px, float py) {
            return std::min({ Segment(px, py, 0, -5.6f, 5.1f, 3.2f, r), Segment(px, py, 5.1f, 3.2f, -5.1f, 3.2f, r),
                Segment(px, py, -5.1f, 3.2f, 0, -5.6f, r) }); });
    else if (s == "share") // three rays over a line, like the pad's own button
        c.Fill(x, y, 7, ink, [turned](float px, float py) {
            if (turned) std::swap(px, py);
            return std::min({ Segment(px, py, 0, -1, 0, -4.5f, 0.7f), Segment(px, py, -2.6f, 0.4f, -4.6f, -2.4f, 0.7f),
                Segment(px, py, 2.6f, 0.4f, 4.6f, -2.4f, 0.7f), Segment(px, py, -4, 3.4f, 4, 3.4f, 0.7f) }); });
    else if (s == "options")
        c.Fill(x, y, 7, ink, [turned](float px, float py) {
            if (turned) std::swap(px, py);
            return std::min({ Segment(px, py, -4, -3, 4, -3, 0.7f), Segment(px, py, -4, 0, 4, 0, 0.7f), Segment(px, py, -4, 3, 4, 3, 0.7f) }); });
    else if (s == "house")
        c.Fill(x, y, 8, ink, [](float px, float py) {
            const float roof = std::max((std::fabs(px) * 0.77f + (py + 6.0f) * -0.64f) , py + 0.2f) , walls = Box(px, py - 2.2f, 4.2f, 3.0f, 0.4f);
            const float door = Box(px, py - 3.6f, 1.2f, 2.2f, 0.1f);
            return std::max(std::min(roof, walls), -door); });
}
} // namespace

bool Mk9ButtonIconsPS() { return true; } // the guide button is painted in every mode, so the picture always comes to us

// Changes whenever the painted pixels would: the picture is uploaded again when the player picks other icons or another key.
uint64_t Mk9ButtonIconsKey()
{
    uint64_t h = 0xCBF29CE484222325ull;
    for (char ch : IconsEnv())
        h = (h ^ uint8_t(ch)) * 0x100000001B3ull;
    return h | 1;
}

int Mk9ButtonAtlas(const uint8_t* guest, uint32_t width, uint32_t height, uint32_t format)
{
    if (!guest || format != 20 /* DXT4/5 */ || width > 640 || height > 328)
        return -1;
    uint64_t hash = 0;
    for (size_t i = 0; i < std::size(kPictures); i++)
    {
        const Picture& p = kPictures[i];
        if (p.width != width || p.height != height)
            continue;
        if (!p.hash)
            return int(i);
        if (!hash)
        {
            hash = 0xCBF29CE484222325ull;
            for (size_t o = 0; o < 0x4000; o += 8)
            {
                uint64_t v;
                memcpy(&v, guest + o, 8);
                hash = (hash ^ v) * 0x100000001B3ull;
            }
        }
        if (hash == p.hash)
            return int(i);
    }
    return -1;
}

void Mk9PaintButtons(int atlas, uint8_t* rgba, uint32_t width)
{
    if (atlas < 0 || atlas >= int(std::size(kPictures)) || width != kPictures[atlas].width)
        return;
    const Picture& pic = kPictures[atlas];
    const std::string env = IconsEnv();
    const bool ps = env == "ps", kb = IsKeyboard(env);
    const std::map<std::string, std::string> keys = kb ? ParseKeys(env) : std::map<std::string, std::string>{};
    Canvas c{ rgba, int(pic.width), int(pic.height) };
    for (size_t i = pic.first; i < size_t(pic.first) + pic.count; i++)
    {
        const Item& it = kItems[i];
        const uint8_t face = it.dark ? 24 : 236, ink = it.dark ? 236 : 24;
        const float cx = (it.x0 + it.x1) * 0.5f, cy = (it.y0 + it.y1) * 0.5f;
        auto wipe = [&] {
            for (int y = std::max(0, it.y0 - 1); y < std::min(c.kH, it.y1 + 1); y++)
                for (int x = std::max(0, it.x0 - 1); x < std::min(c.kW, it.x1 + 1); x++)
                    if (uint8_t* d = rgba + (size_t(y) * c.kW + x) * 4;
                        d[3] > 200 && (it.shape != Face || std::hypot(x + 0.5f - cx, y + 0.5f - cy) < 10))   // the rim of a round button stays
                        d[0] = d[1] = d[2] = face;
        };
        if (it.shape == Guide)
        {
            c.Fill(cx, cy, 12, face, [](float x, float y) { return std::hypot(x, y) - 11.3f; });
            PaintSymbol(c, "house", cx, cy, ink);
            continue;
        }
        if (it.shape == Plain)
        {
            const float rx = (it.x1 - it.x0) * 0.5f, ry = (it.y1 - it.y0) * 0.5f;
            static const uint8_t rim[3] = { 138, 150, 156 }, top[3] = { 206, 216, 221 };
            auto oval = [&](float ax, float ay) { return [ax, ay](float x, float y) { return (std::hypot(x / ax, y / ay) - 1.0f) * std::min(ax, ay); }; };
            c.colour = rim;
            c.Fill(cx, cy, std::max(rx, ry), 0, oval(rx, ry));
            c.colour = top;
            c.Fill(cx, cy, std::max(rx, ry), 0, oval(rx - 2.0f, ry - 2.0f));
            c.colour = nullptr;
            continue;
        }
        if (it.shape == Disc)
        {
            const auto f = keys.find(it.key);
            if (!ps && (!kb || f == keys.end() || f->second.empty()))
                continue; // the game's own coloured button
            for (int y = 0; y < c.kH; y++) // the disc turns dark, its soft edge stays
                for (int x = 0; x < c.kW; x++)
                    if (uint8_t* d = rgba + (size_t(y) * c.kW + x) * 4; d[3])
                        d[0] = d[1] = d[2] = 30;
            if (ps)
            {
                static const uint8_t cross[3] = { 124, 178, 232 }, circle[3] = { 255, 102, 102 }, square[3] = { 229, 154, 219 }, triangle[3] = { 64, 226, 160 };
                c.colour = it.key[0] == 'a' ? cross : it.key[0] == 'b' ? circle : it.key[0] == 'x' ? square : triangle;
                PaintSymbol(c, it.ps, cx, it.key[0] == 'y' ? cy + 0.8f : cy, 255);
                c.colour = nullptr;
            }
            else
            {
                const std::wstring label = KeyLabel(f->second);
                c.Text(label, cx, cy, 18, 16, label.size() > 1 ? 12 : 16, 236);
            }
            continue;
        }
        if (ps)
        {
            wipe();
            if (it.shape == Face)
                PaintSymbol(c, it.ps, cx, cy, ink, it.turned);
            else
                c.Text(std::wstring(it.ps, it.ps + strlen(it.ps)), cx, cy, 22, 16, it.shape == Stick ? 17 : 16, ink, it.turned);
            continue;
        }
        if (!kb)
            continue;
        if (it.shape == Stick)
        {
            if (it.key[0] == 'r')
                continue; // the right stick has no keys
            auto key = [&](const char* k) { const auto f = keys.find(k); return f == keys.end() ? std::wstring() : KeyLabel(f->second); };
            const std::wstring up = key("lstick_up"), row = key("lstick_left") + key("lstick_down") + key("lstick_right");
            if (up.size() != 1 || row.size() != 3)
                continue; // long key names do not fit in the disc
            wipe();
            const float d = 4.5f;
            c.Text(up, it.turned ? cx - d : cx, it.turned ? cy : cy - d, 10, 10, 10, ink, it.turned);
            c.Text(row, it.turned ? cx + d : cx, it.turned ? cy : cy + d, 20, 10, 10, ink, it.turned);
            continue;
        }
        const auto f = keys.find(it.key);
        if (f == keys.end() || f->second.empty())
            continue;
        wipe();
        const std::wstring label = KeyLabel(f->second);
        const bool small = !strcmp(it.key, "start") || !strcmp(it.key, "back");
        c.Text(label, cx, cy, small ? 14 : it.shape == Face ? 17 : 22, 16, label.size() > 1 ? 12 : 16, ink, it.turned);
    }
}

#ifdef FIFA09_ICONS_TEST
#include <cstdio>
int main(int argc, char** argv) // in.bin out.bin: every picture of the table, raw RGBA one after the other
{
    FILE *f = fopen(argv[1], "rb"), *o = fopen(argv[2], "wb");
    for (int n = 0; f && o && n < int(std::size(kPictures)); n++)
    {
        std::vector<uint8_t> b(size_t(kPictures[n].width) * kPictures[n].height * 4);
        if (fread(b.data(), 1, b.size(), f) != b.size()) return 1;
        Mk9PaintButtons(n, b.data(), kPictures[n].width);
        fwrite(b.data(), 1, b.size(), o);
    }
    return 0;
}
#endif
