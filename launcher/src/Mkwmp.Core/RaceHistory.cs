// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-or-later; see LICENSE.
using System.Globalization;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;
using Mkwmp.Core.Net;

namespace Mkwmp.Core;

/// <summary>
/// A player of a previous race. <paramref name="Uid"/> is the id the server gave them (it stays when they rename);
/// <paramref name="Name"/> is what their game showed when the race started ("" when it showed none).
/// </summary>
/// <param name="Local">The player of this PC.</param>
/// <param name="Names">Every name seen under this id in that online session up to the race, oldest first.</param>
public sealed record RacePlayer(string Uid, string Name, bool Local, IReadOnlyList<LobbyName> Names)
{
    /// <summary>More than one name under the same id in that online session.</summary>
    public bool Renamed => Names.Count > 1;
}

/// <summary>
/// One race the player raced online (a <c>match</c> roster of the game): when it started, on which network, and who was
/// in it. <see cref="Id"/> names it on this PC only.
/// </summary>
/// <param name="OnNextendo">On Nextendo Network (else on an MKWMP server).</param>
/// <param name="Server">"nextendo.network" / "mkw.example.net"; "" when not known.</param>
/// <param name="Key">The referee's key of the match ("" when the game gave none).</param>
/// <param name="Players">This PC's player first, then the others in the game's order.</param>
public sealed record PreviousRace(string Id, DateTimeOffset Time, bool OnNextendo, string Server, string Key, IReadOnlyList<RacePlayer> Players)
{
    /// <summary>How many players used more than one name.</summary>
    public int Renamed => Players.Count(p => p.Renamed);

    /// <summary>When it is deleted from this PC (<see cref="RaceHistory.Keep"/> after it started).</summary>
    public DateTimeOffset Expires => Time + RaceHistory.Keep;
}

/// <summary>A name a player showed across the stored races, with when it was first and last seen.</summary>
public sealed record RaceName(string Name, DateTimeOffset First, DateTimeOffset Last);

/// <summary>A stored race a player was in, and how they were named there.</summary>
public sealed record RaceSighting(PreviousRace Race, RacePlayer Player);

/// <summary>Everything kept about one id: every name across the stored races (oldest first) and those races, newest first.</summary>
public sealed record RacePlayerHistory(string Uid, bool Local, IReadOnlyList<RaceName> Names, IReadOnlyList<RaceSighting> Sightings)
{
    /// <summary>The name shown in the newest race ("" when their game showed none).</summary>
    public string Latest => Sightings.Count == 0 ? "" : Sightings[0].Player.Name;

    public bool Renamed => Names.Count > 1;
}

/// <summary>What a race did to the history: for the log (counts only).</summary>
/// <param name="Saved">A race was written (or the same match updated).</param>
/// <param name="Dropped">Stored races that went: older than 48 hours, or beyond the last 5.</param>
internal sealed record RaceOutcome(bool Saved, int Players, int Dropped, string? SaveError);

/// <summary>What the start's pruning did, for the log (counts only).</summary>
/// <param name="Kept">Races still stored.</param>
/// <param name="Dropped">Races that went (older than 48 hours, beyond the last 5, or unreadable).</param>
/// <param name="Files">Files deleted (1.5.4's <c>lobby-*.json</c> sessions, a broken <c>races.json</c>, anything else).</param>
internal sealed record RacePrune(int Kept, int Dropped, int Files);

/// <summary>
/// "Previous Races" (docs/contracts/LAUNCHER_API.md, <c>POST /local/v1/roster</c>): who was in each of the player's
/// last online races, by the id the server gave them, next to the name their game showed and every name that id
/// showed in that online session. ONLY THE LAST <see cref="MaxRaces"/> RACES, EACH FOR <see cref="Keep"/>: one file,
/// <c>races\races.json</c> beside client.toml, held to that rule when a race is written, at start and whenever it is
/// read. What 1.5.4 kept there (a file per session, 30 days) is read once, held to the same rule, and deleted.
/// <para>
/// LOCAL ONLY. Nothing of it is in a bug report, a crash record, a log line or anything sent to a server
/// (<see cref="IsPrivate"/>, <see cref="RemoveFrom"/>): the player shares it by copying a report (<see cref="RaceReport"/>).
/// Every member is safe from any thread.
/// </para>
/// </summary>
internal sealed partial class RaceHistory(string folder, TimeProvider clock)
{
    public const string FolderName = "races";
    public const string FileName = "races.json";

    /// <summary>The races kept: the newest ones.</summary>
    public const int MaxRaces = 5;

    /// <summary>Players kept per race: a roster's own cap.</summary>
    public const int MaxMembers = CurrentLobby.MaxMembers;

    /// <summary>Names kept per player of a race.</summary>
    public const int MaxNames = CurrentLobby.MaxNames;

    /// <summary>How long a race is kept after it started.</summary>
    public static readonly TimeSpan Keep = TimeSpan.FromHours(48);

    /// <summary>A race "in the future" by more than this is not one of ours (a clock set back may explain less).</summary>
    private static readonly TimeSpan Ahead = TimeSpan.FromMinutes(10);

    /// <summary>A file larger than this is not ours (the caps keep one far below).</summary>
    private const long MaxFileBytes = 4L * 1024 * 1024;

    /// <summary>A 1.5.4 session file larger than this is not one (that version's own cap).</summary>
    private const long MaxLegacyBytes = 8L * 1024 * 1024;

    private const int MaxServerBytes = 256;

    private readonly Lock _gate = new();
    private bool _saveFailed;

    [GeneratedRegex(@"^lobby-\d{4}-\d{2}-\d{2}-\d{2}-\d{2}-\d{2}(-\d{1,2})?\.json$", RegexOptions.CultureInvariant | RegexOptions.IgnoreCase)]
    private static partial Regex LegacyPattern();

    [GeneratedRegex(@"^r\d{1,19}$", RegexOptions.CultureInvariant)]
    private static partial Regex IdPattern();

    public string Folder { get; } = folder;

    private string FilePath => Path.Combine(Folder, FileName);

    // ---- what is never shared -------------------------------------------------------------

    /// <summary>A file in a <c>races</c> folder, or a file of the history wherever it lies: never copied into a report.</summary>
    public static bool IsPrivate(string path)
    {
        if (string.IsNullOrEmpty(path))
        {
            return false;
        }
        var parts = path.Split('\\', '/');
        var name = parts[^1];
        return (parts.Length >= 2 && string.Equals(parts[^2], FolderName, StringComparison.OrdinalIgnoreCase))
            || name.StartsWith(FileName, StringComparison.OrdinalIgnoreCase)
            || (name.StartsWith("lobby-", StringComparison.OrdinalIgnoreCase) && name.Contains(".json", StringComparison.OrdinalIgnoreCase));
    }

    /// <summary>Takes any trace of the history out of a report's folder before it is zipped (nothing puts it there; this makes sure). Never throws.</summary>
    public static void RemoveFrom(string bundle)
    {
        try
        {
            if (!Directory.Exists(bundle))
            {
                return;
            }
            foreach (var dir in Directory.GetDirectories(bundle, FolderName, SearchOption.AllDirectories))
            {
                Directory.Delete(dir, recursive: true);
            }
            foreach (var file in Directory.GetFiles(bundle, "*", SearchOption.AllDirectories).Where(IsPrivate))
            {
                File.Delete(file);
            }
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            // what could be removed is removed
        }
    }

    // ---- writing --------------------------------------------------------------------------

    /// <summary>
    /// A race started (a <c>match</c> roster, already applied to the current lobby): who is in <paramref name="lobby"/>
    /// now is who raced, with the names each showed in this online session. The same match said twice (its
    /// <paramref name="key"/>) is one race. Never throws: a file that cannot be written is said once
    /// (<see cref="RaceOutcome.SaveError"/>).
    /// </summary>
    public RaceOutcome Record(LobbyView lobby, string key)
    {
        ArgumentNullException.ThrowIfNull(lobby);
        lock (_gate)
        {
            if (!lobby.InLobby || lobby.Members.Count == 0)
            {
                return new RaceOutcome(false, 0, 0, null);
            }
            var now = clock.GetUtcNow();
            var (races, dropped, _) = LoadCore(now);
            var players = lobby.Members.Take(MaxMembers)
                .Select(m => new RacePlayer(m.Uid, m.Name, m.Local, [.. m.Names.Take(MaxNames)]))
                .ToList();
            key ??= "";
            var server = lobby.Server ?? "";
            var same = key.Length == 0 ? -1 : races.FindIndex(r => r.Key == key && r.OnNextendo == lobby.OnNextendo
                && string.Equals(r.Server, server, StringComparison.OrdinalIgnoreCase));
            if (same >= 0)
            {
                races[same] = races[same] with { Players = players }; // said twice: the same match
            }
            else
            {
                races.Insert(0, new PreviousRace(NewId(now, races), now, lobby.OnNextendo, server, key, players));
            }
            races = [.. races.OrderByDescending(r => r.Time).ThenByDescending(r => r.Id, StringComparer.Ordinal)];
            if (races.Count > MaxRaces)
            {
                dropped += races.Count - MaxRaces;
                races.RemoveRange(MaxRaces, races.Count - MaxRaces);
            }
            return new RaceOutcome(true, players.Count, dropped, Save(races));
        }
    }

    private static string NewId(DateTimeOffset now, List<PreviousRace> races)
    {
        var ms = Math.Max(0, now.ToUnixTimeMilliseconds());
        while (races.Any(r => r.Id == "r" + ms.ToString(CultureInfo.InvariantCulture)))
        {
            ms++;
        }
        return "r" + ms.ToString(CultureInfo.InvariantCulture);
    }

    /// <summary>The error's kind the first time a save fails (then null until one works again). No race left: no file.</summary>
    private string? Save(List<PreviousRace> races)
    {
        try
        {
            var path = FilePath;
            if (races.Count == 0)
            {
                if (File.Exists(path))
                {
                    File.Delete(path);
                }
            }
            else
            {
                Directory.CreateDirectory(Folder);
                var temporary = path + ".tmp";
                File.WriteAllBytes(temporary, Serialize(races));
                File.Move(temporary, path, overwrite: true);
            }
            _saveFailed = false;
            return null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            var first = !_saveFailed;
            _saveFailed = true;
            return first ? e.GetType().Name : null; // not the message: it names the file, and the log is shared
        }
    }

    private static string Stamp(DateTimeOffset time) => time.UtcDateTime.ToString("yyyy-MM-dd'T'HH:mm:ss.fff'Z'", CultureInfo.InvariantCulture);

    private static byte[] Serialize(List<PreviousRace> races)
    {
        using var buffer = new MemoryStream();
        using (var w = new Utf8JsonWriter(buffer, new JsonWriterOptions { Indented = true, Encoder = System.Text.Encodings.Web.JavaScriptEncoder.UnsafeRelaxedJsonEscaping }))
        {
            w.WriteStartObject();
            w.WriteNumber("v", 2);
            w.WriteStartArray("races");
            foreach (var race in races)
            {
                w.WriteStartObject();
                w.WriteString("id", race.Id);
                w.WriteString("time", Stamp(race.Time));
                w.WriteString("network", race.OnNextendo ? "nextendo" : "mkwmp");
                w.WriteString("server", race.Server);
                w.WriteString("key", race.Key);
                w.WriteStartArray("players");
                foreach (var player in race.Players)
                {
                    w.WriteStartObject();
                    w.WriteString("uid", player.Uid);
                    w.WriteString("name", player.Name);
                    w.WriteBoolean("local", player.Local);
                    w.WriteStartArray("names");
                    foreach (var name in player.Names)
                    {
                        w.WriteStartObject();
                        w.WriteString("name", name.Name);
                        w.WriteString("first", Stamp(name.First));
                        w.WriteEndObject();
                    }
                    w.WriteEndArray();
                    w.WriteEndObject();
                }
                w.WriteEndArray();
                w.WriteEndObject();
            }
            w.WriteEndArray();
            w.WriteEndObject();
        }
        return buffer.ToArray();
    }

    // ---- reading --------------------------------------------------------------------------

    /// <summary>
    /// The stored races, newest first, held to the rule now: a race that turned 48 hours old, or one beyond the last 5,
    /// is deleted from the file as it is read. <c>Dropped</c>: how many went.
    /// </summary>
    public (IReadOnlyList<PreviousRace> Races, int Dropped) Read()
    {
        lock (_gate)
        {
            var (races, dropped, rewrite) = LoadCore(clock.GetUtcNow());
            if (rewrite)
            {
                Save(races);
            }
            return (races, dropped);
        }
    }

    /// <summary>The stored races, newest first (<see cref="Read"/>).</summary>
    public IReadOnlyList<PreviousRace> Races() => Read().Races;

    /// <summary>One race by its id; null when it is gone.</summary>
    public PreviousRace? Race(string id) => Races().FirstOrDefault(r => r.Id == id);

    /// <summary>Everything kept about one id, across the stored races; null when it is in none.</summary>
    public RacePlayerHistory? Player(string uid) => PlayerIn(Races(), uid);

    internal static RacePlayerHistory? PlayerIn(IReadOnlyList<PreviousRace> races, string uid)
    {
        var sightings = new List<RaceSighting>();
        var names = new List<RaceName>();
        var local = false;
        foreach (var race in races.OrderByDescending(r => r.Time))
        {
            if (race.Players.FirstOrDefault(p => p.Uid == uid) is not { } player)
            {
                continue;
            }
            local |= player.Local;
            sightings.Add(new RaceSighting(race, player));
            foreach (var name in player.Names)
            {
                var shown = player.Name == name.Name ? race.Time : name.First;
                var at = names.FindIndex(n => n.Name == name.Name);
                if (at < 0)
                {
                    names.Add(new RaceName(name.Name, name.First, shown < name.First ? name.First : shown));
                }
                else
                {
                    var known = names[at];
                    names[at] = new RaceName(name.Name, known.First < name.First ? known.First : name.First, known.Last > shown ? known.Last : shown);
                }
            }
        }
        return sightings.Count == 0 ? null : new RacePlayerHistory(uid, local, [.. names.OrderBy(n => n.First)], sightings);
    }

    /// <summary>The ids and names of the newest race: what a minidump of the game may hold of other players.</summary>
    public IReadOnlyList<string> Identities()
    {
        var races = Races();
        return races.Count > 0
            ? [.. races[0].Players.SelectMany(p => p.Names.Select(n => n.Name).Append(p.Name).Prepend(p.Uid)).Where(s => s.Length > 0).Distinct(StringComparer.Ordinal)]
            : [];
    }

    /// <summary>
    /// The file's races held to the rule at <paramref name="now"/>: <c>Dropped</c> races went (old, beyond 5, unreadable),
    /// and <c>Rewrite</c> says the file no longer holds what it should. A file that is not ours at all is deleted here.
    /// </summary>
    private (List<PreviousRace> Races, int Dropped, bool Rewrite) LoadCore(DateTimeOffset now)
    {
        byte[] bytes;
        try
        {
            var info = new FileInfo(FilePath);
            if (!info.Exists)
            {
                return ([], 0, false);
            }
            if (info.Length > MaxFileBytes || (info.Attributes & FileAttributes.ReparsePoint) != 0)
            {
                info.Delete(); // not ours
                return ([], 1, false);
            }
            bytes = File.ReadAllBytes(info.FullName);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            return ([], 0, false);
        }
        if (Parse(bytes, now) is not { } parsed)
        {
            TryDelete(FilePath); // malformed: nothing of it can be trusted
            return ([], 1, false);
        }
        return Hold(parsed.Races, parsed.Dropped, now);
    }

    /// <summary>The rule: nothing older than <see cref="Keep"/>, nothing ahead of now, the newest <see cref="MaxRaces"/>.</summary>
    private static (List<PreviousRace> Races, int Dropped, bool Rewrite) Hold(List<PreviousRace> races, int dropped, DateTimeOffset now)
    {
        var kept = races.Where(r => now - r.Time < Keep && r.Time - now <= Ahead).ToList();
        dropped += races.Count - kept.Count;
        kept = [.. kept.OrderByDescending(r => r.Time).ThenByDescending(r => r.Id, StringComparer.Ordinal)];
        if (kept.Count > MaxRaces)
        {
            dropped += kept.Count - MaxRaces;
            kept.RemoveRange(MaxRaces, kept.Count - MaxRaces);
        }
        return (kept, dropped, dropped > 0);
    }

    private static DateTimeOffset? Time(JsonElement? e) =>
        e.Str() is { } text && DateTimeOffset.TryParse(text, CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal | DateTimeStyles.AdjustToUniversal, out var t) ? t : null;

    /// <summary>An id the server could have given: what a roster would have kept.</summary>
    private static bool ValidUid(string? uid) =>
        uid is { Length: > 0 } && !uid.Any(char.IsControl) && !string.IsNullOrWhiteSpace(uid) && Encoding.UTF8.GetByteCount(uid) <= CurrentLobby.MaxUidBytes;

    /// <summary>
    /// <c>races.json</c>'s content; null when it is not that file. Tolerant (a file may have been edited by hand) and
    /// capped as a roster is: what it holds is checked again, never trusted. <c>Dropped</c>: races left out.
    /// </summary>
    internal static (List<PreviousRace> Races, int Dropped)? Parse(ReadOnlySpan<byte> utf8, DateTimeOffset now)
    {
        try
        {
            if (utf8.StartsWith("﻿"u8))
            {
                utf8 = utf8[3..];
            }
            if (Json.Parse(utf8) is not { ValueKind: JsonValueKind.Object } root)
            {
                return null;
            }
            JsonElement? v = root;
            if (v.At("races") is not { ValueKind: JsonValueKind.Array } racesJson)
            {
                return null;
            }
            var races = new List<PreviousRace>();
            var dropped = 0;
            foreach (var r in racesJson.EnumerateArray())
            {
                JsonElement? race = r;
                var id = race.At("id").Str();
                if (id is null || !IdPattern().IsMatch(id) || races.Any(x => x.Id == id) || Time(race.At("time")) is not { } time
                    || race.At("players") is not { ValueKind: JsonValueKind.Array } playersJson)
                {
                    dropped++;
                    continue;
                }
                var players = new List<RacePlayer>();
                foreach (var p in playersJson.EnumerateArray())
                {
                    JsonElement? player = p;
                    var uid = player.At("uid").Str();
                    if (!ValidUid(uid) || players.Count >= MaxMembers || players.Any(x => x.Uid == uid))
                    {
                        continue;
                    }
                    var shown = LocalApi.Shown(player.At("name").Str() ?? "", CurrentLobby.MaxNameBytes);
                    var names = new List<LobbyName>();
                    if (player.At("names") is { ValueKind: JsonValueKind.Array } namesJson)
                    {
                        foreach (var n in namesJson.EnumerateArray())
                        {
                            JsonElement? name = n;
                            var text = LocalApi.Shown(name.At("name").Str() ?? "", CurrentLobby.MaxNameBytes);
                            if (text.Length > 0 && names.Count < MaxNames && names.All(x => x.Name != text))
                            {
                                var first = Time(name.At("first")) ?? time;
                                names.Add(new LobbyName(text, first > time ? time : first));
                            }
                        }
                    }
                    if (shown.Length > 0 && names.All(x => x.Name != shown) && names.Count < MaxNames)
                    {
                        names.Add(new LobbyName(shown, time)); // the name shown is always one of the names
                    }
                    players.Add(new RacePlayer(uid!, shown, player.At("local").Bool() ?? false, [.. names.OrderBy(x => x.First)]));
                }
                if (players.Count == 0)
                {
                    dropped++;
                    continue;
                }
                var server = LocalApi.Shown(race.At("server").Str() ?? "", MaxServerBytes);
                var key = LocalApi.Shown(race.At("key").Str() ?? "", CurrentLobby.MaxKeyBytes);
                races.Add(new PreviousRace(id, time, race.At("network").Str() == "nextendo", server, key, [.. players.OrderByDescending(x => x.Local)]));
            }
            return (races, dropped);
        }
        catch (Exception e) when (e is InvalidOperationException or JsonException or ArgumentException or FormatException)
        {
            return null; // text that is not UTF-8, or a shape no reader expects
        }
    }

    /// <summary>
    /// A session file of 1.5.4 (<c>lobby-*.json</c>, one per online session, every match in it): its matches as races,
    /// with the names each id had shown in that session by the match. Null when it is not such a file. Checked as
    /// <see cref="Parse"/> is, then held to the same rule as every race.
    /// </summary>
    internal static List<PreviousRace>? ParseLegacy(ReadOnlySpan<byte> utf8)
    {
        try
        {
            if (utf8.StartsWith("﻿"u8))
            {
                utf8 = utf8[3..];
            }
            if (Json.Parse(utf8) is not { ValueKind: JsonValueKind.Object } root)
            {
                return null;
            }
            JsonElement? v = root;
            if (Time(v.At("started")) is not { } started || v.At("players") is not { ValueKind: JsonValueKind.Array } playersJson)
            {
                return null;
            }
            // the session's players, in the file's order (-1: left out), for the matches' "p"
            var players = new List<(string Uid, bool Local, List<(string Name, DateTimeOffset First)> Names)>();
            var places = new List<int>();
            foreach (var p in playersJson.EnumerateArray())
            {
                JsonElement? player = p;
                var uid = player.At("uid").Str();
                if (!ValidUid(uid) || players.Count >= 256 || players.Any(x => x.Uid == uid))
                {
                    places.Add(-1);
                    continue;
                }
                var names = new List<(string Name, DateTimeOffset First)>();
                if (player.At("names") is { ValueKind: JsonValueKind.Array } namesJson)
                {
                    foreach (var n in namesJson.EnumerateArray())
                    {
                        JsonElement? name = n;
                        var text = LocalApi.Shown(name.At("name").Str() ?? "", CurrentLobby.MaxNameBytes);
                        if (text.Length > 0 && names.Count < MaxNames && names.All(x => x.Name != text))
                        {
                            names.Add((text, Time(name.At("first")) ?? started));
                        }
                    }
                }
                places.Add(players.Count);
                players.Add((uid!, player.At("local").Bool() ?? false, names));
            }
            var nextendo = v.At("backend").Str() == "nextendo";
            var server = LocalApi.Shown(v.At("server").Str() ?? "", MaxServerBytes);
            var races = new List<PreviousRace>();
            if (v.At("matches") is { ValueKind: JsonValueKind.Array } matchesJson)
            {
                foreach (var m in matchesJson.EnumerateArray())
                {
                    JsonElement? match = m;
                    if (races.Count >= 200 || Time(match.At("time")) is not { } time || match.At("members") is not { ValueKind: JsonValueKind.Array } membersJson)
                    {
                        continue;
                    }
                    var members = new List<RacePlayer>();
                    foreach (var x in membersJson.EnumerateArray())
                    {
                        JsonElement? member = x;
                        if (member.At("p").Long() is not { } at || at < 0 || at >= places.Count || places[(int)at] < 0 || members.Count >= MaxMembers)
                        {
                            continue;
                        }
                        var (uid, local, names) = players[places[(int)at]];
                        if (members.Any(y => y.Uid == uid))
                        {
                            continue;
                        }
                        var shown = LocalApi.Shown(member.At("name").Str() ?? "", CurrentLobby.MaxNameBytes);
                        var seen = names.Where(n => n.First <= time || n.Name == shown).Select(n => new LobbyName(n.Name, n.First > time ? time : n.First)).ToList();
                        if (shown.Length > 0 && seen.All(n => n.Name != shown))
                        {
                            seen.Add(new LobbyName(shown, time));
                        }
                        members.Add(new RacePlayer(uid, shown, local, [.. seen.OrderBy(n => n.First).Take(MaxNames)]));
                    }
                    if (members.Count > 0)
                    {
                        races.Add(new PreviousRace("", time, nextendo, server, LocalApi.Shown(match.At("key").Str() ?? "", CurrentLobby.MaxKeyBytes),
                            [.. members.OrderByDescending(x => x.Local)]));
                    }
                }
            }
            return races;
        }
        catch (Exception e) when (e is InvalidOperationException or JsonException or ArgumentException or FormatException)
        {
            return null;
        }
    }

    // ---- retention ------------------------------------------------------------------------

    /// <summary>
    /// At start: the races folder holds the last 5 races of the last 48 hours in <c>races.json</c>, and nothing else.
    /// The session files of 1.5.4 (30 days of history) are read, their races held to the same rule, and deleted; a
    /// broken <c>races.json</c>, a write that never finished, and anything else in the folder go too. A folder that is a
    /// link is only unlinked. Never throws.
    /// </summary>
    public RacePrune Prune()
    {
        lock (_gate)
        {
            var now = clock.GetUtcNow();
            var files = 0;
            var legacy = new List<PreviousRace>();
            var legacyDropped = 0;
            try
            {
                var info = new DirectoryInfo(Folder);
                if (!info.Exists)
                {
                    return new RacePrune(0, 0, 0);
                }
                if ((info.Attributes & FileAttributes.ReparsePoint) != 0)
                {
                    info.Delete(); // a link someone put there: the link goes, not what it points at
                    return new RacePrune(0, 0, 0);
                }
                foreach (var file in info.EnumerateFiles().ToList())
                {
                    if (string.Equals(file.Name, FileName, StringComparison.OrdinalIgnoreCase) && (file.Attributes & FileAttributes.ReparsePoint) == 0)
                    {
                        continue; // read below, held to the rule
                    }
                    if (LegacyPattern().IsMatch(file.Name) && (file.Attributes & FileAttributes.ReparsePoint) == 0)
                    {
                        var races = file.Length <= MaxLegacyBytes ? ParseLegacy(File.ReadAllBytes(file.FullName)) : null;
                        if (races is null)
                        {
                            legacyDropped++; // a session of 1.5.4 that cannot be read: it goes unread
                        }
                        else
                        {
                            legacy.AddRange(races);
                        }
                    }
                    file.Delete();
                    files++;
                }
                foreach (var dir in info.EnumerateDirectories().ToList())
                {
                    if ((dir.Attributes & FileAttributes.ReparsePoint) != 0)
                    {
                        dir.Delete(); // only the link
                        files++;
                        continue;
                    }
                    files += dir.EnumerateFiles("*", SearchOption.AllDirectories).Count();
                    dir.Delete(recursive: true);
                }
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or System.Security.SecurityException)
            {
                // what could go went; the next start tries again
            }
            var (stored, dropped, rewrite) = LoadCore(now);
            if (legacy.Count > 0)
            {
                // 1.5.4's races join the stored ones, and all of them are held to the rule: 48 hours, the newest 5
                foreach (var race in legacy)
                {
                    if (!stored.Any(r => r.Key.Length > 0 && r.Key == race.Key && r.OnNextendo == race.OnNextendo))
                    {
                        stored.Add(race with { Id = NewId(race.Time, stored) });
                    }
                }
                var held = Hold(stored, 0, now);
                (stored, dropped, rewrite) = (held.Races, dropped + held.Dropped, true);
            }
            if (rewrite)
            {
                Save(stored);
            }
            return new RacePrune(stored.Count, dropped + legacyDropped, files);
        }
    }

    private static void TryDelete(string path)
    {
        try
        {
            File.Delete(path);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            // the next read tries again
        }
    }

    /// <summary>"Clear History": every stored race goes. The number deleted.</summary>
    public int Clear()
    {
        lock (_gate)
        {
            var (races, _, _) = LoadCore(clock.GetUtcNow());
            TryDelete(FilePath);
            TryDelete(FilePath + ".tmp");
            return races.Count;
        }
    }
}

/// <summary>
/// The text a player copies to report someone (Previous Races › Report): the id, every name with its times, the
/// races they were in, the network, the launcher's version. Plain English (whoever reviews it reads it), times in UTC.
/// It is made only when the player asks, and goes nowhere but the clipboard.
/// </summary>
public static class RaceReport
{
    private static string At(DateTimeOffset time) => time.UtcDateTime.ToString("yyyy-MM-dd HH:mm:ss 'UTC'", CultureInfo.InvariantCulture);

    /// <summary>"Nextendo Network (nextendo.network)" / "MKWMP server mkw.example.net".</summary>
    public static string Network(PreviousRace race)
    {
        ArgumentNullException.ThrowIfNull(race);
        return race.OnNextendo
            ? race.Server.Length > 0 ? $"Nextendo Network ({race.Server})" : "Nextendo Network"
            : race.Server.Length > 0 ? $"MKWMP server {race.Server}" : "MKWMP server";
    }

    private static string Quote(string name) => name.Length == 0 ? "(no name)" : "\"" + name + "\"";

    public static string Text(RacePlayerHistory player, string launcherVersion)
    {
        ArgumentNullException.ThrowIfNull(player);
        var b = new StringBuilder();
        b.Append("MKW online player report (from the MKWMP launcher, previous races)\n");
        b.Append("Player ID: ").Append(player.Uid).Append('\n');
        b.Append("Network: ").Append(string.Join("; ", player.Sightings.Select(s => Network(s.Race)).Distinct(StringComparer.Ordinal))).Append('\n');
        b.Append("Launcher: MKWMP ").Append(launcherVersion).Append('\n');
        b.Append('\n');
        b.Append(CultureInfo.InvariantCulture, $"Names shown under this Player ID ({player.Names.Count}):\n");
        foreach (var name in player.Names)
        {
            b.Append("- ").Append(Quote(name.Name)).Append(": first seen ").Append(At(name.First)).Append(", last seen ").Append(At(name.Last)).Append('\n');
        }
        if (player.Names.Count == 0)
        {
            b.Append("- (their game showed no name)\n");
        }
        b.Append('\n');
        b.Append(CultureInfo.InvariantCulture, $"Races where this Player ID was seen ({player.Sightings.Count}):\n");
        foreach (var seen in player.Sightings)
        {
            b.Append("- ").Append(At(seen.Race.Time)).Append(", ").Append(Network(seen.Race)).Append(", as ").Append(Quote(seen.Player.Name));
            if (seen.Race.Key.Length > 0)
            {
                b.Append(" (match key ").Append(seen.Race.Key).Append(')');
            }
            b.Append('\n');
        }
        b.Append('\n');
        b.Append("The Player ID is the id the game server gave this player; the names are what their game showed.\n");
        return b.ToString();
    }

    /// <summary>The same in one short line, for a details box of <paramref name="max"/> characters: the id, then the names.</summary>
    public static string Brief(RacePlayerHistory player, int max)
    {
        ArgumentNullException.ThrowIfNull(player);
        var text = $"Player ID {player.Uid}. Names used: {string.Join(", ", player.Names.Select(n => n.Name))}";
        return text.Length <= max ? text : text[..Math.Max(0, max)];
    }
}
