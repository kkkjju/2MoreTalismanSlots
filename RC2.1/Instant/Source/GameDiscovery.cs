// SPDX-License-Identifier: GPL-3.0-or-later
#nullable enable
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using Microsoft.Win32;

// Discovery only. The installer must still verify its input hashes before use.
internal static class GameDiscovery
{
    private const string AppId = "1245620";
    private const int LibraryLimit = 64;
    private static readonly StringComparer Same = StringComparer.OrdinalIgnoreCase;
    private static readonly string[] Required = { "eldenring.exe", "Data0.bhd", "Data0.bdt", "regulation.bin" };

    internal static string[] Find()
    {
        var roots = new List<string>();
        var libraries = new List<string>();
        var matches = new List<string>();
        static void Add(List<string> list, string path)
        {
            if (path.Length != 0 && !list.Contains(path, Same)) list.Add(path);
        }

        Add(roots, LocalFolder(RegistryPath(RegistryHive.CurrentUser, RegistryView.Default,
            @"Software\Valve\Steam", "SteamPath")));
        foreach (var view in new[] { RegistryView.Registry32, RegistryView.Registry64 })
        {
            Add(roots, LocalFolder(RegistryPath(RegistryHive.LocalMachine, view,
                @"Software\Valve\Steam", "InstallPath")));
            Add(matches, Normalize(RegistryPath(RegistryHive.LocalMachine, view,
                @"Software\Microsoft\Windows\CurrentVersion\Uninstall\Steam App " + AppId, "InstallLocation")));
        }
        foreach (var special in new[] { Environment.SpecialFolder.ProgramFilesX86, Environment.SpecialFolder.ProgramFiles })
            Add(roots, LocalFolder(Path.Combine(Environment.GetFolderPath(special), "Steam")));

        libraries.AddRange(roots);
        foreach (var root in roots)
        foreach (var sub in new[] { "steamapps", "config" })
        {
            if (libraries.Count >= LibraryLimit) break;
            var dir = LocalFolder(Path.Combine(root, sub));
            foreach (var (key, value) in Pairs(dir, "libraryfolders.vdf"))
            {
                // Current VDF uses "path". Legacy Steam used numbered library keys.
                if (Same.Equals(key, "path") || uint.TryParse(key, out _))
                    Add(libraries, LocalFolder(value));
                if (libraries.Count >= LibraryLimit) break;
            }
        }
        foreach (var library in libraries)
            Add(matches, InLibrary(Path.Combine(library, "steamapps")));
        return matches.ToArray();
    }

    // Returns an empty string on invalid, unavailable or incomplete input.
    internal static string Normalize(string path)
    {
        if (string.IsNullOrWhiteSpace(path)) return "";
        path = path.Trim().Trim('"').Replace('/', '\\');
        if (path.EndsWith(@"\eldenring.exe", StringComparison.OrdinalIgnoreCase))
            path = path[..^"eldenring.exe".Length];
        string dir = LocalFolder(path);
        if (dir.Length == 0) return "";
        foreach (var candidate in new[] { dir, Path.Combine(dir, "Game") })
        {
            string game = LocalFolder(candidate);
            if (game.Length != 0 && Required.All(name => RegularFile(game, name))) return game;
        }
        if (Same.Equals(Path.GetFileName(dir), "common"))
            return InLibrary(Path.GetDirectoryName(dir) ?? "");
        return InLibrary(Same.Equals(Path.GetFileName(dir), "steamapps") ? dir : Path.Combine(dir, "steamapps"));
    }

    private static string InLibrary(string apps)
    {
        apps = LocalFolder(apps);
        if (apps.Length == 0) return "";
        var fields = Pairs(apps, "appmanifest_" + AppId + ".acf");
        string name = "ELDEN RING";
        if (fields.Any(kv => Same.Equals(kv.Key, "appid") && kv.Value == AppId))
        {
            var install = fields.FirstOrDefault(kv => Same.Equals(kv.Key, "installdir")).Value;
            if (!string.IsNullOrEmpty(install) && SafeSegment(install)) name = install;
        }
        foreach (var folder in new[] { name, "ELDEN RING" }.Distinct(Same))
        {
            string game = LocalFolder(Path.Combine(apps, "common", folder, "Game"));
            if (game.Length != 0 && Required.All(file => RegularFile(game, file))) return game;
        }
        return "";
    }

    private static string RegistryPath(RegistryHive hive, RegistryView view, string path, string value)
    {
        try
        {
            using var root = RegistryKey.OpenBaseKey(hive, view);
            using var key = root.OpenSubKey(path, writable: false);
            return key?.GetValue(value, null, RegistryValueOptions.DoNotExpandEnvironmentNames) as string ?? "";
        }
        catch (Exception e) when (Unavailable(e)) { return ""; }
    }

    private static bool SafeSegment(string s) =>
        s.Length is > 0 and <= 255 && !s.EndsWith('.') && !s.EndsWith(' ') &&
        s.IndexOfAny(Path.GetInvalidFileNameChars()) < 0;

    private static string LocalFolder(string? input)
    {
        if (string.IsNullOrWhiteSpace(input) || input.Length > 2048) return "";
        string path = input.Replace('/', '\\');
        if (path.Length < 3 || !char.IsAsciiLetter(path[0]) || path[1] != ':' || path[2] != '\\') return "";
        try
        {
            var drive = new DriveInfo(path[..3]);
            if (drive.DriveType is not (DriveType.Fixed or DriveType.Removable)) return "";
            string current = drive.Name;
            var parts = path[3..].Split('\\', StringSplitOptions.RemoveEmptyEntries);
            if (parts.Length > 48) return "";
            foreach (string part in parts)
            {
                if (!SafeSegment(part)) return "";
                current = Path.Combine(current, part);
                // Check each ancestor before accessing the next one, including VDF-provided paths.
                var attributes = File.GetAttributes(current);
                if ((attributes & (FileAttributes.Directory | FileAttributes.ReparsePoint)) != FileAttributes.Directory)
                    return "";
            }
            return current;
        }
        catch (Exception e) when (Unavailable(e)) { return ""; }
    }

    private static bool RegularFile(string dir, string name)
    {
        if (dir.Length == 0) return false;
        try
        {
            return (File.GetAttributes(Path.Combine(dir, name)) &
                (FileAttributes.Directory | FileAttributes.ReparsePoint)) == 0;
        }
        catch (Exception e) when (Unavailable(e)) { return false; }
    }

    // Steam writes one quoted key/value pair per line. Ignore unrecognised syntax and allow manual selection.
    private static List<(string Key, string Value)> Pairs(string dir, string name)
    {
        var result = new List<(string, string)>();
        if (!RegularFile(dir, name)) return result;
        try
        {
            using var file = File.Open(Path.Combine(dir, name), FileMode.Open, FileAccess.Read, FileShare.Read);
            if (file.Length > 2 * 1024 * 1024) return result;
            using var reader = new StreamReader(file);
            while (result.Count < 16384 && reader.ReadLine() is string line)
            {
                if (line.Length > 4096) continue;
                string[] tokens = line.Split('"');
                if (tokens.Length != 5 || !string.IsNullOrWhiteSpace(tokens[0]) ||
                    !string.IsNullOrWhiteSpace(tokens[2]) || !string.IsNullOrWhiteSpace(tokens[4])) continue;
                result.Add((tokens[1], tokens[3].Replace(@"\\", @"\")));
            }
        }
        catch (Exception e) when (Unavailable(e)) { result.Clear(); }
        return result;
    }

    private static bool Unavailable(Exception e) =>
        e is IOException or UnauthorizedAccessException or System.Security.SecurityException
            or ArgumentException or NotSupportedException;
}
