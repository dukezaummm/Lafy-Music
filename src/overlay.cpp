// overlay.cpp  --  the song progress bar under the radio wheel's song lines.
//
// Drawn in a small click-through, always-on-top layered window placed over the game window (the
// same kind of overlay the VISE menu uses), so it needs no render hook and no other plugin.
// Its own thread draws; the game tick only hands over the numbers with overlay_update().

#include "overlay.hpp"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <cstddef>
#include <vector>

#include <psapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <d3d11.h>
#include <dxgi.h>

void lafycr_uninstall_size_watch();   // below: the swap chain size watch

namespace fm {
namespace {

std::mutex g_mu;
OverlayState g_state;
std::thread g_thread;
std::atomic<bool> g_quit{false};
LogFn g_log = nullptr;

// ---- VISE overlay draw bridge (vise_luau.h, vise_luau_ui_bridge_v1) -----------------------
// With enable_overlay=true, VISE draws an ImGui overlay INTO the game's frame and hands its
// draw functions to the first loaded plugin that exports vise_luau_set_ui_bridge, then calls
// that plugin's vise_luau_dispatch_ui every rendered frame. Plugins load in name order, so this
// another one is first: it draws the bars that way (they then show up in recordings) and
// passes both calls on, so other plugins (speedometer.asi, vise-luau.asi) keep working.
struct UiBridge {
    uint32_t size;
    void* ctx;
    void* begin_window; void* end_window; void* text; void* button; void* checkbox;
    void* slider_float; void* slider_int; void* separator; void* same_line;
    void* push_color; void* pop_color;
    void(__cdecl* draw_rect)(void*, float, float, float, float, float, float, float, float, float);
    void(__cdecl* draw_text)(void*, float, float, const char*, float, float, float, float);
    void(__cdecl* draw_line)(void*, float, float, float, float, float, float, float, float, float);
    int(__cdecl* draw_image)(void*, const char*, float, float, float, float, float, float, float, float);
    uint32_t(__cdecl* load_font)(void*, const char*, float);
    void* push_font; void* pop_font;
    void(__cdecl* measure_text)(void*, const char*, uint32_t, float*, float*);
    void(__cdecl* draw_text_ex)(void*, float, float, const char*, float, float, float, float, uint32_t);
    uint32_t(__cdecl* create_canvas)(void*, uint32_t, uint32_t);
    int(__cdecl* update_canvas)(void*, uint32_t, const uint8_t*, size_t, uint32_t);
    int(__cdecl* draw_canvas)(void*, uint32_t, float, float, float, float, float, float, float, float);
    void(__cdecl* destroy_canvas)(void*, uint32_t);
};
using SetBridgeFn = int(__cdecl*)(const UiBridge*);
using DispatchFn = int(__cdecl*)(int);

std::atomic<const UiBridge*> g_bridge{nullptr};
std::atomic<unsigned long long> g_bridge_frame_ms{0};   // last frame drawn through the bridge
thread_local int g_depth = 0;                           // re-entry through another forwarding plugin

// Other loaded plugins exporting both bridge functions, in load order (never this one).
int next_plugins(SetBridgeFn* sets, DispatchFn* dispatches, int max)
{
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&next_plugins), &self);
    HMODULE mods[512] = {};
    DWORD needed = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &needed)) return 0;
    int n = 0;
    for (DWORD i = 0; i < needed / sizeof(HMODULE) && i < 512 && n < max; ++i) {
        if (mods[i] == self) continue;
        auto set = reinterpret_cast<SetBridgeFn>(GetProcAddress(mods[i], "vise_luau_set_ui_bridge"));
        auto disp = reinterpret_cast<DispatchFn>(GetProcAddress(mods[i], "vise_luau_dispatch_ui"));
        if (set && disp) { sets[n] = set; dispatches[n] = disp; ++n; }
    }
    return n;
}

BOOL CALLBACK find_game_window(HWND w, LPARAM out)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(w) || GetWindow(w, GW_OWNER)) return TRUE;
    wchar_t cls[64] = {};
    GetClassNameW(w, cls, 64);
    if (!wcscmp(cls, L"LAFYCR_Overlay")) return TRUE;
    RECT r{};
    GetClientRect(w, &r);
    if (r.right - r.left < 320) return TRUE;
    *reinterpret_cast<HWND*>(out) = w;
    return FALSE;
}

// "~segure|@L|Y" -> "segure <- Y" for the plain (GDI) fallback.
std::string flatten_buttons(const std::string& e)
{
    std::string out;
    size_t i = 0;
    while (i <= e.size()) {
        size_t j = e.find('|', i);
        std::string t = e.substr(i, j == std::string::npos ? std::string::npos : j - i);
        if (!t.empty()) {
            if (t[0] == '~') t = t.substr(1);
            else if (t == "@L") t = "<-";
            else if (t == "@R") t = "->";
            else if (t == "@U") t = "^";
            else if (t == "@D") t = "v";
            if (!out.empty()) out += " ";
            out += t;
        }
        if (j == std::string::npos) break;
        i = j + 1;
    }
    return out;
}

std::string mmss(double t)
{
    const int s = std::max(0, (int)t);
    char b[16];
    snprintf(b, sizeof b, "%d:%02d", s / 60, s % 60);
    return b;
}

struct Canvas {
    int w = 0, h = 0;
    HDC dc = nullptr;
    HBITMAP bmp = nullptr, old = nullptr;
    uint32_t* px = nullptr;      // BGRA, premultiplied
    HDC mdc = nullptr;           // text mask
    HBITMAP mbmp = nullptr, mold = nullptr;
    uint32_t* mask = nullptr;

    void resize(int nw, int nh)
    {
        if (nw == w && nh == h) return;
        free();
        w = nw;
        h = nh;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        HDC screen = GetDC(nullptr);
        dc = CreateCompatibleDC(screen);
        bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&px), nullptr, 0);
        old = (HBITMAP)SelectObject(dc, bmp);
        mdc = CreateCompatibleDC(screen);
        mbmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&mask), nullptr, 0);
        mold = (HBITMAP)SelectObject(mdc, mbmp);
        ReleaseDC(nullptr, screen);
    }
    void free()
    {
        if (dc) { SelectObject(dc, old); DeleteObject(bmp); DeleteDC(dc); }
        if (mdc) { SelectObject(mdc, mold); DeleteObject(mbmp); DeleteDC(mdc); }
        dc = mdc = nullptr;
        px = mask = nullptr;
        w = h = 0;
    }
};

// Premultiplied "over" of color (r,g,b) with alpha a (0..1).
inline void blend(uint32_t& d, float r, float g, float b, float a)
{
    if (a <= 0.f) return;
    const float ia = 1.f - a;
    const float db = (float)(d & 0xFF), dg = (float)((d >> 8) & 0xFF), dr = (float)((d >> 16) & 0xFF),
                da = (float)(d >> 24);
    const uint32_t ob = (uint32_t)std::lround(b * a * 255.f + db * ia);
    const uint32_t og = (uint32_t)std::lround(g * a * 255.f + dg * ia);
    const uint32_t orr = (uint32_t)std::lround(r * a * 255.f + dr * ia);
    const uint32_t oa = (uint32_t)std::lround(a * 255.f + da * ia);
    d = ob | og << 8 | orr << 16 | oa << 24;
}

// Plain filled rectangle (r,g,b,a 0..1), clipped to the canvas.
void fill_rect(Canvas& c, float x, float y, float w, float h, float r, float g, float b, float a)
{
    const int x0 = std::max(0, (int)std::lround(x)), y0 = std::max(0, (int)std::lround(y));
    const int x1 = std::min(c.w, (int)std::lround(x + w)), y1 = std::min(c.h, (int)std::lround(y + h));
    for (int yy = y0; yy < y1; ++yy)
        for (int xx = x0; xx < x1; ++xx) blend(c.px[yy * c.w + xx], r, g, b, a);
}

// Text size with a font, measured on a scratch DC.
SIZE text_extent(HFONT font, const std::string& t)
{
    SIZE sz{};
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ of = SelectObject(dc, font);
    GetTextExtentPoint32A(dc, t.c_str(), (int)t.size(), &sz);
    SelectObject(dc, of);
    DeleteDC(dc);
    return sz;
}

// A see-through, click-through window on top of the game (the bars' fallback when VISE does not draw).
HWND make_layer_window(const wchar_t* cls)
{
    return CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, cls, L"",
                           WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
}

void present(HWND wnd, Canvas& c, int x, int y)
{
    POINT dst{x, y}, src{0, 0};
    SIZE size{c.w, c.h};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    HDC screen = GetDC(nullptr);
    UpdateLayeredWindow(wnd, screen, &dst, &size, c.dc, &src, 0, &bf, ULW_ALPHA);
    ReleaseDC(nullptr, screen);
}

// Anti-aliased capsule (rounded bar) along the segment (ax,ay)-(bx,by), radius rad, faded by k.
void capsule(Canvas& c, float ax, float ay, float bx, float by, float rad, const uint8_t col[4], float k = 1.f)
{
    const float r = col[0] / 255.f, g = col[1] / 255.f, b = col[2] / 255.f, a = col[3] / 255.f * k;
    const int ya = std::max(0, (int)(std::min(ay, by) - rad - 1)), yb = std::min(c.h - 1, (int)(std::max(ay, by) + rad + 1));
    const int xa = std::max(0, (int)(std::min(ax, bx) - rad - 1)), xb = std::min(c.w - 1, (int)(std::max(ax, bx) + rad + 1));
    const float dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
    for (int y = ya; y <= yb; ++y) {
        for (int x = xa; x <= xb; ++x) {
            const float fx = x + 0.5f, fy = y + 0.5f;
            const float t = len2 > 0 ? std::clamp(((fx - ax) * dx + (fy - ay) * dy) / len2, 0.f, 1.f) : 0.f;
            const float d = std::hypot(fx - (ax + t * dx), fy - (ay + t * dy));
            const float cov = std::clamp(rad + 0.5f - d, 0.f, 1.f);
            if (cov > 0) blend(c.px[y * c.w + x], r, g, b, a * cov);
        }
    }
}

// Draws text through a grayscale mask (GDI can't write alpha): soft shadow, then white
// (or the grey `shade`, without the shadow when `shadow` is false).
void text(Canvas& c, HFONT font, const std::string& s, int x, int y, int align, float fade = 1.f, float shade = 1.f,
          bool shadow = true)
{
    memset(c.mask, 0, (size_t)c.w * c.h * 4);
    HGDIOBJ of = SelectObject(c.mdc, font);
    SetBkMode(c.mdc, TRANSPARENT);
    SetTextColor(c.mdc, RGB(255, 255, 255));
    SIZE sz{};
    GetTextExtentPoint32A(c.mdc, s.c_str(), (int)s.size(), &sz);
    const int tw = (int)sz.cx, th = (int)sz.cy;
    const int tx = align == 1 ? x - tw : align == 2 ? x - tw / 2 : x;
    const int ty = y - th / 2;
    TextOutA(c.mdc, tx, ty, s.c_str(), (int)s.size());
    SelectObject(c.mdc, of);
    const int sh = std::max(1, th / 14);   // shadow offset
    for (int pass = shadow ? 0 : 1; pass < 2; ++pass) {
        const int ox = pass == 0 ? sh : 0, oy = pass == 0 ? sh : 0;
        const float v = pass == 0 ? 0.f : shade, k = (pass == 0 ? 0.6f : 1.f) * fade;
        for (int yy = std::max(0, ty); yy < std::min(c.h, ty + th); ++yy) {
            const int dy = yy + oy;
            if (dy < 0 || dy >= c.h) continue;
            for (int xx = std::max(0, tx); xx < std::min(c.w, tx + tw); ++xx) {
                const int dx = xx + ox;
                if (dx < 0 || dx >= c.w) continue;
                const uint32_t m = c.mask[yy * c.w + xx];
                const uint32_t cov = std::max({m & 0xFF, (m >> 8) & 0xFF, (m >> 16) & 0xFF});
                if (cov) blend(c.px[dy * c.w + dx], v, v, v, k * cov / 255.f);
            }
        }
    }
}

LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(h, m, w, l);
}

void run()
{
    // Pixel-exact positions regardless of the process DPI mode.
    using SetCtxFn = DPI_AWARENESS_CONTEXT(WINAPI*)(DPI_AWARENESS_CONTEXT);
    if (auto f = reinterpret_cast<SetCtxFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext")))
        f(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    WNDCLASSW wc{};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"LAFYCR_Overlay";
    RegisterClassW(&wc);
    HWND wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
                               wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance, nullptr);
    if (!wnd) {
        if (g_log) g_log("bar: could not create the overlay window (%lu)", GetLastError());
        return;
    }
    if (g_log) g_log("bar: overlay ready");
    // Two more windows: the controls box (bottom-left, while the wheel or a speaker menu is open) and the
    // "Source:" note above the song bar after a source change.
    HWND pnl = make_layer_window(wc.lpszClassName), srcw = make_layer_window(wc.lpszClassName);
    HWND npw = make_layer_window(wc.lpszClassName);   // "Now playing" card
    Canvas pcanvas, scanvas, ncanvas;
    HFONT pfont = nullptr, tfont = nullptr;
    int pfont_px = 0;
    bool pvis = false, svis = false, nvis = false;
    std::string pkey, skey, nkey;

    Canvas canvas;
    HFONT font = nullptr;
    int font_px = 0;
    HWND game = nullptr;
    bool visible = false;
    std::string last_key;

    while (!g_quit) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        Sleep(16);

        OverlayState s;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            s = g_state;
        }
        for (auto& row : s.controls) row.second = flatten_buttons(row.second);
        if (!game || !IsWindow(game)) {
            game = nullptr;
            EnumWindows(find_game_window, reinterpret_cast<LPARAM>(&game));
        }
        DWORD fg_pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &fg_pid);
        RECT rc{};
        POINT org{0, 0};
        const bool have = game && GetClientRect(game, &rc) && ClientToScreen(game, &org) && rc.right > 0 && rc.bottom > 0;
        // Volume bar: fully visible for vol_hold_s after a change, then fades out over 0.5 s.
        float vol_k = 0.f;
        if (s.vol_ms) {
            const float age = (GetTickCount64() - s.vol_ms) / 1000.f;
            vol_k = age < s.vol_hold_s ? 1.f : std::max(0.f, 1.f - (age - s.vol_hold_s) / 0.5f);
        }
        const bool song = s.show && s.len_s > 0;
        // Drawn in-game instead. Once VISE's overlay has drawn, this window stays off for the session:
        // a pause in its frames means the game itself stopped drawing (a hitch, a freeze), and drawing
        // here then put a second copy over the frozen picture.
        const bool bridged = g_bridge_frame_ms.load() != 0;
        const bool ingame = !bridged && have && !IsIconic(game) && fg_pid == GetCurrentProcessId();
        const bool show = ingame && (song || vol_k > 0);

        // Font for the controls box and the source note, sized to the window.
        if (have) {
            const int cpx = std::max(12, (int)std::lround(rc.bottom * 0.0200f));
            if (cpx != pfont_px) {
                if (pfont) DeleteObject(pfont);
                pfont = CreateFontW(-cpx, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                                    ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Bahnschrift SemiBold Condensed");
                if (tfont) DeleteObject(tfont);
                tfont = CreateFontW(-(int)std::lround(cpx * 1.35f), 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                                    CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Bahnschrift SemiBold Condensed");
                pfont_px = cpx;
                pkey.clear();
                skey.clear();
                nkey.clear();
            }
        }
        // "Now playing" card: np_hold_s, then a 0.5 s fade.
        float np_k = 0.f;
        if (s.np_ms && !s.np_title.empty()) {
            const float age = (GetTickCount64() - s.np_ms) / 1000.f;
            np_k = age < s.np_hold_s ? 1.f : std::max(0.f, 1.f - (age - s.np_hold_s) / 0.5f);
        }
        if (!(ingame && npw && np_k > 0 && pfont && tfont)) {
            if (nvis) { ShowWindow(npw, SW_HIDE); nvis = false; nkey.clear(); }
        } else {
            const std::string label = "NOW PLAYING";
            const SIZE ls = text_extent(pfont, label), ts = text_extent(tfont, s.np_title);
            const SIZE as = s.np_artist.empty() ? SIZE{0, 0} : text_extent(pfont, s.np_artist);
            const float pad = ls.cy * 0.75f;
            const int w = std::max((int)std::ceil(std::max({ls.cx, ts.cx, as.cx}) + pad * 2), (int)(rc.right * 0.157f));
            const int h = (int)std::ceil(pad * 2 + ls.cy + ts.cy * 1.05f + (as.cy ? as.cy * 1.05f : 0.f));
            const int x = org.x + (int)(rc.right * s.np_x), y = org.y + (int)(rc.bottom * s.np_y) - h;
            const int k = (int)(np_k * 32);
            const std::string key = s.np_title + "|" + s.np_artist + "|" + std::to_string(x) + "," + std::to_string(y) + "|" +
                                    std::to_string(k) + "|" + std::to_string(*reinterpret_cast<const uint32_t*>(s.fill));
            if (key != nkey) {
                nkey = key;
                ncanvas.resize(w, h);
                memset(ncanvas.px, 0, (size_t)w * h * 4);
                const float fr = s.fill[0] / 255.f, fg = s.fill[1] / 255.f, fb = s.fill[2] / 255.f;
                fill_rect(ncanvas, 0, 0, (float)w, (float)h, 0.02f, 0.02f, 0.03f, 0.62f * np_k);
                fill_rect(ncanvas, 0, 0, std::max(2.f, ls.cy * 0.18f), (float)h, fr, fg, fb, 0.95f * np_k);   // accent edge
                float ty = pad;
                text(ncanvas, pfont, label, (int)pad, (int)(ty + ls.cy / 2.f), 0, np_k, 0.7f);
                ty += ls.cy;
                text(ncanvas, tfont, s.np_title, (int)pad, (int)(ty + ts.cy / 2.f), 0, np_k);
                ty += ts.cy * 1.05f;
                if (as.cy) text(ncanvas, pfont, s.np_artist, (int)pad, (int)(ty + as.cy / 2.f), 0, np_k, 0.85f);
                present(npw, ncanvas, x, y);
            }
            if (!nvis) {
                SetWindowPos(npw, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                nvis = true;
            }
        }
        // Controls box.
        const bool ctl = ingame && pnl && pfont && s.wheel_open && !s.controls.empty();
        if (!ctl) {
            if (pvis) { ShowWindow(pnl, SW_HIDE); pvis = false; pkey.clear(); }
        } else {
            float aw = 0, bw2 = 0, lh = 0;
            for (auto& [act, btn] : s.controls) {
                const SIZE a = text_extent(pfont, act), b = text_extent(pfont, btn);
                aw = std::max(aw, (float)a.cx); bw2 = std::max(bw2, (float)b.cx);
                lh = std::max({lh, (float)a.cy, (float)b.cy});
            }
            const SIZE ts = text_extent(pfont, s.controls_title);
            const float pad = lh * 0.75f, gap = lh * 1.6f, row = lh * 1.35f;
            const int w = (int)std::ceil(std::max(aw + gap + bw2, (float)ts.cx) + pad * 2);
            const int h = (int)std::ceil(pad * 2 + ts.cy + lh * 0.55f + row * (float)s.controls.size() - (row - lh));
            const int x = org.x + (int)(rc.right * 0.025f), y = org.y + (int)(rc.bottom * 0.955f) - h;
            std::string key = s.controls_title + "|" + std::to_string(x) + "," + std::to_string(y);
            for (auto& [act, btn] : s.controls) key += "|" + act + "=" + btn;
            key += "|" + std::to_string(*reinterpret_cast<const uint32_t*>(s.fill));
            if (key != pkey) {
                pkey = key;
                pcanvas.resize(w, h);
                memset(pcanvas.px, 0, (size_t)w * h * 4);
                const float fr = s.fill[0] / 255.f, fg = s.fill[1] / 255.f, fb = s.fill[2] / 255.f;
                fill_rect(pcanvas, 0, 0, (float)w, (float)h, 0.02f, 0.02f, 0.03f, 0.62f);
                fill_rect(pcanvas, 0, 0, std::max(2.f, lh * 0.18f), (float)h, fr, fg, fb, 0.95f);   // accent edge
                text(pcanvas, pfont, s.controls_title, (int)pad, (int)(pad + ts.cy / 2.f), 0);
                float ry = pad + ts.cy + lh * 0.55f;
                fill_rect(pcanvas, pad, ry - lh * 0.32f, w - pad * 2, std::max(1.f, lh * 0.06f), 1, 1, 1, 0.18f);
                for (auto& [act, btn] : s.controls) {
                    text(pcanvas, pfont, act, (int)pad, (int)(ry + lh / 2.f), 0);
                    text(pcanvas, pfont, btn, (int)(w - pad), (int)(ry + lh / 2.f), 1);
                    ry += row;
                }
                present(pnl, pcanvas, x, y);
            }
            if (!pvis) {
                SetWindowPos(pnl, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                pvis = true;
            }
        }

        // "Source: ..." note above the song bar, 2.5 s then a 0.5 s fade.
        float src_k = 0.f;
        if (s.source_ms && !s.source.empty()) {
            const float age = (GetTickCount64() - s.source_ms) / 1000.f;
            src_k = age < 2.5f ? 1.f : std::max(0.f, 1.f - (age - 2.5f) / 0.5f);
        }
        if (!(ingame && srcw && src_k > 0 && pfont)) {
            if (svis) { ShowWindow(srcw, SW_HIDE); svis = false; skey.clear(); }
        } else {
            const std::string& t = s.source;
            const SIZE ts = text_extent(pfont, t);
            const int w = ts.cx + (int)(ts.cy * 1.2f), h = (int)(ts.cy * 1.5f);
            const float bxs = s.x * rc.right, bws = s.w * rc.right, bys = s.y * rc.bottom;
            const int x = org.x + (int)(bxs + bws / 2 - w / 2.f), y = org.y + (int)(bys - ts.cy * 2.6f);
            const int k = (int)(src_k * 32);
            const std::string key = t + "|" + std::to_string(x) + "," + std::to_string(y) + "|" + std::to_string(k);
            if (key != skey) {
                skey = key;
                scanvas.resize(w, h);
                memset(scanvas.px, 0, (size_t)w * h * 4);
                fill_rect(scanvas, 0, 0, (float)w, (float)h, 0, 0, 0, 0.55f * src_k);
                text(scanvas, pfont, t, (int)(ts.cy * 0.6f), h / 2, 0, src_k);
                present(srcw, scanvas, x, y);
            }
            if (!svis) {
                SetWindowPos(srcw, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                svis = true;
            }
        }
        if (!show) {
            if (visible) { ShowWindow(wnd, SW_HIDE); visible = false; last_key.clear(); }
            continue;
        }

        const int sw = rc.right, sh = rc.bottom;
        const float bx = s.x * sw, by = s.y * sh, bw = s.w * sw, bh = std::max(3.f, s.h * sh);
        const int fpx = std::max(12, (int)std::lround(sh * s.text_size));
        if (fpx != font_px) {
            if (font) DeleteObject(font);
            font = CreateFontW(-fpx, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                               ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Bahnschrift SemiBold Condensed");
            font_px = fpx;
        }
        const float vh = std::max(40.f, s.vol_h * sh), vw = std::max(4.f, bh * 1.6f);
        const float vgap = fpx * 0.9f;                       // song bar -> volume bar
        const int pad = fpx * 7;                             // room for the times and the LT / RT prompts
        const int top = fpx;                                 // room above the song bar
        const int ww = (int)std::ceil(bw) + pad * 2;
        const int wh = top + (int)std::ceil(bh + vgap + vh) + fpx * 2;
        const int wx = org.x + (int)std::floor(bx) - pad, wy = org.y + (int)std::floor(by) - top;

        // Redraw only when something visible changed.
        const double pos = song ? std::clamp(s.pos_s, 0.0, s.len_s) : 0.0;
        const int fill_px = song ? (int)std::lround(bw * pos / s.len_s) : 0;
        const int vol_a = (int)(vol_k * 32);
        char key[200];
        snprintf(key, sizeof key, "%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%08x%08x,%d", wx, wy, ww, wh, song, fill_px, (int)pos,
                 (int)s.len_s, s.vol, vol_a, *reinterpret_cast<const uint32_t*>(s.fill),
                 *reinterpret_cast<const uint32_t*>(s.back), (int)s.xbox_names);
        if (key != last_key) {
            last_key = key;
            canvas.resize(ww, wh);
            memset(canvas.px, 0, (size_t)ww * wh * 4);
            const float x0 = (float)pad, cy = top + bh / 2.f, rad = bh / 2.f;
            if (song) {
                capsule(canvas, x0 + rad, cy, x0 + bw - rad, cy, rad, s.back);
                if (fill_px > 0) capsule(canvas, x0 + rad, cy, x0 + std::max((float)fill_px, bh) - rad, cy, rad, s.fill);
                const int gap = std::max(6, fpx / 2);
                const std::string lt = mmss(pos), rt = mmss(s.len_s);
                text(canvas, font, lt, (int)x0 - gap, (int)cy, 1);
                text(canvas, font, rt, (int)(x0 + bw) + gap, (int)cy, 0);
                // Scrub buttons, like the wheel's LB / RB prompts: LT left of the time, RT right of the length.
                static const uint8_t kPill[4] = {238, 238, 238, 242}, kEdge[4] = {0, 0, 0, 115};
                auto pill = [&](float edge, const char* t, bool right) {
                    const SIZE ts = text_extent(font, t);
                    const float th = (float)ts.cy, pw = ts.cx + th * 0.7f, ph = th * 1.05f, r = ph / 2;
                    const float px = right ? edge : edge - pw;
                    capsule(canvas, px + r, cy, px + pw - r, cy, r + 1.5f, kEdge);
                    capsule(canvas, px + r, cy, px + pw - r, cy, r, kPill);
                    text(canvas, font, t, (int)(px + pw / 2), (int)cy, 2, 1.f, 0.08f, false);
                };
                pill(x0 - gap - text_extent(font, lt).cx - gap, s.xbox_names ? "LT" : "L2", false);
                pill(x0 + bw + gap + text_extent(font, rt).cx + gap, s.xbox_names ? "RT" : "R2", true);
            }
            if (vol_a > 0) {
                const float k = vol_a / 32.f, vr = vw / 2.f;
                const float vx = x0 + bw / 2.f, vtop = top + bh + vgap, vbot = vtop + vh;
                capsule(canvas, vx, vtop + vr, vx, vbot - vr, vr, s.back, k);
                const float fh = vh * std::clamp(s.vol, 0, 100) / 100.f;
                if (fh > 0) capsule(canvas, vx, vbot - std::max(fh, vw) + vr, vx, vbot - vr, vr, s.fill, k);
                text(canvas, font, std::to_string(s.vol), (int)vx, (int)(vbot + fpx * 0.9f), 2, k);
            }

            POINT dst{wx, wy}, src{0, 0};
            SIZE size{ww, wh};
            BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
            HDC screen = GetDC(nullptr);
            UpdateLayeredWindow(wnd, screen, &dst, &size, canvas.dc, &src, 0, &bf, ULW_ALPHA);
            ReleaseDC(nullptr, screen);
        }
        if (!visible) {
            SetWindowPos(wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            visible = true;
        }
    }
    canvas.free();
    pcanvas.free();
    scanvas.free();
    if (font) DeleteObject(font);
    if (pfont) DeleteObject(pfont);
    if (tfont) DeleteObject(tfont);
    if (pnl) DestroyWindow(pnl);
    if (srcw) DestroyWindow(srcw);
    DestroyWindow(wnd);
}

} // namespace

void* overlay_game_window()
{
    HWND g = nullptr;
    EnumWindows(find_game_window, reinterpret_cast<LPARAM>(&g));
    return g;
}

void overlay_start(LogFn log)
{
    if (g_thread.joinable()) return;
    g_log = log;
    g_quit = false;
    g_thread = std::thread(run);
}

void overlay_stop()
{
    g_quit = true;
    if (g_thread.joinable()) g_thread.join();
    lafycr_uninstall_size_watch();
}

void overlay_update(const OverlayState& s)
{
    std::lock_guard<std::mutex> lk(g_mu);
    g_state = s;
}

} // namespace fm

// ---- drawing through the VISE overlay (render thread) -------------------------------------
namespace {

std::string mmss2(double t)
{
    const int v = std::max(0, (int)t);
    char b[16];
    snprintf(b, sizeof b, "%d:%02d", v / 60, v % 60);
    return b;
}

HWND g_bridge_game = nullptr;
uint32_t g_font_times = 0, g_font_ctl = 0, g_font_np = 0;   // 0 = the overlay's default font
int g_font_times_px = 0, g_font_ctl_px = 0, g_font_np_px = 0;

// ---- the size VISE's overlay draws at ----------------------------------------------------------
// VISE's overlay draws on the game's swap chain, in its pixels. That isn't always the window's size:
// a runner can present a bigger (or smaller) picture scaled into the window (Nerr follows its own
// output setting), and VISE doesn't tell plugins the size. So, like VISE, we put a hook in the shared
// IDXGISwapChain function table (slot 8, Present) in front of VISE's own: it reads the size of the
// swap chain that is presenting to the game window and hands straight on. Nothing is drawn there.
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
std::atomic<PresentFn> g_prev_present{nullptr};
void** g_sc_vtable = nullptr;
std::atomic<uint32_t> g_sc_w{0}, g_sc_h{0};
std::atomic<unsigned long long> g_sc_ms{0};
std::atomic<HWND> g_sc_game{nullptr};

HRESULT STDMETHODCALLTYPE size_present(IDXGISwapChain* sc, UINT sync, UINT flags)
{
    __try {
        DXGI_SWAP_CHAIN_DESC d{};
        const HWND game = g_sc_game.load();
        if (sc && game && SUCCEEDED(sc->GetDesc(&d)) &&
            (d.OutputWindow == game || GetAncestor(d.OutputWindow, GA_ROOT) == game) &&
            d.BufferDesc.Width >= 320 && d.BufferDesc.Height >= 200) {
            g_sc_w = d.BufferDesc.Width;
            g_sc_h = d.BufferDesc.Height;
            g_sc_ms = GetTickCount64();
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    const PresentFn prev = g_prev_present.load();
    return prev ? prev(sc, sync, flags) : S_OK;
}

void install_size_watch()
{
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"LafyCustomRadioSizeProbe";
    RegisterClassW(&wc);
    HWND w = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (!w) return;
    DXGI_SWAP_CHAIN_DESC d{};
    d.BufferCount = 2;
    d.BufferDesc.Width = 64;
    d.BufferDesc.Height = 64;
    d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.OutputWindow = w;
    d.SampleDesc.Count = 1;
    d.Windowed = TRUE;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    HRESULT hr = E_FAIL;
    for (D3D_DRIVER_TYPE t : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        hr = D3D11CreateDeviceAndSwapChain(nullptr, t, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &d, &sc, &dev, nullptr, &ctx);
        if (SUCCEEDED(hr)) break;
    }
    if (SUCCEEDED(hr) && sc) {
        void** vt = *reinterpret_cast<void***>(sc);
        DWORD old = 0;
        if (VirtualProtect(&vt[8], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) {
            g_prev_present = reinterpret_cast<PresentFn>(vt[8]);
            InterlockedExchangePointer(&vt[8], reinterpret_cast<void*>(&size_present));
            VirtualProtect(&vt[8], sizeof(void*), old, &old);
            g_sc_vtable = vt;
            if (fm::g_log) fm::g_log("bar: watching the swap chain's size (VISE's overlay draws in it)");
        }
    } else if (fm::g_log) {
        fm::g_log("bar: couldn't watch the swap chain's size (0x%08X); the bars follow the window", (unsigned)hr);
    }
    if (sc) sc->Release();
    if (ctx) ctx->Release();
    if (dev) dev->Release();
    DestroyWindow(w);
}

// Loads a Segoe UI font (Windows' copy first, then the one shipped in scripts/lafy). Every load makes VISE
// rebuild its font atlas, so only a few are loaded, once each, and never again at runtime.
uint32_t load_ui_font(const fm::UiBridge* b, int px, bool bold)
{
    if (b->size < offsetof(fm::UiBridge, draw_text_ex) + sizeof(void*) || !b->load_font || !b->draw_text_ex) return 0;
    const char* win = bold ? "C:\\Windows\\Fonts\\segoeuib.ttf" : "C:\\Windows\\Fonts\\seguisb.ttf";
    const char* rel = bold ? "lafy/segoeuib.ttf" : "lafy/seguisb.ttf";
    if (GetFileAttributesA(win) != INVALID_FILE_ATTRIBUTES)
        if (const uint32_t id = b->load_font(b->ctx, win, (float)px)) return id;
    return b->load_font(b->ctx, rel, (float)px);
}

// ---- the song's cover picture (cover.img, written by the Spotify / media code) --------------------
constexpr int kCover = 256;
uint32_t g_cover_canvas = 0;
bool g_cover_ok = false;
unsigned long long g_cover_stamp = 0, g_cover_checked = 0;

std::wstring cover_path()
{
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&cover_path), &self);
    wchar_t buf[MAX_PATH * 2] = {};
    GetModuleFileNameW(self, buf, (DWORD)std::size(buf));
    std::wstring p = buf;
    const size_t k = p.find_last_of(L"\\/");
    return k == std::wstring::npos ? L"" : p.substr(0, k) + L"\\lafy-custom-radio\\cover.img";
}

// Decodes the picture, crops it to a centred square, scales it to 256x256 and cuts it into a circle.
bool load_cover_rgba(const std::wstring& path, std::vector<uint8_t>& rgba)
{
    using Microsoft::WRL::ComPtr;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false;
    {
        ComPtr<IWICImagingFactory> f;
        ComPtr<IWICBitmapDecoder> dec;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> conv;
        ComPtr<IWICBitmapClipper> clip;
        ComPtr<IWICBitmapScaler> scaler;
        UINT w = 0, h = 0;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
            SUCCEEDED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
            SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&w, &h)) && w && h &&
            SUCCEEDED(f->CreateFormatConverter(&conv)) &&
            SUCCEEDED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                       WICBitmapPaletteTypeCustom))) {
            const UINT side = std::min(w, h);
            WICRect r{(INT)((w - side) / 2), (INT)((h - side) / 2), (INT)side, (INT)side};
            IWICBitmapSource* src = conv.Get();
            if (SUCCEEDED(f->CreateBitmapClipper(&clip)) && SUCCEEDED(clip->Initialize(conv.Get(), &r))) src = clip.Get();
            if (SUCCEEDED(f->CreateBitmapScaler(&scaler)) &&
                SUCCEEDED(scaler->Initialize(src, kCover, kCover, WICBitmapInterpolationModeHighQualityCubic))) {
                rgba.assign((size_t)kCover * kCover * 4, 0);
                if (SUCCEEDED(scaler->CopyPixels(nullptr, kCover * 4, (UINT)rgba.size(), rgba.data()))) {
                    const float c = kCover / 2.f;
                    for (int y = 0; y < kCover; ++y)
                        for (int x = 0; x < kCover; ++x) {
                            const float d = std::hypot(x + 0.5f - c, y + 0.5f - c);
                            const float a = std::clamp(c - d, 0.f, 1.f);   // 1 px soft edge
                            uint8_t& al = rgba[((size_t)y * kCover + x) * 4 + 3];
                            al = (uint8_t)std::lround(al * a);
                        }
                    ok = true;
                }
            }
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return ok;
}

// Checks (a few times a second) whether cover.img is new, and uploads it to a canvas.
void update_cover(const fm::UiBridge* b)
{
    const bool can = b->size >= offsetof(fm::UiBridge, destroy_canvas) + sizeof(void*) && b->create_canvas && b->update_canvas &&
                     b->draw_canvas;
    if (!can) return;
    const unsigned long long now = GetTickCount64();
    if (now - g_cover_checked < 400) return;
    g_cover_checked = now;
    static std::wstring path = cover_path();
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d)) {
        g_cover_ok = false;
        g_cover_stamp = 0;
        return;
    }
    const unsigned long long stamp = ((unsigned long long)d.ftLastWriteTime.dwHighDateTime << 32) | d.ftLastWriteTime.dwLowDateTime;
    if (stamp == g_cover_stamp) return;
    std::vector<uint8_t> rgba;
    if (!load_cover_rgba(path, rgba)) return;   // still being written: try again
    if (!g_cover_canvas) g_cover_canvas = b->create_canvas(b->ctx, kCover, kCover);
    if (!g_cover_canvas) return;
    b->update_canvas(b->ctx, g_cover_canvas, rgba.data(), rgba.size(), kCover * 4);
    g_cover_stamp = stamp;
    g_cover_ok = true;
    if (fm::g_log) fm::g_log("bar: cover picture loaded");
}

void bridge_draw(const fm::UiBridge* b)
{
    fm::OverlayState s;
    {
        std::lock_guard<std::mutex> lk(fm::g_mu);
        s = fm::g_state;
    }
    if (!b->draw_rect) return;
    {
        static bool said = false;
        if (!said) { said = true; if (fm::g_log) fm::g_log("bar: VISE overlay is drawing the Lafy boxes (bridge size %u)", b->size); }
        static bool said_wheel = false;
        if (s.wheel_open && !said_wheel) { said_wheel = true; if (fm::g_log) fm::g_log("bar: wheel open, %d control rows", (int)s.controls.size()); }
    }
    if (!g_bridge_game || !IsWindow(g_bridge_game)) {
        g_bridge_game = nullptr;
        EnumWindows(fm::find_game_window, reinterpret_cast<LPARAM>(&g_bridge_game));
    }
    RECT rc{};
    if (!g_bridge_game || !GetClientRect(g_bridge_game, &rc) || rc.right <= 0 || rc.bottom <= 0) return;
    fm::g_bridge_frame_ms = GetTickCount64();

    float vol_k = 0.f;
    if (s.vol_ms) {
        const float age = (GetTickCount64() - s.vol_ms) / 1000.f;
        vol_k = age < s.vol_hold_s ? 1.f : std::max(0.f, 1.f - (age - s.vol_hold_s) / 0.5f);
    }
    const bool song = s.show && s.len_s > 0;
    float src_k = 0.f;
    if (s.source_ms && !s.source.empty()) {
        const float age = (GetTickCount64() - s.source_ms) / 1000.f;
        src_k = age < 2.5f ? 1.f : std::max(0.f, 1.f - (age - 2.5f) / 0.5f);
    }
    const bool ctl = s.wheel_open && !s.controls.empty();
    float np_k = 0.f;
    if (s.np_ms && !s.np_title.empty()) {
        const float age = (GetTickCount64() - s.np_ms) / 1000.f;
        np_k = age < s.np_hold_s ? 1.f : std::max(0.f, 1.f - (age - s.np_hold_s) / 0.5f);
    }
    if (!song && vol_k <= 0 && src_k <= 0 && !ctl && np_k <= 0) return;

    // VISE's overlay draws in the swap chain's pixels (see install_size_watch); the window when unknown.
    g_sc_game = g_bridge_game;
    float sw = (float)rc.right, sh = (float)rc.bottom;
    if (GetTickCount64() - g_sc_ms.load() < 3000 && g_sc_w.load() && g_sc_h.load()) {
        sw = (float)g_sc_w.load();
        sh = (float)g_sc_h.load();
    }
    {
        static float said_w = 0, said_h = 0;
        if (sw != said_w || sh != said_h) {
            said_w = sw;
            said_h = sh;
            if (fm::g_log)
                fm::g_log("bar: VISE overlay draws at %.0fx%.0f (game window %ldx%ld)", sw, sh, rc.right, rc.bottom);
        }
    }
    // With a song on the wheel the Lafy centre block is drawn: cover, title, artist, and the song bar under them.
    const float cD = 0.17f * sh, cTop = 0.345f * sh;
    float bx = s.x * sw, by = s.y * sh, bw = s.w * sw;
    const float bh = std::max(3.f, s.h * sh);
    if (song) { bw = 0.20f * sw; bx = (sw - bw) / 2; by = cTop + cD + 0.105f * sh; }
    const float fr = s.fill[0] / 255.f, fg = s.fill[1] / 255.f, fb = s.fill[2] / 255.f, fa = s.fill[3] / 255.f;
    const float br = s.back[0] / 255.f, bg = s.back[1] / 255.f, bb = s.back[2] / 255.f, ba = s.back[3] / 255.f;
    const bool can_measure = b->size >= offsetof(fm::UiBridge, measure_text) + sizeof(void*) && b->measure_text;
    const bool has_ex = b->size >= offsetof(fm::UiBridge, draw_text_ex) + sizeof(void*) && b->draw_text_ex;
    // Fonts: three, loaded together the first time (sized to the window) and kept. After a load the atlas
    // is rebuilt, so the new fonts are not used for a few frames (the default font draws meanwhile).
    static int warm = 0;
    const int times_px = std::max(12, (int)std::lround(sh * s.text_size));
    const int ctl_px = std::max(12, (int)std::lround(sh * 0.0200f));
    const int np_px = std::max(14, (int)std::lround(ctl_px * 1.35f));
    if (g_font_ctl_px == 0 || std::abs(ctl_px - g_font_ctl_px) > std::max(2, g_font_ctl_px / 6)) {
        g_font_ctl_px = ctl_px;
        g_font_times_px = times_px;
        g_font_np_px = np_px;
        g_font_ctl = load_ui_font(b, ctl_px, false);
        g_font_times = times_px == ctl_px ? g_font_ctl : load_ui_font(b, times_px, false);
        g_font_np = load_ui_font(b, np_px, true);
        warm = 4;
    }
    const bool fonts_ok = warm == 0;
    if (warm > 0) --warm;
    uint32_t font = fonts_ok ? g_font_times : 0;
    const uint32_t F_CTL = fonts_ok ? g_font_ctl : 0, F_NP = fonts_ok ? (g_font_np ? g_font_np : g_font_ctl) : 0, F_TIMES = font;
    auto text_size = [&](const std::string& t, float& w, float& h) {
        w = 8.f * (float)t.size();
        h = 16.f;
        if (can_measure) b->measure_text(b->ctx, t.c_str(), font, &w, &h);
    };
    auto put_text = [&](float x, float y, const std::string& t, float r, float g, float bl, float a) {
        if (has_ex && font) b->draw_text_ex(b->ctx, x, y, t.c_str(), r, g, bl, a, font);
        else if (b->draw_text) b->draw_text(b->ctx, x, y, t.c_str(), r, g, bl, a);
    };
    auto shadow_text = [&](float x, float y, const std::string& t, float a) {
        put_text(x + 2, y + 2, t, 0, 0, 0, 0.6f * a);
        put_text(x, y, t, 1, 1, 1, a);
    };

    if (song) {
        update_cover(b);
        const bool has_img = b->size >= offsetof(fm::UiBridge, draw_image) + sizeof(void*) && b->draw_image;
        const float cx = sw / 2;
        // soft dark disc behind, then the cover (or the logo while there is none), then the logo badge
        b->draw_rect(b->ctx, cx - cD / 2 - 4, cTop - 4, cD + 8, cD + 8, 0, 0, 0, 0.35f, cD / 2 + 4);
        if (g_cover_ok && b->draw_canvas) b->draw_canvas(b->ctx, g_cover_canvas, cx - cD / 2, cTop, cD, cD, 1, 1, 1, 1);
        else if (has_img) b->draw_image(b->ctx, "lafy/logo.png", cx - cD / 2, cTop, cD, cD, 1, 1, 1, 1);
        if (has_img) {
            const float bs = cD * 0.30f;
            const float bx2 = cx + cD / 2 - bs * 1.05f, by2 = cTop + cD - bs * 1.05f;
            b->draw_rect(b->ctx, bx2 - 3, by2 - 3, bs + 6, bs + 6, 0.05f, 0.05f, 0.08f, 0.95f, bs / 2 + 3);
            b->draw_image(b->ctx, "lafy/logo.png", bx2, by2, bs, bs, 1, 1, 1, 1);
        }
        auto centred = [&](uint32_t f, std::string t, float y, float r, float g, float bl, bool shadow) {
            font = f;
            float tw, th;
            text_size(t, tw, th);
            const float maxw = 0.34f * sw;
            if (tw > maxw) {
                std::string cut = t;
                while (tw > maxw && cut.size() > 4) {
                    cut.resize(cut.size() - 1);
                    while (!cut.empty() && ((unsigned char)cut.back() & 0xC0) == 0x80) cut.pop_back();
                    text_size(cut + "...", tw, th);
                }
                t = cut + "...";
            }
            if (shadow) put_text(cx - tw / 2 + 2, y + 2, t, 0, 0, 0, 0.6f);
            put_text(cx - tw / 2, y, t, r, g, bl, 1.f);
            return th;
        };
        const std::string title = s.cur_title.empty() ? std::string("Lafy Music") : s.cur_title;
        const float tt = centred(F_NP, title, cTop + cD + 0.012f * sh, 1, 1, 1, true);
        if (!s.cur_artist.empty()) centred(F_CTL, s.cur_artist, cTop + cD + 0.012f * sh + tt * 1.08f, 0.72f, 0.74f, 0.80f, true);
        font = F_TIMES;
    }
    if (song) {
        const double pos = std::clamp(s.pos_s, 0.0, s.len_s);
        const float fill = (float)(bw * pos / s.len_s);
        b->draw_rect(b->ctx, bx, by, bw, bh, br, bg, bb, ba, bh / 2);
        if (fill > 0) b->draw_rect(b->ctx, bx, by, std::max(fill, bh), bh, fr, fg, fb, fa, bh / 2);
        const std::string l = mmss2(pos), r = mmss2(s.len_s);
        float lw, lh, rw, rh;
        text_size(l, lw, lh);
        text_size(r, rw, rh);
        const float gap = std::max(8.f, lh * 0.5f), cy = by + bh / 2;
        shadow_text(bx - gap - lw, cy - lh / 2, l, 1.f);
        shadow_text(bx + bw + gap, cy - rh / 2, r, 1.f);
        // Scrub buttons, styled like the wheel's LB / RB prompts: LT left of the time, RT right of the length.
        auto pill = [&](float x_left, float x_right, const char* t, bool right) {
            float tw, th;
            text_size(t, tw, th);
            const float pw = tw + th * 0.7f, ph = th * 1.05f;
            const float px = right ? x_left : x_right - pw, py = cy - ph / 2;
            b->draw_rect(b->ctx, px - 1.5f, py - 1.5f, pw + 3, ph + 3, 0, 0, 0, 0.45f, ph / 2 + 1.5f);
            b->draw_rect(b->ctx, px, py, pw, ph, 0.93f, 0.93f, 0.93f, 0.95f, ph / 2);
            if (b->draw_text) b->draw_text(b->ctx, px + (pw - tw) / 2, py + (ph - th) / 2, t, 0.08f, 0.08f, 0.08f, 1);
        };
        pill(0, bx - gap - lw - gap, s.xbox_names ? "LT" : "L2", false);
        pill(bx + bw + gap + rw + gap, 0, s.xbox_names ? "RT" : "R2", true);
    }
    float ctl_x = 0, ctl_y = 0, ctl_w = 0;
    bool ctl_drawn = false;
    // ---- shared helpers for the Lafy-style boxes ----
    const bool has_line = b->size >= offsetof(fm::UiBridge, draw_line) + sizeof(void*) && b->draw_line;
    const bool has_img = b->size >= offsetof(fm::UiBridge, draw_image) + sizeof(void*) && b->draw_image;
    struct Tok { std::string t; bool hint; };
    auto parse = [](const std::string& e) {
        std::vector<Tok> v;
        size_t i = 0;
        while (i <= e.size()) {
            size_t j = e.find('|', i);
            std::string t = e.substr(i, j == std::string::npos ? std::string::npos : j - i);
            if (!t.empty()) {
                if (t[0] == '~') v.push_back({t.substr(1), true});
                else v.push_back({t, false});
            }
            if (j == std::string::npos) break;
            i = j + 1;
        }
        return v;
    };
    // Size of one button pill / hint. Arrows are drawn as lines, so they need no glyph.
    auto tok_w = [&](const Tok& k, float lh_, float ph_) {
        float tw, th;
        if (k.hint) { text_size(k.t, tw, th); return tw; }
        if (k.t.size() == 2 && k.t[0] == '@') return ph_ * 1.25f;
        text_size(k.t, tw, th);
        return std::max(ph_ * 1.25f, tw + lh_ * 0.9f);
    };
    auto draw_tok = [&](float x, float cy, const Tok& k, float lh_, float ph_, float a) {
        float tw, th;
        text_size(k.t, tw, th);
        if (k.hint) {
            put_text(x, cy - th / 2, k.t, 0.62f, 0.64f, 0.70f, a);
            return tw;
        }
        const float pw = tok_w(k, lh_, ph_);
        b->draw_rect(b->ctx, x, cy - ph_ / 2, pw, ph_, 0.16f, 0.17f, 0.22f, 0.95f * a, ph_ * 0.3f);
        b->draw_rect(b->ctx, x, cy - ph_ / 2, pw, std::max(1.f, ph_ * 0.04f), 1, 1, 1, 0.10f * a, 0);
        if (k.t.size() == 2 && k.t[0] == '@') {
            if (has_line) {
                const float mx = x + pw / 2, ar = ph_ * 0.24f, hd = ph_ * 0.17f, th2 = std::max(1.6f, ph_ * 0.075f);
                const char d = k.t[1];
                const float dx = d == 'L' ? -1.f : d == 'R' ? 1.f : 0.f, dy = d == 'U' ? -1.f : d == 'D' ? 1.f : 0.f;
                const float tipx = mx + dx * ar, tipy = cy + dy * ar, tailx = mx - dx * ar, taily = cy - dy * ar;
                b->draw_line(b->ctx, tailx, taily, tipx, tipy, 1, 1, 1, a, th2);
                const float px = -dy, py = dx;   // perpendicular
                b->draw_line(b->ctx, tipx, tipy, tipx - dx * hd + px * hd, tipy - dy * hd + py * hd, 1, 1, 1, a, th2);
                b->draw_line(b->ctx, tipx, tipy, tipx - dx * hd - px * hd, tipy - dy * hd - py * hd, 1, 1, 1, a, th2);
            }
        } else {
            put_text(x + (pw - tw) / 2, cy - th / 2, k.t, 1, 1, 1, a);
        }
        return pw;
    };
    auto panel_bg = [&](float x, float y, float w, float h, float rad, float a) {
        b->draw_rect(b->ctx, x - 1.5f, y - 1.5f, w + 3, h + 3, 1, 1, 1, 0.07f * a, rad + 1.5f);
        b->draw_rect(b->ctx, x, y, w, h, 0.045f, 0.05f, 0.075f, 0.86f * a, rad);
    };
    auto header = [&](float x, float y, float w, float lh_, const std::string& title, bool branded, float a) {
        // logo + title (+ "controles"), then a thin accent line; returns the y below the line.
        const float logo = lh_ * 1.55f;
        float tx = x;
        if (branded && has_img) {
            b->draw_image(b->ctx, "lafy/logo.png", x, y, logo, logo, 1, 1, 1, a);
            tx = x + logo + lh_ * 0.45f;
        }
        float tw, th;
        font = F_NP;
        text_size(title, tw, th);
        put_text(tx, y + (logo - th) / 2, title, 1, 1, 1, a);
        if (branded) {
            font = F_CTL;
            float sw2, sh2;
            text_size("controles", sw2, sh2);
            put_text(tx + tw + lh_ * 0.5f, y + (logo - th) / 2 + (th - sh2) * 0.8f, "controles", 0.62f, 0.64f, 0.70f, a);
        }
        const float ly = y + logo + lh_ * 0.45f;
        b->draw_rect(b->ctx, x, ly, w, std::max(1.5f, lh_ * 0.09f), fr, fg, fb, 0.55f * a, 0);
        return ly + lh_ * 0.5f;
    };

    if (ctl) {
        font = F_CTL;
        float tw, th;
        text_size("Mg", tw, th);
        const float lh = th, ph = lh * 1.3f, pad = lh * 1.0f, row = ph * 1.3f, gap = lh * 1.8f, pgap = lh * 0.35f;
        const float logo = lh * 1.55f;
        float aw = 0, rw = 0;
        std::vector<std::vector<Tok>> rows;
        for (auto& [act, btn] : s.controls) {
            text_size(act, tw, th);
            aw = std::max(aw, tw);
            rows.push_back(parse(btn));
            float t = 0;
            for (size_t i = 0; i < rows.back().size(); ++i) t += tok_w(rows.back()[i], lh, ph) + (i ? pgap : 0);
            rw = std::max(rw, t);
        }
        font = F_NP;
        text_size(s.controls_title, tw, th);
        font = F_CTL;
        float cw, ch;
        text_size("controles", cw, ch);
        const float head_w = (s.custom_branding ? logo + lh * 0.45f + tw + lh * 0.5f + cw : tw);
        const float w = std::max(aw + gap + rw, head_w) + pad * 2;
        const float h = pad + logo + lh * 0.95f + row * (float)s.controls.size() + pad * 0.55f;
        const float x = sw * 0.025f, y = sh * 0.955f - h;
        ctl_x = x; ctl_y = y; ctl_w = w; ctl_drawn = true;
        panel_bg(x, y, w, h, lh * 0.7f, 1.f);
        float ry = header(x + pad, y + pad, w - pad * 2, lh, s.controls_title, s.custom_branding, 1.f);
        font = F_CTL;
        for (size_t r = 0; r < s.controls.size(); ++r) {
            const float cy = ry + row / 2;
            text_size(s.controls[r].first, tw, th);
            put_text(x + pad, cy - th / 2, s.controls[r].first, 0.93f, 0.94f, 0.97f, 1);
            float total = 0;
            for (size_t i = 0; i < rows[r].size(); ++i) total += tok_w(rows[r][i], lh, ph) + (i ? pgap : 0);
            float px = x + w - pad - total;
            for (size_t i = 0; i < rows[r].size(); ++i) px += draw_tok(px, cy, rows[r][i], lh, ph, 1.f) + pgap;
            ry += row;
        }
        font = F_TIMES;
    }
    if (np_k > 0) {
        // "Now playing" card: small label, the song big, the artist under it; same look as the controls box.
        const std::string label = "NOW PLAYING";
        font = g_font_ctl;
        float lw, lh, aw = 0, ah = 0, tw, th;
        text_size(label, lw, lh);
        if (!s.np_artist.empty()) text_size(s.np_artist, aw, ah);
        font = g_font_np ? g_font_np : g_font_ctl;
        text_size(s.np_title, tw, th);
        const float pad = lh * 0.75f;
        const float w = std::max(std::max({lw, tw, aw}) + pad * 2, sw * 0.157f);
        const float h = pad * 2 + lh + th * 1.05f + (ah > 0 ? ah * 1.05f : 0.f);
        const float x = sw * s.np_x, y = sh * s.np_y - h;
        b->draw_rect(b->ctx, x, y, w, h, 0.02f, 0.02f, 0.03f, 0.62f * np_k, lh * 0.35f);
        b->draw_rect(b->ctx, x, y, lh * 0.18f, h, fr, fg, fb, 0.95f * np_k, lh * 0.09f);   // accent edge
        float ty = y + pad;
        font = g_font_ctl;
        put_text(x + pad, ty, label, fr, fg, fb, np_k);
        ty += lh;
        font = g_font_np ? g_font_np : g_font_ctl;
        shadow_text(x + pad, ty, s.np_title, np_k);
        ty += th * 1.05f;
        font = g_font_ctl;
        if (ah > 0) put_text(x + pad, ty, s.np_artist, 0.85f, 0.85f, 0.85f, np_k);
        font = g_font_times;
    }
    if (src_k > 0) {
        const std::string& t = s.source;
        float w, h;
        text_size(t, w, h);
        const float px = bx + bw / 2 - w / 2 - h * 0.6f, py = by - h * 2.6f;
        b->draw_rect(b->ctx, px, py, w + h * 1.2f, h * 1.5f, 0, 0, 0, 0.55f * src_k, h * 0.4f);
        shadow_text(px + h * 0.6f, py + h * 0.25f, t, src_k);
    }
    // Volume card: live percentage, a bar that follows the value smoothly, and what each button does.
    static float vol_disp = -1.f;
    if (vol_k <= 0) vol_disp = -1.f;
    if (vol_k > 0) {
        const float target = (float)std::clamp(s.vol, 0, 100);
        vol_disp = vol_disp < 0 ? target : vol_disp + (target - vol_disp) * 0.35f;
        if (std::fabs(target - vol_disp) < 0.25f) vol_disp = target;
        font = F_CTL;
        float tw, th;
        text_size("Mg", tw, th);
        const float lh = th, ph = lh * 1.3f, pad = lh * 1.0f, pgap = lh * 0.35f;
        const std::vector<Tok> up = parse(s.vol_up), dn = parse(s.vol_down);
        auto last_pill = [&](const std::vector<Tok>& v) { for (size_t i = v.size(); i-- > 0;) if (!v[i].hint) return v[i]; return Tok{"", false}; };
        const Tok upk = last_pill(up), dnk = last_pill(dn);
        const bool legend = !upk.t.empty() || !dnk.t.empty();
        float lw1, lh1, lw2, lh2;
        text_size("aumentar", lw1, lh1);
        text_size("diminuir", lw2, lh2);
        float hold_w = 0;
        for (auto& k : up) if (k.hint || (k.t.size() == 2 && k.t[0] == '@')) hold_w += tok_w(k, lh, ph) + pgap;
        const float legend_w = hold_w + (upk.t.empty() ? 0 : tok_w(upk, lh, ph) + pgap + lw1 + lh * 1.2f) +
                               (dnk.t.empty() ? 0 : tok_w(dnk, lh, ph) + pgap + lw2);
        font = F_NP;
        float pw_, ph2;
        text_size("100%", pw_, ph2);
        const float base_w = std::max(sw * 0.17f, legend_w + pad * 2);
        const float w = ctl_drawn ? std::max(ctl_w, base_w) : base_w;
        const float barh = lh * 0.62f;
        const float h = pad + ph2 + lh * 0.55f + barh + (legend ? lh * 0.75f + ph : 0.f) + pad;
        const float x = ctl_drawn ? ctl_x : sw * 0.025f;
        const float y = (ctl_drawn ? ctl_y - lh * 0.8f : sh * 0.955f) - h;
        const float a = vol_k;
        panel_bg(x, y, w, h, lh * 0.7f, a);
        font = F_CTL;
        put_text(x + pad, y + pad + (ph2 - th) * 0.55f, "Volume", 0.62f, 0.64f, 0.70f, a);
        font = F_NP;
        const std::string pct = std::to_string((int)std::lround(vol_disp)) + "%";
        text_size(pct, tw, th);
        shadow_text(x + w - pad - tw, y + pad, pct, a);
        // bar
        const float bx0 = x + pad, bw0 = w - pad * 2, by0 = y + pad + ph2 + lh * 0.55f;
        b->draw_rect(b->ctx, bx0, by0, bw0, barh, 1, 1, 1, 0.14f * a, barh / 2);
        const float fw = std::max(barh, bw0 * vol_disp / 100.f);
        if (vol_disp > 0.f) b->draw_rect(b->ctx, bx0, by0, fw, barh, fr, fg, fb, a, barh / 2);
        for (int q = 1; q < 4; ++q)   // 25 / 50 / 75 marks
            b->draw_rect(b->ctx, bx0 + bw0 * q / 4.f - 0.75f, by0 + barh * 0.18f, 1.5f, barh * 0.64f, 0, 0, 0, 0.35f * a, 0);
        if (vol_disp > 0.f) b->draw_rect(b->ctx, bx0 + fw - barh * 0.9f, by0 - barh * 0.2f, barh * 1.4f, barh * 1.4f, 1, 1, 1, a, barh * 0.7f);
        // what each button does
        if (legend) {
            font = F_CTL;
            const float cy = by0 + barh + lh * 0.75f + ph / 2;
            float px = x + pad;
            for (auto& k : up)
                if (k.hint || (k.t.size() == 2 && k.t[0] == '@')) px += draw_tok(px, cy, k, lh, ph, a) + pgap;
            if (!upk.t.empty()) {
                px += draw_tok(px, cy, upk, lh, ph, a) + pgap;
                put_text(px, cy - lh1 / 2, "aumentar", 0.93f, 0.94f, 0.97f, a);
                px += lw1 + lh * 1.2f;
            }
            if (!dnk.t.empty()) {
                px += draw_tok(px, cy, dnk, lh, ph, a) + pgap;
                put_text(px, cy - lh2 / 2, "diminuir", 0.93f, 0.94f, 0.97f, a);
            }
        }
        font = F_TIMES;
    }
}

} // namespace

void lafycr_uninstall_size_watch()
{
    // Only take the hook out if nothing has replaced it since (VISE puts its own entry back itself).
    if (!g_sc_vtable) return;
    DWORD old = 0;
    if (VirtualProtect(&g_sc_vtable[8], sizeof(void*), PAGE_EXECUTE_READWRITE, &old)) {
        InterlockedCompareExchangePointer(&g_sc_vtable[8], reinterpret_cast<void*>(g_prev_present.load()),
                                          reinterpret_cast<void*>(&size_present));
        VirtualProtect(&g_sc_vtable[8], sizeof(void*), old, &old);
    }
    g_sc_vtable = nullptr;
}

extern "C" __declspec(dllexport) int __cdecl vise_luau_set_ui_bridge(const fm::UiBridge* bridge)
{
    // First call comes from VISE; a second one (depth 1) comes back from a plugin we passed it to.
    const int d = fm::g_depth;
    if (d == 0) {
        if (bridge && bridge->size < offsetof(fm::UiBridge, draw_line)) return 1;   // too old to use
        fm::g_bridge = bridge;
        if (fm::g_log) fm::g_log("bar: VISE overlay %s; the bars draw inside the game", bridge ? "bound" : "cleared");
        static std::atomic<bool> watching{false};
        if (bridge && !watching.exchange(true)) std::thread(install_size_watch).detach();
    }
    fm::SetBridgeFn sets[8];
    fm::DispatchFn disps[8];
    const int n = fm::next_plugins(sets, disps, 8);
    int r = 0;
    if (d < n) {
        ++fm::g_depth;
        r = sets[d](bridge);
        --fm::g_depth;
    }
    return d == 0 ? 0 : r;
}

extern "C" __declspec(dllexport) int __cdecl vise_luau_dispatch_ui(int overlay_open)
{
    const int d = fm::g_depth;
    if (d == 0) {
        if (const fm::UiBridge* b = fm::g_bridge.load()) {
            __try { bridge_draw(b); }
            __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
    static fm::SetBridgeFn sets[8];
    static fm::DispatchFn disps[8];
    static int n = -1;
    if (n < 0) n = fm::next_plugins(sets, disps, 8);
    int r = 0;
    if (d < n) {
        ++fm::g_depth;
        r = disps[d](overlay_open);
        --fm::g_depth;
    }
    return r;
}
