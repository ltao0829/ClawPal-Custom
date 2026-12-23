using System.Drawing;
using System.Drawing.Imaging;
using System.Drawing.Text;
using System.Runtime.InteropServices;
using System.Text;

namespace ClawPal.Companion;

// Rasterizes the unique glyphs used by one synced song's lyrics into a 22..44 px Bold
// LVGL-compatible CLF1 4-bpp atlas using Windows GDI+ (Microsoft YaHei UI Bold).
public static class LyricsFontBuilder
{
    public const int DefaultFontSizePx = 30;
    public const int MinFontSizePx = 22;
    public const int MaxFontSizePx = 44;
    private const int CanvasSize = 80;
    private const int OriginX = 14;
    private const int OriginY = 12;
    private const byte AlphaThreshold = 8;

    private static readonly object CacheLock = new();
    private static int cachedDocId;
    private static int cachedFontSize;
    private static byte[]? cachedPack;

    public static byte[]? BuildForDocument(LyricsDocument document, int fontSizePx = DefaultFontSizePx)
    {
        if (document.Kind != LyricsKind.Synced || document.Id < 1 || document.Lines.Count == 0)
            return null;

        int size = Math.Clamp(fontSizePx, MinFontSizePx, MaxFontSizePx);
        lock (CacheLock)
        {
            if (cachedDocId == document.Id && cachedFontSize == size && cachedPack is not null)
                return cachedPack;
        }

        var codepoints = CollectCodepoints(document);
        if (codepoints.Count == 0) return null;

        byte[]? pack = Rasterize(document.Id, size, codepoints);
        lock (CacheLock)
        {
            cachedDocId = document.Id;
            cachedFontSize = size;
            cachedPack = pack;
        }
        return pack;
    }

    private static List<int> CollectCodepoints(LyricsDocument document)
    {
        var freq = new Dictionary<int, int>();
        foreach (var line in document.Lines)
        {
            if (string.IsNullOrEmpty(line.Text)) continue;
            foreach (var rune in line.Text.EnumerateRunes())
            {
                if (rune.Value < 0x20) continue;
                freq[rune.Value] = freq.GetValueOrDefault(rune.Value) + 1;
            }
        }
        if (freq.Count == 0) return [];
        freq.TryAdd(0x20, int.MaxValue);

        // If a track somehow exceeds MaxGlyphs, keep the most frequent characters.
        return freq
            .OrderByDescending(kv => kv.Value)
            .ThenBy(kv => kv.Key)
            .Take(LyricsFontContract.MaxGlyphs)
            .Select(kv => kv.Key)
            .OrderBy(cp => cp)
            .ToList();
    }

    private static Font CreateFont(float fontSizePx)
    {
        foreach (string familyName in new[] { "Microsoft YaHei UI", "Microsoft YaHei", "Segoe UI" })
        {
            try
            {
                using var family = new FontFamily(familyName);
                if (family.IsStyleAvailable(FontStyle.Bold))
                    return new Font(familyName, fontSizePx, FontStyle.Bold, GraphicsUnit.Pixel);
                if (family.IsStyleAvailable(FontStyle.Regular))
                    return new Font(familyName, fontSizePx, FontStyle.Regular, GraphicsUnit.Pixel);
            }
            catch (ArgumentException) { }
        }
        var fallback = SystemFonts.DefaultFont.FontFamily;
        return new Font(fallback, fontSizePx, fallback.IsStyleAvailable(FontStyle.Bold) ? FontStyle.Bold : FontStyle.Regular, GraphicsUnit.Pixel);
    }

    private static byte[]? Rasterize(int docId, int fontSizePx, List<int> codepoints)
    {
        byte targetLineHeight = (byte)Math.Clamp((int)Math.Round(fontSizePx * 1.27), 28, 60);
        byte targetBaseLine = (byte)Math.Clamp((int)Math.Round(targetLineHeight * 0.21), 5, 13);
        int advMax = Math.Min(128, Math.Max(64, fontSizePx + 12));

        using var font = CreateFont(fontSizePx);
        var family = font.FontFamily;
        int emHeight = Math.Max(1, family.GetEmHeight(font.Style));
        double ascentPx = family.GetCellAscent(font.Style) / (double)emHeight * fontSizePx;
        int canvasBaselineY = OriginY + (int)Math.Round(ascentPx);

        using var bitmap = new Bitmap(CanvasSize, CanvasSize, PixelFormat.Format32bppArgb);
        using var graphics = Graphics.FromImage(bitmap);
        graphics.TextRenderingHint = TextRenderingHint.AntiAlias;
        graphics.PixelOffsetMode = System.Drawing.Drawing2D.PixelOffsetMode.HighQuality;
        using var format = new StringFormat(StringFormat.GenericTypographic)
        {
            FormatFlags = StringFormatFlags.MeasureTrailingSpaces | StringFormatFlags.NoClip,
        };

        var rect = new Rectangle(0, 0, CanvasSize, CanvasSize);
        var bgra = new byte[CanvasSize * CanvasSize * 4];
        var alphaBuf = new byte[CanvasSize * CanvasSize];
        var glyphs = new List<LyricsGlyph>(codepoints.Count);

        foreach (int cp in codepoints)
        {
            if (cp == 0x20 || cp == 0x3000)
            {
                ushort spaceAdv = (ushort)(cp == 0x3000 ? fontSizePx : Math.Max(7, (int)Math.Round(fontSizePx * 0.34)));
                glyphs.Add(new LyricsGlyph(cp, spaceAdv, 0, 0, 0, 0, []));
                continue;
            }

            string text = char.ConvertFromUtf32(cp);
            graphics.Clear(Color.Transparent);
            graphics.DrawString(text, font, Brushes.White, new PointF(OriginX, OriginY), format);
            graphics.Flush();

            var data = bitmap.LockBits(rect, ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
            try
            {
                int stride = data.Stride;
                if (stride == CanvasSize * 4)
                {
                    Marshal.Copy(data.Scan0, bgra, 0, bgra.Length);
                }
                else
                {
                    for (int y = 0; y < CanvasSize; y++)
                        Marshal.Copy(IntPtr.Add(data.Scan0, y * stride), bgra, y * CanvasSize * 4, CanvasSize * 4);
                }
            }
            finally
            {
                bitmap.UnlockBits(data);
            }

            int minX = CanvasSize, minY = CanvasSize, maxX = -1, maxY = -1;
            for (int y = 0; y < CanvasSize; y++)
            {
                int rowBase = y * CanvasSize * 4;
                for (int x = 0; x < CanvasSize; x++)
                {
                    byte a = bgra[rowBase + x * 4 + 3];
                    if (a >= AlphaThreshold)
                    {
                        if (x < minX) minX = x;
                        if (x > maxX) maxX = x;
                        if (y < minY) minY = y;
                        if (y > maxY) maxY = y;
                    }
                }
            }

            SizeF measured = graphics.MeasureString(text, font, new PointF(0, 0), format);
            if (maxX < minX || maxY < minY)
            {
                int blankAdv = Math.Clamp((int)Math.Round(measured.Width), cp >= 0x2E80 ? Math.Max(20, fontSizePx - 2) : 8, advMax);
                glyphs.Add(new LyricsGlyph(cp, (ushort)blankAdv, 0, 0, 0, 0, []));
                continue;
            }

            int boxW = Math.Min(LyricsFontContract.MaxBoxDim, maxX - minX + 1);
            int boxH = Math.Min(LyricsFontContract.MaxBoxDim, maxY - minY + 1);
            int ofsXInt = Math.Clamp(minX - OriginX, -32, 64);
            int ofsYInt = Math.Clamp(canvasBaselineY - (minY + boxH), -32, 64);

            int advMin = Math.Max(1, boxW + Math.Max(0, ofsXInt));
            if (cp >= 0x2E80) advMin = Math.Max(advMin, Math.Min(64, boxW + 2));
            int advW = Math.Clamp((int)Math.Round(measured.Width), advMin, advMax);

            for (int y = 0; y < boxH; y++)
            {
                int srcRow = (minY + y) * CanvasSize * 4;
                int dstRow = y * boxW;
                for (int x = 0; x < boxW; x++)
                    alphaBuf[dstRow + x] = bgra[srcRow + (minX + x) * 4 + 3];
            }

            byte[] packed = LyricsFontContract.Pack4Bpp(alphaBuf.AsSpan(0, boxW * boxH), boxW, boxH);
            glyphs.Add(new LyricsGlyph(cp, (ushort)advW, (byte)boxW, (byte)boxH, (sbyte)ofsXInt, (sbyte)ofsYInt, packed));
        }

        if (glyphs.Count == 0) return null;
        return LyricsFontContract.Encode(docId, targetLineHeight, targetBaseLine, glyphs);
    }
}
