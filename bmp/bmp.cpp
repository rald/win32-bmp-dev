#ifndef MINIAUDIO_IMPLEMENTATION
// Only define if you are NOT already compiling miniaudio.c / linking libminiaudio.a
// #define MINIAUDIO_IMPLEMENTATION
#endif
#include "miniaudio.h"

#ifndef _WIN32_IE
#define _WIN32_IE 0x0500
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0501
#endif

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <memory>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "msimg32.lib")

namespace {

constexpr UINT_PTR TIMER_TICK_ID = 1;
constexpr UINT TIMER_TICK_MS = 250;

enum ControlId : int {
    IDC_THEME_BTN = 1001,
    IDC_POS_SLIDER,
    IDC_PREV_BTN,
    IDC_PLAY_BTN,
    IDC_STOP_BTN,
    IDC_NEXT_BTN,
    IDC_SHUFFLE_BTN,
    IDC_LOOP_BTN,
    IDC_VOL_SLIDER,
    IDC_LISTBOX,
    IDC_ADD_BTN,
    IDC_LOAD_M3U_BTN,
    IDC_SAVE_M3U_BTN,
    IDC_UP_BTN,
    IDC_DOWN_BTN,
    IDC_REM_BTN,
    IDC_CLR_BTN
};

enum LoopMode {
    LOOP_OFF = 0,
    LOOP_ALL = 1,
    LOOP_ONE = 2
};

struct PlaylistItem {
    std::string path;
    std::string title;
};

struct PlayerConfig {
    bool dark_mode = true;
};

static std::string trim_cr_lf(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    size_t end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

static std::string to_lower_ascii(std::string s) {
    for (char& ch : s) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return s;
}

static std::string dir_from_path(const std::string& path) {
    size_t pos = path.find_last_of("/\\");
    return (pos == std::string::npos) ? "" : path.substr(0, pos + 1);
}

static std::string basename_from_path(const std::string& path) {
    size_t pos = path.find_last_of("/\\");
    return (pos == std::string::npos) ? path : path.substr(pos + 1);
}

static std::string stem_from_path(const std::string& path) {
    std::string base = basename_from_path(path);
    size_t dot = base.find_last_of('.');
    if (dot == std::string::npos || dot == 0) return base;
    return base.substr(0, dot);
}

static std::string strip_mp3_suffix(std::string s) {
    std::string lower = to_lower_ascii(s);
    if (lower.size() >= 4 && lower.compare(lower.size() - 4, 4, ".mp3") == 0) {
        s.erase(s.size() - 4);
    }
    return s;
}

static std::string get_temp_dir_path() {
    char temp_dir[MAX_PATH];
    DWORD len = GetTempPathA(MAX_PATH, temp_dir);
    if (len > 0 && len < MAX_PATH) {
        std::string p(temp_dir);
        if (!p.empty() && p.back() != '\\' && p.back() != '/') {
            p.push_back('\\');
        }
        return p;
    }
    return "";
}

static std::string get_status_file_path() {
    std::string dir = get_temp_dir_path();
    return dir.empty() ? "bmp.txt" : (dir + "bmp.txt");
}

static std::string get_home_dir_path() {
    char profile[MAX_PATH];
    DWORD len = GetEnvironmentVariableA("USERPROFILE", profile, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        std::string p(profile);
        if (!p.empty() && p.back() != '\\' && p.back() != '/') {
            p.push_back('\\');
        }
        return p;
    }
    char drive[MAX_PATH], path[MAX_PATH];
    DWORD dlen = GetEnvironmentVariableA("HOMEDRIVE", drive, MAX_PATH);
    DWORD plen = GetEnvironmentVariableA("HOMEPATH", path, MAX_PATH);
    if (dlen > 0 && plen > 0 && dlen < MAX_PATH && plen < MAX_PATH) {
        std::string p = std::string(drive) + std::string(path);
        if (!p.empty() && p.back() != '\\' && p.back() != '/') {
            p.push_back('\\');
        }
        return p;
    }
    return "";
}

static std::string get_config_file_path() {
    std::string home = get_home_dir_path();
    return home.empty() ? ".bmprc" : (home + ".bmprc");
}

static PlayerConfig load_config() {
    PlayerConfig cfg;
    std::ifstream in(get_config_file_path().c_str());
    if (!in.is_open()) return cfg;

    std::string line;
    while (std::getline(in, line)) {
        line = trim_cr_lf(line);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;

        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;

        std::string key = to_lower_ascii(trim_cr_lf(line.substr(0, eq)));
        std::string val = to_lower_ascii(trim_cr_lf(line.substr(eq + 1)));

        if (key == "theme" || key == "mode") {
            if (val == "dark" || val == "1" || val == "true") {
                cfg.dark_mode = true;
            } else if (val == "light" || val == "0" || val == "false") {
                cfg.dark_mode = false;
            }
        }
    }
    return cfg;
}

static void save_config(const PlayerConfig& cfg) {
    std::ofstream out(get_config_file_path().c_str(), std::ios::out | std::ios::trunc);
    if (!out.is_open()) return;
    out << "# BMP MP3 Player configuration\n";
    out << "theme=" << (cfg.dark_mode ? "dark" : "light") << "\n";
}

static bool is_abs_win_path(const std::string& p) {
    if (p.size() >= 2 && p[1] == ':') return true;
    if (p.size() >= 2 && ((p[0] == '/' && p[1] == '/') || (p[0] == '\\' && p[1] == '\\'))) return true;
    return false;
}

static std::string normalize_slashes(std::string p) {
    for (char& ch : p) {
        if (ch == '/') ch = '\\';
    }
    return p;
}

static std::string format_time(double seconds) {
    if (seconds < 0.0) seconds = 0.0;
    int total = static_cast<int>(seconds);
    int mins = total / 60;
    int secs = total % 60;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", mins, secs);
    return std::string(buf);
}

// --- Pretty 4x-Supersampled In-Memory Icons -> Premultiplied HBITMAP ---
struct RGBA8 {
    unsigned char r, g, b, a;
};

struct PrettyCanvas {
    int w, h;
    std::vector<RGBA8> px;

    PrettyCanvas(int width, int height)
        : w(width), h(height), px(static_cast<size_t>(width) * height, RGBA8{0, 0, 0, 0}) {}

    void blend_pixel(int x, int y, RGBA8 src) {
        if (x < 0 || y < 0 || x >= w || y >= h || src.a == 0) return;
        RGBA8& dst = px[static_cast<size_t>(y) * w + x];
        float sa = src.a / 255.0f;
        float da = dst.a / 255.0f;
        float out_a = sa + da * (1.0f - sa);
        if (out_a <= 1e-6f) {
            dst = RGBA8{0, 0, 0, 0};
            return;
        }
        dst.r = static_cast<unsigned char>((src.r * sa + dst.r * da * (1.0f - sa)) / out_a);
        dst.g = static_cast<unsigned char>((src.g * sa + dst.g * da * (1.0f - sa)) / out_a);
        dst.b = static_cast<unsigned char>((src.b * sa + dst.b * da * (1.0f - sa)) / out_a);
        dst.a = static_cast<unsigned char>(std::min(255.0f, out_a * 255.0f));
    }

    template <typename InsideFn>
    void raster_ssaa(float minX, float maxX, float minY, float maxY, RGBA8 color, InsideFn&& inside) {
        const int GRID = 4;
        int x0 = std::max(0, static_cast<int>(std::floor(minX)));
        int x1 = std::min(w - 1, static_cast<int>(std::ceil(maxX)));
        int y0 = std::max(0, static_cast<int>(std::floor(minY)));
        int y1 = std::min(h - 1, static_cast<int>(std::ceil(maxY)));

        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                int hits = 0;
                for (int sy = 0; sy < GRID; ++sy) {
                    float py = y + (sy + 0.5f) / GRID;
                    for (int sx = 0; sx < GRID; ++sx) {
                        float px_ = x + (sx + 0.5f) / GRID;
                        if (inside(px_, py)) ++hits;
                    }
                }
                if (hits > 0) {
                    float alpha = static_cast<float>(hits) / static_cast<float>(GRID * GRID);
                    RGBA8 c = color;
                    c.a = static_cast<unsigned char>(std::round(color.a * alpha));
                    blend_pixel(x, y, c);
                }
            }
        }
    }

    void fill_round_rect(float x, float y, float rw, float rh, float rad, RGBA8 color) {
        float r = std::min(rad, std::min(rw, rh) * 0.5f);
        raster_ssaa(x, x + rw, y, y + rh, color, [=](float px_, float py) {
            float cx = std::max(x + r, std::min(px_, x + rw - r));
            float cy = std::max(y + r, std::min(py, y + rh - r));
            float dx = px_ - cx;
            float dy = py - cy;
            return (dx * dx + dy * dy) <= r * r;
        });
    }

    void fill_circle(float cx, float cy, float r, RGBA8 color) {
        raster_ssaa(cx - r - 1.0f, cx + r + 1.0f, cy - r - 1.0f, cy + r + 1.0f, color, [=](float px_, float py) {
            float dx = px_ - cx;
            float dy = py - cy;
            return (dx * dx + dy * dy) <= r * r;
        });
    }

    void fill_tri(float x0, float y0, float x1, float y1, float x2, float y2, RGBA8 color) {
        float minX = std::min({x0, x1, x2});
        float maxX = std::max({x0, x1, x2});
        float minY = std::min({y0, y1, y2});
        float maxY = std::max({y0, y1, y2});
        auto edge = [](float ax, float ay, float bx, float by, float px_, float py_) {
            return (px_ - ax) * (by - ay) - (py_ - ay) * (bx - ax);
        };
        raster_ssaa(minX, maxX, minY, maxY, color, [=](float px_, float py) {
            float e0 = edge(x1, y1, x2, y2, px_, py);
            float e1 = edge(x2, y2, x0, y0, px_, py);
            float e2 = edge(x0, y0, x1, y1, px_, py);
            return (e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0);
        });
    }

    void stroke_capsule(float x0, float y0, float x1, float y1, float width, RGBA8 color) {
        float rad = width * 0.5f;
        float dx = x1 - x0, dy = y1 - y0;
        float len2 = dx * dx + dy * dy;
        float minX = std::min(x0, x1) - rad - 1.0f;
        float maxX = std::max(x0, x1) + rad + 1.0f;
        float minY = std::min(y0, y1) - rad - 1.0f;
        float maxY = std::max(y0, y1) + rad + 1.0f;

        raster_ssaa(minX, maxX, minY, maxY, color, [=](float px_, float py) {
            float t = (len2 > 1e-6f)
                ? std::max(0.0f, std::min(1.0f, ((px_ - x0) * dx + (py - y0) * dy) / len2))
                : 0.0f;
            float projX = x0 + t * dx;
            float projY = y0 + t * dy;
            float ddx = px_ - projX;
            float ddy = py - projY;
            return (ddx * ddx + ddy * ddy) <= rad * rad;
        });
    }

    HBITMAP to_premultiplied_hbitmap() const {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h; // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        HDC hdc = GetDC(nullptr);
        HBITMAP hbm = CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        ReleaseDC(nullptr, hdc);
        if (!hbm || !bits) return nullptr;

        auto* dst = static_cast<unsigned char*>(bits);
        for (int i = 0; i < w * h; ++i) {
            const RGBA8& s = px[i];
            unsigned int a = s.a;
            dst[i * 4 + 0] = static_cast<unsigned char>((s.b * a + 127) / 255);
            dst[i * 4 + 1] = static_cast<unsigned char>((s.g * a + 127) / 255);
            dst[i * 4 + 2] = static_cast<unsigned char>((s.r * a + 127) / 255);
            dst[i * 4 + 3] = static_cast<unsigned char>(a);
        }
        return hbm;
    }
};

struct OwnedBitmap {
    HBITMAP hbm = nullptr;
    ~OwnedBitmap() {
        if (hbm) DeleteObject(hbm);
    }
};

class ButtonIconBank {
public:
    static constexpr int ICON_SIZE = 24;
    std::unordered_map<std::string, std::unique_ptr<OwnedBitmap>> cache;

    HBITMAP get(const std::string& name, bool dark, bool active = false) {
        std::string key = name + (dark ? "_d" : "_l") + (active ? "_a" : "");
        auto it = cache.find(key);
        if (it != cache.end()) return it->second->hbm;

        RGBA8 bg = dark ? RGBA8{52, 52, 60, 255} : RGBA8{235, 235, 235, 255};
        RGBA8 fg = dark ? RGBA8{238, 240, 246, 255} : RGBA8{28, 30, 36, 255};
        RGBA8 accent = active ? RGBA8{255, 206, 72, 255} : fg;
        RGBA8 loop_hi = RGBA8{86, 188, 255, 255};
        RGBA8 danger = RGBA8{236, 88, 88, 255};

        PrettyCanvas c(ICON_SIZE, ICON_SIZE);

        if (name == "prev") {
            c.fill_round_rect(4.0f, 5.5f, 3.0f, 13.0f, 1.2f, fg);
            c.fill_tri(19.5f, 5.5f, 19.5f, 18.5f, 8.2f, 12.0f, fg);
        } else if (name == "play") {
            c.fill_tri(7.0f, 4.8f, 7.0f, 19.2f, 19.5f, 12.0f, fg);
        } else if (name == "pause") {
            c.fill_round_rect(5.5f, 5.2f, 4.5f, 13.6f, 1.5f, fg);
            c.fill_round_rect(14.0f, 5.2f, 4.5f, 13.6f, 1.5f, fg);
        } else if (name == "stop") {
            c.fill_round_rect(5.8f, 5.8f, 12.4f, 12.4f, 2.0f, fg);
        } else if (name == "next") {
            c.fill_round_rect(17.0f, 5.5f, 3.0f, 13.0f, 1.2f, fg);
            c.fill_tri(4.5f, 5.5f, 4.5f, 18.5f, 15.8f, 12.0f, fg);
        } else if (name == "shuffle") {
            c.stroke_capsule(4.0f, 7.5f, 8.6f, 7.5f, 2.1f, accent);
            c.stroke_capsule(8.6f, 7.5f, 14.4f, 16.5f, 2.1f, accent);
            c.stroke_capsule(14.4f, 16.5f, 17.8f, 16.5f, 2.1f, accent);
            c.fill_tri(16.6f, 13.6f, 16.6f, 19.4f, 20.6f, 16.5f, accent);

            c.stroke_capsule(4.0f, 16.5f, 8.6f, 16.5f, 2.1f, accent);
            c.stroke_capsule(8.6f, 16.5f, 14.4f, 7.5f, 2.1f, accent);
            c.stroke_capsule(14.4f, 7.5f, 17.8f, 7.5f, 2.1f, accent);
            c.fill_tri(16.6f, 4.6f, 16.6f, 10.4f, 20.6f, 7.5f, accent);
        } else if (name == "loop_off" || name == "loop_all" || name == "loop_one") {
            RGBA8 col = (name == "loop_off") ? fg : loop_hi;
            c.stroke_capsule(5.5f, 7.5f, 16.8f, 7.5f, 2.1f, col);
            c.fill_tri(15.6f, 4.6f, 15.6f, 10.4f, 20.2f, 7.5f, col);
            c.stroke_capsule(18.5f, 16.5f, 7.2f, 16.5f, 2.1f, col);
            c.fill_tri(8.4f, 13.6f, 8.4f, 19.4f, 3.8f, 16.5f, col);
            if (name == "loop_one") {
                c.fill_round_rect(10.8f, 10.2f, 2.4f, 4.2f, 1.0f, col);
            }
        } else if (name == "theme_light") {
            RGBA8 sun{255, 206, 72, 255};
            c.fill_circle(12.0f, 12.0f, 4.4f, sun);
            for (int i = 0; i < 8; ++i) {
                float ang = i * 0.78539816f;
                float x0 = 12.0f + std::cos(ang) * 6.8f;
                float y0 = 12.0f + std::sin(ang) * 6.8f;
                float x1 = 12.0f + std::cos(ang) * 9.5f;
                float y1 = 12.0f + std::sin(ang) * 9.5f;
                c.stroke_capsule(x0, y0, x1, y1, 2.0f, sun);
            }
        } else if (name == "theme_dark") {
            c.fill_circle(11.4f, 12.2f, 6.6f, fg);
            c.fill_circle(15.2f, 9.8f, 5.4f, bg);
        } else if (name == "vol") {
            c.fill_round_rect(4.5f, 9.5f, 4.2f, 5.0f, 1.2f, fg);
            c.fill_tri(8.0f, 9.5f, 14.0f, 5.2f, 14.0f, 18.8f, fg);
            c.stroke_capsule(17.0f, 8.5f, 17.0f, 15.5f, 2.0f, fg);
        } else if (name == "add") {
            c.fill_round_rect(10.6f, 5.0f, 2.8f, 14.0f, 1.3f, fg);
            c.fill_round_rect(5.0f, 10.6f, 14.0f, 2.8f, 1.3f, fg);
        } else if (name == "load_m3u") {
            c.fill_round_rect(3.5f, 6.0f, 7.5f, 3.0f, 1.2f, fg);
            c.fill_round_rect(3.5f, 8.2f, 17.0f, 10.8f, 2.0f, fg);
        } else if (name == "save_m3u") {
            c.fill_round_rect(4.5f, 4.5f, 15.0f, 15.0f, 2.0f, fg);
            c.fill_round_rect(8.0f, 5.5f, 7.0f, 4.8f, 1.0f, bg);
            c.fill_round_rect(7.5f, 13.2f, 9.0f, 5.2f, 1.0f, bg);
        } else if (name == "up") {
            c.fill_tri(12.0f, 4.5f, 6.2f, 11.8f, 17.8f, 11.8f, fg);
            c.fill_round_rect(9.8f, 11.2f, 4.4f, 8.2f, 1.4f, fg);
        } else if (name == "down") {
            c.fill_tri(12.0f, 19.5f, 6.2f, 12.2f, 17.8f, 12.2f, fg);
            c.fill_round_rect(9.8f, 4.6f, 4.4f, 8.2f, 1.4f, fg);
        } else if (name == "del") {
            c.stroke_capsule(6.2f, 6.2f, 17.8f, 17.8f, 2.6f, danger);
            c.stroke_capsule(17.8f, 6.2f, 6.2f, 17.8f, 2.6f, danger);
        } else if (name == "clr") {
            c.stroke_capsule(5.5f, 6.8f, 18.5f, 6.8f, 2.2f, fg);
            c.fill_round_rect(9.6f, 4.2f, 4.8f, 2.4f, 1.0f, fg);
            c.fill_round_rect(7.2f, 8.6f, 9.6f, 10.6f, 1.6f, fg);
        }

        auto owned = std::make_unique<OwnedBitmap>();
        owned->hbm = c.to_premultiplied_hbitmap();
        HBITMAP raw = owned->hbm;
        cache[key] = std::move(owned);
        return raw;
    }
};

struct ThemePalette {
    COLORREF bg;
    COLORREF panel_bg;
    COLORREF btn_bg;
    COLORREF list_bg;
    COLORREF fg;
    COLORREF accent;
    COLORREF border;
};

static ThemePalette make_palette(bool dark) {
    if (dark) {
        return {
            RGB(30, 30, 34),
            RGB(44, 44, 50),
            RGB(52, 52, 60),
            RGB(22, 22, 26),
            RGB(235, 235, 240),
            RGB(70, 130, 210),
            RGB(75, 75, 86)
        };
    }
    return {
        RGB(235, 235, 235),
        RGB(245, 245, 245),
        RGB(230, 230, 232),
        RGB(255, 255, 255),
        RGB(28, 30, 36),
        RGB(0, 120, 215),
        RGB(185, 188, 194)
    };
}

static BOOL CALLBACK invalidate_child_cb(HWND child, LPARAM) {
    InvalidateRect(child, nullptr, TRUE);
    return TRUE;
}

struct AudioPlayer {
    ma_engine engine{};
    ma_sound sound{};
    bool engine_ready = false;
    bool sound_loaded = false;
    bool is_playing = false;
    bool user_seeking = false;
    bool shuffle_enabled = false;
    bool dark_mode = true;
    LoopMode loop_mode = LOOP_OFF;

    ma_uint64 cached_length_frames = 0;
    int last_slider_pos = -1;
    std::string last_time_label;
    double seek_cooldown_until = 0.0;

    std::string status_file_path;
    std::string last_written_status;

    std::vector<PlaylistItem> playlist;
    std::vector<int> shuffle_order;
    int current_index = -1;
    int shuffle_pos = -1;
    std::mt19937 rng;

    ButtonIconBank icons;
    HWND hwnd = nullptr;
    HWND title_hwnd = nullptr;
    HWND theme_btn = nullptr;
    HWND pos_slider = nullptr;
    HWND time_hwnd = nullptr;
    HWND prev_btn = nullptr;
    HWND play_btn = nullptr;
    HWND stop_btn = nullptr;
    HWND next_btn = nullptr;
    HWND shuffle_btn = nullptr;
    HWND loop_btn = nullptr;
    HWND vol_icon = nullptr;
    HWND vol_slider = nullptr;
    HWND vol_text = nullptr;
    HWND list_box = nullptr;

    HWND add_btn = nullptr;
    HWND load_m3u_btn = nullptr;
    HWND save_m3u_btn = nullptr;
    HWND up_btn = nullptr;
    HWND down_btn = nullptr;
    HWND rem_btn = nullptr;
    HWND clr_btn = nullptr;

    HFONT ui_font = nullptr;
    HBRUSH bg_brush = nullptr;
    HBRUSH panel_brush = nullptr;
    HBRUSH list_brush = nullptr;

    std::unordered_map<HWND, HBITMAP> btn_bitmaps;
    std::unordered_map<HWND, std::string> btn_tooltips;
    HWND tooltip_hwnd = nullptr;

    AudioPlayer() {
        status_file_path = get_status_file_path();
        write_status_value("Nothing", true);

        unsigned seed = static_cast<unsigned>(std::time(nullptr)) ^ GetTickCount();
        rng.seed(seed);

        if (ma_engine_init(nullptr, &engine) == MA_SUCCESS) {
            engine_ready = true;
        }
    }

    ~AudioPlayer() {
        unload_sound();
        write_status_value("Nothing", true);
        if (engine_ready) {
            ma_engine_uninit(&engine);
        }
        destroy_brushes();
        if (ui_font) DeleteObject(ui_font);
    }

    void destroy_brushes() {
        if (bg_brush) { DeleteObject(bg_brush); bg_brush = nullptr; }
        if (panel_brush) { DeleteObject(panel_brush); panel_brush = nullptr; }
        if (list_brush) { DeleteObject(list_brush); list_brush = nullptr; }
    }

    void rebuild_brushes() {
        destroy_brushes();
        ThemePalette p = make_palette(dark_mode);
        bg_brush = CreateSolidBrush(p.bg);
        panel_brush = CreateSolidBrush(p.panel_bg);
        list_brush = CreateSolidBrush(p.list_bg);
    }

    void write_status_value(const std::string& value, bool force = false) {
        if (!force && value == last_written_status) return;
        std::ofstream out(status_file_path.c_str(), std::ios::out | std::ios::trunc);
        if (out.is_open()) {
            out << value;
            out.flush();
            last_written_status = value;
        }
    }

    void sync_now_playing_file(bool force = false) {
        if (sound_loaded && is_playing &&
            current_index >= 0 && current_index < static_cast<int>(playlist.size())) {
            write_status_value(stem_from_path(playlist[current_index].path), force);
        } else {
            write_status_value("Nothing", force);
        }
    }

    void set_button_icon(HWND btn, const char* icon_name, const char* tip, bool active = false) {
        if (!btn) return;
        HBITMAP hbm = icons.get(icon_name, dark_mode, active);
        btn_bitmaps[btn] = hbm;
        btn_tooltips[btn] = tip;

        if (tooltip_hwnd) {
            TOOLINFOA ti{};
            ti.cbSize = sizeof(ti);
            ti.hwnd = hwnd;
            ti.uId = reinterpret_cast<UINT_PTR>(btn);
            ti.lpszText = const_cast<char*>(tip);
            SendMessageA(tooltip_hwnd, TTM_UPDATETIPTEXTA, 0, reinterpret_cast<LPARAM>(&ti));
        }
        InvalidateRect(btn, nullptr, FALSE);
    }

    void set_play_button_icon(bool playing) {
        set_button_icon(play_btn, playing ? "pause" : "play", playing ? "Pause" : "Play", false);
    }

    void sync_shuffle_ui() {
        set_button_icon(shuffle_btn, "shuffle",
                        shuffle_enabled ? "Shuffle: On" : "Shuffle: Off",
                        shuffle_enabled);
    }

    void sync_loop_ui() {
        const char* icon_name = "loop_off";
        const char* tip = "Loop: Off";
        bool active = false;
        if (loop_mode == LOOP_ALL) {
            icon_name = "loop_all";
            tip = "Loop: All";
            active = true;
        } else if (loop_mode == LOOP_ONE) {
            icon_name = "loop_one";
            tip = "Loop: One";
            active = true;
        }
        set_button_icon(loop_btn, icon_name, tip, active);
    }

    void apply_all_icons() {
        set_button_icon(theme_btn, dark_mode ? "theme_light" : "theme_dark",
                        dark_mode ? "Switch to Light Theme" : "Switch to Dark Theme");
        set_button_icon(prev_btn, "prev", "Previous Track");
        set_play_button_icon(is_playing);
        set_button_icon(stop_btn, "stop", "Stop");
        set_button_icon(next_btn, "next", "Next Track");
        set_button_icon(vol_icon, "vol", "Volume");
        set_button_icon(add_btn, "add", "Add MP3 Files");
        set_button_icon(load_m3u_btn, "load_m3u", "Load M3U Playlist");
        set_button_icon(save_m3u_btn, "save_m3u", "Save M3U Playlist");
        set_button_icon(up_btn, "up", "Move Up");
        set_button_icon(down_btn, "down", "Move Down");
        set_button_icon(rem_btn, "del", "Remove Selected");
        set_button_icon(clr_btn, "clr", "Clear Playlist");
        sync_shuffle_ui();
        sync_loop_ui();
    }


    void sync_dwm_titlebar() {
        if (!hwnd) return;
        using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
        HMODULE dwm = LoadLibraryA("dwmapi.dll");
        if (!dwm) return;
        auto fn = reinterpret_cast<DwmSetWindowAttributeFn>(
            GetProcAddress(dwm, "DwmSetWindowAttribute"));
        if (fn) {
            BOOL dark = dark_mode ? TRUE : FALSE;
            constexpr DWORD DWMWA_USE_IMMERSIVE_DARK_MODE_ATTR = 20;
            fn(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE_ATTR, &dark, sizeof(dark));
        }
        FreeLibrary(dwm);
    }

    void sync_listbox_scrollbar_theme() {
        if (!list_box) return;
        using SetWindowThemeFn = HRESULT(WINAPI*)(HWND, LPCWSTR, LPCWSTR);
        HMODULE uxtheme = LoadLibraryA("uxtheme.dll");
        if (!uxtheme) return;
        auto fn = reinterpret_cast<SetWindowThemeFn>(
            GetProcAddress(uxtheme, "SetWindowTheme"));
        if (fn) {
            fn(list_box, dark_mode ? L"DarkMode_Explorer" : L"Explorer", nullptr);
        }
        FreeLibrary(uxtheme);
    }

    void apply_theme(bool dark, bool persist = true) {
        dark_mode = dark;
        sync_dwm_titlebar();
        sync_listbox_scrollbar_theme();
        if (persist) {
            PlayerConfig cfg;
            cfg.dark_mode = dark_mode;
            save_config(cfg);
        }
        rebuild_brushes();
        apply_all_icons();
        if (hwnd) {
            InvalidateRect(hwnd, nullptr, TRUE);
            EnumChildWindows(hwnd, invalidate_child_cb, 0);
        }
    }

    void set_title_text(const std::string& text) {
        if (title_hwnd) SetWindowTextA(title_hwnd, text.c_str());
    }

    void set_time_label_if_changed(const std::string& label) {
        if (!time_hwnd || label == last_time_label) return;
        last_time_label = label;
        SetWindowTextA(time_hwnd, last_time_label.c_str());
    }

    float get_volume_value() const {
        if (!vol_slider) return 0.8f;
        LRESULT pos = SendMessageA(vol_slider, TBM_GETPOS, 0, 0);
        return static_cast<float>(pos) / 100.0f;
    }

    void update_volume_label() {
        if (!vol_text) return;
        int pct = static_cast<int>(std::round(get_volume_value() * 100.0f));
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%d%%", pct);
        SetWindowTextA(vol_text, buf);
    }

    void apply_sound_looping() {
        if (!sound_loaded) return;
        ma_sound_set_looping(&sound, (loop_mode == LOOP_ONE) ? MA_TRUE : MA_FALSE);
    }

    void cycle_loop_mode() {
        if (loop_mode == LOOP_OFF) loop_mode = LOOP_ALL;
        else if (loop_mode == LOOP_ALL) loop_mode = LOOP_ONE;
        else loop_mode = LOOP_OFF;

        sync_loop_ui();
        apply_sound_looping();
    }

    void unload_sound() {
        if (sound_loaded) {
            ma_sound_stop(&sound);
            ma_sound_uninit(&sound);
            sound_loaded = false;
        }
        is_playing = false;
        user_seeking = false;
        cached_length_frames = 0;
        last_slider_pos = -1;
        seek_cooldown_until = 0.0;
        last_time_label.clear();
        set_play_button_icon(false);
        if (pos_slider) { SendMessageA(pos_slider, TBM_SETPOS, TRUE, 0); InvalidateRect(pos_slider, nullptr, FALSE); }
        set_time_label_if_changed("00:00 / 00:00");
        sync_now_playing_file();
    }

    void rebuild_shuffle_order(int keep_current_idx) {
        shuffle_order.clear();
        int n = static_cast<int>(playlist.size());
        if (n <= 0) {
            shuffle_pos = -1;
            return;
        }

        shuffle_order.reserve(n);
        for (int i = 0; i < n; ++i) shuffle_order.push_back(i);

        for (int i = n - 1; i > 0; --i) {
            std::uniform_int_distribution<int> dist(0, i);
            int j = dist(rng);
            std::swap(shuffle_order[i], shuffle_order[j]);
        }

        if (keep_current_idx >= 0 && keep_current_idx < n) {
            auto it = std::find(shuffle_order.begin(), shuffle_order.end(), keep_current_idx);
            if (it != shuffle_order.end()) {
                std::swap(*shuffle_order.begin(), *it);
            }
        }
        shuffle_pos = 0;
    }

    std::vector<int> get_selected_indices() const {
        std::vector<int> out;
        if (!list_box) return out;
        int count = static_cast<int>(SendMessageA(list_box, LB_GETSELCOUNT, 0, 0));
        if (count <= 0) return out;
        out.resize(static_cast<size_t>(count));
        SendMessageA(list_box, LB_GETSELITEMS, static_cast<WPARAM>(count), reinterpret_cast<LPARAM>(out.data()));
        return out;
    }

    void refresh_listbox() {
        if (!list_box) return;
        std::vector<int> prev_sel = get_selected_indices();

        SendMessageA(list_box, LB_RESETCONTENT, 0, 0);
        for (size_t i = 0; i < playlist.size(); ++i) {
            char line[512];
            const char* prefix = (static_cast<int>(i) == current_index) ? "> " : "";
            std::snprintf(line, sizeof(line), "%s%zu. %s", prefix, i + 1, playlist[i].title.c_str());
            SendMessageA(list_box, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line));
        }

        if (current_index >= 0 && current_index < static_cast<int>(playlist.size())) {
            SendMessageA(list_box, LB_SELITEMRANGE, TRUE, MAKELPARAM(current_index, current_index));
        } else {
            for (int idx : prev_sel) {
                if (idx >= 0 && idx < static_cast<int>(playlist.size())) {
                    SendMessageA(list_box, LB_SELITEMRANGE, TRUE, MAKELPARAM(idx, idx));
                }
            }
        }
    }

    bool load_index(int idx, bool start_playing) {
        if (!engine_ready || idx < 0 || idx >= static_cast<int>(playlist.size())) return false;

        unload_sound();
        current_index = idx;

        if (shuffle_enabled) {
            if (shuffle_order.size() != playlist.size()) {
                rebuild_shuffle_order(current_index);
            } else {
                for (size_t i = 0; i < shuffle_order.size(); ++i) {
                    if (shuffle_order[i] == current_index) {
                        shuffle_pos = static_cast<int>(i);
                        break;
                    }
                }
            }
        }

        const std::string& path = playlist[current_index].path;
        if (ma_sound_init_from_file(&engine, path.c_str(), MA_SOUND_FLAG_STREAM, nullptr, nullptr, &sound) == MA_SUCCESS) {
            sound_loaded = true;
            ma_sound_set_volume(&sound, get_volume_value());
            apply_sound_looping();

            set_title_text(playlist[current_index].title);

            if (start_playing) {
                ma_sound_start(&sound);
                is_playing = true;
                set_play_button_icon(true);
            } else {
                is_playing = false;
                set_play_button_icon(false);
            }

            sync_now_playing_file();
            refresh_listbox();
            update_position_ui();
            return true;
        }

        set_title_text("Failed: " + playlist[current_index].title);
        sync_now_playing_file();
        refresh_listbox();
        return false;
    }

    bool play_index(int idx) {
        return load_index(idx, true);
    }

    void add_mp3_batch(const std::vector<std::string>& paths, bool auto_play = false) {
        int first_added = static_cast<int>(playlist.size());
        int added_count = 0;

        for (const auto& p : paths) {
            if (p.empty()) continue;
            PlaylistItem item;
            item.path = normalize_slashes(p);
            item.title = stem_from_path(item.path);
            playlist.push_back(item);
            ++added_count;
        }

        if (added_count == 0) return;

        if (shuffle_enabled) rebuild_shuffle_order(current_index);
        refresh_listbox();

        if (current_index == -1) {
            load_index(first_added, auto_play);
        }
    }

    void remove_selected() {
        std::vector<int> selected = get_selected_indices();
        if (selected.empty()) return;

        bool removing_current = false;
        bool was_playing = is_playing;
        int first_removed = selected.front();
        for (int idx : selected) {
            if (idx == current_index) {
                removing_current = true;
                break;
            }
        }

        for (int i = static_cast<int>(selected.size()) - 1; i >= 0; --i) {
            int idx = selected[i];
            if (idx >= 0 && idx < static_cast<int>(playlist.size())) {
                playlist.erase(playlist.begin() + idx);
            }
        }

        if (playlist.empty()) {
            current_index = -1;
            shuffle_order.clear();
            shuffle_pos = -1;
            unload_sound();
            set_title_text("No file loaded");
        } else if (removing_current) {
            int next_idx = std::min(first_removed, static_cast<int>(playlist.size()) - 1);
            current_index = -1;
            if (shuffle_enabled) rebuild_shuffle_order(-1);
            load_index(next_idx, was_playing);
        } else {
            int shift = 0;
            for (int idx : selected) {
                if (idx < current_index) ++shift;
            }
            current_index -= shift;
            if (shuffle_enabled) rebuild_shuffle_order(current_index);
        }

        refresh_listbox();
    }

    void move_selected(int delta) {
        if (delta == 0 || playlist.empty()) return;
        std::vector<int> selected = get_selected_indices();
        if (selected.empty()) return;

        const int n = static_cast<int>(playlist.size());
        std::sort(selected.begin(), selected.end());
        selected.erase(std::unique(selected.begin(), selected.end()), selected.end());

        std::vector<bool> is_sel(static_cast<size_t>(n), false);
        for (int idx : selected) {
            if (idx >= 0 && idx < n) is_sel[static_cast<size_t>(idx)] = true;
        }

        std::vector<int> new_pos_for_old(static_cast<size_t>(n), -1);
        std::vector<PlaylistItem> next_playlist(static_cast<size_t>(n));
        std::vector<bool> occupied(static_cast<size_t>(n), false);

        if (delta < 0) {
            int i = 0;
            while (i < n) {
                if (!is_sel[static_cast<size_t>(i)]) {
                    ++i;
                    continue;
                }
                int start = i;
                while (i < n && is_sel[static_cast<size_t>(i)]) ++i;
                int end = i;

                int dest = start - 1;
                while (dest >= 0 && occupied[static_cast<size_t>(dest)]) --dest;
                if (dest < 0) dest = start;

                for (int k = start; k < end; ++k) {
                    int target = dest + (k - start);
                    next_playlist[static_cast<size_t>(target)] = playlist[static_cast<size_t>(k)];
                    occupied[static_cast<size_t>(target)] = true;
                    new_pos_for_old[static_cast<size_t>(k)] = target;
                }
            }
        } else {
            int i = n - 1;
            while (i >= 0) {
                if (!is_sel[static_cast<size_t>(i)]) {
                    --i;
                    continue;
                }
                int end = i + 1;
                while (i >= 0 && is_sel[static_cast<size_t>(i)]) --i;
                int start = i + 1;
                int len = end - start;

                int anchor = end;
                while (anchor < n && occupied[static_cast<size_t>(anchor)]) ++anchor;
                int dest = (anchor < n) ? (anchor - len + 1) : start;

                for (int k = start; k < end; ++k) {
                    int target = dest + (k - start);
                    next_playlist[static_cast<size_t>(target)] = playlist[static_cast<size_t>(k)];
                    occupied[static_cast<size_t>(target)] = true;
                    new_pos_for_old[static_cast<size_t>(k)] = target;
                }
            }
        }

        int src = 0;
        for (int dst = 0; dst < n; ++dst) {
            if (occupied[static_cast<size_t>(dst)]) continue;
            while (src < n && is_sel[static_cast<size_t>(src)]) ++src;
            if (src < n) {
                next_playlist[static_cast<size_t>(dst)] = playlist[static_cast<size_t>(src)];
                new_pos_for_old[static_cast<size_t>(src)] = dst;
                ++src;
            }
        }

        bool changed = false;
        for (int old_idx = 0; old_idx < n; ++old_idx) {
            if (new_pos_for_old[static_cast<size_t>(old_idx)] != old_idx) {
                changed = true;
                break;
            }
        }
        if (!changed) return;

        playlist.swap(next_playlist);

        if (current_index >= 0 && current_index < n) {
            current_index = new_pos_for_old[static_cast<size_t>(current_index)];
        }
        if (shuffle_enabled && shuffle_order.size() == static_cast<size_t>(n)) {
            for (int& idx : shuffle_order) {
                if (idx >= 0 && idx < n) {
                    idx = new_pos_for_old[static_cast<size_t>(idx)];
                }
            }
        }

        refresh_listbox();

        SendMessageA(list_box, LB_SETSEL, FALSE, -1);
        int first_moved = -1;
        for (int old_idx : selected) {
            if (old_idx >= 0 && old_idx < n) {
                int moved_idx = new_pos_for_old[static_cast<size_t>(old_idx)];
                SendMessageA(list_box, LB_SETSEL, TRUE, moved_idx);
                if (first_moved == -1 || moved_idx < first_moved) first_moved = moved_idx;
            }
        }
        if (first_moved >= 0) {
            SendMessageA(list_box, LB_SETANCHORINDEX, first_moved, 0);
        }
    }

    void clear_playlist() {
        playlist.clear();
        shuffle_order.clear();
        shuffle_pos = -1;
        current_index = -1;
        unload_sound();
        set_title_text("No file loaded");
        refresh_listbox();
    }

    bool load_m3u(const std::string& m3u_path) {
        std::ifstream in(m3u_path.c_str());
        if (!in.is_open()) return false;

        std::string base_dir = dir_from_path(m3u_path);
        std::vector<PlaylistItem> loaded;
        std::string pending_title;
        std::string line;

        while (std::getline(in, line)) {
            line = trim_cr_lf(line);
            if (line.empty()) continue;

            if (line.compare(0, 7, "#EXTINF") == 0) {
                size_t comma = line.find(',');
                if (comma != std::string::npos) {
                    pending_title = trim_cr_lf(line.substr(comma + 1));
                }
                continue;
            }
            if (line[0] == '#') continue;

            std::string full_path = line;
            if (!is_abs_win_path(full_path)) {
                full_path = base_dir + full_path;
            }
            full_path = normalize_slashes(full_path);

            PlaylistItem item;
            item.path = full_path;
            item.title = pending_title.empty() ? stem_from_path(full_path) : strip_mp3_suffix(pending_title);
            pending_title.clear();
            loaded.push_back(item);
        }

        playlist.swap(loaded);
        current_index = -1;
        unload_sound();
        if (shuffle_enabled) rebuild_shuffle_order(-1);
        refresh_listbox();

        if (!playlist.empty()) {
            load_index(0, false);
        } else {
            set_title_text("Playlist is empty");
        }
        return true;
    }

    bool save_m3u(const std::string& m3u_path) {
        std::ofstream out(m3u_path.c_str());
        if (!out.is_open()) return false;
        for (const auto& item : playlist) {
            out << item.path << "\n";
        }
        return true;
    }

    void toggle_shuffle() {
        shuffle_enabled = !shuffle_enabled;
        if (shuffle_enabled) rebuild_shuffle_order(current_index);
        sync_shuffle_ui();
    }

    void next_track(bool manual) {
        if (playlist.empty()) return;
        int n = static_cast<int>(playlist.size());

        if (shuffle_enabled) {
            if (shuffle_order.size() != playlist.size()) rebuild_shuffle_order(current_index);
            shuffle_pos += 1;
            if (shuffle_pos >= n) {
                if (!manual && loop_mode == LOOP_OFF) {
                    stop();
                    return;
                }
                rebuild_shuffle_order(-1);
                shuffle_pos = 0;
            }
            load_index(shuffle_order[shuffle_pos], is_playing || manual);
        } else {
            int next_idx = current_index + 1;
            if (next_idx >= n) {
                if (!manual && loop_mode == LOOP_OFF) {
                    stop();
                    return;
                }
                next_idx = 0;
            }
            load_index(next_idx, is_playing || manual);
        }
    }

    void prev_track() {
        if (playlist.empty()) return;
        int n = static_cast<int>(playlist.size());

        if (shuffle_enabled) {
            if (shuffle_order.size() != playlist.size()) rebuild_shuffle_order(current_index);
            shuffle_pos = (shuffle_pos - 1 + n) % n;
            load_index(shuffle_order[shuffle_pos], is_playing);
        } else {
            int prev_idx = (current_index <= 0) ? (n - 1) : (current_index - 1);
            load_index(prev_idx, is_playing);
        }
    }

    void toggle_play() {
        if (!sound_loaded) {
            if (!playlist.empty()) {
                std::vector<int> sel = get_selected_indices();
                load_index(sel.empty() ? 0 : sel.front(), true);
            }
            return;
        }

        if (is_playing) {
            ma_sound_stop(&sound);
            is_playing = false;
            set_play_button_icon(false);
        } else {
            ma_sound_start(&sound);
            is_playing = true;
            set_play_button_icon(true);
        }
        sync_now_playing_file();
    }

    void stop() {
        if (!sound_loaded) return;
        ma_sound_stop(&sound);
        ma_sound_seek_to_pcm_frame(&sound, 0);
        is_playing = false;
        last_slider_pos = 0;
        seek_cooldown_until = 0.0;
        set_play_button_icon(false);
        if (pos_slider) { SendMessageA(pos_slider, TBM_SETPOS, TRUE, 0); InvalidateRect(pos_slider, nullptr, FALSE); }
        sync_now_playing_file();
        update_position_ui();
    }

    void set_volume(float vol) {
        update_volume_label();
        if (sound_loaded) {
            ma_sound_set_volume(&sound, vol);
        }
    }

    void seek_ratio(double ratio) {
        if (!sound_loaded) return;
        ratio = std::min(1.0, std::max(0.0, ratio));

        ma_uint64 length_frames = 0;
        if (ma_sound_get_length_in_pcm_frames(&sound, &length_frames) == MA_SUCCESS && length_frames > 0) {
            cached_length_frames = length_frames;
        } else {
            length_frames = cached_length_frames;
        }

        if (length_frames > 0) {
            ma_uint64 target = static_cast<ma_uint64>(ratio * static_cast<double>(length_frames));
            if (target >= length_frames) target = length_frames - 1;
            ma_sound_seek_to_pcm_frame(&sound, target);

            int pos = static_cast<int>(std::round(ratio * 1000.0));
            last_slider_pos = pos;
            if (pos_slider) { SendMessageA(pos_slider, TBM_SETPOS, TRUE, pos); InvalidateRect(pos_slider, nullptr, FALSE); }
            seek_cooldown_until = static_cast<double>(GetTickCount()) / 1000.0 + 0.40;

            ma_uint32 sample_rate = ma_engine_get_sample_rate(&engine);
            if (sample_rate == 0) sample_rate = 48000;
            double seek_sec = static_cast<double>(target) / static_cast<double>(sample_rate);
            double len_sec = static_cast<double>(length_frames) / static_cast<double>(sample_rate);
            set_time_label_if_changed(format_time(seek_sec) + " / " + format_time(len_sec));
        }
    }

    void update_position_ui() {
        if (!sound_loaded) {
            sync_now_playing_file();
            return;
        }

        ma_uint64 cursor_frames = 0;
        ma_uint64 length_frames = 0;
        ma_uint32 sample_rate = ma_engine_get_sample_rate(&engine);
        if (sample_rate == 0) sample_rate = 48000;

        ma_sound_get_cursor_in_pcm_frames(&sound, &cursor_frames);
        if (ma_sound_get_length_in_pcm_frames(&sound, &length_frames) == MA_SUCCESS && length_frames > 0) {
            cached_length_frames = length_frames;
        } else {
            length_frames = cached_length_frames;
        }

        double cur_sec = static_cast<double>(cursor_frames) / static_cast<double>(sample_rate);
        double len_sec = (length_frames > 0)
            ? static_cast<double>(length_frames) / static_cast<double>(sample_rate)
            : 0.0;

        double now_sec = static_cast<double>(GetTickCount()) / 1000.0;
        bool in_cooldown = (now_sec < seek_cooldown_until);

        if (!user_seeking && !in_cooldown && pos_slider && length_frames > 0) {
            double ratio = std::min(1.0, std::max(0.0, static_cast<double>(cursor_frames) / static_cast<double>(length_frames)));
            int pos = static_cast<int>(std::round(ratio * 1000.0));
            if (last_slider_pos < 0 || std::abs(pos - last_slider_pos) >= 1) {
                last_slider_pos = pos;
                SendMessageA(pos_slider, TBM_SETPOS, TRUE, pos);
                InvalidateRect(pos_slider, nullptr, FALSE);
            }
        }

        if (!in_cooldown) {
            set_time_label_if_changed(format_time(cur_sec) + " / " + format_time(len_sec));
        }

        if (is_playing && loop_mode != LOOP_ONE && ma_sound_at_end(&sound)) {
            next_track(false);
            return;
        }

        sync_now_playing_file();
    }

    void layout_controls(int W, int H) {
        const int pad = 15;
        const int gap = 5;
        const int inner_w = std::max(200, W - pad * 2);

        const int btn_h = 32;
        const int btn_w = std::max(38, (inner_w - gap * 6) / 7);

        MoveWindow(title_hwnd, pad, 12, std::max(120, inner_w - btn_w - gap), btn_h, TRUE);
        MoveWindow(theme_btn, pad + inner_w - btn_w, 12, btn_w, btn_h, TRUE);

        const int seek_y = 50;
        const int time_w = 96;
        const int slider_w = std::max(80, inner_w - time_w - 6);
        MoveWindow(pos_slider, pad, seek_y, slider_w, 22, TRUE);
        InvalidateRect(pos_slider, nullptr, FALSE);
        MoveWindow(time_hwnd, pad + slider_w + 6, seek_y + 2, time_w, 18, TRUE);

        const int transport_y = 80;
        HWND transport_btns[] = { prev_btn, play_btn, stop_btn, next_btn, shuffle_btn, loop_btn };
        const int transport_total_w = 6 * btn_w + 5 * gap;
        int x = pad + (inner_w - transport_total_w) / 2;
        for (HWND b : transport_btns) {
            MoveWindow(b, x, transport_y, btn_w, btn_h, TRUE);
            x += btn_w + gap;
        }

        const int vol_y = 120;
        const int icon_w = 32;
        const int vol_txt_w = 44;
        MoveWindow(vol_icon, pad, vol_y - 3, icon_w, 28, TRUE);
        MoveWindow(vol_slider, pad + icon_w + 4, vol_y, std::max(60, inner_w - icon_w - vol_txt_w - 8), 22, TRUE);
        InvalidateRect(vol_slider, nullptr, FALSE);
        MoveWindow(vol_text, pad + inner_w - vol_txt_w, vol_y + 2, vol_txt_w, 18, TRUE);

        const int bottom_y = std::max(185, H - pad - btn_h);
        HWND bottom_btns[] = { add_btn, load_m3u_btn, save_m3u_btn, up_btn, down_btn, rem_btn, clr_btn };
        const int bottom_total_w = 7 * btn_w + 6 * gap;
        x = pad + (inner_w - bottom_total_w) / 2;
        for (HWND b : bottom_btns) {
            MoveWindow(b, x, bottom_y, btn_w, btn_h, TRUE);
            x += btn_w + gap;
        }

        const int list_top = 152;
        const int list_h = std::max(60, bottom_y - 10 - list_top);
        MoveWindow(list_box, pad, list_top, inner_w, list_h, TRUE);
    }
};

static void register_tooltip(AudioPlayer* player, HWND ctrl) {
    if (!player->tooltip_hwnd || !ctrl) return;
    auto it = player->btn_tooltips.find(ctrl);
    const char* tip = (it != player->btn_tooltips.end()) ? it->second.c_str() : "";
    TOOLINFOA ti{};
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = player->hwnd;
    ti.uId = reinterpret_cast<UINT_PTR>(ctrl);
    ti.lpszText = const_cast<char*>(tip);
    SendMessageA(player->tooltip_hwnd, TTM_ADDTOOLA, 0, reinterpret_cast<LPARAM>(&ti));
}

static void show_add_mp3_dialog(AudioPlayer* player) {
    constexpr DWORD BUF_SIZE = 65536;
    std::vector<char> buf(BUF_SIZE, '\0');

    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = player->hwnd;
    ofn.lpstrFilter = "MP3 Files (*.mp3)\0*.mp3\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = BUF_SIZE;
    ofn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    ofn.lpstrTitle = "Add MP3 Files";

    if (!GetOpenFileNameA(&ofn)) return;

    std::vector<std::string> files;
    const char* p = buf.data();
    std::string first(p);
    p += first.size() + 1;

    if (*p == '\0') {
        files.push_back(first);
    } else {
        std::string dir = first;
        if (!dir.empty() && dir.back() != '\\') dir.push_back('\\');
        while (*p != '\0') {
            std::string name(p);
            files.push_back(dir + name);
            p += name.size() + 1;
        }
    }

    if (!files.empty()) {
        player->add_mp3_batch(files, false);
    }
}

static void show_load_m3u_dialog(AudioPlayer* player) {
    char buf[MAX_PATH] = {};
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = player->hwnd;
    ofn.lpstrFilter = "M3U Playlists (*.m3u;*.m3u8)\0*.m3u;*.m3u8\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    ofn.lpstrTitle = "Open M3U Playlist";

    if (GetOpenFileNameA(&ofn)) {
        player->load_m3u(buf);
    }
}

static void show_save_m3u_dialog(AudioPlayer* player) {
    char buf[MAX_PATH] = "playlist.m3u";
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = player->hwnd;
    ofn.lpstrFilter = "M3U Playlists (*.m3u;*.m3u8)\0*.m3u;*.m3u8\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    ofn.lpstrDefExt = "m3u";
    ofn.lpstrTitle = "Save M3U Playlist";

    if (GetSaveFileNameA(&ofn)) {
        std::string path(buf);
        if (path.find('.') == std::string::npos) path += ".m3u";
        player->save_m3u(path);
    }
}

struct TrackbarSubclassData {
    AudioPlayer* player = nullptr;
    bool is_volume = false;
    bool dragging = false;
};

static double trackbar_ratio_from_x(HWND hwnd, int x) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    const int thumb_w = 12;
    const int margin_x = thumb_w / 2 + 2;
    const int usable_w = std::max(1, w - margin_x * 2);
    double ratio = static_cast<double>(x - margin_x) / static_cast<double>(usable_w);
    return std::min(1.0, std::max(0.0, ratio));
}

static void trackbar_preview_time(AudioPlayer* player, double ratio) {
    if (!player || !player->sound_loaded) return;
    ma_uint64 length_frames = player->cached_length_frames;
    if (length_frames == 0) {
        ma_sound_get_length_in_pcm_frames(&player->sound, &length_frames);
    }
    if (length_frames == 0) return;
    ma_uint32 sample_rate = ma_engine_get_sample_rate(&player->engine);
    if (sample_rate == 0) sample_rate = 48000;
    double cur_sec = ratio * (static_cast<double>(length_frames) / static_cast<double>(sample_rate));
    double len_sec = static_cast<double>(length_frames) / static_cast<double>(sample_rate);
    player->set_time_label_if_changed(format_time(cur_sec) + " / " + format_time(len_sec));
}

static LRESULT CALLBACK TrackbarSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
    UINT_PTR uIdSubclass, DWORD_PTR dwRefData)
{
    auto* data = reinterpret_cast<TrackbarSubclassData*>(dwRefData);
    AudioPlayer* player = data ? data->player : nullptr;

    switch (msg) {
    case WM_ERASEBKGND:
        return 1;

    case WM_SIZE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_LBUTTONDOWN: {
        if (!data || !player) break;
        SetFocus(hwnd);
        SetCapture(hwnd);
        data->dragging = true;
        if (!data->is_volume) player->user_seeking = true;

        int x = static_cast<short>(LOWORD(lParam));
        double ratio = trackbar_ratio_from_x(hwnd, x);
        LONG min_val = static_cast<LONG>(SendMessageA(hwnd, TBM_GETRANGEMIN, 0, 0));
        LONG max_val = static_cast<LONG>(SendMessageA(hwnd, TBM_GETRANGEMAX, 0, 0));
        LONG pos = min_val + static_cast<LONG>(std::round(ratio * static_cast<double>(max_val - min_val)));
        SendMessageA(hwnd, TBM_SETPOS, TRUE, pos);

        if (data->is_volume) {
            player->set_volume(static_cast<float>(ratio));
        } else {
            player->last_slider_pos = pos;
            player->seek_cooldown_until = static_cast<double>(GetTickCount()) / 1000.0 + 0.50;
            trackbar_preview_time(player, ratio);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_MOUSEMOVE: {
        if (!data || !data->dragging || !player) break;
        int x = static_cast<short>(LOWORD(lParam));
        double ratio = trackbar_ratio_from_x(hwnd, x);
        LONG min_val = static_cast<LONG>(SendMessageA(hwnd, TBM_GETRANGEMIN, 0, 0));
        LONG max_val = static_cast<LONG>(SendMessageA(hwnd, TBM_GETRANGEMAX, 0, 0));
        LONG pos = min_val + static_cast<LONG>(std::round(ratio * static_cast<double>(max_val - min_val)));
        SendMessageA(hwnd, TBM_SETPOS, TRUE, pos);

        if (data->is_volume) {
            player->set_volume(static_cast<float>(ratio));
        } else {
            player->last_slider_pos = pos;
            player->seek_cooldown_until = static_cast<double>(GetTickCount()) / 1000.0 + 0.50;
            trackbar_preview_time(player, ratio);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED: {
        if (!data || !player) break;
        if (data->dragging) {
            data->dragging = false;
            if (GetCapture() == hwnd) ReleaseCapture();

            LONG min_val = static_cast<LONG>(SendMessageA(hwnd, TBM_GETRANGEMIN, 0, 0));
            LONG max_val = static_cast<LONG>(SendMessageA(hwnd, TBM_GETRANGEMAX, 0, 0));
            LONG pos = static_cast<LONG>(SendMessageA(hwnd, TBM_GETPOS, 0, 0));
            double ratio = (max_val > min_val)
                ? static_cast<double>(pos - min_val) / static_cast<double>(max_val - min_val)
                : 0.0;

            if (data->is_volume) {
                player->set_volume(static_cast<float>(ratio));
            } else {
                player->seek_ratio(ratio);
                player->user_seeking = false;
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_PAINT: {
        if (!player) break;

        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;

        HDC mem = CreateCompatibleDC(hdc);
        HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
        HGDIOBJ old_bmp = SelectObject(mem, bmp);

        ThemePalette p = make_palette(player->dark_mode);

        HBRUSH bg_br = CreateSolidBrush(p.bg);
        FillRect(mem, &rc, bg_br);
        DeleteObject(bg_br);

        LONG min_val = static_cast<LONG>(SendMessageA(hwnd, TBM_GETRANGEMIN, 0, 0));
        LONG max_val = static_cast<LONG>(SendMessageA(hwnd, TBM_GETRANGEMAX, 0, 0));
        LONG pos_val = static_cast<LONG>(SendMessageA(hwnd, TBM_GETPOS, 0, 0));
        double ratio = (max_val > min_val)
            ? static_cast<double>(pos_val - min_val) / static_cast<double>(max_val - min_val)
            : 0.0;
        ratio = std::min(1.0, std::max(0.0, ratio));

        const int thumb_w = 12;
        const int thumb_h = 18;
        const int track_h = 5;
        const int margin_x = thumb_w / 2 + 2;
        const int usable_w = std::max(1, w - margin_x * 2);

        int cy = h / 2;
        int track_left = margin_x;
        int track_right = margin_x + usable_w;
        int thumb_cx = track_left + static_cast<int>(std::round(ratio * usable_w));

        RECT track_rc{ track_left, cy - track_h / 2, track_right, cy + track_h / 2 };
        HBRUSH track_br = CreateSolidBrush(p.panel_bg);
        FillRect(mem, &track_rc, track_br);
        DeleteObject(track_br);

        RECT fill_rc{ track_left, cy - track_h / 2, thumb_cx, cy + track_h / 2 };
        HBRUSH fill_br = CreateSolidBrush(p.accent);
        FillRect(mem, &fill_rc, fill_br);
        DeleteObject(fill_br);

        HPEN border_pen = CreatePen(PS_SOLID, 1, p.border);
        HGDIOBJ old_pen = SelectObject(mem, border_pen);
        HGDIOBJ old_br = SelectObject(mem, GetStockObject(NULL_BRUSH));
        Rectangle(mem, track_rc.left, track_rc.top, track_rc.right, track_rc.bottom);

        bool active = (data && data->dragging) || (GetFocus() == hwnd);
        RECT thumb_rc{
            thumb_cx - thumb_w / 2,
            cy - thumb_h / 2,
            thumb_cx + thumb_w / 2,
            cy + thumb_h / 2
        };
        HBRUSH thumb_br = CreateSolidBrush(active ? p.accent : p.btn_bg);
        FillRect(mem, &thumb_rc, thumb_br);
        DeleteObject(thumb_br);

        HPEN thumb_pen = CreatePen(PS_SOLID, 1, active ? p.fg : p.border);
        SelectObject(mem, thumb_pen);
        RoundRect(mem, thumb_rc.left, thumb_rc.top, thumb_rc.right, thumb_rc.bottom, 5, 5);

        SelectObject(mem, old_br);
        SelectObject(mem, old_pen);
        DeleteObject(border_pen);
        DeleteObject(thumb_pen);

        BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);

        SelectObject(mem, old_bmp);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, TrackbarSubclassProc, uIdSubclass);
        delete data;
        break;
    }

    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* player = reinterpret_cast<AudioPlayer*>(GetWindowLongPtrA(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_NCCREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTA*>(lParam);
        SetWindowLongPtrA(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }

    case WM_CREATE: {
        player = reinterpret_cast<AudioPlayer*>(GetWindowLongPtrA(hwnd, GWLP_USERDATA));
        player->hwnd = hwnd;

        player->ui_font = CreateFontA(
            -14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, "Segoe UI");

        auto make_btn = [&](int id, const char* text) -> HWND {
            HWND h = CreateWindowExA(
                0, "BUTTON", text,
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                0, 0, 40, 32, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                GetModuleHandleA(nullptr), nullptr);
            SendMessageA(h, WM_SETFONT, reinterpret_cast<WPARAM>(player->ui_font), TRUE);
            return h;
        };

        auto make_static = [&](DWORD style, const char* text) -> HWND {
            HWND h = CreateWindowExA(
                0, "STATIC", text,
                WS_CHILD | WS_VISIBLE | style,
                0, 0, 100, 20, hwnd, nullptr,
                GetModuleHandleA(nullptr), nullptr);
            SendMessageA(h, WM_SETFONT, reinterpret_cast<WPARAM>(player->ui_font), TRUE);
            return h;
        };

        player->title_hwnd = make_static(SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX, "No file loaded");
        player->theme_btn = make_btn(IDC_THEME_BTN, "");

        player->pos_slider = CreateWindowExA(
            0, TRACKBAR_CLASSA, "",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS,
            0, 0, 300, 22, hwnd, reinterpret_cast<HMENU>(IDC_POS_SLIDER),
            GetModuleHandleA(nullptr), nullptr);
        SendMessageA(player->pos_slider, TBM_SETRANGE, TRUE, MAKELPARAM(0, 1000));
        SetWindowSubclass(player->pos_slider, TrackbarSubclassProc, 1, reinterpret_cast<DWORD_PTR>(new TrackbarSubclassData{ player, false, false }));

        player->time_hwnd = make_static(SS_RIGHT | SS_CENTERIMAGE, "00:00 / 00:00");

        player->prev_btn = make_btn(IDC_PREV_BTN, "");
        player->play_btn = make_btn(IDC_PLAY_BTN, "");
        player->stop_btn = make_btn(IDC_STOP_BTN, "");
        player->next_btn = make_btn(IDC_NEXT_BTN, "");
        player->shuffle_btn = make_btn(IDC_SHUFFLE_BTN, "");
        player->loop_btn = make_btn(IDC_LOOP_BTN, "");

        player->vol_icon = make_static(SS_CENTERIMAGE, "");
        player->vol_slider = CreateWindowExA(
            0, TRACKBAR_CLASSA, "",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS,
            0, 0, 300, 22, hwnd, reinterpret_cast<HMENU>(IDC_VOL_SLIDER),
            GetModuleHandleA(nullptr), nullptr);
        SendMessageA(player->vol_slider, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
        SendMessageA(player->vol_slider, TBM_SETPOS, TRUE, 80);
        SetWindowSubclass(player->vol_slider, TrackbarSubclassProc, 2, reinterpret_cast<DWORD_PTR>(new TrackbarSubclassData{ player, true, false }));
        player->vol_text = make_static(SS_RIGHT | SS_CENTERIMAGE, "80%");

        player->list_box = CreateWindowExA(
            WS_EX_CLIENTEDGE, "LISTBOX", "",
            WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP |
            LBS_EXTENDEDSEL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_HASSTRINGS | LBS_OWNERDRAWFIXED,
            0, 0, 400, 160, hwnd, reinterpret_cast<HMENU>(IDC_LISTBOX),
            GetModuleHandleA(nullptr), nullptr);
        SendMessageA(player->list_box, WM_SETFONT, reinterpret_cast<WPARAM>(player->ui_font), TRUE);
        SendMessageA(player->list_box, LB_SETITEMHEIGHT, 0, 22);

        player->add_btn = make_btn(IDC_ADD_BTN, "");
        player->load_m3u_btn = make_btn(IDC_LOAD_M3U_BTN, "");
        player->save_m3u_btn = make_btn(IDC_SAVE_M3U_BTN, "");
        player->up_btn = make_btn(IDC_UP_BTN, "");
        player->down_btn = make_btn(IDC_DOWN_BTN, "");
        player->rem_btn = make_btn(IDC_REM_BTN, "");
        player->clr_btn = make_btn(IDC_CLR_BTN, "");

        player->tooltip_hwnd = CreateWindowExA(
            WS_EX_TOPMOST, TOOLTIPS_CLASSA, nullptr,
            WS_POPUP | TTS_ALWAYSTIP,
            CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
            hwnd, nullptr, GetModuleHandleA(nullptr), nullptr);

        player->apply_theme(player->dark_mode, false);

        HWND tip_targets[] = {
            player->theme_btn, player->prev_btn, player->play_btn, player->stop_btn,
            player->next_btn, player->shuffle_btn, player->loop_btn, player->vol_icon,
            player->add_btn, player->load_m3u_btn, player->save_m3u_btn,
            player->up_btn, player->down_btn, player->rem_btn, player->clr_btn
        };
        for (HWND h : tip_targets) register_tooltip(player, h);

        RECT rc{};
        GetClientRect(hwnd, &rc);
        player->layout_controls(rc.right - rc.left, rc.bottom - rc.top);

        SetTimer(hwnd, TIMER_TICK_ID, TIMER_TICK_MS, nullptr);
        return 0;
    }

    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        mmi->ptMinTrackSize.x = 420;
        mmi->ptMinTrackSize.y = 260;
        return 0;
    }

    case WM_SIZE:
        if (player) {
            player->layout_controls(LOWORD(lParam), HIWORD(lParam));
        }
        return 0;

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORLISTBOX: {
        if (!player) break;
        HDC hdc = reinterpret_cast<HDC>(wParam);
        HWND ctrl = reinterpret_cast<HWND>(lParam);
        ThemePalette p = make_palette(player->dark_mode);
        SetTextColor(hdc, p.fg);
        if (ctrl == player->list_box) {
            SetBkColor(hdc, p.list_bg);
            return reinterpret_cast<LRESULT>(player->list_brush);
        }
        if (ctrl == player->title_hwnd) {
            SetBkColor(hdc, p.panel_bg);
            return reinterpret_cast<LRESULT>(player->panel_brush);
        }
        SetBkColor(hdc, p.bg);
        return reinterpret_cast<LRESULT>(player->bg_brush);
    }

    case WM_ERASEBKGND: {
        if (!player || !player->bg_brush) break;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        FillRect(reinterpret_cast<HDC>(wParam), &rc, player->bg_brush);
        return 1;
    }

    case WM_DRAWITEM: {
        if (!player) break;
        auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        ThemePalette p = make_palette(player->dark_mode);

        if (dis->CtlType == ODT_BUTTON) {
            bool pressed = (dis->itemState & ODS_SELECTED) != 0;
            bool focused = (dis->itemState & ODS_FOCUS) != 0;
            COLORREF fill = pressed ? p.accent : p.btn_bg;
            HBRUSH br = CreateSolidBrush(fill);
            FillRect(dis->hDC, &dis->rcItem, br);
            DeleteObject(br);

            HPEN pen = CreatePen(PS_SOLID, 1, focused ? p.accent : p.border);
            HGDIOBJ old_pen = SelectObject(dis->hDC, pen);
            HGDIOBJ old_br = SelectObject(dis->hDC, GetStockObject(NULL_BRUSH));
            Rectangle(dis->hDC, dis->rcItem.left, dis->rcItem.top, dis->rcItem.right, dis->rcItem.bottom);
            SelectObject(dis->hDC, old_br);
            SelectObject(dis->hDC, old_pen);
            DeleteObject(pen);

            auto it = player->btn_bitmaps.find(dis->hwndItem);
            if (it != player->btn_bitmaps.end() && it->second) {
                HDC mem = CreateCompatibleDC(dis->hDC);
                HGDIOBJ old_bm = SelectObject(mem, it->second);
                int w = dis->rcItem.right - dis->rcItem.left;
                int h = dis->rcItem.bottom - dis->rcItem.top;
                int x = dis->rcItem.left + (w - ButtonIconBank::ICON_SIZE) / 2;
                int y = dis->rcItem.top + (h - ButtonIconBank::ICON_SIZE) / 2;

                BLENDFUNCTION bf{};
                bf.BlendOp = AC_SRC_OVER;
                bf.SourceConstantAlpha = 255;
                bf.AlphaFormat = AC_SRC_ALPHA;
                AlphaBlend(dis->hDC, x, y, ButtonIconBank::ICON_SIZE, ButtonIconBank::ICON_SIZE,
                           mem, 0, 0, ButtonIconBank::ICON_SIZE, ButtonIconBank::ICON_SIZE, bf);

                SelectObject(mem, old_bm);
                DeleteDC(mem);
            }
            return TRUE;
        }

        if (dis->CtlType == ODT_LISTBOX && static_cast<int>(dis->itemID) >= 0) {
            int idx = static_cast<int>(dis->itemID);
            bool selected = (dis->itemState & ODS_SELECTED) != 0;
            bool current = (idx == player->current_index);

            COLORREF bg = selected ? p.accent : (current ? p.panel_bg : p.list_bg);
            COLORREF fg = selected ? RGB(255, 255, 255) : p.fg;

            HBRUSH br = CreateSolidBrush(bg);
            FillRect(dis->hDC, &dis->rcItem, br);
            DeleteObject(br);

            char text[512] = {};
            SendMessageA(dis->hwndItem, LB_GETTEXT, idx, reinterpret_cast<LPARAM>(text));

            HGDIOBJ old_font = player->ui_font ? SelectObject(dis->hDC, player->ui_font) : nullptr;
            SetBkMode(dis->hDC, TRANSPARENT);
            SetTextColor(dis->hDC, fg);
            RECT tr = dis->rcItem;
            tr.left += 8;
            tr.right -= 6;
            DrawTextA(dis->hDC, text, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            if (old_font) SelectObject(dis->hDC, old_font);
            return TRUE;
        }
        break;
    }

    case WM_HSCROLL: {
        if (!player) break;
        HWND ctrl = reinterpret_cast<HWND>(lParam);
        UINT code = LOWORD(wParam);

        if (ctrl == player->pos_slider) {
            if (!player->user_seeking && code == TB_ENDTRACK) {
                LRESULT pos = SendMessageA(player->pos_slider, TBM_GETPOS, 0, 0);
                player->seek_ratio(static_cast<double>(pos) / 1000.0);
            }
            InvalidateRect(ctrl, nullptr, FALSE);
            return 0;
        }
        if (ctrl == player->vol_slider) {
            player->set_volume(player->get_volume_value());
            InvalidateRect(ctrl, nullptr, FALSE);
            return 0;
        }
        break;
    }

    case WM_COMMAND: {
        if (!player) break;
        int id = LOWORD(wParam);
        int code = HIWORD(wParam);

        if (id == IDC_LISTBOX && code == LBN_DBLCLK) {
            int idx = static_cast<int>(SendMessageA(player->list_box, LB_GETCURSEL, 0, 0));
            if (idx >= 0) player->play_index(idx);
            return 0;
        }

        switch (id) {
        case IDC_THEME_BTN:    player->apply_theme(!player->dark_mode, true); break;
        case IDC_PREV_BTN:     player->prev_track(); break;
        case IDC_PLAY_BTN:     player->toggle_play(); break;
        case IDC_STOP_BTN:     player->stop(); break;
        case IDC_NEXT_BTN:     player->next_track(true); break;
        case IDC_SHUFFLE_BTN:  player->toggle_shuffle(); break;
        case IDC_LOOP_BTN:     player->cycle_loop_mode(); break;
        case IDC_ADD_BTN:      show_add_mp3_dialog(player); break;
        case IDC_LOAD_M3U_BTN: show_load_m3u_dialog(player); break;
        case IDC_SAVE_M3U_BTN: show_save_m3u_dialog(player); break;
        case IDC_UP_BTN:       player->move_selected(-1); break;
        case IDC_DOWN_BTN:     player->move_selected(1); break;
        case IDC_REM_BTN:      player->remove_selected(); break;
        case IDC_CLR_BTN:      player->clear_playlist(); break;
        default: break;
        }
        return 0;
    }

    case WM_TIMER:
        if (wParam == TIMER_TICK_ID && player) {
            player->update_position_ui();
            return 0;
        }
        break;

    case WM_DESTROY:
        KillTimer(hwnd, TIMER_TICK_ID);
        if (player) player->write_status_value("Nothing", true);
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

} // namespace

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int nCmdShow) {
    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_BAR_CLASSES;
    InitCommonControlsEx(&icc);

    PlayerConfig cfg = load_config();
    AudioPlayer player;
    player.dark_mode = cfg.dark_mode;

    WNDCLASSEXA wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
    wc.lpszClassName = "BmpWin32PlayerClass";
    RegisterClassExA(&wc);

    HWND hwnd = CreateWindowExA(
        0, wc.lpszClassName, "BMP Mp3 Player",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT, 460, 370,
        nullptr, nullptr, hInstance, &player);

    if (!hwnd) return 1;

    SetWindowTextA(hwnd, "BMP Mp3 Player");
    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageA(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_SPACE && GetFocus() != player.list_box) {
            player.toggle_play();
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }

    return static_cast<int>(msg.wParam);
}
