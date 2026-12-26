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

/* 不该有内容的缝隙里出现的非黑像素数：文本换行或溢出时会在这里留下痕迹。
   缝隙 = 顶栏、桌宠底板、四张卡片之外的全部区域；布局轮换后这些区域都跟着变 */
static int stray_pixels(void)
{
    const pet_ui_layout_t *L = pet_ui_layout();
    int n = 0;

    for (int y = 0; y < SCREEN_H; y++) {
        for (int x = 0; x < SCREEN_W; x++) {
            bool in_stage = x >= L->stage_x && x < L->stage_x + L->stage_w &&
                            y >= L->stage_y && y < L->stage_y + L->stage_h;
            bool in_card = false;

            for (int i = 0; i < 3 && !in_card; i++) {
                int cx = L->cards_vertical
                             ? L->grid_x
                             : L->grid_x + i * (L->card_w + L->card_gap);
                int cy = L->cards_vertical
                             ? L->grid_y + i * (L->card_h + L->card_gap)
                             : L->grid_y;

                in_card = x >= cx && x < cx + L->card_w && y >= cy &&
                          y < cy + L->card_h;
            }

            bool gap = y >= PET_UI_BAR_H && !in_stage && !in_card;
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
    const pet_ui_layout_t *L = pet_ui_layout();
    int n = 0;

    for (int y = L->pet_y; y < L->pet_y + L->pet_h; y++) {
        for (int x = L->pet_x; x < L->pet_x + L->pet_w; x++) {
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
    const pet_ui_layout_t *L = pet_ui_layout();
    int n = 0;

    for (int y = L->stage_y; y < L->stage_y + L->stage_h; y++) {
        for (int x = L->stage_x; x < L->stage_x + L->stage_w; x++) {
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
static void bar_profile(char *out);
static int profile_diff(const char *a, const char *b);
static void bar_snap_at_start(pet_status_t *st, char *out);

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
    printf("  标签宽 %d（顶栏整条滚动，周期随标签宽度变化）\n", (int)size.x);
    snprintf(num, sizeof(num), "%u", st->counts[0]);
    lv_text_get_size(&size, num, &lv_font_montserrat_48, 0, 0, LV_COORD_MAX,
                     LV_TEXT_FLAG_NONE);
    printf("  计数 '%s' 宽 %d / 卡片可用 %d\n", num, (int)size.x,
           pet_ui_layout()->card_w - 20);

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

    /* 时间跟着顶栏一起滚，固定坐标量不到：把条带拉回 x=0 再比较有没有时间 */
    {
        char with_time[SCREEN_W + 1];
        char without_time[SCREEN_W + 1];

        pet_ui_set_time("23:59");
        bar_snap_at_start(st, with_time);
        pet_ui_set_time(NULL);
        bar_snap_at_start(st, without_time);
        expect(profile_diff(with_time, without_time) > 0,
               "有 epoch 时显示时间、没有时隐藏");
        pet_ui_set_time("14:32");
    }
}

static void touch_checks(void)
{
    printf("scenario: touch hit test\n");
    g_touch_on_pet = 0;

    {
        const pet_ui_layout_t *L = pet_ui_layout();

        tap(L->pet_x + 20, L->pet_y + 20);
        expect(g_touch_on_pet == 1, "点桌宠区内 → 触发点击回调");

        tap(L->grid_x + 20, L->grid_y + 20);
        expect(g_touch_on_pet == 1, "点计数区 → 不触发");

        tap(L->pet_x + L->pet_w - 2, L->pet_y + L->pet_h - 2);
        expect(g_touch_on_pet == 2, "桌宠显示区右下角 → 触发点击回调");

        pet_ui_set_offset(2, -2);
        tap(L->pet_x - 1, L->pet_y + 20);
        expect(g_touch_on_pet == 2, "位移后旧左边缘外侧 → 不触发");
        tap(L->pet_x + L->pet_w + 1, L->pet_y + 20);
        expect(g_touch_on_pet == 3, "位移后新右边缘内侧 → 触发");
        pet_ui_set_offset(0, 0);
    }
}

static uint8_t g_brightness;
static bool g_display_on;
static int g_shift_dx;
static int g_shift_dy;
static int g_shift_count;
static int g_layout = -1;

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

static void sim_set_layout(int idx)
{
    g_layout = idx;
    pet_ui_set_layout(idx);
}

/* 顶栏整条跑马灯：状态点 + 标签 + 时间 + 面板点 + 电池一起横向滚动，
   只在顶栏这 48px 里出现，内容确实随时间在动 */
#define BAR_H0 PET_UI_BAR_H

/* 顶栏每一列有没有墨迹：比整块哈希更能容忍局部重绘留下的陈旧像素 */
static void bar_profile(char *out)
{
    for (int i = 0; i < SCREEN_W; i++) {
        bool ink = false;

        for (int y = 0; y < BAR_H0; y++) {
            size_t p = ((size_t)y * SCREEN_W + i) * 2;
            if (framebuffer[p] || framebuffer[p + 1]) {
                ink = true;
                break;
            }
        }
        out[i] = ink ? '#' : '.';
    }
    out[SCREEN_W] = '\0';
}

static int profile_diff(const char *a, const char *b)
{
    int n = 0;

    for (int i = 0; i < SCREEN_W; i++) {
        if (a[i] != b[i]) {
            n++;
        }
    }
    return n;
}

/* 换两次标签把条带拉回 x=0：之后的像素断言才有确定的位置。
   render 要给够一次显示刷新的时间（5ms 一 tick 不够），两次快照的相位因此相同 */
static void bar_snap_at_start(pet_status_t *st, char *out)
{
    snprintf(st->label, sizeof(st->label), "%s", "restart");
    pet_ui_set_status(st);
    snprintf(st->label, sizeof(st->label), "%s", kLabels[0]);
    pet_ui_set_status(st);
    render(20);
    bar_profile(out);
}

static void marquee_checks(pet_status_t *st)
{
    char at_start[SCREEN_W + 1];
    char scrolled[SCREEN_W + 1];
    char after_repeat[SCREEN_W + 1];

    printf("scenario: top bar marquee\n");
    st->connected = true;
    st->action = PET_ACTION_RUNNING;
    pet_ui_set_time("14:32");
    pet_ui_set_battery(80, false);
    bar_snap_at_start(st, at_start);

    expect(region_pixels(0, 0, SCREEN_W, BAR_H0) > 0, "顶栏有内容");
    expect(region_pixels(0, BAR_H0, SCREEN_W, 4) == 0,
           "顶栏内容没有溢出到底板上方");

    render(400); /* 2s，36px/s 下滚约 72px */
    bar_profile(scrolled);
    expect(profile_diff(at_start, scrolled) > 20, "顶栏内容随时间滚动");

    /* 同一段文字重复下发：画面必须停在滚动后的位置，不能被拉回起点
       （拉回起点的话 after_repeat 会和 at_start 几乎一样），否则状态帧一多顶栏就一直抖 */
    pet_ui_set_status(st);
    render(20); /* 100ms：够跑一次显示刷新，位置差约 3.6px */
    bar_profile(after_repeat);
    expect(profile_diff(after_repeat, scrolled) <
               profile_diff(after_repeat, at_start),
           "重复状态帧不打断滚动");

    /* 时间与电池每分钟/每次充电都会变，同样不能把条带拉回起点 */
    pet_ui_set_time("15:00");
    pet_ui_set_battery(20, false);
    render(20);
    bar_profile(after_repeat);
    expect(profile_diff(after_repeat, scrolled) <
               profile_diff(after_repeat, at_start),
           "时间与电池变化不打断滚动");
}

/* 单个像素是否等于某 RGB565 颜色 */
static bool pixel_is(int x, int y, uint16_t color)
{
    size_t i = ((size_t)y * SCREEN_W + x) * 2;

    return (uint16_t)((framebuffer[i] << 8) | framebuffer[i + 1]) == color;
}

/* 当前布局下第 i 张卡片的上沿中点：上一行不是卡片色，卡片内是卡片色 */
static bool card_top_at(int i)
{
    const pet_ui_layout_t *L = pet_ui_layout();
    int x = L->cards_vertical
                ? L->grid_x + L->card_w / 2
                : L->grid_x + i * (L->card_w + L->card_gap) + L->card_w / 2;
    int y = L->cards_vertical ? L->grid_y + i * (L->card_h + L->card_gap)
                              : L->grid_y;

    return !pixel_is(x, y - 1, CARD_RGB565) && pixel_is(x, y + 1, CARD_RGB565);
}

static void expect_layout(bool ok, int idx, const char *what)
{
    char msg[96];

    snprintf(msg, sizeof(msg), "布局 %d：%s", idx, what);
    expect(ok, msg);
}

/* 布局轮换：每分钟换一个布局（桌宠区与四张状态卡整体换位置），四个布局循环 */
static void layout_checks(void)
{
    pet_guard_ops_t ops = { sim_set_brightness, sim_set_display_on,
                            sim_set_offset, sim_set_layout };
    int64_t t = 0;

    printf("scenario: layout rotation\n");
    pet_guard_init(&ops);
    pet_guard_tick(t, true);
    expect(g_layout == -1, "开机不换布局，默认就是布局 0");

    for (int round = 0; round <= PET_GUARD_LAYOUT_COUNT; round++) {
        const pet_ui_layout_t *L;
        int idx = round % PET_GUARD_LAYOUT_COUNT;

        if (round > 0) {
            t += PET_GUARD_LAYOUT_INTERVAL_MS;
            pet_guard_tick(t, true);
            expect_layout(g_layout == idx, idx, "到点切到这个布局");
        }

        pet_ui_set_offset(0, 0);
        render(RENDER_TICKS);
        L = pet_ui_layout();

        expect_layout(L->pet_y >= PET_UI_BAR_H && L->pet_x >= 0 &&
                          L->pet_x + L->pet_w <= SCREEN_W &&
                          L->pet_y + L->pet_h <= SCREEN_H,
                      idx, "桌宠显示区在屏内、不压顶栏");
        expect_layout(L->grid_y >= PET_UI_BAR_H &&
                          L->grid_x + L->grid_w <= SCREEN_W &&
                          L->grid_y + L->grid_h <= SCREEN_H,
                      idx, "四张卡片在屏内、不压顶栏");
        expect_layout(L->pet_x + L->pet_w <= L->grid_x ||
                          L->grid_x + L->grid_w <= L->pet_x ||
                          L->pet_y + L->pet_h <= L->grid_y ||
                          L->grid_y + L->grid_h <= L->pet_y,
                      idx, "桌宠与卡片不重叠");

        for (int i = 0; i < 3; i++) {
            expect_layout(card_top_at(i), idx, "每张卡片都画在预期位置");
        }
        expect_layout(stray_pixels() == 0, idx, "缝隙里没有残影");

        g_touch_on_pet = 0;
        tap(L->pet_x + L->pet_w / 2, L->pet_y + L->pet_h / 2);
        expect_layout(g_touch_on_pet == 1, idx, "点桌宠中心 → 触发");
        tap(L->grid_x + L->card_w / 2, L->grid_y + L->card_h / 2);
        expect_layout(g_touch_on_pet == 1, idx, "点卡片 → 不触发");
    }

    pet_ui_set_layout(0);
    render(RENDER_TICKS);
}

static void guard_checks(void)
{
    pet_guard_ops_t ops = { sim_set_brightness, sim_set_display_on,
                            sim_set_offset, sim_set_layout };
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
    expect(pet_guard_level() == PET_GUARD_ACTIVE && g_brightness == 100 &&
               g_display_on,
           "插线已桥接 5min：保持设置亮度不降亮");

    t += PET_GUARD_IDLE_OFF_MS - PET_GUARD_IDLE_DIM_MS;
    pet_guard_tick(t, true);
    expect(pet_guard_level() == PET_GUARD_ACTIVE && g_display_on &&
               g_brightness == 100,
           "插线已桥接 30min：仍保持常亮");

    t += 1000;
    pet_guard_tick(t, false);
    expect(pet_guard_level() == PET_GUARD_ACTIVE && g_brightness == 100,
           "断连瞬间不降亮");

    t += PET_GUARD_LINK_OFF_MS;
    pet_guard_tick(t, false);
    expect(pet_guard_level() == PET_GUARD_OFF && !g_display_on,
           "插线未桥接 10s：不降亮直接熄屏");

    pet_guard_activity();
    pet_guard_tick(t + 1, false);
    expect(pet_guard_level() == PET_GUARD_ACTIVE && g_display_on &&
               g_brightness == 100,
           "断连后触摸/按键唤醒：恢复亮屏并重开 10s 窗口");

    t += 1 + PET_GUARD_LINK_OFF_MS;
    pet_guard_tick(t, false);
    expect(pet_guard_level() == PET_GUARD_OFF && !g_display_on,
           "唤醒后 10s 无操作：再次自动熄屏");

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
    expect(pet_ui_panel() == 3, "切到面板 3（今日统计）");
    pet_daily_t daily = {
        .done = 18,
        .tokens_in = 142300,
        .tokens_out = 38400,
        .active_min = 135,
        .cost_cents = 42,
    };
    pet_ui_set_daily_offline(false);
    pet_ui_set_daily(&daily);
    render(RENDER_TICKS);
    expect(region_pixels(8, 98, 464, 366) > 500, "面板 3：今日统计卡片与比例条已绘制");
    dump("14-panel-daily");

    pet_notify_t n = {
        .level = PET_NOTIFY_WARN,
        .title = "Agent",
        .body = "Need approval on PR #42",
        .ttl_s = 0,
        .sound = true,
    };
    pet_ui_show_notify(&n);
    render(RENDER_TICKS);
    expect(region_pixels(20, 56, 440, 64) > 0, "notify 气泡已弹出");
    dump("15-notify");
    pet_ui_dismiss_notify();
    render(RENDER_TICKS);

    pet_ui_set_shade_open(true);
    pet_ui_set_prism_state(false, 1);
    render(RENDER_TICKS);
    report_mem("shade open (panel 3)");
    expect(region_pixels(54, 42, 372, 390) > 0, "下拉九宫格 + 棱镜双胶囊已绘制");
    dump("16-shade");
    pet_ui_set_shade_open(false);
    pet_ui_set_prism_state(false, 0);
    render(RENDER_TICKS);

    pet_ui_set_panel(PET_UI_PANEL_PRISM);
    expect(pet_ui_panel() == PET_UI_PANEL_PRISM, "切到面板 4（全息棱镜）");
    pet_ui_set_time("14:32");
    pet_ui_clear_pet();
    pet_status_t pst = {0};
    pst.connected = false;
    pet_ui_set_status(&pst);
    render(RENDER_TICKS);
    report_mem("panel 4 prism clock");
    expect(region_pixels(60, 60, 360, 360) > 500, "面板 4：无桌宠全息大时钟已绘制");
    expect(region_pixels(0, 0, SCREEN_W, BAR_H0) == 0, "面板 4：顶栏已隐藏保持纯黑无杂光");
    dump("19-prism-clock");

    {
        static uint8_t pframe[PET_UI_FRAME_W * PET_UI_FRAME_H * 2];
        fill_pet_frame(pframe, 0x07FF);
        pet_ui_show_frame(pframe);
        pst.connected = true;
        pst.action = PET_ACTION_RUNNING;
        pst.counts[1] = 2;
        pet_ui_set_status(&pst);
        render(120);
        dump("20-prism-pet-running");

        pst.action = PET_ACTION_FAILED;
        pst.counts[0] = 1;
        pet_ui_set_status(&pst);
        fill_pet_frame(pframe, 0xF98C);
        pet_ui_show_frame(pframe);
        render(80);
        dump("21-prism-pet-error");

        pst.action = PET_ACTION_WAITING;
        pst.counts[2] = 3;
        pet_ui_set_status(&pst);
        fill_pet_frame(pframe, 0xFEA0);
        pet_ui_show_frame(pframe);
        render(80);
        dump("22-prism-pet-waiting");

        pet_ui_set_prism_tilt(10, -8);
        pet_ui_set_prism_state(true, 1);
        render(60);
        report_mem("panel 4 prism pet+tilt");
        dump("23-prism-tilt");
        pet_ui_set_shade_open(true);
        render(RENDER_TICKS);
        report_mem("panel 4 + shade open");
        pet_ui_set_shade_open(false);
        pet_ui_set_prism_tilt(0, 0);
        pet_ui_set_prism_state(true, 0);
    }

    pet_ui_set_panel(PET_UI_PANEL_COUNT);
    expect(pet_ui_panel() == 0, "越界回绕到面板 0");
    pet_ui_set_panel(-1);
    expect(pet_ui_panel() == PET_UI_PANEL_COUNT - 1, "负数回绕到面板 4");
    pet_ui_set_panel(0);
    render(RENDER_TICKS);
}

/* 打字气泡：跟着拍下的爪子换边，600ms 无新按键自动隐藏 */
static void key_bubble_checks(void)
{
    const pet_ui_layout_t *L;
    int w = 110;
    int h = 70;
    int left_x0;
    int right_x0;
    int y0;

    printf("scenario: typing key bubble\n");

    pet_ui_set_panel(0);
    pet_ui_set_layout(0);
    render(RENDER_TICKS);
    L = pet_ui_layout();
    left_x0 = L->pet_x;
    right_x0 = L->pet_x + L->pet_w - w;
    y0 = L->pet_y;

    pet_ui_show_key("SPC", false);
    render(RENDER_TICKS);
    expect(region_color_pixels(right_x0, y0, w, h, 0xFFFF) > 50,
           "右爪拍下：气泡在桌宠区右上角");
    dump("17-key-bubble-right");

    pet_ui_show_key("ENT", true);
    render(RENDER_TICKS);
    expect(region_color_pixels(left_x0, y0, w, h, 0xFFFF) > 50,
           "左爪拍下：气泡换到左上角");
    expect(region_color_pixels(right_x0, y0, w, h, 0xFFFF) == 0,
           "换边后右上角不再残留");
    dump("18-key-bubble-left");

    render(160); /* 800ms，超过 600ms 的隐藏定时器 */
    expect(region_color_pixels(left_x0, y0, w, h, 0xFFFF) == 0,
           "600ms 无新按键后气泡自动隐藏");

    pet_ui_show_key("a", false);
    render(RENDER_TICKS);
    expect(region_color_pixels(right_x0, y0, w, h, 0xFFFF) > 50, "再次按键重新显示");
}

static void toy_checks(void)
{
    printf("scenario: gravity toy mode (Plan A)\n");
    pet_ui_set_time("15:18");

    /* 1. 正立待机（0°） */
    pet_meta_t bamboo = {
        .pet = "bamboo",
        .body = 0x5CE08B,
        .accent = 0xD8FDE4,
        .eye = 0x12261B,
        .rim = 0x5CE08B,
        .ear_style = PET_EAR_LEAF,
        .body_shape = PET_SHAPE_ROUND,
    };
    pet_ui_set_pet_meta(&bamboo);
    pet_ui_set_toy_mode(true);
    expect(pet_ui_toy_mode(), "toy mode enabled");
    report_mem("toy mode active");
    for (int i = 0; i < 12; i++) {
        pet_ui_toy_step(0, 1000, false, 33);
    }
    expect(pet_ui_toy_rot90() == 0, "upright rot90 == 0");
    render(RENDER_TICKS);
    dump("30-toy-idle-bamboo");

    /* 2. 重力向右（90° 贴右墙翻身） */
    pet_meta_t cat = {
        .pet = "cat",
        .body = 0xFFBD6E,
        .accent = 0xFFF2DF,
        .eye = 0x2A1B12,
        .rim = 0xFFBD6E,
        .ear_style = PET_EAR_POINTY,
        .body_shape = PET_SHAPE_ROUND,
    };
    pet_ui_set_pet_meta(&cat);
    for (int i = 0; i < 28; i++) {
        pet_ui_toy_step(950, 200, false, 33);
    }
    expect(pet_ui_toy_rot90() == 1, "right tilt rot90 == 1");
    render(RENDER_TICKS);
    dump("31-toy-slide-cat");

    /* 3. 倒置贴顶（180° 完全翻身倒立！） */
    pet_meta_t bunny = {
        .pet = "bunny",
        .body = 0xF4B6D2,
        .accent = 0xFFF0F6,
        .eye = 0x2E1A24,
        .rim = 0xF4B6D2,
        .ear_style = PET_EAR_LONG,
        .body_shape = PET_SHAPE_CAPSULE,
    };
    pet_ui_set_pet_meta(&bunny);
    for (int i = 0; i < 32; i++) {
        pet_ui_toy_step(-100, -980, false, 33);
    }
    expect(pet_ui_toy_rot90() == 2, "upside down rot90 == 2");
    render(RENDER_TICKS);
    dump("32-toy-upside-bunny");

    /* 4. 摇晃弹起晕眩 */
    pet_meta_t fox = {
        .pet = "fox",
        .body = 0xFF8450,
        .accent = 0xFFF0E5,
        .eye = 0x26140D,
        .rim = 0xFF8450,
        .ear_style = PET_EAR_POINTY,
        .body_shape = PET_SHAPE_SQUIRCLE,
    };
    pet_ui_set_pet_meta(&fox);
    pet_ui_toy_step(120, 900, true, 33);
    for (int i = 0; i < 6; i++) {
        pet_ui_toy_step(120, 900, false, 33);
    }
    render(RENDER_TICKS);
    dump("33-toy-dizzy-fox");

    pet_ui_set_toy_mode(false);
    expect(!pet_ui_toy_mode(), "toy mode disabled");
    render(RENDER_TICKS);
    report_mem("toy mode exited");
}

int main(void)
{
    static uint8_t pet_frame[PET_UI_FRAME_W * PET_UI_FRAME_H * 2];
    uint32_t cps[CP_MAX];
    size_t cp_count;
    int base_line;
    pet_status_t st = {0};

    setvbuf(stdout, NULL, _IONBF, 0);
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

    printf("scenario: layout preview\n");
    for (int i = 0; i < PET_UI_LAYOUT_COUNT; i++) {
        char name[32];

        pet_ui_set_layout(i);
        render(RENDER_TICKS);
        snprintf(name, sizeof(name), "1%d-layout", i);
        dump(name);
    }
    pet_ui_set_layout(0);
    render(RENDER_TICKS);

    boundary_checks(&st, pet_frame);
    touch_checks();
    marquee_checks(&st);
    layout_checks();
    guard_checks();
    panel_checks();
    key_bubble_checks();
    toy_checks();

    report_mem("end of run");
    printf("failed checks: %d\n", g_fail);
    return g_fail ? 1 : 0;
}
