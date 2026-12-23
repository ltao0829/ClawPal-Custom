using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

namespace ClawPal.Companion;

// Read-only local monitor for Antigravity Desktop.
// Reads ONLY conversation metadata columns from conversation_summaries.db using Windows'
// built-in winsqlite3.dll in strict read-only URI mode. Never accesses raw_summary,
// conversations_fts, prompts, transcripts, or any credential/secret files.
internal sealed class AntigravityMonitor
{
    private const int SQLITE_OK = 0;
    private const int SQLITE_ROW = 100;
    private const int SQLITE_OPEN_READONLY = 0x00000001;
    private const int SQLITE_OPEN_URI = 0x00000040;
    private const string MetadataQuery =
        "SELECT conversation_id, title, workspace_uris, status, not_fully_idle, killed, last_modified_time " +
        "FROM conversation_summaries ORDER BY last_modified_time DESC LIMIT 12";

    internal static AntigravityMonitor? Current { get; set; }
    internal Func<bool> Enabled { get; init; } = () => true;
    internal string DbPath { get; }
    internal string PresenceDirectory { get; }
    internal event Action? Changed;
    internal string DiagnosticError { get; private set; } = "";
    internal ExternalAgentStats Snapshot => Volatile.Read(ref snapshot);
    private ExternalAgentStats snapshot = ExternalAgentStats.Empty(false, "closed");

    internal AntigravityMonitor(string? dataRoot = null)
    {
        var root = dataRoot ?? Path.Combine(WindowsFolders.Profile, ".gemini", "antigravity");
        DbPath = Path.Combine(root, "conversation_summaries.db");
        PresenceDirectory = Path.Combine(root, "presence");
    }

    internal static bool IsProcessRunning()
    {
        try
        {
            using var self = Process.GetCurrentProcess();
            var processes = Process.GetProcessesByName("Antigravity");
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

    private void Publish(ExternalAgentStats next)
    {
        var previous = Interlocked.Exchange(ref snapshot, next);
        if (HasMeaningfulChange(previous, next)) Changed?.Invoke();
    }

    private static bool HasMeaningfulChange(ExternalAgentStats a, ExternalAgentStats b)
    {
        if (a.Running != b.Running || a.Available != b.Available || a.Stale != b.Stale ||
            a.Status != b.Status || a.WorkingCount != b.WorkingCount || a.TotalCount != b.TotalCount ||
            a.Items.Count != b.Items.Count) return true;
        for (int i = 0; i < a.Items.Count; i++)
        {
            if (a.Items[i].Title != b.Items[i].Title ||
                a.Items[i].Project != b.Items[i].Project ||
                a.Items[i].State != b.Items[i].State) return true;
        }
        return false;
    }

    internal ExternalAgentStats Refresh(DateTimeOffset? nowOverride = null)
    {
        var now = nowOverride ?? DateTimeOffset.UtcNow;
        bool running = IsProcessRunning();
        if (!File.Exists(DbPath))
        {
            DiagnosticError = "db_missing";
            var empty = ExternalAgentStats.Empty(running, running ? "waiting" : "closed");
            Publish(empty);
            return empty;
        }
        try
        {
            var rows = ReadMetadataRows(DbPath);
            DateTimeOffset? presenceUtc = LatestPresenceUtc();
            DiagnosticError = "";
            var stats = ExternalAgentContract.BuildAntigravityStats(running, rows, now, presenceUtc);
            Publish(stats);
            return stats;
        }
        catch (Exception error) when (error is IOException or DllNotFoundException or EntryPointNotFoundException or InvalidOperationException or UnauthorizedAccessException)
        {
            DiagnosticError = error.GetType().Name + ": " + error.Message;
            var fallback = ExternalAgentStats.Empty(running, "error") with { Stale = true };
            Publish(fallback);
            return fallback;
        }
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
                    if (DiagnosticError.Length > 0 && !loggedError)
                    {
                        Log.Write("Antigravity monitor unavailable: " + DiagnosticError);
                        loggedError = true;
                    }
                    else if (DiagnosticError.Length == 0)
                    {
                        loggedError = false;
                    }
                }
                else
                {
                    Publish(ExternalAgentStats.Empty(false, "closed"));
                }
            }
            catch (Exception error) when (error is not OperationCanceledException)
            {
                DiagnosticError = error.GetType().Name;
                if (!loggedError)
                {
                    Log.Write("Antigravity monitor failed: " + error.GetType().Name);
                    loggedError = true;
                }
            }
            try { await Task.Delay(1000, cancellationToken); }
            catch (OperationCanceledException) { break; }
        }
    }

    private DateTimeOffset? LatestPresenceUtc()
    {
        try
        {
            if (!Directory.Exists(PresenceDirectory)) return null;
            DateTimeOffset? latest = null;
            foreach (var file in new DirectoryInfo(PresenceDirectory).EnumerateFiles("*.lock"))
            {
                var written = new DateTimeOffset(DateTime.SpecifyKind(file.LastWriteTimeUtc, DateTimeKind.Utc));
                if (latest is null || written > latest) latest = written;
            }
            return latest;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }

    internal static List<AntigravityRow> ReadMetadataRows(string dbPath)
    {
        string fullPath = Path.GetFullPath(dbPath);
        string uri = new Uri(fullPath).AbsoluteUri + "?mode=ro";
        IntPtr db = IntPtr.Zero;
        IntPtr stmt = IntPtr.Zero;
        try
        {
            int rc = NativeSqlite.sqlite3_open_v2(Utf8NullTerminated(uri), out db, SQLITE_OPEN_READONLY | SQLITE_OPEN_URI, IntPtr.Zero);
            if (rc != SQLITE_OK)
                throw new IOException($"sqlite3_open_v2 failed ({rc}): {ReadErrorMessage(db)}");
            NativeSqlite.sqlite3_busy_timeout(db, 500);

            byte[] sql = Utf8NullTerminated(MetadataQuery);
            rc = NativeSqlite.sqlite3_prepare_v2(db, sql, sql.Length - 1, out stmt, IntPtr.Zero);
            if (rc != SQLITE_OK)
                throw new IOException($"sqlite3_prepare_v2 failed ({rc}): {ReadErrorMessage(db)}");

            var rows = new List<AntigravityRow>(12);
            while ((rc = NativeSqlite.sqlite3_step(stmt)) == SQLITE_ROW)
            {
                rows.Add(new AntigravityRow(
                    ReadColumnText(stmt, 0),
                    ReadColumnText(stmt, 1),
                    ReadColumnText(stmt, 2),
                    ReadColumnText(stmt, 3),
                    NativeSqlite.sqlite3_column_int(stmt, 4),
                    NativeSqlite.sqlite3_column_int(stmt, 5),
                    ReadColumnText(stmt, 6)));
            }
            if (rc != 101 /* SQLITE_DONE */)
                throw new IOException($"sqlite3_step failed ({rc}): {ReadErrorMessage(db)}");
            return rows;
        }
        finally
        {
            if (stmt != IntPtr.Zero) NativeSqlite.sqlite3_finalize(stmt);
            if (db != IntPtr.Zero) NativeSqlite.sqlite3_close_v2(db);
        }
    }

    private static byte[] Utf8NullTerminated(string text)
    {
        var bytes = new byte[Encoding.UTF8.GetByteCount(text) + 1];
        Encoding.UTF8.GetBytes(text, bytes);
        return bytes;
    }

    private static string ReadColumnText(IntPtr stmt, int column)
    {
        IntPtr ptr = NativeSqlite.sqlite3_column_text(stmt, column);
        return ptr == IntPtr.Zero ? "" : Marshal.PtrToStringUTF8(ptr) ?? "";
    }

    private static string ReadErrorMessage(IntPtr db)
    {
        if (db == IntPtr.Zero) return "unknown";
        IntPtr ptr = NativeSqlite.sqlite3_errmsg(db);
        return ptr == IntPtr.Zero ? "unknown" : Marshal.PtrToStringUTF8(ptr) ?? "unknown";
    }

    private static class NativeSqlite
    {
        private const string Dll = "winsqlite3.dll";

        [DllImport(Dll, CallingConvention = CallingConvention.StdCall, ExactSpelling = true)]
        internal static extern int sqlite3_open_v2(byte[] filename, out IntPtr db, int flags, IntPtr vfs);

        [DllImport(Dll, CallingConvention = CallingConvention.StdCall, ExactSpelling = true)]
        internal static extern int sqlite3_close_v2(IntPtr db);

        [DllImport(Dll, CallingConvention = CallingConvention.StdCall, ExactSpelling = true)]
        internal static extern int sqlite3_busy_timeout(IntPtr db, int ms);

        [DllImport(Dll, CallingConvention = CallingConvention.StdCall, ExactSpelling = true)]
        internal static extern int sqlite3_prepare_v2(IntPtr db, byte[] sql, int numBytes, out IntPtr stmt, IntPtr tail);

        [DllImport(Dll, CallingConvention = CallingConvention.StdCall, ExactSpelling = true)]
        internal static extern int sqlite3_step(IntPtr stmt);

        [DllImport(Dll, CallingConvention = CallingConvention.StdCall, ExactSpelling = true)]
        internal static extern IntPtr sqlite3_column_text(IntPtr stmt, int col);

        [DllImport(Dll, CallingConvention = CallingConvention.StdCall, ExactSpelling = true)]
        internal static extern int sqlite3_column_int(IntPtr stmt, int col);

        [DllImport(Dll, CallingConvention = CallingConvention.StdCall, ExactSpelling = true)]
        internal static extern int sqlite3_finalize(IntPtr stmt);

        [DllImport(Dll, CallingConvention = CallingConvention.StdCall, ExactSpelling = true)]
        internal static extern IntPtr sqlite3_errmsg(IntPtr db);
    }
}
