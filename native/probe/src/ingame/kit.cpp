// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// The in-game overlay's shared kit (kit.h). Nunito is embedded (OFL, fonts.c); the icons are the launcher's
// Themes/Icons.xaml paths, stroked or filled here. Ported from Infinity's overlay (overlay/src/v4/kit_v4.cpp).
#include "kit.h"

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>

#include "imgui_internal.h" // ImTextCharFromUtf8

extern "C" {
extern const unsigned char mkwmp_font_regular[], mkwmp_font_semibold[], mkwmp_font_bold[], mkwmp_font_extrabold[];
extern const size_t mkwmp_font_regular_size, mkwmp_font_semibold_size, mkwmp_font_bold_size, mkwmp_font_extrabold_size;
}

namespace mkwmp::ov {

// ---------------------------------------------------------------- the look

ImU32 Col(uint32_t argb, float alpha) {
    const float a = static_cast<float>(argb >> 24) * (alpha < 0 ? 0 : alpha > 1 ? 1 : alpha);
    return IM_COL32((argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF, static_cast<int>(a + 0.5f));
}

ImVec2 Measure(ImFont *font, float em, float s, const char *text, const char *end) {
    return font->CalcTextSizeA(Px(em, s), FLT_MAX, 0, text, end);
}

std::vector<std::pair<const char *, const char *>> Wrap(ImFont *font, float size, const std::string &text, float width) {
    std::vector<std::pair<const char *, const char *>> lines;
    const char *at = text.c_str(), *end = at + text.size();
    const float scale = size / font->FontSize;
    // each paragraph (a line break of the text) on lines of its own; ImGui's word wrap does not break at '\n' itself
    while (at <= end) {
        const char *para_end = static_cast<const char *>(memchr(at, '\n', static_cast<size_t>(end - at)));
        if (!para_end) para_end = end;
        if (para_end == at) lines.emplace_back(at, at); // an empty paragraph: an empty line
        while (at < para_end) {
            const char *cut = font->CalcWordWrapPositionA(scale, at, para_end, width);
            if (cut <= at) cut = at + 1; // a glyph wider than the line: one per line
            const char *line_end = cut;
            while (line_end > at && line_end[-1] == ' ') --line_end;
            lines.emplace_back(at, line_end);
            at = cut;
            while (at < para_end && *at == ' ') ++at;
        }
        if (para_end == end) break;
        at = para_end + 1;
    }
    if (lines.empty()) lines.emplace_back(text.c_str(), text.c_str());
    return lines;
}

std::string Trim(ImFont *font, float size, const std::string &text, float width) {
    if (font->CalcTextSizeA(size, FLT_MAX, 0, text.c_str()).x <= width) return text;
    std::string cut = text;
    while (!cut.empty()) {
        size_t n = cut.size() - 1;
        while (n > 0 && (static_cast<unsigned char>(cut[n]) & 0xC0) == 0x80) --n;
        cut.resize(n);
        const std::string shown = cut + "\xE2\x80\xA6";
        if (font->CalcTextSizeA(size, FLT_MAX, 0, shown.c_str()).x <= width) return shown;
    }
    return "\xE2\x80\xA6";
}

// ---------------------------------------------------------------- the icons (Themes/Icons.xaml: 24 x 24, stroked 2, round)
namespace {

struct SubPath {
    std::vector<ImVec2> points;
    std::vector<bool> corner; // a vertex of a line command (gets a round join), not a point of a curve
    bool closed = false;
};

std::vector<SubPath> ParsePath(const char *d) {
    std::vector<SubPath> paths;
    ImVec2 at(0, 0), start(0, 0);
    char command = 0;
    auto number = [&d]() {
        while (*d == ' ' || *d == ',') ++d;
        char *stop = nullptr;
        const float v = strtof(d, &stop);
        d = stop;
        return v;
    };
    auto add = [&paths](ImVec2 p, bool corner) {
        paths.back().points.push_back(p);
        paths.back().corner.push_back(corner);
    };
    while (*d) {
        while (*d == ' ' || *d == ',') ++d;
        if (!*d) break;
        if ((*d >= 'A' && *d <= 'Z')) command = *d++;
        switch (command) {
        case 'M': {
            const float x = number(), y = number();
            at = start = ImVec2(x, y);
            paths.push_back({});
            add(at, true);
            command = 'L';
            break;
        }
        case 'L': { const float x = number(), y = number(); at = ImVec2(x, y); add(at, true); break; }
        case 'H': at.x = number(); add(at, true); break;
        case 'V': at.y = number(); add(at, true); break;
        case 'C': {
            const float x1 = number(), y1 = number(), x2 = number(), y2 = number(), x = number(), y = number();
            const ImVec2 p0 = at;
            for (int i = 1; i <= 16; ++i) {
                const float t = i / 16.0f, u = 1 - t;
                add(ImVec2(u * u * u * p0.x + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x,
                           u * u * u * p0.y + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y), i == 16);
            }
            at = ImVec2(x, y);
            break;
        }
        case 'A': { // SVG's endpoint arc (circular here: rx == ry, no rotation)
            float r = number();
            number(); // ry (== rx in these icons)
            number(); // the rotation (0)
            const bool large = number() != 0, sweep = number() != 0;
            const float x2 = number(), y2 = number();
            const float x1 = at.x, y1 = at.y;
            const float hx = (x1 - x2) / 2, hy = (y1 - y2) / 2;
            const float lambda = (hx * hx + hy * hy) / (r * r);
            if (lambda > 1) r *= std::sqrt(lambda);
            const float num = r * r * r * r - r * r * hy * hy - r * r * hx * hx, den = r * r * hy * hy + r * r * hx * hx;
            const float coef = (large != sweep ? 1.0f : -1.0f) * std::sqrt(std::max(0.0f, den > 0 ? num / den : 0.0f));
            const float cxp = coef * hy, cyp = -coef * hx;
            const float cx = cxp + (x1 + x2) / 2, cy = cyp + (y1 + y2) / 2;
            const float a1 = std::atan2((hy - cyp) / r, (hx - cxp) / r);
            float da = std::atan2((-hy - cyp) / r, (-hx - cxp) / r) - a1;
            const float pi = 3.14159265f;
            if (!sweep && da > 0) da -= 2 * pi;
            if (sweep && da < 0) da += 2 * pi;
            const int steps = std::max(8, static_cast<int>(std::fabs(da) / (pi / 24)));
            for (int i = 1; i <= steps; ++i) {
                const float a = a1 + da * static_cast<float>(i) / static_cast<float>(steps);
                add(ImVec2(cx + r * std::cos(a), cy + r * std::sin(a)), i == steps);
            }
            at = ImVec2(x2, y2);
            break;
        }
        case 'Z':
            if (!paths.empty()) {
                paths.back().closed = true;
                auto &p = paths.back().points;
                if (p.size() > 1 && std::fabs(p.back().x - start.x) < 1e-3f && std::fabs(p.back().y - start.y) < 1e-3f) {
                    p.pop_back();
                    paths.back().corner.pop_back();
                }
            }
            at = start;
            command = 0;
            break;
        default: ++d; break; // not in these icons
        }
    }
    return paths;
}

struct Icon {
    const char *name;
    const char *path;
    std::vector<SubPath> parsed;
};

Icon g_icons[] = {
    {"info", "M3,12 A9,9 0 1 0 21,12 A9,9 0 1 0 3,12 Z M12,11 V17 M12,7.4 L12,7.5", {}},
    {"check", "M4.5,12.5 L10,18 L19.5,6.5", {}},
    {"warning", "M12,3.5 L22,20.5 H2 Z M12,10 V15 M12,17.7 L12,17.8", {}},
    {"error", "M3,12 A9,9 0 1 0 21,12 A9,9 0 1 0 3,12 Z M9,9 L15,15 M15,9 L9,15", {}},
    {"friends", "M5.5,7.5 A3.5,3.5 0 1 0 12.5,7.5 A3.5,3.5 0 1 0 5.5,7.5 Z M2.5,20 C2.5,16 5.5,14 9,14 C12.5,14 15.5,16 15.5,20 "
                "M15.5,4.3 A3.5,3.5 0 0 1 15.5,10.7 M17.5,14.3 C19.8,15 21.5,17 21.5,20", {}},
    {"download", "M12,3.5 V15 M7,10.5 L12,15.5 L17,10.5 M4,20 H20", {}},
    {"play", "M8,5 L19,12 L8,19 Z", {}},
    {"userPlus", "M5.5,8 A3.5,3.5 0 1 0 12.5,8 A3.5,3.5 0 1 0 5.5,8 Z M2.5,20 C2.5,16 5.5,14.5 9,14.5 C12.5,14.5 15.5,16 15.5,20 M19,8 V14 M16,11 H22", {}},
    {"micOff", "M12,3 A3,3 0 0 1 15,6 V11 A3,3 0 0 1 9,11 V6 A3,3 0 0 1 12,3 Z M5.5,11 A6.5,6.5 0 0 0 18.5,11 M12,17.5 V21 M8.5,21 H15.5 M4,3.5 L20,20.5", {}},
    {"gamepad", "M7,7 H17 A5,5 0 0 1 22,12 V15 A3,3 0 0 1 16.6,16.8 L15.4,15 H8.6 L7.4,16.8 A3,3 0 0 1 2,15 V12 A5,5 0 0 1 7,7 Z M7.5,10 V13 M6,11.5 H9 "
                "M15.5,10.6 L15.5,10.7 M17.8,12.6 L17.8,12.7", {}},
    {"headset", "M4.5,14 V12 A7.5,7.5 0 0 1 19.5,12 V14 M4.5,13.5 H7 V19 H5.5 A1,1 0 0 1 4.5,18 Z M19.5,13.5 H17 V19 H18.5 A1,1 0 0 0 19.5,18 Z", {}},
    {"settings", "M10.66,2.49 L13.34,2.49 L13.86,5.05 L15.6,5.76 L17.78,4.33 L19.67,6.22 L18.24,8.4 L18.95,10.14 L21.51,10.66 L21.51,13.34 L18.95,13.86 "
                 "L18.24,15.6 L19.67,17.78 L17.78,19.67 L15.6,18.24 L13.86,18.95 L13.34,21.51 L10.66,21.51 L10.14,18.95 L8.4,18.24 L6.22,19.67 L4.33,17.78 "
                 "L5.76,15.6 L5.05,13.86 L2.49,13.34 L2.49,10.66 L5.05,10.14 L5.76,8.4 L4.33,6.22 L6.22,4.33 L8.4,5.76 L10.14,5.05 Z M8.8,12 A3.2,3.2 0 1 0 15.2,12 "
                 "A3.2,3.2 0 1 0 8.8,12 Z", {}},
    {"power", "M12,3 V12 M7,5.8 A8,8 0 1 0 17,5.8", {}},
    {"refresh", "M20,12 A8,8 0 1 1 17.6,6.3 M18.5,2.8 V7 H14.3", {}},
    {"globe", "M3,12 A9,9 0 1 0 21,12 A9,9 0 1 0 3,12 Z M3,12 H21 M12,3 C8.5,6 8.5,18 12,21 M12,3 C15.5,6 15.5,18 12,21", {}},
    {"signal", "M2.5,9.5 A13.5,13.5 0 0 1 21.5,9.5 M5.8,13 A8.8,8.8 0 0 1 18.2,13 M9,16.5 A4.3,4.3 0 0 1 15,16.5 M12,20 L12,20.1", {}},
    {"chevronRight", "M9,5 L16,12 L9,19", {}},
    {"close", "M5,5 L19,19 M19,5 L5,19", {}},
    {"plus", "M12,5 V19 M5,12 H19", {}},
    {"menu", "M4,7 H20 M4,12 H20 M4,17 H20", {}},
    {"flag", "M5,21.5 V3.5 M5,4.5 H19 L16,9 L19,13.5 H5", {}},
    {"search", "M4,10.5 A6.5,6.5 0 1 0 17,10.5 A6.5,6.5 0 1 0 4,10.5 Z M15.5,15.5 L21,21", {}},
    {"user", "M8,8 A4,4 0 1 0 16,8 A4,4 0 1 0 8,8 Z M4,21 C4,16.5 7.5,14.5 12,14.5 C16.5,14.5 20,16.5 20,21", {}},
    {"trash", "M4,6.5 H20 M9,6.5 V4 H15 V6.5 M6,6.5 L7,20.5 H17 L18,6.5 M10,10.5 V16.5 M14,10.5 V16.5", {}},
    {"exit", "M14,4 H19.5 V20 H14 M4,12 H15 M8,8 L4,12 L8,16", {}},
    {"lock", "M6,10.5 H18 A1.5,1.5 0 0 1 19.5,12 V19.5 A1.5,1.5 0 0 1 18,21 H6 A1.5,1.5 0 0 1 4.5,19.5 V12 A1.5,1.5 0 0 1 6,10.5 Z M8,10.5 V7.5 A4,4 0 0 1 16,7.5 V10.5", {}},
    {"block", "M3,12 A9,9 0 1 0 21,12 A9,9 0 1 0 3,12 Z M5.6,5.6 L18.4,18.4", {}},
    {"keyboard", "M3.5,6 H20.5 A1.5,1.5 0 0 1 22,7.5 V16.5 A1.5,1.5 0 0 1 20.5,18 H3.5 A1.5,1.5 0 0 1 2,16.5 V7.5 A1.5,1.5 0 0 1 3.5,6 Z M6,10 H6.1 "
                 "M9.9,10 H10 M13.9,10 H14 M17.9,10 H18 M7.5,14 H16.5", {}},
    // MKWMP's own (not in Infinity's set): two sheets, for Copy Report
    {"copy", "M9,8.5 H19.5 V20.5 H9 Z M5.5,15.5 H4.5 V3.5 H15 V5", {}},
    // the launcher's, for the runtime's settings tabs (Icons.xaml: Monitor, Card, Volume, Program, Shield)
    {"monitor", "M4,4.5 H20 A1.5,1.5 0 0 1 21.5,6 V15 A1.5,1.5 0 0 1 20,16.5 H4 A1.5,1.5 0 0 1 2.5,15 V6 A1.5,1.5 0 0 1 4,4.5 Z M12,16.5 V20 M8,20 H16", {}},
    {"card", "M7,3 H14.5 L18.5,7 V19.5 A1.5,1.5 0 0 1 17,21 H7 A1.5,1.5 0 0 1 5.5,19.5 V4.5 A1.5,1.5 0 0 1 7,3 Z M9,6.5 V10 M12,6.5 V10 M15,8 V10", {}},
    {"volume", "M3,9.5 H7 L12,5 V19 L7,14.5 H3 Z M15.5,9 A4.5,4.5 0 0 1 15.5,15 M18,6 A8.5,8.5 0 0 1 18,18", {}},
    {"program", "M4,4.5 H20 A1.5,1.5 0 0 1 21.5,6 V18 A1.5,1.5 0 0 1 20,19.5 H4 A1.5,1.5 0 0 1 2.5,18 V6 A1.5,1.5 0 0 1 4,4.5 Z M2.5,8.5 H21.5 "
                "M7,12 L10,14.25 L7,16.5 M12.5,16.5 H16.5", {}},
    {"shield", "M12,3 L20,6 V11.5 C20,16.5 16.5,19.8 12,21.5 C7.5,19.8 4,16.5 4,11.5 V6 Z", {}},
    // the launcher's icons of its game-settings categories (RecompSettings.cs: Screen Fullscreen, Graphics Star)
    {"fullscreen", "M4,9 V4 H9 M15,4 H20 V9 M20,15 V20 H15 M9,20 H4 V15", {}},
    {"star", "M12,2.5 L14.47,8.6 L21.04,9.06 L15.99,13.3 L17.58,19.69 L12,16.2 L6.42,19.69 L8.01,13.3 L2.96,9.06 L9.53,8.6 Z", {}},
    // the on-screen keyboard's (Icons.xaml: Shift, Backspace)
    {"shift", "M12,3.5 L20.5,12.5 H16 V20 H8 V12.5 H3.5 Z", {}},
    {"backspace", "M8.5,5 H20 A1.5,1.5 0 0 1 21.5,6.5 V17.5 A1.5,1.5 0 0 1 20,19 H8.5 L2.5,12 Z M11,9.5 L16,14.5 M16,9.5 L11,14.5", {}},
    // solid ones (IconFill.*): the first figure is the shape, the others are its holes
    {"fill.gamepad", "M7,5.5 H17 C20,5.5 21.6,8 22.1,11.5 L22.9,16.8 C23.2,19.4 20.4,20.6 18.9,18.7 L16.7,16 H7.3 L5.1,18.7 C3.6,20.6 0.8,19.4 1.1,16.8 "
                     "L1.9,11.5 C2.4,8 4,5.5 7,5.5 Z M6.6,8.4 H8.4 V9.8 H9.8 V11.6 H8.4 V13 H6.6 V11.6 H5.2 V9.8 H6.6 Z M15.6,9.2 A0.95,0.95 0 1 0 17.5,9.2 "
                     "A0.95,0.95 0 1 0 15.6,9.2 Z M17.5,10.7 A0.95,0.95 0 1 0 19.4,10.7 A0.95,0.95 0 1 0 17.5,10.7 Z M13.7,10.7 A0.95,0.95 0 1 0 15.6,10.7 "
                     "A0.95,0.95 0 1 0 13.7,10.7 Z M15.6,12.2 A0.95,0.95 0 1 0 17.5,12.2 A0.95,0.95 0 1 0 15.6,12.2 Z", {}},
};

Icon *FindIcon(const std::string &name) {
    for (auto &i : g_icons)
        if (name == i.name) {
            if (i.parsed.empty()) i.parsed = ParsePath(i.path);
            return &i;
        }
    return nullptr;
}

} // namespace

void DrawIcon(ImDrawList *dl, const std::string &name, ImVec2 origin, float size, ImU32 color, float thickness) {
    Icon *icon = FindIcon(name);
    if (!icon) icon = FindIcon("info");
    const float k = size / 24.0f, w = thickness * k;
    for (const SubPath &p : icon->parsed) {
        if (p.points.empty()) continue;
        for (const ImVec2 &q : p.points) dl->PathLineTo(ImVec2(origin.x + q.x * k, origin.y + q.y * k));
        dl->PathStroke(color, p.closed ? ImDrawFlags_Closed : ImDrawFlags_None, w);
        for (size_t i = 0; i < p.points.size(); ++i) {
            const bool end = !p.closed && (i == 0 || i + 1 == p.points.size());
            if (end || p.corner[i]) dl->AddCircleFilled(ImVec2(origin.x + p.points[i].x * k, origin.y + p.points[i].y * k), w / 2, color, 12);
        }
    }
}

void FillIcon(ImDrawList *dl, const std::string &name, ImVec2 origin, float size, ImU32 color, ImU32 hole) {
    Icon *icon = FindIcon(name);
    if (!icon) return;
    const float k = size / 24.0f;
    bool first = true;
    for (const SubPath &p : icon->parsed) {
        if (p.points.size() < 3) continue;
        std::vector<ImVec2> points;
        points.reserve(p.points.size());
        for (const ImVec2 &q : p.points) points.emplace_back(origin.x + q.x * k, origin.y + q.y * k);
        dl->AddConcavePolyFilled(points.data(), static_cast<int>(points.size()), first ? color : hole);
        first = false;
    }
}

// ---------------------------------------------------------------- the fonts
namespace {

FontSet *g_fonts = nullptr; // the present thread's
const ToastFonts g_no_fonts;

struct Embedded {
    const unsigned char *data;
    size_t size;
};

Embedded FontOf(Weight w) {
    switch (w) {
    case Weight::Regular: return {mkwmp_font_regular, mkwmp_font_regular_size};
    case Weight::SemiBold: return {mkwmp_font_semibold, mkwmp_font_semibold_size};
    case Weight::Bold: return {mkwmp_font_bold, mkwmp_font_bold_size};
    default: return {mkwmp_font_extrabold, mkwmp_font_extrabold_size};
    }
}

ImFont *EmbeddedFont(FontSet &set, Weight weight, float size, const ImWchar *ranges) {
    const Embedded e = FontOf(weight);
    if (!e.data || e.size < 1024) {
        set.nunito = false;
        return set.atlas->AddFontDefault();
    }
    ImFontConfig config;
    config.FontDataOwnedByAtlas = false; // the mod's own bytes
    config.OversampleH = 1;              // baked at the size drawn, snapped to pixels: as sharp, and a quarter of the memory
    config.OversampleV = 1;
    config.PixelSnapH = true;
    ImFont *font = set.atlas->AddFontFromMemoryTTF(const_cast<unsigned char *>(e.data), static_cast<int>(e.size), size, &config, ranges);
    if (!font) {
        set.nunito = false;
        return set.atlas->AddFontDefault();
    }
    return font;
}

// ---- the glyphs Nunito has not (NoteGlyphs)
enum Script : unsigned { kHangul = 1, kKana = 2, kHan = 4, kThai = 8 };

unsigned ScriptOf(unsigned c) {
    if (c >= 0x0E00 && c <= 0x0E7F) return kThai;
    if ((c >= 0x1100 && c <= 0x11FF) || (c >= 0x3130 && c <= 0x318F) || (c >= 0xA960 && c <= 0xA97F) || (c >= 0xAC00 && c <= 0xD7AF))
        return kHangul;
    if ((c >= 0x3040 && c <= 0x30FF) || (c >= 0x31F0 && c <= 0x31FF) || (c >= 0xFF65 && c <= 0xFF9F)) return kKana;
    if ((c >= 0x2E80 && c <= 0x303F) || (c >= 0x3190 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE4F) ||
        (c >= 0xFF00 && c <= 0xFFEF))
        return kHan; // the CJK punctuation, ideographs and full-width forms
    return 0;
}

using SizeKey = std::pair<int, int>; // a bake's weight, and its em in hundredths
SizeKey KeyOf(Weight w, float em) { return {static_cast<int>(w), static_cast<int>(std::lround(em * 100))}; }

constexpr size_t kMaxForeign = 6000; // every size together: bounds the atlas (a lobby of Chinese names stays well inside)

std::mutex g_foreign_lock;
std::map<SizeKey, std::vector<ImWchar>> g_foreign; // under g_foreign_lock: per size, the glyphs the next bake adds
size_t g_foreign_count = 0;                        // under g_foreign_lock
std::atomic<uint32_t> g_foreign_gen{0};
std::map<SizeKey, std::vector<uint8_t>> g_noted;   // the present thread's: per size, a bit per BMP code point already noted

// One bake's system fonts: read once, kept until the atlas is built (they are not the atlas's: freed with this).
struct Foreign {
    std::map<SizeKey, std::vector<ImWchar>> wanted;
    std::vector<std::vector<unsigned char>> files;
    std::deque<std::vector<ImWchar>> ranges; // the atlas reads them at Build: a deque keeps each where it is
    int glyphs = 0;
    std::string from;
};

bool ReadFile(const std::string &path, std::vector<unsigned char> &out) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    bool ok = false;
    if (std::fseek(f, 0, SEEK_END) == 0) {
        const long size = std::ftell(f);
        if (size > 1024 && size < (64L << 20) && std::fseek(f, 0, SEEK_SET) == 0) {
            out.resize(static_cast<size_t>(size));
            ok = std::fread(out.data(), 1, out.size(), f) == out.size();
        }
    }
    std::fclose(f);
    if (!ok) out.clear();
    return ok;
}

// The first font of `names` that can be read, from Windows' fonts or (Linux, Proton through Z:) Noto's.
void AddSystemFont(Foreign &f, std::initializer_list<const char *> names) {
    std::vector<std::string> paths;
#ifdef _WIN32
    const char *windir = std::getenv("WINDIR");
    const std::string fonts = std::string(windir && *windir ? windir : "C:\\Windows") + "\\Fonts\\";
    const char *roots[] = {"Z:/usr/share/fonts/"};
#else
    const std::string fonts;
    const char *roots[] = {"/usr/share/fonts/"};
#endif
    for (const char *name : names) {
        if (name[0] == '/') { // a Linux font: under the roots
            for (const char *root : roots) paths.push_back(std::string(root) + (name + 1));
        } else if (!fonts.empty()) {
            paths.push_back(fonts + name);
        }
    }
    for (const std::string &path : paths) {
        const size_t slash = path.find_last_of("\\/");
        const std::string file = path.substr(slash == std::string::npos ? 0 : slash + 1);
        if (f.from.find(file) != std::string::npos) return; // that very font is in already
        std::vector<unsigned char> bytes;
        if (!ReadFile(path, bytes)) continue;
        f.files.push_back(std::move(bytes));
        f.from += (f.from.empty() ? "" : ", ") + file;
        return;
    }
}

Foreign SystemFonts() {
    Foreign f;
    {
        std::lock_guard<std::mutex> lock(g_foreign_lock);
        f.wanted = g_foreign;
    }
    unsigned scripts = 0;
    for (const auto &size : f.wanted)
        for (ImWchar c : size.second) scripts |= ScriptOf(c);
    if (!scripts) return f;
    // in order: the first font that has a glyph draws it (Korean's Hanja from Malgun, Japanese kanji from Yu Gothic)
    const auto noto = {"/noto-cjk/NotoSansCJK-Regular.ttc", "/opentype/noto/NotoSansCJK-Regular.ttc",
                       "/google-noto-cjk/NotoSansCJK-Regular.ttc", "/noto/NotoSansCJK-Regular.ttc"};
    if (scripts & kHangul) AddSystemFont(f, {"malgun.ttf", "gulim.ttc"});
    if (scripts & kKana) AddSystemFont(f, {"YuGothR.ttc", "meiryo.ttc", "msgothic.ttc"});
    if (scripts & kHan) AddSystemFont(f, {"msyh.ttc", "simsun.ttc", "YuGothR.ttc", "meiryo.ttc", "malgun.ttf"});
    if (scripts & (kHangul | kKana | kHan)) AddSystemFont(f, noto); // Proton, Linux: or what the above lack
    if (scripts & kThai)
        AddSystemFont(f, {"LeelawUI.ttf", "leelawui.ttf", "tahoma.ttf", "/noto/NotoSansThai-Regular.ttf",
                          "/truetype/noto/NotoSansThai-Regular.ttf", "/google-noto/NotoSansThai-Regular.ttf"});
    return f;
}

// Into the font just added (MergeMode merges into the last one): the glyphs noted for its size, from the system's fonts.
void MergeForeign(ImFontAtlas *atlas, Foreign &f, Weight weight, float em, float px) {
    if (f.files.empty()) return;
    const auto it = f.wanted.find(KeyOf(weight, em));
    if (it == f.wanted.end() || it->second.empty()) return;
    std::vector<ImWchar> glyphs = it->second;
    std::sort(glyphs.begin(), glyphs.end());
    glyphs.erase(std::unique(glyphs.begin(), glyphs.end()), glyphs.end());
    std::vector<ImWchar> &r = f.ranges.emplace_back();
    for (ImWchar c : glyphs) {
        if (!r.empty() && r.back() + 1 == c) r.back() = c;
        else r.push_back(c), r.push_back(c);
    }
    r.push_back(0);
    for (std::vector<unsigned char> &file : f.files) {
        ImFontConfig config;
        config.MergeMode = true;
        config.FontDataOwnedByAtlas = false;
        config.OversampleH = 1;
        config.OversampleV = 1;
        config.PixelSnapH = true;
        atlas->AddFontFromMemoryTTF(file.data(), static_cast<int>(file.size()), px, &config, r.data());
    }
    f.glyphs += static_cast<int>(glyphs.size());
}

} // namespace

void NoteGlyphs(ImFont *font, const char *text, const char *end) {
    if (!font || !text || !g_fonts) return;
    if (!end) end = text + std::strlen(text);
    const char *p = text;
    while (p < end && static_cast<unsigned char>(*p) < 0xE0) ++p; // every script above starts at U+0800: three bytes, 0xE0 up
    if (p >= end) return;
    const FontSet::Bake *bake = nullptr;
    for (const FontSet::Bake &b : g_fonts->bakes)
        if (b.font == font) { bake = &b; break; }
    if (!bake) return;
    const SizeKey key = KeyOf(bake->weight, bake->em);
    std::vector<uint8_t> &noted = g_noted[key];
    if (noted.empty()) noted.assign(0x10000 / 8, 0);
    std::vector<ImWchar> fresh;
    while (p < end) {
        unsigned c = 0;
        const int n = ImTextCharFromUtf8(&c, p, end);
        p += n > 0 ? n : 1;
        if (c > 0xFFFF || !ScriptOf(c) || (noted[c >> 3] & (1u << (c & 7)))) continue;
        noted[c >> 3] |= static_cast<uint8_t>(1u << (c & 7));
        if (!font->FindGlyphNoFallback(static_cast<ImWchar>(c))) fresh.push_back(static_cast<ImWchar>(c));
    }
    if (fresh.empty()) return;
    std::lock_guard<std::mutex> lock(g_foreign_lock);
    std::vector<ImWchar> &list = g_foreign[key];
    for (ImWchar c : fresh) {
        if (g_foreign_count >= kMaxForeign) break;
        list.push_back(c);
        ++g_foreign_count;
    }
    g_foreign_gen.fetch_add(1);
}

uint32_t GlyphsWanted() { return g_foreign_gen.load(); }

FontSet *BuildFonts(float scale) {
    FontSet *set = new FontSet;
    set->atlas = new ImFontAtlas;
    set->atlas->Flags |= ImFontAtlasFlags_NoMouseCursors; // the page draws its own cursor
    set->nunito = true;
    const float s = scale < 0.5f ? 0.5f : scale;
    Foreign foreign = SystemFonts(); // Korean, Japanese, Chinese, Thai: the glyphs shown so far (NoteGlyphs), at their sizes
    // the toasts, and every text of the page that is not the launcher's own (the runtime's settings in its menu language, the
    // lobby's player names): Latin with Latin-1 and Extended-A (Polish, Turkish, Czech...), the Romanian letters, Cyrillic
    // with the Ukrainian Ґ, the general punctuation (… – — “ ” •), €, ™ and the arrows. CJK and Thai are not Nunito's: each
    // size gets those it was asked to draw, from the system's fonts (MergeForeign).
    static const ImWchar ranges[] = {0x0020, 0x017F, 0x0218, 0x021B, 0x0400, 0x045F, 0x0490, 0x0491, 0x2010, 0x2027, 0x2030, 0x203A,
                                     0x20AC, 0x20AC, 0x2122, 0x2122, 0x2190, 0x2193, 0};
    // the launcher's own texts (English, Portuguese: Latin-1, the general punctuation)
    static const ImWchar page[] = {0x0020, 0x00FF, 0x0152, 0x0153, 0x2010, 0x2027, 0x2030, 0x203A, 0x20AC, 0x20AC, 0x2122, 0x2122, 0x2190, 0x2193, 0};
    static const ImWchar initials[] = {0x0020, 0x005F, 0x00C0, 0x00DE, 0x0400, 0x042F, 0};
    const auto bake = [&](Weight weight, float em, float px, const ImWchar *glyphs) {
        ImFont *font = EmbeddedFont(*set, weight, px, glyphs);
        MergeForeign(set->atlas, foreign, weight, em, px);
        return font;
    };
    set->toast.regular = bake(Weight::Regular, 24, Px(24, s), ranges);
    set->toast.semibold = bake(Weight::SemiBold, 25, Px(25, s), ranges);
    set->toast.bold = bake(Weight::Bold, 28, Px(28, s), ranges);
    set->toast.extrabold = bake(Weight::ExtraBold, 30, Px(30, s), ranges);
    // the overlay page: every size and weight the launcher's Settings page uses, each baked at its own size (none is drawn
    // scaled down from a larger bake); baked at most for 1.5x (a 1620-line screen), so 4K stays small in memory
    const float ps = s > 1.5f ? 1.5f : s;
    set->scale = s;
    set->page_scale = ps;
    set->bakes = {{Weight::Regular, 24, Px(24, s), set->toast.regular}, {Weight::SemiBold, 25, Px(25, s), set->toast.semibold},
                  {Weight::Bold, 28, Px(28, s), set->toast.bold}, {Weight::ExtraBold, 30, Px(30, s), set->toast.extrabold}};
    struct Want { Weight weight; float em; const ImWchar *glyphs; };
    static const Want wants[] = {
        // the runtime's texts and the players' names
        {Weight::Regular, 22, ranges},   // a lobby row's names, the Player ID's caption
        {Weight::Regular, 25, ranges},   // Text.Caption: a row's caption, a note, the runtime's paragraphs
        {Weight::Regular, 27, ranges},   // the modal's body
        {Weight::Regular, 28, ranges},   // SectionHeader
        {Weight::Regular, 30, ranges},   // a lobby row's name, a binding's cell
        {Weight::Regular, 32, ranges},   // SettingsRow's label and value, the category list
        {Weight::Regular, 34, ranges},   // the modal's title (Text.Heading, Regular), its Bottom button, the hint labels
        // the friends sidebar (FriendsPanel.xaml) and its on-screen keyboard (OnScreenKeyboard.xaml)
        {Weight::Regular, 19, page},     // a Nextendo friend's friend code
        {Weight::Regular, 21, ranges},   // Text.Small: "Your friend code"
        {Weight::Regular, 23, ranges},   // the panel's message line
        {Weight::Regular, 26, ranges},   // the locked state's text
        {Weight::Regular, 38, ranges},   // the keyboard's text
        {Weight::SemiBold, 24, ranges},  // a row's button, a friend's state, the keyboard's title line
        {Weight::SemiBold, 26, page},    // the keyboard's Space
        {Weight::SemiBold, 34, ranges},  // Text.Heading: the locked state's title
        {Weight::SemiBold, 36, page},    // a key of the keyboard
        // the launcher's own texts
        {Weight::Regular, 42, page},     // PageHeader's title (Text.Title, Regular)
        {Weight::SemiBold, 22, ranges},  // the "You" pill, a Nextendo friend's state
        {Weight::SemiBold, 23, page},    // the category list's group heading
        {Weight::SemiBold, 30, page},    // ConsoleButton
        {Weight::SemiBold, 42, ranges},  // Text.Title (the Game pane's name)
        {Weight::ExtraBold, 22, page},   // a key cap of the hint bar
        {Weight::ExtraBold, 26, page},   // a pad button's letter of the hint bar
        {Weight::ExtraBold, 60, initials}, // an avatar's initials (a Viewbox in the launcher: drawn scaled)
    };
    // (Regular 24, SemiBold 25 (a settings group's heading, the renamed flag), Bold 28 and ExtraBold 30 are the toasts' bakes above)
    for (const Want &w : wants) {
        const float px = Px(w.em, ps);
        ImFont *font = bake(w.weight, w.em, px, w.glyphs);
        set->bakes.push_back({w.weight, w.em, ps < s ? Px(w.em, s) : px, font}); // drawn as if baked at the scale (upscaled a little on a large screen)
    }
    if (!set->atlas->Build()) {
        FreeFonts(set);
        return nullptr;
    }
    // the system's fonts are read by Build only (not the atlas's: never rebuilt, a new set is made instead): freed on return
    set->foreign = foreign.glyphs;
    set->foreign_from = foreign.files.empty() ? std::string() : foreign.from;
    return set;
}

void FreeFonts(FontSet *set) {
    if (!set) return;
    if (g_fonts == set) g_fonts = nullptr;
    delete set->atlas;
    delete set;
}

void UseFonts(FontSet *set) { g_fonts = set; }
FontSet *Fonts() { return g_fonts; }

const ToastFonts &Toasts() { return g_fonts ? g_fonts->toast : g_no_fonts; }

ImFont *FontFor(Weight weight, float em) {
    if (!g_fonts) return nullptr;
    // the bake of that very size first; else the nearest larger one (a size the page does not use), else the largest
    ImFont *best = nullptr, *largest = nullptr;
    float best_em = FLT_MAX, largest_em = 0;
    for (const FontSet::Bake &b : g_fonts->bakes) {
        if (b.weight != weight || !b.font) continue;
        if (std::fabs(b.em - em) < 0.01f) return b.font;
        if (b.em >= em && b.em < best_em) { best = b.font; best_em = b.em; }
        if (b.em > largest_em) { largest = b.font; largest_em = b.em; }
    }
    return best ? best : largest ? largest : g_fonts->toast.regular;
}

} // namespace mkwmp::ov
