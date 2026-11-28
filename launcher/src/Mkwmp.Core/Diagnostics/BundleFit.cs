// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-or-later; see LICENSE.
using System.Globalization;
using System.IO.Compression;
using System.Text;
using System.Text.RegularExpressions;

namespace Mkwmp.Core.Diagnostics;

/// <summary>
/// Zips a report's folder so that it can be attached to a GitHub issue as it is: GitHub takes files
/// up to 25 MB, and a Debug-mode session (the mod logs every packet in hex, ~1 GB an hour online) made
/// zips of 38 MB that players had to cut by hand (issue #20). When the zip is over
/// <see cref="MaxZipBytes"/>, in this order until it fits:
/// <list type="number">
/// <item>packet lines (<c>… len=N xx xx xx …</c>) keep their time, tag, length and first
/// <see cref="PacketBytesKept"/> bytes: every packet is still there, the per-second picture too;</item>
/// <item>the largest logs keep their start and, mostly, their end (the crash or the error is at the
/// end), at caps that halve from 8 MiB down to 128 KiB;</item>
/// <item>minidumps leave, the largest first.</item>
/// </list>
/// What was cut is written in <see cref="NotesFile"/> (and in <c>index.txt</c>), so the reader knows.
/// </summary>
public static partial class BundleFit
{
    /// <summary>GitHub's attachment limit is 25 MB: a margin under it.</summary>
    public const long MaxZipBytes = 24_000_000;

    public const string NotesFile = "trimmed.txt";

    internal const int PacketBytesKept = 24;
    private const long PacketFilesOver = 1L * 1024 * 1024;
    private const long FirstCap = 8L * 1024 * 1024;
    private const long LastCap = 128L * 1024;

    /// <summary>Writes <paramref name="zip"/> from <paramref name="folder"/>, cut as above when needed; returns the notes of what was cut (none: nothing was).</summary>
    public static IReadOnlyList<string> Zip(string folder, string zip, long max = MaxZipBytes)
    {
        var notes = new SortedDictionary<string, string>(StringComparer.Ordinal);
        if (Write(folder, zip, notes) <= max)
        {
            return [];
        }
        foreach (var log in Logs(folder).Where(f => f.Length > PacketFilesOver))
        {
            if (ShortenPackets(log.FullName) is var n and > 0)
            {
                notes[Name(folder, log) + " 1"] = string.Create(CultureInfo.InvariantCulture, $"{Name(folder, log)}: {n} packet lines keep only their first {PacketBytesKept} bytes");
            }
        }
        if (notes.Count > 0 && Write(folder, zip, notes) <= max)
        {
            return notes.Values.ToList();
        }
        for (var cap = FirstCap; cap >= LastCap; cap /= 2)
        {
            var cut = false;
            foreach (var log in Logs(folder).Where(f => f.Length > cap))
            {
                var before = log.Length;
                Cap(log.FullName, cap);
                notes[Name(folder, log) + " 2"] = string.Create(CultureInfo.InvariantCulture,
                    $"{Name(folder, log)}: cut to its first {cap / 8 / 1024} KiB and last {(cap - cap / 8) / 1024} KiB (was {before / 1024} KiB)");
                cut = true;
            }
            if (cut && Write(folder, zip, notes) <= max)
            {
                return notes.Values.ToList();
            }
        }
        foreach (var dump in new DirectoryInfo(folder).EnumerateFiles("*.dmp", SearchOption.AllDirectories).OrderByDescending(f => f.Length).ToList())
        {
            notes[Name(folder, dump) + " 3"] = string.Create(CultureInfo.InvariantCulture, $"{Name(folder, dump)}: left out ({dump.Length / 1024} KiB), the zip would not fit GitHub's limit");
            dump.Delete();
            if (Write(folder, zip, notes) <= max)
            {
                break;
            }
        }
        return notes.Values.ToList();
    }

    /// <summary>A packet line of the mod's trace: what comes before the bytes, the bytes kept, the rest.</summary>
    [GeneratedRegex(@"^(.*? len=\d+ )((?:[0-9a-f]{2} ){24})(?:[0-9a-f]{2} ?)+(?:\.\.\.)?\s*$", RegexOptions.CultureInvariant)]
    private static partial Regex PacketLine();

    /// <summary>The line shortened when it is a packet line; null when it is not one.</summary>
    internal static string? ShortPacket(string line)
    {
        var m = PacketLine().Match(line);
        return m.Success ? m.Groups[1].Value + m.Groups[2].Value + "…" : null;
    }

    private static int ShortenPackets(string path)
    {
        var temporary = path + ".fit";
        var n = 0;
        using (var reader = new StreamReader(path, Encoding.UTF8))
        using (var writer = new StreamWriter(temporary, false, new UTF8Encoding(false)))
        {
            for (var line = reader.ReadLine(); line is not null; line = reader.ReadLine())
            {
                if (line.Length > 120 && ShortPacket(line) is { } shorter)
                {
                    writer.Write(shorter);
                    n++;
                }
                else
                {
                    writer.Write(line);
                }
                writer.Write('\n');
            }
        }
        File.Move(temporary, path, overwrite: true);
        return n;
    }

    /// <summary>Keeps an eighth of <paramref name="cap"/> from the start and the rest from the end, at whole lines, with a line saying what was cut between.</summary>
    internal static void Cap(string path, long cap)
    {
        var head = cap / 8;
        var tail = cap - head;
        byte[] first, last;
        long length;
        using (var file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
        {
            length = file.Length;
            if (length <= cap)
            {
                return;
            }
            first = new byte[head];
            file.ReadExactly(first);
            file.Seek(length - tail, SeekOrigin.Begin);
            last = new byte[tail];
            file.ReadExactly(last);
        }
        var headEnd = Array.LastIndexOf(first, (byte)'\n') + 1;
        var tailStart = Array.IndexOf(last, (byte)'\n') + 1;
        var gap = length - headEnd - (tail - tailStart);
        using var output = new FileStream(path, FileMode.Create, FileAccess.Write);
        output.Write(first, 0, headEnd);
        output.Write(Encoding.UTF8.GetBytes(string.Create(CultureInfo.InvariantCulture, $"[… {gap / 1024} KiB cut here by the launcher so the report fits GitHub's limit (see {NotesFile}) …]\n")));
        output.Write(last, tailStart, last.Length - tailStart);
    }

    private static List<FileInfo> Logs(string folder) =>
        [.. new DirectoryInfo(folder).EnumerateFiles("*.log", SearchOption.AllDirectories).OrderByDescending(f => f.Length)];

    private static string Name(string folder, FileInfo file) => Path.GetRelativePath(folder, file.FullName).Replace('\\', '/');

    private static long Write(string folder, string zip, SortedDictionary<string, string> notes)
    {
        if (notes.Count > 0)
        {
            var text = "The launcher cut these files so the zip fits GitHub's 25 MB limit:\n" + string.Join("\n", notes.Values) + "\n";
            File.WriteAllText(Path.Combine(folder, NotesFile), text, new UTF8Encoding(false));
            var index = Path.Combine(folder, "index.txt");
            if (File.Exists(index) && !File.ReadAllText(index).Contains(NotesFile, StringComparison.Ordinal))
            {
                File.AppendAllText(index, $"{NotesFile}: what the launcher cut so the zip fits GitHub's limit\n");
            }
        }
        File.Delete(zip);
        ZipFile.CreateFromDirectory(folder, zip, CompressionLevel.Optimal, includeBaseDirectory: false);
        return new FileInfo(zip).Length;
    }
}
