// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-or-later; see LICENSE.
namespace Mkwmp.Core;

/// <summary>
/// From 1.6.5 the launcher no longer starts the game: its interface was merged into mkw-recomp (0.1.21, the native
/// start screen and in-game menu), and MKWMP is played as a mod of mkw-recomp itself (docs/MKW-RECOMP.md). The window
/// shows only the way there (ShellViewModel.Retired.cs); <c>--headless</c> says it and stops. The launcher still
/// checks for and installs its own updates.
/// </summary>
public static class Retirement
{
    /// <summary>mkw-recomp's latest release: the runtime to install instead of this launcher.</summary>
    public const string RecompReleases = "https://github.com/adriadam10/mkw-recomp/releases/latest";

    /// <summary>
    /// MKWMP's releases, newest first, whose mkwmp-mod-&lt;version&gt;.zip goes into mkw-recomp's mods folder. The list,
    /// not /latest: a test version (alpha, never "Latest") carries the mod while the latest stable may not yet.
    /// </summary>
    public const string ModReleases = "https://github.com/anarqz/mkwmp/releases";

    /// <summary>The guide: mkw-recomp, the mod in its mods folder, the profile's PIN, the new interface.</summary>
    public const string Guide = "https://github.com/anarqz/mkwmp/blob/main/docs/MKW-RECOMP.md";

    /// <summary>What <c>--headless</c> prints instead of PLAY (English: a terminal's text).</summary>
    public static string ConsoleMessage =>
        "mkwmp: the MKWMP launcher no longer starts the game: its interface is part of mkw-recomp now (0.1.21 and later).\n"
        + $"       Install mkw-recomp ({RecompReleases}),\n"
        + $"       then put the MKWMP mod (mkwmp-mod-<version>.zip, {ModReleases}) in its mods folder.\n"
        + $"       Step by step: {Guide}";
}
