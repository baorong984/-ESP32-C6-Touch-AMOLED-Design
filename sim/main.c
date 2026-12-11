#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lvgl.h"
#include "pet_crc.h"
#include "pet_font.h"
#include "pet_ui.h"
#include "png_writer.h"

#define SCREEN_W 480
#define SCREEN_H 480
#define DRAW_BUF_H 60
#define RENDER_TICKS 20
#define TICK_MS 5
#define GLYPH_SIZE 24
#define GLYPH_BYTES (GLYPH_SIZE * GLYPH_SIZE)
#define GLYPH_FILE "glyphs.bin"
#define CP_MAX 128

static uint8_t draw_buf[SCREEN_W * DRAW_BUF_H * 2];
static uint8_t framebuffer[SCREEN_W * SCREEN_H * 2];
static lv_display_t *display;
static int log_rects;

static const char *const kLabels[] = {
    "Qoder · 进行中", "Qoder · 异常", "Qoder · 待操作", "Qoder · 已结束",
};
#define LABEL_COUNT ((int)(sizeof(kLabels) / sizeof(kLabels[0])))

static void flush_cb(lv_display_t *d, const lv_area_t *area, uint8_t *px_map)
{
    int w = area->x2 - area->x1 + 1;

    for (int y = area->y1; y <= area->y2; y++) {
        memcpy(&framebuffer[((size_t)y * SCREEN_W + area->x1) * 2],
               px_map + (size_t)(y - area->y1) * w * 2, (size_t)w * 2);
    }

    if (log_rects) {
        printf("  flush x=%d..%d y=%d..%d\n", area->x1, area->x2, area->y1,
               area->y2);
    }
    lv_display_flush_ready(d);
}

static void render(int ticks)
{
    for (int i = 0; i < ticks; i++) {
        lv_tick_inc(TICK_MS);
        lv_timer_handler();
    }
}

static void dump(const char *name)
{
    uint8_t *rgb = malloc((size_t)SCREEN_W * SCREEN_H * 3);
    char path[128];

    if (!rgb) {
        return;
    }

    for (int i = 0; i < SCREEN_W * SCREEN_H; i++) {
        uint16_t v = ((uint16_t)framebuffer[i * 2] << 8) | framebuffer[i * 2 + 1];
        uint8_t r = (v >> 11) & 0x1F;
        uint8_t g = (v >> 5) & 0x3F;
        uint8_t b = v & 0x1F;
        rgb[i * 3] = (uint8_t)((r * 255) / 31);
        rgb[i * 3 + 1] = (uint8_t)((g * 255) / 63);
        rgb[i * 3 + 2] = (uint8_t)((b * 255) / 31);
    }

    snprintf(path, sizeof(path), "out/%s.png", name);
    if (png_write_rgb(path, rgb, SCREEN_W, SCREEN_H) == 0) {
        printf("wrote %s\n", path);
    } else {
        printf("failed to write %s\n", path);
    }
    free(rgb);
}

/* 收集预览需要的全部码点，写成请求文件交给 tools/gen_glyphs.py 渲染 */
static size_t collect_codepoints(uint32_t *out, size_t max)
{
    uint32_t tmp[CP_MAX];
    size_t n = pet_ui_fixed_codepoints(out, max);

    for (int i = 0; i < LABEL_COUNT && n < max; i++) {
        size_t k = pet_font_utf8_decode(kLabels[i], tmp, CP_MAX);
        for (size_t j = 0; j < k && n < max; j++) {
            if (tmp[j] < 0x80) {
                continue;
            }
            bool dup = false;
            for (size_t m = 0; m < n; m++) {
                if (out[m] == tmp[j]) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                out[n++] = tmp[j];
            }
        }
    }
    return n;
}

static void write_glyph_request(const uint32_t *cps, size_t n, int base_line)
{
    FILE *f = fopen("out/glyph_request.json", "w");

    if (!f) {
        return;
    }
    fprintf(f, "{\"size\":%d,\"base_line\":%d,\"chars\":[", GLYPH_SIZE,
            base_line);
    for (size_t i = 0; i < n; i++) {
        fprintf(f, "%s%u", i ? "," : "", (unsigned)cps[i]);
    }
    fprintf(f, "]}\n");
    fclose(f);
    printf("wrote out/glyph_request.json (%u chars)\n", (unsigned)n);
}

static void fill_stub_glyph(uint8_t *dst)
{
    for (int y = 0; y < GLYPH_SIZE; y++) {
        for (int x = 0; x < GLYPH_SIZE; x++) {
            bool edge = (x < 2 || y < 2 || x >= GLYPH_SIZE - 2 ||
                         y >= GLYPH_SIZE - 2);
            bool diag = (x == y) || (x == GLYPH_SIZE - 1 - y);
            dst[y * GLYPH_SIZE + x] = (edge || diag) ? 0xFF : 0x40;
        }
    }
}

/* 读取 tools/gen_glyphs.py 生成的真实字形，走与设备相同的装载路径 */
static bool load_glyph_file(const char *path)
{
    static uint8_t blob[PET_FONT_GLYPH_MAX * GLYPH_BYTES];
    char magic[4];
    uint16_t size, count;
    uint32_t blob_bytes, crc;
    FILE *f = fopen(path, "rb");

    if (!f) {
        return false;
    }
    if (fread(magic, 1, 4, f) != 4 || memcmp(magic, "PGLY", 4) != 0 ||
        fread(&size, 2, 1, f) != 1 || fread(&count, 2, 1, f) != 1 ||
        fread(&blob_bytes, 4, 1, f) != 1 || fread(&crc, 4, 1, f) != 1) {
        fclose(f);
        return false;
    }
    if (blob_bytes > sizeof(blob) || !pet_font_begin(size, count, blob_bytes)) {
        fclose(f);
        return false;
    }

    for (uint16_t i = 0; i < count; i++) {
        uint32_t cp, offset;
        uint16_t adv, w, h;
        int16_t ofs_x, ofs_y;

        if (fread(&cp, 4, 1, f) != 1 || fread(&adv, 2, 1, f) != 1 ||
            fread(&w, 2, 1, f) != 1 || fread(&h, 2, 1, f) != 1 ||
            fread(&ofs_x, 2, 1, f) != 1 || fread(&ofs_y, 2, 1, f) != 1 ||
            fread(&offset, 4, 1, f) != 1) {
            fclose(f);
            return false;
        }
        if (!pet_font_add_glyph(cp, adv, w, h, ofs_x, ofs_y, offset)) {
            fclose(f);
            return false;
        }
    }

    if (fread(blob, 1, blob_bytes, f) != blob_bytes) {
        fclose(f);
        return false;
    }
    fclose(f);

    if (!pet_font_write(0, blob, blob_bytes) ||
        !pet_font_commit(crc)) {
        return false;
    }
    printf("loaded %s: %u glyphs\n", path, count);
    return true;
}

static void install_stub_glyphs(const uint32_t *cps, size_t n, int base_line)
{
    static uint8_t blob[PET_FONT_GLYPH_MAX * GLYPH_BYTES];

    if (!pet_font_begin(GLYPH_SIZE, (uint16_t)n, n * GLYPH_BYTES)) {
        return;
    }
    for (size_t i = 0; i < n; i++) {
        fill_stub_glyph(&blob[i * GLYPH_BYTES]);
        pet_font_add_glyph(cps[i], GLYPH_SIZE, GLYPH_SIZE, GLYPH_SIZE, 0,
                           (int16_t)(-base_line), i * GLYPH_BYTES);
    }
    pet_font_write(0, blob, n * GLYPH_BYTES);
    pet_font_commit(pet_crc32(0, blob, n * GLYPH_BYTES));
    printf("using stub glyphs (run tools/gen_glyphs.py for real Chinese)\n");
}

static void fill_pet_frame(uint8_t *buf, uint16_t tint)
{
    for (int y = 0; y < PET_UI_PET_H; y++) {
        for (int x = 0; x < PET_UI_PET_W; x++) {
            uint16_t v = (((x ^ y) & 0x10) != 0) ? tint : 0x0000;
            int i = (y * PET_UI_PET_W + x) * 2;
            buf[i] = (uint8_t)(v >> 8);
            buf[i + 1] = (uint8_t)v;
        }
    }
}

int main(void)
{
    static uint8_t pet_frame[PET_UI_PET_W * PET_UI_PET_H * 2];
    uint32_t cps[CP_MAX];
    size_t cp_count;
    int base_line;
    pet_status_t st = {0};

    lv_init();

    display = lv_display_create(SCREEN_W, SCREEN_H);
    lv_display_set_buffers(display, draw_buf, NULL, sizeof(draw_buf),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_cb);

    pet_ui_init();

    pet_font_init();
    base_line = (int)pet_font_get()->base_line;
    printf("font metrics: line_height=%d base_line=%d\n",
           (int)pet_font_get()->line_height, base_line);

    cp_count = collect_codepoints(cps, CP_MAX);
    write_glyph_request(cps, cp_count, base_line);

    if (!load_glyph_file(GLYPH_FILE)) {
        install_stub_glyphs(cps, cp_count, base_line);
    }
    pet_ui_set_font(pet_font_get());

    snprintf(st.label, sizeof(st.label), "%s", kLabels[0]);
    st.counts[0] = 0;
    st.counts[1] = 2;
    st.counts[2] = 1;
    st.counts[3] = 5;
    st.services_up = 3;
    st.services_total = 3;
    st.services_ok = true;
    st.connected = true;

    printf("scenario: running\n");
    fill_pet_frame(pet_frame, 0x3D9F);
    pet_ui_set_status(&st);
    pet_ui_show_frame(pet_frame);
    render(RENDER_TICKS);
    dump("01-running");

    printf("scenario: error\n");
    snprintf(st.label, sizeof(st.label), "%s", kLabels[1]);
    st.counts[0] = 1;
    st.counts[1] = 0;
    st.counts[2] = 0;
    st.counts[3] = 7;
    st.services_up = 2;
    st.services_total = 3;
    st.services_ok = false;
    fill_pet_frame(pet_frame, 0xE548);
    pet_ui_set_status(&st);
    pet_ui_show_frame(pet_frame);
    render(RENDER_TICKS);
    dump("02-error");

    printf("scenario: waiting\n");
    snprintf(st.label, sizeof(st.label), "%s", kLabels[2]);
    st.counts[0] = 0;
    st.counts[1] = 0;
    st.counts[2] = 3;
    st.counts[3] = 5;
    st.services_up = 3;
    st.services_total = 3;
    st.services_ok = true;
    fill_pet_frame(pet_frame, 0xF5A5);
    pet_ui_set_status(&st);
    pet_ui_show_frame(pet_frame);
    render(RENDER_TICKS);
    dump("03-waiting");

    printf("scenario: disconnected\n");
    st.connected = false;
    pet_ui_set_status(&st);
    pet_ui_clear_pet();
    render(RENDER_TICKS);
    dump("04-disconnected");

    printf("scenario: dirty rects on idle update\n");
    log_rects = 1;
    st.connected = true;
    snprintf(st.label, sizeof(st.label), "%s", kLabels[3]);
    st.counts[0] = 0;
    st.counts[1] = 0;
    st.counts[2] = 0;
    st.counts[3] = 9;
    pet_ui_set_status(&st);
    render(10);
    log_rects = 0;

    return 0;
}
