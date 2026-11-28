// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-only; see LICENSE and NOTICE.
// The runtime's settings (plugin API 6: settings_tabs / settings_rows / settings_set) as the overlay page draws them:
// a row the runtime replays copied into the mod's own strings, and what a press on it sends back, with the semantics of
// the runtime's own menu (ui/menu/option_rows.cpp: opt_choice_list, opt_slider, opt_slider_auto). Header only, no OS
// and no ImGui, so the host-side tests check the same stepping the page does. The runtime decides everything else
// (labels in the menu language, lists from the machine, greying, the Quality cascade, saving).
#pragma once

#include "../mkw_plugin.h"
#include "model.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace mkwmp::ov {

struct SetRow {
    uint32_t kind = 0, flags = 0;
    int capture_cell = -1;
    std::string id, label, desc, note, value, value_text, fmt;
    std::vector<std::string> values, names; // CHOICE
    int current = -1, def = -1;
    double num = 0, lo = 0, hi = 0, step = 1, auto_start = 0; // SLIDER
    std::string cells[3];                                    // BIND
    bool cell_enabled[3] = {false, false, false};

    bool Has(uint32_t f) const { return (flags & f) != 0; }
    bool Off() const { return Has(MKW_SETF_DISABLED); }
};

constexpr size_t kMaxSetRows = 400;   // of one tab (the Controls tab with its bindings is the longest, ~80)
constexpr size_t kMaxChoices = 128;   // of one choice (window sizes, GPUs, languages)
constexpr int kMaxTabs = 16;

// The runtime's row in the mod's strings. Only the fields its size reaches are read (a shorter row of an older runtime
// keeps the defaults; a longer one of a later runtime is read as far as this build knows). false: not a row.
inline bool CopyRow(const MkwSettingRow *given, SetRow &out) {
    if (!given || given->size < offsetof(MkwSettingRow, id)) return false;
    MkwSettingRow r;
    memset(&r, 0, sizeof r);
    memcpy(&r, given, std::min<size_t>(given->size, sizeof r));
    auto s = [](const char *p) { return p ? Cut(p) : std::string(); };
    SetRow x;
    x.kind = r.kind;
    x.flags = r.flags;
    x.capture_cell = r.capture_cell;
    x.id = s(r.id);
    x.label = s(r.label);
    x.desc = s(r.desc);
    x.note = s(r.note);
    x.value = s(r.value);
    x.value_text = s(r.value_text);
    x.fmt = s(r.fmt);
    if (r.kind == MKW_SET_CHOICE && r.n_choices > 0 && r.choice_values) {
        const size_t n = std::min<size_t>(static_cast<size_t>(r.n_choices), kMaxChoices);
        for (size_t i = 0; i < n; ++i) {
            x.values.push_back(s(r.choice_values[i]));
            x.names.push_back(r.choice_names && r.choice_names[i] ? s(r.choice_names[i]) : x.values.back());
        }
    }
    const int n = static_cast<int>(x.values.size());
    x.current = r.current >= 0 && r.current < n ? r.current : -1;
    x.def = r.def >= 0 && r.def < n ? r.def : -1;
    x.num = r.num, x.lo = r.lo, x.hi = r.hi, x.step = r.step, x.auto_start = r.auto_start;
    if (!(x.step > 0)) x.step = 1;
    if (!(x.hi > x.lo)) x.hi = x.lo;
    for (int i = 0; i < 3; ++i) {
        x.cells[i] = s(r.cells[i]);
        x.cell_enabled[i] = r.cell_enabled[i] != 0;
    }
    out = std::move(x);
    return true;
}

// A slider's number as the runtime writes it to mkw.ini: whole numbers for a step of 1 or more, else "%g" of the step.
inline std::string SetNumber(double n, double step) {
    char out[48];
    if (step >= 1) snprintf(out, sizeof out, "%ld", std::lround(n));
    else snprintf(out, sizeof out, "%g", std::round(n / step) * step);
    return out;
}

// TOGGLE: the switch's other state (value "1" is on).
inline std::string ToggleFlip(const SetRow &r) { return r.value == "1" ? "0" : "1"; }

// CHOICE, left (-1) or right (+1): the neighbour, stopping at the ends; a value not in the list goes to the first.
// false: nothing changes.
inline bool ChoiceStep(const SetRow &r, int dir, std::string &out) {
    const int n = static_cast<int>(r.values.size());
    if (n <= 0 || dir == 0) return false;
    const int cur = r.current;
    const int next = cur < 0 ? 0 : std::clamp(cur + dir, 0, n - 1);
    if (next == cur) return false;
    out = r.values[static_cast<size_t>(next)];
    return true;
}

// The slider is at its automatic value (below lo).
inline bool SliderAuto(const SetRow &r) { return r.Has(MKW_SETF_AUTO) && r.value.empty(); }

// SLIDER, left (-1) or right (+1); held: the direction has been held over a second (ten steps at a time, as the menu:
// always on a slider with an automatic value, on a plain one only over a range of more than 40 steps).
inline bool SliderStep(const SetRow &r, int dir, bool held, std::string &out) {
    if (dir == 0 || !(r.step > 0)) return false;
    const double eps = r.step * 0.01;
    if (r.Has(MKW_SETF_AUTO)) {
        const int steps = held ? 10 : 1;
        if (SliderAuto(r)) {
            if (dir < 0) return false; // left stops at automatic
            out = SetNumber(std::clamp(r.auto_start, r.lo, r.hi), r.step);
            return true;
        }
        const double v = r.num;
        double n = v + dir * r.step * steps;
        if (n < r.lo - eps) {
            if (dir < 0 && std::fabs(v - r.lo) < eps) { // left from the lowest: automatic
                out.clear();
                return true;
            }
            n = r.lo;
        } else if (n > r.hi + eps) {
            n = r.hi;
        }
        if (std::fabs(n - v) < eps) return false;
        out = SetNumber(n, r.step);
        return true;
    }
    const int steps = held && (r.hi - r.lo) > 40 * r.step ? 10 : 1;
    const double v = r.num;
    double n = std::round(v / r.step) * r.step + dir * r.step * steps;
    n = std::clamp(n, r.lo, r.hi);
    if (std::fabs(n - v) < eps) return false;
    out = SetNumber(n, r.step);
    return true;
}

// Where the thumb is, 0..1 (automatic: at the left end).
inline float SliderFraction(const SetRow &r) {
    if (SliderAuto(r) || !(r.hi > r.lo)) return 0;
    return static_cast<float>(std::clamp((r.num - r.lo) / (r.hi - r.lo), 0.0, 1.0));
}

// The value at `fraction` of the track (a tap or a drag of the mouse), on the step. false: the same value.
inline bool SliderAt(const SetRow &r, float fraction, std::string &out) {
    if (!(r.hi > r.lo) || !(r.step > 0)) return false;
    const double f = std::clamp(static_cast<double>(fraction), 0.0, 1.0);
    double n = r.lo + std::round(f * (r.hi - r.lo) / r.step) * r.step;
    n = std::clamp(n, r.lo, r.hi);
    if (!SliderAuto(r) && std::fabs(n - r.num) < r.step * 0.01) return false;
    out = SetNumber(n, r.step);
    return true;
}

// BIND: what a press on a cell sends.
inline std::string BindCapture(int cell) { return "capture:" + std::to_string(cell); }
inline std::string BindClear(int cell) { return "clear:" + std::to_string(cell); }

// The id of the Advanced tab's "Reset all settings to defaults" (its set "press" is refused: settings_confirm_reset).
constexpr const char *kResetId = "##reset";

} // namespace mkwmp::ov
