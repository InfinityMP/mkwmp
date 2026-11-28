// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-or-later; see LICENSE.
using System.Text;

namespace Mkwmp.Core.Diagnostics;

/// <summary>
/// Did the game end because Windows ran out of memory? mkw-recomp says so in its own log before it
/// stops: <c>FATAL: memory: commit heap … failed (the system is out of memory: turn on the Windows
/// page file or close other programs)</c>, or <c>FATAL: nvn: out of memory (…)</c>. The crash the
/// mod records then is only where the next write failed (an ACCESS_VIOLATION anywhere), so the crash
/// screen says what to change instead (issue #21: four runs on a 32 GB PC with no page file).
/// </summary>
public static class OutOfMemory
{
    /// <summary>How much of the log's end is read: the FATAL lines are its last ones.</summary>
    internal const int TailBytes = 64 * 1024;

    /// <summary>
    /// True when a game log in <paramref name="dataFolders"/>' <c>logs\</c> that was last written
    /// around <paramref name="crashTime"/> (two minutes before to ten after) ends with an
    /// out-of-memory FATAL line. Never throws.
    /// </summary>
    public static bool Detected(IEnumerable<string?> dataFolders, DateTimeOffset crashTime)
    {
        ArgumentNullException.ThrowIfNull(dataFolders);
        foreach (var folder in dataFolders.Where(f => f is { Length: > 0 }).Distinct(StringComparer.OrdinalIgnoreCase))
        {
            try
            {
                var logs = new DirectoryInfo(Path.Combine(folder!, "logs"));
                if (!logs.Exists)
                {
                    continue;
                }
                foreach (var log in logs.EnumerateFiles("mkw*.log"))
                {
                    var written = new DateTimeOffset(log.LastWriteTimeUtc, TimeSpan.Zero);
                    if (written >= crashTime.AddMinutes(-2) && written <= crashTime.AddMinutes(10) && InText(Tail(log.FullName)))
                    {
                        return true;
                    }
                }
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or System.Security.SecurityException)
            {
                // a folder that cannot be read says nothing
            }
        }
        return false;
    }

    /// <summary>A FATAL line of the runtime's that names running out of memory.</summary>
    internal static bool InText(string text) =>
        text.Split('\n').Any(line =>
        {
            var l = line.TrimStart();
            if (l.StartsWith("[host] ", StringComparison.Ordinal))
            {
                l = l[7..];
            }
            return l.StartsWith("FATAL:", StringComparison.Ordinal) && l.Contains("out of memory", StringComparison.OrdinalIgnoreCase);
        });

    private static string Tail(string path)
    {
        using var file = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
        var start = Math.Max(0, file.Length - TailBytes);
        file.Seek(start, SeekOrigin.Begin);
        var bytes = new byte[file.Length - start];
        file.ReadExactly(bytes);
        return Encoding.UTF8.GetString(bytes);
    }
}
