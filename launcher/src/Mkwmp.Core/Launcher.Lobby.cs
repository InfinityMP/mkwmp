// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-or-later; see LICENSE.
using System.Globalization;
using Mkwmp.Core.Net;

namespace Mkwmp.Core;

/// <summary>
/// The current lobby (docs/contracts/LAUNCHER_API.md, <c>POST /local/v1/roster</c>): the game tells who is in its
/// online lobby, by the id the server gave each member next to the name their game shows, and the launcher holds it
/// in memory (<see cref="CurrentLobby"/>) for its Current Lobby page and the game's overlay, so a player who renames
/// during the online session is still the same player.
/// <para>
/// The lobby itself is not stored: the log gets counts, never an id or a name; no report, crash record or server gets
/// any of it. The player shares it by copying a report (<see cref="LobbyReport"/>). Each race that starts is kept by
/// "Previous Races" (the last 5, 48 hours, on this PC only: Launcher.Races.cs).
/// </para>
/// </summary>
public sealed partial class Launcher
{
    private readonly CurrentLobby _lobby;

    public LobbyView Lobby => _lobby.View;

    /// <summary>"mkw.example.net" (with its port when it has one) of a server address; "" when there is none.</summary>
    internal static string HostOf(string server) =>
        Uri.TryCreate(ClientConfig.ServerBase(server), UriKind.Absolute, out var uri) ? uri.Authority : "";

    void ILocalApiHost.Roster(Roster roster)
    {
        bool nextendo;
        string server;
        lock (_gate)
        {
            nextendo = NextendoMode;
            server = nextendo ? new Uri(NextendoApi.Origin).Host : HostOf(_config.Settings.Server);
        }
        var outcome = _lobby.Apply(roster, nextendo, server);
        if (outcome.Match)
        {
            RecordRace(roster.Key); // Previous Races: who raced, the last 5 races, 48 hours (Launcher.Races.cs)
        }
        // Counts only: this log goes into bug reports.
        if (outcome.Started)
        {
            Note(string.Create(CultureInfo.InvariantCulture, $"lobby: an online session started ({outcome.Members} players)"));
        }
        if (outcome.Match)
        {
            Note(string.Create(CultureInfo.InvariantCulture, $"lobby: a match started ({outcome.Members} players)"));
        }
        if (outcome.Ended)
        {
            Note("lobby: the online session ended");
        }
        if (roster.Dropped > 0 && (outcome.Started || outcome.Match))
        {
            Note(string.Create(CultureInfo.InvariantCulture, $"lobby: {roster.Dropped} members without an id were left out"));
        }
        if (outcome.Changed)
        {
            RaiseChanged();
        }
        // Said at once (in the game when it draws the launcher's toasts), so the player can report it while it happens.
        // The log keeps the count only.
        foreach (var (before, now) in outcome.Renames)
        {
            Toast(new Toast(Strings.LobbyRenamedTitle(before), Strings.LobbyRenamedBody(now), ToastKind.Warning));
        }
        if (outcome.Renames.Count > 0)
        {
            Note(string.Create(CultureInfo.InvariantCulture, $"lobby: {outcome.Renames.Count} player(s) showed another name under the same id"));
        }
    }

    /// <summary>The game ended without saying "left": nobody is in a lobby any more.</summary>
    private void EndLobby()
    {
        if (_lobby.End())
        {
            Note("lobby: the online session ended (the game closed)");
            RaiseChanged();
        }
    }
}
