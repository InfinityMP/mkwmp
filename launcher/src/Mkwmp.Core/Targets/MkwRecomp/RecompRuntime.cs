// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-or-later; see LICENSE.
using System.Runtime.Intrinsics.X86;

namespace Mkwmp.Core.Targets.MkwRecomp;

/// <summary>
/// The mkw-recomp build this launcher installs. One entry per launcher version, changed by hand
/// in a launcher release (the <c>bump-mkw-recomp</c> workflow): the values come from the release
/// itself (<c>gh api repos/anarqz/mkw-recomp/releases/tags/&lt;tag&gt;</c>: the asset's <c>size</c> and
/// <c>digest</c>) and from the zip (the SHA-256 of its mkw.exe, which must be the one in
/// <see cref="Recomp.Known"/>; the sum of its entries' sizes).
/// <para>
/// mkw-recomp is Adrià's work (MIT, github.com/adriadam10/mkw-recomp). From 0.1.18-mkwmp MKWMP installs its
/// own build again (fork anarqz/mkw-recomp): upstream's release as released plus plugin API 5 (an overlay drawn by
/// the plugin) and 6 (the in-game settings for a plugin's page, menu_redirect, hacks_lock), which the MKWMP mod's
/// in-game page needs; now 0.1.20-mkwmp. 0.1.17 and 0.1.18 were the official releases; up to 0.1.16-mkwmp.1 it was the fork too.
/// The zip holds the runtime and the tools its setup uses; it holds nothing of the game.
/// </para>
/// </summary>
public static class RecompRuntime
{
    /// <summary>The MIT notice of mkw-recomp, as its release ships it in <c>licenses/mkw-recomp-LICENSE</c>.</summary>
    public const string Notice =
        """
        MIT License

        Copyright (c) 2026 Adrià

        Permission is hereby granted, free of charge, to any person obtaining a copy
        of this software and associated documentation files (the "Software"), to deal
        in the Software without restriction, including without limitation the rights
        to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
        copies of the Software, and to permit persons to whom the Software is
        furnished to do so, subject to the following conditions:

        The above copyright notice and this permission notice shall be included in all
        copies or substantial portions of the Software.

        THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
        IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
        FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
        AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
        LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
        OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
        SOFTWARE.
        """;

    /// <summary>What the window says wherever mkw-recomp is installed or named (About, the install step).</summary>
    public const string CreditSummary =
        "The game runs on mkw-recomp, a static recompilation of MKW by Adrià and its contributors (MIT License). "
        + "MKWMP installs its own build of it, with the additions online play needs. mkw-recomp builds the game from your own "
        + "copy, on your device; MKWMP is not affiliated with mkw-recomp or with Switch.";

    /// <summary>
    /// The pinned build for this machine's processor: <see cref="Main"/> when it has what x86-64-v3 asks
    /// (AVX2, FMA and BMI2: the checks <c>require_x86_64_v3</c> in mkw.exe makes; .NET answers them under
    /// Wine / Proton too), else <see cref="NoAvx2"/>.
    /// </summary>
    public static RuntimeManifest Pinned => For(Avx2.IsSupported && Fma.IsSupported && Bmi2.IsSupported);

    /// <summary>The pinned build for a processor with (<paramref name="v3"/>) or without AVX2: the tests' switch.</summary>
    public static RuntimeManifest For(bool v3) => v3 ? Main : NoAvx2;

    /// <summary>
    /// The pinned build: MKWMP's mkw-recomp 0.1.20-mkwmp (fork anarqz/mkw-recomp), the Windows zip (also what runs
    /// under Proton). It is upstream 0.1.20 as released (the memory leak at 1440 fixed, racing wheels; 0.1.19's Mute,
    /// Joy-Con kept apart, new languages, no Logic rate; DLSS, FSR 3.1 and RenHDrum downloaded when picked since 0.1.18, <see cref="RecompLibs"/>) plus plugin API 5
    /// (an overlay drawn by the plugin) and 6 (the in-game settings for a plugin's page, menu_redirect, hacks_lock), which
    /// the mod's in-game page uses. The game id is still 0.1.16's (c9bbcb75a9ac9a49, check_release.py), so an installed
    /// game keeps its compiled code. Our fork's two unreleased Wine fixes are still done without it: shadow storage by
    /// the launcher (<see cref="RecompLaunchEnv"/>), the early XInput ask by the mod (native/probe/src/winepad.c).
    /// </summary>
    public static RuntimeManifest Main { get; } = new()
    {
        Name = "mkw-recomp",
        Version = "0.1.20-mkwmp",
        Repository = "anarqz/mkw-recomp",
        Tag = "v0.1.20-mkwmp",
        Asset = "mkw-recomp-0.1.20-mkwmp-windows-x64.zip",
        Size = 223_021_916,
        Sha256 = "c8417f4c28eaf6762232a9f9a433804485a005ec04ed01ea0c37a74209940956",
        Executable = Recomp.Exe,
        ExecutableSha256 = "ed85d019f27217f60169f00bdbfc8b2734d30e5116e23f5ef93a27cc053f2b82",
        // 23,372 files under one "mkw-recomp/" folder; most of the size is setup/ (clang, zig, glslc, python).
        InstalledSize = 744_978_029,
        // Measured on an install of game 1.8.0 set up with "link" (the game's data is not copied):
        // spirv 1.80 GB, pipeline cache 0.49 GB, setup-work 0.37 GB, mkwgame.dll 0.23 GB, exefs,
        // sm86 and python's caches 0.07 GB: 2.96 GB, rounded up.
        SetupSpace = 3_500_000_000,
        // The fork's builds (0.1.15-mkwmp ... 0.1.16-mkwmp.1, this one and its point releases): an install of one is
        // updated in place, keeping the game, its setup and the player's saves (Preserved).
        LineageSuffix = "-mkwmp",
        // An official release that the MKWMP mod ran on is updated in place too: 0.1.15 to 0.1.17 installed by hand
        // (players who picked their own install were left on 0.1.17, fixed in MKWMP 1.4.7), and 0.1.18, which this
        // launcher installed itself before 0.1.18-mkwmp, and an official 0.1.19 or 0.1.20 installed by hand. All six have
        // this build's game id (c9bbcb75a9ac9a49): the game code stays. Older releases have no plugin API and are left alone.
        UpdatesFrom = ["0.1.15", "0.1.16", "0.1.17", "0.1.18", "0.1.19", "0.1.20"],
        FolderName = "mkw-recomp",
        Preserved =
        [
            // Not "setup": the bundled toolchain and the setup's sources are the runtime's, and setup\ changed from
            // 0.1.15-mkwmp to 0.1.16-mkwmp (setup\src is hashed into the setup's step keys and the game id,
            // launcher/docs/RECOMP_INTEGRATION.md, 1.5). An update compares its files one by one and replaces only
            // those that changed, with the backup and rollback of any other file. Files the zip does not hold are never
            // touched: the DLSS, FSR 3.1 and RenHDrum libraries next to mkw.exe (nvngx_dlss*.dll,
            // amd_fidelityfx_*_vk.dll, renhdrum.dll; no release ships them: 0.1.18's libs.py and RecompLibs download
            // them, or the player puts them there) stay.
            // the setup's state and work
            "setup-state.json", "setup.lock", "setup-work",
            // the player's settings, saves, mods and logs
            "mkw.ini", "profile", "mods", "logs",
            // made on this machine from the player's game: never replaced, never downloaded
            "mkwgame.dll", "mkwgame.dll.pdb", "mkwgame.id", "exefs", "romfs", "sm86", "spirv", "spirv-*", "pipeline-*.bin", "seq_nodes-*.tsv",
            // MKWMP's own session file
            "mkwmp.toml",
        ],
        Credit = new RuntimeCredit(
            CreditSummary,
            "mkw-recomp",
            new Uri("https://github.com/adriadam10/mkw-recomp"),
            new Uri("https://github.com/anarqz/mkw-recomp/tree/v0.1.20-mkwmp"),
            "MIT",
            Notice,
            "licenses")
        {
            SummaryKey = "core.recomp.credit",
            // "Copyright (c) 2026 Adrià" (its LICENSE); github.com/adriadam10 owns the project.
            Author = "Adrià",
            AuthorUrl = new Uri("https://github.com/adriadam10"),
            LicenseUrl = new Uri("https://github.com/adriadam10/mkw-recomp/blob/main/LICENSE"),
        },
    };

    /// <summary>
    /// The same release's zip for processors without AVX2 (an AMD FX, an Intel Core before Haswell): mkw.exe
    /// built for x86-64-v2 (SSE4.2), and <c>setup/cpu-level</c> ("v2"), so its setup builds the game code for
    /// v2 too. Everything else is the main zip's. Its version is the same: on a processor with AVX2 an install
    /// of it is up to date (it runs there); on one without, an install of <see cref="Main"/> is not.
    /// </summary>
    public static RuntimeManifest NoAvx2 { get; } = Main with
    {
        Asset = "mkw-recomp-0.1.20-mkwmp-windows-x64-noavx2.zip",
        Size = 222_908_207,
        Sha256 = "745ba2ef437b52592fd76f7ea597dfacea0a6c01632639526ddf665597d9d9f9",
        ExecutableSha256 = "d572bceb2bdeca7dc7ffb055ac055a851984111f68bccf590f4c1713be761faf",
        // 23,373 files: the main zip's, its own mkw.exe, and setup/cpu-level.
        InstalledSize = 744_672_880,
        Variant = "no AVX2",
        VariantKey = "core.runtime.variant_noavx2",
        // The main zip's mkw.exe needs AVX2: it would not start here.
        Unsuitable = [Main.ExecutableSha256],
    };
}
