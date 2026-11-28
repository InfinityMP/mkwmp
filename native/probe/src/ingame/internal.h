// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// The in-game overlay's parts, for each other and for the host-side tests (tests/test_ingame.cpp). C++; what the C
// core calls is ../ingame.h.
#pragma once

#include "../ingame.h"
#include "../mkw_plugin.h"
#include "cards.h"
#include "model.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mkwmp::ov {

// ---------------------------------------------------------------- the host (core.cpp)
const IngameHost &Host();
void Log(const char *format, ...) __attribute__((format(printf, 1, 2)));
uint64_t NowMs();
// The runtime's plugin table, and whether it has the in-game menu's settings (plugin API 6: settings_tabs, settings_rows,
// settings_set; told by the table's size, never by its version). The page calls them on the present thread only.
const MkwPluginApi *RuntimeApi();
bool HasSettings();
// A field of the runtime's plugin table is there (the table reaches past it) and set.
#define MKWMP_API_HAS(a, field) ((a) && (a)->size >= offsetof(MkwPluginApi, field) + sizeof((a)->field) && (a)->field)

// ---------------------------------------------------------------- the toasts
// Where a card was drawn this frame (pixels), for the tests and the state line.
// (the stack's look is the launcher's ToastHost: cards.h)
struct ToastBox {
    std::string id;
    float x = 0, y = 0, w = 0, h = 0, alpha = 0;
};
// The stack's cards from `top` pixels down, at the right edge. Exact: the launcher's ToastHost card on ImGui's foreground list
// (inside the mod's own ImGui frame; plugin API 5). Basic: the same layout and timing with the runtime's rect and text
// (plugin API 4: its one font, a letter for the icon).
void DrawToastsExact(const ToastStack &stack, float width, float height, float top, uint64_t now, std::vector<ToastBox> *boxes);
void DrawToastsBasic(const ToastStack &stack, const MkwOverlay *o, float top, uint64_t now, std::vector<ToastBox> *boxes);

// ---------------------------------------------------------------- the page (page.cpp; plugin API 5)
// LB, RB, Start: the friends sidebar (RB opens it as Y does) and its on-screen keyboard (LB shift, Start OK)
enum class Nav : uint8_t { None, Up, Down, Left, Right, Accept, Back, X, Y, LB, RB, Start };
enum class Pointer : uint8_t { Move, LeftDown, LeftUp, Wheel, Back };

// The launcher's view, from the view poller (any thread); null: none, or the launcher stopped answering.
void SetView(std::shared_ptr<const OverlayView> view);
std::shared_ptr<const OverlayView> View();

bool PageOpen();            // any thread
bool PageShowing();         // the present thread: open, or still fading out
// Any thread: opens the page (false: no view to show), closes it. The present thread does the rest at its next frame.
bool OpenPage();
void ClosePage();
// The present thread, before DrawPage, while the page has the input. repeat: a held direction's repeat (a slider steps
// ten at a time once it is held over a second, as in the runtime's menu).
void PageNav(Nav nav, bool keyboard, bool repeat = false);
void PagePointer(Pointer kind, float x, float y, int value); // x, y: the picture's fraction (kNoPoint: where it was)
void PagePad(bool present);                                  // a pad is there (the hint bar's "connected" dot)
void PageStick(float tilt);                                  // the right stick's tilt, -1..1, up positive: scrolls the pane
// The present thread: the on-screen keyboard is up (the friends sidebar's "add a friend" field), so the physical keyboard
// types into it; PageKey hands it a key (a USB HID usage) and is true when the key is the keyboard's (a letter, a digit, -,
// space, Backspace, Enter, Esc), false for one that navigates as usual (the arrows).
bool PageTyping();
bool PageKey(uint32_t code, bool shift);
constexpr float kNoPoint = -1e9f;
// The game's picture for the Game pane's card (0: none yet; the box shows the gamepad icon).
void SetGameTexture(uint32_t texture, unsigned width, unsigned height);
// The Game pane's picture is this many stage units high: the runtime's copy is never asked larger.
constexpr float kPictureHeight = 360;
// One frame of the page on ImGui's background list (nothing while it is closed and faded out).
void DrawPage(float width, float height, float dt);
// The game's own text entry (nn::swkbd: a code it asks for), on the page's on-screen keyboard alone over the game.
// EntryStart (the guest thread): false while another is up. EntryWait (the same thread) blocks: 1 OK with *text, 0
// cancelled, -1 no frame took it up within first_draw_ms (withdrawn). EntryActive: waiting or being typed (any thread).
// EntryShowing / DrawEntry: the present thread, after DrawPage.
bool EntryStart(const std::string &title, int min_len, int max_len, bool digits);
int EntryWait(std::string *text, uint32_t first_draw_ms);
bool EntryActive();
bool EntryShowing();
void DrawEntry(float width, float height, float dt);
// The page's state for the tests and the log: {"open","entry","focus","modal","shown","input","capturing","stops":[ids]}.
std::string PageState();

// ---------------------------------------------------------------- the player's actions (core.cpp)
// POST /local/v1/overlay/action {"action","args"} on the action thread; `args` is a JSON object.
void Act(const std::string &action, const std::string &args = "{}");

// ---------------------------------------------------------------- the tests' handles (core.cpp)
namespace test {
// Everything back to "not installed" (the fonts are kept: they are slow to bake).
void Reset();
void ResetPage(); // page.cpp's part of it
// One step of each thread's loop, on the caller's thread: what the thread would sleep before its next step, in ms.
uint32_t ToastPollStep();
uint32_t ViewPollStep();
bool ActionStep();   // false: no action was waiting
void BuildFontsNow(); // what the font thread does, for the size the last frame had
ToastStack &Stack();
const std::vector<ToastBox> &Boxes(); // the last frame's cards
void SetClock(uint64_t (*now)());
float ScrollTarget(const std::string &key); // where a scrolling region is going ("nav", "lobby", the settings pane's key...)
float ScrollMax(const std::string &key);    // how far it scrolls (last frame), 0 when it does not
} // namespace test

} // namespace mkwmp::ov
