#include "pet_ui.h"

#include <stdio.h>

#include "pet_font.h"

#define COL_COUNT 4
#define BAR_TEXT_Y 14
#define GRID_TITLE_Y (PET_UI_GRID_Y + 16)
#define GRID_VALUE_Y (PET_UI_GRID_Y + 56)

#define COLOR_TEXT 0xE6E6E6
#define COLOR_MUTED 0x8B8D98
#define COLOR_ERROR 0xE5484D
#define COLOR_RUNNING 0x30A46C
#define COLOR_WAITING 0xF5A524
#define COLOR_DONE 0x8B8D98

static const char *const kTitles[COL_COUNT] = {"异常", "进行中", "待操作",
                                               "已结束"};
static const char *const kSvcPrefix = "服务";
static const char *const kDisconnected = "未连接";

static lv_obj_t *bar_label;
static lv_obj_t *svc_label;
static lv_obj_t *svc_dot;
static lv_obj_t *pet_img;
static lv_obj_t *col_title[COL_COUNT];
static lv_obj_t *col_value[COL_COUNT];

static lv_image_dsc_t frame_dsc;

static lv_color_t col_color(int i)
{
    static const uint32_t hex[COL_COUNT] = {
        COLOR_ERROR, COLOR_RUNNING, COLOR_WAITING, COLOR_DONE,
    };
    return lv_color_hex(hex[i]);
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

void pet_ui_init(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_black(), LV_PART_MAIN);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    bar_label = make_label(scr, 16, BAR_TEXT_Y, 280, COLOR_TEXT);
    lv_obj_set_style_text_align(bar_label, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_label_set_text(bar_label, "--");

    svc_label = make_label(scr, 300, BAR_TEXT_Y, 130, COLOR_TEXT);
    lv_obj_set_style_text_align(svc_label, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_label_set_text(svc_label, "--/--");

    svc_dot = lv_obj_create(scr);
    lv_obj_remove_style_all(svc_dot);
    lv_obj_set_size(svc_dot, 10, 10);
    lv_obj_set_pos(svc_dot, 446, BAR_TEXT_Y + 5);
    lv_obj_set_style_radius(svc_dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(svc_dot, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(svc_dot, lv_color_hex(COLOR_MUTED), LV_PART_MAIN);

    pet_img = lv_image_create(scr);
    lv_obj_set_pos(pet_img, PET_UI_PET_X, PET_UI_PET_Y);
    lv_obj_add_flag(pet_img, LV_OBJ_FLAG_HIDDEN);

    frame_dsc.header.cf = LV_COLOR_FORMAT_RGB565_SWAPPED;
    frame_dsc.header.w = PET_UI_PET_W;
    frame_dsc.header.h = PET_UI_PET_H;
    frame_dsc.data_size = (uint32_t)PET_UI_PET_W * PET_UI_PET_H * 2;
    frame_dsc.data = NULL;

    for (int i = 0; i < COL_COUNT; i++) {
        col_title[i] = make_label(scr, i * PET_UI_COL_W, GRID_TITLE_Y,
                                  PET_UI_COL_W, 0);
        lv_obj_set_style_text_color(col_title[i], col_color(i), LV_PART_MAIN);
        lv_label_set_text(col_title[i], kTitles[i]);

        col_value[i] = make_label(scr, i * PET_UI_COL_W, GRID_VALUE_Y,
                                  PET_UI_COL_W, 0);
        lv_obj_set_style_text_color(col_value[i], col_color(i), LV_PART_MAIN);
        lv_obj_set_style_text_font(col_value[i], &lv_font_montserrat_32,
                                   LV_PART_MAIN);
        lv_label_set_text(col_value[i], "0");
    }
}

void pet_ui_set_font(const lv_font_t *font)
{
    if (!font) {
        return;
    }
    lv_obj_set_style_text_font(bar_label, font, LV_PART_MAIN);
    lv_obj_set_style_text_font(svc_label, font, LV_PART_MAIN);
    for (int i = 0; i < COL_COUNT; i++) {
        lv_obj_set_style_text_font(col_title[i], font, LV_PART_MAIN);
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

void pet_ui_invalidate_text(void)
{
    lv_obj_invalidate(bar_label);
    lv_obj_invalidate(svc_label);
    for (int i = 0; i < COL_COUNT; i++) {
        lv_obj_invalidate(col_title[i]);
    }
}

void pet_ui_set_status(const pet_status_t *st)
{
    char buf[32];

    if (st->connected) {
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
        lv_label_set_text(bar_label, kDisconnected);
        lv_obj_set_style_text_color(bar_label, lv_color_hex(COLOR_MUTED),
                                    LV_PART_MAIN);
        lv_label_set_text(svc_label, "--/--");
        lv_obj_set_style_bg_color(svc_dot, lv_color_hex(COLOR_MUTED),
                                  LV_PART_MAIN);
    }

    for (int i = 0; i < COL_COUNT; i++) {
        snprintf(buf, sizeof(buf), "%u", st->counts[i]);
        lv_label_set_text(col_value[i], buf);
    }
}

void pet_ui_show_frame(const uint8_t *rgb565)
{
    frame_dsc.data = rgb565;
    lv_image_set_src(pet_img, &frame_dsc);
    lv_obj_clear_flag(pet_img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(pet_img);
}

void pet_ui_clear_pet(void)
{
    lv_obj_add_flag(pet_img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(pet_img);
}
