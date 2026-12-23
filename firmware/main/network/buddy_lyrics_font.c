#include "buddy_lyrics_font.h"

#include <limits.h>
#include <string.h>

static uint16_t read_u16_le(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t read_u32_le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static size_t bitmap_byte_len(uint8_t box_w, uint8_t box_h)
{
    if (box_w == 0 || box_h == 0) return 0;
    return ((size_t)box_w * (size_t)box_h + 1U) / 2U;
}

bool buddy_lyrics_font_parse(const uint8_t *data, size_t size, buddy_lyrics_font_t *out)
{
    if (!data || !out) return false;
    memset(out, 0, sizeof(*out));
    if (size < BUDDY_LYRICS_FONT_HEADER_BYTES || size > BUDDY_LYRICS_FONT_MAX_BYTES) return false;
    if (memcmp(data, "CLF1", 4) != 0) return false;

    uint32_t doc_id = read_u32_le(data + 4);
    uint16_t count = read_u16_le(data + 8);
    uint8_t line_height = data[10];
    uint8_t base_line = data[11];
    uint8_t bpp = data[12];
    uint8_t flags = data[13];
    uint16_t reserved = read_u16_le(data + 14);

    if (doc_id < 1U || doc_id > (uint32_t)INT_MAX) return false;
    if (count < 1U || count > BUDDY_LYRICS_FONT_MAX_GLYPHS) return false;
    if (line_height < 20U || line_height > 64U) return false;
    if (base_line > line_height || bpp != 4U || flags != 0U || reserved != 0U) return false;

    size_t bitmap_base = BUDDY_LYRICS_FONT_HEADER_BYTES + (size_t)count * BUDDY_LYRICS_FONT_ENTRY_BYTES;
    if (bitmap_base > size) return false;
    size_t bitmap_len = size - bitmap_base;

    uint32_t prev_cp = 0U;
    for (uint16_t i = 0; i < count; ++i) {
        const uint8_t *e = data + BUDDY_LYRICS_FONT_HEADER_BYTES + (size_t)i * BUDDY_LYRICS_FONT_ENTRY_BYTES;
        uint32_t cp = read_u32_le(e);
        uint32_t bm_ofs = read_u32_le(e + 4);
        uint16_t adv_w = read_u16_le(e + 8);
        uint8_t box_w = e[10];
        uint8_t box_h = e[11];
        int8_t ofs_x = (int8_t)e[12];
        int8_t ofs_y = (int8_t)e[13];
        uint16_t entry_res = read_u16_le(e + 14);

        if (cp < 1U || cp > 0x10FFFFU || cp <= prev_cp) return false;
        prev_cp = cp;
        if (adv_w > 128U || box_w > BUDDY_LYRICS_FONT_MAX_BOX || box_h > BUDDY_LYRICS_FONT_MAX_BOX) return false;
        if (ofs_x < -32 || ofs_x > 64 || ofs_y < -32 || ofs_y > 64 || entry_res != 0U) return false;

        size_t needed = bitmap_byte_len(box_w, box_h);
        if ((size_t)bm_ofs > bitmap_len || needed > bitmap_len - (size_t)bm_ofs) return false;
    }

    out->doc_id = doc_id;
    out->glyph_count = count;
    out->line_height = line_height;
    out->base_line = base_line;
    out->bpp = bpp;
    out->raw = data;
    out->raw_size = size;
    out->bitmap_base = bitmap_base;
    return true;
}

bool buddy_lyrics_font_find(const buddy_lyrics_font_t *font, uint32_t codepoint,
                            buddy_lyrics_font_glyph_t *out_glyph, const uint8_t **out_bitmap)
{
    if (!font || !font->raw || font->glyph_count == 0U || codepoint == 0U) return false;
    int low = 0;
    int high = (int)font->glyph_count - 1;
    while (low <= high) {
        int mid = low + (high - low) / 2;
        const uint8_t *e = font->raw + BUDDY_LYRICS_FONT_HEADER_BYTES + (size_t)mid * BUDDY_LYRICS_FONT_ENTRY_BYTES;
        uint32_t cp = read_u32_le(e);
        if (cp == codepoint) {
            uint32_t bm_ofs = read_u32_le(e + 4);
            uint8_t box_w = e[10];
            uint8_t box_h = e[11];
            if (out_glyph) {
                out_glyph->codepoint = cp;
                out_glyph->bitmap_offset = bm_ofs;
                out_glyph->adv_w = read_u16_le(e + 8);
                out_glyph->box_w = box_w;
                out_glyph->box_h = box_h;
                out_glyph->ofs_x = (int8_t)e[12];
                out_glyph->ofs_y = (int8_t)e[13];
            }
            if (out_bitmap) {
                *out_bitmap = (box_w > 0U && box_h > 0U) ? (font->raw + font->bitmap_base + bm_ofs) : NULL;
            }
            return true;
        }
        if (cp < codepoint) low = mid + 1;
        else high = mid - 1;
    }
    return false;
}
