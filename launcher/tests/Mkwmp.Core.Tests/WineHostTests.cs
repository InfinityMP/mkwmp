// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-or-later; see LICENSE.
using Mkwmp.Core.Platform;

namespace Mkwmp.Core.Tests;

public sealed class WineHostTests
{
    private static Func<string, string?> Env(params (string Name, string Value)[] vars) =>
        name => vars.FirstOrDefault(v => v.Name == name).Value;

    private static readonly Func<string, bool> NoFiles = _ => false;
    private static readonly Func<string, bool> WineFiles = name => name == "wineboot.exe";

    [Fact]
    public void Windows_with_a_leftover_wine_registry_key_is_not_wine()
    {
        // Issue #23: Windows 11, HKCU\Software\Wine present, no Wine program in system32.
        Assert.Null(WineHost.Detect(false, Env(), () => true, NoFiles));
    }

    [Fact]
    public void The_type_initializer_reaches_the_system_files_check()
    {
        // 1.6.2: How = Detect() ran in the type initializer before the list of Wine programs was set; with the registry key
        // present (any hint), Detect read it as null and the launcher closed at start. Every static the check uses must be
        // ready while the initializer runs: none may be a field initialized after How.
        var fields = typeof(WineHost).GetFields(System.Reflection.BindingFlags.Static | System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Public);
        Assert.DoesNotContain(fields, f => f.Name.Contains("WineSystemFiles", StringComparison.Ordinal));
        Assert.Equal(3, WineHost.WineSystemFiles.Count);
        _ = WineHost.Detected; // the real initializer, on this machine
    }

    [Fact]
    public void Windows_with_a_wine_variable_set_is_not_wine()
    {
        Assert.Null(WineHost.Detect(false, Env(("WINEDLLOVERRIDES", "d3d11=n")), () => false, NoFiles));
    }

    [Fact]
    public void Plain_windows_is_not_wine()
    {
        Assert.Null(WineHost.Detect(false, Env(), () => false, WineFiles));
    }

    [Fact]
    public void The_ntdll_export_settles_it()
    {
        Assert.Equal("ntdll wine_get_version", WineHost.Detect(true, Env(), () => false, NoFiles));
    }

    [Fact]
    public void Proton_with_hidden_exports_is_wine_by_its_environment_or_registry_and_its_programs()
    {
        Assert.Equal(@"environment STEAM_COMPAT_DATA_PATH, system32\wineboot.exe",
            WineHost.Detect(false, Env(("STEAM_COMPAT_DATA_PATH", "/home/deck/.steam")), () => true, WineFiles));
        Assert.Equal(@"registry HKCU\Software\Wine, system32\wineboot.exe", WineHost.Detect(false, Env(), () => true, WineFiles));
    }
}
