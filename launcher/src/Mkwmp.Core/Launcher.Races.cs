// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-or-later; see LICENSE.
using System.Globalization;

namespace Mkwmp.Core;

/// <summary>
/// "Previous Races" (docs/contracts/LAUNCHER_API.md, <c>POST /local/v1/roster</c>): each race the game says starts (a
/// <c>match</c> roster) is kept with who was in it, from the current lobby (<see cref="CurrentLobby"/>): their id,
/// the name shown and every name that id showed in that online session. ONLY THE LAST 5 RACES, EACH FOR 48 HOURS, in
/// <c>races\races.json</c> beside client.toml (<see cref="RaceHistory"/>): held to that rule when a race is written,
/// at start, whenever it is read, and when the oldest one turns 48 hours old while the launcher runs.
/// <para>
/// LOCAL ONLY: the log gets counts, never an id or a name; no report, crash record or server gets any of it. The
/// player shares it by copying a report (<see cref="RaceReport"/>).
/// </para>
/// </summary>
public sealed partial class Launcher
{
    private readonly Lock _raceGate = new();
    private RaceHistory? _races;
    private ITimer? _raceExpiry;
    private int _raceRevision;

    private RaceHistory Races => LazyInitializer.EnsureInitialized(ref _races,
        () => new RaceHistory(Path.Combine(Path.GetDirectoryName(Path.GetFullPath(ConfigPath)) ?? ".", RaceHistory.FolderName), _clock));

    public int RaceHistoryRevision => Volatile.Read(ref _raceRevision);

    /// <summary>A match roster, already applied to the current lobby: that race is kept (the last 5, 48 hours).</summary>
    private void RecordRace(string key)
    {
        var outcome = Races.Record(_lobby.View, key);
        if (!outcome.Saved)
        {
            return;
        }
        // Counts only: this log goes into bug reports.
        if (outcome.Dropped > 0)
        {
            Note(string.Create(CultureInfo.InvariantCulture, $"previous races: {outcome.Dropped} older races deleted (the last {RaceHistory.MaxRaces} are kept, 48 hours)"));
        }
        if (outcome.SaveError is { } error)
        {
            Note($"previous races: the race could not be saved ({error})");
        }
        RacesChanged();
    }

    private void RacesChanged()
    {
        Interlocked.Increment(ref _raceRevision);
        ArmRaceExpiry();
        RaiseChanged();
    }

    /// <summary>At start: the last 5 races of the last 48 hours stay, and nothing else (1.5.4's 30 days of history included).</summary>
    private void PruneRaceHistory()
    {
        var pruned = Races.Prune();
        if (pruned.Dropped > 0 || pruned.Files > 0)
        {
            Note(string.Create(CultureInfo.InvariantCulture, $"previous races: {pruned.Dropped} old races and {pruned.Files} old files deleted, {pruned.Kept} races kept"));
        }
        ArmRaceExpiry();
    }

    /// <summary>The stored races, held to the rule now. A race that went is said in counts, and the pages read again.</summary>
    private IReadOnlyList<PreviousRace> ReadRaces()
    {
        var (races, dropped) = Races.Read();
        if (dropped > 0)
        {
            Note(string.Create(CultureInfo.InvariantCulture, $"previous races: {dropped} races deleted (48 hours old, or unreadable)"));
            Interlocked.Increment(ref _raceRevision);
            RaiseChanged();
        }
        return races;
    }

    /// <summary>The oldest stored race goes when it turns 48 hours old, the launcher running or not on that page.</summary>
    private void ArmRaceExpiry()
    {
        if (_life.IsCancellationRequested)
        {
            return;
        }
        IReadOnlyList<PreviousRace> races;
        try
        {
            races = Races.Races();
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            return;
        }
        lock (_raceGate)
        {
            _raceExpiry?.Dispose();
            _raceExpiry = null;
            if (races.Count == 0)
            {
                return;
            }
            var due = races.Min(r => r.Expires) - _clock.GetUtcNow();
            due = due < TimeSpan.FromSeconds(1) ? TimeSpan.FromSeconds(1) : due + TimeSpan.FromSeconds(1);
            _raceExpiry = _clock.CreateTimer(_ => OnRaceExpiry(), null, due, Timeout.InfiniteTimeSpan);
        }
    }

    private void OnRaceExpiry()
    {
        if (_life.IsCancellationRequested)
        {
            return;
        }
        try
        {
            ReadRaces();
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            // the next read tries again
        }
        ArmRaceExpiry();
    }

    private void StopRaceExpiry()
    {
        lock (_raceGate)
        {
            _raceExpiry?.Dispose();
            _raceExpiry = null;
        }
    }

    public Task<IReadOnlyList<PreviousRace>> PreviousRacesAsync() => Task.Run(ReadRaces);

    public Task<PreviousRace?> PreviousRaceAsync(string id) => Task.Run(() => ReadRaces().FirstOrDefault(r => r.Id == id));

    public Task<RacePlayerHistory?> RacePlayerAsync(string uid) => Task.Run(() => RaceHistory.PlayerIn(ReadRaces(), uid));

    public Task ClearRaceHistoryAsync() => Task.Run(() =>
    {
        var deleted = Races.Clear();
        Note(string.Create(CultureInfo.InvariantCulture, $"previous races: history cleared ({deleted} races)"));
        RacesChanged();
    });
}
