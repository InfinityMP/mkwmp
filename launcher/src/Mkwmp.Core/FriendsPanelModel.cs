// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-or-later; see LICENSE.
using System.Globalization;

namespace Mkwmp.Core;

/// <summary>What a line of the friends panel is.</summary>
public enum FriendsLineKind
{
    /// <summary>"REQUESTS · 2", "FRIENDS · 5 ONLINE", "SENT · 1", "PLAYERS YOU MET · 2".</summary>
    Section,
    /// <summary>Someone who wants to be a friend: Accept / Decline (an MKWMP server's, or Nextendo's with a pid).</summary>
    Request,
    /// <summary>A friend on an MKWMP server: A opens the small menu (Remove friend).</summary>
    Friend,
    /// <summary>A request the player sent on an MKWMP server: Cancel.</summary>
    Sent,
    /// <summary>A friend on Nextendo Network: A opens the small menu (favourite, remove, block).</summary>
    NextendoFriend,
    /// <summary>Someone the player asked on Nextendo: no button (Nextendo cannot take a request back).</summary>
    NextendoSent,
    /// <summary>A player met in a race on Nextendo: Add (when Nextendo gave their friend code).</summary>
    NextendoMet,
}

/// <summary>
/// A line of the friends panel, as the launcher's panel and the game's overlay both list it (<see cref="FriendsPanelModel"/>).
/// <paramref name="Key"/> is what makes it the same line after the list changed ("friend:Luna", "nx:1800000011").
/// <paramref name="Text"/>: a section's title; under a request or a person their note; a friend's state ("Racing",
/// "Playing MKW · Online").
/// </summary>
public sealed record FriendsLine(FriendsLineKind Kind, string Key, string Name, string Text, long Pid = 0)
{
    public FriendState State { get; init; } = FriendState.Offline;

    /// <summary>On Nextendo: their friend code ("" when Nextendo gave none).</summary>
    public string FriendCode { get; init; } = "";

    /// <summary>On Nextendo: a favourite (a star beside the name).</summary>
    public bool Favorite { get; init; }

    /// <summary>"Add" on a player met in a race who can be asked; "" for none.</summary>
    public string Action { get; init; } = "";

    /// <summary>A line that is a focus stop of its own or holds buttons (every one but a section and a request sent on Nextendo).</summary>
    public bool Acts => Kind is not (FriendsLineKind.Section or FriendsLineKind.NextendoSent);
}

/// <summary>
/// The friends panel's state as one value: the launcher's own panel (FriendsPanelViewModel) and the game's in-game
/// overlay (Overlay/GameOverlay.cs) draw the same thing from it, and act on it through the same methods of
/// <see cref="ILauncher"/> (<see cref="AddAsync"/>, <see cref="AcceptAsync"/>, ...). On an MKWMP server: add by gamertag,
/// REQUESTS, FRIENDS, SENT; without a server (<see cref="Locked"/>) nothing but the locked state. While PLAY goes to
/// Nextendo Network with a linked account (<see cref="OnNextendo"/>): the player's own friend code, add by friend code,
/// REQUESTS, FRIENDS (who plays and who is online first, favourites before the others), SENT and PLAYERS YOU MET.
/// </summary>
public sealed class FriendsPanelModel
{
    private readonly ILauncher _launcher;
    private readonly string? _localNote;
    private readonly bool _localNoteIsGood;

    /// <param name="localNote">The panel's own line, when it has one now (a friend code copied, a gamertag that is not one): it
    /// takes the place of the launcher's note.</param>
    private FriendsPanelModel(ILauncher launcher, string? localNote, bool localNoteIsGood)
    {
        _launcher = launcher;
        _localNote = localNote;
        _localNoteIsGood = localNoteIsGood;
        Lines = Build();
    }

    /// <summary>The panel now, with its own line when it has one (null: the launcher's).</summary>
    public static FriendsPanelModel Of(ILauncher launcher, string? localNote = null, bool localNoteIsGood = false)
    {
        ArgumentNullException.ThrowIfNull(launcher);
        return new FriendsPanelModel(launcher, localNote, localNoteIsGood);
    }

    private FriendsView Friends => _launcher.Friends;

    private NextendoFriendsView Nx => _launcher.NextendoFriends;

    private static string T(string key) => Strings.T(key);

    private static string Count(int n) => n.ToString(CultureInfo.CurrentCulture);

    /// <summary>PLAY goes to Nextendo Network with a linked account: the panel shows that account's Nextendo friends.</summary>
    public bool OnNextendo => Nx.Enabled;

    /// <summary>An action is under way (one at a time): another is not started.</summary>
    public bool Busy => OnNextendo ? Nx.Busy : Friends.Busy;

    /// <summary>No server is set (and no Nextendo account plays): no list, no add field, only the locked state.</summary>
    public bool Locked => !_launcher.OnlineEnabled && !OnNextendo;

    public bool Unlocked => !Locked;

    /// <summary>A valid gamertag and its PIN (on Nextendo: the linked account): without them there is no friends list.</summary>
    public bool SignedIn => OnNextendo || (!Locked && _launcher.Profile.SignedIn);

    /// <summary>The hint bar offers Friends (Y): on MKWMP servers always; on Nextendo once an account's friends are there.</summary>
    public bool ShowHint => !_launcher.Nextendo.Preferred || OnNextendo;

    /// <summary>"5 of 8 online"; nothing before the list is there.</summary>
    public string Summary => OnNextendo
        ? Nx is { Loaded: true, Friends.Count: > 0 }
            ? Strings.F("friends.summary", ("online", Count(Nx.OnlineCount)), ("total", Count(Nx.Friends.Count)))
            : ""
        : SignedIn && Friends.Loaded && Friends.Friends.Count > 0
        ? Strings.F("friends.summary", ("online", Count(Friends.OnlineCount)), ("total", Count(Friends.Friends.Count)))
        : "";

    /// <summary>The linked account's friend code ("" on an MKWMP server, or when Nextendo gave none).</summary>
    public string MyCode => OnNextendo ? _launcher.Nextendo.FriendCode : "";

    public bool ShowMyCode => MyCode.Length > 0;

    /// <summary>"Add a friend by gamertag"; on Nextendo, by friend code.</summary>
    public string AddHint => T(OnNextendo ? "friends.nx.add_hint" : "friends.add_hint");

    /// <summary>The on-screen keyboard's title for the field.</summary>
    public string AddTitle => T(OnNextendo ? "friends.nx.add_title" : "friends.add_title");

    /// <summary>A gamertag is 16 at most; a friend code is typed with its dashes, or pasted with spaces around it.</summary>
    public int EntryMax => OnNextendo ? NextendoFriendCode.MaxTyped : 16;

    /// <summary>The field takes digits (a friend code: "SW" and the dashes are added), else a gamertag's characters.</summary>
    public bool EntryDigits => OnNextendo;

    /// <summary>Exactly one message line, as in the Rust launcher: not signed in, the last outcome, loading, or what friends are.</summary>
    public string NoteText => OnNextendo
        ? _localNote ?? Nx.Note ?? (!Nx.Loaded ? Strings.LoadingFriends : Strings.NextendoFriendsHint)
        : !SignedIn ? Strings.RegisterToAddFriends
        : _localNote ?? Friends.Note
        ?? (!Friends.Loaded ? Strings.LoadingFriends : Strings.FriendsAreOnServer);

    /// <summary>bad / good / muted.</summary>
    public string NoteTone => _localNote is not null && OnNextendo ? _localNoteIsGood ? "good" : "bad"
        : OnNextendo ? Nx.Note is not null ? Nx.NoteIsError ? "bad" : "good" : "muted"
        : !SignedIn ? "muted"
        : _localNote is not null ? "bad"
        : Friends.Note is not null ? Friends.NoteIsError ? "bad" : "good"
        : "muted";

    public bool IsLoading => OnNextendo ? !Nx.Loaded && Nx.Note is null : SignedIn && !Friends.Loaded;

    public bool IsEmpty => OnNextendo
        ? Nx is { Loaded: true, Friends.Count: 0, Incoming.Count: 0, Sent.Count: 0, Recent.Count: 0 }
        : SignedIn && Friends.Loaded && Friends.Friends.Count == 0 && Friends.Incoming.Count == 0 && Friends.Outgoing.Count == 0;

    /// <summary>"No friends yet. Add someone by their gamertag above."; on Nextendo, by their friend code.</summary>
    public string EmptyText => T(OnNextendo ? "friends.nx.empty" : "friends.empty");

    /// <summary>The locked state's title (views/OnlineLocked: offline until updated, Nextendo's own words, or an MKWMP server's).</summary>
    public string LockedTitle => _launcher.OnlineBlockedByUpdate ? T("core.update_to_play_online")
        : _launcher.Nextendo.Preferred ? T("friends.nx.locked.title") : T("friends.locked.title");

    public string LockedText => _launcher.OnlineBlockedByUpdate ? T("online.update.text")
        : _launcher.Nextendo.Preferred ? T("friends.nx.locked.text") : T("friends.locked.text");

    /// <summary>Sections and their lines, in the panel's order.</summary>
    public IReadOnlyList<FriendsLine> Lines { get; }

    /// <summary>The line of that key, or null (it went).</summary>
    public FriendsLine? Line(string key) => Lines.FirstOrDefault(l => l.Kind != FriendsLineKind.Section && l.Key == key);

    private List<FriendsLine> Build()
    {
        var lines = new List<FriendsLine>();
        void Section(string key, string text) => lines.Add(new FriendsLine(FriendsLineKind.Section, "section:" + key, "", text));
        if (OnNextendo)
        {
            BuildNextendo(lines, Section);
            return lines;
        }
        var friends = Friends;
        if (!SignedIn || !friends.Loaded)
        {
            return lines;
        }
        if (friends.Incoming.Count > 0)
        {
            Section("requests", Strings.F("friends.section.requests", ("n", Count(friends.Incoming.Count))));
            lines.AddRange(friends.Incoming.Select(r => new FriendsLine(FriendsLineKind.Request, "in:" + r.Name, r.Name, T("friends.wants"))));
        }
        if (friends.Friends.Count > 0)
        {
            Section("friends", Strings.F("friends.section.friends", ("n", Count(friends.OnlineCount))));
            lines.AddRange(friends.Friends.OrderBy(f => f.State).ThenBy(f => f.Name, StringComparer.CurrentCultureIgnoreCase)
                .Select(f => new FriendsLine(FriendsLineKind.Friend, "friend:" + f.Name, f.Name, StateText(f.State)) { State = f.State }));
        }
        if (friends.Outgoing.Count > 0)
        {
            Section("sent", Strings.F("friends.section.sent", ("n", Count(friends.Outgoing.Count))));
            lines.AddRange(friends.Outgoing.Select(r => new FriendsLine(FriendsLineKind.Sent, "out:" + r.Name, r.Name, T("friends.sent"))));
        }
        return lines;
    }

    /// <summary>The lines of a Nextendo account's friends: REQUESTS, FRIENDS, SENT, PLAYERS YOU MET.</summary>
    private void BuildNextendo(List<FriendsLine> lines, Action<string, string> section)
    {
        var nx = Nx;
        if (!nx.Loaded)
        {
            return;
        }
        static string Id(long pid) => pid.ToString(CultureInfo.InvariantCulture);
        if (nx.Incoming.Count > 0)
        {
            section("requests", Strings.F("friends.section.requests", ("n", Count(nx.Incoming.Count))));
            lines.AddRange(nx.Incoming.Select(r => new FriendsLine(FriendsLineKind.Request, "nxin:" + Id(r.Pid), NameOf(r), T("friends.wants"), r.Pid)));
        }
        if (nx.Friends.Count > 0)
        {
            section("friends", Strings.F("friends.section.friends", ("n", Count(nx.OnlineCount))));
            lines.AddRange(nx.Ordered(StringComparer.CurrentCultureIgnoreCase).Select(f =>
                new FriendsLine(FriendsLineKind.NextendoFriend, "nx:" + Id(f.Pid), f.Name.Length > 0 ? f.Name : Strings.NextendoSomeone, NextendoStateText(f), f.Pid)
                {
                    State = f.State,
                    FriendCode = f.FriendCode,
                    Favorite = f.Favorite,
                }));
        }
        if (nx.Sent.Count > 0)
        {
            section("sent", Strings.F("friends.section.sent", ("n", Count(nx.Sent.Count))));
            lines.AddRange(nx.Sent.Select(p => new FriendsLine(FriendsLineKind.NextendoSent, "nxout:" + Id(p.Pid), NameOf(p), T("friends.sent"), p.Pid)
            {
                FriendCode = p.FriendCode,
            }));
        }
        if (nx.Recent.Count > 0)
        {
            section("met", Strings.F("friends.nx.section.met", ("n", Count(nx.Recent.Count))));
            lines.AddRange(nx.Recent.Select(p => new FriendsLine(FriendsLineKind.NextendoMet, "nxmet:" + Id(p.Pid), NameOf(p), p.FriendCode, p.Pid)
            {
                FriendCode = p.FriendCode,
                Action = T("friends.add"),
            }));
        }
    }

    private static string NameOf(NextendoPerson who) => who.Name.Length > 0 ? who.Name : who.FriendCode.Length > 0 ? who.FriendCode : Strings.NextendoSomeone;

    /// <summary>"Playing MKW · Online", "Playing", "Online", "Offline"; "Account closed" for one Nextendo closed.</summary>
    public static string NextendoStateText(NextendoFriend friend)
    {
        ArgumentNullException.ThrowIfNull(friend);
        if (friend.Banned)
        {
            return T("friends.nx.banned");
        }
        if (friend.State != FriendState.Playing)
        {
            return T(friend.State == FriendState.Online ? "friends.online" : "friends.offline");
        }
        var playing = friend.Game.Length > 0 ? Strings.F("friends.nx.playing_game", ("game", friend.Game)) : T("friends.nx.playing");
        return friend.Detail.Length > 0 ? playing + " · " + friend.Detail : playing;
    }

    /// <summary>"Racing" / "Online" / "Offline".</summary>
    public static string StateText(FriendState state) => T(state switch
    {
        FriendState.Playing => "friends.playing",
        FriendState.Online => "friends.online",
        _ => "friends.offline",
    });

    /// <summary>3-16 of A-Z a-z 0-9 _ - (the server's rule).</summary>
    public static bool ValidName(string name) =>
        name is { Length: >= 3 and <= 16 } && name.All(c => char.IsAsciiLetterOrDigit(c) || c is '_' or '-');

    /// <summary>What the "add a friend" field keeps of what was typed: a gamertag has no spaces; a friend code keeps what was typed (it is read leniently).</summary>
    public string CleanEntry(string? typed) => OnNextendo ? (typed ?? "").TrimStart() : string.Concat((typed ?? "").Where(c => !char.IsWhiteSpace(c)));

    // ---- what the panel does (the launcher's own methods) ----------------------------------------------------------

    /// <summary>
    /// "Add": a request to that gamertag (on Nextendo, that friend code). Null when it went (its outcome is the launcher's
    /// note); else the rule it broke, for the panel's own line (nothing was sent). Nothing while another action runs or
    /// nobody is signed in ("": nothing to say).
    /// </summary>
    public string? Add(string entry, out Task sent)
    {
        sent = Task.CompletedTask;
        var text = (entry ?? "").Trim();
        if (!SignedIn || Busy)
        {
            return "";
        }
        if (OnNextendo)
        {
            if (NextendoFriendCode.Normalize(text) is not { } code)
            {
                return Strings.NextendoFriendCodeRule;
            }
            sent = _launcher.AddNextendoFriendAsync(code);
            return null;
        }
        if (!ValidName(text))
        {
            return Strings.NameRule;
        }
        sent = _launcher.AddFriendAsync(text);
        return null;
    }

    /// <summary>Accept a request.</summary>
    public Task AcceptAsync(FriendsLine line)
    {
        ArgumentNullException.ThrowIfNull(line);
        return line.Pid != 0 ? _launcher.AcceptNextendoFriendAsync(line.Pid) : _launcher.AcceptFriendAsync(line.Name);
    }

    /// <summary>Decline a request.</summary>
    public Task DeclineAsync(FriendsLine line)
    {
        ArgumentNullException.ThrowIfNull(line);
        return line.Pid != 0 ? _launcher.DeclineNextendoFriendAsync(line.Pid) : _launcher.RemoveFriendAsync(line.Name, FriendRemoval.Reject);
    }

    /// <summary>Cancel a request the player sent (an MKWMP server's: Nextendo has no way to take one back).</summary>
    public Task CancelAsync(FriendsLine line)
    {
        ArgumentNullException.ThrowIfNull(line);
        return _launcher.RemoveFriendAsync(line.Name, FriendRemoval.Cancel);
    }

    /// <summary>Remove a friend (asked first by the panel).</summary>
    public Task RemoveAsync(FriendsLine line)
    {
        ArgumentNullException.ThrowIfNull(line);
        return line.Pid != 0 ? _launcher.RemoveNextendoFriendAsync(line.Pid) : _launcher.RemoveFriendAsync(line.Name, FriendRemoval.Unfriend);
    }

    /// <summary>Block a player on Nextendo (asked first by the panel).</summary>
    public Task BlockAsync(FriendsLine line)
    {
        ArgumentNullException.ThrowIfNull(line);
        return _launcher.BlockNextendoPlayerAsync(line.Pid);
    }

    /// <summary>A Nextendo friend becomes a favourite, or no longer one.</summary>
    public Task FavoriteAsync(FriendsLine line, bool favorite)
    {
        ArgumentNullException.ThrowIfNull(line);
        return _launcher.FavoriteNextendoFriendAsync(line.Pid, favorite);
    }

    /// <summary>"Add" on someone met in a race: a request to their friend code (none without one).</summary>
    public Task AddMetAsync(FriendsLine line)
    {
        ArgumentNullException.ThrowIfNull(line);
        return line.FriendCode.Length > 0 ? _launcher.AddNextendoFriendAsync(line.FriendCode) : Task.CompletedTask;
    }
}
