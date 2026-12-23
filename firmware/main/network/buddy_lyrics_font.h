#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Per-track dynamic lyrics glyph atlas (CLF1), kept in PSRAM.
 * Little-endian header (16 B) + sorted glyph table (N * 16 B) + continuous 4-bpp bitmaps
 * (LVGL 8 format: high nibble first, no per-row padding). */
#define BUDDY_LYRICS_FONT_HEADER_BYTES 16U
#define BUDDY_LYRICS_FONT_ENTRY_BYTES  16U
#define BUDDY_LYRICS_FONT_MAX_GLYPHS   768U
#define BUDDY_LYRICS_FONT_MAX_BYTES    262144U
#define BUDDY_LYRICS_FONT_MAX_BOX      64U

typedef struct {
    uint32_t codepoint;
    uint32_t bitmap_offset;
    uint16_t adv_w;
    uint8_t box_w;
    uint8_t box_h;
    int8_t ofs_x;
    int8_t ofs_y;
} buddy_lyrics_font_glyph_t;

typedef struct {
    uint32_t doc_id;
    uint16_t glyph_count;
    uint8_t line_height;
    uint8_t base_line;
    uint8_t bpp;
    const uint8_t *raw;
    size_t raw_size;
    size_t bitmap_base;
} buddy_lyrics_font_t;

/* Validates a CLF1 buffer strictly and populates `out` pointing into `data`.
 * Does not allocate or take ownership of `data`. */
bool buddy_lyrics_font_parse(const uint8_t *data, size_t size, buddy_lyrics_font_t *out);

/* Binary-searches for `codepoint` in a validated atlas. Returns true when found;
 * `out_bitmap` is set to NULL for empty boxes (space glyphs). */
bool buddy_lyrics_font_find(const buddy_lyrics_font_t *font, uint32_t codepoint,
                            buddy_lyrics_font_glyph_t *out_glyph, const uint8_t **out_bitmap);
