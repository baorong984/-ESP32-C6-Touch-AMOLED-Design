#include "pet_font.h"

#include <string.h>

#include "pet_crc.h"
#include "pet_font_noto.h"

#define GLYPH_BYTES ((size_t)PET_FONT_SIZE_MAX * PET_FONT_GLYPH_H_MAX)
#define BLOB_BYTES (GLYPH_BYTES * PET_FONT_GLYPH_MAX)

typedef struct {
    uint32_t cp;
    uint16_t adv;
    uint16_t w;
    uint16_t h;
    int16_t ofs_x;
    int16_t ofs_y;
    size_t offset;
} glyph_t;

static uint8_t s_blob[BLOB_BYTES];
static glyph_t s_glyphs[PET_FONT_GLYPH_MAX];
static lv_font_t s_font;

static uint16_t s_size = PET_FONT_SIZE_MAX;
static uint16_t s_count;
static size_t s_bytes;
static bool s_staging;
static bool s_valid;

static const glyph_t *find_glyph(uint32_t cp)
{
    for (uint16_t i = 0; i < s_count; i++) {
        if (s_glyphs[i].cp == cp) {
            return &s_glyphs[i];
        }
    }
    return NULL;
}

static bool glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc_out,
                      uint32_t letter, uint32_t letter_next)
{
    const glyph_t *g;

    if (!s_valid) {
        return false;
    }
    g = find_glyph(letter);
    if (!g) {
        return false;
    }

    dsc_out->format = LV_FONT_GLYPH_FORMAT_A8;
    dsc_out->adv_w = g->adv;
    dsc_out->box_w = g->w;
    dsc_out->box_h = g->h;
    dsc_out->ofs_x = g->ofs_x;
    dsc_out->ofs_y = g->ofs_y;
    dsc_out->stride = g->w;
    dsc_out->gid.index = letter;
    return true;
}

static const void *glyph_bitmap(lv_font_glyph_dsc_t *g_dsc,
                                lv_draw_buf_t *draw_buf)
{
    const glyph_t *g = find_glyph(g_dsc->gid.index);

    if (!g) {
        return NULL;
    }

    /* 渲染器请求裸位图时直接返回缓存；否则按 LVGL 约定写入 draw_buf 并返回它 */
    if (g_dsc->req_raw_bitmap) {
        return &s_blob[g->offset];
    }
    if (!draw_buf) {
        return NULL;
    }

    uint8_t *out = draw_buf->data;
    uint32_t stride_out = lv_draw_buf_width_to_stride(g->w,
                                                      LV_COLOR_FORMAT_A8);
    for (uint16_t y = 0; y < g->h; y++) {
        memcpy(out + (size_t)y * stride_out,
               &s_blob[g->offset + (size_t)y * g->w], g->w);
    }
    lv_draw_buf_flush_cache(draw_buf, NULL);
    return draw_buf;
}

void pet_font_init(void)
{
    memset(&s_font, 0, sizeof(s_font));
    s_font.get_glyph_dsc = glyph_dsc;
    s_font.get_glyph_bitmap = glyph_bitmap;
    /* 拉丁与数字回退到内置的思源黑体，行度量也取它的，主机渲染中文字形时才对得上基线 */
    s_font.fallback = &noto_24;
    s_font.line_height = noto_24.line_height;
    s_font.base_line = noto_24.base_line;
    s_font.static_bitmap = 1;

    s_count = 0;
    s_bytes = 0;
    s_staging = false;
    s_valid = false;
}

const lv_font_t *pet_font_get(void)
{
    return &s_font;
}

bool pet_font_valid(void)
{
    return s_valid;
}

bool pet_font_has(uint32_t cp)
{
    return s_valid && find_glyph(cp) != NULL;
}

size_t pet_font_utf8_decode(const char *text, uint32_t *out, size_t max)
{
    const uint8_t *p = (const uint8_t *)text;
    size_t n = 0;

    while (*p && n < max) {
        uint32_t cp;
        uint8_t c = *p;

        if (c < 0x80) {
            cp = c;
            p += 1;
        } else if ((c & 0xE0) == 0xC0 && p[1]) {
            cp = ((uint32_t)(c & 0x1F) << 6) | (p[1] & 0x3F);
            p += 2;
        } else if ((c & 0xF0) == 0xE0 && p[1] && p[2]) {
            cp = ((uint32_t)(c & 0x0F) << 12) |
                 ((uint32_t)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
            p += 3;
        } else if ((c & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
            cp = ((uint32_t)(c & 0x07) << 18) |
                 ((uint32_t)(p[1] & 0x3F) << 12) |
                 ((uint32_t)(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
            p += 4;
        } else {
            p += 1;
            continue;
        }
        out[n++] = cp;
    }
    return n;
}

size_t pet_font_collect_missing(const uint32_t *cps, size_t count,
                                uint32_t *out, size_t max)
{
    size_t n = 0;

    for (size_t i = 0; i < count && n < max; i++) {
        bool duplicate = false;

        if (pet_font_has(cps[i])) {
            continue;
        }
        for (size_t j = 0; j < n; j++) {
            if (out[j] == cps[i]) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) {
            out[n++] = cps[i];
        }
    }
    return n;
}

bool pet_font_begin(uint16_t size, uint16_t count, size_t bytes)
{
    if (size == 0 || size > PET_FONT_SIZE_MAX) {
        return false;
    }
    if (count == 0 || count > PET_FONT_GLYPH_MAX) {
        return false;
    }
    if (bytes == 0 || bytes > BLOB_BYTES) {
        return false;
    }

    s_size = size;
    s_count = 0;
    s_bytes = bytes;
    s_valid = false;
    s_staging = true;
    return true;
}

bool pet_font_add_glyph(uint32_t cp, uint16_t adv, uint16_t w, uint16_t h,
                        int16_t ofs_x, int16_t ofs_y, size_t offset)
{
    glyph_t *g;

    if (!s_staging || s_count >= PET_FONT_GLYPH_MAX) {
        return false;
    }
    if (w == 0 || h == 0 || w > s_size || h > PET_FONT_GLYPH_H_MAX) {
        return false;
    }
    if (offset + (size_t)w * h > s_bytes) {
        return false;
    }

    g = &s_glyphs[s_count++];
    g->cp = cp;
    g->adv = adv;
    g->w = w;
    g->h = h;
    g->ofs_x = ofs_x;
    g->ofs_y = ofs_y;
    g->offset = offset;
    return true;
}

bool pet_font_write(size_t offset, const void *data, size_t len)
{
    if (!s_staging || len == 0 || offset + len > s_bytes) {
        return false;
    }
    memcpy(&s_blob[offset], data, len);
    return true;
}

bool pet_font_commit(uint32_t crc)
{
    if (!s_staging) {
        return false;
    }
    s_staging = false;

    if (pet_crc32(0, s_blob, s_bytes) != crc) {
        s_count = 0;
        s_valid = false;
        return false;
    }
    s_valid = true;
    return true;
}
