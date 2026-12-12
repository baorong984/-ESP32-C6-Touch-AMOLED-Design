#include "pet_ui.h"

#include <stdio.h>

#include "pet_font.h"
#include "pet_font_noto.h"

#define COL_COUNT 4
#define BAR_TEXT_Y 12
/* 计数卡片里的标题与数字按基线定位，换字号时数字才不会上下飘 */
#define GRID_TITLE_BASELINE (PET_UI_GRID_Y + 39)
#define GRID_VALUE_BASELINE (PET_UI_GRID_Y + 80)

/* 顶栏：状态点 + 标签 …… 时间 + 服务计数 + 健康点 */
#define STATE_DOT_X 20
#define STATE_DOT_Y 20
#define STATE_DOT_SIZE 8
#define BAR_LABEL_X 36
#define BAR_LABEL_W 200
#define TIME_LABEL_X 256
#define TIME_LABEL_W 76
#define SVC_LABEL_X 342
#define SVC_LABEL_W 100
#define SVC_DOT_X 452

#define CARD_PAD 14
#define CARD_COLOR 0x1C1C1E
#define CARD_RADIUS 20

/* 底板色与 tools/make_atlas.py 的合成底色绑定：帧是按这个底色合成的，改这里要同步改转码工具 */
#define STAGE_COLOR 0x101010
#define STAGE_X 8
#define STAGE_Y 52
#define STAGE_W (PET_UI_SCREEN_W - 16)
#define STAGE_H 320
#define STAGE_RADIUS 24

/* iOS 深色系统色：数字用主色，状态色只出现在标题上 */
#define COLOR_TEXT 0xFFFFFF
#define COLOR_SECONDARY 0x8E8E93
#define COLOR_ERROR 0xFF453A
#define COLOR_RUNNING 0x30D158
#define COLOR_WAITING 0xFFD60A
#define COLOR_DONE 0x8E8E93

static const char *const kTitles[COL_COUNT] = {"异常", "进行中", "待操作",
                                               "已结束"};
static const char *const kSvcPrefix = "服务";
static const char *const kDisconnected = "未连接";

static lv_obj_t *root;
static lv_obj_t *state_bar;
static lv_obj_t *bar_label;
static lv_obj_t *time_label;
static lv_obj_t *svc_label;
static lv_obj_t *svc_dot;
static lv_obj_t *pet_img;
static lv_obj_t *col_title[COL_COUNT];
static lv_obj_t *col_value[COL_COUNT];

static lv_image_dsc_t frame_dsc;
static pet_ui_touch_cb_t s_touch_cb;
static int s_off_x;
static int s_off_y;

/* 桌宠区内的点击由屏幕统一处理：其余对象都不可点，命中测试落到屏幕上 */
static void on_screen_pressed(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_active();
    lv_point_t pt;

    LV_UNUSED(e);
    if (!s_touch_cb || !indev) {
        return;
    }

    lv_indev_get_point(indev, &pt);
    s_touch_cb(pt.x >= PET_UI_PET_X + s_off_x &&
               pt.x < PET_UI_PET_X + PET_UI_PET_W + s_off_x &&
               pt.y >= PET_UI_PET_Y + s_off_y &&
               pt.y < PET_UI_PET_Y + PET_UI_PET_H + s_off_y);
}

static lv_obj_t *make_plain(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *obj = lv_obj_create(parent);

    lv_obj_remove_style_all(obj);
    lv_obj_set_clickable(obj, false);
    lv_obj_set_scrollable(obj, false);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    return obj;
}

static lv_color_t col_color(int i)
{
    static const uint32_t hex[COL_COUNT] = {
        COLOR_ERROR, COLOR_RUNNING, COLOR_WAITING, COLOR_DONE,
    };
    return lv_color_hex(hex[i]);
}

static lv_color_t action_color(pet_action_t action)
{
    switch (action) {
    case PET_ACTION_FAILED: return lv_color_hex(COLOR_ERROR);
    case PET_ACTION_RUNNING: return lv_color_hex(COLOR_RUNNING);
    case PET_ACTION_WAITING: return lv_color_hex(COLOR_WAITING);
    default: return lv_color_hex(COLOR_DONE);
    }
}

static lv_obj_t *make_label(lv_obj_t *parent, int x, int y, int w, uint32_t hex)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_pos(label, x, y);
    lv_obj_set_width(label, w);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(hex), LV_PART_MAIN);
    return label;
}

/* 计数位数多了就降字号，5 位数在 48px 下会超出卡片宽度 */
static const lv_font_t *value_font(const char *text, int width)
{
    static const lv_font_t *const fonts[] = {
        &noto_48,
        &noto_32,
        &noto_24,
    };
    lv_point_t size;

    for (size_t i = 0; i < sizeof(fonts) / sizeof(fonts[0]); i++) {
        lv_text_get_size(&size, text, fonts[i], 0, 0, LV_COORD_MAX,
                         LV_TEXT_FLAG_NONE);
        if (size.x <= width) {
            return fonts[i];
        }
    }
    return fonts[sizeof(fonts) / sizeof(fonts[0]) - 1];
}

/* 不同字号的行度量不同，按基线定位才能让同一行的文字落在同一条线上 */
static void place_baseline(lv_obj_t *label, int baseline)
{
    const lv_font_t *font = lv_obj_get_style_text_font(label, LV_PART_MAIN);

    lv_obj_set_y(label, baseline - (font->line_height - font->base_line));
}

static lv_obj_t *make_card(lv_obj_t *parent, int index)
{
    lv_obj_t *card = make_plain(parent, index * PET_UI_COL_W + PET_UI_CARD_INSET,
                                PET_UI_GRID_Y, PET_UI_COL_W - PET_UI_CARD_INSET * 2,
                                PET_UI_GRID_H - 8);

    lv_obj_set_style_radius(card, CARD_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_bg_color(card, lv_color_hex(CARD_COLOR), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
    return card;
}

void pet_ui_init(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_scrollable(scr, false);
    lv_obj_set_clickable(scr, true);
    lv_obj_add_event_cb(scr, on_screen_pressed, LV_EVENT_PRESSED, NULL);

    /* 全部内容挂在 root 下，像素位移只需要移动 root */
    root = make_plain(scr, 0, 0, PET_UI_SCREEN_W, PET_UI_SCREEN_H);

    state_bar = make_plain(root, STATE_DOT_X, STATE_DOT_Y, STATE_DOT_SIZE,
                           STATE_DOT_SIZE);
    lv_obj_set_style_radius(state_bar, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(state_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(state_bar, lv_color_hex(COLOR_SECONDARY),
                              LV_PART_MAIN);

    bar_label = make_label(root, BAR_LABEL_X, BAR_TEXT_Y, BAR_LABEL_W,
                           COLOR_TEXT);
    lv_obj_set_style_text_align(bar_label, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    /* 标签长度由主机决定，超宽时截断成省略号，绝不能折行压到桌宠底板上 */
    lv_label_set_long_mode(bar_label, LV_LABEL_LONG_DOT);
    lv_label_set_text(bar_label, "--");

    /* 时间只有数字，用内置字体即可，不占主机下发的字形缓存 */
    time_label = make_label(root, TIME_LABEL_X, BAR_TEXT_Y, TIME_LABEL_W,
                            COLOR_TEXT);
    lv_obj_set_style_text_align(time_label, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_text_font(time_label, &noto_24, LV_PART_MAIN);
    lv_obj_set_height(time_label, noto_24.line_height);
    lv_obj_set_hidden(time_label, true);

    svc_label = make_label(root, SVC_LABEL_X, BAR_TEXT_Y, SVC_LABEL_W,
                           COLOR_SECONDARY);
    lv_obj_set_style_text_align(svc_label, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_label_set_long_mode(svc_label, LV_LABEL_LONG_DOT);
    lv_label_set_text(svc_label, "--/--");

    svc_dot = make_plain(root, SVC_DOT_X, STATE_DOT_Y, STATE_DOT_SIZE,
                         STATE_DOT_SIZE);
    lv_obj_set_style_radius(svc_dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(svc_dot, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(svc_dot, lv_color_hex(COLOR_SECONDARY),
                              LV_PART_MAIN);

    /* 桌宠底板：让顶栏 / 桌宠 / 计数三个区域边界清楚 */
    lv_obj_t *stage = make_plain(root, STAGE_X, STAGE_Y, STAGE_W, STAGE_H);
    lv_obj_set_style_radius(stage, STAGE_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_bg_color(stage, lv_color_hex(STAGE_COLOR), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(stage, LV_OPA_COVER, LV_PART_MAIN);

    pet_img = lv_image_create(root);
    lv_obj_set_clickable(pet_img, false);
    lv_obj_set_pos(pet_img, PET_UI_PET_X, PET_UI_PET_Y);
    /* 不要手动放大对象尺寸：LVGL 会把源图在对象内居中，导致缩放后整体偏移。
       保持对象为源帧尺寸，由 scale 决定屏上显示尺寸。 */
    lv_image_set_pivot(pet_img, 0, 0);
    lv_image_set_scale(pet_img, PET_UI_PET_SCALE);
    lv_obj_set_hidden(pet_img, true);

    frame_dsc.header.cf = LV_COLOR_FORMAT_RGB565_SWAPPED;
    frame_dsc.header.w = PET_UI_FRAME_W;
    frame_dsc.header.h = PET_UI_FRAME_H;
    frame_dsc.data_size = (uint32_t)PET_UI_FRAME_W * PET_UI_FRAME_H * 2;
    frame_dsc.data = NULL;

    for (int i = 0; i < COL_COUNT; i++) {
        int x = i * PET_UI_COL_W + PET_UI_CARD_INSET + CARD_PAD;
        int w = PET_UI_COL_W - PET_UI_CARD_INSET * 2 - CARD_PAD * 2;

        make_card(root, i);

        col_title[i] = make_label(root, x, 0, w, 0);
        lv_obj_set_style_text_align(col_title[i], LV_TEXT_ALIGN_LEFT,
                                    LV_PART_MAIN);
        lv_obj_set_style_text_color(col_title[i], col_color(i), LV_PART_MAIN);
        lv_label_set_text(col_title[i], kTitles[i]);
        place_baseline(col_title[i], GRID_TITLE_BASELINE);

        col_value[i] = make_label(root, x, 0, w, COLOR_TEXT);
        lv_obj_set_style_text_align(col_value[i], LV_TEXT_ALIGN_LEFT,
                                    LV_PART_MAIN);
        lv_obj_set_style_text_font(col_value[i], &noto_48, LV_PART_MAIN);
        lv_label_set_text(col_value[i], "0");
        place_baseline(col_value[i], GRID_VALUE_BASELINE);
    }
}

void pet_ui_set_touch_cb(pet_ui_touch_cb_t cb)
{
    s_touch_cb = cb;
}

void pet_ui_set_offset(int dx, int dy)
{
    s_off_x = dx;
    s_off_y = dy;
    lv_obj_set_pos(root, dx, dy);
    /* 位移后旧位置已经不属于任何对象，必须整屏重绘，否则会留下残影 */
    lv_obj_invalidate(lv_screen_active());
}

void pet_ui_set_font(const lv_font_t *font)
{
    if (!font) {
        return;
    }
    lv_obj_set_style_text_font(bar_label, font, LV_PART_MAIN);
    lv_obj_set_style_text_font(svc_label, font, LV_PART_MAIN);
    /* 省略号模式只有在高度放不下第二行时才生效，所以要把高度钉成一行 */
    lv_obj_set_height(bar_label, font->line_height);
    lv_obj_set_height(svc_label, font->line_height);
    for (int i = 0; i < COL_COUNT; i++) {
        lv_obj_set_style_text_font(col_title[i], font, LV_PART_MAIN);
        place_baseline(col_title[i], GRID_TITLE_BASELINE);
    }
}

void pet_ui_invalidate_text(void)
{
    lv_obj_invalidate(bar_label);
    lv_obj_invalidate(svc_label);
    for (int i = 0; i < COL_COUNT; i++) {
        lv_obj_invalidate(col_title[i]);
    }
}

size_t pet_ui_fixed_codepoints(uint32_t *out, size_t max)
{
    size_t n = 0;

    for (int i = 0; i < COL_COUNT && n < max; i++) {
        n += pet_font_utf8_decode(kTitles[i], out + n, max - n);
    }
    if (n < max) {
        n += pet_font_utf8_decode(kSvcPrefix, out + n, max - n);
    }
    if (n < max) {
        n += pet_font_utf8_decode(kDisconnected, out + n, max - n);
    }
    return n;
}

void pet_ui_set_status(const pet_status_t *st)
{
    char buf[32];
    lv_color_t state_color;

    if (st->connected) {
        state_color = action_color(st->action);
        lv_label_set_text(bar_label, st->label);
        lv_obj_set_style_text_color(bar_label, lv_color_hex(COLOR_TEXT),
                                    LV_PART_MAIN);
        snprintf(buf, sizeof(buf), "%s %u/%u", kSvcPrefix, st->services_up,
                 st->services_total);
        lv_label_set_text(svc_label, buf);
        lv_obj_set_style_bg_color(svc_dot,
                                  st->services_ok ? lv_color_hex(COLOR_RUNNING)
                                                  : lv_color_hex(COLOR_ERROR),
                                  LV_PART_MAIN);
    } else {
        state_color = lv_color_hex(COLOR_SECONDARY);
        lv_label_set_text(bar_label, kDisconnected);
        lv_obj_set_style_text_color(bar_label, lv_color_hex(COLOR_SECONDARY),
                                    LV_PART_MAIN);
        lv_label_set_text(svc_label, "--/--");
        lv_obj_set_style_bg_color(svc_dot, lv_color_hex(COLOR_SECONDARY),
                                  LV_PART_MAIN);
    }

    lv_obj_set_style_bg_color(state_bar, state_color, LV_PART_MAIN);

    for (int i = 0; i < COL_COUNT; i++) {
        snprintf(buf, sizeof(buf), "%u", st->counts[i]);
        lv_obj_set_style_text_font(col_value[i],
                                   value_font(buf, PET_UI_COL_W -
                                                      PET_UI_CARD_INSET * 2 -
                                                      CARD_PAD * 2),
                                   LV_PART_MAIN);
        lv_label_set_text(col_value[i], buf);
        place_baseline(col_value[i], GRID_VALUE_BASELINE);
    }
}

void pet_ui_set_time(const char *hhmm)
{
    bool show = hhmm && hhmm[0];

    lv_obj_set_hidden(time_label, !show);
    if (show) {
        lv_label_set_text(time_label, hhmm);
    }
}

void pet_ui_show_frame(const uint8_t *rgb565)
{
    frame_dsc.data = rgb565;
    lv_image_set_src(pet_img, &frame_dsc);
    lv_obj_set_hidden(pet_img, false);
    lv_obj_invalidate(pet_img);
}

void pet_ui_clear_pet(void)
{
    lv_obj_set_hidden(pet_img, true);
    lv_obj_invalidate(pet_img);
}
