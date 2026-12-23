using System.Buffers.Binary;
using System.Text;

namespace ClawPal.Companion;

public sealed record LyricsGlyph(int Codepoint, ushort AdvW, byte BoxW, byte BoxH, sbyte OfsX, sbyte OfsY, byte[] Bitmap);

// Pure binary format contract for per-track dynamic lyrics glyph atlases (CLF1).
// Sent over signed HTTP POST /lyrics-font and kept in ESP32-S3 PSRAM.
// All multi-byte fields are little-endian. Bitmaps are LVGL 8 4-bpp continuously bit-packed
// (high nibble first, no row padding).
public static class LyricsFontContract
{
    public const int HeaderBytes = 16;
    public const int GlyphEntryBytes = 16;
    public const int MaxGlyphs = 768;
    public const int MaxBodyBytes = 262_144;
    public const int MaxBoxDim = 64;
    public const int MinLineHeight = 20;
    public const int MaxLineHeight = 64;
    public const int Bpp = 4;
    public const int MaxCodepoint = 0x10FFFF;

    private static ReadOnlySpan<byte> Magic => "CLF1"u8;

    public static int BitmapByteLength(int boxW, int boxH) =>
        boxW <= 0 || boxH <= 0 ? 0 : (boxW * boxH + 1) / 2;

    // Continuously bit-packs row-major 8-bit alpha values into LVGL 8 4-bpp (no per-row byte padding).
    public static byte[] Pack4Bpp(ReadOnlySpan<byte> alphaPixels, int boxW, int boxH)
    {
        if (boxW < 0 || boxH < 0 || boxW > MaxBoxDim || boxH > MaxBoxDim)
            throw new ArgumentOutOfRangeException(nameof(boxW), "Glyph box exceeds CLF1 bounds.");
        int pixelCount = boxW * boxH;
        if (pixelCount == 0) return [];
        if (alphaPixels.Length < pixelCount)
            throw new ArgumentException("Alpha pixel buffer is shorter than boxW * boxH.", nameof(alphaPixels));

        byte[] packed = new byte[(pixelCount + 1) / 2];
        for (int i = 0; i < pixelCount; i++)
        {
            byte q = (byte)Math.Clamp((alphaPixels[i] * 15 + 127) / 255, 0, 15);
            if ((i & 1) == 0) packed[i >> 1] = (byte)(q << 4);
            else packed[i >> 1] |= q;
        }
        return packed;
    }

    public static byte[] Encode(int docId, byte lineHeight, byte baseLine, IEnumerable<LyricsGlyph> glyphs)
    {
        if (docId < 1) throw new ArgumentOutOfRangeException(nameof(docId), "Document ID must be positive.");
        if (lineHeight < MinLineHeight || lineHeight > MaxLineHeight)
            throw new ArgumentOutOfRangeException(nameof(lineHeight), "Line height must be within 20..64.");
        if (baseLine > lineHeight)
            throw new ArgumentOutOfRangeException(nameof(baseLine), "Baseline cannot exceed line height.");
        ArgumentNullException.ThrowIfNull(glyphs);

        var unique = new SortedDictionary<int, LyricsGlyph>();
        foreach (var g in glyphs)
        {
            if (g.Codepoint < 1 || g.Codepoint > MaxCodepoint) continue;
            if (g.BoxW > MaxBoxDim || g.BoxH > MaxBoxDim) continue;
            if (g.AdvW > 128) continue;
            if (g.OfsX < -32 || g.OfsX > 64 || g.OfsY < -32 || g.OfsY > 64) continue;
            int expected = BitmapByteLength(g.BoxW, g.BoxH);
            if (g.Bitmap.Length != expected)
                throw new ArgumentException($"Glyph U+{g.Codepoint:X4} bitmap length {g.Bitmap.Length} != expected {expected}.", nameof(glyphs));
            unique.TryAdd(g.Codepoint, g);
        }

        if (unique.Count == 0)
            throw new ArgumentException("At least one valid glyph is required.", nameof(glyphs));

        // Trim tail glyphs if count or total byte budget is exceeded.
        var kept = new List<LyricsGlyph>(Math.Min(unique.Count, MaxGlyphs));
        long bitmapBytes = 0;
        foreach (var g in unique.Values)
        {
            if (kept.Count >= MaxGlyphs) break;
            long nextCount = kept.Count + 1;
            long nextBitmap = bitmapBytes + g.Bitmap.Length;
            long nextTotal = HeaderBytes + nextCount * GlyphEntryBytes + nextBitmap;
            if (nextTotal > MaxBodyBytes) break;
            kept.Add(g);
            bitmapBytes = nextBitmap;
        }

        if (kept.Count == 0)
            throw new InvalidOperationException("No glyph fits within MaxBodyBytes.");

        int totalBytes = HeaderBytes + kept.Count * GlyphEntryBytes + (int)bitmapBytes;
        byte[] output = new byte[totalBytes];
        Span<byte> span = output;

        // 16-byte header
        Magic.CopyTo(span[..4]);
        BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(4, 4), (uint)docId);
        BinaryPrimitives.WriteUInt16LittleEndian(span.Slice(8, 2), (ushort)kept.Count);
        span[10] = lineHeight;
        span[11] = baseLine;
        span[12] = Bpp;
        span[13] = 0; // flags
        BinaryPrimitives.WriteUInt16LittleEndian(span.Slice(14, 2), 0); // reserved

        int tablePos = HeaderBytes;
        int bitmapBase = HeaderBytes + kept.Count * GlyphEntryBytes;
        int bitmapCursor = 0;
        foreach (var g in kept)
        {
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(tablePos, 4), (uint)g.Codepoint);
            BinaryPrimitives.WriteUInt32LittleEndian(span.Slice(tablePos + 4, 4), (uint)bitmapCursor);
            BinaryPrimitives.WriteUInt16LittleEndian(span.Slice(tablePos + 8, 2), g.AdvW);
            span[tablePos + 10] = g.BoxW;
            span[tablePos + 11] = g.BoxH;
            span[tablePos + 12] = unchecked((byte)g.OfsX);
            span[tablePos + 13] = unchecked((byte)g.OfsY);
            BinaryPrimitives.WriteUInt16LittleEndian(span.Slice(tablePos + 14, 2), 0); // reserved
            tablePos += GlyphEntryBytes;

            if (g.Bitmap.Length > 0)
            {
                g.Bitmap.CopyTo(span.Slice(bitmapBase + bitmapCursor, g.Bitmap.Length));
                bitmapCursor += g.Bitmap.Length;
            }
        }
        return output;
    }

    public static bool TryValidate(ReadOnlySpan<byte> data, out int docId, out int glyphCount, out byte lineHeight, out byte baseLine)
    {
        docId = 0;
        glyphCount = 0;
        lineHeight = 0;
        baseLine = 0;

        if (data.Length < HeaderBytes || data.Length > MaxBodyBytes) return false;
        if (!data[..4].SequenceEqual(Magic)) return false;

        uint rawDocId = BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(4, 4));
        ushort rawCount = BinaryPrimitives.ReadUInt16LittleEndian(data.Slice(8, 2));
        byte lh = data[10];
        byte bl = data[11];
        byte bpp = data[12];
        byte flags = data[13];
        ushort reserved = BinaryPrimitives.ReadUInt16LittleEndian(data.Slice(14, 2));

        if (rawDocId < 1 || rawDocId > int.MaxValue) return false;
        if (rawCount < 1 || rawCount > MaxGlyphs) return false;
        if (lh < MinLineHeight || lh > MaxLineHeight) return false;
        if (bl > lh || bpp != Bpp || flags != 0 || reserved != 0) return false;

        int bitmapBase = HeaderBytes + rawCount * GlyphEntryBytes;
        if (bitmapBase > data.Length) return false;
        int bitmapLen = data.Length - bitmapBase;

        uint prevCp = 0;
        for (int i = 0; i < rawCount; i++)
        {
            int pos = HeaderBytes + i * GlyphEntryBytes;
            uint cp = BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(pos, 4));
            uint bmOfs = BinaryPrimitives.ReadUInt32LittleEndian(data.Slice(pos + 4, 4));
            ushort advW = BinaryPrimitives.ReadUInt16LittleEndian(data.Slice(pos + 8, 2));
            byte boxW = data[pos + 10];
            byte boxH = data[pos + 11];
            sbyte ofsX = unchecked((sbyte)data[pos + 12]);
            sbyte ofsY = unchecked((sbyte)data[pos + 13]);
            ushort entryRes = BinaryPrimitives.ReadUInt16LittleEndian(data.Slice(pos + 14, 2));

            if (cp < 1 || cp > MaxCodepoint || cp <= prevCp) return false;
            prevCp = cp;
            if (advW > 128 || boxW > MaxBoxDim || boxH > MaxBoxDim) return false;
            if (ofsX < -32 || ofsX > 64 || ofsY < -32 || ofsY > 64 || entryRes != 0) return false;

            int needed = BitmapByteLength(boxW, boxH);
            if (bmOfs > (uint)bitmapLen || needed > bitmapLen - (int)bmOfs) return false;
        }

        docId = (int)rawDocId;
        glyphCount = rawCount;
        lineHeight = lh;
        baseLine = bl;
        return true;
    }
}
