// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// The in-game overlay page (plugin API 5): the MKWMP launcher's overlay page drawn in the game's own frames
// (docs/contracts/LAUNCHER_API.md, "In-game overlay (v1)"). The game keeps running, the screen, the focus and its full
// screen; while the page is open the runtime hands the pad, the keyboard and the mouse to it (overlay_capture) and the
// game reads idle input.
//
// The look is the launcher's Settings page (Views/Settings/SettingsPage.xaml and Themes/Controls.xaml), in its stage
// units (1080 high) scaled to the picture: the PageHeader (Icon.Settings and the title), the CategoryList at the left
// (its separators, group headings, the Accent bar of the selected entry), the 1.5 rule between, the pane at the right
// built of the launcher's controls (SectionHeader, SettingsRow in its Plain / Value / Toggle / Chevron kinds, the
// ToggleSwitch, the ConsoleSlider, ConsoleButton in its Outline / Primary / Secondary / Ghost / Danger / Bottom kinds,
// the Card), the HintBar, the ModalHost (with the ChoiceList of a selection), the FocusRing (the turning blue / cyan /
// violet / pink border), its colours (the player's theme, sent in the view), Nunito and its line icons. No shadows.
// The motion is the launcher's too: a pane slides in by 56 units (PageHost), a modal scales up from 0.96, the switch's
// knob slides in 120 ms, the lists glide on ScrollMotion's critically damped spring.
//
// The panes: Game (the game's live picture in a Card, Back to the Game, Quit Game), Lobby (the lobby's players as rows;
// A on one opens a modal with Report and Copy Report), and on plugin API 6 the runtime's own settings tabs (Screen,
// Graphics, Sound, Controls, General, Advanced), their rows replayed by the runtime each frame (settings.h) and changed
// through it exactly as its menu changes them.
//
// Over the page, as the launcher's shell stacks its layers: the friends sidebar (Views/FriendsPanel.xaml: Y / F / RB, the
// view's "friends", which is the launcher's own FriendsPanelModel; its actions are the friend* ones), a modal, and the
// on-screen keyboard of the sidebar's "add a friend" field (Controls/OnScreenKeyboard.xaml). The top layer takes the input.
//
// The navigation is the launcher's FocusNav: the D-pad / left stick (or the arrows) move to the nearest stop that way, A
// (Enter) activates, B (Esc) goes back: the modal closes, else back to the list, else back to the game. A setting's row
// takes left / right itself (a choice steps, a slider moves). The mouse, as on the launcher's page: the cursor (drawn
// here) shows once the mouse moves and hides again with the pad; Brush.Hover under it; a tap (pressed and let go on the
// same stop, never a drag) focuses it and does what A does; a tap on a hint presses its button; a tap beside a modal
// dismisses it; the wheel and a drag scroll the viewer under it.
//
// Threads: everything here is the present thread's, except OpenPage / ClosePage / PageOpen and SetView / View.
#include "internal.h"
#include "kit.h"
#include "settings.h"

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "imgui.h"

namespace mkwmp::ov {

namespace {

// ================================================================ the launcher's answer (the view thread)
std::mutex g_vlock;
std::shared_ptr<const OverlayView> g_view; // the last answer read (null: none, or the launcher stopped answering)

// ================================================================ input, queued for the frame (the present thread)
struct Input {
    enum Kind : uint8_t { NavIn, PointerIn, TypeIn } kind; // TypeIn: a key of the physical keyboard typed into the on-screen one
    int value;
    bool keyboard;                   // TypeIn: with Shift
    bool repeat = false;             // NavIn: a held direction's repeat
    Pointer pointer = Pointer::Move; // PointerIn: what the mouse did, at (x, y) (the picture's fraction; kNoPoint: where it was)
    float x = 0, y = 0;
};
std::vector<Input> g_inputs;
std::atomic<bool> g_open{false};

// ================================================================ the game's text entry (EntryStart / EntryWait: the guest
// thread that called nn::swkbd::ShowKeyboard; the rest: the present thread)
enum EntryState : uint8_t { kIdle, kWaiting, kShown, kDone };
struct EntryRequest {
    EntryState state = kIdle;
    std::string title, text;
    int min = 0, max = 0, result = 0;
    bool digits = false;
};
std::mutex g_elock;
std::condition_variable g_ecv;
EntryRequest g_entry;
std::atomic<bool> g_entry_active{false}; // a request is waiting or being typed (the page's input gates let it through)

// The present thread: the request is answered (1 OK with text, 0 cancelled); no-op once answered.
void EntryFinish(int result, const std::string &text) {
    std::lock_guard<std::mutex> lock(g_elock);
    if (g_entry.state != kShown && g_entry.state != kWaiting) return;
    g_entry.state = kDone;
    g_entry.result = result;
    g_entry.text = text;
    g_ecv.notify_all();
}

// ================================================================ the page's state (the present thread)
// kPanel: the friends sidebar over the page; kKeys: the on-screen keyboard over everything (the top layer takes the input)
enum Area : uint8_t { kList, kPane, kModal, kPanel, kKeys };

struct Stop {
    std::string id;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0; // stage units, as drawn
    float vy0 = -FLT_MAX, vy1 = FLT_MAX;  // what of it can be seen (a scroll viewer's clip): the mouse reaches only that
    Area area = kPane;
    std::function<void()> activate;               // A (and a tap, unless tap is set)
    std::function<void(int dir, bool held)> step; // left / right are the stop's own (a choice steps, a slider moves)
    std::function<void(float x, float y)> tap;    // the mouse's tap at a point of it (a slider's track)
    std::function<void()> clear;                  // X (a binding's cell)
};

// The mouse's places that are not stops: a hint of the hint bar (a button for the mouse, never a focus stop), a scroll viewer.
struct HintBox {
    float x0, y0, x1, y1;
    char button;
};
struct RegionBox {
    std::string key;
    float x0, y0, x1, y1, max; // max: how far it scrolls
};
// What the player touched last (the launcher's InputKind): the pad hides the cursor, the keyboard and the mouse show it and key caps.
enum class Hands : uint8_t { Gamepad, Keyboard, Mouse };

enum class Kind : uint8_t { Outline, Primary, Secondary, Ghost, Danger, Bottom }; // ConsoleButton.Kind

struct ModalAction {
    std::string label;
    Kind kind = Kind::Outline;
    bool enabled = true;
    std::function<void()> run;
    std::string caption; // under the button (Text.Caption): what it does, or why it is greyed
};
// A paragraph of the body: the body's own look (27, line height 40, TextMuted) unless it says otherwise.
struct ModalPara {
    enum Tone : uint8_t { Muted, Plain, Warning }; // Brush.TextMuted, Brush.Text, Brush.Warn in SemiBold
    std::string text;
    Tone tone = Muted;
};
struct ModalChoice { // a line of the ChoiceList (Views/Settings/ChoiceList.xaml)
    std::string label, caption;
    bool selected = false;
    std::function<void()> run;
};
struct Modal {
    bool open = false;
    std::string title, body;
    std::vector<ModalPara> paras;     // the body in paragraphs of their own colour (after `body`)
    std::vector<ModalChoice> choices; // the content: a selection (ChoiceList)
    std::vector<ModalAction> actions;
    std::string bottom;
    std::function<void()> on_bottom;
    std::string back_focus; // where the focus goes when it closes
    uint64_t opened_at = 0; // its card's animation (a modal that replaces another scales up again)
};

// One axis of a scroll viewer (Input/ScrollMotion.cs): a critically damped spring to the target.
struct Scroll {
    float pos = 0, target = 0, vel = 0;
};

// A ToggleSwitch's knob (its 120 ms slide).
struct Knob {
    bool on = false;
    float from = 0;
    uint64_t at = 0;
};

// The on-screen keyboard (Controls/OnScreenKeyboard.xaml, ViewModels/KeyboardViewModel.cs) of the friends sidebar's field,
// and of the game's own text entry (a code it asks for: game = true, DrawEntry).
struct Keyboard {
    bool open = false;
    uint64_t at = 0;      // its slide (in 240 ms, out 180 ms)
    std::string text, title, rule, back; // back: where the focus goes when it closes
    bool digits = false;  // KeyboardCharset.Digits (a friend code), else Gamertag
    bool code = false;    // a code of letters and digits (the game's download-code entry: A-Z 0-9, typed upper case)
    bool game = false;    // the game's request (nn::swkbd): OK and Cancel answer it
    bool pad = false;     // drawn as the centred number pad (the game's digits-only code), not the sheet
    int max = 16, min = 0;
    int shift = 0;        // 0 off, 1 the next letter, 2 locked
};

struct Ui {
    bool was_open = false;
    // the friends sidebar (Views/FriendsPanel.xaml in its SlideHost): open, its slide (in 240 ms, out 180 ms), the page's focus
    // to go back to; what was typed last, shown in its field until the launcher's next view says what the field holds
    bool friends = false;
    uint64_t friends_at = 0;
    std::string friends_back, typed;
    bool typed_live = false;
    uint64_t typed_seq = 0;
    Keyboard kb;
    uint64_t changed_at = 0;
    std::string entry = "game";          // the pane shown
    std::string launcher_entry = "game"; // the last of the launcher's panes shown (what the launcher is told)
    std::string focus = "game.back";
    uint64_t focus_at = 0;
    std::map<std::string, std::string> remembered; // the pane's last focus, per entry (FocusNav.IsGroup)
    Modal modal;
    uint64_t modal_since = 0; // the backdrop's fade (a modal replacing another keeps it)
    bool keyboard = false;    // the last input was not the pad (the keyboard or the mouse): key caps in the hints
    bool pad_present = false;
    Hands hands = Hands::Gamepad;
    std::map<std::string, Scroll> scroll;
    std::map<std::string, Knob> knobs;
    std::vector<Stop> stops; // this frame's (the next frame's navigation reads them)
    std::vector<std::string> nav_keys; // the category list's entries, in order (the slide's direction)
    std::string shown;       // the pane the launcher was told
    float ring_angle = 0;
    // the pane's slide (PageHost: from 56 units right going down the list, left going up, to 0 in 220 ms; opacity in 180 ms)
    uint64_t pane_at = 0;
    float pane_from = 0;
    // a held left / right (a slider steps ten at a time after a second, as in the runtime's menu)
    Nav held_dir = Nav::None;
    uint64_t held_since = 0;
    bool capturing = false; // the runtime captures a key or a button for a binding: the page takes no input meanwhile
    // the mouse (stage units): where it is, the press under way (a tap acts when it is let go, a drag scrolls and never clicks)
    bool mouse_known = false, pressed = false, dragged = false;
    float mx = 0, my = 0, moved_x = 0, moved_y = 0, press_x = 0, press_y = 0, drag_y = 0;
    std::string press_id, drag_region, hover; // press_id "@scrim": beside the modal
    char press_hint = 0, hover_hint = 0;
    uint64_t scrolled_at = 0; // the wheel or a drag moved a viewer: the focus no longer pulls it back until it moves
    std::vector<HintBox> hints;
    std::vector<RegionBox> regions;
    float modal_x0 = 0, modal_y0 = 0, modal_x1 = 0, modal_y1 = 0;
};
Ui g_ui;

// the game's own picture (core.cpp: the runtime's, or a still taken as the page opens)
uint32_t g_game_texture = 0;
unsigned g_game_w = 0, g_game_h = 0;

// ================================================================ drawing (stage units, 1080 high, to pixels)
struct Paint {
    ImDrawList *dl = nullptr;
    float s = 1, alpha = 1;
    float W = 1920, H = 1080;
    OverlayPalette pal;
} g_p;

// The Settings page's grid (SettingsPage.xaml): the header 126 high, the hint bar 112, PageMargin 72; the category list's
// column 520 (its items 112..572), the rule at 592, the pane's padding 62,0,60,60.
constexpr float kHeader = 126, kHintBar = 112, kPaneX = 593.5f + 62, kPaneRight = 72 + 60;

ImVec2 P(float x, float y) { return ImVec2(x * g_p.s, y * g_p.s); }
ImU32 C(uint32_t argb, float a = 1) { return Col(argb, a * g_p.alpha); }

float TextW(Weight w, float em, const std::string &t) {
    if (t.empty()) return 0;
    ImFont *f = FontFor(w, em);
    NoteGlyphs(f, t.c_str()); // Korean, Japanese, Chinese, Thai: baked for this size next (#28)
    return f->CalcTextSizeA(Px(em, g_p.s), FLT_MAX, 0, t.c_str()).x / g_p.s;
}

void Text(Weight w, float em, float x, float y, uint32_t col, const std::string &t, float a = 1, const char *end = nullptr) {
    if (t.empty()) return;
    ImFont *f = FontFor(w, em);
    NoteGlyphs(f, t.c_str(), end);
    g_p.dl->AddText(f, Px(em, g_p.s), P(x, y), C(col, a), t.c_str(), end);
}

// One line, cut with "…" to fit `max` units.
void TextFit(Weight w, float em, float x, float y, uint32_t col, const std::string &t, float max, float a = 1) {
    ImFont *f = FontFor(w, em);
    Text(w, em, x, y, col, Trim(f, Px(em, g_p.s), t, std::max(1.0f, max) * g_p.s), a);
}

std::vector<std::string> Lines(Weight w, float em, const std::string &t, float max) {
    std::vector<std::string> out;
    if (t.empty()) return out;
    for (const auto &line : Wrap(FontFor(w, em), Px(em, g_p.s), t, std::max(1.0f, max) * g_p.s)) out.emplace_back(line.first, line.second);
    return out;
}

// Wrapped text, each line `line_h` high (WPF's LineHeight: the text at the top of its line); its height.
float TextWrap(Weight w, float em, float x, float y, uint32_t col, const std::string &t, float max, float line_h, float a = 1) {
    const auto lines = Lines(w, em, t, max);
    for (size_t i = 0; i < lines.size(); ++i) Text(w, em, x, y + static_cast<float>(i) * line_h, col, lines[i], a);
    return static_cast<float>(lines.size()) * line_h;
}

void RectFill(float x0, float y0, float x1, float y1, uint32_t col, float r = 0, float a = 1, ImDrawFlags flags = 0) {
    g_p.dl->AddRectFilled(P(x0, y0), P(x1, y1), C(col, a), r * g_p.s, flags);
}

// WPF's Border: the outline inside the edge.
void RectLine(float x0, float y0, float x1, float y1, uint32_t col, float r, float w, float a = 1) {
    const float h = w / 2;
    g_p.dl->AddRect(P(x0 + h, y0 + h), P(x1 - h, y1 - h), C(col, a), std::max(0.0f, r - h) * g_p.s, 0, w * g_p.s);
}

void Disc(float cx, float cy, float r, uint32_t col, float a = 1) { g_p.dl->AddCircleFilled(P(cx, cy), r * g_p.s, C(col, a), 64); }

void Icon(const std::string &name, float x, float y, float size, uint32_t col, float stroke = 2.0f, float a = 1) {
    DrawIcon(g_p.dl, name, P(x, y), size * g_p.s, C(col, a), stroke);
}

// The game's live picture in a box, cropped to fill it (WPF's UniformToFill) with rounded corners; false when there is none yet.
bool GamePicture(float x0, float y0, float x1, float y1, float radius) {
    if (!g_game_texture || !g_game_w || !g_game_h) return false;
    const float box = (x1 - x0) / (y1 - y0), pic = static_cast<float>(g_game_w) / static_cast<float>(g_game_h);
    ImVec2 uv0(0, 0), uv1(1, 1);
    if (pic > box) { const float keep = box / pic; uv0.x = (1 - keep) / 2; uv1.x = 1 - uv0.x; }
    else if (pic < box) { const float keep = pic / box; uv0.y = (1 - keep) / 2; uv1.y = 1 - uv0.y; }
    g_p.dl->AddImageRounded(static_cast<ImTextureID>(g_game_texture), P(x0, y0), P(x1, y1), uv0, uv1, C(0xFFFFFFFF), radius * g_p.s);
    return true;
}

// ---------------------------------------------------------------- what was drawn, moved afterwards (the transforms of WPF)
int VtxMark() { return g_p.dl->VtxBuffer.Size; }

void VtxAlpha(ImDrawVert &v, float k) {
    const uint32_t a = (v.col >> IM_COL32_A_SHIFT) & 0xFF;
    v.col = (v.col & ~IM_COL32_A_MASK) | (static_cast<uint32_t>(static_cast<float>(a) * std::clamp(k, 0.0f, 1.0f) + 0.5f) << IM_COL32_A_SHIFT);
}

// A TranslateTransform (X, stage units) and an opacity over what was drawn since `from`.
void VtxShift(int from, float dx, float alpha) {
    ImDrawList *dl = g_p.dl;
    for (int i = from; i < dl->VtxBuffer.Size; ++i) {
        dl->VtxBuffer[i].pos.x += dx * g_p.s;
        if (alpha < 1) VtxAlpha(dl->VtxBuffer[i], alpha);
    }
}

// A layer that slides (SlideHost's TranslateTransform): CmdMark before it is drawn, Slide after: its vertices and its scroll
// viewers' clip rects move together, and what is drawn next starts a command of its own.
int CmdMark() {
    g_p.dl->AddDrawCmd();
    return g_p.dl->CmdBuffer.Size - 1;
}

void Slide(int from, int cmd, float dx, float dy) {
    ImDrawList *dl = g_p.dl;
    if (std::fabs(dx) < 1e-3f && std::fabs(dy) < 1e-3f) return;
    const float px = dx * g_p.s, py = dy * g_p.s;
    for (int i = from; i < dl->VtxBuffer.Size; ++i) {
        dl->VtxBuffer[i].pos.x += px;
        dl->VtxBuffer[i].pos.y += py;
    }
    for (int i = std::max(0, cmd); i < dl->CmdBuffer.Size; ++i) {
        ImVec4 &c = dl->CmdBuffer[i].ClipRect;
        c.x += px, c.z += px, c.y += py, c.w += py;
    }
    dl->AddDrawCmd();
}

// A ScaleTransform about `centre` (stage units) over what was drawn since `from`.
void VtxScale(int from, float cx, float cy, float k) {
    if (std::fabs(k - 1) < 1e-4f) return;
    ImDrawList *dl = g_p.dl;
    const float px = cx * g_p.s, py = cy * g_p.s;
    for (int i = from; i < dl->VtxBuffer.Size; ++i) {
        ImVec2 &p = dl->VtxBuffer[i].pos;
        p.x = px + (p.x - px) * k;
        p.y = py + (p.y - py) * k;
    }
}

// SmoothScrollViewer.FadeEdges: an opacity mask on what was drawn since `from`, fading out over `fade` units at an edge
// scrolled past (its outer 40% clear).
void VtxFade(int from, float top, float bottom, float fade, bool at_top, bool at_bottom) {
    if (!(at_top || at_bottom) || bottom <= top) return;
    const float h = bottom - top, edge = std::min(0.45f, fade / h), clear = edge * 0.4f;
    ImDrawList *dl = g_p.dl;
    for (int i = from; i < dl->VtxBuffer.Size; ++i) {
        const float t = (dl->VtxBuffer[i].pos.y / g_p.s - top) / h;
        float k = 1;
        if (at_top && t < edge) k = std::min(k, (t - clear) / (edge - clear));
        if (at_bottom && t > 1 - edge) k = std::min(k, ((1 - clear) - t) / (edge - clear));
        if (k < 1) VtxAlpha(dl->VtxBuffer[i], k);
    }
}

// ---------------------------------------------------------------- the focus card (c:FocusRing)
// The gradient of the ring (blue, cyan, blue, violet, pink, blue) over the card's box, turned once every 5 s.
ImU32 RingColour(float u, float v, float alpha) {
    const float a = g_ui.ring_angle, c = std::cos(a), s = std::sin(a);
    const float x = u - 0.5f, y = v - 0.5f;
    const float bx = x * c + y * s + 0.5f, by = -x * s + y * c + 0.5f; // the brush's own point (its RotateTransform undone)
    float t = (bx + by) / 2;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    struct StopC { float at; float r, g, b; };
    static const StopC stops[] = {{0, 0x2F, 0x74, 0xFF}, {0.22f, 0x58, 0xD3, 0xFF}, {0.42f, 0x2F, 0x74, 0xFF},
                                  {0.62f, 0x9A, 0x6B, 0xFF}, {0.82f, 0xFF, 0x8B, 0xC2}, {1, 0x2F, 0x74, 0xFF}};
    size_t i = 0;
    while (i + 2 < std::size(stops) && t > stops[i + 1].at) ++i;
    const float k = (t - stops[i].at) / (stops[i + 1].at - stops[i].at);
    const float r = stops[i].r + (stops[i + 1].r - stops[i].r) * k, g = stops[i].g + (stops[i + 1].g - stops[i].g) * k,
                b = stops[i].b + (stops[i + 1].b - stops[i].b) * k;
    return IM_COL32(static_cast<int>(r), static_cast<int>(g), static_cast<int>(b), static_cast<int>(255 * alpha));
}

void GradientStroke(float x0, float y0, float x1, float y1, float r, float width, float alpha, float bx0, float by0, float bx1, float by1) {
    ImDrawList *dl = g_p.dl;
    const int start = dl->VtxBuffer.Size;
    dl->AddRect(P(x0, y0), P(x1, y1), IM_COL32_WHITE, std::max(0.0f, r) * g_p.s, 0, width * g_p.s);
    const float w = std::max(1.0f, (bx1 - bx0) * g_p.s), h = std::max(1.0f, (by1 - by0) * g_p.s);
    for (int i = start; i < dl->VtxBuffer.Size; ++i) {
        ImDrawVert &vert = dl->VtxBuffer[i];
        const float va = static_cast<float>((vert.col >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f;
        vert.col = RingColour((vert.pos.x - bx0 * g_p.s) / w, (vert.pos.y - by0 * g_p.s) / h, va * alpha * g_p.alpha);
    }
}

// The card over the focused stop: a faint halo (19 at 13 %, 11 at 22 %), the fill, the turning ring (5 thick), fading in
// over 140 ms.
void FocusRing(float x0, float y0, float x1, float y1, float radius, uint32_t fill) {
    const float t = static_cast<float>(NowMs() - g_ui.focus_at);
    const float a = 0.2f + 0.8f * std::min(1.0f, t / 140.0f);
    const float r = std::min(radius, std::min(x1 - x0, y1 - y0) / 2);
    const float th = 5;
    GradientStroke(x0, y0, x1, y1, r, th + 14, 0.13f * a, x0, y0, x1, y1);
    GradientStroke(x0, y0, x1, y1, r, th + 6, 0.22f * a, x0, y0, x1, y1);
    if (fill) RectFill(x0, y0, x1, y1, fill, r, a);
    GradientStroke(x0 + th / 2, y0 + th / 2, x1 - th / 2, y1 - th / 2, std::max(0.0f, r - th / 2), th, a, x0, y0, x1, y1);
}

// ---------------------------------------------------------------- stops
bool Focused(const std::string &id) { return g_ui.focus == id && !g_ui.modal.open; }
bool ModalFocused(const std::string &id) { return g_ui.focus == id && g_ui.modal.open; }
bool FocusedIn(const std::string &id, Area area) { return area == kModal ? ModalFocused(id) : Focused(id); }

float g_clip_y0 = -FLT_MAX, g_clip_y1 = FLT_MAX; // the scroll viewer being drawn (BeginScroll .. EndScroll)

// Brush.Hover under the mouse (Brush.Pressed while pressed there), never on the focused stop (its ring is there): the launcher's
// "Hover" border of a button, a row, a list entry.
void HoverFill(const std::string &id, float x0, float y0, float x1, float y1, float r, ImDrawFlags flags = 0) {
    if (g_ui.hover.empty() || g_ui.hover != id || g_ui.focus == id) return;
    const bool down = g_ui.pressed && !g_ui.dragged && g_ui.press_id == id;
    g_p.dl->AddRectFilled(P(x0, y0), P(x1, y1), C(down ? g_p.pal.pressed : g_p.pal.hover), r * g_p.s, flags);
}

Stop &AddStop(const std::string &id, float x0, float y0, float x1, float y1, Area area, std::function<void()> activate) {
    Stop s;
    s.id = id;
    s.x0 = x0, s.y0 = y0, s.x1 = x1, s.y1 = y1;
    s.vy0 = g_clip_y0, s.vy1 = g_clip_y1;
    s.area = area;
    s.activate = std::move(activate);
    g_ui.stops.push_back(std::move(s));
    return g_ui.stops.back();
}

const Stop *FindStop(const std::string &id) {
    for (const Stop &s : g_ui.stops)
        if (s.id == id) return &s;
    return nullptr;
}

// ---------------------------------------------------------------- controls
struct ButtonSpec {
    std::string id, icon, label;
    Kind kind = Kind::Outline;
    float height = 88, pad = 44, min_width = 280, em = 30, width = 0; // width 0: from the content
    bool enabled = true;
    Weight weight = Weight::SemiBold;
    float radius = 12;
    Area area = kPane;
};

float ButtonWidth(const ButtonSpec &b) {
    if (b.width > 0) return b.width;
    const float content = TextW(b.weight, b.em, b.label) + (b.icon.empty() ? 0 : 38 + 16);
    return std::max(b.min_width, content + 2 * b.pad);
}

// c:ConsoleButton at (x, y): its width.
float Button(const ButtonSpec &b, float x, float y, std::function<void()> activate) {
    const float w = ButtonWidth(b), h = b.height;
    const bool focused = FocusedIn(b.id, b.area) && b.enabled;
    const float a = b.enabled ? 1 : 0.38f;
    const OverlayPalette &p = g_p.pal;
    uint32_t fg = p.accent, border = p.accent, bg = 0;
    switch (b.kind) {
    case Kind::Primary: fg = p.on_accent; bg = p.accent; break;
    case Kind::Secondary: fg = p.text; border = p.outline; break;
    case Kind::Ghost: border = 0; break;
    case Kind::Danger: fg = p.bad; border = p.bad; break;
    case Kind::Bottom: fg = p.text; border = 0; bg = p.surface; break;
    default: break;
    }
    if (b.kind == Kind::Bottom) {
        RectFill(x, y, x + w, y + h, bg, 14, a, ImDrawFlags_RoundCornersBottom);
        if (b.enabled) HoverFill(b.id, x, y, x + w, y + h, 14, ImDrawFlags_RoundCornersBottom);
        if (focused) FocusRing(x - 3, y - 3, x + w + 3, y + h + 3, 14, p.focus_fill);
    } else {
        if (bg) RectFill(x, y, x + w, y + h, bg, b.radius, a);
        if (b.enabled) HoverFill(b.id, x, y, x + w, y + h, b.radius);
        if (border) RectLine(x, y, x + w, y + h, border, b.radius, 2.5f, a);
        if (focused) FocusRing(x, y, x + w, y + h, b.radius, b.kind == Kind::Primary ? p.accent : p.focus_fill);
    }
    const float tw = TextW(b.weight, b.em, b.label), iw = b.icon.empty() ? 0.0f : 38.0f + 16;
    float cx = x + (w - tw - iw) / 2;
    if (!b.icon.empty()) {
        Icon(b.icon, cx, y + (h - 38) / 2, 38, fg, 2, a);
        cx += iw;
    }
    Text(b.weight, b.em, cx, y + (h - b.em * kLine) / 2, fg, b.label, a);
    if (b.enabled) AddStop(b.id, x, y, x + w, y + h, b.area, std::move(activate));
    return w;
}

// c:ToggleSwitch, 76 x 42, its left edge at x, centred on cy: the track (Brush.Track off, Brush.Accent on), the knob (32, white)
// sliding 34 in 120 ms. `id`: whose knob.
void Switch(const std::string &id, float x, float cy, bool on, float a) {
    const OverlayPalette &p = g_p.pal;
    Knob &k = g_ui.knobs[id];
    const uint64_t now = NowMs();
    float at = on ? 1.0f : 0.0f;
    if (k.at == 0) {
        k.on = on, k.from = at, k.at = now ? now : 1;
    } else if (k.on != on) {
        const float t = std::min(1.0f, static_cast<float>(now - k.at) / 120.0f);
        const float shown = k.from + ((k.on ? 1.0f : 0.0f) - k.from) * t;
        k.on = on, k.from = shown, k.at = now ? now : 1;
    }
    const float t = std::min(1.0f, static_cast<float>(now - k.at) / 120.0f);
    at = k.from + ((on ? 1.0f : 0.0f) - k.from) * t;
    RectFill(x, cy - 21, x + 76, cy + 21, on ? p.accent : p.track, 21, a);
    Disc(x + 5 + 16 + 34 * at, cy, 16, p.knob, a);
}

enum class RowKind : uint8_t { Plain, Value, Toggle, Chevron }; // SettingsRow.Kind

struct Caption {
    std::string text;
    uint32_t colour;
};

struct RowSpec {
    std::string id, icon, label, value;
    RowKind kind = RowKind::Plain;
    bool enabled = true, destructive = false, stop = true; // stop false: not focusable (a Value row of information)
    bool on = false;      // Toggle
    bool check = false;   // the ChoiceList's tick at the right (the selected option)
    bool dot = false;     // the game settings' mark of a value that is not the default
    float alpha = 1;      // what is at the right (a disabled switch: 0.4)
    std::vector<Caption> captions; // under the row (Text.Caption: 25, line height 36)
    Area area = kPane;
};

// c:SettingsRow from x0 to x1 at y: its height (the row, 104 at least, and its caption). The stop it added, or null.
float Row(const RowSpec &r, float x0, float y, float x1, std::function<void()> activate, Stop **added = nullptr) {
    const OverlayPalette &p = g_p.pal;
    const float h0 = 104;
    const bool focused = r.stop && FocusedIn(r.id, r.area);
    const uint32_t fg = !r.enabled ? p.text_faint : r.destructive ? p.bad : p.text;
    // the rule under the row (just under the ring while focused, so the separator stays)
    RectFill(x0, y + h0 - 1.5f + (focused ? 11 : 0), x1, y + h0 + (focused ? 11 : 0), p.rule);
    if (r.stop) HoverFill(r.id, x0 - 10, y + 2, x1 + 10, y + h0 - 2, 12); // the row's Hover: Margin -10,2
    if (focused) FocusRing(x0 - 10, y - 3, x1 + 10, y + h0 + 3, 12, p.focus_fill);
    if (r.dot) Disc(x0 + 2 + 5, y + 47 + 5, 5, p.accent); // SettingsPage.xaml: the Ellipse 10 x 10 at 2,47
    float x = x0 + 20;
    if (!r.icon.empty()) {
        Icon(r.icon, x, y + (h0 - 44) / 2, 44, fg);
        x += 44 + 24;
    }
    // the right part (margin-left 32): the content (the tick), the value, the switch, the chevron
    float right = x1 - 20;
    const float cy = y + h0 / 2;
    if (r.kind == RowKind::Chevron) {
        Icon("chevronRight", right - 34 + 6, cy - 17, 34, p.text_muted);
        right -= 34 - 6 + 14;
    }
    if (r.kind == RowKind::Toggle) {
        Switch(r.id, right - 76, cy, r.on, r.enabled ? r.alpha : 0.4f);
        right -= 76;
    }
    if ((r.kind == RowKind::Chevron || r.kind == RowKind::Value) && !r.value.empty()) {
        const float vw = std::min(560.0f, TextW(Weight::Regular, 32, r.value));
        TextFit(Weight::Regular, 32, right - vw, cy - 32 * kLine / 2, r.enabled ? p.accent : p.text_faint, r.value, 560);
        right -= vw;
    }
    if (r.check) {
        Icon("check", right - 40, cy - 20, 40, p.accent, 2.6f);
        right -= 40;
    }
    if (right < x1 - 20) right -= 32;
    TextFit(Weight::Regular, 32, x, cy - 32 * kLine / 2, fg, r.label, std::max(10.0f, right - x));
    float h = h0;
    if (!r.captions.empty()) {
        float cyy = y + h0 + 14;
        for (const Caption &c : r.captions) cyy += TextWrap(Weight::Regular, 25, x0 + 20, cyy, c.colour, c.text, x1 - x0 - 40, 36);
        h = cyy - y + 20;
    }
    if (r.stop) {
        Stop &s = AddStop(r.id, x0, y, x1, y + h0, r.area, r.enabled ? std::move(activate) : nullptr);
        if (added) *added = &s;
    }
    return h;
}

// c:SectionHeader from x0 to x1 with its top margin: its height.
float Section(const std::string &text, float x0, float y, float x1, float top = 44) {
    y += top;
    const float line = 28 * kLine;
    RectFill(x0, y + (line - 34) / 2, x0 + 5, y + (line + 34) / 2, g_p.pal.bar, 1.5f);
    TextFit(Weight::Regular, 28, x0 + 5 + 16, y, g_p.pal.text, text, x1 - x0 - 21);
    RectFill(x0, y + line + 16, x1, y + line + 17.5f, g_p.pal.rule);
    return top + line + 17.5f;
}

// c:Avatar: the disc of a name (its colour, its initials) at the centre (cx, cy), `size` across.
// c:Avatar's presence (AvatarPresence): None, Online (the Good dot), Playing (the Accent dot), Offline (the disc in Track, the
// letters at 0.75).
enum class Presence : uint8_t { None, Online, Playing, Offline };

Presence PresenceOf(const std::string &s) {
    return s == "online" ? Presence::Online : s == "playing" ? Presence::Playing : s == "offline" ? Presence::Offline : Presence::None;
}

void Avatar(float cx, float cy, float size, const std::string &initials, uint32_t disc, float a = 1, Presence presence = Presence::None) {
    const OverlayPalette &p = g_p.pal;
    const float r = size / 2;
    Disc(cx, cy, r, presence == Presence::Offline ? p.track : disc, a);
    g_p.dl->AddCircle(P(cx, cy), (r - 1.5f) * g_p.s, C(p.surface, a), 64, 3 * g_p.s);
    const float box = size - 36;
    if (box > 0 && !initials.empty()) {
        ImFont *f = FontFor(Weight::ExtraBold, 60);
        NoteGlyphs(f, initials.c_str());
        const ImVec2 m = f->CalcTextSizeA(Px(30, 1), FLT_MAX, 0, initials.c_str()); // 30 units, the TextBlock's size
        const float k = std::min(box / std::max(1.0f, m.x), box / std::max(1.0f, m.y));
        const float em = 30 * k;
        g_p.dl->AddText(f, Px(em, g_p.s), P(cx - m.x * k / 2, cy - m.y * k / 2), C(0xFFFFFFFF, a * (presence == Presence::Offline ? 0.75f : 1)),
                        initials.c_str());
    }
    if (presence == Presence::Online || presence == Presence::Playing) {
        // the dot: 26 at the box's bottom right, its fill inside a 4-unit Background stroke
        const float dx = cx + r - 13, dy = cy + r - 13;
        Disc(dx, dy, 13, p.background, a);
        Disc(dx, dy, 9, presence == Presence::Playing ? p.accent : p.good, a);
    }
}

// c:HintGlyph (42 high): a disc with the letter (LB / RB: a 68-wide pill; Start: the menu's three lines), or a key cap with the
// key's name (HintGlyph.KeyName: Q for LB, E for RB, F1 for Start).
const char *KeyName(char button) {
    switch (button) {
    case 'A': return "Enter";
    case 'B': return "Esc";
    case 'Y': return "F";
    case 'L': return "Q";
    case 'R': return "E";
    case 'S': return "F1";
    default: return "X";
    }
}

float GlyphWidth(char button, float scale = 1) {
    if (g_ui.keyboard) return std::max(42.0f, TextW(Weight::ExtraBold, 22, KeyName(button)) + 26) * scale;
    return (button == 'L' || button == 'R' ? 68.0f : 42.0f) * scale;
}

float Glyph(char button, float x, float cy, float scale = 1) {
    const OverlayPalette &p = g_p.pal;
    const float size = 42 * scale;
    const float w = GlyphWidth(button, scale);
    if (g_ui.keyboard) {
        const char *key = KeyName(button);
        RectLine(x, cy - size / 2, x + w, cy + size / 2, p.glyph, 9 * scale, 2.5f * scale);
        const float em = 22 * scale;
        Text(Weight::ExtraBold, em, x + (w - TextW(Weight::ExtraBold, em, key)) / 2, cy - em * kLine / 2, p.glyph, key);
        return w;
    }
    RectFill(x, cy - size / 2, x + w, cy + size / 2, p.glyph, size / 2);
    if (button == 'S') { // Start: three lines (3.2 wide, 18 long, 7 apart)
        for (int i = -1; i <= 1; ++i)
            g_p.dl->AddLine(P(x + w / 2 - 9 * scale, cy + i * 7 * scale), P(x + w / 2 + 9 * scale, cy + i * 7 * scale), C(p.on_glyph), 3.2f * scale * g_p.s);
        return w;
    }
    const std::string letter = button == 'L' ? "LB" : button == 'R' ? "RB" : std::string(1, button);
    const float em = (letter.size() > 1 ? 22 : 26) * scale;
    Text(Weight::ExtraBold, em, x + (w - TextW(Weight::ExtraBold, em, letter)) / 2, cy - em * kLine / 2, p.on_glyph, letter);
    return w;
}

// ---------------------------------------------------------------- scrolling (c:SmoothScrollViewer, Input/ScrollMotion.cs)
struct Region {
    std::string key;
    float top, bottom, right;
    size_t first_stop;
    float left;       // where the mouse's wheel and drag reach it from
    float edge;       // EdgePadding: the room kept around the focus
    bool bar;         // its scroll bar (8 wide, Brush.TextFaint, r4, margin 0,12) when it scrolls
    float fade;       // FadeEdges
    int first_vtx;
};

Region BeginScroll(const std::string &key, float top, float bottom, float right, float left, float edge = 90, bool bar = true, float fade = 0) {
    g_p.dl->PushClipRect(P(left, top), P(g_p.W, bottom), true);
    g_clip_y0 = top, g_clip_y1 = bottom;
    return Region{key, top, bottom, right, g_ui.stops.size(), left, edge, bar, fade, VtxMark()};
}

float ScrollOffset(const std::string &key) { return g_ui.scroll[key].pos; }

// ScrollMotion.Step's glide: a critically damped spring (GlideTime 0.045 s), solved exactly for the frame; the ends are walls.
void Glide(Scroll &sc, float dt, float max) {
    constexpr float kGlideTime = 0.045f;
    max = std::max(0.0f, max);
    dt = std::clamp(dt, 0.0f, 0.1f);
    sc.target = std::clamp(sc.target, 0.0f, max);
    sc.pos = std::clamp(sc.pos, 0.0f, max);
    const float w = 1 / kGlideTime, a = sc.pos - sc.target, b = sc.vel + w * a, e = std::exp(-w * dt);
    sc.pos = sc.target + (a + b * dt) * e;
    sc.vel = (b - w * (a + b * dt)) * e;
    if (sc.pos <= 0 || sc.pos >= max) {
        sc.pos = std::clamp(sc.pos, 0.0f, max);
        sc.vel = 0;
        if (sc.target <= 0 || sc.target >= max) sc.pos = sc.target;
    }
    if (std::fabs(sc.target - sc.pos) <= 0.25f && std::fabs(sc.vel) <= 6) {
        sc.pos = sc.target;
        sc.vel = 0;
    }
}

// The content was `content` high: keep the focused stop in view (EdgePadding from the edges), glide there, draw the bar. As the
// launcher's BringIntoView on a focus change, not while the mouse is in use: the wheel or a drag moved the viewer, the focus no
// longer pulls it back until it moves (by the pad or the keys).
void EndScroll(const Region &r, float content, float dt) {
    g_p.dl->PopClipRect();
    g_clip_y0 = -FLT_MAX, g_clip_y1 = FLT_MAX;
    Scroll &sc = g_ui.scroll[r.key];
    const float view = r.bottom - r.top, max = std::max(0.0f, content - view);
    g_ui.regions.push_back({r.key, r.left, r.top, r.right, r.bottom, max});
    const bool chase = g_ui.hands != Hands::Mouse && g_ui.focus_at >= g_ui.scrolled_at;
    for (size_t i = chase ? r.first_stop : g_ui.stops.size(); i < g_ui.stops.size(); ++i) {
        const Stop &s = g_ui.stops[i];
        if (s.id != g_ui.focus) continue;
        // where it is in the content (the drawn place plus the offset it was drawn at): the target follows it, never itself
        const float c0 = s.y0 + sc.pos - r.top, c1 = s.y1 + sc.pos - r.top;
        const float pad = std::min(r.edge, std::max(0.0f, (view - (c1 - c0)) / 2));
        if (c0 - sc.target < pad) sc.target = c0 - pad;
        else if (c1 - sc.target > view - pad) sc.target = c1 - view + pad;
    }
    const float drawn_at = sc.pos;
    Glide(sc, dt, max);
    if (r.fade > 0) VtxFade(r.first_vtx, r.top, r.bottom, r.fade, drawn_at > 0.5f, drawn_at < max - 0.5f);
    if (r.bar && max > 0) {
        const float track0 = r.top + 12, track1 = r.bottom - 12, th = std::max(40.0f, (track1 - track0) * view / content);
        const float ty = track0 + (track1 - track0 - th) * (drawn_at / max);
        RectFill(r.right - 8, ty, r.right, ty + th, g_p.pal.text_faint, 4);
    }
}

// ================================================================ the page
std::string Str(const char *key, const std::string &value) { return "\"" + std::string(key) + "\":\"" + JsonText(value) + "\""; }
std::string Args(std::initializer_list<std::string> fields) {
    std::string out = "{";
    for (const auto &f : fields) {
        if (out.size() > 1) out += ",";
        out += f;
    }
    return out + "}";
}

bool SettingsEntry(const std::string &key) { return key.rfind("set:", 0) == 0; }
int EntryTab(const std::string &key) { return SettingsEntry(key) ? atoi(key.c_str() + 4) : -1; }

// The pane the launcher is told (show): "" while the page is closed. Its panes only (game, lobby): on one of the runtime's
// settings tabs it was told the last of them.
std::string ShownPane() { return g_ui.was_open ? g_ui.launcher_entry : std::string(); }

void SendShow() {
    const std::string pane = ShownPane();
    if (pane != g_ui.shown) {
        g_ui.shown = pane;
        Act("show", Args({Str("pane", pane)}));
    }
}

void SelectEntry(const std::string &key) {
    if (key == g_ui.entry) return;
    // the pane slides in from the side the list moved to (PageHost: NavKind.Forward +56, Back -56)
    const auto at = [](const std::string &k) {
        const auto it = std::find(g_ui.nav_keys.begin(), g_ui.nav_keys.end(), k);
        return it == g_ui.nav_keys.end() ? -1 : static_cast<int>(it - g_ui.nav_keys.begin());
    };
    g_ui.pane_from = at(key) >= at(g_ui.entry) ? 56.0f : -56.0f;
    g_ui.pane_at = NowMs();
    g_ui.entry = key;
    if (!SettingsEntry(key)) g_ui.launcher_entry = key;
    SendShow();
}

void SetFocus(const std::string &id, Area area) {
    if (id != g_ui.focus) g_ui.focus_at = NowMs();
    g_ui.focus = id;
    if (area == kList && id.rfind("list:", 0) == 0) SelectEntry(id.substr(5));
    if (area == kPane) g_ui.remembered[g_ui.entry] = id;
}

bool InPane() {
    const Stop *s = FindStop(g_ui.focus);
    return s ? s->area == kPane : g_ui.focus.rfind("list:", 0) != 0;
}

void FocusList() { SetFocus("list:" + g_ui.entry, kList); }

// The first stop of an area in reading order (top, then left).
const Stop *FirstStopOf(Area area) {
    const Stop *best = nullptr;
    for (const Stop &s : g_ui.stops) {
        if (s.area != area) continue;
        if (!best || s.y0 < best->y0 - 1 || (std::fabs(s.y0 - best->y0) <= 1 && s.x0 < best->x0)) best = &s;
    }
    return best;
}

const Stop *FirstPaneStop() { return FirstStopOf(kPane); }

void EnterPane() {
    const auto it = g_ui.remembered.find(g_ui.entry);
    if (it != g_ui.remembered.end()) {
        if (const Stop *s = FindStop(it->second); s && s->area == kPane) {
            SetFocus(s->id, kPane);
            return;
        }
    }
    if (const Stop *s = FirstPaneStop()) SetFocus(s->id, kPane);
}

// The nearest stop of `area` that way from `from` (FocusNav.Move: wholly that way first; sideways, the same line first).
const Stop *Nearest(const Stop &from, Nav dir, Area area) {
    const Stop *best = nullptr;
    float best_score = FLT_MAX;
    for (int pass = 0; pass < 2 && !best; ++pass) {
        for (const Stop &s : g_ui.stops) {
            if (s.area != area || s.id == from.id) continue;
            float primary = 0, secondary = 0;
            const float fcx = (from.x0 + from.x1) / 2, fcy = (from.y0 + from.y1) / 2, cx = (s.x0 + s.x1) / 2, cy = (s.y0 + s.y1) / 2;
            const float hgap = std::max(0.0f, std::max(s.x0 - from.x1, from.x0 - s.x1));
            const float vgap = std::max(0.0f, std::max(s.y0 - from.y1, from.y0 - s.y1));
            bool ok = false;
            switch (dir) {
            case Nav::Down: ok = pass == 0 ? s.y0 >= from.y1 - 1 : cy > fcy + 1; primary = s.y0 - from.y1; secondary = hgap * 2 + std::fabs(cx - fcx) * 0.05f; break;
            case Nav::Up: ok = pass == 0 ? s.y1 <= from.y0 + 1 : cy < fcy - 1; primary = from.y0 - s.y1; secondary = hgap * 2 + std::fabs(cx - fcx) * 0.05f; break;
            case Nav::Right: ok = pass == 0 ? s.x0 >= from.x1 - 1 : cx > fcx + 1; primary = s.x0 - from.x1; secondary = vgap * 4 + std::fabs(cy - fcy) * 0.5f; break;
            case Nav::Left: ok = pass == 0 ? s.x1 <= from.x0 + 1 : cx < fcx - 1; primary = from.x0 - s.x1; secondary = vgap * 4 + std::fabs(cy - fcy) * 0.5f; break;
            default: break;
            }
            if (!ok) continue;
            const float score = std::max(0.0f, primary) + secondary;
            if (score < best_score) { best_score = score; best = &s; }
        }
    }
    return best;
}

// ---------------------------------------------------------------- the modal (ModalHost: ShowModal / CloseModal)
void CloseModal() {
    if (!g_ui.modal.open) return;
    g_ui.modal.open = false;
    const std::string back = g_ui.modal.back_focus;
    g_ui.focus = back;
    g_ui.focus_at = NowMs();
}

// Shows `m` with the focus on `focus` (its default: the selected option, else the Bottom button). A modal shown over another
// replaces it and keeps where the focus goes back to.
void ShowModal(Modal m, const std::string &focus) {
    const uint64_t now = NowMs();
    m.back_focus = g_ui.modal.open ? g_ui.modal.back_focus : g_ui.focus;
    if (!g_ui.modal.open) g_ui.modal_since = now ? now : 1;
    m.open = true;
    m.opened_at = now ? now : 1;
    g_ui.modal = std::move(m);
    g_ui.focus = focus;
    g_ui.focus_at = now;
    g_ui.scroll.erase("modal");
    g_ui.scroll.erase("modal.body");
}

// ConfirmAsync's modal: the question, the yes and the no (the bottom, focused first).
void Ask(const std::string &title, const std::string &body, const std::string &yes, const std::string &no, std::function<void()> on_yes,
         Kind kind = Kind::Outline) {
    Modal m;
    m.title = title;
    m.body = body;
    m.actions.push_back({yes, kind, true, [on_yes] { CloseModal(); on_yes(); }, ""});
    m.bottom = no;
    m.on_bottom = [] { CloseModal(); };
    ShowModal(std::move(m), "modal.bottom");
}

// Choice.AskAsync: a selection, every option a row of the ChoiceList, the current one ticked and focused; Bottom "Cancel".
void AskChoice(const std::string &title, const std::string &body, std::vector<ModalChoice> choices, const std::string &cancel) {
    Modal m;
    m.title = title;
    m.body = body;
    std::string focus = "modal.bottom";
    for (size_t i = 0; i < choices.size(); ++i)
        if (choices[i].selected) focus = "modal.choice:" + std::to_string(i);
    m.choices = std::move(choices);
    m.bottom = cancel;
    m.on_bottom = [] { CloseModal(); };
    ShowModal(std::move(m), focus);
}

void CloseOverlay() { g_open = false; } // core.cpp gives the input back: the A or B that closed it never reaches the game

// ---------------------------------------------------------------- the friends sidebar and its keyboard (opening, closing)
std::shared_ptr<const OverlayView> g_frame_view; // the view of the frame being drawn (what Y opens the sidebar from)

// Y / RB / F on the page: the sidebar slides in (the launcher is told: its own line goes, on Nextendo the list is asked for).
// The focus: the first request's Accept, else the panel's first stop (the shell's FocusNav default).
void OpenFriends() {
    Ui &u = g_ui;
    if (u.friends || !g_frame_view || !g_frame_view->friends.present) return;
    const uint64_t now = NowMs();
    u.friends = true;
    u.friends_at = now ? now : 1;
    u.friends_back = u.focus;
    u.focus = "fr.pending";
    u.focus_at = now;
    u.scroll.erase("friends");
    Act("friendsShow", "{\"open\":true}");
}

// B / Y / RB, a tap beside it, Current Lobby: it slides out, the page's focus comes back.
void CloseFriends(bool tell = true) {
    Ui &u = g_ui;
    if (!u.friends) return;
    const uint64_t now = NowMs();
    u.friends = false;
    u.friends_at = now ? now : 1;
    u.focus = u.friends_back;
    u.focus_at = now;
    if (tell) Act("friendsShow", "{\"open\":false}");
}

void CloseKeyboard() {
    Ui &u = g_ui;
    if (!u.kb.open) return;
    if (u.kb.game) EntryFinish(0, ""); // B, Esc, a tap beside it: the game's request is cancelled (OK answered it already)
    const uint64_t now = NowMs();
    u.kb.open = false;
    u.kb.at = now ? now : 1;
    u.focus = u.kb.back;
    u.focus_at = now;
}

// KeyboardViewModel.Allowed: a gamertag's characters (A-Z a-z 0-9 _ -), or digits; a code's A-Z 0-9 (after KbType's upper case).
bool KbAllowed(const std::string &c) {
    if (c.size() != 1) return false;
    const char ch = c[0];
    const bool digit = ch >= '0' && ch <= '9';
    if (g_ui.kb.digits) return digit;
    if (g_ui.kb.code) return digit || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
    return digit || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_' || ch == '-';
}

void KbType(const std::string &typed) {
    Keyboard &k = g_ui.kb;
    std::string c = typed;
    if (k.code && c.size() == 1 && c[0] >= 'a' && c[0] <= 'z') c[0] = static_cast<char>(c[0] - 'a' + 'A'); // codes are upper case
    if ((k.max > 0 && static_cast<int>(k.text.size()) >= k.max) || !KbAllowed(c)) return;
    k.text += c;
    if (k.shift == 1) k.shift = 0;
}

// OK can answer: the game's request wants at least min characters.
bool KbCanAccept() { return !g_ui.kb.game || static_cast<int>(g_ui.kb.text.size()) >= g_ui.kb.min; }

void KbBackspace() {
    std::string &t = g_ui.kb.text;
    if (t.empty()) return;
    size_t n = t.size() - 1;
    while (n > 0 && (static_cast<unsigned char>(t[n]) & 0xC0) == 0x80) --n; // a whole character
    t.resize(n);
}

void KbShift() {
    if (!g_ui.kb.digits && !g_ui.kb.code) g_ui.kb.shift = (g_ui.kb.shift + 1) % 3;
}

// OK: the text goes to the field and is added (the box's Submitted: FriendsPanelViewModel.Submit); the launcher keeps it in
// its view when it breaks a rule (the rule is the panel's line then). The game's request: the text is its answer.
void KbAccept() {
    const std::string text = g_ui.kb.text;
    if (g_ui.kb.game) {
        if (!KbCanAccept()) return;
        EntryFinish(1, text);
        CloseKeyboard();
        return;
    }
    CloseKeyboard();
    g_ui.typed = text;
    g_ui.typed_live = true;
    g_ui.typed_seq = g_frame_view ? g_frame_view->seq : 0;
    if (!text.empty()) Act("friendAdd", "{\"entry\":\"" + JsonText(text) + "\"}");
}

// The physical keyboard's keys that are the on-screen keyboard's while it is up (USB HID usages): a-z 4..29, 1-9 30..38, 0 39,
// Enter 40, Esc 41, Backspace 42, Space 44, - 45, the keypad's Enter 88 and digits 89..98.
bool KbTyping(uint32_t code) { return (code >= 4 && code <= 42) || code == 44 || code == 45 || (code >= 88 && code <= 98); }

// One of them (MainWindow.OnKeyboardKey: each character as if its key were pressed, so the box's rules and limit hold).
void KbKey(uint32_t code, bool shift) {
    if (!g_ui.kb.open) return;
    if (code >= 4 && code <= 29) KbType(std::string(1, static_cast<char>((shift ? 'A' : 'a') + (code - 4))));
    else if (code >= 30 && code <= 39 && !shift) KbType(std::string(1, code == 39 ? '0' : static_cast<char>('1' + (code - 30))));
    else if (code >= 89 && code <= 98) KbType(std::string(1, code == 98 ? '0' : static_cast<char>('1' + (code - 89))));
    else if (code == 45) KbType(shift ? "_" : "-");
    else if (code == 44) KbType(" ");
    else if (code == 42) KbBackspace();
    else if (code == 40 || code == 88) KbAccept();
    else if (code == 41) CloseKeyboard();
}

// B: the keyboard closes, else the modal, else the sidebar, else back toward the list, else back to the game
// (OverlayViewModel.OnBack, the shell's layers).
void Back() {
    if (g_ui.kb.open) {
        CloseKeyboard();
        return;
    }
    if (g_ui.modal.open) {
        if (g_ui.modal.on_bottom) {
            const auto run = g_ui.modal.on_bottom; // it replaces the modal it is called from
            run();
        } else {
            CloseModal();
        }
        return;
    }
    if (g_ui.friends) {
        CloseFriends();
        return;
    }
    if (InPane() && g_ui.entry != "game") {
        FocusList();
        return;
    }
    CloseOverlay();
}

void HandleNav(Nav nav, bool held) {
    const Stop *cur = FindStop(g_ui.focus);
    // the keyboard's buttons (KeyboardViewModel.OnButton): X backspace, Y space, LB shift, Start OK
    if (g_ui.kb.open) {
        switch (nav) {
        case Nav::X: KbBackspace(); return;
        case Nav::Y: KbType(" "); return;
        case Nav::LB: KbShift(); return;
        case Nav::Start: KbAccept(); return;
        case Nav::RB: return;
        default: break;
        }
    } else if (nav == Nav::Y || nav == Nav::RB) { // the shell's Y / RB: the friends sidebar opens, or closes
        if (g_ui.modal.open) return;
        if (g_ui.friends) CloseFriends();
        else OpenFriends();
        return;
    } else if (nav == Nav::LB || nav == Nav::Start) {
        return;
    }
    switch (nav) {
    case Nav::Back: Back(); return;
    case Nav::Accept: {
        if (!cur) return;
        if (cur->area == kList) { EnterPane(); return; }
        const auto run = cur->activate; // what it does may change what the next frame draws
        if (run) run();
        return;
    }
    case Nav::X: {
        if (!cur || !cur->clear) return;
        const auto run = cur->clear;
        run();
        return;
    }
    case Nav::Left: case Nav::Right:
        if (cur && cur->step) { // the row's own: a choice steps, a slider moves (as in the runtime's menu)
            const auto run = cur->step;
            run(nav == Nav::Left ? -1 : 1, held);
            return;
        }
        break;
    case Nav::Up: case Nav::Down: break;
    default: return; // Y: the page has no use for it
    }
    if (!cur) {
        if (g_ui.kb.open || g_ui.friends) {
            if (const Stop *first = FirstStopOf(g_ui.kb.open ? kKeys : kPanel)) SetFocus(first->id, first->area);
        } else if (g_ui.modal.open) SetFocus("modal.bottom", kModal);
        else if (const Stop *first = FirstPaneStop(); first && InPane()) SetFocus(first->id, kPane);
        else FocusList();
        return;
    }
    if (const Stop *next = Nearest(*cur, nav, cur->area)) {
        SetFocus(next->id, next->area);
        return;
    }
    if (cur->area == kList && nav == Nav::Right) EnterPane();
    else if (cur->area == kPane && nav == Nav::Left) FocusList();
}

// ---------------------------------------------------------------- the mouse (Input/Tap.cs: everything acts when the press is let
// go, and only if it was a tap; a drag scrolls the viewer it began in). It reads the stops, hints and viewers of the last frame drawn.
const Stop *StopAt(float x, float y) {
    const Stop *hit = nullptr;
    for (const Stop &s : g_ui.stops)
        if (x >= s.x0 && x < s.x1 && y >= std::max(s.y0, s.vy0) && y < std::min(s.y1, s.vy1)) hit = &s; // the last drawn is on top
    return hit;
}

char HintAt(float x, float y) {
    for (const HintBox &h : g_ui.hints)
        if (x >= h.x0 && x < h.x1 && y >= h.y0 && y < h.y1) return h.button;
    return 0;
}

const RegionBox *RegionAt(float x, float y) {
    for (const RegionBox &r : g_ui.regions)
        if (x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1) return &r;
    return nullptr;
}

bool BesideModal(float x, float y) {
    return g_ui.modal.open && (x < g_ui.modal_x0 || x >= g_ui.modal_x1 || y < g_ui.modal_y0 || y >= g_ui.modal_y1);
}

constexpr float kPanelW = 700; // the friends sidebar (MainWindow.xaml: its SlideHost, Width 700, at the right)
float g_kb_top = 0;            // where the keyboard's sheet begins, as last drawn

// On the backdrop of the layer on top: beside the keyboard's sheet, beside the modal, beside the sidebar (MainWindow's
// OnFriendsScrim, the keyboard's OnScrim, ModalHost's backdrop).
float g_kp_x0 = 0, g_kp_y0 = 0, g_kp_x1 = 0, g_kp_y1 = 0; // the number pad's card, as last drawn (DrawKeypad)
bool BesideLayer(float x, float y) {
    if (g_ui.kb.open && g_ui.kb.pad) return x < g_kp_x0 || x >= g_kp_x1 || y < g_kp_y0 || y >= g_kp_y1;
    if (g_ui.kb.open) return y < g_kb_top;
    if (g_ui.modal.open) return BesideModal(x, y);
    return g_ui.friends && x < g_p.W - kPanelW;
}

void UseMouse() {
    g_ui.hands = Hands::Mouse;
    g_ui.keyboard = true; // HintGlyph: key caps whenever it is not the pad
}

// A tap on a stop: it takes the focus (a list entry is selected, as the launcher's tap on a ListBoxItem) and does what A does
// (a slider's track: the value under the pointer).
void Tapped(const Stop &stop, float x, float y) {
    const Stop s = stop; // what it does may change what the next frame draws
    if (s.area == kList) {
        SetFocus(s.id, kList);
        return;
    }
    if (s.area == kModal || s.area == kPanel || s.area == kKeys) {
        if (g_ui.focus != s.id) g_ui.focus_at = NowMs();
        g_ui.focus = s.id;
    } else {
        SetFocus(s.id, kPane);
    }
    if (s.tap) s.tap(x, y);
    else if (s.activate) s.activate();
}

void HandlePointer(const Input &in) {
    Ui &u = g_ui;
    const float slop = 10 / g_p.s; // TapTracker.Slop, 10 pixels of the window
    if (in.x > kNoPoint / 2) {
        const float x = in.x * g_p.W, y = in.y * g_p.H;
        if (!u.mouse_known) {
            u.mouse_known = true;
            u.moved_x = x, u.moved_y = y;
        } else if (std::fabs(x - u.moved_x) + std::fabs(y - u.moved_y) > 6 / g_p.s) { // only a real movement (MainWindow's 6)
            u.moved_x = x, u.moved_y = y;
            if (u.hands == Hands::Gamepad) UseMouse(); // the cursor comes back
        }
        u.mx = x, u.my = y;
    }
    switch (in.pointer) {
    case Pointer::Move:
        if (u.pressed && !u.dragged && std::max(std::fabs(u.mx - u.press_x), std::fabs(u.my - u.press_y)) > slop) {
            u.dragged = true; // no click when it is let go
            u.drag_y = u.press_y;
            const RegionBox *r = RegionAt(u.press_x, u.press_y);
            u.drag_region = r ? r->key : "";
        }
        if (u.pressed && u.dragged) {
            for (const RegionBox &r : u.regions) {
                if (r.key != u.drag_region) continue;
                Scroll &sc = u.scroll[r.key];
                sc.target = sc.pos = std::clamp(sc.pos + (u.drag_y - u.my), 0.0f, r.max); // the content follows the pointer
                sc.vel = 0;
                u.scrolled_at = NowMs();
            }
            u.drag_y = u.my;
        }
        break;
    case Pointer::LeftDown: {
        UseMouse();
        if (u.pressed) break; // the same press, told twice
        u.pressed = true;
        u.dragged = false;
        u.press_x = u.mx, u.press_y = u.my;
        const Stop *s = StopAt(u.mx, u.my);
        u.press_id = s ? s->id : BesideLayer(u.mx, u.my) ? "@scrim" : "";
        u.press_hint = s || u.modal.open ? 0 : HintAt(u.mx, u.my);
        break;
    }
    case Pointer::LeftUp: {
        if (!u.pressed) break;
        u.pressed = false;
        if (u.dragged) break;
        const Stop *s = StopAt(u.mx, u.my);
        if (s && s->id == u.press_id) Tapped(*s, u.mx, u.my);
        else if (!s && u.press_hint && HintAt(u.mx, u.my) == u.press_hint) { // a hint: that button pressed (HintBar.OnHint)
            const char b = u.press_hint;
            HandleNav(b == 'A' ? Nav::Accept : b == 'B' ? Nav::Back : b == 'X' ? Nav::X : b == 'L' ? Nav::LB : b == 'R' ? Nav::RB
                      : b == 'S' ? Nav::Start : Nav::Y, false);
        } else if (u.press_id == "@scrim" && BesideLayer(u.mx, u.my)) {
            Back(); // the backdrop of the layer on top (the keyboard, a modal, the sidebar): it is dismissed
        }
        break;
    }
    case Pointer::Wheel:
        if (const RegionBox *r = RegionAt(u.mx, u.my)) { // ScrollMotion.GlideBy: 80 a notch, added to where it was going
            Scroll &sc = u.scroll[r->key];
            sc.target = std::clamp(sc.target - static_cast<float>(in.value) / 120.0f * 80.0f, 0.0f, r->max);
            u.scrolled_at = NowMs();
        }
        break;
    case Pointer::Back: // the mouse's back button: B
        UseMouse();
        HandleNav(Nav::Back, false);
        break;
    }
}

// The right stick (GamepadInput.Scroll, ScrollMotion.StickVelocity): a speed, squared past the 0.2 dead zone, 1600 a second at full
// tilt and up to 2.2 times that once held 1.2 s. It ALWAYS scrolls the pane in front (the user's rule), whatever has the focus:
// the largest scrolling region drawn last frame that is not the category list (a modal's or the sidebar's list when one is up,
// since those clear the page's regions). Like the wheel, it stops the focus pulling the view back until the focus moves.
std::atomic<float> g_stick{0}; // the right stick's tilt, -1..1, up positive (core.cpp, each pad reading)
uint64_t g_stick_since = 0, g_stick_at = 0;

void StickScroll(uint64_t now) {
    const float tilt = g_stick.load(), mag = std::fabs(tilt);
    const float dt = g_stick_at ? std::clamp(static_cast<float>(now - g_stick_at) / 1000.0f, 0.0f, 0.1f) : 0.0f;
    g_stick_at = now;
    if (mag <= 0.2f || g_ui.capturing || g_ui.kb.open) {
        g_stick_since = 0;
        return;
    }
    if (!g_stick_since) g_stick_since = now;
    const float held = static_cast<float>(now - g_stick_since) / 1000.0f;
    const float t = std::min(1.0f, (mag - 0.2f) / 0.8f);
    const float speed = t * t * 1600.0f * (1 + 1.2f * std::clamp(held / 1.2f, 0.0f, 1.0f));
    const RegionBox *pane = nullptr;
    for (const RegionBox &r : g_ui.regions) {
        if (r.key == "nav" || r.max <= 0) continue;
        if (!pane || (r.x1 - r.x0) * (r.y1 - r.y0) > (pane->x1 - pane->x0) * (pane->y1 - pane->y0)) pane = &r;
    }
    if (!pane) return;
    Scroll &sc = g_ui.scroll[pane->key];
    sc.target = std::clamp(sc.target - (tilt > 0 ? 1.0f : -1.0f) * speed * dt, 0.0f, pane->max); // up scrolls up
    g_ui.scrolled_at = now;
}

void ProcessInputs() {
    StickScroll(NowMs());
    std::vector<Input> inputs;
    inputs.swap(g_inputs);
    const uint64_t now = NowMs();
    for (const Input &in : inputs) {
        // a binding is being captured: the key or the button pressed is the runtime's, not a press in the page
        if (g_ui.capturing) continue;
        if (in.kind == Input::PointerIn) {
            HandlePointer(in);
            continue;
        }
        if (in.kind == Input::TypeIn) {
            g_ui.keyboard = true;
            g_ui.hands = Hands::Keyboard;
            KbKey(static_cast<uint32_t>(in.value), in.keyboard);
            continue;
        }
        g_ui.keyboard = in.keyboard;
        g_ui.hands = in.keyboard ? Hands::Keyboard : Hands::Gamepad;
        const Nav nav = static_cast<Nav>(in.value);
        bool held = false;
        if (nav == Nav::Left || nav == Nav::Right) {
            if (!in.repeat || g_ui.held_dir != nav) {
                g_ui.held_dir = nav;
                g_ui.held_since = now;
            }
            held = in.repeat && now - g_ui.held_since > 1000; // the menu's DownDuration > 1 s
        }
        HandleNav(nav, held);
    }
}

// ---------------------------------------------------------------- the header, the list, the hint bar
// The header (c:PageHeader): Icon.Settings and the title; its rule. Nothing at its right: the launcher's Settings page has
// no header content there (the view's clock is Infinity's, unused).
void DrawHeader(const OverlayView &v) {
    const OverlayPalette &p = g_p.pal;
    Icon("settings", 120, 68 - 25, 50, p.text, 1.8f);
    TextFit(Weight::Regular, 42, 188, 68 - 42 * kLine / 2, p.text, v.text.title, g_p.W - 188 - 116);
    RectFill(72, kHeader - 1.5f, g_p.W - 72, kHeader, p.rule);
}

// An entry of the category list: the launcher's (game, lobby) or one of the runtime's settings tabs ("set:N").
struct NavItem {
    std::string key, title, icon, heading;
    bool separator = false, locked = false, soon = false;
};

// The launcher's entries, then (plugin API 6) the runtime's settings tabs under the "Game Settings" group heading.
std::vector<NavItem> NavItems(const OverlayView &v) {
    std::vector<NavItem> items;
    for (const OverlayEntry &e : v.entries) items.push_back({e.key, e.title, e.icon, "", e.separator, e.locked, e.soon});
    const MkwPluginApi *api = RuntimeApi();
    if (!HasSettings() || !api) return items;
    const char *names[kMaxTabs] = {};
    int n = api->settings_tabs(names, kMaxTabs);
    n = std::clamp(n, 0, kMaxTabs);
    // The last tab, Hacks (Turbo, unlocking everything, the same randomness every time...), is left out on purpose: this page
    // is the one F1 opens in online lobbies and races too, where a hack is cheating. The simplest rule that cannot fail open:
    // never shown here (with menu_redirect the runtime's own menu only opens while this page cannot).
    // As the launcher's own game settings (SettingsViewModel.SyncGameCategories): one group under the "Game Settings" heading
    // (no rule before it), each tab with the icon of the launcher's category of the same name (RecompSettings.cs: Screen
    // Fullscreen, Graphics Star, Sound Volume, Controls Gamepad, General Globe, Advanced Settings).
    const int shown = n >= 3 ? n - 1 : n, advanced = n >= 3 ? n - 2 : -1;
    static const char *const icons[] = {"fullscreen", "star", "volume", "gamepad", "globe"};
    for (int i = 0; i < shown; ++i) {
        NavItem it;
        it.key = "set:" + std::to_string(i);
        it.title = names[i] && *names[i] ? Cut(names[i]) : "#" + std::to_string(i + 1);
        it.icon = i != advanced && i < static_cast<int>(std::size(icons)) ? icons[i] : "settings";
        if (i == 0) it.heading = v.text.game_settings;
        items.push_back(std::move(it));
    }
    return items;
}

// c:CategoryList: items 460 wide from x 112, 110 high with 6 above and below; its viewer scrolls (EdgePadding 130,
// FadeEdges 120); the rule at the right.
void DrawList(const std::vector<NavItem> &items, float dt) {
    const OverlayPalette &p = g_p.pal;
    const float x0 = 112, x1 = x0 + 460;
    g_ui.nav_keys.clear();
    Region r = BeginScroll("nav", kHeader, g_p.H - kHintBar, 592, 92, 130, false, 120);
    const float off = ScrollOffset("nav");
    float y = kHeader + 14 - off;
    for (const NavItem &e : items) {
        g_ui.nav_keys.push_back(e.key);
        if (e.separator) {
            RectFill(x0 + 38, y + 10, x1 - 38, y + 11.5f, p.rule);
            y += 21.5f;
        }
        if (!e.heading.empty()) {
            y += 22;
            TextFit(Weight::SemiBold, 23, x0 + 38, y, p.text_muted, e.heading, x1 - x0 - 38 - 24);
            y += 23 * kLine + 4;
        }
        const float top = y + 6, bottom = top + 110;
        const std::string id = "list:" + e.key;
        const bool selected = g_ui.entry == e.key, focused = Focused(id);
        HoverFill(id, x0, top, x1, bottom, 12);
        if (focused) FocusRing(x0, top, x1, bottom, 12, p.focus_fill);
        if (selected) RectFill(x0 + 32, top + 19, x0 + 38, top + 91, p.accent, 1.5f);
        const uint32_t fg = selected ? p.accent : p.text;
        float tx = x0 + 68;
        if (!e.icon.empty()) {
            Icon(e.icon, tx, top + 35, 40, fg, 1.8f);
            tx += 40 + 18;
        }
        float right = x1 - 24;
        if (e.locked) {
            Icon("lock", right - 30, top + 40, 30, fg, 2, 0.6f);
            right -= 30 + 14;
        }
        TextFit(Weight::Regular, 32, tx, top + (110 - 32 * kLine) / 2, fg, e.title, right - tx);
        AddStop(id, x0, top, x1, bottom, kList, nullptr);
        y = bottom + 6;
    }
    EndScroll(r, y + off - kHeader + 14, dt);
    RectFill(592, kHeader + 22, 593.5f, g_p.H - kHintBar, p.rule);
}

// The hint bar (HintBar): the rule from x0 to x1 at `top`, what is in the player's hands at icon_x (unless `picture` is
// false: a side panel's bar, InPanel), the hints right to left from `right`, `k` their scale (InPanel's 0.85). `taps`: its
// hints are buttons for the mouse now (the bar of the layer on top).
void DrawHintBar(float x0, float x1, float icon_x, float right, const std::vector<std::pair<char, std::string>> &hints, float k = 1,
                 bool picture = true, float top = -1, bool taps = true) {
    const OverlayPalette &p = g_p.pal;
    if (top < 0) top = g_p.H - kHintBar;
    const float cy = top + 56;
    RectFill(x0, top, x1, top + 1.5f, p.rule);
    // what is in the player's hands: the gamepad (with the "connected" dot), else the keyboard
    if (!picture) {
    } else if (g_ui.keyboard) {
        Icon("keyboard", icon_x, cy - 31, 62, p.glyph, 1.8f);
    } else {
        FillIcon(g_p.dl, "fill.gamepad", P(icon_x, cy - 33), 66 * g_p.s, C(p.glyph), C(p.background));
        if (g_ui.pad_present) {
            Disc(icon_x + 66 + 6 - 11, cy + 33 - 4 - 11, 11, p.background);
            Disc(icon_x + 66 + 6 - 11, cy + 33 - 4 - 11, 7, p.good);
        }
    }
    // right to left: each hint is padding 14, the glyph, 14, the label (34), padding 14; 6 between
    float x = right;
    for (auto it = hints.rbegin(); it != hints.rend(); ++it) {
        const float lw = TextW(Weight::Regular, 34 * k, it->second);
        const float gw = GlyphWidth(it->first, k);
        const float w = (14 + 14 + 14) * k + gw + lw;
        x -= w;
        // a hint is a button for the mouse (ChromeButton: Padding 14,10, Brush.Hover / Brush.Pressed), never a focus stop
        const float hy0 = cy - (21 + 10) * k, hy1 = cy + (21 + 10) * k;
        if (taps) {
            if (g_ui.hover_hint == it->first) {
                const bool down = g_ui.pressed && !g_ui.dragged && g_ui.press_hint == it->first;
                RectFill(x, hy0, x + w, hy1, down ? p.pressed : p.hover, 12 * k);
            }
            g_ui.hints.push_back({x, hy0, x + w, hy1, it->first});
        }
        Glyph(it->first, x + 14 * k, cy, k);
        Text(Weight::Regular, 34 * k, x + (14 + 14) * k + gw, cy - 34 * k * kLine / 2 - k, p.text, it->second);
        x -= 6 * k;
    }
}

// The page's bar: Friends (Y) when the launcher offers them (its DefaultHints), X Clear on a binding's cell, B, A. While the
// friends sidebar is open only the input picture (its buttons are the sidebar's own bar); a modal over the page: B Back, A OK.
void DrawHints(const OverlayView &v) {
    std::vector<std::pair<char, std::string>> hints;
    if (g_ui.friends) {
        // HintBar ShowHints=false: the picture only, dimmed with the page
    } else if (g_ui.modal.open) {
        hints = {{'B', v.text.back}, {'A', v.text.ok}};
    } else {
        if (v.friends.present && v.friends.show_hint) hints.push_back({'Y', v.friends.hint});
        const Stop *cur = FindStop(g_ui.focus);
        if (cur && cur->clear) hints.push_back({'X', v.text.clear});
        hints.push_back({'B', InPane() && g_ui.entry != "game" ? v.text.back : v.text.back_to_game});
        hints.push_back({'A', v.text.ok});
    }
    DrawHintBar(72, g_p.W - 72, 98, g_p.W - 88, hints, 1, true, -1, !g_ui.modal.open && !g_ui.friends && !g_ui.kb.open);
}

// ---------------------------------------------------------------- Game
// A Card (SurfaceAlt, r14, padding 32,26) with the game's live picture and its name, then Back to the Game (Primary) and Quit
// Game (Danger, asked first).
void DrawGame(const OverlayView &v) {
    const OverlayPalette &p = g_p.pal;
    const float x0 = kPaneX, x1 = g_p.W - kPaneRight, top = kHeader + 38;
    const float ph = kPictureHeight, pw = ph * 16 / 9;
    const float card_h = 26 + ph + 26;
    RectFill(x0, top, x1, top + card_h, p.surface_alt, 14);
    const float px0 = x0 + 32, py0 = top + 26;
    RectFill(px0, py0, px0 + pw, py0 + ph, p.surface, 12);
    if (!GamePicture(px0, py0, px0 + pw, py0 + ph, 12)) Icon("gamepad", px0 + pw / 2 - 48, py0 + ph / 2 - 48, 96, p.text_faint, 1.8f);
    const float tx = px0 + pw + 28, tw = x1 - 32 - tx;
    float ty = py0 + 4;
    ty += TextWrap(Weight::SemiBold, 42, tx, ty, p.text, v.game.name, tw, 42 * kLine); // Text.Title
    if (!v.game.status.empty()) {
        ty += 6;
        Icon("globe", tx, ty + 4, 28, p.text_muted, 2);
        TextWrap(Weight::Regular, 25, tx + 28 + 12, ty, p.text_muted, v.game.status, tw - 40, 36);
    }
    const float by = top + card_h + 40;
    ButtonSpec back;
    back.id = "game.back";
    back.kind = Kind::Primary;
    back.icon = "play";
    back.label = v.game.back_to_game;
    const float bx = x0 + Button(back, x0, by, [] { CloseOverlay(); });
    if (v.game.quit.present) {
        ButtonSpec quit;
        quit.id = "game.quit";
        quit.kind = Kind::Danger;
        quit.icon = "power";
        quit.label = v.game.quit.label;
        quit.enabled = !v.Busy("quitGame");
        const Confirm q = v.game.quit;
        Button(quit, bx + 24, by, [q] { Ask(q.title, q.body, q.yes, q.no, [] { Act("quitGame"); }, Kind::Danger); });
    }
}

// ---------------------------------------------------------------- Lobby
// Every name a player used in this online session, oldest first: "TurboShell · xX_Drift_Xx · NotTurbo".
std::string JoinNames(const LobbyPlayer &pl) {
    std::string out;
    for (const std::string &n : pl.names) {
        if (!out.empty()) out += " \xC2\xB7 ";
        out += n;
    }
    return out;
}

// Report: the reason (the server's, a ChoiceList), then Send Report asked first.
void AskReport(const ReportTexts &r, const std::string &handle, const std::string &name) {
    std::vector<ModalChoice> choices;
    for (const auto &[code, label] : r.reasons) {
        ModalChoice c;
        c.label = label;
        c.run = [r, handle, name, code = code, label = label] {
            Ask(r.title, name + " \xC2\xB7 " + label, r.send, r.no,
                [handle, code] { Act("report", Args({Str("id", handle), Str("reason", code)})); });
        };
        choices.push_back(std::move(c));
    }
    AskChoice(r.what, r.caption, std::move(choices), r.no);
}

// A player of the lobby (the launcher's Current Lobby player page, LobbyPlayerPage.xaml, as a modal): their name; the
// warning when they used more than one name (Warn, SemiBold); the Player ID the server gave them with its caption; every
// name under "NAMES · n"; Report (to the server's host; greyed with why) and Copy Report with its caption.
void OpenPlayer(const OverlayView &v, const LobbyPlayer &pl) {
    const LobbyPane &l = v.lobby;
    Modal m;
    m.title = pl.name;
    if (pl.renamed && !pl.renamed_body.empty()) m.paras.push_back({pl.renamed_body, ModalPara::Warning});
    if (!pl.player_id.empty()) {
        m.paras.push_back({l.id_label + ": " + pl.player_id, ModalPara::Plain});
        if (!l.id_caption.empty()) m.paras.push_back({l.id_caption, ModalPara::Muted});
    }
    if (!pl.names.empty()) {
        m.paras.push_back({FormatCount(l.names_header, pl.names.size()), ModalPara::Plain});
        m.paras.push_back({JoinNames(pl), ModalPara::Muted});
    }
    const std::string handle = pl.id, name = pl.name;
    if (pl.can_report && v.report.present) {
        const ReportTexts texts = v.report;
        const bool enabled = v.report.enabled && !v.Busy("report");
        m.actions.push_back({l.report, Kind::Outline, enabled, [texts, handle, name] { AskReport(texts, handle, name); },
                             v.report.enabled ? std::string() : v.report.why});
    }
    if (pl.can_copy_report)
        m.actions.push_back({l.copy_report, Kind::Outline, !v.Busy("copyReport"), [handle] {
                                 CloseModal();
                                 Act("copyReport", Args({Str("id", handle)}));
                             }, l.copy_report_caption});
    m.bottom = l.no;
    m.on_bottom = [] { CloseModal(); };
    ShowModal(std::move(m), "modal.bottom");
}

// One player of the lobby, as a row of the launcher's Current Lobby (LobbyPage.xaml): a CardButton (transparent, padding
// 16,12, margin 0,2: 96 high, 100 apart, no rule between them, no hover; its ring r16 over 4 more each side) with the
// avatar (72), the name (30) and every name used under it when there is more than one (22, muted); at the right the warning
// mark with its label on a renamed one, the "You" pill on the player's own row, and on every row the chevron (A opens the
// player). Its height.
float DrawPlayerRow(const OverlayView &v, const LobbyPlayer &pl, float x0, float y, float x1) {
    const OverlayPalette &p = g_p.pal;
    const LobbyPane &l = v.lobby;
    const std::string id = "lobby.row:" + pl.id;
    const float top = y + 2, h = 96, cy = top + h / 2;
    if (Focused(id)) FocusRing(x0 - 4, top - 4, x1 + 4, top + h + 4, 16, p.focus_fill);
    Avatar(x0 + 16 + 36, cy, 72, pl.initials, pl.disc);
    float right = x1 - 16;
    Icon("chevronRight", right - 30, cy - 15, 30, p.text_muted); // margin-left 18
    right -= 30 + 18;
    if (pl.you) { // the Pill (AccentSoft, 42 high, padding 18, margin-left 12) with "You", 22 SemiBold Accent
        const float w = TextW(Weight::SemiBold, 22, l.you) + 36;
        RectFill(right - w, cy - 21, right, cy + 21, p.accent_soft, 21);
        Text(Weight::SemiBold, 22, right - w + 18, cy - 22 * kLine / 2, p.accent, l.you);
        right -= w + 12;
    }
    if (pl.renamed && !pl.renamed_label.empty()) { // margin-left 12
        const float lw = TextW(Weight::SemiBold, 25, pl.renamed_label);
        Text(Weight::SemiBold, 25, right - lw, cy - 25 * kLine / 2, p.warn, pl.renamed_label);
        Icon("warning", right - lw - 10 - 30, cy - 15, 30, p.warn, 2.2f);
        right -= lw + 10 + 30 + 12;
    }
    const float tx = x0 + 16 + 72 + 20, max = std::max(10.0f, right - 12 - tx);
    const std::string names = pl.renamed ? JoinNames(pl) : std::string();
    if (names.empty()) {
        TextFit(Weight::Regular, 30, tx, cy - 30 * kLine / 2, p.text, pl.name, max);
    } else {
        const float block = 30 * kLine + 22 * kLine, ty = cy - block / 2;
        TextFit(Weight::Regular, 30, tx, ty, p.text, pl.name, max);
        TextFit(Weight::Regular, 22, tx, ty + 30 * kLine, p.text_muted, names, max);
    }
    const LobbyPlayer copy = pl;
    AddStop(id, x0, top, x1, top + h, kPane, [&v, copy] { OpenPlayer(v, copy); }); // yourself too: your ID and names
    return h + 4;
}

void DrawLobby(const OverlayView &v, float dt) {
    const OverlayPalette &p = g_p.pal;
    const LobbyPane &l = v.lobby;
    const float top = kHeader, bottom = g_p.H - kHintBar, x0 = kPaneX, x1 = g_p.W - kPaneRight;
    Region r = BeginScroll("lobby", top, bottom, g_p.W - 72, 593.5f);
    const float off = ScrollOffset("lobby");
    float y = top - off;
    if (l.in_lobby || !l.players.empty()) {
        y += Section(l.subtitle.empty() ? l.title : l.subtitle, x0, y, x1);
        y += 10;
        for (const LobbyPlayer &pl : l.players) y += DrawPlayerRow(v, pl, x0, y, x1);
    }
    // out of a lobby: only that (a Note: Text.Caption, margin 20,26,20,0)
    if (!l.note.empty()) y += 26 + TextWrap(Weight::Regular, 25, x0 + 20, y + 26, p.text_muted, l.note, x1 - x0 - 40, 36);
    EndScroll(r, y + off - top + 60, dt);
}

// ---------------------------------------------------------------- the runtime's settings (plugin API 6)
void OnSettingRow(const MkwSettingRow *row, void *user) {
    auto *rows = static_cast<std::vector<SetRow> *>(user);
    if (rows->size() >= kMaxSetRows) return;
    SetRow x;
    if (CopyRow(row, x)) rows->push_back(std::move(x));
}

// One tab replayed now (its labels in the menu language, its rows greyed by the runtime's rules).
std::vector<SetRow> ReplayTab(int tab) {
    std::vector<SetRow> rows;
    const MkwPluginApi *api = RuntimeApi();
    if (HasSettings() && api) api->settings_rows(tab, OnSettingRow, &rows);
    return rows;
}

// A change, as the runtime's menu makes it (saved by the runtime a moment later).
void SetValue(int tab, const std::string &id, const std::string &value) {
    const MkwPluginApi *api = RuntimeApi();
    if (!HasSettings() || !api) return;
    if (api->settings_set(tab, id.c_str(), value.c_str()) != 0)
        Log("ingame: the runtime did not take %s = \"%s\" (tab %d): unknown or greyed out", id.c_str(), value.c_str(), tab);
}

// Reset all settings to defaults: the launcher's question (Reset, Danger; Bottom Cancel), then the runtime resets without its popup.
void AskReset(const OverlayView &v, const SetRow &row) {
    Ask(row.label, row.desc, v.text.reset, v.text.cancel, [] {
        const MkwPluginApi *api = RuntimeApi();
        if (HasSettings() && MKWMP_API_HAS(api, settings_confirm_reset)) {
            const int r = api->settings_confirm_reset();
            Log("ingame: reset all settings to defaults%s", r == 0 ? "" : ": the runtime refused");
        }
    }, Kind::Danger);
}

// The captions under a setting's row: its description while it has the focus (the menu's right pane), its note (Accent, or Warn
// for a warning), "after restart" for a setting that takes effect at the next start.
std::vector<Caption> SetCaptions(const OverlayView &v, const SetRow &r, bool focused) {
    const OverlayPalette &p = g_p.pal;
    std::vector<Caption> out;
    if (focused && !r.desc.empty()) out.push_back({r.desc, p.text_muted});
    if (!r.note.empty()) out.push_back({r.note, r.Has(MKW_SETF_WARNING) ? p.warn : p.accent});
    else if (r.Has(MKW_SETF_RESTART)) out.push_back({v.text.after_restart, p.text_muted});
    return out;
}

// c:ConsoleSlider: the label, the 420 track (the bar 10 high, r5, Accent up to the thumb and Track after it, each reaching 8
// under the 36 thumb: Knob with a 5 Accent ring), the value text (Accent, right-aligned); 104 high with its rule, no hover.
float SliderRow(const OverlayView &v, int tab, const SetRow &r, const std::string &sid, float x0, float y, float x1) {
    const OverlayPalette &p = g_p.pal;
    const float h0 = 104, cy = y + h0 / 2;
    const bool focused = Focused(sid);
    const float a = r.Off() ? 0.4f : 1.0f;
    RectFill(x0, y + h0 - 1.5f, x1, y + h0, p.rule);
    if (focused) FocusRing(x0 - 10, y - 3, x1 + 10, y + h0 + 3, 12, p.focus_fill);
    if (!r.Has(MKW_SETF_DEFAULT)) Disc(x0 + 2 + 5, y + 47 + 5, 5, p.accent);
    // the value's column is 110 wide in the launcher; a longer value (the runtime's "Automatic") widens it, the track stays 420
    const std::string shown = r.value_text.empty() ? SetNumber(r.num, r.step) : r.value_text;
    const float vw = std::min(300.0f, std::max(110.0f, TextW(Weight::Regular, 32, shown)));
    const float vx1 = x1 - 20, tx1 = vx1 - vw, tx0 = tx1 - 420;
    TextFit(Weight::Regular, 32, vx1 - std::min(vw, TextW(Weight::Regular, 32, shown)), cy - 32 * kLine / 2, p.accent, shown, vw, a);
    const float f = SliderFraction(r), thumb = tx0 + 18 + (420 - 36) * f;
    RectFill(thumb + 18 - 8, cy - 5, tx1, cy + 5, p.track, 5, a);
    RectFill(tx0, cy - 5, thumb - 18 + 8, cy + 5, p.accent, 5, a);
    Disc(thumb, cy, 18, p.accent, a);
    Disc(thumb, cy, 13, p.knob, a);
    TextFit(Weight::Regular, 32, x0 + 20, cy - 32 * kLine / 2, r.Off() ? p.text_faint : p.text, r.label, tx0 - 32 - x0 - 20);
    float h = h0;
    const auto caps = SetCaptions(v, r, focused);
    if (!caps.empty()) {
        float cyy = y + h0 + 14;
        for (const Caption &c : caps) cyy += TextWrap(Weight::Regular, 25, x0 + 20, cyy, c.colour, c.text, x1 - x0 - 40, 36);
        h = cyy - y + 20;
    }
    Stop &s = AddStop(sid, x0, y, x1, y + h0, kPane, nullptr);
    if (!r.Off()) {
        s.step = [tab, r](int dir, bool held) {
            std::string out;
            if (SliderStep(r, dir, held, out)) SetValue(tab, r.id, out);
        };
        s.tap = [tab, r, tx0](float x, float) { // IsMoveToPointEnabled: the value under the pointer
            std::string out;
            if (x >= tx0 - 18 && x <= tx0 + 420 + 18 && SliderAt(r, (x - tx0 - 18) / (420 - 36), out)) SetValue(tab, r.id, out);
        };
    }
    return h;
}

// A binding's row (the runtime's remapping rows): the label, then its three cells (key 1, key 2, the controller), each a
// stop of its own drawn as the launcher's text box (Surface, the Outline 2.5, r12); A captures the next key or button
// for it, X clears it. The cell being captured is outlined in Accent.
constexpr float kBindCell = 230, kBindGap = 14;
float BindCellX(float x1, int i) { return x1 - 20 - 3 * kBindCell - 2 * kBindGap + static_cast<float>(i) * (kBindCell + kBindGap); }

// The binding rows' column titles (the runtime's INFO row "##bind_header", its cells 0..2: Key 1, Key 2, Controller): each
// centred over its column, as the game settings' group heading (25 SemiBold muted), margin 20 above, 6 below. Its height.
float BindHeader(const SetRow &r, float y, float x1) {
    y += 20;
    for (int i = 0; i < 3; ++i) {
        const float cx0 = BindCellX(x1, i), tw = std::min(kBindCell, TextW(Weight::SemiBold, 25, r.cells[i]));
        TextFit(Weight::SemiBold, 25, cx0 + (kBindCell - tw) / 2, y, g_p.pal.text_muted, r.cells[i], kBindCell);
    }
    return 20 + 25 * kLine + 6;
}

float BindRow(const OverlayView &v, int tab, const SetRow &r, const std::string &sid, float x0, float y, float x1) {
    const OverlayPalette &p = g_p.pal;
    const float h0 = 104, cy = y + h0 / 2, cw = kBindCell, ch = 72;
    RectFill(x0, y + h0 - 1.5f, x1, y + h0, p.rule);
    const float cells_x0 = BindCellX(x1, 0);
    bool any_focus = false;
    for (int i = 0; i < 3; ++i) {
        const std::string cid = sid + "#" + std::to_string(i);
        const float cx0 = BindCellX(x1, i), cx1 = cx0 + cw;
        const bool on = r.cell_enabled[i] && !r.Off();
        const bool focused = Focused(cid), capturing = r.Has(MKW_SETF_CAPTURE) && r.capture_cell == i;
        any_focus |= focused;
        const float a = on ? 1.0f : 0.45f;
        RectFill(cx0, cy - ch / 2, cx1, cy + ch / 2, p.surface, 12, a);
        RectLine(cx0, cy - ch / 2, cx1, cy + ch / 2, capturing ? p.accent : p.outline, 12, 2.5f, a);
        if (on) HoverFill(cid, cx0, cy - ch / 2, cx1, cy + ch / 2, 12);
        if (focused) FocusRing(cx0, cy - ch / 2, cx1, cy + ch / 2, 12, p.focus_fill);
        const std::string &t = r.cells[i];
        const float tw = std::min(cw - 32, TextW(Weight::Regular, 30, t));
        TextFit(Weight::Regular, 30, (cx0 + cx1) / 2 - tw / 2, cy - 30 * kLine / 2, capturing ? p.accent : on ? p.text : p.text_faint, t, cw - 32, a);
        Stop &s = AddStop(cid, cx0, cy - ch / 2, cx1, cy + ch / 2, kPane, nullptr);
        if (on) {
            const std::string id = r.id;
            s.activate = [tab, id, i] {
                SetValue(tab, id, BindCapture(i));
                g_ui.capturing = true; // what follows in this frame is the runtime's to catch
            };
            s.clear = [tab, id, i] { SetValue(tab, id, BindClear(i)); };
        }
    }
    TextFit(Weight::Regular, 32, x0 + 20, cy - 32 * kLine / 2, r.Off() ? p.text_faint : p.text, r.label, cells_x0 - 32 - x0 - 20);
    float h = h0;
    const auto caps = SetCaptions(v, r, any_focus);
    if (!caps.empty()) {
        float cyy = y + h0 + 14;
        for (const Caption &c : caps) cyy += TextWrap(Weight::Regular, 25, x0 + 20, cyy, c.colour, c.text, x1 - x0 - 40, 36);
        h = cyy - y + 20;
    }
    return h;
}

// One of the runtime's tabs, its rows as the launcher's: a group heading as the game settings' (25 SemiBold muted, margin
// 20,34,20,6), a paragraph as a Note (Text.Caption; a warning in Warn), a toggle as a Toggle row, a choice as a Chevron row
// (A: the ChoiceList; left / right step), a slider as a ConsoleSlider, a button as a Plain row (its value as a Value), what
// is only shown as a Value row (not a stop), a binding as a row of three cells. A greyed row is TextFaint and inert.
void DrawSettings(const OverlayView &v, int tab, float dt) {
    const OverlayPalette &p = g_p.pal;
    const MkwPluginApi *api = RuntimeApi();
    const std::vector<SetRow> rows = ReplayTab(tab);
    g_ui.capturing = std::any_of(rows.begin(), rows.end(), [](const SetRow &r) { return r.kind == MKW_SET_BIND && r.Has(MKW_SETF_CAPTURE); });
    const std::string key = "set:" + std::to_string(tab);
    const float top = kHeader, bottom = g_p.H - kHintBar, px0 = kPaneX, x1 = g_p.W - kPaneRight;
    Region region = BeginScroll(key, top, bottom, g_p.W - 72, 593.5f);
    const float off = ScrollOffset(key);
    float y = top + 14 - off;
    // the settings could not be saved (the runtime's words): a warning line first
    if (MKWMP_API_HAS(api, settings_status)) {
        const char *status = api->settings_status();
        if (status && *status) y += 16 + TextWrap(Weight::Regular, 25, px0 + 20, y + 16, p.warn, Cut(status), x1 - px0 - 40, 36);
    }
    std::set<std::string> seen;
    for (const SetRow &r : rows) {
        const float x0 = px0 + (r.Has(MKW_SETF_INDENT) ? 44.0f : 0.0f);
        std::string sid = "row:" + std::to_string(tab) + ":" + r.id;
        for (int k = 2; seen.count(sid); ++k) sid = "row:" + std::to_string(tab) + ":" + r.id + "~" + std::to_string(k);
        seen.insert(sid);
        const bool off_row = r.Off();
        switch (r.kind) {
        case MKW_SET_GROUP:
            y += 34;
            TextFit(Weight::SemiBold, 25, x0 + 20, y, p.text_muted, r.label, x1 - x0 - 40);
            y += 25 * kLine + 6;
            break;
        case MKW_SET_TEXT:
            y += 16 + TextWrap(Weight::Regular, 25, x0 + 20, y + 16, r.Has(MKW_SETF_WARNING) ? p.warn : p.text_muted, r.label, x1 - x0 - 40, 36);
            if (!r.note.empty()) y += TextWrap(Weight::Regular, 25, x0 + 20, y, p.accent, r.note, x1 - x0 - 40, 36);
            y += 8;
            break;
        case MKW_SET_TOGGLE: {
            RowSpec spec;
            spec.id = sid, spec.label = r.label, spec.kind = RowKind::Toggle, spec.on = r.value == "1";
            spec.enabled = !off_row, spec.dot = !r.Has(MKW_SETF_DEFAULT);
            spec.captions = SetCaptions(v, r, Focused(sid));
            const std::string id = r.id, flip = ToggleFlip(r);
            Stop *s = nullptr;
            y += Row(spec, x0, y, x1, [tab, id, flip] { SetValue(tab, id, flip); }, &s);
            if (s && !off_row) s->step = [tab, id, flip](int, bool) { SetValue(tab, id, flip); }; // any step flips it, as in the menu
            break;
        }
        case MKW_SET_CHOICE: {
            RowSpec spec;
            spec.id = sid, spec.label = r.label, spec.kind = RowKind::Chevron;
            spec.value = !r.value_text.empty() ? r.value_text : r.current >= 0 ? r.names[static_cast<size_t>(r.current)] : r.value;
            spec.enabled = !off_row, spec.dot = !r.Has(MKW_SETF_DEFAULT);
            spec.captions = SetCaptions(v, r, Focused(sid));
            const std::string cancel = v.text.cancel;
            Stop *s = nullptr;
            y += Row(spec, x0, y, x1, [tab, r, cancel] {
                std::vector<ModalChoice> choices;
                for (size_t i = 0; i < r.values.size(); ++i) {
                    ModalChoice c;
                    c.label = r.names[i];
                    c.selected = static_cast<int>(i) == r.current;
                    c.run = [tab, id = r.id, value = r.values[i]] {
                        CloseModal();
                        SetValue(tab, id, value);
                    };
                    choices.push_back(std::move(c));
                }
                AskChoice(r.label, r.desc, std::move(choices), cancel);
            }, &s);
            if (s && !off_row) s->step = [tab, r](int dir, bool) {
                std::string out;
                if (ChoiceStep(r, dir, out)) SetValue(tab, r.id, out);
            };
            break;
        }
        case MKW_SET_SLIDER: y += SliderRow(v, tab, r, sid, x0, y, x1); break;
        case MKW_SET_BUTTON: {
            RowSpec spec;
            const bool reset = r.id == kResetId;
            spec.id = sid, spec.label = r.label, spec.value = r.value_text, spec.enabled = !off_row;
            spec.kind = r.value_text.empty() ? RowKind::Plain : RowKind::Value;
            if (reset) spec.icon = "refresh";
            spec.captions = SetCaptions(v, r, Focused(sid));
            const SetRow copy = r;
            const std::string id = r.id;
            y += Row(spec, x0, y, x1, [&v, tab, copy, id, reset] {
                if (reset) AskReset(v, copy); // its set "press" is refused: asked here, then settings_confirm_reset
                else SetValue(tab, id, "press");
            });
            break;
        }
        case MKW_SET_INFO: {
            if (r.id == "##bind_header") { // not a row: the titles of the binding rows' columns
                y += BindHeader(r, y, x1);
                break;
            }
            RowSpec spec;
            spec.id = sid, spec.label = r.label, spec.value = r.value_text, spec.kind = RowKind::Value, spec.stop = false;
            spec.enabled = !off_row;
            spec.captions = SetCaptions(v, r, false);
            y += Row(spec, x0, y, x1, nullptr);
            break;
        }
        case MKW_SET_BIND: y += BindRow(v, tab, r, sid, x0, y, x1); break;
        default: break; // a kind of a later runtime: not drawn
        }
    }
    EndScroll(region, y + off - top + 60, dt);
}

// ---------------------------------------------------------------- the modal (c:ModalHost)
// The Dim backdrop (fading in 140 ms), the card 1080 wide (Modal fill, r14; opacity in 160 ms, scaled from 0.96 in 200 ms):
// content margin 112,88,112,56, the title (34), the body (27, line height 40, scrolling past 330), the content (a ChoiceList:
// scrolling past 452, padding 14,4,22,4), the actions (630 wide, margin 0,8), the Bottom button (112 high). A card taller
// than the screen allows gives up room in its list and its body (both scroll) so that it stays clear of the hint bar.
void DrawModal(float dt) {
    const OverlayPalette &p = g_p.pal;
    Modal &m = g_ui.modal;
    const uint64_t now = NowMs();
    const float backdrop = std::min(1.0f, static_cast<float>(now - g_ui.modal_since) / 140.0f);
    const float t = static_cast<float>(now - m.opened_at);
    const float card_a = std::min(1.0f, t / 160.0f), scale = 0.96f + 0.04f * EaseOut(t / 200.0f);
    RectFill(0, 0, g_p.W, g_p.H, p.dim, 0, backdrop);
    const float w = 1080, x0 = (g_p.W - w) / 2, x1 = x0 + w;
    const float inner = w - 224;
    const auto title = Lines(Weight::Regular, 34, m.title, inner);
    // the body: its text, then its paragraphs (each in its own tone), 27 with a line height of 40, wrapped 20 short of the edge
    struct BodyLine {
        std::string text;
        ModalPara::Tone tone;
    };
    std::vector<BodyLine> body;
    for (auto &line : Lines(Weight::Regular, 27, m.body, inner - 20)) body.push_back({std::move(line), ModalPara::Muted});
    for (const ModalPara &para : m.paras) {
        const Weight wt = para.tone == ModalPara::Warning ? Weight::SemiBold : Weight::Regular;
        for (auto &line : Lines(wt, 27, para.text, inner - 20)) body.push_back({std::move(line), para.tone});
    }
    const float body_full = static_cast<float>(body.size()) * 40;
    float body_view = std::min(330.0f, body_full); // MaxHeight 330: past it the body scrolls
    float choices_h = 0;
    for (const ModalChoice &c : m.choices) choices_h += 104 + (c.caption.empty() ? 0.0f : 14 + 36 * static_cast<float>(Lines(Weight::Regular, 25, c.caption, inner - 76).size()) + 20);
    float choices_view = m.choices.empty() ? 0.0f : std::min(452.0f, choices_h + 8);
    // an action's caption (Text.Caption: 25, line height 36, muted) under its button, centred on the card's content
    std::vector<std::vector<std::string>> captions;
    float actions_h = m.actions.empty() ? 0.0f : 40;
    for (const ModalAction &a : m.actions) {
        captions.push_back(Lines(Weight::Regular, 25, a.caption, inner));
        actions_h += 88 + 16 + (captions.back().empty() ? 0.0f : 36 * static_cast<float>(captions.back().size()) + 8);
    }
    const float bottom_h = m.bottom.empty() ? 0.0f : 112.0f;
    const auto height = [&] {
        float h = 88 + static_cast<float>(title.size()) * 34 * kLine;
        if (!body.empty()) h += 12 + body_view;
        if (!m.choices.empty()) h += 24 + choices_view;
        return h + actions_h + 56;
    };
    // The card stays on the screen, clear of the hint bar: 40 from the top, 16 above the hint bar at most. Taller, the
    // option list and the body give way (each keeps two lines first, then one); both scroll.
    const float room = g_p.H - kHintBar - 16 - 40;
    const auto shrink = [&](float &view, float keep) {
        const float over = height() + bottom_h - room;
        if (over > 0 && view > keep) view = std::max(keep, view - over);
    };
    shrink(choices_view, std::min(choices_view, 2 * 104.0f + 8));
    shrink(body_view, std::min(body_view, 2 * 40.0f));
    shrink(choices_view, std::min(choices_view, 104.0f + 8));
    shrink(body_view, std::min(body_view, 40.0f));
    const float h = height(), total = h + bottom_h;
    float y0 = (g_p.H - total) / 2; // centred (ModalHost), moved up off the hint bar
    if (y0 + total > g_p.H - kHintBar - 16) y0 = std::max(std::min(40.0f, (g_p.H - total) / 2), g_p.H - kHintBar - 16 - total);
    const int v0 = VtxMark();
    const float page_alpha = g_p.alpha;
    g_p.alpha = page_alpha * card_a;
    RectFill(x0, y0, x1, y0 + total, p.modal, 14);
    g_ui.modal_x0 = x0, g_ui.modal_y0 = y0, g_ui.modal_x1 = x1, g_ui.modal_y1 = y0 + total; // a tap beside it dismisses it
    float y = y0 + 88;
    for (const auto &line : title) {
        Text(Weight::Regular, 34, x0 + 112, y, p.text, line);
        y += 34 * kLine;
    }
    if (!body.empty()) {
        y += 12;
        Region r = BeginScroll("modal.body", y, y + body_view, x1 - 112, x0 + 112, 48);
        float ly = y - ScrollOffset("modal.body");
        for (const BodyLine &line : body) {
            if (ly + 40 > y && ly < y + body_view) {
                const bool warn = line.tone == ModalPara::Warning;
                Text(warn ? Weight::SemiBold : Weight::Regular, 27, x0 + 112, ly, warn ? p.warn : line.tone == ModalPara::Plain ? p.text : p.text_muted, line.text);
            }
            ly += 40;
        }
        EndScroll(r, body_full, dt);
        y += body_view;
    }
    if (!m.choices.empty()) {
        y += 24;
        Region r = BeginScroll("modal", y, y + choices_view, x1 - 112, x0 + 112, 48);
        const float off = ScrollOffset("modal");
        float cy = y + 4 - off;
        for (size_t i = 0; i < m.choices.size(); ++i) {
            RowSpec row;
            row.id = "modal.choice:" + std::to_string(i);
            row.label = m.choices[i].label;
            row.check = m.choices[i].selected;
            row.area = kModal;
            if (!m.choices[i].caption.empty()) row.captions.push_back({m.choices[i].caption, p.text_muted});
            cy += Row(row, x0 + 112 + 14, cy, x1 - 112 - 22, m.choices[i].run);
        }
        EndScroll(r, cy + off - y + 4, dt);
        y += choices_view;
    }
    if (!m.actions.empty()) {
        y += 40;
        for (size_t i = 0; i < m.actions.size(); ++i) {
            ButtonSpec b;
            b.id = "modal.action:" + std::to_string(i);
            b.label = m.actions[i].label;
            b.kind = m.actions[i].kind;
            b.enabled = m.actions[i].enabled;
            b.width = 630;
            b.area = kModal;
            Button(b, (g_p.W - 630) / 2, y + 8, m.actions[i].run);
            y += 88 + 16;
            if (!captions[i].empty()) {
                for (const std::string &line : captions[i]) {
                    Text(Weight::Regular, 25, (g_p.W - TextW(Weight::Regular, 25, line)) / 2, y, p.text_muted, line);
                    y += 36;
                }
                y += 8;
            }
        }
    }
    if (!m.bottom.empty()) {
        ButtonSpec b;
        b.id = "modal.bottom";
        b.kind = Kind::Bottom;
        b.label = m.bottom;
        b.width = w;
        b.height = 112;
        b.em = 34;
        b.weight = Weight::Regular;
        b.area = kModal;
        auto run = m.on_bottom;
        Button(b, x0, y0 + h, [run] { if (run) run(); else CloseModal(); });
    }
    g_p.alpha = page_alpha;
    VtxScale(v0, g_p.W / 2, y0 + total / 2, scale);
}

// ---------------------------------------------------------------- the friends sidebar (Views/FriendsPanel.xaml)
// The launcher's panel that slides in from the right over the dimmed page (MainWindow.xaml: FriendsScrim, a SlideHost 700
// wide, in 240 ms cubic out, out 180 ms cubic in), Background with its left corners 30: the header (Icon.Friends 48, the
// title, the summary, the rule), on Nextendo the player's friend code with Copy, the "add a friend" field with Add, Current
// Lobby, the one message line, then the list in sections (a SmoothScrollViewer, padding 44,0,44,18); its own hint bar
// (InPanel) at its bottom. Without a server: the locked state only. What it shows and what its buttons do is the launcher's
// (FriendsPanelModel, through the view's "friends" and the friend* actions); the mod draws and asks first where the launcher
// asks first (Remove, Block).

// The stop that stands for a line (where the focus goes when the line before it went): a request's Accept, a friend's card,
// a sent request's Cancel, a player met's Add; "" for a section or a request sent on Nextendo.
std::string LineStop(const FriendRow &r) {
    if (r.kind == "request") return "fr.accept:" + r.key;
    if (r.kind == "friend" || r.kind == "nxFriend") return "fr.row:" + r.key;
    if (r.kind == "sent") return "fr.cancel:" + r.key;
    if (r.kind == "person" && !r.action.empty()) return "fr.act:" + r.key;
    return "";
}

// FriendsPanelViewModel.FocusNextTo: the line after this one (else the one before) takes the focus when this one goes.
void FocusNextTo(const std::vector<FriendRow> &rows, const std::string &key) {
    size_t at = rows.size();
    for (size_t i = 0; i < rows.size(); ++i)
        if (rows[i].key == key) at = i;
    if (at == rows.size()) return;
    std::string next;
    for (size_t i = at + 1; i < rows.size() && next.empty(); ++i)
        if (rows[i].kind != "section") next = LineStop(rows[i]).empty() ? "-" : LineStop(rows[i]);
    for (size_t i = at; i-- > 0 && next.empty();)
        if (rows[i].kind != "section") next = LineStop(rows[i]).empty() ? "-" : LineStop(rows[i]);
    if (!next.empty() && next != "-") SetFocus(next, kPanel);
}

std::string KeyArgs(const std::string &key) { return Args({Str("key", key)}); }

// A on a friend (an MKWMP server's): the small menu, Remove Friend asked first (FriendsPanelViewModel.OpenFriend).
// On Nextendo: Add to / Remove from Favorites, Remove Friend and Block, both asked first (OpenNextendoFriend).
void OpenFriendMenu(const OverlayView &v, const FriendRow &row) {
    const FriendsTexts t = v.friends.text;
    const std::vector<FriendRow> rows = v.friends.rows;
    const std::string key = row.key, name = row.name, cancel = v.text.cancel;
    const bool nextendo = row.kind == "nxFriend";
    Modal m;
    m.title = row.name;
    m.body = nextendo && !row.code.empty() ? row.text + "\n" + row.code : row.text;
    if (nextendo) {
        const bool favorite = row.favorite;
        m.actions.push_back({favorite ? t.unfavorite : t.favorite, Kind::Outline, true, [key, favorite] {
                                 CloseModal(); // it moves in the list: the focus goes with it (its stop keeps its key)
                                 Act("friendFavorite", Args({Str("key", key), std::string("\"favorite\":") + (favorite ? "false" : "true")}));
                             }, ""});
    }
    m.actions.push_back({t.remove, Kind::Outline, true, [t, rows, key, name, cancel] {
                             Ask(t.remove_title, FormatName(t.remove_body, name), t.remove_yes, cancel, [rows, key] {
                                 FocusNextTo(rows, key);
                                 Act("friendRemove", KeyArgs(key));
                             });
                         }, ""});
    if (nextendo)
        m.actions.push_back({t.block, Kind::Outline, true, [t, rows, key, name, cancel] {
                                 Ask(t.block_title, FormatName(t.block_body, name), t.block, cancel, [rows, key] {
                                     FocusNextTo(rows, key);
                                     Act("friendBlock", KeyArgs(key));
                                 });
                             }, ""});
    m.bottom = v.text.close;
    m.on_bottom = [] { CloseModal(); };
    ShowModal(std::move(m), "modal.bottom");
}

// A small button inside a line of the list (FriendsPanel.xaml's RowButton: 64 high, padding 24,0, 24 SemiBold, no MinWidth).
ButtonSpec RowButton(const std::string &id, Kind kind, const std::string &label) {
    ButtonSpec b;
    b.id = id, b.kind = kind, b.label = label;
    b.height = 64, b.pad = 24, b.min_width = 0, b.em = 24;
    b.area = kPanel;
    return b;
}

// The name and the line under it, centred on cy (30, then 22 in Text.Small: TextMuted).
void NameAndNote(const std::string &name, const std::string &note, float x, float cy, float max, float a = 1) {
    const OverlayPalette &p = g_p.pal;
    const float block = 30 * kLine + 22 * kLine, ty = cy - block / 2;
    TextFit(Weight::Regular, 30, x, ty, p.text, name, max, a);
    TextFit(Weight::Regular, 22, x, ty + 30 * kLine, p.text_muted, note, max, a);
}

// One line of the list from lx0 to lx1 at y: its height.
float DrawFriendRow(const OverlayView &v, const FriendRow &r, float lx0, float y, float lx1) {
    const OverlayPalette &p = g_p.pal;
    const FriendsPane &f = v.friends;
    const std::vector<FriendRow> &rows = f.rows;
    if (r.kind == "section") { // c:SectionHeader, margin 6,22,6,6 (its text 28: the template's own size)
        y += 22;
        const float line = 28 * kLine;
        RectFill(lx0 + 6, y + (line - 34) / 2, lx0 + 6 + 5, y + (line + 34) / 2, p.bar, 1.5f);
        TextFit(Weight::Regular, 28, lx0 + 6 + 5 + 16, y, p.text, r.text, lx1 - lx0 - 12 - 21);
        RectFill(lx0 + 6, y + line + 16, lx1 - 6, y + line + 17.5f, p.rule);
        return 22 + line + 17.5f + 6;
    }
    const std::string key = r.key;
    if (r.kind == "friend" || r.kind == "nxFriend") {
        // a CardButton (transparent, padding 16,10, margin 0,2; its ring r16 over 4 more each side): the avatar with the
        // presence dot, the name; an MKWMP friend's state at the right (24 SemiBold), a Nextendo friend's under the name (22
        // SemiBold) with the star of a favourite and the friend code at the right (19, TextFaint)
        const std::string id = "fr.row:" + key;
        const float top = y + 2, h = 92, cy = top + h / 2;
        if (FocusedIn(id, kPanel)) FocusRing(lx0 - 4, top - 4, lx1 + 4, top + h + 4, 16, p.focus_fill);
        Avatar(lx0 + 16 + 36, cy, 72, r.initials, r.disc, 1, PresenceOf(r.presence));
        const uint32_t state = r.state == "playing" ? p.accent : r.state == "online" ? p.good : p.text_faint;
        const float tx = lx0 + 16 + 72 + 20;
        float right = lx1 - 16 - 6;
        if (r.kind == "friend") {
            const float sw = TextW(Weight::SemiBold, 24, r.text);
            Text(Weight::SemiBold, 24, right - sw, cy - 24 * kLine / 2, state, r.text);
            TextFit(Weight::Regular, 30, tx, cy - 30 * kLine / 2, p.text, r.name, std::max(10.0f, right - sw - 12 - tx));
        } else {
            const float cw = TextW(Weight::Regular, 19, r.code);
            if (!r.code.empty()) Text(Weight::Regular, 19, right - cw, cy - 19 * kLine / 2, p.text_faint, r.code);
            right -= cw + 12;
            const float block = 30 * kLine + 22 * kLine, ty = cy - block / 2;
            const float max = std::max(10.0f, std::min(290.0f, right - tx - (r.favorite ? 34 : 0)));
            TextFit(Weight::Regular, 30, tx, ty, p.text, r.name, max);
            if (r.favorite) Icon("star", tx + std::min(max, TextW(Weight::Regular, 30, r.name)) + 10, ty + (30 * kLine - 24) / 2 + 2, 24, p.warn, 2.2f);
            TextFit(Weight::SemiBold, 22, tx, ty + 30 * kLine, state, r.text, std::max(10.0f, right - tx));
        }
        const FriendRow copy = r;
        AddStop(id, lx0, top, lx1, top + h, kPanel, [&v, copy] { OpenFriendMenu(v, copy); });
        return h + 4;
    }
    // a request (Accept / Decline), a request sent (Cancel), someone on Nextendo (faded; Add on a player met): margin 16,8,6,8
    const float top = y + 8, cy = top + 36, rx0 = lx0 + 16, rx1 = lx1 - 6;
    const bool faded = r.kind != "request";
    Avatar(rx0 + 36, cy, 72, r.initials, r.disc, faded ? 0.7f : 1);
    float right = rx1;
    if (r.kind == "request") {
        ButtonSpec decline = RowButton("fr.decline:" + key, Kind::Secondary, f.text.decline);
        ButtonSpec accept = RowButton("fr.accept:" + key, Kind::Primary, f.text.accept);
        const float dw = ButtonWidth(decline), aw = ButtonWidth(accept);
        Button(accept, right - dw - 10 - aw, cy - 32, [rows, key] {
            FocusNextTo(rows, key);
            Act("friendAccept", KeyArgs(key));
        });
        Button(decline, right - dw, cy - 32, [rows, key] {
            FocusNextTo(rows, key);
            Act("friendDecline", KeyArgs(key));
        });
        right -= dw + 10 + aw;
    } else if (r.kind == "sent" || !r.action.empty()) {
        const bool sent = r.kind == "sent";
        ButtonSpec b = RowButton((sent ? "fr.cancel:" : "fr.act:") + key, Kind::Secondary, sent ? f.text.cancel : r.action);
        const float bw = ButtonWidth(b);
        Button(b, right - bw, cy - 32, [rows, key, sent] {
            FocusNextTo(rows, key);
            Act(sent ? "friendCancel" : "friendAddMet", KeyArgs(key));
        });
        right -= bw;
    }
    const float tx = rx0 + 72 + 20;
    NameAndNote(r.name, r.text, tx, cy, std::max(10.0f, right - 12 - tx));
    return 8 + 72 + 8;
}

// c:Spinner (56 here): the Track ring and a quarter arc in TextMuted, a turn every 0.9 s.
void Spinner(float cx, float cy, float size) {
    const OverlayPalette &p = g_p.pal;
    const float k = size / 44, r = 18 * k;
    g_p.dl->AddCircle(P(cx, cy), r * g_p.s, C(p.track), 64, 4 * k * g_p.s);
    const float a0 = static_cast<float>(NowMs() % 900) / 900.0f * 6.2831853f - 1.5707963f;
    g_p.dl->PathArcTo(P(cx, cy), r * g_p.s, a0, a0 + 1.5707963f, 24);
    g_p.dl->PathStroke(C(p.text_muted), 0, 4 * k * g_p.s);
}

// The field's text now: what was just typed until the launcher's next view, then what the launcher keeps there.
std::string FieldText(const OverlayView &v) {
    if (g_ui.typed_live && v.seq != g_ui.typed_seq) g_ui.typed_live = false;
    return g_ui.typed_live ? g_ui.typed : v.friends.entry;
}

// A on the field: the on-screen keyboard, with the field's text, its title and its rule (TextEntry: the box's Title, Charset,
// MaxLength); the focus on its first key (the digits' 1, or q).
void OpenKeyboard(const OverlayView &v) {
    Ui &u = g_ui;
    const FriendsPane &f = v.friends;
    const uint64_t now = NowMs();
    u.kb = Keyboard{};
    u.kb.open = true;
    u.kb.at = now ? now : 1;
    u.kb.text = FieldText(v);
    u.kb.title = f.add_title;
    u.kb.rule = f.entry_rule;
    u.kb.digits = f.digits;
    u.kb.max = f.entry_max;
    if (static_cast<int>(u.kb.text.size()) > u.kb.max) u.kb.text.resize(static_cast<size_t>(u.kb.max));
    u.kb.back = u.focus;
    u.focus = f.digits ? "kb:0:0" : "kb:1:0";
    u.focus_at = now;
}

// Current Lobby (FriendsPanel.xaml's Ghost button, LobbyViewModel.Show): the sidebar closes and the page shows the lobby.
void FriendsToLobby() {
    CloseFriends();
    if (std::find(g_ui.nav_keys.begin(), g_ui.nav_keys.end(), "lobby") == g_ui.nav_keys.end()) return;
    SelectEntry("lobby");
    g_ui.focus = "pane.pending";
    g_ui.focus_at = NowMs();
}

// The panel's horizontal shift now (0: in place; kPanelW: out of sight); <0: not drawn.
float FriendsShift(uint64_t now) {
    const Ui &u = g_ui;
    if (!u.friends_at) return -1;
    const float t = static_cast<float>(now - u.friends_at);
    if (u.friends) return kPanelW * (1 - EaseOut(t / 240.0f));
    if (t >= 180) return -1;
    const float k = t / 180.0f;
    return kPanelW * k * k * k; // CubicEase EaseIn
}

void DrawFriends(const OverlayView &v, float dt) {
    const OverlayPalette &p = g_p.pal;
    const FriendsPane &f = v.friends;
    const float shift = FriendsShift(NowMs());
    if (shift < 0 || !f.present) return;
    if (g_ui.friends) {
        RectFill(0, 0, g_p.W, g_p.H, p.dim); // FriendsScrim (collapsed at once when it closes)
        g_ui.regions.clear();                // the wheel scrolls the panel's list only
    }
    const int vtx = VtxMark(), cmd = CmdMark();
    const float x0 = g_p.W - kPanelW, x1 = g_p.W, bottom = g_p.H - kHintBar;
    RectFill(x0, 0, x1, g_p.H, p.background, 30, 1, ImDrawFlags_RoundCornersLeft);
    // the header (126 high, margin 44,0,44,0; its content margin 8,10,0,0): Icon.Friends 48, the title (Text.Title, Regular), the
    // summary (Text.Caption, margin 0,14,8,0) at the right, the rule
    const float sw = TextW(Weight::Regular, 25, f.summary);
    Icon("friends", x0 + 52, 68 - 24, 48, p.text, 1.8f);
    TextFit(Weight::Regular, 42, x0 + 118, 68 - 42 * kLine / 2, p.text, f.title, x1 - 52 - sw - 16 - (x0 + 118));
    if (!f.summary.empty()) Text(Weight::Regular, 25, x1 - 52 - sw, 70 - 25 * kLine / 2, p.text_muted, f.summary);
    RectFill(x0 + 44, kHeader - 1.5f, x1 - 44, kHeader, p.rule);
    if (f.locked) {
        // views/OnlineLocked (margin 64,0,64,70, centred): the title (Text.Heading), the line (Text.Caption 26, line height
        // 38). Its picture and its "Configure Online" / "Sign in" are the launcher's window's: not in the game.
        const float w = x1 - x0 - 128;
        const auto title = Lines(Weight::SemiBold, 34, f.locked_title, w), text = Lines(Weight::Regular, 26, f.locked_text, w);
        const float h = static_cast<float>(title.size()) * 34 * kLine + 12 + static_cast<float>(text.size()) * 38;
        float y = kHeader + (bottom - 70 - kHeader - h) / 2;
        for (const auto &line : title) {
            Text(Weight::SemiBold, 34, x0 + 64 + (w - TextW(Weight::SemiBold, 34, line)) / 2, y, p.text, line);
            y += 34 * kLine;
        }
        y += 12;
        for (const auto &line : text) {
            Text(Weight::Regular, 26, x0 + 64 + (w - TextW(Weight::Regular, 26, line)) / 2, y, p.text_muted, line);
            y += 38;
        }
    } else {
        const float cx0 = x0 + 56, cx1 = x1 - 56;
        float y = kHeader + 26;
        if (!f.my_code.empty()) { // margin 6,0,0,18: "Your friend code" (Text.Small 21), the code (30 SemiBold); Copy at the right
            const float block = 21 * kLine + 30 * kLine, gh = std::max(block, 64.0f);
            ButtonSpec copy = RowButton("fr.copy", Kind::Secondary, f.copy);
            const float cw = ButtonWidth(copy);
            Button(copy, cx1 - cw, y + (gh - 64) / 2, [] { Act("friendCopyCode"); });
            const float ty = y + (gh - block) / 2, max = cx1 - cw - 12 - cx0 - 6;
            TextFit(Weight::Regular, 21, cx0 + 6, ty, p.text_muted, f.my_code_label, max);
            TextFit(Weight::SemiBold, 30, cx0 + 6, ty + 21 * kLine, p.text, f.my_code, max);
            y += gh + 18;
        }
        // the field (a TextBox: Surface, Outline 2.5, r12; padding 72,0,22,0, 27; Icon.UserPlus 34 at 24, TextMuted) and Add
        // (Primary, MinWidth 140, padding 26,0, margin-left 14); both greyed without a signed-in player
        ButtonSpec add;
        add.id = "fr.add", add.kind = Kind::Primary, add.label = f.add, add.min_width = 140, add.pad = 26, add.area = kPanel;
        add.enabled = f.signed_in;
        const float aw = ButtonWidth(add), fx0 = cx0, fx1 = cx1 - aw - 14;
        const float fa = f.signed_in ? 1.0f : 0.45f;
        RectFill(fx0, y, fx1, y + 88, p.surface, 12, fa);
        RectLine(fx0, y, fx1, y + 88, p.outline, 12, 2.5f, fa);
        if (f.signed_in && FocusedIn("fr.field", kPanel)) FocusRing(fx0, y, fx1, y + 88, 12, p.focus_fill);
        const std::string shown = FieldText(v);
        TextFit(Weight::Regular, 27, fx0 + 72 + 2, y + 44 - 27 * kLine / 2, shown.empty() ? p.text_faint : p.text, shown.empty() ? f.add_hint : shown,
                fx1 - fx0 - 72 - 2 - 22, fa);
        Icon("userPlus", fx0 + 24, y + 44 - 17, 34, p.text_muted, 2, fa);
        if (f.signed_in) {
            const OverlayView *vp = &v;
            AddStop("fr.field", fx0, y, fx1, y + 88, kPanel, [vp] { OpenKeyboard(*vp); });
        }
        Button(add, fx1 + 14, y, [&v] {
            const std::string text = FieldText(v);
            Act("friendAdd", "{\"entry\":\"" + JsonText(text) + "\"}");
        });
        y += 88;
        // Current Lobby (a Ghost RowButton with Icon.Friends, margin-top 12)
        if (!f.lobby.empty() && std::find(g_ui.nav_keys.begin(), g_ui.nav_keys.end(), "lobby") != g_ui.nav_keys.end()) {
            ButtonSpec lobby = RowButton("fr.lobby", Kind::Ghost, f.lobby);
            lobby.icon = "friends";
            y += 12;
            Button(lobby, cx0, y, [] { FriendsToLobby(); });
            y += 64;
        }
        // the one message line (Text.Caption 23, margin 6,14,6,0, MinHeight 62): bad / good / muted
        y += 14;
        const uint32_t tone = f.note_tone == "bad" ? p.bad : f.note_tone == "good" ? p.good : p.text_muted;
        y += std::max(62.0f, TextWrap(Weight::Regular, 23, cx0 + 6, y, tone, f.note, cx1 - cx0 - 12, 36));
        // the list
        const float top = y;
        if (f.loading) Spinner((x0 + x1) / 2, (top + bottom - 60) / 2, 56);
        if (f.empty) { // the picture is the window's; its line (Text.Caption, centred, margin 70,0,70,60)
            const float w = x1 - x0 - 140;
            const auto lines = Lines(Weight::Regular, 25, f.empty_text, w);
            float ty = (top + bottom - 60) / 2 - static_cast<float>(lines.size()) * 36 / 2;
            for (const auto &line : lines) {
                Text(Weight::Regular, 25, x0 + 70 + (w - TextW(Weight::Regular, 25, line)) / 2, ty, p.text_muted, line);
                ty += 36;
            }
        }
        Region r = BeginScroll("friends", top, bottom, x1 - 4, x0);
        const float off = ScrollOffset("friends");
        float ly = top - off;
        for (const FriendRow &row : f.rows) ly += DrawFriendRow(v, row, x0 + 44, ly, x1 - 44);
        EndScroll(r, ly + off - top + 18, dt);
    }
    // its hint bar (c:HintBar InPanel: no input picture, the rule inside 56, the hints inside 44,0,42,0 at 0.85): B Close, A OK;
    // under a modal its B Back, A OK
    const FriendsTexts &t = f.text;
    std::vector<std::pair<char, std::string>> hints;
    if (g_ui.modal.open) hints = {{'B', v.text.back}, {'A', v.text.ok}};
    else hints = {{'B', t.close}, {'A', v.text.ok}};
    DrawHintBar(x0 + 56, x1 - 56, 0, x1 - 42, hints, 0.85f, false, -1, g_ui.friends && !g_ui.modal.open && !g_ui.kb.open);
    Slide(vtx, cmd, shift, 0);
}

// ---------------------------------------------------------------- the on-screen keyboard (Controls/OnScreenKeyboard.xaml)
// A sheet from the bottom over everything (Background, corners 30,30,0,0; in 240 ms, out 180 ms): what is typed (its title,
// the rule, the count; the text in an Accent box with the caret), ten columns of keys (132 a column, 8 between, 82 high,
// Surface r12; OK in Accent; Shift lit in AccentSoft; a key the field does not take at 0.3 and no stop), its own hint bar.
struct KbKeyDef {
    enum Kind : uint8_t { Char, Shift, Backspace, Space, Accept } kind;
    const char *lower, *upper;
    int span;
};

const std::vector<std::vector<KbKeyDef>> &KbRows() {
    static const std::vector<std::vector<KbKeyDef>> rows = [] {
        std::vector<std::vector<KbKeyDef>> r(5);
        static const char *const digits[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"};
        static const char *const shifted[] = {"!", "?", "'", "\"", "(", ")", "&", "+", "=", "%"};
        for (int i = 0; i < 10; ++i) r[0].push_back({KbKeyDef::Char, digits[i], shifted[i], 1});
        static const char *const q[] = {"q", "w", "e", "r", "t", "y", "u", "i", "o", "p"}, *Q[] = {"Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P"};
        for (int i = 0; i < 10; ++i) r[1].push_back({KbKeyDef::Char, q[i], Q[i], 1});
        static const char *const a[] = {"a", "s", "d", "f", "g", "h", "j", "k", "l"}, *A[] = {"A", "S", "D", "F", "G", "H", "J", "K", "L"};
        for (int i = 0; i < 9; ++i) r[2].push_back({KbKeyDef::Char, a[i], A[i], 1});
        r[2].push_back({KbKeyDef::Char, "-", "-", 1});
        r[3].push_back({KbKeyDef::Shift, "", "", 1});
        static const char *const z[] = {"z", "x", "c", "v", "b", "n", "m"}, *Z[] = {"Z", "X", "C", "V", "B", "N", "M"};
        for (int i = 0; i < 7; ++i) r[3].push_back({KbKeyDef::Char, z[i], Z[i], 1});
        r[3].push_back({KbKeyDef::Char, "_", "_", 1});
        r[3].push_back({KbKeyDef::Backspace, "", "", 1});
        r[4] = {{KbKeyDef::Char, ".", ",", 1}, {KbKeyDef::Char, "/", "\\", 1}, {KbKeyDef::Char, ":", ";", 1}, {KbKeyDef::Char, "@", "#", 1},
                {KbKeyDef::Space, "", "", 4}, {KbKeyDef::Accept, "", "", 2}};
        return r;
    }();
    return rows;
}

float KbSheetHeight() { return 28 + 24 * kLine + 8 + 88 + 16 + 5 * 90 + 10 + kHintBar; }

void DrawKeyboard(const OverlayView &v) {
    const OverlayPalette &p = g_p.pal;
    Keyboard &k = g_ui.kb;
    const FriendsTexts &t = v.friends.text;
    if (!k.at) return;
    const float tm = static_cast<float>(NowMs() - k.at), sheet = KbSheetHeight();
    if (!k.open && tm >= 180) return;
    const float shift = k.open ? sheet * (1 - EaseOut(tm / 240.0f)) : sheet * (tm / 180.0f) * (tm / 180.0f) * (tm / 180.0f);
    if (k.open) {
        RectFill(0, 0, g_p.W, g_p.H, p.dim);
        g_ui.regions.clear();
        g_ui.hints.clear(); // its own bar's only
    }
    const int vtx = VtxMark(), cmd = CmdMark();
    const float top = g_p.H - sheet;
    g_kb_top = top;
    RectFill(0, top, g_p.W, g_p.H, p.background, 30, 1, ImDrawFlags_RoundCornersTop);
    const float cx0 = (g_p.W - 1392) / 2, cx1 = cx0 + 1392;
    float y = top + 28;
    // what is typed: its title (24 SemiBold), the rule in the middle, the count at the right (Warn when full)
    const bool full = k.max > 0 && static_cast<int>(k.text.size()) >= k.max;
    const std::string counter = k.max > 0 ? std::to_string(k.text.size()) + "/" + std::to_string(k.max) : "";
    const float ctw = TextW(Weight::SemiBold, 24, counter);
    Text(Weight::SemiBold, 24, cx1 - 6 - ctw, y, full ? p.warn : p.text_muted, counter);
    if (k.title.empty()) TextFit(Weight::Regular, 24, cx0 + 6, y, p.text_muted, k.rule, cx1 - cx0 - 12 - ctw - 12);
    else {
        TextFit(Weight::SemiBold, 24, cx0 + 6, y, p.text_muted, k.title, 1392 / 2.0f - 6);
        const float rw = TextW(Weight::Regular, 24, k.rule);
        Text(Weight::Regular, 24, (cx0 + cx1 - rw) / 2, y, p.text_muted, k.rule);
    }
    y += 24 * kLine + 8;
    // the text: 38 in a box 88 high (Surface, Accent 2.5, r12, padding 26,0), the caret (3 x 46, Accent) after it
    RectFill(cx0, y, cx1, y + 88, p.surface, 12);
    RectLine(cx0, y, cx1, y + 88, p.accent, 12, 2.5f);
    const float tw = std::min(1392.0f - 52 - 7, TextW(Weight::Regular, 38, k.text));
    TextFit(Weight::Regular, 38, cx0 + 26, y + 44 - 38 * kLine / 2, p.text, k.text, 1392 - 52 - 7);
    RectFill(cx0 + 26 + tw + 4, y + 44 - 23, cx0 + 26 + tw + 7, y + 44 + 23, p.accent, 1.5f);
    y += 88 + 16;
    // the keys: ten columns (132 a column, 8 between; each key with a margin of 4), centred
    const auto &rows = KbRows();
    for (size_t ri = 0; ri < rows.size(); ++ri) {
        float row_w = 0;
        for (const KbKeyDef &key : rows[ri]) row_w += static_cast<float>(key.span) * 132 + static_cast<float>(key.span - 1) * 8 + 8;
        float x = (g_p.W - row_w) / 2;
        for (size_t ci = 0; ci < rows[ri].size(); ++ci) {
            const KbKeyDef &key = rows[ri][ci];
            const float w = static_cast<float>(key.span) * 132 + static_cast<float>(key.span - 1) * 8;
            const float kx = x + 4, ky = y + 4;
            x += w + 8;
            // a code's keys: its letters in capitals, its digits as they are (not Shift's symbols)
            const bool letter = key.lower[0] >= 'a' && key.lower[0] <= 'z';
            const std::string label = key.kind != KbKeyDef::Char ? "" : k.code ? (letter ? key.upper : key.lower)
                                      : (k.shift > 0 ? key.upper : key.lower);
            const bool enabled = key.kind == KbKeyDef::Char ? KbAllowed(label) : key.kind == KbKeyDef::Space ? KbAllowed(" ")
                                 : key.kind == KbKeyDef::Shift ? !k.digits && !k.code : key.kind == KbKeyDef::Accept ? KbCanAccept() : true;
            const bool lit = key.kind == KbKeyDef::Shift && k.shift > 0 && !k.code;
            const float a = enabled ? 1 : 0.3f;
            const std::string id = "kb:" + std::to_string(ri) + ":" + std::to_string(ci);
            RectFill(kx, ky, kx + w, ky + 82, key.kind == KbKeyDef::Accept ? p.accent : lit ? p.accent_soft : p.surface, 12, a);
            // OK keeps its Accent under the focus (as a Primary button: its OnAccent label stays readable in either theme)
            if (enabled && FocusedIn(id, kKeys))
                FocusRing(kx, ky, kx + w, ky + 82, 12, key.kind == KbKeyDef::Accept ? p.accent : p.focus_fill);
            const float cy = ky + 41;
            char shortcut = 0;
            switch (key.kind) {
            case KbKeyDef::Char:
                Text(Weight::SemiBold, 36, kx + (w - TextW(Weight::SemiBold, 36, label)) / 2, cy - 36 * kLine / 2 - 1.5f, p.text, label, a);
                break;
            case KbKeyDef::Space:
                Text(Weight::SemiBold, 26, kx + (w - TextW(Weight::SemiBold, 26, t.space)) / 2, cy - 26 * kLine / 2 - 1.5f, p.text_muted, t.space, a);
                shortcut = 'Y';
                break;
            case KbKeyDef::Accept:
                Text(Weight::SemiBold, 36, kx + (w - TextW(Weight::SemiBold, 36, t.ok)) / 2, cy - 36 * kLine / 2 - 1.5f, p.on_accent, t.ok, a);
                shortcut = 'S';
                break;
            case KbKeyDef::Shift:
                Icon("shift", kx + (w - 42) / 2, cy - 21, 42, lit ? p.accent : p.text, 2, a);
                shortcut = 'L';
                break;
            case KbKeyDef::Backspace:
                Icon("backspace", kx + (w - 42) / 2, cy - 21, 42, p.text, 2, a);
                shortcut = 'X';
                break;
            }
            if (shortcut) { // the button that does the same from anywhere (a Viewbox 24 high at the top right, margin 0,7,8,0; 0.75)
                const float gs = 24.0f / 42, gw = GlyphWidth(shortcut, gs), keep = g_p.alpha;
                g_p.alpha = keep * 0.75f * a;
                Glyph(shortcut, kx + w - 8 - gw, ky + 7 + 12, gs);
                g_p.alpha = keep;
            }
            if (!enabled) continue;
            const KbKeyDef def = key;
            AddStop(id, kx, ky, kx + w, ky + 82, kKeys, [def, label] {
                switch (def.kind) {
                case KbKeyDef::Char: KbType(label); break;
                case KbKeyDef::Space: KbType(" "); break;
                case KbKeyDef::Backspace: KbBackspace(); break;
                case KbKeyDef::Shift: KbShift(); break;
                default: KbAccept(); break;
                }
            });
        }
        y += 90;
    }
    // its hint bar (the shell's, full size): a physical keyboard types here, so only B Cancel, A OK; the pad's shortcuts else
    std::vector<std::pair<char, std::string>> hints;
    if (g_ui.keyboard) {
        hints = {{'B', t.cancel_typing}, {'A', t.ok}};
    } else {
        if (!k.digits && !k.code) hints.push_back({'L', t.shift});
        hints.push_back({'X', t.backspace});
        hints.push_back({'B', t.cancel_typing});
        hints.push_back({'S', t.ok});
    }
    DrawHintBar(72, g_p.W - 72, 98, g_p.W - 88, hints, 1, true, g_p.H - kHintBar, k.open);
    Slide(vtx, cmd, 0, shift);
}

// ---------------------------------------------------------------- the number pad (the game's digits-only code)
// A card in the middle (the ModalHost's look: the Dim backdrop fading in 140 ms, the Modal fill r14, opacity in 160 ms,
// scaled from 0.96 in 200 ms): the game's prompt (30, centred), one slot a digit (Surface r12, the next one in Accent 2.5),
// the keys 1-9, Backspace, 0, OK in a 3 x 4 grid (150 x 104, 12 between, Surface r14; OK in Accent; a key with nothing to
// do at 0.3 and no stop), Cancel under them (Outline), and the keyboard's hint bar at the bottom of the screen. The card's
// place is kept in g_kp_* (BesideLayer: a tap beside it cancels).

void DrawKeypad(const OverlayView &v) {
    const OverlayPalette &p = g_p.pal;
    Keyboard &k = g_ui.kb;
    const FriendsTexts &t = v.friends.text;
    if (!k.at) return;
    const uint64_t now = NowMs();
    const float tm = static_cast<float>(now - k.at);
    if (!k.open && tm >= 140) return;
    const float fade = k.open ? std::min(1.0f, tm / 140.0f) : 1 - tm / 140.0f;
    const float card_a = k.open ? std::min(1.0f, tm / 160.0f) : fade, scale = k.open ? 0.96f + 0.04f * EaseOut(tm / 200.0f) : 1.0f;
    RectFill(0, 0, g_p.W, g_p.H, p.dim, 0, fade);
    constexpr float side = 150, kh = 104, gap = 12, pad = 64;
    const float inner = side * 3 + gap * 2, w = inner + pad * 2;
    const auto title = Lines(Weight::Regular, 30, k.title, inner);
    const int n = std::max(1, k.max);
    const bool slots = n <= 8; // one box a digit; a longer number is one box
    const float slot_w = slots ? std::min(72.0f, (inner - static_cast<float>(n - 1) * 10) / static_cast<float>(n)) : inner;
    const float total = 64 + static_cast<float>(title.size()) * 30 * kLine + 28 + 96 + 36 + 4 * kh + 3 * gap + 28 + 80 + 56;
    const float x0 = (g_p.W - w) / 2, x1 = x0 + w;
    float y0 = std::max(24.0f, (g_p.H - kHintBar - total) / 2);
    g_kp_x0 = x0, g_kp_y0 = y0, g_kp_x1 = x1, g_kp_y1 = y0 + total;
    const int v0 = VtxMark();
    const float keep = g_p.alpha;
    g_p.alpha = keep * card_a;
    RectFill(x0, y0, x1, y0 + total, p.modal, 14);
    float y = y0 + 64;
    for (const auto &line : title) {
        Text(Weight::Regular, 30, (g_p.W - TextW(Weight::Regular, 30, line)) / 2, y, p.text, line);
        y += 30 * kLine;
    }
    y += 28;
    // what is typed: a slot a digit (the next empty one lit), or one box with the caret
    const int typed = static_cast<int>(k.text.size());
    if (slots) {
        float sx = (g_p.W - (slot_w * static_cast<float>(n) + static_cast<float>(n - 1) * 10)) / 2;
        for (int i = 0; i < n; ++i, sx += slot_w + 10) {
            RectFill(sx, y, sx + slot_w, y + 96, p.surface, 12);
            if (i == std::min(typed, n - 1) && (typed < n || k.open)) RectLine(sx, y, sx + slot_w, y + 96, typed < n ? p.accent : p.rule, 12, 2.5f);
            if (i < typed) {
                const std::string d(1, k.text[static_cast<size_t>(i)]);
                Text(Weight::SemiBold, 44, sx + (slot_w - TextW(Weight::SemiBold, 44, d)) / 2, y + 48 - 44 * kLine / 2, p.text, d);
            }
        }
    } else {
        RectFill(x0 + pad, y, x1 - pad, y + 96, p.surface, 12);
        RectLine(x0 + pad, y, x1 - pad, y + 96, p.accent, 12, 2.5f);
        const float tw = std::min(inner - 52 - 7, TextW(Weight::SemiBold, 44, k.text));
        TextFit(Weight::SemiBold, 44, x0 + pad + 26, y + 48 - 44 * kLine / 2, p.text, k.text, inner - 52 - 7);
        RectFill(x0 + pad + 26 + tw + 4, y + 48 - 25, x0 + pad + 26 + tw + 7, y + 48 + 25, p.accent, 1.5f);
    }
    y += 96 + 36;
    // the keys
    static const char *const grid[4][3] = {{"1", "2", "3"}, {"4", "5", "6"}, {"7", "8", "9"}, {nullptr, "0", nullptr}};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 3; ++c) {
            const float kx = x0 + pad + static_cast<float>(c) * (side + gap), ky = y + static_cast<float>(r) * (kh + gap);
            const bool del = r == 3 && c == 0, ok = r == 3 && c == 2;
            const bool enabled = del ? typed > 0 : ok ? KbCanAccept() : typed < n;
            const float a = enabled ? 1 : 0.3f;
            const std::string id = "kp:" + std::to_string(r) + ":" + std::to_string(c);
            RectFill(kx, ky, kx + side, ky + kh, ok ? p.accent : p.surface, 14, a);
            // OK keeps its Accent under the focus (as a Primary button: its OnAccent label stays readable in either theme)
            if (enabled && FocusedIn(id, kKeys)) FocusRing(kx, ky, kx + side, ky + kh, 14, ok ? p.accent : p.focus_fill);
            const float cy = ky + kh / 2;
            char shortcut = 0;
            if (del) {
                Icon("backspace", kx + (side - 46) / 2, cy - 23, 46, p.text, 2, a);
                shortcut = 'X';
            } else if (ok) {
                Text(Weight::SemiBold, 36, kx + (side - TextW(Weight::SemiBold, 36, t.ok)) / 2, cy - 36 * kLine / 2 - 1.5f, p.on_accent, t.ok, a);
                shortcut = 'S';
            } else {
                Text(Weight::SemiBold, 44, kx + (side - TextW(Weight::SemiBold, 44, grid[r][c])) / 2, cy - 44 * kLine / 2 - 1.5f, p.text, grid[r][c], a);
            }
            if (shortcut) { // the button that does the same from anywhere, as on the keyboard's keys
                const float gs = 24.0f / 42, gw = GlyphWidth(shortcut, gs), ga = g_p.alpha;
                g_p.alpha = ga * 0.75f * a;
                Glyph(shortcut, kx + side - 8 - gw, ky + 7 + 12, gs);
                g_p.alpha = ga;
            }
            if (!enabled) continue;
            const std::string digit = grid[r][c] ? grid[r][c] : "";
            AddStop(id, kx, ky, kx + side, ky + kh, kKeys, [del, ok, digit] {
                if (del) KbBackspace();
                else if (ok) KbAccept();
                else {
                    KbType(digit);
                    Keyboard &kb = g_ui.kb;
                    if (static_cast<int>(kb.text.size()) >= kb.max && KbCanAccept()) { // full: the focus goes to OK
                        g_ui.focus = "kp:3:2";
                        g_ui.focus_at = NowMs();
                    }
                }
            });
        }
    }
    y += 4 * kh + 3 * gap + 28;
    ButtonSpec b;
    b.id = "kp:cancel";
    b.label = t.cancel_typing;
    b.kind = Kind::Outline;
    b.width = inner;
    b.height = 80;
    b.area = kKeys;
    Button(b, x0 + pad, y, [] { CloseKeyboard(); });
    g_p.alpha = keep;
    VtxScale(v0, g_p.W / 2, y0 + total / 2, scale);
    // the keyboard's hint bar (the shell's, full size): a physical keyboard types here, so only B Cancel, A OK
    std::vector<std::pair<char, std::string>> hints;
    if (g_ui.keyboard) {
        hints = {{'B', t.cancel_typing}, {'A', t.ok}};
    } else {
        hints.push_back({'X', t.backspace});
        hints.push_back({'B', t.cancel_typing});
        hints.push_back({'S', t.ok});
    }
    const float hk = g_p.alpha;
    g_p.alpha = keep * fade;
    if (k.open) RectFill(0, g_p.H - kHintBar, g_p.W, g_p.H, p.background, 0);
    DrawHintBar(72, g_p.W - 72, 98, g_p.W - 88, hints, 1, true, g_p.H - kHintBar, k.open);
    g_p.alpha = hk;
}

// ---------------------------------------------------------------- one frame
void OnOpened(const OverlayView &v) {
    Ui &u = g_ui;
    // the pane the launcher asks for: the lobby's players right away while in a lobby, else the Game pane with Back to the Game
    // focused (a console's guide); whatever was open is put away
    u.entry = "game";
    for (const OverlayEntry &e : v.entries)
        if (e.key == v.start) u.entry = e.key;
    u.launcher_entry = u.entry;
    u.focus = u.entry == "game" ? "game.back" : "pane.pending";
    u.focus_at = NowMs();
    u.pane_at = 0;
    u.modal = Modal{};
    u.friends = false;
    u.friends_at = 0;
    u.kb = Keyboard{};
    u.typed_live = false;
    u.scroll.clear();
    u.knobs.clear();
    u.remembered.clear();
    u.stops.clear();
    u.capturing = false;
    u.held_dir = Nav::None;
    u.mouse_known = u.pressed = u.dragged = false;
    u.hover.clear();
    u.hover_hint = 0;
    u.scrolled_at = 0;
    u.hints.clear();
    u.regions.clear();
    // the press that opened it is not a press in the page (the mouse's place is kept)
    g_inputs.erase(std::remove_if(g_inputs.begin(), g_inputs.end(), [](const Input &in) { return in.kind != Input::PointerIn || in.pointer != Pointer::Move; }),
                   g_inputs.end());
}

// The cursor (the page draws its own: the game hides the system's), the arrow of a 32-pixel cursor at 1080, over everything.
void DrawCursor(float x, float y) {
    static const ImVec2 kArrow[] = {{0, 0}, {0, 25}, {6, 19.5f}, {10.5f, 29}, {14.5f, 27.2f}, {10.2f, 18}, {18, 18}};
    ImVec2 pts[std::size(kArrow)];
    for (size_t i = 0; i < std::size(kArrow); ++i) pts[i] = P(x + kArrow[i].x * 1.1f, y + kArrow[i].y * 1.1f);
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    dl->AddConcavePolyFilled(pts, static_cast<int>(std::size(pts)), C(0xFFFFFFFF));
    dl->AddPolyline(pts, static_cast<int>(std::size(pts)), C(0xFF000000), ImDrawFlags_Closed, 1.6f * g_p.s);
}

void OnClosed() {
    g_ui.modal = Modal{};
    g_ui.capturing = false;
    // the sidebar and its keyboard go with the page (the launcher closes its side with the page's "show" "")
    g_ui.friends = false;
    g_ui.friends_at = 0;
    g_ui.kb = Keyboard{};
}

} // namespace

// ================================================================ what core.cpp calls (internal.h)

void SetView(std::shared_ptr<const OverlayView> view) {
    std::lock_guard<std::mutex> lock(g_vlock);
    g_view = std::move(view);
}

std::shared_ptr<const OverlayView> View() {
    std::lock_guard<std::mutex> lock(g_vlock);
    return g_view;
}

bool PageOpen() { return g_open.load(); }
bool PageShowing() { return g_open.load() || g_ui.was_open || (g_ui.changed_at && NowMs() - g_ui.changed_at < 160); }

bool OpenPage() {
    if (!View()) return false;
    g_open = true;
    return true;
}

void ClosePage() { g_open = false; }

void PageNav(Nav nav, bool keyboard, bool repeat) {
    if ((!g_open.load() && !g_entry_active.load()) || nav == Nav::None || g_inputs.size() >= 64) return;
    Input in{Input::NavIn, static_cast<int>(nav), keyboard};
    in.repeat = repeat;
    g_inputs.push_back(in);
}

void PagePointer(Pointer kind, float x, float y, int value) {
    if (!g_open.load() && !g_entry_active.load()) return;
    Input in{Input::PointerIn, value, false};
    in.pointer = kind;
    in.x = x, in.y = y;
    // a run of moves is the last of them (a fast mouse sends hundreds a second)
    if (kind == Pointer::Move && !g_inputs.empty() && g_inputs.back().kind == Input::PointerIn && g_inputs.back().pointer == Pointer::Move) {
        g_inputs.back() = in;
        return;
    }
    if (g_inputs.size() < 64) g_inputs.push_back(in);
}

void PagePad(bool present) { g_ui.pad_present = present; }

void PageStick(float tilt) { g_stick.store(std::clamp(tilt, -1.0f, 1.0f)); }

bool PageTyping() { return (g_open.load() || g_entry_active.load()) && g_ui.kb.open; }

// ---------------------------------------------------------------- the game's text entry
bool EntryStart(const std::string &title, int min_len, int max_len, bool digits) {
    std::lock_guard<std::mutex> lock(g_elock);
    if (g_entry.state != kIdle) return false; // one at a time (the applet is modal too)
    g_entry = EntryRequest{};
    g_entry.state = kWaiting;
    g_entry.title = title;
    g_entry.max = std::clamp(max_len, 1, 64);
    g_entry.min = std::clamp(min_len, 0, g_entry.max);
    g_entry.digits = digits;
    g_entry_active = true;
    return true;
}

int EntryWait(std::string *text, uint32_t first_draw_ms) {
    std::unique_lock<std::mutex> lock(g_elock);
    const auto start = std::chrono::steady_clock::now();
    while (g_entry.state != kDone) {
        g_ecv.wait_for(lock, std::chrono::milliseconds(100));
        if (g_entry.state == kWaiting && std::chrono::steady_clock::now() - start > std::chrono::milliseconds(first_draw_ms)) {
            g_entry.state = kIdle; // no frame took it up: withdrawn, the caller answers it another way
            g_entry_active = false;
            return -1;
        }
    }
    const int result = g_entry.result;
    if (text) *text = result ? g_entry.text : std::string();
    g_entry.state = kIdle;
    g_entry_active = false;
    return result;
}

bool EntryActive() { return g_entry_active.load(); }

bool EntryShowing() {
    const Keyboard &k = g_ui.kb;
    return g_entry_active.load() || (k.game && k.at && (k.open || NowMs() - k.at < 180));
}

// One frame of the game's text entry: the on-screen keyboard alone over the game (its dim backdrop, the sheet from the
// bottom), the same keys, look and input as the friends field's; its title is the game's prompt.
void DrawEntry(float width, float height, float dt) {
    (void)dt;
    Ui &u = g_ui;
    const uint64_t now = NowMs();
    auto view = View();
    {
        std::lock_guard<std::mutex> lock(g_elock);
        if (g_entry.state == kWaiting && view && Fonts()) { // taken up: the keyboard slides in
            g_entry.state = kShown;
            u.kb = Keyboard{};
            u.kb.open = true;
            u.kb.at = now ? now : 1;
            u.kb.title = g_entry.title;
            u.kb.digits = g_entry.digits;
            u.kb.code = !g_entry.digits;
            u.kb.game = true;
            u.kb.pad = g_entry.digits; // digits only: the centred number pad; letters too: the keyboard's sheet
            u.kb.max = g_entry.max;
            u.kb.min = g_entry.min;
            u.kb.shift = u.kb.code ? 2 : 0; // the keys show capitals
            u.kb.back.clear();
            u.focus = u.kb.pad ? "kp:0:0" : "kb:0:0";
            u.focus_at = now;
            u.hands = Hands::Gamepad;
            u.keyboard = false;
            u.mouse_known = u.pressed = u.dragged = false;
            // the press that confirmed the game's menu is not a key of the keyboard (the mouse's place is kept)
            g_inputs.erase(std::remove_if(g_inputs.begin(), g_inputs.end(),
                                          [](const Input &in) { return in.kind != Input::PointerIn || in.pointer != Pointer::Move; }),
                           g_inputs.end());
            Log("ingame: the game asks for a code (\"%s\", %d-%d %s): the on-screen keyboard is up", g_entry.title.c_str(),
                g_entry.min, g_entry.max, g_entry.digits ? "digits" : "letters and digits");
        }
    }
    if (!u.kb.game || !u.kb.at) return;
    if (!u.kb.open && now - u.kb.at >= 180) { // slid out
        u.kb = Keyboard{};
        return;
    }
    if (!view || !Fonts()) { // the launcher went away (or the fonts did): the request is cancelled
        CloseKeyboard();
        u.kb = Keyboard{};
        return;
    }
    const float s = std::min(height / 1080.0f, width / 1600.0f);
    g_p.dl = ImGui::GetBackgroundDrawList();
    g_p.s = s;
    g_p.W = width / s;
    g_p.H = height / s;
    g_p.alpha = 1;
    g_p.pal = view->palette;
    if (u.kb.open) ProcessInputs();
    else g_inputs.clear();
    g_frame_view = view;
    u.ring_angle = static_cast<float>(now % 5000) / 5000.0f * 6.2831853f;
    u.hover.clear();
    u.hover_hint = 0;
    if (u.kb.open && u.mouse_known && u.hands != Hands::Gamepad && !(u.pressed && u.dragged)) {
        if (const Stop *hit = StopAt(u.mx, u.my)) u.hover = hit->id;
        else u.hover_hint = HintAt(u.mx, u.my);
    }
    u.hints.clear();
    u.regions.clear();
    u.stops.clear();
    if (u.kb.pad) DrawKeypad(*view);
    else DrawKeyboard(*view);
    u.stops.erase(std::remove_if(u.stops.begin(), u.stops.end(), [](const Stop &st) { return st.area != kKeys; }), u.stops.end());
    if (u.kb.open && !FindStop(u.focus))
        if (const Stop *first = FirstStopOf(kKeys)) SetFocus(first->id, kKeys);
    if (u.kb.open && u.mouse_known && u.hands != Hands::Gamepad) DrawCursor(u.mx, u.my);
}

bool PageKey(uint32_t code, bool shift) {
    if (!PageTyping() || !KbTyping(code)) return false;
    if (g_inputs.size() < 64) {
        Input in{Input::TypeIn, static_cast<int>(code), shift};
        g_inputs.push_back(in);
    }
    return true;
}

void SetGameTexture(uint32_t texture, unsigned width, unsigned height) {
    g_game_texture = texture;
    g_game_w = width;
    g_game_h = height;
}

void DrawPage(float width, float height, float dt) {
    Ui &u = g_ui;
    bool open = g_open.load();
    const uint64_t now = NowMs();
    auto view = View();
    if (open && !view) { // the launcher went away: the pad goes back to the game
        g_open = false;
        open = false;
        Log("ingame: the page closed: the launcher stopped answering");
    }
    if (open != u.was_open) {
        u.was_open = open;
        u.changed_at = now ? now : 1;
        if (open) OnOpened(*view);
        else OnClosed();
        SendShow();
        Log("ingame: the page %s", open ? "opened" : "closed");
    }
    const float t = static_cast<float>(now - u.changed_at);
    const float alpha = open ? std::min(1.0f, t / 160.0f) : 1 - std::min(1.0f, t / 140.0f);
    if (!view || alpha <= 0 || !Fonts()) {
        if (!open && !g_entry_active.load()) g_inputs.clear(); // the game's text entry reads them after this (DrawEntry)
        return;
    }
    const OverlayView &v = *view;
    // the stage: 1080 units high (a screen narrower than 1600 units scales by its width)
    const float s = std::min(height / 1080.0f, width / 1600.0f);
    g_p.dl = ImGui::GetBackgroundDrawList();
    g_p.s = s;
    g_p.W = width / s;
    g_p.H = height / s;
    g_p.alpha = EaseOut(alpha);
    g_p.pal = v.palette;
    if (open) ProcessInputs(); // (with the last frame's view: what its stops were made of)
    g_frame_view = view;
    u.ring_angle = static_cast<float>(now % 5000) / 5000.0f * 6.2831853f;
    // under the mouse (while it shows): Brush.Hover on that stop or hint this frame
    u.hover.clear();
    u.hover_hint = 0;
    if (open && u.mouse_known && u.hands != Hands::Gamepad && !(u.pressed && u.dragged)) {
        if (const Stop *hit = StopAt(u.mx, u.my)) u.hover = hit->id;
        else if (!u.modal.open) u.hover_hint = HintAt(u.mx, u.my);
    }
    u.hints.clear();
    u.regions.clear();
    u.stops.clear();
    const std::vector<NavItem> items = NavItems(v);
    // the entry shown may have gone (the launcher's list changed, the runtime's tabs went): back to Game
    if (std::none_of(items.begin(), items.end(), [&](const NavItem &e) { return e.key == u.entry; })) {
        u.entry = u.launcher_entry = "game";
        u.focus = "list:game";
        SendShow();
    }
    // the page: the background, the header, the entries, the pane, the hint bar
    RectFill(0, 0, g_p.W, g_p.H, v.palette.background);
    DrawHeader(v);
    DrawList(items, dt);
    const int pane_vtx = VtxMark();
    const NavItem *entry = nullptr;
    for (const NavItem &e : items)
        if (e.key == u.entry) entry = &e;
    if (!SettingsEntry(u.entry)) u.capturing = false;
    if (u.entry == "game") {
        DrawGame(v);
    } else if (entry && !entry->soon && u.entry == "lobby") {
        DrawLobby(v, dt);
    } else if (entry && SettingsEntry(u.entry)) {
        DrawSettings(v, EntryTab(u.entry), dt);
    } else if (entry) {
        Section(entry->title, kPaneX, kHeader, g_p.W - kPaneRight);
    }
    // the pane's slide (PageHost's: TranslateTransform X 56 -> 0, 220 ms, cubic out; opacity 0 -> 1, 180 ms)
    if (u.pane_at) {
        const float pt = static_cast<float>(now - u.pane_at);
        if (pt < 220) VtxShift(pane_vtx, u.pane_from * (1 - EaseOut(pt / 220.0f)), std::min(1.0f, pt / 180.0f));
        else u.pane_at = 0;
    }
    // the focus the opening asked for: the first stop of the pane once drawn, else its entry in the list
    if (u.focus == "pane.pending") {
        if (const Stop *first = FirstPaneStop()) SetFocus(first->id, kPane);
        else FocusList();
    }
    DrawHints(v);
    // the layers over the page, as the launcher's shell stacks them: the friends sidebar, a modal, the on-screen keyboard
    if (!v.friends.present && u.friends) CloseFriends(false); // the launcher no longer sends it
    if (!v.friends.present && u.kb.open) CloseKeyboard();
    DrawFriends(v, dt);
    if (u.friends && u.focus == "fr.pending") {
        // the panel's default (FriendsPanelViewModel.ApplyDefault): the first request's Accept, else its first stop
        const Stop *first = nullptr;
        for (const FriendRow &r : v.friends.rows)
            if (!first && r.kind == "request") first = FindStop("fr.accept:" + r.key);
        if (!first) first = FirstStopOf(kPanel);
        if (first) SetFocus(first->id, kPanel);
    }
    if (u.modal.open) {
        u.regions.clear();
        DrawModal(dt);
    }
    DrawKeyboard(v);
    // the input is the top layer's: its stops only
    const Area top = u.kb.open ? kKeys : u.modal.open ? kModal : u.friends ? kPanel : kPane;
    u.stops.erase(std::remove_if(u.stops.begin(), u.stops.end(), [top](const Stop &st) {
                      return top == kPane ? (st.area == kModal || st.area == kPanel || st.area == kKeys) : st.area != top;
                  }), u.stops.end());
    // a focus that is no longer a stop (its line went): the first stop of the same place takes it
    if (!FindStop(u.focus) && u.focus.find("pending") == std::string::npos) {
        if (u.kb.open || (u.friends && !u.modal.open)) {
            if (const Stop *first = FirstStopOf(u.kb.open ? kKeys : kPanel)) SetFocus(first->id, first->area);
        } else if (u.modal.open) u.focus = "modal.bottom";
        else if (const Stop *first = FirstPaneStop(); first && u.focus.rfind("list:", 0) != 0) SetFocus(first->id, kPane);
        else FocusList();
    }
    // the cursor, as the launcher's: hidden while the pad is in use, shown for the keyboard and the mouse
    if (open && u.mouse_known && u.hands != Hands::Gamepad) DrawCursor(u.mx, u.my);
}

std::string PageState() {
    std::string text = "{\"open\":";
    text += g_open.load() ? "true" : "false";
    text += ",\"entry\":\"" + JsonText(g_ui.entry) + "\",\"focus\":\"" + JsonText(g_ui.focus) + "\",\"modal\":\"" +
            JsonText(g_ui.modal.open ? g_ui.modal.title : "") + "\",\"shown\":\"" + JsonText(g_ui.shown) + "\",\"input\":\"" +
            (g_ui.hands == Hands::Mouse ? "mouse" : g_ui.hands == Hands::Keyboard ? "keyboard" : "gamepad") + "\",\"capturing\":" +
            (g_ui.capturing ? "true" : "false") + ",\"friends\":" + (g_ui.friends ? "true" : "false") + ",\"keyboard\":" +
            (g_ui.kb.open ? "true" : "false") + ",\"typed\":\"" + JsonText(g_ui.kb.open ? g_ui.kb.text : std::string()) + "\",\"stops\":[";
    bool first = true;
    char buf[64];
    for (const Stop &s : g_ui.stops) {
        snprintf(buf, sizeof(buf), "\",\"x\":%d,\"y\":%d}", static_cast<int>((s.x0 + s.x1) / 2 * g_p.s), static_cast<int>((s.y0 + s.y1) / 2 * g_p.s));
        text += (first ? "{\"id\":\"" : ",{\"id\":\"") + JsonText(s.id) + buf;
        first = false;
    }
    text += "]}";
    return text;
}

namespace test {
void ResetPage() {
    g_open = false;
    g_ui = Ui{};
    g_frame_view.reset();
    g_inputs.clear();
    g_game_texture = 0;
    g_game_w = g_game_h = 0;
    g_stick = 0;
    g_stick_since = g_stick_at = 0;
    std::lock_guard<std::mutex> lock(g_vlock);
    g_view.reset();
}
float ScrollTarget(const std::string &key) { return g_ui.scroll[key].target; }
float ScrollMax(const std::string &key) {
    for (const RegionBox &r : g_ui.regions)
        if (r.key == key) return r.max;
    return 0;
}
} // namespace test

} // namespace mkwmp::ov
