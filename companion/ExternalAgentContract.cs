using System.Globalization;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace ClawPal.Companion;

// Shared wire shape for external agent integrations (Antigravity, Gemini) sent under
// their own keys in telemetry Extensions (PcStats.Sections).
public sealed record ExternalUsageGroup(
    string Name,
    CodexWindow Primary,
    CodexWindow Secondary);

public sealed record ExternalAgentUsage(
    bool Available,
    bool Stale,
    string Status,
    long AgeS,
    IReadOnlyList<ExternalUsageGroup> Groups)
{
    public static ExternalAgentUsage Empty(string status) =>
        new(false, false, status, 0, []);
}

public sealed record ExternalAgentStats(
    bool Running,
    bool Available,
    bool Stale,
    string Status,
    long AgeS,
    int WorkingCount,
    int TotalCount,
    IReadOnlyList<CodexActivityItem> Items,
    [property: JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingNull)] ExternalAgentUsage? Usage = null)
{
    public static ExternalAgentStats Empty(bool running, string status) =>
        new(running, false, false, status, 0, 0, 0, []);
}

public sealed record AntigravityRow(
    string ConversationId,
    string Title,
    string WorkspaceUris,
    string Status,
    int NotFullyIdle,
    int Killed,
    string LastModifiedTime);

public sealed record GeminiSession(
    string Id,
    string Title,
    string Project,
    string State,
    DateTimeOffset Seen,
    DateTimeOffset ActivityAt,
    int ProcessId,
    long ProcessStarted,
    bool Ended);

public static class ExternalAgentContract
{
    public const int MaxItems = 3;
    public const int MaxUsageGroups = 2;
    public const int MaxTitleBytes = 63;
    public const int MaxProjectBytes = 31;

    public static string ParseWorkspaceProject(string? workspaceUris)
    {
        if (string.IsNullOrWhiteSpace(workspaceUris)) return "";
        string? first = null;
        try
        {
            if (workspaceUris.TrimStart().StartsWith('['))
            {
                using var doc = JsonDocument.Parse(workspaceUris);
                if (doc.RootElement.ValueKind == JsonValueKind.Array)
                {
                    foreach (var el in doc.RootElement.EnumerateArray())
                    {
                        if (el.ValueKind == JsonValueKind.String && !string.IsNullOrWhiteSpace(el.GetString()))
                        {
                            first = el.GetString();
                            break;
                        }
                    }
                }
            }
            else
            {
                first = workspaceUris;
            }
        }
        catch (JsonException)
        {
            return "";
        }
        if (string.IsNullOrWhiteSpace(first)) return "";
        string path = first;
        if (Uri.TryCreate(first, UriKind.Absolute, out var uri) && uri.IsFile)
            path = uri.LocalPath;
        else if (path.StartsWith("file:///", StringComparison.OrdinalIgnoreCase))
            path = Uri.UnescapeDataString(path[8..]);
        else
            path = Uri.UnescapeDataString(path);
        var segment = path.Replace('\\', '/').TrimEnd('/').Split('/', StringSplitOptions.RemoveEmptyEntries).LastOrDefault() ?? "";
        return MusicContract.LimitText(segment, MaxProjectBytes);
    }

    public static DateTimeOffset? ParseTimestamp(string? raw)
    {
        if (string.IsNullOrWhiteSpace(raw)) return null;
        if (DateTimeOffset.TryParse(raw, CultureInfo.InvariantCulture, DateTimeStyles.AssumeUniversal | DateTimeStyles.AdjustToUniversal, out var parsed))
            return parsed;
        return null;
    }

    public static string MapAntigravityState(string? status, int notFullyIdle, int killed, long ageS)
    {
        if (killed != 0) return "interrupted";
        string upper = (status ?? "").ToUpperInvariant();
        if (upper.Contains("WAIT", StringComparison.Ordinal))
            return ageS > 1800 ? "unknown" : "waiting";
        if (upper.Contains("RUN", StringComparison.Ordinal) || upper.Contains("WORK", StringComparison.Ordinal) || notFullyIdle != 0)
            return ageS > 180 ? "unknown" : "working";
        if (upper.Contains("IDLE", StringComparison.Ordinal) || upper.Contains("DONE", StringComparison.Ordinal) || upper.Contains("COMPLETE", StringComparison.Ordinal))
            return "completed";
        return ageS <= 120 ? "recent" : "unknown";
    }

    public static ExternalAgentStats BuildAntigravityStats(
        bool running,
        IReadOnlyList<AntigravityRow> rows,
        DateTimeOffset now,
        DateTimeOffset? latestPresenceUtc = null)
    {
        if (rows.Count == 0)
            return ExternalAgentStats.Empty(running, running ? "waiting" : "closed");

        var items = new List<CodexActivityItem>(rows.Count);
        long newestAge = long.MaxValue;
        foreach (var row in rows)
        {
            var modified = ParseTimestamp(row.LastModifiedTime);
            long age = modified is null ? 31536000 : ActivityContract.Age(modified.Value, now);
            if (age < newestAge) newestAge = age;
            string title = MusicContract.LimitText(row.Title, MaxTitleBytes);
            string project = ParseWorkspaceProject(row.WorkspaceUris);
            string state = MapAntigravityState(row.Status, row.NotFullyIdle, row.Killed, age);
            items.Add(new CodexActivityItem(title, project, state, age));
        }

        if (latestPresenceUtc is not null)
        {
            long presenceAge = ActivityContract.Age(latestPresenceUtc.Value, now);
            if (presenceAge < newestAge) newestAge = presenceAge;
        }
        if (newestAge == long.MaxValue) newestAge = 0;

        int working = items.Count(i => i.State == "working");
        var top = items
            .OrderByDescending(i => i.State == "waiting" ? 2 : i.State == "working" ? 1 : 0)
            .ThenBy(i => i.AgeS)
            .Take(MaxItems)
            .ToArray();

        string overall = !running ? "closed" : working > 0 ? "local" : "idle";
        bool stale = !running || newestAge > 300;
        return new ExternalAgentStats(running, true, stale, overall, newestAge, working, rows.Count, top);
    }

    public static GeminiSession? ObserveGeminiHook(
        JsonElement root,
        GeminiSession? prior,
        DateTimeOffset now,
        int processId = 0,
        long processStarted = 0)
    {
        var id = CodexContract.String(root, "session_id") ?? CodexContract.String(root, "sessionId");
        if (id is null || id.Length == 0 || id.Length > 128 || !id.All(c => char.IsAsciiLetterOrDigit(c) || c is '-' or '_'))
            return null;
        if (prior?.Id != id) prior = null;
        string kind = CodexContract.String(root, "hook_event_name") ?? CodexContract.String(root, "event") ?? "";
        string? state = kind switch
        {
            "SessionStart" => "recent",
            "BeforeAgent" or "BeforeTool" or "AfterTool" or "UserPromptSubmit" or "PreToolUse" or "PostToolUse" => "working",
            "PermissionRequest" => "waiting",
            "AfterAgent" or "Stop" => "completed",
            "StopFailure" or "SessionEnd" => "interrupted",
            "Notification" when (CodexContract.String(root, "notification_type") ?? CodexContract.String(root, "type")) is "permission_prompt" or "elicitation_dialog" or "ToolPermission" => "waiting",
            "Notification" when (CodexContract.String(root, "notification_type") ?? CodexContract.String(root, "type")) is "idle_prompt" => "completed",
            _ => null
        };
        if (state is null) return null;
        var title = MusicContract.LimitText(
            CodexContract.String(root, "session_name") ?? CodexContract.String(root, "title") ?? prior?.Title ?? "",
            MaxTitleBytes);
        var cwd = CodexContract.String(root, "cwd") ?? "";
        if (CodexContract.Object(root, "workspace", out var workspace))
            cwd = CodexContract.String(workspace, "project_dir") ?? cwd;
        string project = MusicContract.LimitText(
            cwd.Replace('\\', '/').TrimEnd('/').Split('/', StringSplitOptions.RemoveEmptyEntries).LastOrDefault() ?? "",
            MaxProjectBytes);
        if (project.Length == 0) project = prior?.Project ?? "";
        return new GeminiSession(
            id,
            title,
            project,
            state,
            now,
            now,
            processId > 0 ? processId : prior?.ProcessId ?? 0,
            processId > 0 ? processStarted : prior?.ProcessStarted ?? 0,
            kind == "SessionEnd");
    }

    public static ExternalAgentStats BuildGeminiStats(
        bool desktopRunning,
        IEnumerable<GeminiSession> source,
        DateTimeOffset now,
        Func<GeminiSession, bool> alive)
    {
        var sessions = source
            .Where(s => s.Seen <= now.AddMinutes(1) && s.Seen > now.AddHours(-24))
            .OrderByDescending(s => s.Seen)
            .Take(32)
            .ToArray();
        var live = sessions.Where(s => !s.Ended && alive(s)).ToArray();
        bool running = desktopRunning || live.Length > 0;
        var items = sessions
            .OrderByDescending(s => !s.Ended && alive(s))
            .ThenByDescending(s => s.ActivityAt)
            .Select(s =>
            {
                long age = ActivityContract.Age(s.ActivityAt, now);
                string state = s.State;
                if ((state == "working" && age > 120) || (state == "waiting" && age > 1800) || (state is "working" or "waiting" && (s.Ended || !alive(s))))
                    state = "unknown";
                return new CodexActivityItem(s.Title, s.Project, state, age);
            })
            .ToArray();
        int working = items.Count(i => i.State == "working");
        long newestAge = items.Length > 0 ? items.Min(i => i.AgeS) : 0;
        bool available = sessions.Length > 0;
        string status = live.Length > 0 ? "local" : desktopRunning ? "desktop" : available ? "closed" : "closed";
        bool stale = !running && available;
        return new ExternalAgentStats(running, available, stale, status, newestAge, working, sessions.Length, items.Take(MaxItems).ToArray());
    }

    public static int ParseWindowMinutes(string? raw)
    {
        if (string.IsNullOrWhiteSpace(raw)) return 0;
        string s = raw.Trim().ToLowerInvariant();
        if (s == "5h") return 300;
        if (s is "weekly" or "week" or "7d") return 10080;
        if (s is "daily" or "day" or "1d" or "24h") return 1440;
        if (s is "hourly" or "hour" or "1h") return 60;
        if (s.Length >= 2 && int.TryParse(s[..^1], NumberStyles.None, CultureInfo.InvariantCulture, out int n) && n > 0)
        {
            long mins = s[^1] switch
            {
                'h' => (long)n * 60,
                'd' => (long)n * 1440,
                'w' => (long)n * 10080,
                'm' => n,
                _ => 0
            };
            return mins is > 0 and <= 525600 ? (int)mins : 0;
        }
        return 0;
    }

    // Reduces `agy usage --json` strictly in memory. Never persists raw payloads or account identifiers.
    public static ExternalAgentUsage ParseAntigravityUsage(JsonElement root, TimeZoneInfo? zone = null)
    {
        if (!CodexContract.Object(root, "command", out var cmd) ||
            !CodexContract.Object(cmd, "data", out var data) ||
            !data.TryGetProperty("groups", out var groupsEl) ||
            groupsEl.ValueKind != JsonValueKind.Array)
        {
            return ExternalAgentUsage.Empty("no_limits");
        }
        var tz = zone ?? TimeZoneInfo.Local;
        var parsed = new List<ExternalUsageGroup>();
        foreach (var groupEl in groupsEl.EnumerateArray())
        {
            if (groupEl.ValueKind != JsonValueKind.Object) continue;
            string name = MusicContract.LimitText(CodexContract.String(groupEl, "name"), 31);
            if (!groupEl.TryGetProperty("buckets", out var bucketsEl) || bucketsEl.ValueKind != JsonValueKind.Array) continue;
            var windows = new List<CodexWindow>();
            foreach (var bucket in bucketsEl.EnumerateArray())
            {
                if (bucket.ValueKind != JsonValueKind.Object) continue;
                if (!bucket.TryGetProperty("remaining_fraction", out var fracEl) ||
                    fracEl.ValueKind != JsonValueKind.Number ||
                    !fracEl.TryGetDouble(out double fraction) ||
                    !double.IsFinite(fraction)) continue;
                double remaining = Math.Round(Math.Clamp(fraction, 0.0, 1.0) * 100.0, 1);
                int minutes = ParseWindowMinutes(CodexContract.String(bucket, "window"));
                long resetAt = 0;
                string resetText = "";
                var parsedTime = ParseTimestamp(CodexContract.String(bucket, "reset_time"));
                if (parsedTime is not null)
                {
                    long seconds = parsedTime.Value.ToUnixTimeSeconds();
                    if (seconds is > 0 and <= uint.MaxValue)
                    {
                        resetAt = seconds;
                        try { resetText = TimeZoneInfo.ConvertTime(parsedTime.Value, tz).ToString("ddd d MMM, HH:mm", CultureInfo.InvariantCulture); }
                        catch (ArgumentException) { }
                    }
                }
                windows.Add(new CodexWindow(true, remaining, minutes, MusicContract.LimitText(resetText, 47), resetAt));
            }
            if (windows.Count == 0) continue;
            var orderedWin = windows
                .OrderBy(w => w.WindowMinutes > 0 ? 0 : 1)
                .ThenBy(w => w.WindowMinutes)
                .ToArray();
            var primary = orderedWin[0];
            var secondary = orderedWin.Length > 1 ? orderedWin[1] : CodexWindow.Empty;
            parsed.Add(new ExternalUsageGroup(name, primary, secondary));
        }
        var ordered = parsed
            .OrderByDescending(g => g.Name.Contains("Gemini", StringComparison.OrdinalIgnoreCase))
            .Take(MaxUsageGroups)
            .ToArray();
        return ordered.Length > 0
            ? new ExternalAgentUsage(true, false, "live", 0, ordered)
            : ExternalAgentUsage.Empty("no_limits");
    }
}
