// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-or-later; see LICENSE.
using System.IO.Compression;
using System.Text;
using Mkwmp.Core.Diagnostics;

namespace Mkwmp.Core.Tests;

/// <summary>A report's zip always fits GitHub's 25 MB attachment limit (issue #20: a Debug-mode zip of 38.7 MB).</summary>
public sealed class BundleFitTests
{
    private static string Hex(Random random, int bytes)
    {
        var b = new StringBuilder(bytes * 3);
        for (var i = 0; i < bytes; i++)
        {
            b.Append(random.Next(256).ToString("x2", System.Globalization.CultureInfo.InvariantCulture)).Append(' ');
        }
        return b.ToString();
    }

    [Fact]
    public void A_packet_line_keeps_its_time_tag_length_and_first_bytes()
    {
        var line = "[  394797ms] >>> Pia UDP len=310 " + Hex(new Random(1), 310);
        var shorter = BundleFit.ShortPacket(line);
        Assert.NotNull(shorter);
        Assert.StartsWith("[  394797ms] >>> Pia UDP len=310 ", shorter, StringComparison.Ordinal);
        Assert.Equal(line[..("[  394797ms] >>> Pia UDP len=310 ".Length + BundleFit.PacketBytesKept * 3)] + "…", shorter);
        // other lines are left alone
        Assert.Null(BundleFit.ShortPacket("[  394797ms] communication error 0xf6378925 posted: caller main+0x297d91c"));
        Assert.Null(BundleFit.ShortPacket("[  1ms] >>> Pia UDP len=4 01 02 03 04"));
    }

    [Fact]
    public void A_small_report_is_zipped_as_it_is()
    {
        var folder = Rig.NewFolder("fit-small");
        File.WriteAllText(Path.Combine(folder, "mkwmp.log"), "[  1ms] mkwmp probe 1.6.0\n");
        var zip = folder + ".zip";
        Assert.Empty(BundleFit.Zip(folder, zip));
        using var archive = ZipFile.OpenRead(zip);
        Assert.DoesNotContain(archive.Entries, e => e.Name == BundleFit.NotesFile);
    }

    [Fact]
    public void A_debug_session_fits_and_says_what_was_cut()
    {
        var folder = Rig.NewFolder("fit-debug");
        var random = new Random(7);
        // a Debug-mode mod log: an online session's every packet (random bytes: hardly compressible), the error at the end
        var log = new StringBuilder("[       0ms] mkwmp probe 1.6.0\n");
        for (var i = 0; log.Length < 24 * 1024 * 1024; i++)
        {
            log.Append("[ ").Append(i).Append("ms] >>> Pia UDP len=500 ").Append(Hex(random, 500)).Append('\n');
        }
        log.Append("[  394797ms] communication error 0xf6378925 posted\n");
        File.WriteAllText(Path.Combine(folder, "mkwmp-mod.log"), log.ToString());
        Directory.CreateDirectory(Path.Combine(folder, "mkw-recomp"));
        File.WriteAllText(Path.Combine(folder, "mkw-recomp", "mkw.log"), "[host] boot\nFATAL: something at the end\n");
        File.WriteAllText(Path.Combine(folder, "system.txt"), "launcher: 1.6.0\n");
        var zip = folder + ".zip";

        const long Limit = 4_000_000; // a quarter of the real ratio: 24 MB of packets against GitHub's 24 MB would need ~100 MB here
        var notes = BundleFit.Zip(folder, zip, Limit);

        Assert.True(new FileInfo(zip).Length <= Limit, $"zip is {new FileInfo(zip).Length} bytes");
        Assert.Contains(notes, n => n.StartsWith("mkwmp-mod.log: ", StringComparison.Ordinal) && n.Contains("packet lines", StringComparison.Ordinal));
        using var archive = ZipFile.OpenRead(zip);
        string Read(string name)
        {
            using var reader = new StreamReader(archive.GetEntry(name)!.Open());
            return reader.ReadToEnd();
        }
        var mod = Read("mkwmp-mod.log");
        Assert.StartsWith("[       0ms] mkwmp probe 1.6.0\n", mod, StringComparison.Ordinal);
        Assert.EndsWith("communication error 0xf6378925 posted\n", mod, StringComparison.Ordinal); // the end is what matters
        Assert.Contains("FATAL: something at the end", Read("mkw-recomp/mkw.log"), StringComparison.Ordinal); // small files untouched
        Assert.Contains("mkwmp-mod.log", Read(BundleFit.NotesFile), StringComparison.Ordinal);
        Assert.Equal("launcher: 1.6.0\n", Read("system.txt"));
    }

    [Fact]
    public void Logs_that_are_not_packets_are_cut_to_their_start_and_end()
    {
        var folder = Rig.NewFolder("fit-cap");
        var random = new Random(3);
        // not packet lines (no len=): only the cap can make this fit, keeping its first and last lines
        var log = new StringBuilder("first line\n");
        while (log.Length < 6 * 1024 * 1024)
        {
            log.Append(Convert.ToBase64String(BitConverter.GetBytes(random.NextInt64()))).Append('\n');
        }
        log.Append("last line\n");
        File.WriteAllText(Path.Combine(folder, "mkw.log"), log.ToString());
        var zip = folder + ".zip";

        var notes = BundleFit.Zip(folder, zip, max: 1024 * 1024);

        Assert.True(new FileInfo(zip).Length <= 1024 * 1024);
        Assert.Contains(notes, n => n.StartsWith("mkw.log: cut to", StringComparison.Ordinal));
        using var archive = ZipFile.OpenRead(zip);
        using var reader = new StreamReader(archive.GetEntry("mkw.log")!.Open());
        var text = reader.ReadToEnd();
        Assert.StartsWith("first line\n", text, StringComparison.Ordinal);
        Assert.EndsWith("last line\n", text, StringComparison.Ordinal);
        Assert.Contains("cut here by the launcher", text, StringComparison.Ordinal);
    }
}
