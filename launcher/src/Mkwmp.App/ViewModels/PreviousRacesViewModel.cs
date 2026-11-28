// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-or-later; see LICENSE.
using System.Collections.ObjectModel;
using System.Windows.Input;
using Mkwmp.Core;
using Mkwmp.Core.Overlay;

using CoreStrings = Mkwmp.Core.Strings;

namespace Mkwmp.App.ViewModels;

/// <summary>How the pages of Previous Races write a time, a network and a name.</summary>
internal static class RaceText
{
    /// <summary>"27/11/2026 21:04": the local date and time, as the language writes them.</summary>
    public static string When(Strings s, DateTimeOffset time) => time.ToLocalTime().ToString("g", s.Culture);

    /// <summary>"Nextendo Network", or "MKWMP server · mkw.example.net".</summary>
    public static string Network(Strings s, PreviousRace race) => race.OnNextendo
        ? s["nextendo.title"]
        : race.Server.Length > 0 ? s["lobby.backend.mkwmp"] + " · " + race.Server : s["lobby.backend.mkwmp"];

    /// <summary>The name, or "(no name)" for a player whose game showed none.</summary>
    public static string Name(Strings s, string name) => name.Length > 0 ? name : s["lobby.no_name"];

    public static string Count(Strings s, int n) => n.ToString(s.Culture);
}

/// <summary>A race, as its row shows it: when, the network, how many players, and how many of them changed names.</summary>
public sealed class RaceRow
{
    internal RaceRow(Strings s, PreviousRace race, Action<string> open, string? names = null)
    {
        Id = race.Id;
        Title = RaceText.When(s, race.Time);
        var counts = s.Format("races.row", ("players", RaceText.Count(s, race.Players.Count)));
        Detail = RaceText.Network(s, race) + " · " + counts + (names is { Length: > 0 } ? "\n" + names : "");
        Flag = race.Renamed > 0 ? s.Format("races.renamed", ("n", RaceText.Count(s, race.Renamed))) : "";
        OpenCommand = new RelayCommand(() => open(Id));
    }

    public string Id { get; }

    public string Title { get; }

    public string Detail { get; }

    /// <summary>"Name changes: 2"; "" when nobody changed names.</summary>
    public string Flag { get; }

    public ICommand OpenCommand { get; }

    internal bool SameAs(RaceRow other) => (Id, Title, Detail, Flag) == (other.Id, other.Title, other.Detail, other.Flag);
}

/// <summary>
/// A page of Previous Races: it reads the stored races again whenever they changed (a race, one turning 48 hours old,
/// a clear: <see cref="ILauncher.RaceHistoryRevision"/>), and each read holds them to the rule (the last 5, 48 hours).
/// </summary>
public abstract class RacesPageViewModel : PageViewModel
{
    private int _revision = -1;
    private bool _loading;

    protected RacesPageViewModel(ShellViewModel shell)
        : base(shell)
    {
    }

    public bool Loading => !Loaded;

    protected bool Loaded { get; private set; }

    public override void OnEnter() => Reload();

    public override void OnStateChanged()
    {
        Reload();
        base.OnStateChanged();
    }

    /// <summary>Reads what the page shows (on the UI thread once read).</summary>
    protected abstract Task LoadAsync();

    protected void Reload(bool force = false)
    {
        if (_loading || (!force && _revision == Launcher.RaceHistoryRevision))
        {
            return;
        }
        _loading = true;
        RelayCommand.Async(async () =>
        {
            try
            {
                var revision = Launcher.RaceHistoryRevision;
                await LoadAsync().ConfigureAwait(true);
                _revision = revision;
            }
            finally
            {
                (_loading, Loaded) = (false, true);
                RaiseAll();
                CommandManager.InvalidateRequerySuggested();
            }
            if (_revision != Launcher.RaceHistoryRevision)
            {
                Reload(); // a race came while the file was read
            }
        }).Execute(null);
    }

    /// <summary>In place: a row that did not change keeps its instance (and the focus on it).</summary>
    protected static void Replace<T>(ObservableCollection<T> rows, List<T> wanted, Func<T, T, bool>? same = null)
    {
        same ??= EqualityComparer<T>.Default.Equals;
        for (var i = 0; i < wanted.Count; i++)
        {
            if (i >= rows.Count)
            {
                rows.Add(wanted[i]);
            }
            else if (!same(rows[i], wanted[i]))
            {
                rows[i] = wanted[i];
            }
        }
        while (rows.Count > wanted.Count)
        {
            rows.RemoveAt(rows.Count - 1);
        }
    }
}

/// <summary>
/// Previous Races (the friends panel, Settings › Profile, beside Current Lobby): the player's last online races,
/// newest first: only the last 5, each kept 48 hours on this PC. Each leads to its players
/// (<see cref="RaceViewModel"/>), and a player to every name they used under the same Player ID
/// (<see cref="RacePlayerViewModel"/>), which is what tells a player who renames. The history is local
/// (docs/contracts/LAUNCHER_API.md, "The current lobby"): never sent, and "Clear History" deletes it.
/// (View: Views/Settings/PreviousRacesPage.xaml.)
/// </summary>
public sealed class PreviousRacesViewModel : RacesPageViewModel
{
    public PreviousRacesViewModel(ShellViewModel shell)
        : base(shell)
    {
        ClearCommand = RelayCommand.Async(ClearAsync, () => Rows.Count > 0);
    }

    /// <summary>Opens the page from anywhere (the friends panel closes); once, when it is already the page.</summary>
    public static void Show(ShellViewModel shell)
    {
        ArgumentNullException.ThrowIfNull(shell);
        shell.IsFriendsOpen = false;
        if (shell.Page is not PreviousRacesViewModel)
        {
            shell.Navigate(new PreviousRacesViewModel(shell));
        }
    }

    public ObservableCollection<RaceRow> Rows { get; } = [];

    public bool IsEmpty => Loaded && Rows.Count == 0;

    public bool HasRows => Rows.Count > 0;

    public ICommand ClearCommand { get; }

    /// <summary>The language changed: the same page again.</summary>
    public override PageViewModel? Recreate() => new PreviousRacesViewModel(Shell);

    protected override async Task LoadAsync()
    {
        var races = await Launcher.PreviousRacesAsync().ConfigureAwait(true);
        Replace(Rows, [.. races.Select(r => new RaceRow(S, r, Open))], (a, b) => a.SameAs(b));
    }

    private void Open(string id) => Shell.Navigate(new RaceViewModel(Shell, id));

    private async Task ClearAsync()
    {
        if (!await Shell.ConfirmAsync(S["races.clear.title"], S["races.clear.body"], S["races.clear"]).ConfigureAwait(true))
        {
            return;
        }
        await Launcher.ClearRaceHistoryAsync().ConfigureAwait(true);
        Shell.ShowToast(S["races.cleared"], "", ToastKind.Success, always: true);
        Reload(force: true);
    }
}

/// <summary>A player of a race, as their row shows them: the name shown, "You" for this PC's player, and "Used 3 names" with the names when the same Player ID showed more than one.</summary>
public sealed class RacePlayerRow
{
    internal RacePlayerRow(Strings s, RacePlayer player, Action<string> open)
    {
        Uid = player.Uid;
        Name = RaceText.Name(s, player.Name);
        IsYou = player.Local;
        Renamed = player.Renamed;
        Warning = player.Renamed ? s.Format("lobby.used_names", ("n", RaceText.Count(s, player.Names.Count))) : "";
        Names = player.Renamed ? string.Join(" · ", player.Names.Select(n => n.Name)) : "";
        OpenCommand = new RelayCommand(() => open(Uid));
    }

    public string Uid { get; }

    public string Name { get; }

    public bool IsYou { get; }

    public bool Renamed { get; }

    /// <summary>"Used 3 names"; "" for a player with one name.</summary>
    public string Warning { get; }

    /// <summary>Those names, oldest first; "" for a player with one name.</summary>
    public string Names { get; }

    public ICommand OpenCommand { get; }

    internal bool SameAs(RacePlayerRow other) => (Uid, Name, IsYou, Warning, Names) == (other.Uid, other.Name, other.IsYou, other.Warning, other.Names);
}

/// <summary>
/// One race of Previous Races: when it started, on which network, and everyone in it. The players who used more than
/// one name in that online session come first, flagged; this PC's player comes last, marked "You". A on a player opens
/// them (<see cref="RacePlayerViewModel"/>). The page says so once the race is no longer kept (48 hours, or one of the
/// last 5 no more). (View: Views/Settings/RacePage.xaml.)
/// </summary>
public sealed class RaceViewModel : RacesPageViewModel
{
    private readonly string _id;
    private PreviousRace? _race;

    public RaceViewModel(ShellViewModel shell, string id)
        : base(shell) => _id = id ?? throw new ArgumentNullException(nameof(id));

    public ObservableCollection<RacePlayerRow> Rows { get; } = [];

    /// <summary>The race is no longer stored (cleared, older than 48 hours, or beyond the last 5).</summary>
    public bool Gone => Loaded && _race is null;

    public bool Found => _race is not null;

    /// <summary>"27/11/2026 21:04".</summary>
    public string Title => _race is { } r ? RaceText.When(S, r.Time) : S["races.title"];

    /// <summary>"Nextendo Network".</summary>
    public string Network => _race is { } r ? RaceText.Network(S, r) : "";

    public string PlayersHeader => S.Format("lobby.players", ("n", RaceText.Count(S, _race?.Players.Count ?? 0)));

    public string YouLabel => S["lobby.you"];

    public override PageViewModel? Recreate() => new RaceViewModel(Shell, _id);

    protected override async Task LoadAsync()
    {
        _race = await Launcher.PreviousRaceAsync(_id).ConfigureAwait(true);
        var wanted = (_race?.Players ?? [])
            .OrderBy(p => p.Local)
            .ThenByDescending(p => p.Renamed)
            .ThenBy(p => p.Name, StringComparer.Create(S.Culture, ignoreCase: true))
            .Select(p => new RacePlayerRow(S, p, Open))
            .ToList();
        Replace(Rows, wanted, (a, b) => a.SameAs(b));
    }

    private void Open(string uid) => Shell.Navigate(new RacePlayerViewModel(Shell, uid));
}

/// <summary>A name a player used: the name, and "First seen … · Last seen …".</summary>
public sealed record RaceNameRow(string Name, string Seen);

/// <summary>
/// One player of Previous Races, by their Player ID (the id the server gave them: it stays when they rename): every
/// name shown under it with when it was first and last seen, across the stored races, and those races. "Copy Report"
/// puts a plain-text report on the clipboard (<see cref="RaceReport"/>) and says who to send it to: Nextendo staff on
/// Nextendo Network, the server's host on an MKWMP server, where Report Abuse can also be opened with the name and the
/// Player ID filled in. Nothing is ever sent by the launcher itself. (View: Views/Settings/RacePlayerPage.xaml.)
/// </summary>
public sealed class RacePlayerViewModel : RacesPageViewModel
{
    private readonly string _uid;
    private RacePlayerHistory? _player;

    public RacePlayerViewModel(ShellViewModel shell, string uid)
        : base(shell)
    {
        _uid = uid ?? throw new ArgumentNullException(nameof(uid));
        CopyReportCommand = new RelayCommand(CopyReport, () => ShowReport);
        CopyIdCommand = new RelayCommand(CopyId, () => Found);
        HostReportCommand = new RelayCommand(HostReport, () => ShowHostReport);
    }

    public ObservableCollection<RaceNameRow> Names { get; } = [];

    public ObservableCollection<RaceRow> Races { get; } = [];

    /// <summary>No stored race holds this id any more.</summary>
    public bool Gone => Loaded && _player is null;

    public bool Found => _player is not null;

    /// <summary>The name shown in their newest race.</summary>
    public string Title => _player is { } p ? RaceText.Name(S, p.Latest) : S["races.title"];

    public bool IsYou => _player?.Local ?? false;

    public string YouLabel => S["lobby.you"];

    /// <summary>The Player ID: the id the server gave this player.</summary>
    public string Uid => _uid;

    /// <summary>"This player used 3 different names with the same Player ID."; "" for one name.</summary>
    public string Warning => _player is { Renamed: true } p ? S.Format("lobby.player.warn", ("n", RaceText.Count(S, p.Names.Count))) : "";

    public string NamesHeader => S.Format("lobby.player.names", ("n", RaceText.Count(S, _player?.Names.Count ?? 0)));

    public string RacesHeader => S.Format("races.session.races", ("n", RaceText.Count(S, _player?.Sightings.Count ?? 0)));

    /// <summary>The race they were met in last: who a report goes to.</summary>
    private RaceSighting? Last => _player is { Sightings.Count: > 0 } p ? p.Sightings[0] : null;

    private bool OnNextendo => Last?.Race.OnNextendo ?? false;

    /// <summary>Nobody reports themselves.</summary>
    public bool ShowReport => Found && !IsYou;

    public string ReportCaption => S[OnNextendo ? "lobby.report.caption.nextendo" : "lobby.report.caption.mkwmp"];

    /// <summary>Report Abuse of the MKWMP server in use, filled in (<see cref="LobbyRules.CanReportToHost(ILauncher, PreviousRace, RacePlayer)"/>).</summary>
    public bool ShowHostReport => ShowReport && Last is { } last && LobbyRules.CanReportToHost(Launcher, last.Race, last.Player);

    /// <summary>Copy Report is the page's first action where Report Abuse is not offered (Nextendo Network).</summary>
    public bool CopyIsDefault => !ShowHostReport;

    public ICommand CopyReportCommand { get; }

    public ICommand CopyIdCommand { get; }

    public ICommand HostReportCommand { get; }

    public override PageViewModel? Recreate() => new RacePlayerViewModel(Shell, _uid);

    protected override async Task LoadAsync()
    {
        _player = await Launcher.RacePlayerAsync(_uid).ConfigureAwait(true);
        var names = (_player?.Names ?? []).Select(n => new RaceNameRow(RaceText.Name(S, n.Name),
            S.Format("races.player.seen", ("first", RaceText.When(S, n.First)), ("last", RaceText.When(S, n.Last))))).ToList();
        Replace(Names, names);
        var races = (_player?.Sightings ?? []).Select(seen => new RaceRow(S, seen.Race, OpenRace, RaceText.Name(S, seen.Player.Name))).ToList();
        Replace(Races, races, (a, b) => a.SameAs(b));
    }

    private void OpenRace(string id) => Shell.Navigate(new RaceViewModel(Shell, id));

    private void CopyId() => Shell.ShowToast(S[ShellViewModel.CopyText(_uid) ? "lobby.player.id_copied" : "lobby.copy_failed"]);

    /// <summary>The report goes to the clipboard and nowhere else: the toast says who to send it to.</summary>
    private void CopyReport()
    {
        if (_player is not { Local: false } player)
        {
            return;
        }
        if (!ShellViewModel.CopyText(RaceReport.Text(player, Launcher.Version)))
        {
            Shell.ShowToast(S["lobby.copy_failed"], "", ToastKind.Error);
            return;
        }
        Shell.ShowToast(S["lobby.report.copied"], OnNextendo
            ? S["lobby.report.copied.nextendo"]
            : S.Format("lobby.report.copied.mkwmp", ("server", Last is { Race.Server.Length: > 0 } last ? last.Race.Server : S["lobby.backend.mkwmp"])),
            ToastKind.Success);
    }

    /// <summary>Report Abuse with the name and the Player ID filled in: the player reads it, chooses the reason, and sends it (or not).</summary>
    private void HostReport()
    {
        if (_player is { } player && ShowHostReport)
        {
            Shell.Navigate(new ReportViewModel(Shell, player.Latest, RaceReport.Brief(player, CoreStrings.ReportDetailsMax)));
        }
    }
}
