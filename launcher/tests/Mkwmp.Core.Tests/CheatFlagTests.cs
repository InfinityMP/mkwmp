// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-or-later; see LICENSE.
using System.Text;
using System.Text.Json.Nodes;
using Mkwmp.Core.Net;

namespace Mkwmp.Core.Tests;

/// <summary>
/// The mod's cheat checks (docs/contracts/LAUNCHER_API.md, "Cheat checks: POST /local/v1/race/flag"): the route, the
/// toast once per player, rule and race, the flag on the player in Current Lobby (row, page, overlay, Copy Report),
/// LOW flags only in Debug mode, never this PC's player, nothing stored and no id or name in the log.
/// </summary>
public sealed class CheatFlagTests
{
    private const string Ana = "0a1b2c3d-1111-5222-8333-444455556666";
    private const string Cheat = "9f8e7d6c-aaaa-5bbb-8ccc-ddddeeeeffff";
    private const string Rin = "77777777-2222-5333-8444-555566667777";

    private static readonly UTF8Encoding Utf8 = new(false);

    private static Roster Change(params (string Uid, string Name)[] members) =>
        new(Roster.Change, "", [.. members.Select((m, i) => new RosterMember(m.Uid, m.Name, i == 0))], 0);

    private static string Body(string uid, string rule = "I3", string level = "high", string race = "7001_1_2_3_abc", string extra = "") =>
        $$"""{"uid":"{{uid}}","name":"Turbo","rule":"{{rule}}","level":"{{level}}","item":6,"itemName":"Lightning","count":4,"limit":3,"seconds":90,"speed":0.000,"bound":0.000,"frame":1200,"detail":"used 4 Lightning within 90 s; the game allows 3","race":"{{race}}"{{extra}}}""";

    private static RaceFlag Flag(string uid, string rule = "I3", bool high = true, string race = "7001_1_2_3_abc") =>
        LocalApi.ParseRaceFlag(Utf8.GetBytes(Body(uid, rule, high ? "high" : "low", race)))!;

    private static string Log(Launcher launcher)
    {
        using var file = new FileStream(launcher.Log.Path!, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
        using var reader = new StreamReader(file);
        return reader.ReadToEnd();
    }

    [Fact]
    public void A_flag_is_parsed_and_what_is_not_one_is_refused()
    {
        var f = LocalApi.ParseRaceFlag(Utf8.GetBytes(Body(Cheat)))!;
        Assert.Equal((Cheat, "Turbo", "I3", true, 6, 4, 3, 90, "7001_1_2_3_abc"), (f.Uid, f.Name, f.Rule, f.High, f.Item, f.Count, f.Limit, f.Seconds, f.Race));
        Assert.Equal("used 4 Lightning within 90 s; the game allows 3", f.Detail);
        Assert.False(LocalApi.ParseRaceFlag(Utf8.GetBytes(Body(Cheat, "S2", "low")))!.High);
        // speeds are numbers; missing numbers are 0; a detail loses control characters and is cut
        var s = LocalApi.ParseRaceFlag(Utf8.GetBytes($$"""{"uid":"u","rule":"S2","level":"high","speed":1.2,"bound":1.032,"detail":"fast\u0007{{new string('x', 400)}}"}"""))!;
        Assert.Equal((1.2, 1.032, 0, "", ""), (s.Speed, s.Bound, s.Count, s.Name, s.Race));
        Assert.Equal(RaceFlag.MaxDetailBytes, Encoding.UTF8.GetByteCount(s.Detail));
        Assert.StartsWith("fastx", s.Detail, StringComparison.Ordinal);
        foreach (var bad in new[]
        {
            "", "[]", "{}", """{"rule":"I3","level":"high"}""", Body(""), Body(Cheat, "I33"), Body(Cheat, "X3"), Body(Cheat, "i3"),
            Body(Cheat, level: "medium"), Body(Cheat, level: "HIGH"), Body(Cheat, race: new string('k', 129)),
            Body(new string('u', 1025)), Body("a\nb"),
        })
        {
            Assert.Null(LocalApi.ParseRaceFlag(Utf8.GetBytes(bad)));
        }
    }

    [Fact]
    public async Task The_route_takes_the_token_and_answers_204_400_401_405()
    {
        await using var rig = new Rig(new FakeSeatServer());
        using var api = new LocalApi(rig.Launcher, TimeProvider.System);
        var bearer = "Bearer " + rig.Launcher.Token;
        Task<LocalResponse> Post(string body, string? authorization) =>
            api.HandleAsync("POST", "/local/v1/race/flag", authorization, Utf8.GetBytes(body), CancellationToken.None);
        Assert.Equal(401, (await Post(Body(Cheat), null)).Status);
        Assert.Equal(401, (await Post(Body(Cheat), "Bearer nope")).Status);
        Assert.Equal(405, (await api.HandleAsync("GET", "/local/v1/race/flag", bearer, default, CancellationToken.None)).Status);
        var bad = await Post("""{"uid":"x"}""", bearer);
        Assert.Equal((400, """{"state":"invalid"}"""), (bad.Status, bad.Body));
        Assert.Equal(204, (await Post(Body(Cheat), bearer)).Status); // no lobby yet: taken, and nothing comes of it
        Assert.False(rig.Launcher.Lobby.InLobby);
    }

    [Fact]
    public async Task A_high_flag_is_said_once_per_player_rule_and_race_and_marks_the_player()
    {
        await using var rig = new Rig(new FakeSeatServer());
        var heard = new List<Toast>();
        rig.Launcher.Toasted += (_, t) => heard.Add(t);
        var host = (ILocalApiHost)rig.Launcher;
        var before = Directory.GetFileSystemEntries(rig.Root, "*", SearchOption.AllDirectories).Where(f => !f.Contains("logs", StringComparison.OrdinalIgnoreCase)).Order().ToList();
        host.Roster(Change((Ana, "Ana"), (Cheat, "Turbo"), (Rin, "Rin")));
        var changes = 0;
        rig.Launcher.Changed += (_, _) => Interlocked.Increment(ref changes);

        host.RaceFlag(Flag(Cheat));
        var toast = Assert.Single(heard);
        Assert.Equal((ToastKind.Warning, "Turbo: possible cheating"), (toast.Kind, toast.Title));
        Assert.Equal("Used 4 Lightning within 90 seconds; the game allows 3. Report it on Discord with Copy Report in Current Lobby.", toast.Body);
        Assert.True(changes >= 1);
        // the game draws it (no window in the tests)
        Assert.Contains(rig.Launcher.ToastBridge.Shown.Toasts, t => t.Title == "Turbo: possible cheating");

        // the same rule in the same race: not again; another rule, or the same in the next race: said
        host.RaceFlag(Flag(Cheat));
        Assert.Single(heard);
        host.RaceFlag(Flag(Cheat, "I5"));
        Assert.Equal(2, heard.Count);
        Assert.Equal("Used Lightning 4 seconds into the race; the game gives none before 3 seconds. Report it on Discord with Copy Report in Current Lobby.", heard[1].Body);
        host.RaceFlag(Flag(Cheat, race: "local-2"));
        Assert.Equal(3, heard.Count);
        // a speed flag: the frames of the run, as seconds (unknown fields are ignored)
        host.RaceFlag(LocalApi.ParseRaceFlag(Utf8.GetBytes(
            $$"""{"uid":"{{Rin}}","rule":"S2","level":"high","count":400,"speed":1.2,"bound":1.032,"detail":"drove at 1.20 for 400 frames","race":"r1","x":1}"""))!);
        Assert.Equal(("Rin: possible cheating", "Drove faster than the game allows for 6 seconds. Report it on Discord with Copy Report in Current Lobby."), (heard[3].Title, heard[3].Body));

        // never this PC's player, nobody who is not in the lobby; a LOW flag is not shown (Debug mode is off)
        host.RaceFlag(Flag(Ana));
        host.RaceFlag(Flag("not-in-the-lobby"));
        host.RaceFlag(Flag(Cheat, "S4", high: false));
        Assert.Equal(4, heard.Count);

        // Current Lobby: Turbo is flagged (3 HIGH flags), Rin too; Ana is not; the LOW one is kept but not shown
        var lobby = rig.Launcher.Lobby;
        var turbo = lobby.Members.Single(m => m.Uid == Cheat);
        Assert.True(turbo.Flagged);
        Assert.Equal(["I3", "I5", "I3", "S4"], turbo.Flags.Select(f => f.Rule));
        Assert.Equal(3, turbo.Shown(debug: false).Count);
        Assert.Equal(4, turbo.Shown(debug: true).Count);
        Assert.False(lobby.Members.Single(m => m.Uid == Ana).Flagged);

        // Copy Report carries the HIGH flags, in English, with when they came
        var report = LobbyReport.Text(lobby, turbo, "1.6.0", DateTimeOffset.UtcNow);
        Assert.Contains("Flagged by the MKWMP mod's cheat checks in this online session (3):", report, StringComparison.Ordinal);
        Assert.Contains("used 4 Lightning within 90 s; the game allows 3 (rule I3)", report, StringComparison.Ordinal);
        Assert.DoesNotContain("S4", report, StringComparison.Ordinal);
        Assert.Contains("Cheat checks: used 4 Lightning", LobbyReport.Brief(turbo, 500), StringComparison.Ordinal);
        Assert.DoesNotContain("cheat checks", LobbyReport.Text(lobby, lobby.Members.Single(m => m.Uid == Ana), "1.6.0", DateTimeOffset.UtcNow), StringComparison.Ordinal);

        // a roster after the flags keeps them; leaving online forgets them with the lobby
        host.Roster(Change((Ana, "Ana"), (Cheat, "Turbo"), (Rin, "Rin")));
        Assert.Equal(4, rig.Launcher.Lobby.Members.Single(m => m.Uid == Cheat).Flags.Count);
        host.Roster(new Roster(Roster.Left, "", [], 0));
        host.Roster(Change((Ana, "Ana"), (Cheat, "Turbo")));
        Assert.Empty(rig.Launcher.Lobby.Members.Single(m => m.Uid == Cheat).Flags);

        // IN MEMORY ONLY: no file; the log has rules and counts, never an id or a name
        Assert.Equal(before, Directory.GetFileSystemEntries(rig.Root, "*", SearchOption.AllDirectories).Where(f => !f.Contains("logs", StringComparison.OrdinalIgnoreCase)).Order().ToList());
        var log = Log(rig.Launcher);
        Assert.Contains("cheat check: I3 high (1 this session)", log, StringComparison.Ordinal);
        Assert.Contains("cheat check: I3 high (2 this session), not taken", log, StringComparison.Ordinal);
        Assert.Contains("cheat check: S4 low (1 this session)", log, StringComparison.Ordinal);
        Assert.DoesNotContain(Cheat, log, StringComparison.Ordinal);
        Assert.DoesNotContain("Turbo", log, StringComparison.Ordinal);
        Assert.DoesNotContain(Rin, log, StringComparison.Ordinal);
    }

    [Fact]
    public async Task In_Debug_mode_a_low_flag_is_shown_too()
    {
        await using var rig = new Rig(new FakeSeatServer(), edit: s => s with { DebugMode = true });
        var heard = new List<Toast>();
        rig.Launcher.Toasted += (_, t) => heard.Add(t);
        var host = (ILocalApiHost)rig.Launcher;
        host.Roster(Change((Ana, "Ana"), (Cheat, "Turbo")));
        host.RaceFlag(LocalApi.ParseRaceFlag(Utf8.GetBytes(
            $$"""{"uid":"{{Cheat}}","rule":"S4","level":"low","count":130,"detail":"drove at 0.85 for 130 frames without any boost","race":"r"}"""))!);
        var toast = Assert.Single(heard);
        Assert.Equal((ToastKind.Info, "Turbo: something unusual (Debug mode)", "The cheat checks saw this: drove at 0.85 for 130 frames without any boost."),
            (toast.Kind, toast.Title, toast.Body));
        var turbo = rig.Launcher.Lobby.Members.Single(m => m.Uid == Cheat);
        Assert.False(turbo.Flagged);
        Assert.Single(turbo.Shown(debug: true));
    }

    [Fact]
    public async Task The_game_s_overlay_marks_a_flagged_player()
    {
        await using var rig = new Rig(new FakeSeatServer());
        using var api = new LocalApi(rig.Launcher, TimeProvider.System);
        api.Page.Attach(rig.Launcher, _ => { });
        var host = (ILocalApiHost)rig.Launcher;
        host.Roster(Change((Ana, "Ana"), (Cheat, "Turbo"), (Rin, "Rin")));
        host.RaceFlag(Flag(Cheat));
        var view = JsonNode.Parse((await api.HandleAsync("GET", "/local/v1/overlay/view", "", "Bearer " + rig.Launcher.Token, default, default)).Body!)!;
        var players = view["lobby"]!["players"]!.AsArray();
        var turbo = players.Single(p => p!["name"]!.GetValue<string>() == "Turbo")!;
        Assert.True(turbo["renamed"]!.GetValue<bool>());
        Assert.Equal("Possible cheating", turbo["renamedLabel"]!.GetValue<string>());
        Assert.Equal("Used 4 Lightning within 90 seconds; the game allows 3.", turbo["renamedBody"]!.GetValue<string>());
        var rin = players.Single(p => p!["name"]!.GetValue<string>() == "Rin")!;
        Assert.Equal((false, "", ""), (rin["renamed"]!.GetValue<bool>(), rin["renamedLabel"]!.GetValue<string>(), rin["renamedBody"]!.GetValue<string>()));
    }
}
