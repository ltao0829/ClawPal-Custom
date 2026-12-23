using System.ComponentModel;
using System.Diagnostics;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace ClawPal.Companion;

// Dual-track local integration for Gemini:
// 1. Optional opt-in Gemini CLI hooks in ~/.gemini/settings.json (--gemini-event)
//    that record sanitized session metadata under ~/.clawpal/gemini (no prompts or secrets).
// 2. Read-only process detection for Google Gemini Desktop.
internal static class GeminiBridge
{
    internal static string GeminiDirectory => Path.Combine(WindowsFolders.Profile, ".gemini");
    internal static string DirectoryPath => Path.Combine(Configuration.DirectoryPath, "gemini");
    private static readonly string[] Events = ["SessionStart", "BeforeAgent", "BeforeTool", "AfterTool", "AfterAgent", "Notification", "SessionEnd"];

    internal static string Status => Installed ? L.Text("gemini_link_ready") : L.Text("gemini_link_missing");
    internal static bool Installed => IsInstalledAt(GeminiDirectory);

    internal static bool IsInstalledAt(string geminiDirectory)
    {
        try
        {
            string path = Path.Combine(geminiDirectory, "settings.json");
            if (!File.Exists(path)) return false;
            var settings = JsonNode.Parse(File.ReadAllText(path)) as JsonObject;
            if (settings?["hooks"] is not JsonObject hooks) return false;
            foreach (string name in Events)
            {
                if (hooks[name] is not JsonArray entries) continue;
                foreach (var entry in entries)
                {
                    if (entry?["hooks"] is not JsonArray actions) continue;
                    foreach (var action in actions)
                    {
                        if (action?["command"]?.GetValue<string>()?.Contains("--gemini-event", StringComparison.Ordinal) == true)
                            return true;
                    }
                }
            }
            return false;
        }
        catch { return false; }
    }

    internal static void Install()
    {
        if (!File.Exists(Startup.InstalledPath)) throw new IOException(L.Text("gemini_install_first"));
        InstallAt(GeminiDirectory, DirectoryPath, Startup.InstalledPath);
    }

    internal static void InstallAt(string geminiDirectory, string bridgeDirectory, string executable)
    {
        Directory.CreateDirectory(geminiDirectory);
        Directory.CreateDirectory(bridgeDirectory);
        string path = Path.Combine(geminiDirectory, "settings.json");
        string original = File.Exists(path) ? File.ReadAllText(path) : "{}";
        if (original.Length > 1_048_576) throw new IOException(L.Text("gemini_settings_invalid"));
        var settings = JsonNode.Parse(original) as JsonObject ?? throw new IOException(L.Text("gemini_settings_invalid"));
        string? bash = FindBash();
        string command = bash is null
            ? "& '" + executable.Replace("'", "''") + "' --gemini-event"
            : "'" + executable.Replace('\\', '/').Replace("'", "'\"'\"'") + "' --gemini-event";

        if (settings["hooks"] is not null && settings["hooks"] is not JsonObject)
            throw new IOException(L.Text("gemini_settings_invalid"));
        var hooks = settings["hooks"] as JsonObject ?? new JsonObject();
        settings["hooks"] = null;
        settings["hooks"] = hooks;
        foreach (string name in Events)
        {
            if (hooks[name] is not null && hooks[name] is not JsonArray)
                throw new IOException(L.Text("gemini_settings_invalid"));
            var entries = hooks[name] as JsonArray ?? new JsonArray();
            hooks[name] = null;
            hooks[name] = entries;
            RemoveOurHooks(entries);
            entries.Add(new JsonObject
            {
                ["hooks"] = new JsonArray(new JsonObject
                {
                    ["type"] = "command",
                    ["command"] = command,
                    ["timeout"] = 3000
                })
            });
        }
        string updated = settings.ToJsonString(new JsonSerializerOptions { WriteIndented = true });
        if (updated == original) return;
        string backupPath = Path.Combine(bridgeDirectory, "settings-before-clawpal.json");
        if (File.Exists(path) && !File.Exists(backupPath)) File.Copy(path, backupPath);
        if (File.Exists(path) && File.ReadAllText(path) != original) throw new IOException(L.Text("gemini_settings_changed"));
        ClaudeBridge.AtomicWrite(path, updated);
    }

    internal static void Uninstall() => UninstallAt(GeminiDirectory);

    internal static void UninstallAt(string geminiDirectory)
    {
        string path = Path.Combine(geminiDirectory, "settings.json");
        if (!File.Exists(path)) return;
        string original = File.ReadAllText(path);
        if (original.Length > 1_048_576) throw new IOException(L.Text("gemini_settings_invalid"));
        var settings = JsonNode.Parse(original) as JsonObject ?? throw new IOException(L.Text("gemini_settings_invalid"));
        if (settings["hooks"] is JsonObject hooks)
        {
            foreach (string name in Events)
            {
                if (hooks[name] is not JsonArray entries) continue;
                RemoveOurHooks(entries);
                if (entries.Count == 0) hooks.Remove(name);
            }
            if (hooks.Count == 0) settings.Remove("hooks");
        }
        string updated = settings.ToJsonString(new JsonSerializerOptions { WriteIndented = true });
        if (updated != original)
        {
            if (File.ReadAllText(path) != original) throw new IOException(L.Text("gemini_settings_changed"));
            ClaudeBridge.AtomicWrite(path, updated);
        }
    }

    private static void RemoveOurHooks(JsonArray entries)
    {
        for (int i = entries.Count - 1; i >= 0; i--)
        {
            if (entries[i]?["hooks"] is not JsonArray actions) continue;
            for (int j = actions.Count - 1; j >= 0; j--)
            {
                if (actions[j]?["command"]?.GetValue<string>()?.Contains("--gemini-event", StringComparison.Ordinal) == true)
                    actions.RemoveAt(j);
            }
            if (actions.Count == 0) entries.RemoveAt(i);
        }
    }

    internal static int Receive()
    {
        try
        {
            using var stream = Console.OpenStandardInput();
            using var reader = new StreamReader(stream, Encoding.UTF8);
            var buffer = new char[4096];
            var text = new StringBuilder();
            int count;
            while ((count = reader.Read(buffer, 0, buffer.Length)) > 0)
            {
                if (text.Length + count > 1_048_576) return 0;
                text.Append(buffer, 0, count);
            }
            using var json = JsonDocument.Parse(text.ToString());
            if (Configuration.Load(recover: false).DisplaySettings?.Enabled(DisplayApps.Gemini) != false)
                Store(json.RootElement);
        }
        catch { /* Monitoring failure must never interrupt a Gemini CLI session. */ }
        return 0;
    }

    private static void Store(JsonElement root)
    {
        var id = CodexContract.String(root, "session_id") ?? CodexContract.String(root, "sessionId");
        if (id is null || id.Length == 0 || id.Length > 128 || !id.All(c => char.IsAsciiLetterOrDigit(c) || c is '-' or '_')) return;
        Directory.CreateDirectory(DirectoryPath);
        string key = Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(id))).ToLowerInvariant();
        using var mutex = new Mutex(false, @"Local\ClawPal.Gemini." + key);
        bool acquired = false;
        try
        {
            try { acquired = mutex.WaitOne(500); } catch (AbandonedMutexException) { acquired = true; }
            if (!acquired) return;
            string path = Path.Combine(DirectoryPath, key + ".session.json");
            GeminiSession? previous = null;
            if (File.Exists(path) && new FileInfo(path).Length < 16384)
                try { previous = JsonSerializer.Deserialize<GeminiSession>(File.ReadAllText(path)); } catch (JsonException) { }
            var owner = OwnerProcess();
            var value = ExternalAgentContract.ObserveGeminiHook(root, previous, DateTimeOffset.UtcNow, owner.Id, owner.Started);
            if (value is not null) ClaudeBridge.AtomicWrite(path, JsonSerializer.Serialize(value));
        }
        finally { if (acquired) mutex.ReleaseMutex(); }
    }

    internal static List<GeminiSession> ReadSessions()
    {
        var rows = new List<GeminiSession>();
        if (!Directory.Exists(DirectoryPath)) return rows;
        foreach (var file in new DirectoryInfo(DirectoryPath).EnumerateFiles("*.session.json").OrderByDescending(f => f.LastWriteTimeUtc).Take(64))
        {
            if (file.Length > 16384) continue;
            if (file.LastWriteTimeUtc < DateTime.UtcNow.AddDays(-2)) { try { file.Delete(); } catch (IOException) { } continue; }
            try
            {
                var session = JsonSerializer.Deserialize<GeminiSession>(File.ReadAllText(file.FullName));
                if (session is not null) rows.Add(session);
            }
            catch (JsonException) { }
            catch (IOException) { }
        }
        return rows;
    }

    internal static bool IsAlive(GeminiSession session)
    {
        if (session.ProcessId <= 0) return DateTimeOffset.UtcNow - session.Seen < TimeSpan.FromSeconds(90);
        try
        {
            using var p = Process.GetProcessById(session.ProcessId);
            return !p.HasExited && p.StartTime.ToUniversalTime().Ticks == session.ProcessStarted;
        }
        catch { return false; }
    }

    private static (int Id, long Started) OwnerProcess()
    {
        try
        {
            int id = Environment.ProcessId;
            for (int depth = 0; depth < 8; depth++)
            {
                using var p = Process.GetProcessById(id);
                if (depth > 0 && (p.ProcessName.Equals("gemini", StringComparison.OrdinalIgnoreCase) || p.ProcessName.Equals("node", StringComparison.OrdinalIgnoreCase)))
                    return (p.Id, p.StartTime.ToUniversalTime().Ticks);
                id = ClaudeBridge.ParentProcessId(p);
                if (id <= 0) break;
            }
        }
        catch { }
        return (0, 0);
    }

    private static string? FindBash()
    {
        foreach (string root in new[] { Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles), Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData) })
        {
            string candidate = Path.Combine(root, root.EndsWith("Local", StringComparison.OrdinalIgnoreCase) ? "Programs/Git/bin/bash.exe" : "Git/bin/bash.exe");
            if (File.Exists(candidate)) return candidate;
        }
        foreach (string directory in (Environment.GetEnvironmentVariable("PATH") ?? "").Split(Path.PathSeparator))
        {
            try
            {
                string path = Path.Combine(directory, "bash.exe");
                if (File.Exists(path) && !path.StartsWith(Environment.GetFolderPath(Environment.SpecialFolder.Windows), StringComparison.OrdinalIgnoreCase))
                    return path;
            }
            catch (ArgumentException) { }
        }
        return null;
    }
}

internal sealed class GeminiMonitor
{
    internal static GeminiMonitor? Current { get; set; }
    internal Func<bool> Enabled { get; init; } = () => true;
    internal ExternalAgentStats Snapshot => Volatile.Read(ref snapshot);
    private ExternalAgentStats snapshot = ExternalAgentStats.Empty(false, "closed");

    internal static bool IsDesktopRunning()
    {
        try
        {
            using var self = Process.GetCurrentProcess();
            var processes = Process.GetProcessesByName("Gemini");
            try
            {
                return processes.Any(p =>
                {
                    try { return p.SessionId == self.SessionId; }
                    catch (Exception error) when (error is Win32Exception or InvalidOperationException) { return false; }
                });
            }
            finally { foreach (var p in processes) p.Dispose(); }
        }
        catch (Exception error) when (error is Win32Exception or InvalidOperationException or UnauthorizedAccessException)
        {
            return false;
        }
    }

    internal ExternalAgentStats Refresh(DateTimeOffset? nowOverride = null)
    {
        var now = nowOverride ?? DateTimeOffset.UtcNow;
        bool desktop = IsDesktopRunning();
        var sessions = GeminiBridge.ReadSessions();
        var stats = ExternalAgentContract.BuildGeminiStats(desktop, sessions, now, GeminiBridge.IsAlive);
        Volatile.Write(ref snapshot, stats);
        return stats;
    }

    internal async Task RunAsync(CancellationToken cancellationToken)
    {
        bool loggedError = false;
        while (!cancellationToken.IsCancellationRequested)
        {
            try
            {
                if (Enabled())
                {
                    Refresh();
                    loggedError = false;
                }
                else
                {
                    Volatile.Write(ref snapshot, ExternalAgentStats.Empty(false, "closed"));
                }
            }
            catch (Exception error) when (error is not OperationCanceledException)
            {
                if (!loggedError)
                {
                    Log.Write("Gemini monitor unavailable: " + error.GetType().Name);
                    loggedError = true;
                }
                Volatile.Write(ref snapshot, ExternalAgentStats.Empty(false, "error") with { Stale = true });
            }
            try { await Task.Delay(3000, cancellationToken); }
            catch (OperationCanceledException) { break; }
        }
    }
}
