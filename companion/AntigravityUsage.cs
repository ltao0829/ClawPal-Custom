using System.ComponentModel;
using System.Diagnostics;
using System.Text;
using System.Text.Json;

namespace ClawPal.Companion;

// Gentle, low-frequency account quota reader backed strictly by the unmodified official
// `agy usage --json` CLI command. Never reads OAuth tokens, daemon hub files, or logs
// raw CLI stdout/stderr. Runs independently from the 1-second AntigravityMonitor worker.
internal sealed class AntigravityUsage : IDisposable
{
    private const int TimeoutSeconds = 25;
    internal static AntigravityUsage? Current { get; set; }
    internal Func<bool> Enabled { get; init; } = () => true;
    internal Func<bool> IsRunning { get; init; } = () => false;
    internal event Action? Changed;
    internal string DiagnosticError { get; private set; } = "";

    private readonly object gate = new();
    private readonly SemaphoreSlim refreshNudge = new(0, 1);
    private ExternalAgentUsage value = ExternalAgentUsage.Empty("waiting");
    private long capturedAt;
    private bool refreshFailed;

    internal ExternalAgentUsage Snapshot
    {
        get
        {
            lock (gate)
            {
                long age = capturedAt == 0 ? 0 : (long)Math.Clamp(Stopwatch.GetElapsedTime(capturedAt).TotalSeconds, 0, 31536000);
                bool stale = value.Available && (refreshFailed || age > 300);
                return value with { AgeS = age, Stale = stale, Status = stale ? "cached" : value.Status };
            }
        }
    }

    internal void RequestRefresh()
    {
        try { if (refreshNudge.CurrentCount == 0) refreshNudge.Release(); }
        catch (SemaphoreFullException) { }
    }

    internal static string? FindCliPath()
    {
        var candidates = new List<string>();
        string localAppData = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        if (localAppData.Length > 0) candidates.Add(Path.Combine(localAppData, "agy", "bin", "agy.exe"));
        string profile = WindowsFolders.Profile;
        if (profile.Length > 0) candidates.Add(Path.Combine(profile, ".local", "bin", "agy.exe"));
        foreach (var path in candidates)
            if (File.Exists(path)) return path;

        string windowsDir = Environment.GetFolderPath(Environment.SpecialFolder.Windows);
        foreach (string dir in (Environment.GetEnvironmentVariable("PATH") ?? "").Split(Path.PathSeparator))
        {
            if (string.IsNullOrWhiteSpace(dir)) continue;
            try
            {
                if (windowsDir.Length > 0 && dir.StartsWith(windowsDir, StringComparison.OrdinalIgnoreCase)) continue;
                foreach (string name in new[] { "agy.exe", "agy.cmd" })
                {
                    string candidate = Path.Combine(dir, name);
                    if (File.Exists(candidate)) return candidate;
                }
            }
            catch (ArgumentException) { }
        }
        return null;
    }

    private void Publish(ExternalAgentUsage next, bool failed, bool hasCapture)
    {
        bool changed;
        lock (gate)
        {
            var prev = value;
            value = next;
            refreshFailed = failed;
            if (hasCapture) capturedAt = Stopwatch.GetTimestamp();
            else if (next.Status is "sign_in" or "cli_missing") capturedAt = 0;
            changed = HasMeaningfulChange(prev, next);
        }
        if (changed) Changed?.Invoke();
    }

    private static bool HasMeaningfulChange(ExternalAgentUsage a, ExternalAgentUsage b)
    {
        if (a.Available != b.Available || a.Status != b.Status || a.Groups.Count != b.Groups.Count) return true;
        for (int i = 0; i < a.Groups.Count; i++)
        {
            var ga = a.Groups[i];
            var gb = b.Groups[i];
            if (ga.Name != gb.Name ||
                ga.Primary.Available != gb.Primary.Available ||
                Math.Abs(ga.Primary.RemainingPercent - gb.Primary.RemainingPercent) >= 0.1 ||
                ga.Primary.ResetsAt != gb.Primary.ResetsAt ||
                ga.Secondary.Available != gb.Secondary.Available ||
                Math.Abs(ga.Secondary.RemainingPercent - gb.Secondary.RemainingPercent) >= 0.1 ||
                ga.Secondary.ResetsAt != gb.Secondary.ResetsAt) return true;
        }
        return false;
    }

    private async Task<bool> PollOnceAsync(CancellationToken cancellationToken)
    {
        string? cli = FindCliPath();
        if (cli is null)
        {
            DiagnosticError = "cli_missing";
            Publish(ExternalAgentUsage.Empty("cli_missing"), failed: true, hasCapture: false);
            return false;
        }

        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
        timeout.CancelAfter(TimeSpan.FromSeconds(TimeoutSeconds));
        var startInfo = new ProcessStartInfo
        {
            FileName = cli,
            Arguments = "usage --json",
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            StandardOutputEncoding = Encoding.UTF8,
            StandardErrorEncoding = Encoding.UTF8,
        };
        using var process = new Process { StartInfo = startInfo };
        try
        {
            if (!process.Start())
            {
                DiagnosticError = "error";
                Publish(Snapshot.Available ? value : ExternalAgentUsage.Empty("error"), failed: true, hasCapture: false);
                return false;
            }
            var stdoutTask = process.StandardOutput.ReadToEndAsync(timeout.Token);
            var stderrTask = process.StandardError.ReadToEndAsync(timeout.Token);
            await process.WaitForExitAsync(timeout.Token);
            string stdout = await stdoutTask;
            string stderr = await stderrTask;

            if (process.ExitCode != 0)
            {
                string combined = (stderr + "\n" + stdout).ToLowerInvariant();
                bool authNeeded = combined.Contains("authentication", StringComparison.Ordinal) ||
                                  combined.Contains("sign in", StringComparison.Ordinal) ||
                                  combined.Contains("login", StringComparison.Ordinal) ||
                                  combined.Contains("unauthenticated", StringComparison.Ordinal);
                string status = authNeeded ? "sign_in" : "error";
                DiagnosticError = status;
                Publish(authNeeded ? ExternalAgentUsage.Empty("sign_in") : (value.Available ? value : ExternalAgentUsage.Empty("error")),
                    failed: true, hasCapture: false);
                return false;
            }

            int brace = stdout.IndexOf('{');
            if (brace < 0)
            {
                DiagnosticError = "error";
                Publish(value.Available ? value : ExternalAgentUsage.Empty("error"), failed: true, hasCapture: false);
                return false;
            }
            using var doc = JsonDocument.Parse(stdout[brace..]);
            var parsed = ExternalAgentContract.ParseAntigravityUsage(doc.RootElement);
            DiagnosticError = parsed.Available ? "" : "no_limits";
            Publish(parsed, failed: false, hasCapture: true);
            return parsed.Available;
        }
        catch (OperationCanceledException) when (!cancellationToken.IsCancellationRequested)
        {
            try { process.Kill(entireProcessTree: true); } catch { }
            DiagnosticError = "timeout";
            Publish(value.Available ? value : ExternalAgentUsage.Empty("error"), failed: true, hasCapture: false);
            return false;
        }
        catch (Exception error) when (error is Win32Exception or IOException or InvalidOperationException or JsonException)
        {
            try { if (!process.HasExited) process.Kill(entireProcessTree: true); } catch { }
            DiagnosticError = error.GetType().Name;
            Publish(value.Available ? value : ExternalAgentUsage.Empty("error"), failed: true, hasCapture: false);
            return false;
        }
    }

    internal async Task RunAsync(CancellationToken cancellationToken)
    {
        int failures = 0;
        bool loggedError = false;
        while (!cancellationToken.IsCancellationRequested)
        {
            TimeSpan delay;
            if (!Enabled())
            {
                Publish(ExternalAgentUsage.Empty("waiting"), failed: false, hasCapture: false);
                delay = TimeSpan.FromSeconds(15);
            }
            else
            {
                bool ok = await PollOnceAsync(cancellationToken);
                if (ok)
                {
                    failures = 0;
                    loggedError = false;
                    delay = TimeSpan.FromSeconds((IsRunning() ? 90 : 300) + Random.Shared.Next(0, 6));
                }
                else
                {
                    if (!loggedError && DiagnosticError.Length > 0)
                    {
                        Log.Write("Antigravity usage reader unavailable: " + DiagnosticError);
                        loggedError = true;
                    }
                    failures = Math.Min(failures + 1, 3);
                    delay = TimeSpan.FromSeconds(Math.Min(120 * Math.Pow(2, failures - 1), 900));
                }
            }
            try
            {
                await refreshNudge.WaitAsync(delay, cancellationToken);
                failures = 0;
            }
            catch (OperationCanceledException) { break; }
        }
    }

    public void Dispose() => refreshNudge.Dispose();
}
