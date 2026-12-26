using System.Diagnostics;
using System.Runtime.InteropServices;

namespace ClawPal.Companion;

public sealed record ContextSwitchConfig(
    bool Enabled,
    int DebounceSeconds,
    bool DevEnabled, string DevApp,
    bool MeetingEnabled, string MeetingApp,
    bool GameEnabled, string GameApp,
    bool MusicEnabled, string MusicApp)
{
    public static ContextSwitchConfig From(Configuration config) => new(
        config.ContextSwitchEnabled,
        Math.Clamp(config.ContextDebounceSeconds, 1, 10),
        config.ContextDevEnabled, config.ContextDevApp,
        config.ContextMeetingEnabled, config.ContextMeetingApp,
        config.ContextGameEnabled, config.ContextGameApp,
        config.ContextMusicEnabled, config.ContextMusicApp);
}

public static class ContextSwitchContract
{
    private static readonly string[] DevProcesses =
    [
        "antigravity", "code", "cursor", "windsurf", "devenv", "rider64", "idea64", "pycharm64",
        "webstorm64", "clion64", "goland64", "windowsterminal", "powershell", "pwsh", "cmd", "wt",
        "codex", "claude"
    ];

    private static readonly string[] MeetingProcesses =
    [
        "wemeetapp", "zoom", "teams", "ms-teams", "feishu", "lark", "dingtalk", "discord", "skype", "slack"
    ];

    private static readonly string[] MusicProcesses =
    [
        "spotify", "cloudmusic", "qqmusic", "kugou", "kwmusic", "applemusic", "foobar2000", "musicbee", "lx-music-desktop"
    ];

    public static string? Resolve(string? foregroundProcess, bool gameActive, bool musicPlaying, ContextSwitchConfig config)
    {
        if (!config.Enabled) return null;
        string proc = (foregroundProcess ?? "").Trim().ToLowerInvariant();
        if (proc.EndsWith(".exe", StringComparison.Ordinal)) proc = proc[..^4];

        if (config.MeetingEnabled && proc.Length > 0 && MeetingProcesses.Contains(proc, StringComparer.Ordinal))
            return ValidApp(config.MeetingApp, "audio");
        if (config.GameEnabled && gameActive)
            return ValidApp(config.GameApp, "pc_monitor");
        if (config.DevEnabled && proc.Length > 0 && DevProcesses.Contains(proc, StringComparer.Ordinal))
            return ValidApp(config.DevApp, "antigravity");
        if (config.MusicEnabled && proc.Length > 0 && MusicProcesses.Contains(proc, StringComparer.Ordinal))
            return ValidApp(config.MusicApp, "music");
        if (config.MusicEnabled && musicPlaying && proc.Length == 0)
            return ValidApp(config.MusicApp, "music");
        return null;
    }

    private static string ValidApp(string value, string fallback) =>
        string.IsNullOrWhiteSpace(value) ? fallback : value.Trim().ToLowerInvariant();
}

public sealed class ContextSwitchTracker
{
    private string? pendingApp;
    private bool pendingClear;
    private long pendingSinceMs;
    private string? activeApp;
    private int seq;

    public string? ActiveApp => activeApp;
    public int Sequence => seq;

    public (string? App, int Seq) Sample(string? foregroundProcess, bool gameActive, bool musicPlaying, ContextSwitchConfig config, long nowMs)
    {
        if (!config.Enabled)
        {
            pendingApp = null;
            pendingClear = false;
            activeApp = null;
            return (null, seq);
        }
        long waitMs = Math.Clamp(config.DebounceSeconds, 1, 10) * 1000L;
        string? candidate = ContextSwitchContract.Resolve(foregroundProcess, gameActive, musicPlaying, config);
        if (candidate is null)
        {
            pendingApp = null;
            if (activeApp is null)
            {
                pendingClear = false;
                return (null, seq);
            }
            if (!pendingClear)
            {
                pendingClear = true;
                pendingSinceMs = nowMs;
                return (activeApp, seq);
            }
            if (nowMs - pendingSinceMs >= waitMs)
            {
                activeApp = null;
                pendingClear = false;
            }
            return (activeApp, seq);
        }
        pendingClear = false;
        if (candidate == activeApp)
        {
            pendingApp = null;
            return (activeApp, seq);
        }
        if (candidate != pendingApp)
        {
            pendingApp = candidate;
            pendingSinceMs = nowMs;
            return (activeApp, seq);
        }
        if (nowMs - pendingSinceMs >= waitMs)
        {
            activeApp = candidate;
            pendingApp = null;
            seq = seq == int.MaxValue ? 1 : seq + 1;
        }
        return (activeApp, seq);
    }

    [DllImport("user32.dll")]
    private static extern IntPtr GetForegroundWindow();

    [DllImport("user32.dll")]
    private static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);

    public static string ForegroundProcessName()
    {
        try
        {
            IntPtr hwnd = GetForegroundWindow();
            if (hwnd == IntPtr.Zero) return "";
            GetWindowThreadProcessId(hwnd, out uint pid);
            if (pid == 0) return "";
            using var proc = Process.GetProcessById((int)pid);
            return proc.ProcessName ?? "";
        }
        catch
        {
            return "";
        }
    }
}
