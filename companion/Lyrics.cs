using System.Diagnostics;
using System.Globalization;
using System.Net;
using System.Net.Http.Headers;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace ClawPal.Companion;

// One LRCLIB record, as much of it as ClawPal uses.
public sealed record LrclibRecord(
    [property: JsonPropertyName("id")] long Id,
    [property: JsonPropertyName("trackName")] string? TrackName,
    [property: JsonPropertyName("artistName")] string? ArtistName,
    [property: JsonPropertyName("albumName")] string? AlbumName,
    [property: JsonPropertyName("duration")] double? Duration,
    [property: JsonPropertyName("instrumental")] bool Instrumental,
    [property: JsonPropertyName("plainLyrics")] string? PlainLyrics,
    [property: JsonPropertyName("syncedLyrics")] string? SyncedLyrics,
    [property: JsonPropertyName("translatedLyrics")] string? TranslatedLyrics = null);

public enum LrclibOutcome { Found, NotFound, Failed }

// LRCLIB (https://lrclib.net) is a free, open lyrics database run by its community. It asks
// clients to name themselves in the User-Agent and to honour Retry-After; requests go one at a
// time. Only the song's title, artist, album and length are sent, and only while synced lyrics
// are switched on in the PC app.
public sealed class LrclibClient
{
    public static readonly Uri Base = new("https://lrclib.net/");
    private readonly HttpClient http;
    private DateTimeOffset blockedUntil = DateTimeOffset.MinValue;

    public static string UserAgent =>
        $"ClawPal/{typeof(LrclibClient).Assembly.GetName().Version?.ToString(3) ?? "0"} (https://github.com/ltao0829/ClawPal-Custom)";

    public LrclibClient(HttpMessageHandler? handler = null)
    {
        http = new HttpClient(handler ?? new HttpClientHandler(), disposeHandler: true) { BaseAddress = Base, Timeout = TimeSpan.FromSeconds(12) };
        http.DefaultRequestHeaders.UserAgent.ParseAdd(UserAgent);
        http.DefaultRequestHeaders.Accept.Add(new MediaTypeWithQualityHeaderValue("application/json"));
    }

    // GET /api/get first: an exact match on title, artist, album and length (within 2 s).
    // Then /api/search, keeping only a result whose length fits, so a cover version or a
    // different edit never borrows another song's timing. "Fits" allows for Spotify's crossfade
    // (up to 12 s), which can make a player report a song that much shorter than it is.
    public async Task<(LrclibOutcome Outcome, LrclibRecord? Record)> FindAsync(string title, string artist, string album, long durationS, CancellationToken cancellationToken)
    {
        var query = new List<string> { "track_name=" + Uri.EscapeDataString(title), "artist_name=" + Uri.EscapeDataString(artist) };
        if (album.Length > 0) query.Add("album_name=" + Uri.EscapeDataString(album));
        if (durationS is >= 1 and <= 3600) query.Add("duration=" + durationS.ToString(CultureInfo.InvariantCulture));
        var (status, body) = await GetAsync("api/get?" + string.Join('&', query), cancellationToken);
        if (status == HttpStatusCode.OK && body is not null)
        {
            var record = JsonSerializer.Deserialize<LrclibRecord>(body);
            if (record is not null) return (LrclibOutcome.Found, record);
        }
        if (status != HttpStatusCode.NotFound) return (LrclibOutcome.Failed, null);

        async Task<(LrclibOutcome Outcome, LrclibRecord? Record)> SearchAsync(string path, string matchArtist, string? filterTitle = null, string? cleanFilterTitle = null)
        {
            var (st, bd) = await GetAsync(path, cancellationToken);
            if (st != HttpStatusCode.OK || bd is null) return (st == HttpStatusCode.NotFound ? LrclibOutcome.NotFound : LrclibOutcome.Failed, null);
            var results = JsonSerializer.Deserialize<List<LrclibRecord>>(bd) ?? [];
            IEnumerable<LrclibRecord> candidates = filterTitle is null ? results : results.Where(r => TitleMatches(r.TrackName ?? "", filterTitle, cleanFilterTitle ?? filterTitle));
            var best = PickSearchResult(candidates, matchArtist, durationS);
            return best is null ? (LrclibOutcome.NotFound, null) : (LrclibOutcome.Found, best);
        }

        var found = await SearchAsync($"api/search?track_name={Uri.EscapeDataString(title)}&artist_name={Uri.EscapeDataString(artist)}", artist);
        if (found.Outcome != LrclibOutcome.NotFound) return found;

        string simpTitle = DisplayGlyphs.ToSimplifiedText(title);
        string simpArtist = DisplayGlyphs.ToSimplifiedText(artist);
        if (simpTitle != title || simpArtist != artist)
        {
            found = await SearchAsync($"api/search?track_name={Uri.EscapeDataString(simpTitle)}&artist_name={Uri.EscapeDataString(simpArtist)}", simpArtist);
            if (found.Outcome != LrclibOutcome.NotFound) return found;
        }

        string cleanTitle = CleanSearchTitle(simpTitle);
        if (cleanTitle.Length > 0 && cleanTitle != simpTitle)
        {
            found = await SearchAsync($"api/search?track_name={Uri.EscapeDataString(cleanTitle)}&artist_name={Uri.EscapeDataString(simpArtist)}", simpArtist);
            if (found.Outcome != LrclibOutcome.NotFound) return found;
        }

        string freeQuery = (cleanTitle.Length > 0 ? cleanTitle : simpTitle) + (simpArtist.Length > 0 ? " " + simpArtist : "");
        return await SearchAsync($"api/search?q={Uri.EscapeDataString(freeQuery.Trim())}", simpArtist, simpTitle, cleanTitle);
    }

    public static string CleanSearchTitle(string title)
    {
        if (string.IsNullOrWhiteSpace(title)) return "";
        string cleaned = title.Trim();
        // Strip inline/trailing edition markers like ~1997 Track~ / ～1997 Track～.
        cleaned = System.Text.RegularExpressions.Regex.Replace(cleaned, @"\s*[~～][^~～]{1,64}[~～]\s*$", "");
        // Strip trailing parenthetical / bracketed suffixes like (Live), (movie ver.), 【...】.
        cleaned = System.Text.RegularExpressions.Regex.Replace(cleaned, @"\s*(\([^)]{1,64}\)|（[^）]{1,64}）|\[[^\]]{1,64}\]|【[^】]{1,64}】)\s*$", "");
        // Strip trailing " - ..." edition tags.
        cleaned = System.Text.RegularExpressions.Regex.Replace(cleaned, @"\s+-\s+.{1,64}$", "");
        cleaned = LyricsContract.CleanText(cleaned);
        return cleaned.Length > 0 ? cleaned : LyricsContract.CleanText(title);
    }

    internal static string CompactTitle(string value)
    {
        string simplified = DisplayGlyphs.ToSimplifiedText(LyricsContract.CleanText(value)).ToLowerInvariant();
        var sb = new StringBuilder(simplified.Length);
        foreach (var rune in simplified.EnumerateRunes())
        {
            if (Rune.IsLetterOrDigit(rune)) sb.Append(rune.ToString());
        }
        return sb.ToString();
    }

    public static bool TitleMatches(string candidate, string queryTitle, string cleanQueryTitle)
    {
        string c = CompactTitle(candidate);
        if (c.Length == 0) return false;
        string q1 = CompactTitle(queryTitle);
        string q2 = CompactTitle(cleanQueryTitle);
        foreach (string q in new[] { q1, q2 })
        {
            if (q.Length == 0) continue;
            if (c == q) return true;
            if (q.Length >= 2 && (c.StartsWith(q, StringComparison.Ordinal) || c.Contains(q, StringComparison.Ordinal))) return true;
            if (c.Length >= 2 && (q.StartsWith(c, StringComparison.Ordinal) || q.Contains(c, StringComparison.Ordinal))) return true;
        }
        return false;
    }

    public const int CrossfadeS = 13;
    public static bool LengthFits(double? lyricsS, long reportedS) =>
        reportedS <= 0 || (lyricsS is { } d && d - reportedS >= -3 && d - reportedS <= CrossfadeS);

    // The same length first, then synced lyrics, the same artist, and the nearest length.
    public static LrclibRecord? PickSearchResult(IEnumerable<LrclibRecord> results, string artist, long durationS) =>
        results.Where(r => LengthFits(r.Duration, durationS))
            .OrderByDescending(r => durationS <= 0 || Math.Abs(r.Duration!.Value - durationS) <= 3)
            .ThenByDescending(r => !string.IsNullOrWhiteSpace(r.SyncedLyrics))
            .ThenByDescending(r => string.Equals(r.ArtistName?.Trim(), artist.Trim(), StringComparison.OrdinalIgnoreCase))
            .ThenBy(r => durationS <= 0 ? 0 : Math.Abs(r.Duration!.Value - durationS))
            .ThenByDescending(r => !string.IsNullOrWhiteSpace(r.PlainLyrics) || r.Instrumental)
            .FirstOrDefault(r => !string.IsNullOrWhiteSpace(r.SyncedLyrics) || !string.IsNullOrWhiteSpace(r.PlainLyrics) || r.Instrumental);

    private async Task<(HttpStatusCode? Status, string? Body)> GetAsync(string path, CancellationToken cancellationToken)
    {
        if (DateTimeOffset.UtcNow < blockedUntil) return (null, null);
        try
        {
            using var response = await http.GetAsync(path, cancellationToken);
            if (response.StatusCode is HttpStatusCode.TooManyRequests or HttpStatusCode.ServiceUnavailable)
            {
                // Their rule: wait as long as Retry-After says, plus up to 30% jitter.
                var wait = response.Headers.RetryAfter?.Delta ?? (response.Headers.RetryAfter?.Date is { } date ? date - DateTimeOffset.UtcNow : TimeSpan.FromSeconds(60));
                if (wait < TimeSpan.FromSeconds(1)) wait = TimeSpan.FromSeconds(1);
                blockedUntil = DateTimeOffset.UtcNow + wait * (1 + Random.Shared.NextDouble() * 0.3);
                Log.Write($"LRCLIB asked ClawPal to wait {wait.TotalSeconds:0} s.");
                return (response.StatusCode, null);
            }
            if (!response.IsSuccessStatusCode) return (response.StatusCode, null);
            if (response.Content.Headers.ContentLength > 2_000_000) return (null, null);
            return (response.StatusCode, await response.Content.ReadAsStringAsync(cancellationToken));
        }
        catch (Exception error) when (error is HttpRequestException or IOException or JsonException || (error is TaskCanceledException && !cancellationToken.IsCancellationRequested))
        {
            Log.Write("LRCLIB request failed: " + error.GetType().Name);
            return (null, null);
        }
    }
}

// Public, unauthenticated NetEase Cloud Music lyrics fallback (no cookies, no credentials, no PII).
public sealed class NetEaseLyricsClient
{
    public static readonly Uri Base = new("https://music.163.com/");
    private readonly HttpClient http;

    public NetEaseLyricsClient(HttpMessageHandler? handler = null)
    {
        http = new HttpClient(handler ?? new HttpClientHandler { UseCookies = false }, disposeHandler: true)
        {
            BaseAddress = Base,
            Timeout = TimeSpan.FromSeconds(10),
        };
        http.DefaultRequestHeaders.UserAgent.ParseAdd("Mozilla/5.0 (Windows NT 10.0; Win64; x64)");
        http.DefaultRequestHeaders.Referrer = Base;
    }

    public async Task<(LrclibOutcome Outcome, LrclibRecord? Record)> FetchByIdAsync(long songId, double? durationS, CancellationToken cancellationToken)
    {
        if (songId <= 0) return (LrclibOutcome.NotFound, null);
        var (status, body) = await GetAsync($"api/song/lyric?id={songId}&lv=1&tv=-1", cancellationToken);
        if (status != HttpStatusCode.OK || body is null) return (status == HttpStatusCode.NotFound ? LrclibOutcome.NotFound : LrclibOutcome.Failed, null);
        try
        {
            using var doc = JsonDocument.Parse(body);
            var root = doc.RootElement;
            if (root.TryGetProperty("nolyric", out var noLyric) && noLyric.ValueKind == JsonValueKind.True)
                return (LrclibOutcome.Found, new LrclibRecord(songId, null, null, null, durationS, true, null, null));
            string rawLrc = root.TryGetProperty("lrc", out var lrcObj) && lrcObj.ValueKind == JsonValueKind.Object &&
                            lrcObj.TryGetProperty("lyric", out var lyricEl) && lyricEl.ValueKind == JsonValueKind.String
                ? (lyricEl.GetString() ?? "") : "";
            string rawTrans = root.TryGetProperty("tlyric", out var tObj) && tObj.ValueKind == JsonValueKind.Object &&
                              tObj.TryGetProperty("lyric", out var tEl) && tEl.ValueKind == JsonValueKind.String
                ? (tEl.GetString() ?? "") : "";
            string? translated = string.IsNullOrWhiteSpace(rawTrans) ? null : rawTrans;
            if (string.IsNullOrWhiteSpace(rawLrc)) return (LrclibOutcome.NotFound, null);
            var parsed = LyricsContract.ParseLrc(rawLrc);
            if (parsed.Count > 0)
            {
                var meaningful = parsed.Where(l => !string.IsNullOrWhiteSpace(l.Text) && !IsCreditLine(l.Text)).ToList();
                if (meaningful.Count == 1 && meaningful[0].Text is { } single && single.Contains("纯音乐", StringComparison.Ordinal))
                    return (LrclibOutcome.Found, new LrclibRecord(songId, null, null, null, durationS, true, null, null));
                if (meaningful.Count > 0)
                    return (LrclibOutcome.Found, new LrclibRecord(songId, null, null, null, durationS, false, null, rawLrc, translated));
                return (LrclibOutcome.NotFound, null);
            }
            var plain = LyricsContract.ParsePlain(rawLrc);
            if (plain.Any(l => !string.IsNullOrWhiteSpace(l.Text)))
                return (LrclibOutcome.Found, new LrclibRecord(songId, null, null, null, durationS, false, rawLrc, null, translated));
            return (LrclibOutcome.NotFound, null);
        }
        catch (JsonException)
        {
            return (LrclibOutcome.Failed, null);
        }
    }

    public async Task<(LrclibOutcome Outcome, LrclibRecord? Record)> FindAsync(string title, string artist, long durationS, long knownSongId, CancellationToken cancellationToken)
    {
        if (knownSongId > 0)
        {
            var direct = await FetchByIdAsync(knownSongId, durationS > 0 ? durationS : null, cancellationToken);
            if (direct.Outcome != LrclibOutcome.NotFound) return direct;
        }
        string simpTitle = DisplayGlyphs.ToSimplifiedText(title);
        string simpArtist = DisplayGlyphs.ToSimplifiedText(artist);
        string cleanTitle = LrclibClient.CleanSearchTitle(simpTitle);
        var queries = new List<string>();
        string q1 = $"{simpTitle} {simpArtist}".Trim();
        if (q1.Length > 0) queries.Add(q1);
        string q2 = $"{cleanTitle} {simpArtist}".Trim();
        if (q2.Length > 0 && q2 != q1) queries.Add(q2);
        bool sawFailure = false;
        foreach (string q in queries)
        {
            var (status, body) = await GetAsync($"api/search/get/web?s={Uri.EscapeDataString(q)}&type=1&limit=5", cancellationToken);
            if (status != HttpStatusCode.OK || body is null)
            {
                if (status != HttpStatusCode.NotFound) sawFailure = true;
                continue;
            }
            var picked = PickSong(body, simpTitle, cleanTitle, simpArtist, durationS);
            if (picked is { } song)
            {
                var fetched = await FetchByIdAsync(song.Id, song.DurationS > 0 ? song.DurationS : (durationS > 0 ? durationS : null), cancellationToken);
                if (fetched.Outcome != LrclibOutcome.NotFound) return fetched;
            }
        }
        return sawFailure ? (LrclibOutcome.Failed, null) : (LrclibOutcome.NotFound, null);
    }

    private static bool IsCreditLine(string text)
    {
        string trimmed = text.Trim();
        foreach (string prefix in new[] { "作词", "作曲", "编曲", "制作人", "混音", "母带", "录音", "监制", "出品", "原唱", "翻唱", "和声", "吉他", "贝斯", "鼓", "策划", "统筹", "词：", "曲：", "词:", "曲:" })
        {
            if (trimmed.StartsWith(prefix, StringComparison.Ordinal)) return true;
        }
        return false;
    }

    private static (long Id, double DurationS)? PickSong(string body, string simpTitle, string cleanTitle, string simpArtist, long durationS)
    {
        try
        {
            using var doc = JsonDocument.Parse(body);
            if (!doc.RootElement.TryGetProperty("result", out var result) || result.ValueKind != JsonValueKind.Object ||
                !result.TryGetProperty("songs", out var songs) || songs.ValueKind != JsonValueKind.Array)
                return null;
            string normArtist = LyricsContract.CleanText(simpArtist).ToLowerInvariant();
            var candidates = new List<(long Id, double DurS, bool ArtistMatch)>();
            foreach (var song in songs.EnumerateArray())
            {
                if (song.ValueKind != JsonValueKind.Object) continue;
                if (!song.TryGetProperty("id", out var idEl) || idEl.ValueKind != JsonValueKind.Number || !idEl.TryGetInt64(out long id) || id <= 0) continue;
                string name = song.TryGetProperty("name", out var nEl) && nEl.ValueKind == JsonValueKind.String ? (nEl.GetString() ?? "") : "";
                if (!LrclibClient.TitleMatches(name, simpTitle, cleanTitle)) continue;
                double durS = song.TryGetProperty("duration", out var dEl) && dEl.ValueKind == JsonValueKind.Number ? dEl.GetDouble() / 1000.0 : 0;
                if (!LrclibClient.LengthFits(durS > 0 ? durS : null, durationS)) continue;
                bool artistMatch = normArtist.Length == 0;
                if (!artistMatch && song.TryGetProperty("artists", out var arEl) && arEl.ValueKind == JsonValueKind.Array)
                {
                    foreach (var a in arEl.EnumerateArray())
                    {
                        string an = a.TryGetProperty("name", out var anEl) && anEl.ValueKind == JsonValueKind.String
                            ? DisplayGlyphs.ToSimplifiedText(LyricsContract.CleanText(anEl.GetString() ?? "")).ToLowerInvariant()
                            : "";
                        if (an.Length > 0 && (an.Contains(normArtist, StringComparison.Ordinal) || normArtist.Contains(an, StringComparison.Ordinal)))
                        {
                            artistMatch = true;
                            break;
                        }
                    }
                }
                candidates.Add((id, durS, artistMatch));
            }
            if (candidates.Count == 0) return null;
            var best = candidates
                .OrderByDescending(c => c.ArtistMatch)
                .ThenBy(c => durationS <= 0 ? 0 : Math.Abs(c.DurS - durationS))
                .First();
            return (best.Id, best.DurS);
        }
        catch (JsonException)
        {
            return null;
        }
    }

    private async Task<(HttpStatusCode? Status, string? Body)> GetAsync(string path, CancellationToken cancellationToken)
    {
        try
        {
            using var response = await http.GetAsync(path, cancellationToken);
            if (!response.IsSuccessStatusCode) return (response.StatusCode, null);
            if (response.Content.Headers.ContentLength > 2_000_000) return (null, null);
            return (response.StatusCode, await response.Content.ReadAsStringAsync(cancellationToken));
        }
        catch (Exception error) when (error is HttpRequestException or IOException || (error is TaskCanceledException && !cancellationToken.IsCancellationRequested))
        {
            Log.Write("NetEase lyrics request failed: " + error.GetType().Name);
            return (null, null);
        }
    }
}

// Lyrics already fetched, one small file per song under %USERPROFILE%\.clawpal\lyrics, so a song
// played again is never fetched again. A song LRCLIB didn't have is remembered for a week, since
// LRCLIB's own crawler may add it later.
public sealed class LyricsCache(string directory)
{
    public const int CurrentVersion = 3;
    public static readonly TimeSpan MissLifetime = TimeSpan.FromDays(7);
    public const int MaxEntries = 3000;
    public sealed record Entry(string Key, DateTimeOffset Fetched, bool Found, bool Instrumental, string? Synced, string? Plain, double? Duration = null, int Version = 0, string? Translated = null);

    public static LyricsCache Default => new(Path.Combine(Configuration.DirectoryPath, "lyrics"));
    public string Directory => directory;
    private string PathFor(string key) => System.IO.Path.Combine(directory, Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(key)))[..32].ToLowerInvariant() + ".json");

    // Null when the song isn't cached, or was a miss long enough ago (or from an older resolver version) to ask again.
    public Entry? Get(string key, DateTimeOffset now)
    {
        try
        {
            var path = PathFor(key);
            if (!File.Exists(path)) return null;
            var entry = JsonSerializer.Deserialize<Entry>(File.ReadAllText(path));
            if (entry is null || entry.Key != key) return null;
            if (!entry.Found && (entry.Version < CurrentVersion || now - entry.Fetched > MissLifetime)) return null;
            return entry;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or JsonException or NotSupportedException) { return null; }
    }

    public void Put(Entry entry)
    {
        try
        {
            System.IO.Directory.CreateDirectory(directory);
            var path = PathFor(entry.Key);
            var temporary = path + ".tmp";
            File.WriteAllText(temporary, JsonSerializer.Serialize(entry));
            File.Move(temporary, path, true);
            Prune();
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException) { Log.Write("Lyrics cache write failed: " + error.GetType().Name); }
    }

    private void Prune()
    {
        var files = new DirectoryInfo(directory).GetFiles("*.json");
        if (files.Length <= MaxEntries) return;
        foreach (var old in files.OrderBy(f => f.LastWriteTimeUtc).Take(files.Length - MaxEntries + MaxEntries / 10))
            try { old.Delete(); } catch (IOException) { } catch (UnauthorizedAccessException) { }
    }
}

// Finds the lyrics of whatever Windows says is playing, one song at a time, and keeps the
// result ready for the display: the document to upload and the state to show.
public sealed class LyricsService
{
    public sealed record Result(string TrackKey, LyricsState State, LyricsDocument? Document);
    public Func<bool> Enabled { get; init; } = () => false;
    public Func<string, bool> Covers { get; init; } = DisplayGlyphs.Covers;
    public Func<string, string>? Normalize { get; init; } = DisplayGlyphs.FitLineForDisplay;
    private readonly LrclibClient client;
    private readonly NetEaseLyricsClient? netEase;
    private readonly LyricsCache cache;
    private readonly System.Collections.Concurrent.ConcurrentDictionary<string, long> knownDurations = new(StringComparer.Ordinal);
    private Result current = new("", LyricsState.Loading, null);
    public event Action? Changed;

    public long KnownDurationMs(string trackKey) => knownDurations.TryGetValue(trackKey, out long ms) ? ms : 0;

    public LyricsService(LrclibClient? client = null, LyricsCache? cache = null, NetEaseLyricsClient? netEase = null)
    {
        this.client = client ?? new LrclibClient();
        this.netEase = netEase ?? (client is null ? new NetEaseLyricsClient() : null);
        this.cache = cache ?? LyricsCache.Default;
    }

    // The lyrics for this track, or Loading while they are still being looked up.
    public Result For(string trackKey)
    {
        var value = Volatile.Read(ref current);
        return value.TrackKey == trackKey ? value : new(trackKey, LyricsState.Loading, null);
    }

    public async Task RunAsync(MediaSessions media, CancellationToken cancellationToken)
    {
        string failedKey = ""; int failures = 0; long retryAt = 0;
        while (!cancellationToken.IsCancellationRequested)
        {
            await Task.Delay(400, cancellationToken);
            if (!Enabled() || media.Playback is not { } playback || playback.Title.Length == 0 || playback.Artist.Length == 0) continue;
            string key = playback.TrackKey;
            var shown = Volatile.Read(ref current);
            // A failed lookup (offline, LRCLIB busy) is tried again after a minute, then two, then left.
            bool retry = shown.TrackKey == key && shown.State == LyricsState.Unavailable && key == failedKey &&
                failures < 3 && Environment.TickCount64 >= retryAt;
            if (shown.TrackKey == key && !retry) continue;
            if (!retry) Publish(new(key, LyricsState.Loading, null));
            var result = await ResolveAsync(playback, key, cancellationToken);
            if (result.State == LyricsState.Unavailable)
            {
                failures = key == failedKey ? failures + 1 : 1;
                failedKey = key; retryAt = Environment.TickCount64 + 60_000L * failures;
            }
            Publish(result);
        }
    }

    private void Publish(Result result)
    {
        var previous = Volatile.Read(ref current);
        Volatile.Write(ref current, result);
        if (previous.TrackKey != result.TrackKey || previous.State != result.State || previous.Document?.Id != result.Document?.Id) Changed?.Invoke();
    }

    public async Task<Result> ResolveAsync(PlaybackReport playback, string key, CancellationToken cancellationToken)
    {
        var now = DateTimeOffset.UtcNow;
        var entry = cache.Get(key, now);
        if (entry is null)
        {
            long durationS = (playback.DurationMs + 500) / 1000;
            LrclibOutcome outcome = LrclibOutcome.NotFound;
            LrclibRecord? record = null;
            bool triedDirectNetEase = false;
            bool netEaseFailed = false;
            try
            {
                if (playback.NetEaseSongId > 0 && netEase is not null)
                {
                    triedDirectNetEase = true;
                    var (neOutcome, neRecord) = await netEase.FetchByIdAsync(playback.NetEaseSongId, playback.DurationMs > 0 ? playback.DurationMs / 1000.0 : null, cancellationToken);
                    if (neOutcome == LrclibOutcome.Found && neRecord is not null) { outcome = neOutcome; record = neRecord; }
                    else if (neOutcome == LrclibOutcome.Failed) netEaseFailed = true;
                }
                if (outcome != LrclibOutcome.Found)
                {
                    (outcome, record) = await client.FindAsync(playback.Title, playback.Artist, playback.Album, durationS, cancellationToken);
                }
                if (outcome == LrclibOutcome.NotFound && netEase is not null)
                {
                    var (neOutcome, neRecord) = await netEase.FindAsync(playback.Title, playback.Artist, durationS, triedDirectNetEase ? 0 : playback.NetEaseSongId, cancellationToken);
                    if (neOutcome == LrclibOutcome.Found && neRecord is not null) { outcome = neOutcome; record = neRecord; }
                    else if (neOutcome == LrclibOutcome.Failed) netEaseFailed = true;
                }
            }
            catch (Exception error) when (error is JsonException or NotSupportedException)
            {
                Log.Write("LRCLIB answer unreadable: " + error.GetType().Name);
                return new(key, LyricsState.Unavailable, null);
            }
            if (outcome == LrclibOutcome.Failed || (outcome == LrclibOutcome.NotFound && netEaseFailed))
                return new(key, LyricsState.Unavailable, null);
            // Cross-source translation enrichment: if LRCLIB returned non-Chinese synced lyrics without
            // translation (e.g., Spotify JP/EN tracks), gently fetch Chinese tlyric from NetEase public API.
            if (outcome == LrclibOutcome.Found && record is not null && !record.Instrumental &&
                string.IsNullOrWhiteSpace(record.TranslatedLyrics) && !string.IsNullOrWhiteSpace(record.SyncedLyrics) &&
                netEase is not null && NeedsChineseTranslation(record.SyncedLyrics))
            {
                try
                {
                    var (neOutcome, neRecord) = await netEase.FindAsync(playback.Title, playback.Artist, durationS, triedDirectNetEase ? 0 : playback.NetEaseSongId, cancellationToken);
                    if (neOutcome == LrclibOutcome.Found && !string.IsNullOrWhiteSpace(neRecord?.TranslatedLyrics))
                        record = record with { TranslatedLyrics = neRecord!.TranslatedLyrics };
                }
                catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested) { throw; }
                catch { }
            }
            entry = record is null ? new LyricsCache.Entry(key, now, false, false, null, null, Version: LyricsCache.CurrentVersion)
                : new LyricsCache.Entry(key, now, true, record.Instrumental, record.SyncedLyrics, record.PlainLyrics, record.Duration, Version: LyricsCache.CurrentVersion, Translated: record.TranslatedLyrics);
            cache.Put(entry);
        }
        long durMs = 0;
        if (entry.Duration is { } d && double.IsFinite(d) && d > 0)
            durMs = (long)Math.Clamp(d * 1000.0, 0, LyricsContract.MaxPositionMs);
        else if (!string.IsNullOrWhiteSpace(entry.Synced))
        {
            var last = LyricsContract.ParseLrc(entry.Synced).LastOrDefault();
            if (last is not null && last.TimeMs > 0) durMs = Math.Min(last.TimeMs + 10_000L, LyricsContract.MaxPositionMs);
        }
        if (durMs > 0) knownDurations[key] = durMs;
        return Build(key, entry, Covers, Normalize);
    }

    public static bool NeedsChineseTranslation(string syncedLrc)
    {
        int latinOrKana = 0, han = 0;
        foreach (var rune in syncedLrc.EnumerateRunes())
        {
            int v = rune.Value;
            if (v is (>= 0x3040 and <= 0x30FF) or (>= 'A' and <= 'Z') or (>= 'a' and <= 'z')) latinOrKana++;
            else if (v is >= 0x4E00 and <= 0x9FFF) han++;
        }
        return latinOrKana > 20 && latinOrKana > han;
    }

    public static Result Build(string key, LyricsCache.Entry entry, Func<string, bool> covers, Func<string, string>? normalize = null)
    {
        if (!entry.Found) return new(key, LyricsState.None, null);
        if (entry.Instrumental) return new(key, LyricsState.Instrumental, null);
        var synced = LyricsContract.ParseLrc(entry.Synced);
        if (synced.Any(l => l.Text?.Length > 0))
        {
            if (!string.IsNullOrWhiteSpace(entry.Translated))
            {
                var trans = LyricsContract.ParseLrc(entry.Translated);
                if (trans.Count > 0) synced = LyricsContract.AlignTranslations(synced, trans);
            }
            var (document, state) = LyricsContract.ForDisplay(key, LyricsKind.Synced, synced, covers, normalize);
            return new(key, state, document);
        }
        var plain = LyricsContract.ParsePlain(entry.Plain);
        var (plainDocument, plainState) = LyricsContract.ForDisplay(key, LyricsKind.Plain, plain, covers, normalize);
        return new(key, plainState, plainDocument);
    }
}

// The PC's monotonic clock in milliseconds, for reference points and clock sync. Not
// Environment.TickCount64, which moves in 16 ms steps.
public static class MonotonicClock
{
    public static long NowMs => (long)(Stopwatch.GetTimestamp() * 1000.0 / Stopwatch.Frequency);
}
