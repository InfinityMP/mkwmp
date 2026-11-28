// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-or-later; see LICENSE.
using System.Collections.ObjectModel;
using System.Globalization;
using System.Windows.Input;
using Mkwmp.App.Controls;
using Mkwmp.App.Input;
using Mkwmp.Core;

namespace Mkwmp.App.ViewModels;

/// <summary>A line of the friends panel's list. The same instance while its person stays in the list (the focus stays).</summary>
public abstract class FriendsRow : ObservableObject
{
    private bool _isDefault;
    private string? _picture;
    private string _color = "";

    protected FriendsRow(string key) => Key = key;

    /// <summary>On Nextendo: the person's profile picture (a file), when it is here; null: the disc with their initials.</summary>
    public string? Picture
    {
        get => _picture;
        set => Set(ref _picture, value);
    }

    /// <summary>On Nextendo: the colour behind their picture, "#rrggbb"; "": the colour of the name.</summary>
    public string Color
    {
        get => _color;
        set => Set(ref _color, value);
    }

    /// <summary>What makes it the same line after the list changed ("friend:Luna").</summary>
    public string Key { get; }

    /// <summary>Gets the focus when the panel opens, or when the line that had it is gone.</summary>
    public bool IsDefault
    {
        get => _isDefault;
        set => Set(ref _isDefault, value);
    }
}

/// <summary>"REQUESTS · 2", "FRIENDS · 5 ONLINE", "SENT · 1".</summary>
public sealed class FriendsSection : FriendsRow
{
    private string _text = "";

    public FriendsSection(string key)
        : base("section:" + key)
    {
    }

    public string Text
    {
        get => _text;
        set => Set(ref _text, value);
    }
}

/// <summary>Someone who wants to be a friend: Accept / Decline.</summary>
public sealed class FriendRequestRow : FriendsRow
{
    /// <param name="pid">On Nextendo: who (names are not unique there); 0 on an MKWMP server, where the name is who.</param>
    public FriendRequestRow(string name, string note, Action<FriendRequestRow> accept, Action<FriendRequestRow> decline, long pid = 0)
        : base(pid != 0 ? "nxin:" + pid.ToString(CultureInfo.InvariantCulture) : "in:" + name)
    {
        Pid = pid;
        Name = name;
        Note = note;
        AcceptCommand = new RelayCommand(() => accept(this));
        DeclineCommand = new RelayCommand(() => decline(this));
    }

    public long Pid { get; }

    public string Name { get; }

    public string Note { get; }

    public ICommand AcceptCommand { get; }

    public ICommand DeclineCommand { get; }
}

/// <summary>A friend: A opens the small menu (Remove friend).</summary>
public sealed class FriendRow : FriendsRow
{
    private FriendState _state;
    private string _stateText = "";

    public FriendRow(string name, Action<FriendRow> open)
        : base("friend:" + name)
    {
        Name = name;
        OpenCommand = new RelayCommand(() => open(this));
    }

    public string Name { get; }

    public ICommand OpenCommand { get; }

    public FriendState State
    {
        get => _state;
        set
        {
            if (Set(ref _state, value))
            {
                Raise(nameof(Presence));
            }
        }
    }

    public AvatarPresence Presence => _state switch
    {
        FriendState.Playing => AvatarPresence.Playing,
        FriendState.Online => AvatarPresence.Online,
        _ => AvatarPresence.Offline,
    };

    /// <summary>"Racing" / "Online" / "Offline".</summary>
    public string StateText
    {
        get => _stateText;
        set => Set(ref _stateText, value);
    }
}

/// <summary>A request the player sent: Cancel.</summary>
public sealed class FriendSentRow : FriendsRow
{
    public FriendSentRow(string name, string note, Action<FriendSentRow> cancel)
        : base("out:" + name)
    {
        Name = name;
        Note = note;
        CancelCommand = new RelayCommand(() => cancel(this));
    }

    public string Name { get; }

    public string Note { get; }

    public ICommand CancelCommand { get; }
}

/// <summary>A friend on Nextendo Network: A opens the small menu (favourite, remove, block). Told apart by pid: names there are not unique.</summary>
public sealed class NextendoFriendRow : FriendsRow
{
    private string _name = "";
    private FriendState _state;
    private string _stateText = "";
    private string _friendCode = "";
    private bool _favorite;

    public NextendoFriendRow(long pid, Action<NextendoFriendRow> open)
        : base("nx:" + pid.ToString(CultureInfo.InvariantCulture))
    {
        Pid = pid;
        OpenCommand = new RelayCommand(() => open(this));
    }

    public long Pid { get; }

    public ICommand OpenCommand { get; }

    public string Name
    {
        get => _name;
        set => Set(ref _name, value);
    }

    public FriendState State
    {
        get => _state;
        set
        {
            if (Set(ref _state, value))
            {
                Raise(nameof(Presence));
            }
        }
    }

    public AvatarPresence Presence => _state switch
    {
        FriendState.Playing => AvatarPresence.Playing,
        FriendState.Online => AvatarPresence.Online,
        _ => AvatarPresence.Offline,
    };

    /// <summary>"Playing MKW" / "Online" / "Offline", under the name.</summary>
    public string StateText
    {
        get => _stateText;
        set => Set(ref _stateText, value);
    }

    public string FriendCode
    {
        get => _friendCode;
        set => Set(ref _friendCode, value);
    }

    /// <summary>A star beside the name.</summary>
    public bool Favorite
    {
        get => _favorite;
        set => Set(ref _favorite, value);
    }
}

/// <summary>Someone on Nextendo who is not a friend (yet): asked by the player (no button: Nextendo cannot take a request back), or met in a race (Add).</summary>
public sealed class NextendoPersonRow : FriendsRow
{
    public NextendoPersonRow(string key, NextendoPerson who, string name, string note, string? action, Action<NextendoPersonRow> act)
        : base(key)
    {
        Who = who;
        Name = name;
        Note = note;
        ActionLabel = action ?? "";
        ActCommand = new RelayCommand(() => act(this));
    }

    public NextendoPerson Who { get; }

    public string Name { get; }

    /// <summary>"request sent", or their friend code.</summary>
    public string Note { get; }

    /// <summary>"Add"; "" for a line with no button.</summary>
    public string ActionLabel { get; }

    public bool HasAction => ActionLabel.Length > 0;

    public ICommand ActCommand { get; }
}

/// <summary>
/// The friends panel that slides in from the right on any page (Y / RB / F): the Rust launcher's
/// FRIENDS card. Add a friend by gamertag, one message line, then REQUESTS (Accept / Decline),
/// FRIENDS (A: Remove friend, after a confirmation) and SENT (Cancel). Without a server
/// (<see cref="Locked"/>) it is only the locked state: friends live on a server.
/// <para>
/// While PLAY goes to Nextendo Network with a linked account (<see cref="OnNextendo"/>) the same panel shows that
/// account's Nextendo friends (<see cref="ILauncher.NextendoFriends"/>): the player's own friend code with Copy, add
/// by friend code, REQUESTS, FRIENDS (who plays and who is online first, favourites before the others; A: favourite,
/// remove, block), SENT and PLAYERS YOU MET (Add). On an MKWMP server it is exactly as it always was.
/// </para>
/// <para>
/// What it shows and what its buttons do is <see cref="FriendsPanelModel"/>'s (Mkwmp.Core), which the game's in-game
/// overlay draws too (Overlay/GameOverlay.cs): this class only keeps the lines' instances, the focus and the dialogs.
/// </para>
/// </summary>
public sealed class FriendsPanelViewModel : LayerViewModel
{
    private readonly ShellViewModel _shell;
    private string _entry = "";
    private string? _localNote;
    private bool _localNoteIsGood;
    private string? _focusName;

    public FriendsPanelViewModel(ShellViewModel shell)
    {
        _shell = shell ?? throw new ArgumentNullException(nameof(shell));
        AddCommand = new RelayCommand(Add);
        ConfigureOnlineCommand = new RelayCommand(shell.ConfigureOnline);
        CopyCodeCommand = new RelayCommand(CopyCode);
        LobbyCommand = new RelayCommand(() => LobbyViewModel.Show(shell));
        PreviousRacesCommand = new RelayCommand(() => PreviousRacesViewModel.Show(shell));
        Build();
    }

    public Strings S => _shell.S;

    private ILauncher Launcher => _shell.Launcher;

    /// <summary>The panel now (Mkwmp.Core): what it shows, and what its buttons do.</summary>
    private FriendsPanelModel M => FriendsPanelModel.Of(Launcher, _localNote, _localNoteIsGood);

    /// <summary>PLAY goes to Nextendo Network with a linked account: the panel shows that account's Nextendo friends.</summary>
    public bool OnNextendo => Launcher.NextendoFriends.Enabled;

    /// <summary>An action is under way (one at a time).</summary>
    private bool Busy => M.Busy;

    /// <summary>No server is set (and no Nextendo account plays): no list, no add field, only "Configure online" (on Nextendo: "Sign in with Nextendo").</summary>
    public bool Locked => M.Locked;

    public bool Unlocked => !Locked;

    /// <summary>"Current Lobby": who is in the game's online lobby right now, in memory only (the panel closes; LobbyViewModel).</summary>
    public ICommand LobbyCommand { get; }

    /// <summary>"Previous Races": who the player raced with, the last 5 races kept 48 hours on this PC (the panel closes; PreviousRacesViewModel).</summary>
    public ICommand PreviousRacesCommand { get; }

    /// <summary>The locked state's button: Settings › Online (the panel closes).</summary>
    public ICommand ConfigureOnlineCommand { get; }

    /// <summary>A valid gamertag and its PIN (on Nextendo: the linked account): without them there is no friends list.</summary>
    public bool SignedIn => M.SignedIn;

    /// <summary>"5 of 8 online"; nothing before the list is there.</summary>
    public string Summary => M.Summary;

    // ── on Nextendo: the player's own friend code ──

    /// <summary>The linked account's friend code ("" on an MKWMP server, or when Nextendo gave none).</summary>
    public string MyCode => M.MyCode;

    public bool ShowMyCode => MyCode.Length > 0;

    /// <summary>Copies <see cref="MyCode"/>: what a friend types to add the player.</summary>
    public ICommand CopyCodeCommand { get; }

    private void CopyCode()
    {
        if (MyCode.Length == 0)
        {
            return;
        }
        _localNoteIsGood = ShellViewModel.CopyText(MyCode);
        _localNote = S[_localNoteIsGood ? "friends.nx.copied" : "friends.nx.copy_failed"];
        Raise(nameof(NoteText));
        Raise(nameof(NoteTone));
    }

    // ── add a friend ──

    /// <summary>"Add a friend by gamertag"; on Nextendo, by friend code.</summary>
    public string AddHint => M.AddHint;

    /// <summary>The on-screen keyboard's title for the field.</summary>
    public string AddTitle => M.AddTitle;

    /// <summary>A gamertag is 16 at most; a friend code is typed with its dashes, or pasted with spaces around it.</summary>
    public int EntryMax => M.EntryMax;

    /// <summary>The on-screen keyboard's keys: a gamertag's, or digits (the twelve of a friend code; "SW" and the dashes are added).</summary>
    public KeyboardCharset EntryCharset => M.EntryDigits ? KeyboardCharset.Digits : KeyboardCharset.Gamertag;

    /// <summary>The "add a friend" field. Gamertags have no spaces; a friend code keeps what was typed (it is read leniently).</summary>
    public string Entry
    {
        get => _entry;
        set
        {
            var clean = M.CleanEntry(value);
            var changed = _entry != clean;
            _entry = clean;
            if (changed)
            {
                (_localNote, _localNoteIsGood) = (null, false);
                Raise(nameof(NoteText));
                Raise(nameof(NoteTone));
                Raise(nameof(ShowPlaceholder));
            }
            if (changed || clean != value)
            {
                Raise();
            }
        }
    }

    public bool ShowPlaceholder => _entry.Length == 0;

    public ICommand AddCommand { get; }

    /// <summary>3-16 of A-Z a-z 0-9 _ - (the server's rule).</summary>
    public static bool ValidName(string name) => FriendsPanelModel.ValidName(name);

    private void Add()
    {
        var entry = _entry;
        if (M.Add(entry, out var sent) is { } why)
        {
            if (why.Length > 0)
            {
                (_localNote, _localNoteIsGood) = (why, false);
                Raise(nameof(NoteText));
                Raise(nameof(NoteTone));
            }
            return;
        }
        Entry = "";
        Run(() => sent);
    }

    /// <summary>Enter in the field, or OK on the on-screen keyboard: adds when the gamertag is a valid one.</summary>
    public void Submit()
    {
        if (_entry.Length > 0)
        {
            Add();
        }
    }

    /// <summary>Exactly one message line, as in the Rust launcher: not signed in, the last outcome, loading, or what friends are.</summary>
    public string NoteText => M.NoteText;

    /// <summary>bad / good / muted.</summary>
    public string NoteTone => M.NoteTone;

    public bool IsLoading => M.IsLoading;

    public bool IsEmpty => M.IsEmpty;

    /// <summary>"No friends yet. Add someone by their gamertag above."; on Nextendo, by their friend code.</summary>
    public string EmptyText => M.EmptyText;

    // ── the list ──

    /// <summary>Sections and their lines, changed in place.</summary>
    public ObservableCollection<FriendsRow> Rows { get; } = [];

    public override IReadOnlyList<Hint> Hints => [new Hint(PadButton.B, S["hint.close"]), new Hint(PadButton.A, S["hint.ok"])];

    /// <summary>The line that gets the focus when the panel opens next (a friend's avatar of the top bar was chosen).</summary>
    public void FocusOn(string? name)
    {
        _focusName = name;
        ApplyDefault();
    }

    public override void OnOpened()
    {
        ApplyDefault();
        if (OnNextendo)
        {
            Run(Launcher.RefreshNextendoFriendsAsync); // the list now, with the players met lately
        }
    }

    public override void OnClosed()
    {
        _focusName = null;
        (_localNote, _localNoteIsGood) = (null, false);
        Raise(nameof(NoteText));
        Raise(nameof(NoteTone));
    }

    public override void OnStateChanged()
    {
        Build();
        ApplyDefault();
        base.OnStateChanged();
    }

    private void Build()
    {
        var model = M;
        // in place: a line that stays keeps its instance (and the focus on it)
        var lines = model.Lines;
        for (var i = 0; i < lines.Count; i++)
        {
            var line = lines[i];
            var at = -1;
            for (var j = i; j < Rows.Count; j++)
            {
                if (Rows[j].Key == line.Key)
                {
                    at = j;
                    break;
                }
            }
            if (at < 0)
            {
                Rows.Insert(i, Create(line));
            }
            else if (at != i)
            {
                Rows.Move(at, i);
            }
            Update(Rows[i], line);
        }
        while (Rows.Count > lines.Count)
        {
            Rows.RemoveAt(Rows.Count - 1);
        }
    }

    /// <summary>A line's row, the first time it is listed.</summary>
    private FriendsRow Create(FriendsLine line) => line.Kind switch
    {
        FriendsLineKind.Section => new FriendsSection(line.Key["section:".Length..]),
        FriendsLineKind.Request => new FriendRequestRow(line.Name, line.Text, Accept, Decline, line.Pid),
        FriendsLineKind.Friend => new FriendRow(line.Name, OpenFriend),
        FriendsLineKind.Sent => new FriendSentRow(line.Name, line.Text, CancelRequest),
        FriendsLineKind.NextendoFriend => new NextendoFriendRow(line.Pid, OpenNextendoFriend),
        FriendsLineKind.NextendoSent => new NextendoPersonRow(line.Key, new NextendoPerson(line.Pid, line.Name, line.FriendCode), line.Name, line.Text, null, _ => { }),
        _ => new NextendoPersonRow(line.Key, new NextendoPerson(line.Pid, line.Name, line.FriendCode), line.Name, line.Text, line.Action, AddMet),
    };

    /// <summary>What changes on a line that stays: a section's count, a friend's state and name, the pictures.</summary>
    private void Update(FriendsRow row, FriendsLine line)
    {
        switch (row)
        {
            case FriendsSection section:
                section.Text = line.Text;
                break;
            case FriendRow friend:
                friend.State = line.State;
                friend.StateText = line.Text;
                break;
            case NextendoFriendRow nx:
                nx.Name = line.Name;
                nx.State = line.State;
                nx.StateText = line.Text;
                nx.FriendCode = line.FriendCode;
                nx.Favorite = line.Favorite;
                break;
        }
        if (line.Pid != 0)
        {
            Draw(row, line.Pid);
        }
    }

    /// <summary>The person's Nextendo picture and colour on their line (the picture arrives a moment after the list).</summary>
    private void Draw(FriendsRow row, long pid)
    {
        var look = Launcher.NextendoAvatarOf(pid);
        (row.Picture, row.Color) = (look.Path, look.Color);
    }

    /// <summary>The model's line of a row (null: it went).</summary>
    private FriendsLine? LineOf(FriendsRow row) => M.Line(row.Key);

    /// <summary>One default line at most: the asked friend, else the first request, else none (the add field is first).</summary>
    private void ApplyDefault()
    {
        FriendsRow? chosen = null;
        if (_focusName is { } name)
        {
            chosen = Rows.FirstOrDefault(r => r is NextendoFriendRow nx && string.Equals(nx.Name, name, StringComparison.OrdinalIgnoreCase))
                ?? Rows.FirstOrDefault(r => r is FriendRow friend && string.Equals(friend.Name, name, StringComparison.OrdinalIgnoreCase))
                ?? Rows.FirstOrDefault(r => r is FriendRequestRow request && string.Equals(request.Name, name, StringComparison.OrdinalIgnoreCase));
        }
        chosen ??= Rows.FirstOrDefault(r => r is FriendRequestRow);
        foreach (var row in Rows)
        {
            row.IsDefault = ReferenceEquals(row, chosen);
        }
    }

    /// <summary>The line after this one (else the one before) takes the focus when this one goes.</summary>
    private void FocusNextTo(FriendsRow leaving)
    {
        var at = Rows.IndexOf(leaving);
        var next = Rows.Skip(at + 1).FirstOrDefault(r => r is not FriendsSection)
            ?? Rows.Take(Math.Max(0, at)).LastOrDefault(r => r is not FriendsSection);
        _focusName = next switch
        {
            NextendoFriendRow nx => nx.Name,
            FriendRow friend => friend.Name,
            FriendRequestRow request => request.Name,
            _ => null,
        };
        foreach (var row in Rows)
        {
            row.IsDefault = ReferenceEquals(row, next);
        }
    }

    // ── actions ──

    private static void Run(Func<Task> action) => RelayCommand.Async(action).Execute(null);

    /// <summary>One of the model's actions on a row's line, unless another runs (the focus goes to the next line first).</summary>
    private void Act(FriendsRow row, Func<FriendsPanelModel, FriendsLine, Task> action, bool moveFocus = true)
    {
        var model = M;
        if (model.Busy || model.Line(row.Key) is not { } line)
        {
            return;
        }
        if (moveFocus)
        {
            FocusNextTo(row);
        }
        Run(() => action(model, line));
    }

    private void Accept(FriendRequestRow row) => Act(row, (m, line) => m.AcceptAsync(line));

    private void Decline(FriendRequestRow row) => Act(row, (m, line) => m.DeclineAsync(line));

    // ── on Nextendo ──

    /// <summary>"Add" on someone met in a race: a request to their friend code.</summary>
    private void AddMet(NextendoPersonRow row)
    {
        if (row.Who.FriendCode.Length > 0)
        {
            Act(row, (m, line) => m.AddMetAsync(line));
        }
    }

    /// <summary>A on a Nextendo friend: the small menu (favourite, remove, block).</summary>
    private void OpenNextendoFriend(NextendoFriendRow row)
    {
        var modal = new ModalViewModel { Title = row.Name, Body = row.FriendCode.Length > 0 ? row.StateText + "\n" + row.FriendCode : row.StateText };
        modal.Actions.Add(new ModalAction(S[row.Favorite ? "friends.nx.unfavorite" : "friends.nx.favorite"], () =>
        {
            _shell.CloseModal(modal);
            _focusName = row.Name; // it moves in the list: the focus goes with it
            var favorite = !row.Favorite;
            Act(row, (m, line) => m.FavoriteAsync(line, favorite), moveFocus: false);
        }));
        modal.Actions.Add(new ModalAction(S["friends.remove"], () =>
        {
            _shell.CloseModal(modal);
            Run(() => LeaveAsync(row, block: false));
        }));
        modal.Actions.Add(new ModalAction(S["friends.nx.block"], () =>
        {
            _shell.CloseModal(modal);
            Run(() => LeaveAsync(row, block: true));
        }));
        modal.Bottom = new ModalAction(S["common.close"], () => _shell.CloseModal(modal));
        _shell.ShowModal(modal);
    }

    /// <summary>Remove a Nextendo friend, or block them: both after a confirmation.</summary>
    private async Task LeaveAsync(NextendoFriendRow row, bool block)
    {
        var sure = await _shell.ConfirmAsync(
            S[block ? "friends.nx.block.title" : "friends.remove.title"],
            S.Format(block ? "friends.nx.block.body" : "friends.remove.body", ("name", row.Name)),
            S[block ? "friends.nx.block" : "friends.remove.yes"]).ConfigureAwait(true);
        var model = M;
        if (sure && !model.Busy && model.Line(row.Key) is { } line)
        {
            FocusNextTo(row);
            await (block ? model.BlockAsync(line) : model.RemoveAsync(line)).ConfigureAwait(true);
        }
    }

    private void CancelRequest(FriendSentRow row) => Act(row, (m, line) => m.CancelAsync(line));

    /// <summary>A on a friend: the small menu.</summary>
    private void OpenFriend(FriendRow row)
    {
        var modal = new ModalViewModel { Title = row.Name, Body = row.StateText };
        modal.Actions.Add(new ModalAction(S["friends.remove"], () =>
        {
            _shell.CloseModal(modal);
            Run(() => RemoveAsync(row));
        }));
        modal.Bottom = new ModalAction(S["common.close"], () => _shell.CloseModal(modal));
        _shell.ShowModal(modal);
    }

    private async Task RemoveAsync(FriendRow row)
    {
        var sure = await _shell.ConfirmAsync(
            S["friends.remove.title"],
            S.Format("friends.remove.body", ("name", row.Name)),
            S["friends.remove.yes"]).ConfigureAwait(true);
        var model = M;
        if (sure && !model.Busy && model.Line(row.Key) is { } line)
        {
            FocusNextTo(row);
            await model.RemoveAsync(line).ConfigureAwait(true);
        }
    }
}
