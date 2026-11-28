// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-or-later; see LICENSE.
using Mkwmp.Core;

namespace Mkwmp.App.Design;

/// <summary>
/// The demo's Previous Races: five made-up races of the last 48 hours (four on Nextendo Network, one on an MKWMP
/// server), in memory only. One player kept the same Player ID under three names ("Used 3 names"), another renamed
/// once; the demo's own player is in each ("You"). "Clear History" empties the list until the demo restarts.
/// </summary>
public sealed partial class DesignLauncher
{
    private const string DemoOwnUid = "6f1d2c9e-0b7a-5e43-9a10-3c5d8e7f1a20";

    /// <summary>The Player ID of the demo's player who used three names (the harness opens them: <c>--page races/player</c>).</summary>
    public const string DemoRacesRenamedPlayer = "b3a9f5c1-77d2-5c0e-8f41-9e2ad6c0b7d4";

    private IReadOnlyList<PreviousRace>? _demoRaces;
    private int _demoRacesRevision;

    public int RaceHistoryRevision => _demoRacesRevision;

    private IReadOnlyList<PreviousRace> DemoRaces => _demoRaces ??= MakeDemoRaces(DateTimeOffset.UtcNow);

    public Task<IReadOnlyList<PreviousRace>> PreviousRacesAsync() => Task.FromResult(DemoRaces);

    public Task<PreviousRace?> PreviousRaceAsync(string id) => Task.FromResult(DemoRaces.FirstOrDefault(r => r.Id == id));

    public Task<RacePlayerHistory?> RacePlayerAsync(string uid)
    {
        var sightings = DemoRaces.Where(r => r.Players.Any(p => p.Uid == uid)).OrderByDescending(r => r.Time)
            .Select(r => new RaceSighting(r, r.Players.First(p => p.Uid == uid))).ToList();
        if (sightings.Count == 0)
        {
            return Task.FromResult<RacePlayerHistory?>(null);
        }
        var names = sightings.SelectMany(s => s.Player.Names.Select(n => (n.Name, n.First, Last: s.Player.Name == n.Name ? s.Race.Time : n.First)))
            .GroupBy(n => n.Name)
            .Select(g => new RaceName(g.Key, g.Min(n => n.First), g.Max(n => n.Last))).OrderBy(n => n.First).ToList();
        return Task.FromResult<RacePlayerHistory?>(new RacePlayerHistory(uid, sightings.Any(s => s.Player.Local), names, sightings));
    }

    public Task ClearRaceHistoryAsync()
    {
        Change(() =>
        {
            _demoRaces = [];
            _demoRacesRevision++;
        });
        return Task.CompletedTask;
    }

    private static IReadOnlyList<PreviousRace> MakeDemoRaces(DateTimeOffset now)
    {
        static string Uid(int n) => $"{n:x8}-4c1e-5a2b-9d3f-{n * 7919L:x12}";

        // One online session: `rounds` are the names of everyone in each race (the uid, then the name shown in that race).
        static IEnumerable<PreviousRace> Session(DateTimeOffset start, bool nextendo, string server, params (string Uid, string Name)[][] rounds)
        {
            var seen = new Dictionary<string, List<LobbyName>>();
            for (var i = 0; i < rounds.Length; i++)
            {
                var time = start.AddMinutes(2 + (i * 5));
                var players = new List<RacePlayer>();
                foreach (var (uid, name) in rounds[i])
                {
                    if (!seen.TryGetValue(uid, out var names))
                    {
                        seen[uid] = names = [];
                    }
                    if (names.All(n => n.Name != name))
                    {
                        names.Add(new LobbyName(name, time.AddSeconds(-40)));
                    }
                    players.Add(new RacePlayer(uid, name, uid == DemoOwnUid, [.. names]));
                }
                yield return new PreviousRace("r" + time.ToUnixTimeMilliseconds(), time, nextendo, server, $"{1000 + i}_{i}_0_12_{start.ToUnixTimeSeconds() & 0xffff:x}", players);
            }
        }

        (string, string) me = (DemoOwnUid, "Alex");
        (string, string) luna = (Uid(11), "Luna"), mateus = (Uid(12), "Mateus"), rin = (Uid(13), "Rin"), sofia = (Uid(14), "Sofia"), kai = (Uid(15), "Kai");
        var tonight = now.AddHours(-1);
        var yesterday = now.AddHours(-26);
        return
        [
            .. Session(tonight, true, "nextendo.network",
                // tonight on Nextendo: the same Player ID is "TurboShell", then "xX_Drift_Xx", then "NotTurbo"; Sofia becomes "Sofi"
                [me, luna, mateus, sofia, (DemoRacesRenamedPlayer, "TurboShell")],
                [me, luna, mateus, sofia, (DemoRacesRenamedPlayer, "TurboShell"), rin],
                [me, luna, (sofia.Item1, "Sofi"), (DemoRacesRenamedPlayer, "xX_Drift_Xx"), rin],
                [me, luna, (sofia.Item1, "Sofi"), (DemoRacesRenamedPlayer, "NotTurbo"), rin, kai]).Reverse(),
            // yesterday on an MKWMP server: nobody renamed (the server gives the name there)
            .. Session(yesterday, false, "mkw.example.net", [me, rin, kai, luna, mateus]),
        ];
    }
}
