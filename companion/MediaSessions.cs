using System.Runtime.InteropServices;
using System.Threading.Channels;
using Windows.Graphics.Imaging;
using Windows.Media;
using Windows.Media.Control;

namespace ClawPal.Companion;

// A small square cover for the display: RGB565 little-endian, Size x Size pixels.
public sealed record AlbumCover(int Id, int Size, byte[] Pixels);

// The player's own report of where it is, to the millisecond, and when that was true. Synced
// lyrics carry it forward with LyricsContract.PositionAt instead of trusting a once-a-second poll.
public sealed record PlaybackReport(string Title, string Artist, string Album, long DurationMs, long PositionMs, DateTimeOffset ReportedAt, bool Playing, double Rate, long NetEaseSongId = 0)
{
    public string TrackKey => LyricsContract.TrackKey(Title, Artist, Album);
    public long PositionAt(DateTimeOffset now) => LyricsContract.PositionAt(PositionMs, ReportedAt, Playing, Rate, now, DurationMs);
}

// Windows SMTC is local and needs no player account or cloud API. Any player that
// publishes a Windows media session works: Spotify, Apple Music, TIDAL, browsers and more.
public sealed class MediaSessions
{
    public const int CoverSize = 160;
    public Func<bool> Enabled { get; init; } = () => true;
    public Func<string, long>? DurationFallback { get; set; }
    private GlobalSystemMediaTransportControlsSessionManager? manager;
    private readonly SemaphoreSlim mediaGate = new(1, 1);
    private MusicStats snapshot = Empty(false);
    private string providerStatus = "Starting";
    private string artTrack = "";
    private int artColor, artAttempts;
    private AlbumCover? cover;
    private string? audioProcess;
    private PlaybackReport? playback;
    private readonly VirtualTimeline virtualTimeline = new();
    private readonly NetEaseDurationLookup netEaseDurations = new();
    // Set by the current session's change events, so play, pause, seek and skip are seen at once.
    private readonly SemaphoreSlim changed = new(0, 1);
    private GlobalSystemMediaTransportControlsSession? watched;
    private string watchedId = "";
    public MusicStats Snapshot => Volatile.Read(ref snapshot);
    public AlbumCover? Cover => Volatile.Read(ref cover);
    public bool HasRealTimeline { get; private set; }
    // Null while nothing is playing or paused in a Windows media session.
    public PlaybackReport? Playback => Volatile.Read(ref playback);
    // Raised after a refresh that found a new track, a play or pause, or a jump in position.
    public event Action? PlaybackChanged;
    public string ProviderStatus => providerStatus;
    private static MusicStats Empty(bool running) => new(running, false, "", "", "", false, 0, 0, false, false, false);

    public async Task RunAsync(CancellationToken cancellationToken)
    {
        while (!cancellationToken.IsCancellationRequested)
        {
            try { await RefreshAsync(cancellationToken); }
            catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested) { throw; }
            catch (Exception error)
            {
                // A transient process/COM failure must not permanently freeze cached media.
                var failure = "Media polling failed: " + error.GetType().Name;
                if (providerStatus != failure) Log.Write(failure);
                providerStatus = failure;
                manager = null;
                Volatile.Write(ref snapshot, Empty(false));
                Watch(null);
                SetPlayback(null);
            }
            // Once a second, or sooner when the player says something changed; never more than
            // about six times a second, whatever a player's events do.
            await changed.WaitAsync(1000, cancellationToken);
            await Task.Delay(150, cancellationToken);
        }
    }

    private void Signal() { try { if (changed.CurrentCount == 0) changed.Release(); } catch (SemaphoreFullException) { } }
    private void OnSessionChanged<T>(GlobalSystemMediaTransportControlsSession sender, T args) => Signal();
    private void Watch(GlobalSystemMediaTransportControlsSession? session)
    {
        if (ReferenceEquals(watched, session) && session is not null) return;
        string id = session?.SourceAppUserModelId ?? "";
        try
        {
            if (watched is not null)
            {
                watched.PlaybackInfoChanged -= OnSessionChanged;
                watched.TimelinePropertiesChanged -= OnSessionChanged;
                watched.MediaPropertiesChanged -= OnSessionChanged;
            }
        }
        catch (Exception error) when (error is COMException or InvalidOperationException) { }
        watched = session; watchedId = id;
        if (session is null) return;
        try
        {
            session.PlaybackInfoChanged += OnSessionChanged;
            session.TimelinePropertiesChanged += OnSessionChanged;
            session.MediaPropertiesChanged += OnSessionChanged;
        }
        catch (Exception error) when (error is COMException or InvalidOperationException) { watched = null; watchedId = ""; }
    }

    private void SetPlayback(PlaybackReport? next)
    {
        var previous = Volatile.Read(ref playback);
        Volatile.Write(ref playback, next);
        var now = DateTimeOffset.UtcNow;
        bool moved = previous is null != next is null || (previous is not null && next is not null &&
            (previous.TrackKey != next.TrackKey || previous.Playing != next.Playing || Math.Abs(previous.PositionAt(now) - next.PositionAt(now)) > LyricsAnchors.JumpMs));
        if (moved) PlaybackChanged?.Invoke();
    }

    public async Task<MusicStats> RefreshAsync(CancellationToken cancellationToken)
    {
        if (!Enabled())
        {
            providerStatus = "Music is turned off.";
            Volatile.Write(ref snapshot, Empty(false));
            Watch(null);
            SetPlayback(null);
            return Snapshot;
        }
        try
        {
            using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
            timeout.CancelAfter(TimeSpan.FromSeconds(3));
            await mediaGate.WaitAsync(timeout.Token);
            try
            {
                var session = await FindSessionAsync(timeout.Token);
                if (session is null)
                {
                    providerStatus = "No player has a Windows media session.";
                    audioProcess = null;
                    Volatile.Write(ref snapshot, Empty(false));
                    Watch(null);
                    SetPlayback(null);
                    return Snapshot;
                }
                Watch(session);
                var appId = session.SourceAppUserModelId;
                var media = await session.TryGetMediaPropertiesAsync().AsTask(timeout.Token);
                var playback = session.GetPlaybackInfo();
                var timeline = session.GetTimelineProperties();
                if (playback is null || playback.Controls is null || timeline is null)
                {
                    providerStatus = "Windows media data unavailable.";
                    Volatile.Write(ref snapshot, Empty(false));
                    Watch(null);
                    SetPlayback(null);
                    return Snapshot;
                }
                var playing = playback.PlaybackStatus == GlobalSystemMediaTransportControlsSessionPlaybackStatus.Playing;
                string rawTitle = MusicContract.LimitText(media?.Title, 191);
                string rawArtist = MusicContract.LimitText(media?.Artist, 127);
                string rawAlbum = MusicContract.LimitText(media?.AlbumTitle, 127);
                string trackKey = LyricsContract.TrackKey(rawTitle, rawArtist, rawAlbum);
                var sampledAt = DateTimeOffset.UtcNow;
                var rate = playback.PlaybackRate ?? 1;
                if (!double.IsFinite(rate) || rate <= 0) rate = 1;
                bool hasTimeline = HasTimeline(timeline);
                var genres = media?.Genres;
                long genreSongId = MusicContract.ParseNetEaseGenreSongId(genres);
                bool isNetEase = MusicContract.IsNetEaseSession(appId, genres);
                long netEaseSongId = 0, netEaseDurMs = 0;
                if (isNetEase && (genreSongId <= 0 || !hasTimeline))
                    (netEaseSongId, netEaseDurMs) = netEaseDurations.Find(rawTitle, rawArtist);
                long effectiveSongId = genreSongId > 0 ? genreSongId : netEaseSongId;
                HasRealTimeline = hasTimeline;
                long durationMs, reportedMs;
                DateTimeOffset reportedAt;
                double position;
                if (hasTimeline)
                {
                    virtualTimeline.Reset();
                    position = (timeline.Position - timeline.StartTime).TotalSeconds;
                    durationMs = (long)Math.Clamp((timeline.EndTime - timeline.StartTime).TotalMilliseconds, 0, LyricsContract.MaxPositionMs);
                    reportedMs = (long)Math.Clamp((timeline.Position - timeline.StartTime).TotalMilliseconds, 0, LyricsContract.MaxPositionMs);
                    // A player that leaves LastUpdatedTime unset (or in the future) reports "now".
                    reportedAt = timeline.LastUpdatedTime >= DateTimeOffset.UnixEpoch && timeline.LastUpdatedTime <= sampledAt.AddSeconds(1) ? timeline.LastUpdatedTime : sampledAt;
                    if (playing) position += Math.Max(0, (sampledAt - reportedAt).TotalSeconds) * rate;
                }
                else
                {
                    // Players like stock NetEase Cloud Music omit SMTC timeline entirely (all zeros, 1601 timestamp).
                    // Use read-only playingList / LRCLIB duration + a local virtual clock so progress and synced lyrics work.
                    durationMs = netEaseDurMs;
                    if (durationMs <= 0 && DurationFallback is not null) durationMs = DurationFallback(trackKey);
                    (reportedMs, reportedAt) = virtualTimeline.Advance(trackKey, playing, rate, sampledAt, durationMs);
                    position = LyricsContract.PositionAt(reportedMs, reportedAt, playing, rate, sampledAt, durationMs) / 1000.0;
                }
                var duration = MusicContract.Seconds(durationMs / 1000.0);
                var posSeconds = MusicContract.Seconds(position);
                if (duration > 0 && posSeconds > duration) posSeconds = duration;
                var controls = playback.Controls;
                var canPlayPause = controls.IsPlayPauseToggleEnabled || (playing ? controls.IsPauseEnabled : controls.IsPlayEnabled);
                var shuffle = playback.IsShuffleActive;
                var repeat = playback.AutoRepeatMode;
                audioProcess = MusicContract.ProcessName(appId, genres);
                var volume = audioProcess is null ? default : AppAudio.Read(audioProcess);
                await ArtAsync(media, timeout.Token);
                string shownTitle = MusicContract.LimitText(DisplayGlyphs.FitForDisplay(rawTitle), 191);
                string shownArtist = MusicContract.LimitText(DisplayGlyphs.FitForDisplay(rawArtist), 127);
                string shownAlbum = MusicContract.LimitText(DisplayGlyphs.FitForDisplay(rawAlbum), 127);
                bool canSeek = hasTimeline && (controls.IsPlaybackPositionEnabled || timeline.MaxSeekTime > timeline.MinSeekTime) && duration > 0;
                var sampled = new MusicStats(true, true, shownTitle, shownArtist, shownAlbum, playing, posSeconds, duration,
                    canPlayPause, controls.IsNextEnabled, controls.IsPreviousEnabled,
                    CanShuffle: controls.IsShuffleEnabled && shuffle.HasValue, Shuffle: shuffle == true,
                    CanRepeat: controls.IsRepeatEnabled && repeat.HasValue, Repeat: Math.Clamp((int)(repeat ?? MediaPlaybackAutoRepeatMode.None), 0, 2),
                    CanSeek: canSeek,
                    CanVolume: volume.Available, Volume: volume.Volume, Muted: volume.Muted,
                    ArtColor: artColor, Source: MusicContract.SourceName(appId, genres), ArtId: Cover?.Id ?? 0);
                providerStatus = "Windows media session available: " + sampled.Source;
                Volatile.Write(ref snapshot, sampled);
                SetPlayback(new PlaybackReport(rawTitle, rawArtist, rawAlbum, durationMs, reportedMs, reportedAt, playing, rate, effectiveSongId));
                return sampled;
            }
            finally { mediaGate.Release(); }
        }
        catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested) { throw; }
        catch (Exception error) when (error is COMException or InvalidOperationException or UnauthorizedAccessException or OperationCanceledException)
        {
            manager = null;
            providerStatus = "Windows media data unavailable: " + error.GetType().Name;
            Volatile.Write(ref snapshot, Empty(false));
            Watch(null);
            SetPlayback(null);
            return Snapshot;
        }
    }

    public async Task<MusicControlResult> ExecuteAsync(DeviceControl command, CancellationToken cancellationToken)
    {
        try
        {
            using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancellationToken);
            timeout.CancelAfter(TimeSpan.FromSeconds(3));
            await mediaGate.WaitAsync(timeout.Token);
            try
            {
                if (command.Action is "volume" or "mute")
                {
                    // The mixer session belongs to the player's audio stream, not its media session.
                    bool changed = audioProcess is { } process && (command.Action == "volume" ? AppAudio.SetVolume(process, command.Value) : AppAudio.ToggleMute(process));
                    return new(command.Id, changed, changed ? "" : "unavailable");
                }
                var session = await FindSessionAsync(timeout.Token);
                if (session is null) return new(command.Id, false, "unavailable");
                var playback = session.GetPlaybackInfo();
                var controls = playback?.Controls;
                if (playback is null || controls is null) return new(command.Id, false, "unavailable");
                bool ok;
                switch (command.Action)
                {
                    case "play_pause":
                        if (controls.IsPlayPauseToggleEnabled)
                            ok = await session.TryTogglePlayPauseAsync().AsTask(timeout.Token);
                        else if (playback.PlaybackStatus == GlobalSystemMediaTransportControlsSessionPlaybackStatus.Playing && controls.IsPauseEnabled)
                            ok = await session.TryPauseAsync().AsTask(timeout.Token);
                        else if (playback.PlaybackStatus != GlobalSystemMediaTransportControlsSessionPlaybackStatus.Playing && controls.IsPlayEnabled)
                            ok = await session.TryPlayAsync().AsTask(timeout.Token);
                        else return new(command.Id, false, "unsupported");
                        break;
                    case "next":
                        if (!controls.IsNextEnabled) return new(command.Id, false, "unsupported");
                        ok = await session.TrySkipNextAsync().AsTask(timeout.Token);
                        if (ok && !HasTimeline(session.GetTimelineProperties())) { virtualTimeline.Reset(); Signal(); }
                        break;
                    case "previous":
                        if (!controls.IsPreviousEnabled) return new(command.Id, false, "unsupported");
                        ok = await session.TrySkipPreviousAsync().AsTask(timeout.Token);
                        if (ok && !HasTimeline(session.GetTimelineProperties())) { virtualTimeline.Reset(); Signal(); }
                        break;
                    case "shuffle":
                        if (!controls.IsShuffleEnabled) return new(command.Id, false, "unsupported");
                        ok = await session.TryChangeShuffleActiveAsync(playback.IsShuffleActive != true).AsTask(timeout.Token);
                        break;
                    case "repeat":
                        if (!controls.IsRepeatEnabled) return new(command.Id, false, "unsupported");
                        // Spotify's own order, which most players share: off, the whole list, then the current track.
                        var next = playback.AutoRepeatMode switch
                        {
                            MediaPlaybackAutoRepeatMode.List => MediaPlaybackAutoRepeatMode.Track,
                            MediaPlaybackAutoRepeatMode.Track => MediaPlaybackAutoRepeatMode.None,
                            _ => MediaPlaybackAutoRepeatMode.List,
                        };
                        ok = await session.TryChangeAutoRepeatModeAsync(next).AsTask(timeout.Token);
                        break;
                    case "seek":
                        var timeline = session.GetTimelineProperties();
                        if (timeline is null || !(controls.IsPlaybackPositionEnabled || timeline.MaxSeekTime > timeline.MinSeekTime) || timeline.EndTime <= timeline.StartTime) return new(command.Id, false, "unsupported");
                        var minPos = timeline.MaxSeekTime > timeline.MinSeekTime ? timeline.MinSeekTime : timeline.StartTime;
                        var maxPos = timeline.MaxSeekTime > timeline.MinSeekTime ? timeline.MaxSeekTime : timeline.EndTime;
                        var target = timeline.StartTime + TimeSpan.FromSeconds(command.Value);
                        if (target < minPos) target = minPos;
                        if (target > maxPos) target = maxPos;
                        ok = await session.TryChangePlaybackPositionAsync(target.Ticks).AsTask(timeout.Token);
                        if (ok) Signal();
                        break;
                    default: return new(command.Id, false, "unsupported");
                }
                return new(command.Id, ok, ok ? "" : "failed");
            }
            finally { mediaGate.Release(); }
        }
        catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested) { throw; }
        catch (Exception error) when (error is COMException or InvalidOperationException or UnauthorizedAccessException or OperationCanceledException)
        {
            // A failed/timed-out command is never repeated: a skip may already have reached the player.
            return new(command.Id, false, "failed");
        }
    }

    // The cover is decoded in memory once per track. Only its accent color and a small RGB565
    // copy for the paired display leave this method; nothing is stored. Players can publish
    // a track a moment before its cover, so a missing cover is retried for a few polls.
    private async Task ArtAsync(GlobalSystemMediaTransportControlsSessionMediaProperties? media, CancellationToken cancellationToken)
    {
        string track = media is null ? "" : media.Title + "\n" + media.Artist + "\n" + media.AlbumTitle;
        if (track != artTrack) { artTrack = track; artColor = 0; artAttempts = 0; Volatile.Write(ref cover, null); }
        if (Cover is not null || artAttempts >= 5 || media?.Thumbnail is null) return;
        ++artAttempts;
        try
        {
            using var stream = await media.Thumbnail.OpenReadAsync().AsTask(cancellationToken);
            if (stream.Size == 0 || stream.Size > 8_388_608) return;
            var decoder = await BitmapDecoder.CreateAsync(stream).AsTask(cancellationToken);
            // Fill the square: scale the short side to the cover size and crop the long side.
            double scale = (double)CoverSize / Math.Min(decoder.OrientedPixelWidth, decoder.OrientedPixelHeight);
            uint width = (uint)Math.Max(CoverSize, Math.Round(decoder.OrientedPixelWidth * scale)), height = (uint)Math.Max(CoverSize, Math.Round(decoder.OrientedPixelHeight * scale));
            var transform = new BitmapTransform
            {
                ScaledWidth = width, ScaledHeight = height, InterpolationMode = BitmapInterpolationMode.Fant,
                Bounds = new BitmapBounds { X = (width - CoverSize) / 2u, Y = (height - CoverSize) / 2u, Width = CoverSize, Height = CoverSize },
            };
            var pixels = await decoder.GetPixelDataAsync(BitmapPixelFormat.Bgra8, BitmapAlphaMode.Straight, transform,
                ExifOrientationMode.RespectExifOrientation, ColorManagementMode.DoNotColorManage).AsTask(cancellationToken);
            var bgra = pixels.DetachPixelData();
            if (bgra.Length != CoverSize * CoverSize * 4) return;
            artColor = MusicContract.AccentColor(bgra);
            var rgb565 = MusicContract.Rgb565(bgra);
            Volatile.Write(ref cover, new AlbumCover(MusicContract.CoverId(rgb565), CoverSize, rgb565));
        }
        catch (Exception error) when (error is COMException or ArgumentException or InvalidOperationException or IOException or UnauthorizedAccessException) { }
    }

    private static bool HasTimeline(GlobalSystemMediaTransportControlsSessionTimelineProperties timeline) =>
        timeline.EndTime > timeline.StartTime || timeline.Position > timeline.StartTime || timeline.LastUpdatedTime >= DateTimeOffset.UnixEpoch;

    // A playing session with a real timeline wins (e.g., BetterNCM InfLink-rs over stock NetEase stub),
    // then Windows' current playing session, any playing session, current, then any other.
    private async Task<GlobalSystemMediaTransportControlsSession?> FindSessionAsync(CancellationToken cancellationToken)
    {
        manager ??= await GlobalSystemMediaTransportControlsSessionManager.RequestAsync().AsTask(cancellationToken);
        var sessions = manager.GetSessions().ToArray();
        if (sessions.Length == 0) return null;
        var current = manager.GetCurrentSession();
        static bool Playing(GlobalSystemMediaTransportControlsSession value)
        {
            try { return value.GetPlaybackInfo()?.PlaybackStatus == GlobalSystemMediaTransportControlsSessionPlaybackStatus.Playing; }
            catch (Exception error) when (error is COMException or InvalidOperationException) { return false; }
        }
        static bool SessionHasTimeline(GlobalSystemMediaTransportControlsSession value)
        {
            try { return value.GetTimelineProperties() is { } tl && HasTimeline(tl); }
            catch (Exception error) when (error is COMException or InvalidOperationException) { return false; }
        }
        if (current is not null && Playing(current) && SessionHasTimeline(current)) return current;
        return sessions.FirstOrDefault(s => Playing(s) && SessionHasTimeline(s))
            ?? (current is not null && Playing(current) ? current : null)
            ?? sessions.FirstOrDefault(Playing)
            ?? (current is not null && SessionHasTimeline(current) ? current : null)
            ?? sessions.FirstOrDefault(SessionHasTimeline)
            ?? current ?? sessions[0];
    }
}

// One queue per authenticated WebSocket connection. Never replay commands on reconnect.
public sealed class VirtualTimeline
{
    private string trackKey = "";
    private long baseMs;
    private DateTimeOffset baseAt;
    private bool playing;
    private bool active;

    public void Reset()
    {
        active = false;
        trackKey = "";
        baseMs = 0;
        playing = false;
    }

    public (long ReportedMs, DateTimeOffset ReportedAt) Advance(string key, bool isPlaying, double rate, DateTimeOffset now, long durationMs)
    {
        if (!active || key != trackKey)
        {
            active = true;
            trackKey = key;
            baseMs = 0;
            baseAt = now;
            playing = isPlaying;
        }
        else if (isPlaying != playing)
        {
            if (playing)
                baseMs = LyricsContract.PositionAt(baseMs, baseAt, true, rate, now, durationMs);
            baseAt = now;
            playing = isPlaying;
        }
        return (baseMs, baseAt);
    }
}

// Strictly read-only lookup of track ID and duration from NetEase Cloud Music's local playingList cache.
// Never reads cookies or account credentials.
internal sealed class NetEaseDurationLookup
{
    private readonly string path = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "Netease", "CloudMusic", "webdata", "file", "playingList");
    private DateTime lastWriteUtc;
    private (long SongId, string Name, string SimpName, string Artists, string SimpArtists, long DurationMs)[] entries = [];

    internal long FindMs(string title, string artist) => Find(title, artist).DurationMs;

    internal (long SongId, long DurationMs) Find(string title, string artist)
    {
        if (string.IsNullOrWhiteSpace(title)) return (0, 0);
        RefreshIfNeeded();
        string normTitle = LyricsContract.CleanText(title).ToLowerInvariant();
        string simpTitle = DisplayGlyphs.ToSimplifiedText(normTitle);
        string normArtist = LyricsContract.CleanText(artist).ToLowerInvariant();
        string simpArtist = DisplayGlyphs.ToSimplifiedText(normArtist);
        (long SongId, long DurationMs) fallback = (0, 0);
        foreach (var e in entries)
        {
            if (e.Name != normTitle && e.SimpName != simpTitle) continue;
            bool artistHit = normArtist.Length == 0
                || e.Artists.Contains(normArtist, StringComparison.Ordinal) || normArtist.Contains(e.Artists, StringComparison.Ordinal)
                || e.SimpArtists.Contains(simpArtist, StringComparison.Ordinal) || simpArtist.Contains(e.SimpArtists, StringComparison.Ordinal);
            if (artistHit) return (e.SongId, e.DurationMs);
            if (fallback.DurationMs == 0) fallback = (e.SongId, e.DurationMs);
        }
        return fallback;
    }

    private void RefreshIfNeeded()
    {
        try
        {
            if (!File.Exists(path)) return;
            var info = new FileInfo(path);
            if (info.Length == 0 || info.Length > 8_388_608) return;
            if (info.LastWriteTimeUtc == lastWriteUtc && entries.Length > 0) return;
            string raw;
            using (var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete))
            using (var sr = new StreamReader(fs, System.Text.Encoding.UTF8, detectEncodingFromByteOrderMarks: true))
                raw = sr.ReadToEnd();
            using var doc = System.Text.Json.JsonDocument.Parse(raw);
            lastWriteUtc = info.LastWriteTimeUtc;
            if (!doc.RootElement.TryGetProperty("list", out var list) || list.ValueKind != System.Text.Json.JsonValueKind.Array) return;
            var parsed = new List<(long, string, string, string, string, long)>();
            foreach (var item in list.EnumerateArray())
            {
                if (item.ValueKind != System.Text.Json.JsonValueKind.Object) continue;
                var track = item.TryGetProperty("track", out var nested) && nested.ValueKind == System.Text.Json.JsonValueKind.Object ? nested : item;
                string? name = CodexContract.String(track, "name");
                if (string.IsNullOrWhiteSpace(name)) continue;
                long songId = 0;
                if (track.TryGetProperty("id", out var idEl) && idEl.ValueKind == System.Text.Json.JsonValueKind.Number && idEl.TryGetInt64(out long sid) && sid > 0) songId = sid;
                long dur = 0;
                if (track.TryGetProperty("duration", out var dEl) && dEl.ValueKind == System.Text.Json.JsonValueKind.Number && dEl.TryGetInt64(out long dm)) dur = dm;
                else if (track.TryGetProperty("dt", out var dtEl) && dtEl.ValueKind == System.Text.Json.JsonValueKind.Number && dtEl.TryGetInt64(out long dtm)) dur = dtm;
                if (dur <= 0 || dur > LyricsContract.MaxPositionMs) continue;
                var artistNames = new List<string>();
                foreach (string key in new[] { "artists", "ar" })
                {
                    if (!track.TryGetProperty(key, out var arr) || arr.ValueKind != System.Text.Json.JsonValueKind.Array) continue;
                    foreach (var a in arr.EnumerateArray())
                    {
                        string? an = CodexContract.String(a, "name");
                        if (!string.IsNullOrWhiteSpace(an)) artistNames.Add(LyricsContract.CleanText(an).ToLowerInvariant());
                    }
                    if (artistNames.Count > 0) break;
                }
                string normName = LyricsContract.CleanText(name).ToLowerInvariant();
                string joinedArtists = string.Join('/', artistNames);
                parsed.Add((songId, normName, DisplayGlyphs.ToSimplifiedText(normName), joinedArtists, DisplayGlyphs.ToSimplifiedText(joinedArtists), dur));
            }
            entries = parsed.ToArray();
        }
        catch { }
    }
}

public sealed class MusicControlQueue
{
    private readonly Channel<DeviceControl> queue = Channel.CreateBounded<DeviceControl>(new BoundedChannelOptions(8) { SingleReader = true, SingleWriter = true, FullMode = BoundedChannelFullMode.Wait });
    private readonly ControlSequence sequence = new();
    private MusicControlResult result = new(0, false, "");
    public MusicControlResult Result => Volatile.Read(ref result);

    public bool Enqueue(DeviceControl command)
    {
        if (!sequence.Accept(command)) return false;
        if (!queue.Writer.TryWrite(command)) SetResult(new(command.Id, false, "failed"));
        return true;
    }
    private void SetResult(MusicControlResult value)
    {
        MusicControlResult previous;
        do
        {
            previous = Result;
            if (previous.Id >= value.Id) return;
        } while (!ReferenceEquals(Interlocked.CompareExchange(ref result, value, previous), previous));
    }
    // Focus requests from the needs-you alert, Shortcuts taps, Audio faders and the Pins app share the queue, ordering and replay checks.
    public async Task RunAsync(MediaSessions media, Func<DeviceControl, MusicControlResult> focus, CancellationToken cancellationToken,
        Func<DeviceControl, CancellationToken, Task<MusicControlResult>>? shortcut = null, Func<DeviceControl, MusicControlResult>? mixer = null,
        Func<DeviceControl, MusicControlResult>? pins = null, Func<DeviceControl, MusicControlResult>? extra = null)
    {
        await foreach (var command in queue.Reader.ReadAllAsync(cancellationToken))
        {
            cancellationToken.ThrowIfCancellationRequested();
            MusicControlResult outcome;
            try
            {
                outcome = command.Action == "focus" ? focus(command) :
                    command.Action == "shortcut" ? (shortcut is null ? new(command.Id, false, "unsupported") : await shortcut(command, cancellationToken)) :
                    command.Action is "mixer_volume" or "mixer_mute" ? (mixer is null ? new(command.Id, false, "unsupported") : mixer(command)) :
                    command.Action is "pin_remove" or "pin_clear" ? (pins is null ? new(command.Id, false, "unsupported") : pins(command)) :
                    command.Action is "lyrics_offset" or "lyrics_bilingual" or "standby_next" or "pet_rested" ? (extra is null ? new(command.Id, false, "unsupported") : extra(command)) :
                    await media.ExecuteAsync(command, cancellationToken);
            }
            catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested) { throw; }
            catch (Exception error)
            {
                Log.Write("Control failed: " + error.GetType().Name);
                outcome = new(command.Id, false, "failed");
            }
            cancellationToken.ThrowIfCancellationRequested();
            SetResult(outcome);
        }
    }
}
