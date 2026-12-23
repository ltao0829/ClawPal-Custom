using System.Drawing.Drawing2D;
using System.Drawing.Imaging;

namespace ClawPal.Companion;

public sealed record StandbyPhoto(int Id, byte[] Jpeg);

public sealed class StandbyPhotos
{
    public const int TargetWidth = 800, TargetHeight = 440;
    public const int MaxBytes = 196_608;
    private static readonly string[] Extensions = [".jpg", ".jpeg", ".png", ".bmp"];

    private readonly object gate = new();
    private string loadedFolder = "";
    private string[] files = [];
    private int index;
    private int nextId = Random.Shared.Next(1, 1_000_000);
    private DateTimeOffset lastSwitchAt = DateTimeOffset.MinValue;
    private StandbyPhoto? current;

    public Func<string> Folder { get; init; } = () => "";
    public Func<int> IntervalSeconds { get; init; } = () => 60;
    public Func<bool> Active { get; init; } = () => true;

    public StandbyPhoto? Current { get { lock (gate) return current; } }

    public void Next()
    {
        lock (gate)
        {
            if (files.Length == 0) return;
            index = (index + 1) % files.Length;
            lastSwitchAt = DateTimeOffset.MinValue;
        }
        Refresh(forceAdvance: false);
    }

    public StandbyPhoto? Refresh(bool forceAdvance = false)
    {
        string folder = (Folder() ?? "").Trim();
        if (folder.Length == 0 || !Directory.Exists(folder))
        {
            lock (gate) { loadedFolder = ""; files = []; current = null; }
            return null;
        }
        string[] list;
        string? path = null;
        bool needEncode = false;
        var now = DateTimeOffset.UtcNow;
        int interval = Math.Clamp(IntervalSeconds(), 15, 3600);
        lock (gate)
        {
            if (!string.Equals(loadedFolder, folder, StringComparison.OrdinalIgnoreCase))
            {
                try
                {
                    list = Directory.EnumerateFiles(folder)
                        .Where(f => Extensions.Contains(Path.GetExtension(f).ToLowerInvariant(), StringComparer.Ordinal))
                        .OrderBy(f => f, StringComparer.OrdinalIgnoreCase)
                        .Take(200)
                        .ToArray();
                }
                catch { list = []; }
                loadedFolder = folder;
                files = list;
                index = 0;
                current = null;
                lastSwitchAt = DateTimeOffset.MinValue;
            }
            if (files.Length == 0) { current = null; return null; }
            if (current is null)
            {
                needEncode = true;
            }
            else if (forceAdvance || (Active() && files.Length > 1 && (now - lastSwitchAt).TotalSeconds >= interval))
            {
                index = (index + 1) % files.Length;
                needEncode = true;
            }
            if (!needEncode) return current;
            path = files[index % files.Length];
        }
        try
        {
            using var image = Image.FromFile(path);
            byte[]? jpeg = EncodeCoverJpeg(image, TargetWidth, TargetHeight, MaxBytes);
            if (jpeg is null || jpeg.Length == 0) return Current;
            lock (gate)
            {
                int id = nextId == int.MaxValue ? 1 : ++nextId;
                current = new StandbyPhoto(id, jpeg);
                lastSwitchAt = now;
                return current;
            }
        }
        catch
        {
            return Current;
        }
    }

    public static byte[]? EncodeCoverJpeg(Image source, int width, int height, int maxBytes)
    {
        if (source.Width <= 0 || source.Height <= 0 || width <= 0 || height <= 0) return null;
        using var canvas = new Bitmap(width, height, PixelFormat.Format24bppRgb);
        using (var g = Graphics.FromImage(canvas))
        {
            g.Clear(Color.Black);
            g.InterpolationMode = InterpolationMode.HighQualityBicubic;
            g.SmoothingMode = SmoothingMode.HighQuality;
            g.PixelOffsetMode = PixelOffsetMode.HighQuality;
            double scale = Math.Max((double)width / source.Width, (double)height / source.Height);
            float drawW = (float)(source.Width * scale);
            float drawH = (float)(source.Height * scale);
            float x = (width - drawW) / 2f;
            float y = (height - drawH) / 2f;
            g.DrawImage(source, x, y, drawW, drawH);
        }
        var codec = ImageCodecInfo.GetImageEncoders().FirstOrDefault(c => c.FormatID == ImageFormat.Jpeg.Guid);
        if (codec is null) return null;
        foreach (long quality in new long[] { 84, 72, 60, 48 })
        {
            using var ms = new MemoryStream();
            using var parameters = new EncoderParameters(1);
            parameters.Param[0] = new EncoderParameter(System.Drawing.Imaging.Encoder.Quality, quality);
            canvas.Save(ms, codec, parameters);
            if (ms.Length <= maxBytes) return ms.ToArray();
        }
        return null;
    }
}
