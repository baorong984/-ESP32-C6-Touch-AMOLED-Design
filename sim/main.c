#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lvgl.h"
#include "pet_crc.h"
#include "pet_font.h"
#include "pet_guard.h"
#include "pet_icon.h"
#include "pet_ui.h"
#include "png_writer.h"

#define SCREEN_W 480
#define SCREEN_H 480
#define DRAW_BUF_H 60
#define RENDER_TICKS 20
#define TICK_MS 5
#define CARD_RGB565 0x18E3 /* 状态卡底色 #1C1C1E 的 RGB565 */
#define GLYPH_SIZE 24
#define GLYPH_BYTES (GLYPH_SIZE * PET_FONT_GLYPH_H_MAX)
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

/* LVGL 静态池余量：面板常驻最容易把它吃光，绘制任务分配失败会直接段错误 */
static void report_mem(const char *stage)
{
    lv_mem_monitor_t mon;

    lv_mem_monitor(&mon);
    printf("  [mem] %-22s used %5u / %5u B  free %5u B  frag %u%%\n", stage,
           (unsigned)(mon.total_size - mon.free_size), (unsigned)mon.total_size,
           (unsigned)mon.free_size, (unsigned)mon.frag_pct);
    fflush(stdout);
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
    fprintf(f, "{\"size\":%d,\"base_line\":%d,\"h_max\":%d,\"chars\":[",
            GLYPH_SIZE, base_line, PET_FONT_GLYPH_H_MAX);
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
    for (int y = 0; y < PET_UI_FRAME_H; y++) {
        for (int x = 0; x < PET_UI_FRAME_W; x++) {
            uint16_t v = (((x ^ y) & 0x10) != 0) ? tint : 0x0000;
            int i = (y * PET_UI_FRAME_W + x) * 2;
            buf[i] = (uint8_t)(v >> 8);
            buf[i + 1] = (uint8_t)v;
        }
    }
}

/* ---------- 触摸与防烧屏验证 ---------- */

static int g_fail;

static void expect(bool ok, const char *what)
{
    printf("  %s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) {
        g_fail++;
    }
}

/* 指定矩形里的非黑像素数 */
static int region_pixels(int x0, int y0, int w, int h)
{
    int n = 0;

    for (int y = y0; y < y0 + h; y++) {
        for (int x = x0; x < x0 + w; x++) {
            size_t i = ((size_t)y * SCREEN_W + x) * 2;
            if (framebuffer[i] || framebuffer[i + 1]) {
                n++;
            }
        }
    }
    return n;
}

/* 不该有内容的缝隙里出现的非黑像素数：文本换行或溢出时会在这里留下痕迹 */
static int stray_pixels(void)
{
    int n = 0;
    int card_bottom = PET_UI_GRID_Y + PET_UI_GRID_H - 9; /* 卡片最后一行的 y */

    for (int y = 0; y < SCREEN_H; y++) {
        for (int x = 0; x < SCREEN_W; x++) {
            bool gap = (y >= 42 && y <= 51) ||   /* 顶栏标签(到 41 行)与桌宠底板之间 */
                       (y > card_bottom) ||      /* 计数卡片下方 */
                       (y >= PET_UI_GRID_Y && y <= card_bottom &&
                        (x < PET_UI_GRID_X + PET_UI_CARD_INSET ||
                         x >= PET_UI_GRID_X + PET_UI_COL_W * 4 -
                                  PET_UI_CARD_INSET ||
                         ((x - PET_UI_GRID_X) % PET_UI_COL_W) >=
                             PET_UI_COL_W - PET_UI_CARD_INSET));
            if (!gap) {
                continue;
            }
            size_t i = ((size_t)y * SCREEN_W + x) * 2;
            if (framebuffer[i] || framebuffer[i + 1]) {
                n++;
            }
        }
    }
    return n;
}

/* 指定矩形里等于某 RGB565 颜色的像素数 */
static int region_color_pixels(int x0, int y0, int w, int h, uint16_t color)
{
    int n = 0;

    for (int y = y0; y < y0 + h; y++) {
        for (int x = x0; x < x0 + w; x++) {
            size_t i = ((size_t)y * SCREEN_W + x) * 2;
            uint16_t v = (uint16_t)((framebuffer[i] << 8) | framebuffer[i + 1]);

            if (v == color) {
                n++;
            }
        }
    }
    return n;
}

/* 指定矩形的内容指纹：用来确认画面真的变了（滚动、位移） */
static uint32_t region_hash(int x0, int y0, int w, int h)
{
    uint32_t hsh = 2166136261u;

    for (int y = y0; y < y0 + h; y++) {
        for (int x = x0; x < x0 + w; x++) {
            size_t i = ((size_t)y * SCREEN_W + x) * 2;
            hsh = (hsh ^ framebuffer[i]) * 16777619u;
            hsh = (hsh ^ framebuffer[i + 1]) * 16777619u;
        }
    }
    return hsh;
}

/* 桌宠显示区里既不是黑也不是底板色的像素数：用来确认帧真的画出来了 */
static int pet_pixels(void)
{
    int n = 0;

    for (int y = PET_UI_PET_Y; y < PET_UI_PET_Y + PET_UI_PET_H; y++) {
        for (int x = PET_UI_PET_X; x < PET_UI_PET_X + PET_UI_PET_W; x++) {
            size_t i = ((size_t)y * SCREEN_W + x) * 2;
            uint16_t v = (uint16_t)((framebuffer[i] << 8) | framebuffer[i + 1]);

            if (v != 0x0000 && v != 0x1082) { /* 0x1082 = 底板 #101010 的 RGB565 */
                n++;
            }
        }
    }
    return n;
}

/* 面板 0 的桌宠底板色像素数：切到其他面板后底板不该再出现 */
static int stage_pixels(void)
{
    int n = 0;

    for (int y = PET_UI_PET_Y; y < PET_UI_PET_Y + PET_UI_PET_H; y++) {
        for (int x = PET_UI_PET_X; x < PET_UI_PET_X + PET_UI_PET_W; x++) {
            size_t i = ((size_t)y * SCREEN_W + x) * 2;
            uint16_t v = (uint16_t)((framebuffer[i] << 8) | framebuffer[i + 1]);

            if (v == 0x1082) { /* 底板 #101010 的 RGB565 */
                n++;
            }
        }
    }
    return n;
}

static lv_indev_t *g_indev;
static lv_point_t g_tap;
static bool g_tap_down;
static int g_touch_on_pet;

static void indev_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    LV_UNUSED(indev);
    data->point = g_tap;
    data->state = g_tap_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    g_tap_down = false;
}

static void on_pet_click(void)
{
    g_touch_on_pet++;
}

static void tap(int x, int y)
{
    g_tap.x = x;
    g_tap.y = y;
    g_tap_down = true;
    render(20);
}

/* 边界输入：超长标签、4 位计数、缺字形。标签在协议层被截到 PET_UI_LABEL_MAX-1 字节 */
static void boundary_checks(pet_status_t *st, const uint8_t *frame)
{
    static const char *const kLongAscii =
        "Qoder - refactoring the whole renderer pipeline, waiting for review";
    static const char *const kLongCjk =
        "Qoder · 正在重构整个渲染管线并等待人工确认";
    uint32_t cps[96];
    uint32_t missing[PET_FONT_GLYPH_MAX];
    lv_point_t size;
    char num[16];
    size_t n;

    printf("scenario: boundary inputs\n");

    pet_ui_set_time("23:59");
    st->connected = true;
    st->action = PET_ACTION_RUNNING;
    snprintf(st->label, sizeof(st->label), "%s", kLongAscii);
    st->counts[0] = 1234;
    st->counts[1] = 999;
    st->counts[2] = 0;
    st->counts[3] = 42;
    pet_ui_set_status(st);
    pet_ui_show_frame(frame);
    pet_ui_set_battery(100, true);
    render(RENDER_TICKS);

    lv_text_get_size(&size, st->label, pet_font_get(), 0, 0, LV_COORD_MAX,
                     LV_TEXT_FLAG_NONE);
    printf("  标签宽 %d / 顶栏可用 168\n", (int)size.x);
    snprintf(num, sizeof(num), "%u", st->counts[0]);
    lv_text_get_size(&size, num, &lv_font_montserrat_48, 0, 0, LV_COORD_MAX,
                     LV_TEXT_FLAG_NONE);
    printf("  计数 '%s' 宽 %d / 卡片可用 %d\n", num, (int)size.x,
           PET_UI_COL_W - PET_UI_CARD_INSET * 2);

    expect(stray_pixels() == 0, "超长标签 + 4 位计数：没有换行或溢出");
    dump("06-boundary");

    st->counts[0] = 65535;
    st->counts[1] = 65535;
    pet_ui_set_status(st);
    render(RENDER_TICKS);
    expect(stray_pixels() == 0, "5 位计数：没有换行或溢出");

    snprintf(st->label, sizeof(st->label), "%s", kLongCjk);
    pet_ui_set_status(st);
    render(RENDER_TICKS);
    n = pet_font_utf8_decode(st->label, cps, 96);
    printf("  缺字形 %u 个\n",
           (unsigned)pet_font_collect_missing(cps, n, missing,
                                              PET_FONT_GLYPH_MAX));
    expect(pet_font_collect_missing(cps, n, missing, PET_FONT_GLYPH_MAX) > 0,
           "未缓存的中文码点会被收集并向主机请求");

    expect(region_pixels(206, 12, 74, 28) > 0, "顶栏时间已显示");
    pet_ui_set_time(NULL);
    render(RENDER_TICKS);
    expect(region_pixels(206, 12, 74, 28) == 0, "没有 epoch 时时间隐藏");
    pet_ui_set_time("14:32");
    render(RENDER_TICKS);
}

static void touch_checks(void)
{
    printf("scenario: touch hit test\n");
    g_touch_on_pet = 0;

    tap(PET_UI_PET_X + 20, PET_UI_PET_Y + 20);
    expect(g_touch_on_pet == 1, "点桌宠区内 → 触发点击回调");

    tap(20, 420);
    expect(g_touch_on_pet == 1, "点计数区 → 不触发");

    tap(PET_UI_PET_X + PET_UI_PET_W - 2, PET_UI_PET_Y + PET_UI_PET_H - 2);
    expect(g_touch_on_pet == 2, "桌宠显示区右下角 → 触发点击回调");

    pet_ui_set_offset(2, -2);
    tap(PET_UI_PET_X - 1, PET_UI_PET_Y + 20);
    expect(g_touch_on_pet == 2, "位移后旧左边缘外侧 → 不触发");
    tap(PET_UI_PET_X + PET_UI_PET_W + 1, PET_UI_PET_Y + 20);
    expect(g_touch_on_pet == 3, "位移后新右边缘内侧 → 触发");
    pet_ui_set_offset(0, 0);

    pet_ui_set_drift(-PET_UI_DRIFT_RANGE, 0);
    tap(PET_UI_PET_X - PET_UI_DRIFT_RANGE - 1, PET_UI_PET_Y + 20);
    expect(g_touch_on_pet == 3, "方向位移后新左边缘外侧 → 不触发");
    tap(PET_UI_PET_X - PET_UI_DRIFT_RANGE + 2, PET_UI_PET_Y + 20);
    expect(g_touch_on_pet == 4, "方向位移后新左边缘内侧 → 触发");
    tap(PET_UI_PET_X + PET_UI_PET_W - PET_UI_DRIFT_RANGE + 1,
        PET_UI_PET_Y + 20);
    expect(g_touch_on_pet == 4, "方向位移后新右边缘外侧 → 不触发");
    pet_ui_set_drift(0, 0);
}

static uint8_t g_brightness;
static bool g_display_on;
static int g_shift_dx;
static int g_shift_dy;
static int g_shift_count;
static int g_drift_dx;
static int g_drift_dy;

static void sim_set_brightness(uint8_t percent)
{
    g_brightness = percent;
}

static void sim_set_display_on(bool on)
{
    g_display_on = on;
}

static void sim_set_offset(int dx, int dy)
{
    g_shift_dx = dx;
    g_shift_dy = dy;
    g_shift_count++;
    pet_ui_set_offset(dx, dy);
}

static void sim_set_drift(int dx, int dy)
{
    g_drift_dx = dx;
    g_drift_dy = dy;
    pet_ui_set_drift(dx, dy);
}

/* 顶栏跑马灯：标签在裁剪容器里滚动，容器外不能有像素，内容确实随时间在动。
   坐标与 pet_ui.c 的 BAR_LABEL_X / BAR_LABEL_W / BAR_TEXT_Y 保持一致 */
#define BAR_LABEL_X0 34
#define BAR_LABEL_W0 168
#define BAR_TEXT_Y0 12
#define BAR_LABEL_H0 30

/* 标签区每一列有没有墨迹：比整块哈希更能容忍局部重绘留下的陈旧像素 */
static void bar_profile(char *out)
{
    for (int i = 0; i < BAR_LABEL_W0; i++) {
        bool ink = false;

        for (int y = BAR_TEXT_Y0; y < BAR_TEXT_Y0 + BAR_LABEL_H0; y++) {
            size_t p = ((size_t)y * SCREEN_W + BAR_LABEL_X0 + i) * 2;
            if (framebuffer[p] || framebuffer[p + 1]) {
                ink = true;
                break;
            }
        }
        out[i] = ink ? '#' : '.';
    }
    out[BAR_LABEL_W0] = '\0';
}

static int profile_diff(const char *a, const char *b)
{
    int n = 0;

    for (int i = 0; i < BAR_LABEL_W0; i++) {
        if (a[i] != b[i]) {
            n++;
        }
    }
    return n;
}

static void marquee_checks(pet_status_t *st)
{
    char at_start[BAR_LABEL_W0 + 1];
    char scrolled[BAR_LABEL_W0 + 1];
    char after_repeat[BAR_LABEL_W0 + 1];

    printf("scenario: top bar marquee\n");
    st->connected = true;
    st->action = PET_ACTION_RUNNING;
    /* 换一次文字强制重启动画，之后的起点才是确定的 x=0 */
    snprintf(st->label, sizeof(st->label), "%s", "restart");
    pet_ui_set_status(st);
    snprintf(st->label, sizeof(st->label), "%s", kLabels[0]);
    pet_ui_set_status(st);
    render(1);

    expect(region_pixels(BAR_LABEL_X0, BAR_TEXT_Y0, BAR_LABEL_W0,
                         BAR_LABEL_H0) > 0, "顶栏标签已显示");
    expect(region_pixels(BAR_LABEL_X0 + BAR_LABEL_W0, BAR_TEXT_Y0, 4,
                         BAR_LABEL_H0) == 0, "标签没有溢出到时间左侧");
    expect(region_pixels(28, BAR_TEXT_Y0, 6, BAR_LABEL_H0) == 0,
           "标签没有溢出到状态点右侧");

    bar_profile(at_start);
    render(400); /* 2s，36px/s 下滚约 72px */
    bar_profile(scrolled);
    expect(profile_diff(at_start, scrolled) > 20, "标签内容随时间滚动");

    /* 同一段文字重复下发：画面必须停在滚动后的位置，不能被拉回起点
       （拉回起点的话 after_repeat 会和 at_start 几乎一样），否则状态帧一多标签就一直抖 */
    pet_ui_set_status(st);
    render(20); /* 100ms：够跑一次显示刷新，位置差约 3.6px */
    bar_profile(after_repeat);
    expect(profile_diff(after_repeat, scrolled) <
               profile_diff(after_repeat, at_start),
           "重复状态帧不打断滚动");
}

/* 单个像素是否等于某 RGB565 颜色 */
static bool pixel_is(int x, int y, uint16_t color)
{
    size_t i = ((size_t)y * SCREEN_W + x) * 2;

    return (uint16_t)((framebuffer[i] << 8) | framebuffer[i + 1]) == color;
}

/* 状态卡上沿正好落在 PET_UI_GRID_Y + dy：上一行不是卡片色，卡片内是卡片色 */
static bool card_top_at(int dx, int dy)
{
    int x = PET_UI_GRID_X + dx + PET_UI_CARD_INSET + 50; /* 上沿中点，避开圆角 */
    int top = PET_UI_GRID_Y + dy;

    return !pixel_is(x, top - 1, CARD_RGB565) &&
           pixel_is(x, top + 1, CARD_RGB565);
}

/* 方向位移：30s 一段，段内一次往返，四段依次是上下、下上、左右、右左 */
static void drift_checks(void)
{
    pet_guard_ops_t ops = { sim_set_brightness, sim_set_display_on,
                            sim_set_offset, sim_set_drift };
    const int half = PET_GUARD_DRIFT_INTERVAL_MS / 2;
    int64_t t = 0;

    printf("scenario: drift\n");
    pet_guard_init(&ops);
    pet_guard_tick(t, true);

    t += half;
    pet_guard_tick(t, true);
    expect(g_drift_dx == 0 && g_drift_dy == -PET_GUARD_DRIFT_RANGE,
           "上下：15s 到上端点");
    t += half;
    pet_guard_tick(t, true);
    expect(g_drift_dx == 0 && g_drift_dy == 0, "上下：30s 回到原位");

    t += half;
    pet_guard_tick(t, true);
    expect(g_drift_dx == 0 && g_drift_dy == PET_GUARD_DRIFT_RANGE,
           "下上：15s 到下端点");
    t += half;
    pet_guard_tick(t, true);
    expect(g_drift_dx == 0 && g_drift_dy == 0, "下上：30s 回到原位");

    t += half;
    pet_guard_tick(t, true);
    expect(g_drift_dx == -PET_GUARD_DRIFT_RANGE && g_drift_dy == 0,
           "左右：15s 到左端点");
    t += half;
    pet_guard_tick(t, true);
    expect(g_drift_dx == 0 && g_drift_dy == 0, "左右：30s 回到原位");

    t += half;
    pet_guard_tick(t, true);
    expect(g_drift_dx == PET_GUARD_DRIFT_RANGE && g_drift_dy == 0,
           "右左：15s 到右端点");
    t += half;
    pet_guard_tick(t, true);
    expect(g_drift_dx == 0 && g_drift_dy == 0, "右左：30s 回到原位");

    t += half;
    pet_guard_tick(t, true);
    expect(g_drift_dx == 0 && g_drift_dy == -PET_GUARD_DRIFT_RANGE,
           "第 5 段回到上下");

    /* 上面的时间推进已经触发过整屏 ±2px 像素位移（由 guard_checks 单独验），
       量方向位移的边界前先归零，否则量到的是两种位移叠加后的位置 */
    pet_ui_set_offset(0, 0);

    /* 方向位移不能把桌宠推出底板、把状态卡推进底板 */
    pet_ui_set_drift(-PET_UI_DRIFT_RANGE, -PET_UI_DRIFT_RANGE);
    render(RENDER_TICKS);
    expect(region_pixels(0, 42, SCREEN_W, 10) == 0,
           "左上端点：桌宠没有越过底板上沿");
    expect(region_pixels(0, 52, 8, 320) == 0 &&
               region_pixels(SCREEN_W - 8, 52, 8, 320) == 0,
           "左上端点：桌宠没有越出底板左右沿");
    expect(region_color_pixels(0, 52, SCREEN_W, 320, CARD_RGB565) == 0 &&
               card_top_at(-PET_UI_DRIFT_RANGE, -PET_UI_DRIFT_RANGE),
           "左上端点：状态卡没有压到底板");

    pet_ui_set_drift(PET_UI_DRIFT_RANGE, PET_UI_DRIFT_RANGE);
    render(RENDER_TICKS);
    expect(region_pixels(0, 42, SCREEN_W, 10) == 0,
           "右下端点：桌宠没有越过底板上沿");
    expect(region_pixels(0, 372, SCREEN_W, 32) == 0,
           "右下端点：桌宠没有越过底板下沿");
    expect(region_color_pixels(0, 52, SCREEN_W, 320, CARD_RGB565) == 0 &&
               card_top_at(PET_UI_DRIFT_RANGE, PET_UI_DRIFT_RANGE),
           "右下端点：状态卡没有压到底板");

    pet_ui_set_drift(0, 0);
    render(RENDER_TICKS);
}

static void guard_checks(void)
{
    pet_guard_ops_t ops = { sim_set_brightness, sim_set_display_on,
                            sim_set_offset, sim_set_drift };
    int seen[25][2];
    int64_t t = 0;
    bool distinct = true;
    bool in_range = true;
    int i;

    printf("scenario: burn-in guard\n");
    pet_guard_init(&ops);
    expect(g_brightness == 100 && g_display_on, "初始：全亮且亮屏");

    pet_guard_tick(t, true);
    g_shift_count = 0;
    for (i = 0; i < 25; i++) {
        pet_guard_activity(); /* 保持活跃，只观察位移 */
        t += PET_GUARD_SHIFT_INTERVAL_MS;
        pet_guard_tick(t, true);
        seen[i][0] = g_shift_dx;
        seen[i][1] = g_shift_dy;
    }
    for (i = 0; i < 25; i++) {
        if (seen[i][0] < -PET_GUARD_SHIFT_RANGE ||
            seen[i][0] > PET_GUARD_SHIFT_RANGE ||
            seen[i][1] < -PET_GUARD_SHIFT_RANGE ||
            seen[i][1] > PET_GUARD_SHIFT_RANGE) {
            in_range = false;
        }
        for (int j = i + 1; j < 25; j++) {
            if (seen[i][0] == seen[j][0] && seen[i][1] == seen[j][1]) {
                distinct = false;
            }
        }
    }
    expect(g_shift_count == 25, "每 60s 位移一次，共 25 次");
    expect(distinct, "25 个位移位置互不相同");
    expect(in_range, "位移不超过 ±2px");

    pet_guard_activity();
    t += PET_GUARD_SHIFT_INTERVAL_MS;
    pet_guard_tick(t, true);
    expect(g_shift_dx == seen[0][0] && g_shift_dy == seen[0][1],
           "第 26 次回到第 1 个位置");

    pet_guard_activity();
    pet_guard_tick(t, true);
    expect(pet_guard_level() == PET_GUARD_ACTIVE && g_brightness == 100,
           "有活动时保持全亮");

    t += PET_GUARD_IDLE_DIM_MS;
    pet_guard_tick(t, true);
    expect(pet_guard_level() == PET_GUARD_DIM && g_brightness == 30 &&
               g_display_on,
           "空闲 5min：降到 30% 且不熄屏");

    t += PET_GUARD_IDLE_OFF_MS - PET_GUARD_IDLE_DIM_MS;
    pet_guard_tick(t, true);
    expect(pet_guard_level() == PET_GUARD_OFF && !g_display_on,
           "空闲 30min：熄屏");

    pet_guard_activity();
    pet_guard_tick(t + 1, true);
    expect(pet_guard_level() == PET_GUARD_ACTIVE && g_display_on &&
               g_brightness == 100,
           "触摸或新状态唤醒：恢复全亮");

    t += 1000;
    pet_guard_tick(t, false);
    expect(pet_guard_level() == PET_GUARD_ACTIVE, "断连瞬间不降亮");

    t += PET_GUARD_LINK_DIM_MS;
    pet_guard_tick(t, false);
    expect(pet_guard_level() == PET_GUARD_DIM && g_brightness == 30,
           "断连 30s：降到 30%");

    t += PET_GUARD_LINK_OFF_MS - PET_GUARD_LINK_DIM_MS;
    pet_guard_tick(t, false);
    expect(pet_guard_level() == PET_GUARD_OFF && !g_display_on,
           "断连 5min：熄屏");

    pet_guard_tick(t + 1, true);
    expect(pet_guard_level() == PET_GUARD_ACTIVE && g_display_on,
           "主机重连：恢复");

    expect(pet_guard_on_seconds() > 0, "亮屏时长在累计");
}

static int g_panel_cb_count;
static int g_panel_cb_last = -1;

static void on_panel_changed(int idx)
{
    g_panel_cb_count++;
    g_panel_cb_last = idx;
}

/* 预览用：造几个几何蒙版，主机下发的是同格式的 A8 位图 */
static void store_icon(const char *key, int shape)
{
    static uint8_t data[PET_ICON_SIZE * PET_ICON_SIZE];

    for (int y = 0; y < PET_ICON_SIZE; y++) {
        for (int x = 0; x < PET_ICON_SIZE; x++) {
            int dx = x - PET_ICON_SIZE / 2;
            int dy = y - PET_ICON_SIZE / 2;
            bool on;

            if (shape == 0) {
                on = dx * dx + dy * dy <= 15 * 15;
            } else if (shape == 1) {
                on = abs(dx) <= 14 && abs(dy) <= 14;
            } else {
                on = abs(dx) + abs(dy) <= 18;
            }
            data[y * PET_ICON_SIZE + x] = on ? 0xFF : 0x00;
        }
    }
    expect(pet_icon_store(key, data, sizeof(data)), "装入预览图标");
}

/* 服务格几何与 pet_ui.c 的布局常量对应：格 146×116、间距 11、图标 40×40 居中偏上 */
static int icon_pixels(int idx)
{
    int cx = 10 + (idx % 3) * 157;
    int cy = 100 + (idx / 3) * 127;
    int ix = cx + (146 - PET_ICON_SIZE) / 2;
    int iy = cy + 10;
    size_t ref = ((size_t)(cy + 4) * SCREEN_W + cx + 20) * 2;
    uint16_t bg = (uint16_t)((framebuffer[ref] << 8) | framebuffer[ref + 1]);
    int n = 0;

    for (int y = iy; y < iy + PET_ICON_SIZE; y++) {
        for (int x = ix; x < ix + PET_ICON_SIZE; x++) {
            size_t i = ((size_t)y * SCREEN_W + x) * 2;
            uint16_t v = (uint16_t)((framebuffer[i] << 8) | framebuffer[i + 1]);

            if (v != bg) {
                n++;
            }
        }
    }
    return n;
}

/* 三个监控面板：切换、占位、过期、回绕 */
static void panel_checks(void)
{
    pet_sys_t sys = {0};
    pet_svc_t svc = {0};

    printf("scenario: monitor panels\n");

    expect(pet_ui_panel() == 0, "开机在面板 0");
    expect(g_panel_cb_count == 0, "初始面板不触发回调");

    sys.cpu_pct = 37;
    sys.cores = 16;
    sys.mem_pct = 62;
    sys.mem_used_mb = 12288;
    sys.mem_total_mb = 16384;
    sys.gpu_ok = true;
    sys.gpu_pct = 81;
    sys.vram_used_mb = 6144;
    sys.vram_total_mb = 8192;
    sys.gpu_temp_c = 72;
    sys.gpu_power_w = 215;

    pet_ui_set_panel(1);
    expect(pet_ui_panel() == 1, "切到面板 1");
    expect(g_panel_cb_count == 1 && g_panel_cb_last == 1, "面板回调上报 1");
    pet_ui_set_sys(&sys);
    render(RENDER_TICKS);
    expect(region_pixels(8, 56, 464, 128) > 0, "面板 1：CPU 卡片有内容");
    /* 卡片圆角的抗锯齿会偶然混出与底板色完全相同的像素（实测 10 个）；
       真正残留的底板是成片的，所以只放行零星几个 */
    expect(stage_pixels() < 40, "面板 1：桌宠底板不再绘制");
    dump("07-panel-sys");

    sys.gpu_ok = false;
    pet_ui_set_sys(&sys);
    render(RENDER_TICKS);
    dump("08-panel-sys-nogpu");

    pet_icon_init();
    store_icon("api", 0);
    store_icon("db", 1);

    svc.up = 2;
    svc.total = 3;
    svc.count = 3;
    snprintf(svc.items[0].tag, sizeof(svc.items[0].tag), "AP");
    snprintf(svc.items[0].icon, sizeof(svc.items[0].icon), "api");
    svc.items[0].state = PET_SVC_UP;
    svc.items[0].latency_ms = 42;
    snprintf(svc.items[1].tag, sizeof(svc.items[1].tag), "DB");
    snprintf(svc.items[1].icon, sizeof(svc.items[1].icon), "db");
    svc.items[1].state = PET_SVC_DOWN;
    svc.items[2].state = PET_SVC_DISABLED;
    snprintf(svc.items[2].tag, sizeof(svc.items[2].tag), "WB");

    pet_ui_set_panel(2);
    expect(pet_ui_panel() == 2, "切到面板 2");
    pet_ui_set_svc(&svc);
    render(RENDER_TICKS);
    expect(region_pixels(10, 100, 146, 116) > 0, "面板 2：第一格有内容");
    expect(region_pixels(324, 354, 146, 116) == 0, "面板 2：未用格子不显示");
    expect(icon_pixels(0) > 0, "面板 2：已下发的图标画出来了");
    expect(icon_pixels(2) == 0, "面板 2：没下发图标的格子只留标识");
    dump("09-panel-svc");

    pet_ui_set_svc(NULL);
    pet_ui_set_sys(NULL);
    render(RENDER_TICKS);
    expect(region_pixels(10, 100, 146, 116) == 0, "面板 2：过期后格子清空");

    pet_ui_set_panel(3);
    expect(pet_ui_panel() == 0, "越界回绕到面板 0");
    pet_ui_set_panel(-1);
    expect(pet_ui_panel() == 2, "负数回绕到面板 2");
    pet_ui_set_panel(0);
    render(RENDER_TICKS);
}

int main(void)
{
    static uint8_t pet_frame[PET_UI_FRAME_W * PET_UI_FRAME_H * 2];
    uint32_t cps[CP_MAX];
    size_t cp_count;
    int base_line;
    pet_status_t st = {0};

    lv_init();

    display = lv_display_create(SCREEN_W, SCREEN_H);
    lv_display_set_buffers(display, draw_buf, NULL, sizeof(draw_buf),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_cb);

    g_indev = lv_indev_create();
    lv_indev_set_type(g_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(g_indev, indev_read);

    pet_ui_init();
    pet_ui_set_click_cb(on_pet_click);
    pet_ui_set_panel_cb(on_panel_changed);
    report_mem("after pet_ui_init");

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
    pet_ui_set_time("14:32");

    snprintf(st.label, sizeof(st.label), "%s", kLabels[0]);
    st.counts[0] = 0;
    st.counts[1] = 2;
    st.counts[2] = 1;
    st.counts[3] = 5;
    st.connected = true;

    printf("scenario: running\n");
    st.action = PET_ACTION_RUNNING;
    fill_pet_frame(pet_frame, 0x3D9F);
    pet_ui_set_status(&st);
    pet_ui_show_frame(pet_frame);
    render(RENDER_TICKS);
    expect(pet_pixels() > 1000, "桌宠帧已绘制到显示区");
    dump("01-running");

    printf("scenario: error\n");
    st.action = PET_ACTION_FAILED;
    snprintf(st.label, sizeof(st.label), "%s", kLabels[1]);
    st.counts[0] = 1;
    st.counts[1] = 0;
    st.counts[2] = 0;
    st.counts[3] = 7;
    fill_pet_frame(pet_frame, 0xE548);
    pet_ui_set_status(&st);
    pet_ui_show_frame(pet_frame);
    render(RENDER_TICKS);
    dump("02-error");

    printf("scenario: waiting\n");
    st.action = PET_ACTION_WAITING;
    snprintf(st.label, sizeof(st.label), "%s", kLabels[2]);
    st.counts[0] = 0;
    st.counts[1] = 0;
    st.counts[2] = 3;
    st.counts[3] = 5;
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
    expect(pet_pixels() == 0, "断连时桌宠区已清空");
    dump("04-disconnected");

    printf("scenario: dirty rects on idle update\n");
    log_rects = 1;
    st.action = PET_ACTION_IDLE;
    st.connected = true;
    snprintf(st.label, sizeof(st.label), "%s", kLabels[3]);
    st.counts[0] = 0;
    st.counts[1] = 0;
    st.counts[2] = 0;
    st.counts[3] = 9;
    pet_ui_set_status(&st);
    render(10);
    log_rects = 0;

    printf("scenario: pixel shift\n");
    st.action = PET_ACTION_RUNNING;
    snprintf(st.label, sizeof(st.label), "%s", kLabels[0]);
    st.counts[0] = 0;
    st.counts[1] = 2;
    st.counts[2] = 1;
    st.counts[3] = 5;
    pet_ui_set_status(&st);
    pet_ui_show_frame(pet_frame);
    pet_ui_set_offset(2, -2);
    render(RENDER_TICKS);
    dump("05-shift");
    pet_ui_set_offset(0, 0);
    render(RENDER_TICKS);

    printf("scenario: drift preview\n");
    pet_ui_set_drift(0, -PET_UI_DRIFT_RANGE);
    render(RENDER_TICKS);
    dump("10-drift-up");
    pet_ui_set_drift(PET_UI_DRIFT_RANGE, 0);
    render(RENDER_TICKS);
    dump("11-drift-right");
    pet_ui_set_drift(0, 0);
    render(RENDER_TICKS);

    boundary_checks(&st, pet_frame);
    touch_checks();
    marquee_checks(&st);
    drift_checks();
    guard_checks();
    panel_checks();

    report_mem("end of run");
    printf("failed checks: %d\n", g_fail);
    return g_fail ? 1 : 0;
}
