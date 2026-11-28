// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-or-later; see LICENSE.
using System.Globalization;
using System.IO.Compression;
using System.Text;
using Mkwmp.Core.Diagnostics;
using Mkwmp.Core.Net;
using Mkwmp.Core.Targets.MkwRecomp;

namespace Mkwmp.Core.Tests;

/// <summary>
/// Previous Races (docs/contracts/LAUNCHER_API.md, "The current lobby"): a race per match, who was in it with every name
/// their id showed in that online session; only the last 5 races, each for 48 hours (held on write, at start, on read);
/// what 1.5.4 kept held to the same rule; a file that is not ours; the report a player copies; and that none of it
/// reaches a bug report or the log.
/// </summary>
public sealed class RaceHistoryTests
{
    private const string Ana = "0a1b2c3d-1111-5222-8333-444455556666";
    private const string Cheat = "9f8e7d6c-aaaa-5bbb-8ccc-ddddeeeeffff";
    private const string Rin = "77777777-2222-5333-8444-555566667777";

    private static readonly UTF8Encoding Utf8 = new(false);

    private sealed record Store(RaceHistory History, CurrentLobby Lobby, ManualClock Clock, string Folder)
    {
        /// <summary>A roster that is not a match: the lobby only.</summary>
        public void Change(bool nextendo = true, string server = "nextendo.network", params (string Uid, string Name)[] members) =>
            Lobby.Apply(new Roster(Roster.Change, "", [.. members.Select((m, i) => new RosterMember(m.Uid, m.Name, i == 0))], 0), nextendo, server);

        /// <summary>A match, as the launcher takes it: the lobby first, then the race.</summary>
        public RaceOutcome Match(string key, bool nextendo = true, string server = "nextendo.network", params (string Uid, string Name)[] members)
        {
            Lobby.Apply(new Roster(Roster.Match, key, [.. members.Select((m, i) => new RosterMember(m.Uid, m.Name, i == 0))], 0), nextendo, server);
            return History.Record(Lobby.View, key);
        }
    }

    private static Store NewStore()
    {
        var clock = new ManualClock();
        var folder = Path.Combine(Rig.NewFolder("races"), RaceHistory.FolderName);
        return new Store(new RaceHistory(folder, clock), new CurrentLobby(clock), clock, folder);
    }

    private static string Stamp(DateTimeOffset t) => t.UtcDateTime.ToString("o", CultureInfo.InvariantCulture);

    private static string Log(Launcher launcher)
    {
        using var file = new FileStream(launcher.Log.Path!, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
        using var reader = new StreamReader(file);
        return reader.ReadToEnd();
    }

    // ---- a race per match -----------------------------------------------------------------

    [Fact]
    public void A_match_is_a_race_with_every_name_its_players_showed_in_that_session()
    {
        var s = NewStore();
        var t0 = s.Clock.GetUtcNow();
        Assert.False(s.History.Record(LobbyView.Empty, "k").Saved); // out of a lobby: nothing
        s.Change(members: [(Ana, "Ana"), (Cheat, "Turbo")]);
        Assert.False(Directory.Exists(s.Folder)); // a lobby is no race

        s.Clock.Advance(TimeSpan.FromMinutes(3));
        var first = s.Match("7_1_0_12_ab", members: [(Ana, "Ana"), (Cheat, "Turbo"), (Rin, "Rin")]);
        Assert.Equal((true, 3, 0, (string?)null), (first.Saved, first.Players, first.Dropped, first.SaveError));
        s.Clock.Advance(TimeSpan.FromMinutes(5));
        s.Change(members: [(Ana, "Ana"), (Cheat, "xX_Drift_Xx"), (Rin, "Rin")]);
        s.Clock.Advance(TimeSpan.FromMinutes(1));
        s.Match("7_2_0_12_ab", members: [(Ana, "Ana"), (Cheat, "xX_Drift_Xx"), (Rin, "Rin")]);
        s.Match("7_2_0_12_ab", members: [(Ana, "Ana"), (Cheat, "xX_Drift_Xx")]); // said twice: still one race
        Assert.Equal([RaceHistory.FileName], Directory.GetFiles(s.Folder).Select(Path.GetFileName)); // one file, no temporary

        var races = s.History.Races();
        Assert.Equal(["7_2_0_12_ab", "7_1_0_12_ab"], races.Select(r => r.Key)); // newest first
        Assert.Equal([t0.AddMinutes(9), t0.AddMinutes(3)], races.Select(r => r.Time));
        Assert.All(races, r => Assert.Equal((true, "nextendo.network"), (r.OnNextendo, r.Server)));
        Assert.Equal(t0.AddMinutes(9).AddHours(48), races[0].Expires);

        // this PC's player first; the same id, two names in that session: flagged, with when each was first seen
        var newest = races[0];
        Assert.Equal([(Ana, "Ana", true), (Cheat, "xX_Drift_Xx", false)], newest.Players.Select(p => (p.Uid, p.Name, p.Local)));
        Assert.Equal([new LobbyName("Turbo", t0), new LobbyName("xX_Drift_Xx", t0.AddMinutes(8))], newest.Players[1].Names);
        Assert.Equal(1, newest.Renamed);
        Assert.Equal([new LobbyName("Turbo", t0)], races[1].Players[1].Names); // the race before: one name so far
        Assert.Equal(0, races[1].Renamed);
        Assert.Equal(newest.Id, s.History.Race(newest.Id)?.Id);
        Assert.Null(s.History.Race("r1"));

        // a player across the stored races: every name, first and last seen, the races newest first
        var cheat = s.History.Player(Cheat)!;
        Assert.Equal((false, true, "xX_Drift_Xx", 2), (cheat.Local, cheat.Renamed, cheat.Latest, cheat.Sightings.Count));
        Assert.Equal([new RaceName("Turbo", t0, t0.AddMinutes(3)), new RaceName("xX_Drift_Xx", t0.AddMinutes(8), t0.AddMinutes(9))], cheat.Names);
        Assert.True(s.History.Player(Ana)!.Local);
        Assert.Single(s.History.Player(Rin)!.Sightings); // not in the race they left
        Assert.Null(s.History.Player("nobody"));
        Assert.Equal(new[] { Ana, "Ana", Cheat, "Turbo", "xX_Drift_Xx" }.Order(), s.History.Identities().Order());
    }

    [Fact]
    public void Only_the_last_5_races_are_kept()
    {
        var s = NewStore();
        var dropped = new List<int>();
        for (var i = 0; i < 7; i++)
        {
            s.Clock.Advance(TimeSpan.FromMinutes(1));
            dropped.Add(s.Match($"k{i}", members: [(Ana, "Ana"), (Cheat, "Turbo")]).Dropped);
        }
        Assert.Equal([0, 0, 0, 0, 0, 1, 1], dropped);
        Assert.Equal(["k6", "k5", "k4", "k3", "k2"], s.History.Races().Select(r => r.Key));
        Assert.Equal(5, s.History.Read().Races.Count);

        // a match without a key is a race of its own every time; an MKWMP server is another network
        s.Clock.Advance(TimeSpan.FromMinutes(1));
        s.Match("", false, "mkw.example.net", (Ana, "Ana"));
        s.Match("", false, "mkw.example.net", (Ana, "Ana"));
        var races = s.History.Races();
        Assert.Equal(["", "", "k6", "k5", "k4"], races.Select(r => r.Key));
        Assert.Equal((false, "mkw.example.net"), (races[0].OnNextendo, races[0].Server));
        Assert.NotEqual(races[0].Id, races[1].Id); // the same millisecond: two ids
    }

    [Fact]
    public void A_race_goes_when_it_turns_48_hours_old()
    {
        var s = NewStore();
        s.Match("a", members: [(Ana, "Ana"), (Cheat, "Turbo")]);
        s.Clock.Advance(TimeSpan.FromHours(1));
        s.Match("b", members: [(Ana, "Ana"), (Cheat, "Turbo")]);
        var path = Path.Combine(s.Folder, RaceHistory.FileName);

        s.Clock.Advance(TimeSpan.FromHours(47) - TimeSpan.FromSeconds(1));
        Assert.Equal((2, 0), s.History.Read() is var r ? (r.Races.Count, r.Dropped) : default);
        s.Clock.Advance(TimeSpan.FromSeconds(2)); // "a" is 48 hours old: gone, from the file too
        var (left, gone) = s.History.Read();
        Assert.Equal(("b", 1), (Assert.Single(left).Key, gone));
        Assert.DoesNotContain("\"a\"", File.ReadAllText(path), StringComparison.Ordinal);
        Assert.Equal(0, s.History.Read().Dropped); // said once

        s.Clock.Advance(TimeSpan.FromHours(1));
        Assert.Empty(s.History.Races());
        Assert.False(File.Exists(path)); // no race left: no file
        Assert.Null(s.History.Player(Cheat));
        Assert.Empty(s.History.Identities());
    }

    // ---- what is read back ----------------------------------------------------------------

    [Theory]
    [InlineData("")]
    [InlineData("not json")]
    [InlineData("[1,2,3]")]
    [InlineData("""{"v":2}""")]
    [InlineData("""{"v":2,"races":"many"}""")]
    [InlineData("""{ "races": [ {"id":"r1" """)]
    public void A_races_file_that_is_not_one_is_deleted(string content)
    {
        var s = NewStore();
        Directory.CreateDirectory(s.Folder);
        var path = Path.Combine(s.Folder, RaceHistory.FileName);
        File.WriteAllText(path, content);
        Assert.Empty(s.History.Races());
        Assert.False(File.Exists(path));

        // bytes that are not UTF-8 too; and writing goes on
        File.WriteAllBytes(path, [0x7b, 0x22, 0xff, 0xfe, 0x22, 0x3a, 0x31, 0x7d]);
        Assert.Empty(s.History.Races());
        Assert.False(File.Exists(path));
        Assert.True(s.Match("k", members: [(Ana, "Ana")]).Saved);
        Assert.Single(s.History.Races());
    }

    [Fact]
    public void What_is_wrong_in_the_file_is_left_out_and_the_rest_is_checked_again()
    {
        var s = NewStore();
        var now = s.Clock.GetUtcNow();
        Directory.CreateDirectory(s.Folder);
        var path = Path.Combine(s.Folder, RaceHistory.FileName);
        // a file someone edited: a good race with odd players, and races that are not ones (or no longer)
        File.WriteAllText(path, $$"""
            {"v":2,"races":[
              {"id":"r100","time":"{{Stamp(now.AddHours(-1))}}","network":"nextendo","server":"nextendo.network","key":"k",
               "players":[{"uid":"u2","name":"Bo"},
                          {"uid":"u1","name":"A\u202E","local":true,"names":[{"name":"A"},{"name":7},{"name":"B","first":"x"},{"name":"A"}]},
                          {"uid":"u1","name":"dup"},{"uid":5},{"uid":"a\u0000b","name":"control"},{"name":"no uid"},"text"]},
              {"id":"../client","time":"{{Stamp(now)}}","players":[{"uid":"u1"}]},
              {"id":"r101","players":[{"uid":"u1"}]},
              {"id":"r102","time":"{{Stamp(now)}}","players":[]},
              {"id":"r100","time":"{{Stamp(now)}}","players":[{"uid":"u9"}]},
              {"id":"r103","time":"{{Stamp(now.AddDays(-3))}}","players":[{"uid":"u1"}]},
              {"id":"r104","time":"{{Stamp(now.AddHours(2))}}","players":[{"uid":"u1"}]},
              7]}
            """);
        var (races, dropped) = s.History.Read();
        var race = Assert.Single(races);
        Assert.Equal(7, dropped);
        Assert.Equal(("r100", true, "nextendo.network", "k"), (race.Id, race.OnNextendo, race.Server, race.Key));
        // this PC's player first; a name loses what cannot be shown; the name shown is always one of the names
        Assert.Equal([("u1", "A", true), ("u2", "Bo", false)], race.Players.Select(p => (p.Uid, p.Name, p.Local)));
        Assert.Equal(["A", "B"], race.Players[0].Names.Select(n => n.Name));
        Assert.Equal([new LobbyName("Bo", race.Time)], race.Players[1].Names);
        // the file now holds what was kept, and only that
        Assert.Equal(["r100"], s.History.Read().Races.Select(r => r.Id));
        Assert.Equal(0, s.History.Read().Dropped);
        Assert.DoesNotContain("r104", File.ReadAllText(path), StringComparison.Ordinal);
    }

    [Fact]
    public void A_file_that_cannot_be_written_is_said_once_without_its_path()
    {
        var clock = new ManualClock();
        var blocked = Path.Combine(Rig.NewFolder("races-blocked"), "races");
        File.WriteAllText(blocked, "a file where the folder should be");
        var s = new Store(new RaceHistory(blocked, clock), new CurrentLobby(clock), clock, blocked);
        var first = s.Match("a", members: [(Ana, "Ana")]);
        Assert.NotNull(first.SaveError);
        Assert.DoesNotContain("races", first.SaveError, StringComparison.OrdinalIgnoreCase);
        Assert.Null(s.Match("b", members: [(Ana, "Ana")]).SaveError);
        Assert.Empty(s.History.Races());
    }

    // ---- at start: the same rule, for what 1.5.4 kept too ---------------------------------

    /// <summary>A session file as 1.5.4 wrote it: the players with their names, then the matches.</summary>
    private static string LegacySession(DateTimeOffset started, IEnumerable<(DateTimeOffset Time, string Key, string CheatName)> matches, DateTimeOffset renamedAt) => $$"""
        {"v":1,"started":"{{Stamp(started)}}","ended":"{{Stamp(started.AddMinutes(40))}}","backend":"nextendo","server":"nextendo.network",
         "players":[{"uid":"{{Ana}}","local":true,"names":[{"name":"Ana","first":"{{Stamp(started)}}","last":"{{Stamp(started)}}"}]},
                    {"uid":"{{Cheat}}","local":false,"names":[{"name":"Turbo","first":"{{Stamp(started)}}","last":"{{Stamp(started)}}"},
                                                             {"name":"xX_Drift_Xx","first":"{{Stamp(renamedAt)}}","last":"{{Stamp(renamedAt)}}"}]}],
         "matches":[{{string.Join(",", matches.Select(m => $$"""{"time":"{{Stamp(m.Time)}}","key":"{{m.Key}}","members":[{"p":0,"name":"Ana"},{"p":1,"name":"{{m.CheatName}}"}]}"""))}}]}
        """;

    [Fact]
    public void At_start_only_the_last_5_races_of_48_hours_stay_and_1_5_4_s_files_go()
    {
        var s = NewStore();
        var now = s.Clock.GetUtcNow();
        Directory.CreateDirectory(Path.Combine(s.Folder, "sub"));
        // 1.5.4: a session ten days ago; one an hour ago with six matches, the id renamed in between; a broken one
        var old = now.AddDays(-10);
        File.WriteAllText(Path.Combine(s.Folder, "lobby-2026-11-17-12-00-00.json"), LegacySession(old, [(old.AddMinutes(2), "old", "Turbo")], old.AddMinutes(5)));
        var hour = now.AddHours(-1);
        var times = Enumerable.Range(0, 6).Select(i => hour.AddMinutes(i * 5)).ToList(); // -60 … -35 minutes
        File.WriteAllText(Path.Combine(s.Folder, "lobby-2026-11-27-11-00-00.json"),
            LegacySession(hour.AddMinutes(-1), times.Select((t, i) => (t, $"m{i}", i < 2 ? "Turbo" : "xX_Drift_Xx")), hour.AddMinutes(8)));
        File.WriteAllText(Path.Combine(s.Folder, "lobby-2026-11-26-10-00-00.json"), "{ \"started\": \"2026-11-26T10:00");
        File.WriteAllText(Path.Combine(s.Folder, "lobby-2026-11-26-10-00-01.json.tmp"), "half");
        File.WriteAllText(Path.Combine(s.Folder, "notes.txt"), "not a race");
        File.WriteAllText(Path.Combine(s.Folder, "sub", "anything.txt"), "x");

        var pruned = s.History.Prune();
        // kept: the newest 5 of the last 48 hours; gone: the ten-day-old race, the sixth newest, the unreadable file
        Assert.Equal(new RacePrune(5, 3, 6), pruned);
        Assert.Equal([RaceHistory.FileName], Directory.GetFileSystemEntries(s.Folder).Select(Path.GetFileName));
        var races = s.History.Races();
        Assert.Equal(["m5", "m4", "m3", "m2", "m1"], races.Select(r => r.Key));
        Assert.All(races, r => Assert.True(r.OnNextendo));
        // the names that id had shown by each race: none of the later name before it was first seen
        Assert.Equal(("xX_Drift_Xx", true), (races[0].Players[1].Name, races[0].Players[1].Renamed));
        Assert.Equal([new LobbyName("Turbo", hour.AddMinutes(-1))], races[^1].Players[1].Names);
        Assert.Equal((Ana, true), (races[0].Players[0].Uid, races[0].Players[0].Local));

        // the next start: nothing to do
        Assert.Equal(new RacePrune(5, 0, 0), new RaceHistory(s.Folder, s.Clock).Prune());
        // two days later: none left, and no file
        s.Clock.Advance(TimeSpan.FromHours(48));
        Assert.Equal(new RacePrune(0, 5, 0), s.History.Prune());
        Assert.Empty(Directory.GetFileSystemEntries(s.Folder));
        Assert.Equal(new RacePrune(0, 0, 0), new RaceHistory(Path.Combine(s.Folder, "none"), s.Clock).Prune());
    }

    [Fact]
    public async Task The_launcher_prunes_at_start_and_logs_counts_only()
    {
        var now = DateTimeOffset.UtcNow;
        await using var rig = new Rig(new FakeSeatServer(), prepare: path =>
        {
            var folder = Path.Combine(Path.GetDirectoryName(path)!, RaceHistory.FolderName);
            Directory.CreateDirectory(folder);
            var old = now.AddDays(-20);
            File.WriteAllText(Path.Combine(folder, "lobby-2026-11-08-12-00-00.json"), LegacySession(old, [(old.AddMinutes(1), "old", "Turbo")], old.AddMinutes(2)));
            var recent = now.AddHours(-2);
            File.WriteAllText(Path.Combine(folder, "lobby-2026-11-28-10-00-00.json"), LegacySession(recent, [(recent.AddMinutes(1), "new", "xX_Drift_Xx")], recent));
            File.WriteAllText(Path.Combine(folder, "notes.txt"), "x");
        });
        var folder = Path.Combine(rig.Root, RaceHistory.FolderName);
        await rig.Launcher.StartAsync(CancellationToken.None);
        Assert.Equal([RaceHistory.FileName], Directory.GetFileSystemEntries(folder).Select(Path.GetFileName));
        var race = Assert.Single(await rig.Launcher.PreviousRacesAsync());
        Assert.Equal("new", race.Key);
        Assert.True(File.Exists(rig.ConfigPath)); // nothing else beside client.toml went
        var log = Log(rig.Launcher);
        Assert.Contains("previous races: 1 old races and 3 old files deleted, 1 races kept", log, StringComparison.Ordinal);
        Assert.DoesNotContain(Cheat, log, StringComparison.Ordinal);
        Assert.DoesNotContain("Turbo", log, StringComparison.Ordinal);
        Assert.DoesNotContain("lobby-", log, StringComparison.Ordinal);
    }

    [Fact]
    public async Task The_route_keeps_a_race_per_match_beside_client_toml()
    {
        await using var rig = new Rig(new FakeSeatServer());
        using var api = new LocalApi(rig.Launcher, TimeProvider.System);
        var bearer = "Bearer " + rig.Launcher.Token;
        Task<LocalResponse> Post(string body) => api.HandleAsync("POST", "/local/v1/roster", bearer, Utf8.GetBytes(body), CancellationToken.None);
        var changes = 0;
        rig.Launcher.Changed += (_, _) => Interlocked.Increment(ref changes);

        Assert.Equal(204, (await Post($$"""{"event":"change","members":[{"uid":"{{Ana}}","name":"Ana","local":true},{"uid":"{{Cheat}}","name":"Turbo"}]}""")).Status);
        Assert.Empty(await rig.Launcher.PreviousRacesAsync()); // a lobby is no race
        Assert.False(Directory.Exists(Path.Combine(rig.Root, RaceHistory.FolderName)));
        Assert.Equal(0, rig.Launcher.RaceHistoryRevision);

        Assert.Equal(204, (await Post($$"""{"event":"match","match":"7_1_0_12_ab","members":[{"uid":"{{Ana}}","name":"Ana","local":true},{"uid":"{{Cheat}}","name":"xX_Drift_Xx"}]}""")).Status);
        var race = Assert.Single(await rig.Launcher.PreviousRacesAsync());
        // the rig plays on an MKWMP server: the race says which
        Assert.Equal((false, new Uri(FakeSeatServer.Url).Authority, "7_1_0_12_ab"), (race.OnNextendo, race.Server, race.Key));
        Assert.Equal(["Turbo", "xX_Drift_Xx"], race.Players[1].Names.Select(n => n.Name));
        Assert.True(File.Exists(Path.Combine(rig.Root, RaceHistory.FolderName, RaceHistory.FileName))); // races\ beside client.toml
        Assert.Equal(1, rig.Launcher.RaceHistoryRevision);
        Assert.True(changes >= 1);
        Assert.Equal(race.Id, (await rig.Launcher.PreviousRaceAsync(race.Id))?.Id);
        Assert.Equal(Cheat, (await rig.Launcher.RacePlayerAsync(Cheat))!.Uid);
    }

    // ---- the report -----------------------------------------------------------------------

    [Fact]
    public void The_report_names_the_id_every_name_the_races_and_the_launcher()
    {
        var s = NewStore();
        s.Change(members: [(Ana, "Ana"), (Cheat, "Turbo")]);
        s.Match("7_1_0_12_ab", members: [(Ana, "Ana"), (Cheat, "Turbo")]);
        s.Clock.Advance(TimeSpan.FromMinutes(5));
        s.Match("7_2_0_12_ab", members: [(Ana, "Ana"), (Cheat, "xX_Drift_Xx")]);
        s.Lobby.End();
        s.Clock.Advance(TimeSpan.FromDays(1));
        s.Match("", false, "mkw.example.net:8443", (Ana, "Ana"), (Cheat, ""));

        var cheat = s.History.Player(Cheat)!;
        var text = RaceReport.Text(cheat, "1.5.5");
        Assert.Equal(
            """
            MKW online player report (from the MKWMP launcher, previous races)
            Player ID: 9f8e7d6c-aaaa-5bbb-8ccc-ddddeeeeffff
            Network: MKWMP server mkw.example.net:8443; Nextendo Network (nextendo.network)
            Launcher: MKWMP 1.5.5

            Names shown under this Player ID (2):
            - "Turbo": first seen 2026-11-27 12:00:00 UTC, last seen 2026-11-27 12:00:00 UTC
            - "xX_Drift_Xx": first seen 2026-11-27 12:05:00 UTC, last seen 2026-11-27 12:05:00 UTC

            Races where this Player ID was seen (3):
            - 2026-11-28 12:05:00 UTC, MKWMP server mkw.example.net:8443, as (no name)
            - 2026-11-27 12:05:00 UTC, Nextendo Network (nextendo.network), as "xX_Drift_Xx" (match key 7_2_0_12_ab)
            - 2026-11-27 12:00:00 UTC, Nextendo Network (nextendo.network), as "Turbo" (match key 7_1_0_12_ab)

            The Player ID is the id the game server gave this player; the names are what their game showed.

            """.ReplaceLineEndings("\n"),
            text);
        Assert.DoesNotContain(Ana, text, StringComparison.Ordinal); // only the reported player: nobody else of the race
        Assert.DoesNotContain("Nintendo", text, StringComparison.OrdinalIgnoreCase);
        Assert.Equal($"Player ID {Cheat}. Names used: Turbo, xX_Drift_Xx", RaceReport.Brief(cheat, 500));
        Assert.Equal(40, RaceReport.Brief(cheat, 40).Length);
    }

    // ---- local only -----------------------------------------------------------------------

    [Fact]
    public void A_path_of_the_history_is_never_one_a_report_copies()
    {
        Assert.True(RaceHistory.IsPrivate(@"C:\mkwmp\races\races.json"));
        Assert.True(RaceHistory.IsPrivate("/home/deck/mkwmp/Races/anything.txt"));
        Assert.True(RaceHistory.IsPrivate(@"C:\elsewhere\races.json.tmp"));
        Assert.True(RaceHistory.IsPrivate(@"C:\elsewhere\lobby-2026-11-27-12-00-00.json"));
        Assert.False(RaceHistory.IsPrivate(@"C:\mkwmp\logs\launcher-20261127-120000.log"));
        Assert.False(RaceHistory.IsPrivate(@"C:\mkwmp\logs\mkw.log"));
        Assert.False(RaceHistory.IsPrivate(""));

        // RuntimeFiles takes the newest files of a logs folder: never one of these
        var logs = Rig.NewFolder("races-logs");
        File.WriteAllText(Path.Combine(logs, "mkw.log"), "log");
        File.WriteAllText(Path.Combine(logs, "races.json"), "{}");
        Assert.Equal(["mkw.log"], RuntimeFiles.Pick(logs, "*", DateTimeOffset.UtcNow.AddHours(-1)).Select(f => f.Name));

        // and whatever put one in a report's folder, it is gone before the zip
        var bundle = Rig.NewFolder("races-bundle");
        Directory.CreateDirectory(Path.Combine(bundle, "mkw-recomp", "races"));
        File.WriteAllText(Path.Combine(bundle, "mkw-recomp", "races", "races.json"), "{}");
        File.WriteAllText(Path.Combine(bundle, "races.json"), "{}");
        File.WriteAllText(Path.Combine(bundle, "system.txt"), "kept");
        RaceHistory.RemoveFrom(bundle);
        Assert.Equal(["system.txt"], Directory.GetFiles(bundle, "*", SearchOption.AllDirectories).Select(Path.GetFileName));
        RaceHistory.RemoveFrom(Path.Combine(bundle, "gone")); // nothing to do, nothing thrown
    }

    [Fact]
    public async Task Nothing_of_the_history_is_in_a_bug_report_or_in_the_log()
    {
        // the worst place for it: client.toml beside the executable, so races\ lies in the launcher's own folder, beside logs\
        var server = new FakeSeatServer();
        var root = Rig.NewFolder("races-report");
        var (home, game, desktop) = (Path.Combine(root, "launcher"), Path.Combine(root, "game"), Path.Combine(root, "desktop"));
        foreach (var folder in new[] { home, game, desktop })
        {
            Directory.CreateDirectory(folder);
        }
        File.WriteAllBytes(Path.Combine(game, "mkw.exe"), Rig.TestExe);
        var config = Path.Combine(home, "client.toml");
        new ClientConfig { Settings = new LauncherSettings { Name = "Ana", Game = game, AutoUpdate = false, Server = FakeSeatServer.Url } }.Save(config);
        var target = new MkwRecompTarget("1.4.0") { RunningOverride = () => false };
        string[] secrets = [Cheat, Rin, "TurboShell", "xX_Drift_Xx", "RinTheRacer", "7_1_0_12_ab"];
        var zips = new List<string>();
        await using (var launcher = new Launcher(config, home, new LauncherOptions
        {
            Version = "1.4.0", BindLocalApi = false, BackgroundLoops = false, NoUpdate = true, Headless = true, Targets = [target], UpdateApi = "http://github.test", DesktopFolder = desktop,
        }, server))
        {
            await launcher.StartAsync(CancellationToken.None);
            using var api = new LocalApi(launcher, TimeProvider.System);
            foreach (var body in new[]
            {
                $$"""{"event":"change","match":null,"members":[{"uid":"{{Ana}}","name":"Ana","local":true},{"uid":"{{Cheat}}","name":"TurboShell"},{"name":"no id"}]}""",
                $$"""{"event":"match","match":"7_1_0_12_ab","members":[{"uid":"{{Ana}}","name":"Ana","local":true},{"uid":"{{Cheat}}","name":"xX_Drift_Xx"},{"uid":"{{Rin}}","name":"RinTheRacer"}]}""",
                """{"event":"left","match":null,"members":[]}""",
            })
            {
                Assert.Equal(204, (await api.HandleAsync("POST", "/local/v1/roster", "Bearer " + launcher.Token, Utf8.GetBytes(body), CancellationToken.None)).Status);
            }
            var race = Assert.Single(await launcher.PreviousRacesAsync());
            Assert.Equal(1, race.Renamed);
            Assert.True(File.Exists(Path.Combine(home, "races", RaceHistory.FileName)));
            Assert.Contains("xX_Drift_Xx", RaceReport.Text((await launcher.RacePlayerAsync(Cheat))!, launcher.Version), StringComparison.Ordinal);

            zips.Add(await launcher.SaveBugReportAsync());
            var bug = await launcher.PrepareReportAsync(null);
            zips.Add(bug.Zip!);
            foreach (var text in new[] { bug.Text, bug.Url, bug.Title })
            {
                Assert.All(secrets, s => Assert.DoesNotContain(s, text, StringComparison.Ordinal));
            }

            await launcher.ClearRaceHistoryAsync();
            Assert.Empty(await launcher.PreviousRacesAsync());
            Assert.Empty(Directory.GetFiles(Path.Combine(home, "races")));
            Assert.Equal(2, launcher.RaceHistoryRevision);
        }
        var logText = string.Concat(Directory.GetFiles(Path.Combine(home, "logs"), "*.log").Select(File.ReadAllText));

        // the log: that it happened, in counts; never who
        Assert.Contains("lobby: a match started (3 players)", logText, StringComparison.Ordinal);
        Assert.Contains("previous races: history cleared (1 races)", logText, StringComparison.Ordinal);
        Assert.All(secrets, s => Assert.DoesNotContain(s, logText, StringComparison.Ordinal));

        // the zips: no file of it, and no byte of it in any file
        Assert.Equal(2, zips.Count);
        foreach (var zip in zips)
        {
            using var archive = ZipFile.OpenRead(zip);
            Assert.NotEmpty(archive.Entries);
            foreach (var entry in archive.Entries)
            {
                Assert.DoesNotContain("races", entry.FullName, StringComparison.OrdinalIgnoreCase);
                using var reader = new StreamReader(entry.Open(), Encoding.Latin1);
                var content = reader.ReadToEnd();
                Assert.All(secrets, s => Assert.DoesNotContain(s, content, StringComparison.Ordinal));
            }
        }
    }
}
