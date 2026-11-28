// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-or-later; see LICENSE.
using System.Diagnostics;
using System.Text;
using Mkwmp.Core.Targets;
using Mkwmp.Core.Targets.MkwRecomp;

namespace Mkwmp.Core.Tests;

/// <summary>mkw-recomp's cheat-capable settings are off online (the user's rule, 2026-11-28): out of mkw.ini and the game's environment.</summary>
public sealed class OnlineHacksTests
{
    private static readonly Func<string, string?> NoEnv = _ => null;

    private const string Ini = "[display]\r\nfullscreen = 1\r\n[hacks]\r\nturbo = toggle\r\nturbo_speed = 8\r\n# freeze_keys = 1\r\nfreeze_keys = 1\r\nseed = 1\r\nunlock_all = 1\r\nclassic_vs = 1\r\nskip_movies = 1\r\n[performance]\r\ninput_script = C:\\bot.txt\r\n";

    private static (MkwRecompTarget Target, GameInstall Install, string Path, Action<bool> Run) Game(string? ini)
    {
        var d = Rig.NewFolder("onlinehacks");
        File.WriteAllBytes(Path.Combine(d, "mkw.exe"), Rig.TestModExe);
        var path = Path.Combine(d, "mkw.ini");
        if (ini is not null)
        {
            File.WriteAllBytes(path, Encoding.UTF8.GetBytes(ini));
        }
        var running = false;
        var target = new MkwRecompTarget("1.4.0") { RunningOverride = () => running };
        return (target, target.Detect(d)!, path, on => running = on);
    }

    [Fact]
    public void Every_hack_line_goes_and_the_rest_of_the_file_stays()
    {
        var (target, install, path, _) = Game(Ini);
        var removed = RecompSettings.EnforceOnlineHacks(target, install, NoEnv);
        Assert.Equal(["TURBO", "TURBO_SPEED", "FREEZE_KEYS", "SEED", "INPUT_SCRIPT"], removed);
        var text = File.ReadAllText(path);
        Assert.Equal("[display]\r\nfullscreen = 1\r\n[hacks]\r\n# freeze_keys = 1\r\nunlock_all = 1\r\nclassic_vs = 1\r\nskip_movies = 1\r\n[performance]\r\n", text); // what gives no edge stays
        // nothing left: the next start changes nothing
        Assert.Empty(RecompSettings.EnforceOnlineHacks(target, install, NoEnv));
    }

    [Fact]
    public void With_the_game_running_online_is_refused_naming_the_hacks()
    {
        var (target, install, path, run) = Game("[hacks]\nturbo = on\n");
        run(true);
        var e = Assert.Throws<LauncherException>(() => RecompSettings.EnforceOnlineHacks(target, install, NoEnv));
        Assert.Contains("TURBO", e.Message, StringComparison.Ordinal);
        Assert.Equal("[hacks]\nturbo = on\n", File.ReadAllText(path)); // the running game holds its settings: untouched
        run(false);
        Assert.Equal(["TURBO"], RecompSettings.EnforceOnlineHacks(target, install, NoEnv));
    }

    [Fact]
    public void A_read_only_file_refuses_online()
    {
        var (target, install, path, _) = Game("[hacks]\nseed = 1\n");
        File.SetAttributes(path, FileAttributes.ReadOnly);
        try
        {
            var e = Assert.Throws<LauncherException>(() => RecompSettings.EnforceOnlineHacks(target, install, NoEnv));
            Assert.Contains("SEED", e.Message, StringComparison.Ordinal);
        }
        finally
        {
            File.SetAttributes(path, FileAttributes.Normal);
        }
    }

    [Fact]
    public void No_file_or_no_hack_changes_nothing()
    {
        var (target, install, path, _) = Game(null);
        Assert.Empty(RecompSettings.EnforceOnlineHacks(target, install, NoEnv));
        Assert.False(File.Exists(path));
        var (target2, install2, path2, _) = Game("[display]\nfullscreen = 1\n");
        Assert.Empty(RecompSettings.EnforceOnlineHacks(target2, install2, NoEnv));
        Assert.Equal("[display]\nfullscreen = 1\n", File.ReadAllText(path2));
    }

    [Fact]
    public void Online_the_game_s_environment_has_no_hack()
    {
        var env = new Dictionary<string, string?>(StringComparer.OrdinalIgnoreCase) { ["MKW_TURBO"] = "on", ["mkw_input_script"] = "bot.txt", ["MKW_FULLSCREEN"] = "1" };
        var notes = new List<string>();
        MkwRecompTarget.StripOnlineHacks(env, notes.Add);
        Assert.Equal(["MKW_FULLSCREEN"], env.Keys);
        Assert.Equal(2, notes.Count);
    }

    [Fact]
    public void Offline_a_launch_leaves_the_environment_alone()
    {
        var (target, install, _, _) = Game(null);
        ProcessStartInfo? started = null;
        target.LaunchOverride = s => started = s;
        target.Launch(install, new LaunchOptions(null));
        Assert.NotNull(started);
        Assert.Equal("--play", started.Arguments);
    }
}