// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-or-later; see LICENSE.
using System.Globalization;
using Mkwmp.Core.Net;

namespace Mkwmp.Core;

/// <summary>
/// The mod's cheat checks (docs/contracts/LAUNCHER_API.md, <c>POST /local/v1/race/flag</c>): the game watches every
/// race player's items and speed, and tells the launcher when one does what the game's own data makes impossible
/// (HIGH) or what only looks suspicious (LOW). A HIGH flag is said at once, once per player, rule and race, as a
/// warning toast the game draws ("Ana: possible cheating"), and marks the player in Current Lobby (their row, their
/// page, and Copy Report's text), so the player can report them on Discord. A LOW flag is only logged (its rule, as a
/// count), and shown the same way only while Settings › Support › Debug mode is on.
/// <para>
/// As the current lobby itself: NOTHING IS STORED. The flags live with the lobby's members in memory for this online
/// session; the log gets rules and counts, never an id or a name.
/// </para>
/// </summary>
public sealed partial class Launcher
{
    private readonly Dictionary<string, int> _flagCounts = new(StringComparer.Ordinal);

    void ILocalApiHost.RaceFlag(RaceFlag flag)
    {
        var debug = Settings.DebugMode;
        var member = _lobby.Flag(flag);
        int count;
        lock (_flagCounts)
        {
            var key = flag.Rule + (flag.High ? " high" : " low");
            _flagCounts[key] = count = _flagCounts.GetValueOrDefault(key) + 1;
        }
        // Counts only: this log goes into bug reports.
        Note(string.Create(CultureInfo.InvariantCulture,
            $"cheat check: {flag.Rule} {(flag.High ? "high" : "low")} ({count} this session){(member is null ? ", not taken (not in the lobby, this PC's player, or said already)" : "")}"));
        if (member is null || (!flag.High && !debug))
        {
            return;
        }
        var name = member.Name.Length > 0 ? member.Name : Strings.T("lobby.no_name");
        var taken = member.Flags[^1];
        Toast(flag.High
            ? new Toast(name, Strings.CheatBody(Strings.CheatLine(taken)), ToastKind.Warning) // the user's wording: the player, then "Suspicious behavior: <reason>"
            : new Toast(Strings.CheatLowTitle(name), Strings.CheatLine(taken), ToastKind.Info));
        RaiseChanged();
    }
}
