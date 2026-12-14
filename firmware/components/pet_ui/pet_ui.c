#include "pet_ui.h"

#include <stdio.h>
#include <string.h>

#include "pet_font.h"
#include "pet_font_noto.h"
#include "pet_icon.h"

#define COL_COUNT 4
#define BAR_TEXT_Y 12
/* 计数卡片里的标题与数字按基线定位（相对卡片行顶），换字号时数字才不会上下飘 */
#define GRID_TITLE_BASELINE 29
#define GRID_VALUE_BASELINE 68

/* 顶栏标签跑马灯：文字短于显示区也滚，静止的亮字最容易烧屏 */
#define BAR_MARQUEE_GAP_SPACES 8
#define BAR_MARQUEE_SPEED_PX_S 36

/* 顶栏：状态点 + 标签 …… 时间 + 面板指示点 + 电池 */
#define STATE_DOT_X 20
#define STATE_DOT_Y 20
#define STATE_DOT_SIZE 8
#define BAR_LABEL_X 34
#define BAR_LABEL_W 168
#define TIME_LABEL_X 206
#define TIME_LABEL_W 74

/* 面板指示点：当前面板高亮，其余灰 */
#define PANEL_DOT_X0 320
#define PANEL_DOT_STEP 18
#define PANEL_DOT_SIZE 8

/* 面板 1（桥接机资源）：2×2 四张环形进度卡 */
#define SYS_CARD_X 8
#define SYS_CARD_W 226
#define SYS_CARD_H 200
#define SYS_CARD_GAP 12
#define SYS_CARD_Y0 56
#define SYS_TITLE_X 16
#define SYS_TITLE_Y 12
#define SYS_ARC_SIZE 124
#define SYS_ARC_W 14
#define SYS_SUB_Y 168
#define SYS_ROWS 4

/* 面板 2（服务状态）：汇总行 + 3×3 图标格 */
#define SVC_SUM_Y 58
#define SVC_SUM_DOT_X 16
#define SVC_SUM_TEXT_X 36
#define SVC_CELL_X0 10
#define SVC_CELL_Y0 100
#define SVC_CELL_W 146
#define SVC_CELL_H 116
#define SVC_CELL_GAP 11
#define SVC_CELL_DOT_SIZE 10
#define SVC_CELL_ICON_Y 10
#define SVC_CELL_TAG_Y 54
#define SVC_CELL_MS_Y 92

#define CARD_PAD 10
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
#define COLOR_MUTED 0x8B8D98
#define COLOR_TRACK 0x2C2C2E

static const char *const kTitles[COL_COUNT] = {"异常", "进行中", "待操作",
                                               "已结束"};
static const char *const kDisconnected = "未连接";

/* 面板 1/2 文案全部 ASCII：不占主机下发的 32 个字形名额 */
static const char *const kSysTitles[SYS_ROWS] = {"CPU", "MEM", "GPU", "VRAM"};
static const char *const kNoData = "N/A";

static lv_obj_t *root;
static lv_obj_t *state_bar;
static lv_obj_t *bar_clip;
static lv_obj_t *bar_label;
static lv_obj_t *time_label;
static lv_obj_t *panel_dot[PET_UI_PANEL_COUNT];
static lv_obj_t *panel[PET_UI_PANEL_COUNT];
static int s_panel;
static void (*s_panel_cb)(int);

/* 面板 1：四张环形卡的标题、环、中心数值、副标题 */
static lv_obj_t *sys_value[SYS_ROWS];
static lv_obj_t *sys_arc[SYS_ROWS];
static lv_obj_t *sys_sub[SYS_ROWS];

/* 面板 2：汇总行与图标格 */
static lv_obj_t *svc_sum_dot;
static lv_obj_t *svc_sum_text;
static lv_obj_t *svc_cell[PET_UI_SVC_MAX];
static lv_obj_t *svc_icon[PET_UI_SVC_MAX];
static lv_obj_t *svc_tag[PET_UI_SVC_MAX];
static lv_obj_t *svc_ms[PET_UI_SVC_MAX];

static lv_obj_t *batt_body;
static lv_obj_t *batt_fill;
static lv_obj_t *batt_cap;
static lv_obj_t *batt_text;

/* 顶栏右侧电池组：图形图标（不占字库）+ Montserrat_14 数字 */
#define BATT_X 408
#define BATT_Y (BAR_TEXT_Y + 4)
#define BATT_W 22
#define BATT_H 12
#define BATT_FILL_W 20 /* body 边框内的净宽 */
#define BATT_TEXT_X 434
#define BATT_TEXT_W 38
#define COLOR_BATT_CHG 0x3B82F6
static lv_obj_t *pet_box;
static lv_obj_t *pet_img;
static lv_obj_t *pet_tap;
static lv_obj_t *grid_box;
static lv_obj_t *col_title[COL_COUNT];
static lv_obj_t *col_value[COL_COUNT];

static lv_image_dsc_t frame_dsc;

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

static void (*s_click_cb)(void);

static lv_obj_t *make_label(lv_obj_t *parent, int x, int y, int w, uint32_t hex);

/* ---------------- 顶栏下拉菜单 / 皮肤切换 ---------------- */

/* 与主机 tools/skins 目录下的皮肤 bin 文件名一一对应 */
static const char *const kSkins[] = {
    "bamboo", "baodi", "cyber", "deepseek", "diva", "doubao", "gemini",
    "gpt", "grok", "kimi", "mecha", "qingli", "qwen", "tangyuan", "whale",
    "whale-refined", "xiaohuang",
};
#define SKIN_COUNT (sizeof(kSkins) / sizeof(kSkins[0]))

/* 文案设计约束：全量唯一汉字码点必须 ≤ PET_FONT_GLYPH_MAX(32)，
 * 否则字形缓存溢出导致每帧状态都触发重传循环。
 * 新增文案优先复用主界面已有字（异常进行中待操作已结束未连接）或 ASCII。
 * 菜单与监控面板文案全部用 ASCII：主界面固定文案已占 14 个字形，
 * 余下 18 个名额留给主机标签里的动态中文字。 */
static const char *const kMenuSettings = "SET";
static const char *const kSkinsTitle = "SKINS";
static const char *const kBack = "Back";
static const char *const kNoHost = "未连接";
static const char *const kPushing = "Syncing";
static const char *const kSwitched = "OK";
static const char *const kSkinMissing = "No skin";
static const char *const kTileBright = "LIGHT";
static const char *const kTileOff = "OFF";
static const char *const kTileSync = "SYNC";
static const char *const kTileSkin = "SKIN";
static const char *const kTileRotate = "ROT";

/* 下拉面板磁贴：文案与 pet_ui.h 的 PET_UI_ACT_* 对应（0 号进设置页） */
static const char *const kTiles[6] = {
    kMenuSettings, kTileBright, kTileOff, kTileSync, kTileSkin, kTileRotate,
};
/* 磁贴序号 → 动作码；PET_UI_ACT_WAKE / PANEL_NEXT 不占磁贴，
   所以不能直接用序号当动作码 */
static const int kTileActs[6] = {
    PET_UI_ACT_SETTINGS, PET_UI_ACT_BRIGHT,    PET_UI_ACT_SCREEN_OFF,
    PET_UI_ACT_SYNC,     PET_UI_ACT_SKIN_NEXT, PET_UI_ACT_ROTATE,
};
#define TILE_ACT_COUNT 6

static const char *const kMenuStrings[] = {
    kMenuSettings, kSkinsTitle, kPushing, kTileBright,
    kTileOff,      kTileSync,   kTileSkin, kTileRotate,
};
#define MENU_STR_COUNT (sizeof(kMenuStrings) / sizeof(kMenuStrings[0]))

#define COLOR_PANEL 0x14141C
#define COLOR_BTN 0x22222E
#define COLOR_HANDLE 0x3A3A46

/* 安卓通知栏风格：面板高度、遮罩最大透明度、九宫格圆形磁贴 */
#define SHADE_H 400
#define SHADE_SCRIM_OPA 150
#define TILE_D 88 /* 圆形磁贴直径 */
#define TILE_COLS 3
#define TILE_ROWS 3
#define TILE_MX 54 /* (480 - 3*88) / 4 */
#define TILE_MY 28
#define TILE_Y0 56

static const lv_font_t *s_font;
static lv_obj_t *pull_strip;
static lv_obj_t *scrim;
static lv_obj_t *shade;
static int32_t s_shade_px; /* 面板当前露出高度 0..SHADE_H */
static bool s_shade_drag;
static int32_t s_drag_y0;
static int32_t s_drag_px0;
static lv_obj_t *settings_layer;
static lv_obj_t *status_label;
static lv_obj_t *skin_btn[SKIN_COUNT];
static char s_current_pet[32];
static char s_pending_skin[32];
static bool s_host_connected;
static void (*s_skin_cb)(const char *);
static void (*s_menu_cb)(int act);
static lv_obj_t *toast_lbl;
static lv_obj_t *off_layer;
static lv_obj_t *rotate_tile;
static bool s_rotate_on = true;
static int32_t s_press_y;
static bool s_press_tracking;

static void settings_open(void);

static void apply_font(lv_obj_t *obj)
{
    if (s_font) {
        lv_obj_set_style_text_font(obj, s_font, LV_PART_MAIN);
    }
}

static lv_obj_t *make_button(lv_obj_t *parent, int w, int h)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_bg_color(btn, lv_color_hex(COLOR_BTN), LV_PART_MAIN);
    lv_obj_set_style_radius(btn, 10, LV_PART_MAIN);
    lv_obj_set_style_border_width(btn, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn, 0, LV_PART_MAIN);
    return btn;
}

static lv_obj_t *button_label(lv_obj_t *btn, const char *text, uint32_t hex)
{
    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_color(lbl, lv_color_hex(hex), LV_PART_MAIN);
    apply_font(lbl);
    return lbl;
}

static void shade_apply(void)
{
    lv_obj_set_y(shade, s_shade_px - SHADE_H);
    lv_obj_set_style_bg_opa(scrim,
                            (lv_opa_t)(SHADE_SCRIM_OPA * s_shade_px / SHADE_H),
                            LV_PART_MAIN);
    if (s_shade_px > 0) {
        lv_obj_remove_flag(scrim, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(shade, LV_OBJ_FLAG_HIDDEN);
    }
}

static void shade_anim_exec(void *var, int32_t v)
{
    (void)var;
    s_shade_px = v;
    shade_apply();
}

static void shade_anim_done(lv_anim_t *a)
{
    (void)a;
    if (s_shade_px == 0) {
        lv_obj_add_flag(scrim, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(shade, LV_OBJ_FLAG_HIDDEN);
    }
}

static void shade_slide_to(int32_t target)
{
    lv_anim_t a;

    if (target == s_shade_px) {
        return;
    }
    lv_anim_delete(shade, NULL);
    lv_anim_init(&a);
    lv_anim_set_var(&a, shade);
    lv_anim_set_exec_cb(&a, shade_anim_exec);
    lv_anim_set_values(&a, s_shade_px, target);
    lv_anim_set_duration(&a, 220);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&a, shade_anim_done);
    lv_anim_start(&a);
}

/* 面板空白区按住上滑收起（跟手 + 松手吸附） */
static void shade_press_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_event_get_indev(e);
    lv_point_t p;

    if (code == LV_EVENT_PRESSED && indev) {
        lv_anim_delete(shade, NULL);
        lv_indev_get_point(indev, &p);
        s_drag_y0 = p.y;
        s_drag_px0 = s_shade_px;
        s_shade_drag = true;
    } else if (code == LV_EVENT_PRESSING && s_shade_drag && indev) {
        lv_indev_get_point(indev, &p);
        s_shade_px = s_drag_px0 + (p.y - s_drag_y0);
        if (s_shade_px < 0) {
            s_shade_px = 0;
        } else if (s_shade_px > SHADE_H) {
            s_shade_px = SHADE_H;
        }
        shade_apply();
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_shade_drag = false;
        if (s_shade_px * 5 < SHADE_H * 3) {
            shade_slide_to(0);
        } else {
            shade_slide_to(SHADE_H);
        }
    }
}

static void shade_scrim_click_cb(lv_event_t *e)
{
    (void)e;
    shade_slide_to(0);
}

static void shade_tile_click_cb(lv_event_t *e)
{
    int act = (int)(intptr_t)lv_event_get_user_data(e);

    if (act == PET_UI_ACT_SETTINGS) {
        shade_slide_to(0);
        settings_open();
        return;
    }
    /* 其余动作交给 main；除唤醒和旋转开关外都先收起面板 */
    if (act != PET_UI_ACT_WAKE && act != PET_UI_ACT_ROTATE) {
        shade_slide_to(0);
    }
    if (s_menu_cb) {
        s_menu_cb(act);
    }
}

static void shade_ensure(void)
{
    lv_obj_t *tile;
    lv_obj_t *lbl;
    lv_obj_t *handle;

    if (shade) {
        return;
    }

    scrim = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(scrim);
    lv_obj_set_size(scrim, PET_UI_SCREEN_W, PET_UI_SCREEN_H);
    lv_obj_set_pos(scrim, 0, 0);
    lv_obj_set_style_bg_color(scrim, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(scrim, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_add_flag(scrim, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(scrim, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(scrim, shade_scrim_click_cb, LV_EVENT_CLICKED, NULL);

    shade = lv_obj_create(scrim);
    lv_obj_remove_style_all(shade);
    lv_obj_set_size(shade, PET_UI_SCREEN_W, SHADE_H);
    lv_obj_set_pos(shade, 0, -SHADE_H);
    lv_obj_set_style_bg_color(shade, lv_color_hex(COLOR_PANEL), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(shade, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(shade, 22, LV_PART_MAIN);
    lv_obj_set_style_clip_corner(shade, true, LV_PART_MAIN);
    lv_obj_add_flag(shade, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(shade, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(shade, shade_press_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(shade, shade_press_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(shade, shade_press_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(shade, shade_press_cb, LV_EVENT_PRESS_LOST, NULL);

    /* 九宫格圆形磁贴：前 6 格有功能，其余占位（省字：面板不再放标题） */
    for (int i = 0; i < TILE_COLS * TILE_ROWS; i++) {
        int row = i / TILE_COLS;
        int col = i % TILE_COLS;
        lv_obj_t *tile = lv_button_create(shade);
        lv_obj_set_size(tile, TILE_D, TILE_D);
        lv_obj_set_pos(tile, TILE_MX + col * (TILE_D + TILE_MX),
                       TILE_Y0 + row * (TILE_D + TILE_MY));
        lv_obj_set_style_radius(tile, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_border_width(tile, 0, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(tile, 0, LV_PART_MAIN);

        if (i < TILE_ACT_COUNT) {
            lv_obj_set_style_bg_color(tile, lv_color_hex(0x1E3A2F),
                                      LV_PART_MAIN);
            lbl = lv_label_create(tile);
            lv_label_set_text(lbl, kTiles[i]);
            lv_obj_set_style_text_color(lbl, lv_color_hex(COLOR_RUNNING),
                                        LV_PART_MAIN);
            lv_obj_center(lbl);
            apply_font(lbl);
            lv_obj_add_event_cb(tile, shade_tile_click_cb, LV_EVENT_CLICKED,
                                (void *)(uintptr_t)kTileActs[i]);
            if (kTileActs[i] == PET_UI_ACT_ROTATE) {
                rotate_tile = tile;
            }
        } else {
            lv_obj_set_style_bg_color(tile, lv_color_hex(COLOR_BTN),
                                      LV_PART_MAIN);
            lv_obj_set_style_bg_opa(tile, LV_OPA_40, LV_PART_MAIN);
            lv_obj_clear_flag(tile, LV_OBJ_FLAG_CLICKABLE);
        }
    }

    handle = lv_obj_create(shade);
    lv_obj_remove_style_all(handle);
    lv_obj_set_size(handle, 90, 6);
    lv_obj_align(handle, LV_ALIGN_BOTTOM_MID, 0, -12);
    lv_obj_set_style_bg_color(handle, lv_color_hex(COLOR_HANDLE), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(handle, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(handle, LV_RADIUS_CIRCLE, LV_PART_MAIN);

    pet_ui_set_rotate_state(s_rotate_on);
}

static void settings_close_cb(lv_event_t *e)
{
    (void)e;
    if (settings_layer) {
        lv_obj_delete(settings_layer);
        settings_layer = NULL;
        status_label = NULL;
        memset(skin_btn, 0, sizeof(skin_btn));
    }
}

static void skin_click_cb(lv_event_t *e)
{
    size_t idx = (size_t)(uintptr_t)lv_event_get_user_data(e);
    const char *id = kSkins[idx];

    if (!s_host_connected) {
        if (status_label) {
            lv_label_set_text(status_label, kNoHost);
        }
        return;
    }
    /* 推送进行中（含已点选未 commit）不重复入队 */
    if (s_pending_skin[0] || strcmp(id, s_current_pet) == 0) {
        return;
    }
    snprintf(s_pending_skin, sizeof(s_pending_skin), "%s", id);
    if (status_label) {
        lv_label_set_text(status_label, kPushing);
    }
    if (s_skin_cb) {
        s_skin_cb(id);
    }
}

static void refresh_skin_btn(size_t i)
{
    bool cur = strcmp(kSkins[i], s_current_pet) == 0;
    lv_obj_t *lbl;

    if (!skin_btn[i]) {
        return;
    }
    lbl = lv_obj_get_child(skin_btn[i], 0);
    lv_obj_set_style_text_color(
        lbl, lv_color_hex(cur ? COLOR_RUNNING : COLOR_TEXT), LV_PART_MAIN);
}

static void settings_open(void)
{
    lv_obj_t *list;
    lv_obj_t *btn;
    lv_obj_t *lbl;
    size_t i;

    if (settings_layer) {
        return;
    }
    /* 重新进入设置页视为新一轮，清掉可能卡住的推送标记 */
    s_pending_skin[0] = '\0';
    settings_layer = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(settings_layer);
    lv_obj_set_size(settings_layer, PET_UI_SCREEN_W, PET_UI_SCREEN_H);
    lv_obj_set_style_bg_color(settings_layer, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(settings_layer, LV_OPA_COVER, LV_PART_MAIN);

    btn = make_button(settings_layer, 96, 40);
    lv_obj_set_pos(btn, 12, 10);
    button_label(btn, kBack, COLOR_TEXT);
    lv_obj_add_event_cb(btn, settings_close_cb, LV_EVENT_CLICKED, NULL);

    lbl = make_label(settings_layer, 120, 18, 240, COLOR_TEXT);
    lv_label_set_text(lbl, kSkinsTitle);
    apply_font(lbl);

    list = lv_obj_create(settings_layer);
    lv_obj_remove_style_all(list);
    lv_obj_set_pos(list, 0, 60);
    lv_obj_set_size(list, PET_UI_SCREEN_W, 356);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(list, 12, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, LV_PART_MAIN);

    for (i = 0; i < SKIN_COUNT; i++) {
        skin_btn[i] = make_button(list, 444, 52);
        lbl = button_label(skin_btn[i], kSkins[i], COLOR_TEXT);
        lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 16, 0);
        lv_obj_add_event_cb(skin_btn[i], skin_click_cb, LV_EVENT_CLICKED,
                            (void *)(uintptr_t)i);
        refresh_skin_btn(i);
    }

    status_label = make_label(settings_layer, 0, 428, PET_UI_SCREEN_W,
                              COLOR_MUTED);
    apply_font(status_label);
    if (!s_host_connected) {
        lv_label_set_text(status_label, kNoHost);
    }
}

static void pull_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_event_get_indev(e);
    lv_point_t p;

    if (code == LV_EVENT_PRESSED && indev) {
        shade_ensure();
        lv_anim_delete(shade, NULL);
        lv_indev_get_point(indev, &p);
        s_press_y = p.y;
        s_press_tracking = true;
    } else if (code == LV_EVENT_PRESSING && s_press_tracking && indev) {
        lv_indev_get_point(indev, &p);
        /* 面板跟手：露出高度 = 下拉位移 */
        s_shade_px = p.y - s_press_y;
        if (s_shade_px < 0) {
            s_shade_px = 0;
        } else if (s_shade_px > SHADE_H) {
            s_shade_px = SHADE_H;
        }
        shade_apply();
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_press_tracking = false;
        if (s_shade_px > 0) {
            shade_slide_to(s_shade_px * 5 > SHADE_H * 2 ? SHADE_H : 0);
        }
    }
}

static void pet_tap_event_cb(lv_event_t *e)
{
    (void)e;
    if (s_click_cb) {
        s_click_cb();
    }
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
                                0, PET_UI_COL_W - PET_UI_CARD_INSET * 2,
                                PET_UI_GRID_H - 8);

    lv_obj_set_style_radius(card, CARD_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_bg_color(card, lv_color_hex(CARD_COLOR), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
    return card;
}

/* 占用率配色：越高越警示 */
static lv_color_t pct_color(uint8_t pct)
{
    if (pct >= 90) {
        return lv_color_hex(COLOR_ERROR);
    }
    if (pct >= 70) {
        return lv_color_hex(COLOR_WAITING);
    }
    return lv_color_hex(COLOR_RUNNING);
}

static void build_panel_pet(lv_obj_t *parent)
{
    /* 桌宠底板：让顶栏 / 桌宠 / 计数三个区域边界清楚 */
    lv_obj_t *stage = make_plain(parent, STAGE_X, STAGE_Y, STAGE_W, STAGE_H);
    lv_obj_set_style_radius(stage, STAGE_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_bg_color(stage, lv_color_hex(STAGE_COLOR), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(stage, LV_OPA_COVER, LV_PART_MAIN);

    /* 桌宠与点击层挂在同一个容器里：方向位移时一起动，命中区自动跟随 */
    pet_box = make_plain(parent, PET_UI_PET_X, PET_UI_PET_Y, PET_UI_PET_W,
                         PET_UI_PET_H);

    pet_img = lv_image_create(pet_box);
    lv_obj_set_clickable(pet_img, false);
    lv_obj_set_pos(pet_img, 0, 0);
    /* 不要手动放大对象尺寸：LVGL 会把源图在对象内居中，导致缩放后整体偏移。
       保持对象为源帧尺寸，由 scale 决定屏上显示尺寸。 */
    lv_image_set_pivot(pet_img, 0, 0);
    lv_image_set_scale(pet_img, PET_UI_PET_SCALE);
    lv_obj_set_hidden(pet_img, true);

    /* 缩放后的显示区比图像对象大，按显示区铺点击层，否则桌宠右侧和下侧点不到 */
    pet_tap = make_plain(pet_box, 0, 0, PET_UI_PET_W, PET_UI_PET_H);
    lv_obj_set_clickable(pet_tap, true);
    lv_obj_add_event_cb(pet_tap, pet_tap_event_cb, LV_EVENT_CLICKED, NULL);

    frame_dsc.header.cf = LV_COLOR_FORMAT_RGB565_SWAPPED;
    frame_dsc.header.w = PET_UI_FRAME_W;
    frame_dsc.header.h = PET_UI_FRAME_H;
    frame_dsc.data_size = (uint32_t)PET_UI_FRAME_W * PET_UI_FRAME_H * 2;
    frame_dsc.data = NULL;

    /* 四张状态卡整体挂在一个容器里，方向位移时卡片与数字一起动 */
    grid_box = make_plain(parent, PET_UI_GRID_X, PET_UI_GRID_Y,
                          PET_UI_COL_W * COL_COUNT, PET_UI_GRID_H);

    for (int i = 0; i < COL_COUNT; i++) {
        int x = i * PET_UI_COL_W + PET_UI_CARD_INSET + CARD_PAD;
        int w = PET_UI_COL_W - PET_UI_CARD_INSET * 2 - CARD_PAD * 2;

        make_card(grid_box, i);

        col_title[i] = make_label(grid_box, x, 0, w, 0);
        lv_obj_set_style_text_align(col_title[i], LV_TEXT_ALIGN_LEFT,
                                    LV_PART_MAIN);
        lv_obj_set_style_text_color(col_title[i], col_color(i), LV_PART_MAIN);
        lv_label_set_text(col_title[i], kTitles[i]);
        place_baseline(col_title[i], GRID_TITLE_BASELINE);

        col_value[i] = make_label(grid_box, x, 0, w, COLOR_TEXT);
        lv_obj_set_style_text_align(col_value[i], LV_TEXT_ALIGN_LEFT,
                                    LV_PART_MAIN);
        lv_obj_set_style_text_font(col_value[i], &noto_48, LV_PART_MAIN);
        lv_label_set_text(col_value[i], "0");
        place_baseline(col_value[i], GRID_VALUE_BASELINE);
    }
}

static void build_panel_sys(lv_obj_t *parent)
{
    for (int i = 0; i < SYS_ROWS; i++) {
        int col = i % 2;
        int row = i / 2;
        int x = SYS_CARD_X + col * (SYS_CARD_W + SYS_CARD_GAP);
        int y = SYS_CARD_Y0 + row * (SYS_CARD_H + SYS_CARD_GAP);
        lv_obj_t *card = make_plain(parent, x, y, SYS_CARD_W, SYS_CARD_H);
        lv_obj_t *title;

        lv_obj_set_style_radius(card, CARD_RADIUS, LV_PART_MAIN);
        lv_obj_set_style_bg_color(card, lv_color_hex(CARD_COLOR), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);

        title = make_label(card, SYS_TITLE_X, SYS_TITLE_Y, 120,
                           COLOR_SECONDARY);
        lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
        lv_obj_set_style_text_font(title, &noto_24, LV_PART_MAIN);
        lv_label_set_text(title, kSysTitles[i]);

        sys_arc[i] = lv_arc_create(card);
        lv_obj_set_pos(sys_arc[i], (SYS_CARD_W - SYS_ARC_SIZE) / 2, 36);
        lv_obj_set_size(sys_arc[i], SYS_ARC_SIZE, SYS_ARC_SIZE);
        lv_obj_clear_flag(sys_arc[i], LV_OBJ_FLAG_CLICKABLE);
        lv_arc_set_range(sys_arc[i], 0, 100);
        lv_arc_set_value(sys_arc[i], 0);
        /* 整圈环，起点转到 12 点方向 */
        lv_arc_set_rotation(sys_arc[i], 270);
        lv_arc_set_bg_angles(sys_arc[i], 0, 360);
        lv_obj_remove_style(sys_arc[i], NULL, LV_PART_KNOB);
        lv_obj_set_style_arc_width(sys_arc[i], SYS_ARC_W, LV_PART_MAIN);
        lv_obj_set_style_arc_color(sys_arc[i], lv_color_hex(COLOR_TRACK),
                                   LV_PART_MAIN);
        lv_obj_set_style_arc_width(sys_arc[i], SYS_ARC_W, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(sys_arc[i], lv_color_hex(COLOR_SECONDARY),
                                   LV_PART_INDICATOR);

        sys_value[i] = make_label(sys_arc[i], 0, 0, SYS_ARC_SIZE, COLOR_TEXT);
        lv_obj_set_style_text_font(sys_value[i], &noto_48, LV_PART_MAIN);
        lv_label_set_text(sys_value[i], "--");
        lv_obj_align(sys_value[i], LV_ALIGN_CENTER, 0, 0);

        sys_sub[i] = make_label(card, 0, SYS_SUB_Y, SYS_CARD_W, COLOR_MUTED);
        lv_obj_set_style_text_font(sys_sub[i], &lv_font_montserrat_14,
                                   LV_PART_MAIN);
        lv_label_set_text(sys_sub[i], kNoData);
    }
}

static void build_panel_svc(lv_obj_t *parent)
{
    svc_sum_dot = make_plain(parent, SVC_SUM_DOT_X, SVC_SUM_Y + 8,
                             SVC_CELL_DOT_SIZE, SVC_CELL_DOT_SIZE);
    lv_obj_set_style_radius(svc_sum_dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(svc_sum_dot, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(svc_sum_dot, lv_color_hex(COLOR_SECONDARY),
                              LV_PART_MAIN);

    svc_sum_text = make_label(parent, SVC_SUM_TEXT_X, SVC_SUM_Y, 200,
                              COLOR_TEXT);
    lv_obj_set_style_text_align(svc_sum_text, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_text_font(svc_sum_text, &noto_24, LV_PART_MAIN);
    lv_label_set_text(svc_sum_text, "--/--");

    for (int i = 0; i < PET_UI_SVC_MAX; i++) {
        int col = i % 3;
        int row = i / 3;
        int x = SVC_CELL_X0 + col * (SVC_CELL_W + SVC_CELL_GAP);
        int y = SVC_CELL_Y0 + row * (SVC_CELL_H + SVC_CELL_GAP);

        svc_cell[i] = make_plain(parent, x, y, SVC_CELL_W, SVC_CELL_H);
        lv_obj_set_style_radius(svc_cell[i], CARD_RADIUS, LV_PART_MAIN);
        lv_obj_set_style_bg_color(svc_cell[i], lv_color_hex(CARD_COLOR),
                                  LV_PART_MAIN);
        lv_obj_set_style_bg_opa(svc_cell[i], LV_OPA_COVER, LV_PART_MAIN);

        /* 主机下发的单色蒙版，按服务状态着色；没下发时隐藏，只留 2 字符标识 */
        svc_icon[i] = lv_image_create(svc_cell[i]);
        lv_obj_set_pos(svc_icon[i], (SVC_CELL_W - PET_ICON_SIZE) / 2,
                       SVC_CELL_ICON_Y);
        lv_obj_set_size(svc_icon[i], PET_ICON_SIZE, PET_ICON_SIZE);
        lv_obj_set_style_image_recolor_opa(svc_icon[i], LV_OPA_COVER,
                                           LV_PART_MAIN);
        lv_obj_set_hidden(svc_icon[i], true);

        svc_tag[i] = make_label(svc_cell[i], 0, SVC_CELL_TAG_Y, SVC_CELL_W,
                                COLOR_TEXT);
        /* noto_32 只有数字，标签是字母，必须用全 ASCII 的 noto_24 */
        lv_obj_set_style_text_font(svc_tag[i], &noto_24, LV_PART_MAIN);
        lv_label_set_text(svc_tag[i], "--");

        svc_ms[i] = make_label(svc_cell[i], 0, SVC_CELL_MS_Y, SVC_CELL_W,
                               COLOR_MUTED);
        lv_obj_set_style_text_font(svc_ms[i], &lv_font_montserrat_14,
                                   LV_PART_MAIN);
        lv_label_set_text(svc_ms[i], "");

        lv_obj_set_hidden(svc_cell[i], true);
    }
}

/* 面板常驻、只切显隐：反复 create/delete 会在 32KB 池里抖出碎片 */
static void apply_panel(void)
{
    for (int i = 0; i < PET_UI_PANEL_COUNT; i++) {
        lv_obj_set_hidden(panel[i], i != s_panel);
        lv_obj_set_style_bg_color(panel_dot[i],
                                  lv_color_hex(i == s_panel ? COLOR_TEXT
                                                            : COLOR_HANDLE),
                                  LV_PART_MAIN);
    }
}

static char s_bar_text[PET_UI_LABEL_MAX];

static void marquee_x_cb(void *obj, int32_t v)
{
    lv_obj_set_x((lv_obj_t *)obj, v);
}

/* 顶栏标签跑马灯：把文字拼成两段完全相同的副本，滚过一段的距离就能无缝接回开头。
   文字短于显示区也照滚——长时间静止的亮字才是烧屏的来源。 */
static void marquee_restart(void)
{
    const lv_font_t *font =
        lv_obj_get_style_text_font(bar_label, LV_PART_MAIN);
    char spaces[BAR_MARQUEE_GAP_SPACES + 1];
    char buf[PET_UI_LABEL_MAX * 2 + BAR_MARQUEE_GAP_SPACES + 1];
    lv_point_t one;
    lv_point_t both;
    int32_t travel;
    lv_anim_t a;

    lv_anim_delete(bar_label, marquee_x_cb);
    lv_obj_set_x(bar_label, 0);
    if (!s_bar_text[0]) {
        lv_label_set_text(bar_label, "");
        return;
    }

    memset(spaces, ' ', BAR_MARQUEE_GAP_SPACES);
    spaces[BAR_MARQUEE_GAP_SPACES] = '\0';
    snprintf(buf, sizeof(buf), "%s%s%s", s_bar_text, spaces, s_bar_text);
    lv_label_set_text(bar_label, buf);

    /* 滚动一个周期 = 一份文字 + 间隔。间隔单独量会得到 0（纯空格串的宽度按 0 计），
       所以量整串再减掉一份文字 */
    lv_text_get_size(&one, s_bar_text, font, 0, 0, LV_COORD_MAX,
                     LV_TEXT_FLAG_NONE);
    lv_text_get_size(&both, buf, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    travel = both.x - one.x;
    if (travel <= 0) {
        return;
    }

    lv_anim_init(&a);
    lv_anim_set_var(&a, bar_label);
    lv_anim_set_exec_cb(&a, marquee_x_cb);
    lv_anim_set_values(&a, 0, -travel);
    lv_anim_set_duration(&a, (uint32_t)((int64_t)travel * 1000 /
                                        BAR_MARQUEE_SPEED_PX_S));
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&a, lv_anim_path_linear);
    lv_anim_start(&a);
}

void pet_ui_init(void)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_scrollable(scr, false);

    /* 全部内容挂在 root 下，像素位移只需要移动 root */
    root = make_plain(scr, 0, 0, PET_UI_SCREEN_W, PET_UI_SCREEN_H);

    state_bar = make_plain(root, STATE_DOT_X, STATE_DOT_Y, STATE_DOT_SIZE,
                           STATE_DOT_SIZE);
    lv_obj_set_style_radius(state_bar, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(state_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(state_bar, lv_color_hex(COLOR_SECONDARY),
                              LV_PART_MAIN);

    /* 标签在裁剪容器里横向滚动：文字再长也不会压到时间或桌宠底板 */
    bar_clip = make_plain(root, BAR_LABEL_X, BAR_TEXT_Y, BAR_LABEL_W,
                          noto_24.line_height);
    bar_label = lv_label_create(bar_clip);
    lv_obj_set_pos(bar_label, 0, 0);
    lv_obj_set_width(bar_label, LV_SIZE_CONTENT);
    lv_obj_set_height(bar_label, noto_24.line_height);
    lv_obj_set_style_text_align(bar_label, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_text_color(bar_label, lv_color_hex(COLOR_TEXT),
                                LV_PART_MAIN);
    lv_label_set_long_mode(bar_label, LV_LABEL_LONG_MODE_CLIP);
    snprintf(s_bar_text, sizeof(s_bar_text), "%s", "--");
    marquee_restart();

    /* 时间只有数字，用内置字体即可，不占主机下发的字形缓存 */
    time_label = make_label(root, TIME_LABEL_X, BAR_TEXT_Y, TIME_LABEL_W,
                            COLOR_TEXT);
    lv_obj_set_style_text_align(time_label, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_text_font(time_label, &noto_24, LV_PART_MAIN);
    lv_obj_set_height(time_label, noto_24.line_height);
    lv_obj_set_hidden(time_label, true);

    for (int i = 0; i < PET_UI_PANEL_COUNT; i++) {
        panel_dot[i] = make_plain(root, PANEL_DOT_X0 + i * PANEL_DOT_STEP,
                                  STATE_DOT_Y, PANEL_DOT_SIZE, PANEL_DOT_SIZE);
        lv_obj_set_style_radius(panel_dot[i], LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(panel_dot[i], LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(panel_dot[i], lv_color_hex(COLOR_HANDLE),
                                  LV_PART_MAIN);
    }

    /* 电池组：图形图标不占主机字库，百分比用内置小字号 */
    batt_body = make_plain(root, BATT_X, BATT_Y, BATT_W, BATT_H);
    lv_obj_set_style_radius(batt_body, 2, LV_PART_MAIN);
    lv_obj_set_style_border_width(batt_body, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(batt_body, lv_color_hex(COLOR_TEXT),
                                  LV_PART_MAIN);
    lv_obj_set_style_border_opa(batt_body, LV_OPA_COVER, LV_PART_MAIN);

    batt_fill = make_plain(batt_body, 0, 0, 0, BATT_H - 2);
    lv_obj_set_style_bg_opa(batt_fill, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(batt_fill, lv_color_hex(COLOR_MUTED),
                              LV_PART_MAIN);

    batt_cap = make_plain(root, BATT_X + BATT_W, BATT_Y + (BATT_H - 6) / 2,
                          2, 6);
    lv_obj_set_style_bg_opa(batt_cap, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(batt_cap, lv_color_hex(COLOR_TEXT), LV_PART_MAIN);

    batt_text = lv_label_create(root);
    lv_obj_set_pos(batt_text, BATT_TEXT_X, BAR_TEXT_Y + 4);
    lv_obj_set_width(batt_text, BATT_TEXT_W);
    lv_obj_set_style_text_align(batt_text, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_text_font(batt_text, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_color(batt_text, lv_color_hex(COLOR_MUTED),
                                LV_PART_MAIN);
    lv_label_set_text(batt_text, "--");

    for (int i = 0; i < PET_UI_PANEL_COUNT; i++) {
        panel[i] = make_plain(root, 0, 0, PET_UI_SCREEN_W, PET_UI_SCREEN_H);
    }
    build_panel_pet(panel[0]);
    build_panel_sys(panel[1]);
    build_panel_svc(panel[2]);

    /* 手势条最后建，保证盖在三个面板之上；按住下拉开菜单 */
    pull_strip = make_plain(root, 0, 0, PET_UI_SCREEN_W, PET_UI_BAR_H);
    lv_obj_set_clickable(pull_strip, true);
    lv_obj_add_event_cb(pull_strip, pull_event_cb, LV_EVENT_ALL, NULL);

    s_panel = 0;
    apply_panel();
}

void pet_ui_set_offset(int dx, int dy)
{
    lv_obj_set_pos(root, dx, dy);
    /* 位移后旧位置已经不属于任何对象，必须整屏重绘，否则会留下残影 */
    lv_obj_invalidate(lv_screen_active());
}

void pet_ui_set_drift(int dx, int dy)
{
    /* 底板与顶栏不动：桌宠在底板内滑动，四张状态卡在底板下方的留白里滑动 */
    lv_obj_set_pos(pet_box, PET_UI_PET_X + dx, PET_UI_PET_Y + dy);
    lv_obj_set_pos(grid_box, PET_UI_GRID_X + dx, PET_UI_GRID_Y + dy);
}

void pet_ui_set_font(const lv_font_t *font)
{
    if (!font) {
        return;
    }
    s_font = font;
    lv_obj_set_style_text_font(bar_label, font, LV_PART_MAIN);
    /* 标签只显示一行，裁剪容器与标签都钉成一行高，滚动时不会压到桌宠底板 */
    lv_obj_set_height(bar_label, font->line_height);
    lv_obj_set_height(bar_clip, font->line_height);
    marquee_restart();
    for (int i = 0; i < COL_COUNT; i++) {
        lv_obj_set_style_text_font(col_title[i], font, LV_PART_MAIN);
        place_baseline(col_title[i], GRID_TITLE_BASELINE);
    }
}

void pet_ui_invalidate_text(void)
{
    /* 字形到货后字宽会变，跑马灯的滚动距离要跟着重算 */
    marquee_restart();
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
        n += pet_font_utf8_decode(kDisconnected, out + n, max - n);
    }
    for (int i = 0; i < (int)MENU_STR_COUNT && n < max; i++) {
        n += pet_font_utf8_decode(kMenuStrings[i], out + n, max - n);
    }
    return n;
}

void pet_ui_set_status(const pet_status_t *st)
{
    char buf[32];
    char text[PET_UI_LABEL_MAX];
    lv_color_t state_color;

    s_host_connected = st->connected;
    if (st->connected) {
        state_color = action_color(st->action);
        snprintf(text, sizeof(text), "%s", st->label);
        lv_obj_set_style_text_color(bar_label, lv_color_hex(COLOR_TEXT),
                                    LV_PART_MAIN);
    } else {
        state_color = lv_color_hex(COLOR_SECONDARY);
        snprintf(text, sizeof(text), "%s", kDisconnected);
        lv_obj_set_style_text_color(bar_label, lv_color_hex(COLOR_SECONDARY),
                                    LV_PART_MAIN);
    }
    /* 只有文字变了才重算滚动距离：状态帧可能每秒都来，每次都重置的话标签会一直跳回起点 */
    if (strcmp(text, s_bar_text) != 0) {
        snprintf(s_bar_text, sizeof(s_bar_text), "%s", text);
        marquee_restart();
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

void pet_ui_set_battery(uint8_t pct, bool charging)
{
    char buf[8];
    lv_color_t c;

    if (pct == 0xFF) {
        lv_label_set_text(batt_text, "--");
        lv_obj_set_style_text_color(batt_text, lv_color_hex(COLOR_MUTED),
                                    LV_PART_MAIN);
        lv_obj_set_width(batt_fill, 0);
        return;
    }
    if (charging) {
        c = lv_color_hex(COLOR_BATT_CHG);
    } else if (pct <= 20) {
        c = lv_color_hex(COLOR_ERROR);
    } else if (pct <= 40) {
        c = lv_color_hex(COLOR_WAITING);
    } else {
        c = lv_color_hex(COLOR_RUNNING);
    }
    snprintf(buf, sizeof(buf), "%u%%", pct);
    lv_label_set_text(batt_text, buf);
    lv_obj_set_style_text_color(batt_text, c, LV_PART_MAIN);
    lv_obj_set_style_bg_color(batt_fill, c, LV_PART_MAIN);
    lv_obj_set_width(batt_fill, (uint32_t)pct * BATT_FILL_W / 100);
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

void pet_ui_set_click_cb(void (*cb)(void))
{
    s_click_cb = cb;
}

void pet_ui_set_skin_select_cb(void (*cb)(const char *skin_id))
{
    s_skin_cb = cb;
}

void pet_ui_set_current_pet(const char *pet)
{
    snprintf(s_current_pet, sizeof(s_current_pet), "%s", pet ? pet : "");
    /* 任何一次图集提交都算这次请求有了结果：主机推的是别的皮肤也算，
       否则标记会一直挂着，设置页永远停在"推送中"。
       图集没了（提交失败或上传被放弃）时不能报 OK */
    if (s_pending_skin[0]) {
        s_pending_skin[0] = '\0';
        if (status_label) {
            lv_label_set_text(status_label,
                              s_current_pet[0] ? kSwitched : kSkinMissing);
        }
    }
    for (size_t i = 0; i < SKIN_COUNT; i++) {
        refresh_skin_btn(i);
    }
}

void pet_ui_skin_failed(const char *pet)
{
    /* 迟到的应答不该清掉后来发起的请求 */
    if (!s_pending_skin[0] || (pet && pet[0] && strcmp(s_pending_skin, pet) != 0)) {
        return;
    }
    s_pending_skin[0] = '\0';
    if (status_label) {
        lv_label_set_text(status_label, kSkinMissing);
    }
}

void pet_ui_set_menu_cb(void (*cb)(int act))
{
    s_menu_cb = cb;
}

void pet_ui_set_panel_cb(void (*cb)(int idx))
{
    s_panel_cb = cb;
}

int pet_ui_panel(void)
{
    return s_panel;
}

void pet_ui_set_panel(int idx)
{
    int n = PET_UI_PANEL_COUNT;

    idx = ((idx % n) + n) % n;
    if (idx == s_panel) {
        return;
    }
    s_panel = idx;
    apply_panel();
    if (s_panel_cb) {
        s_panel_cb(s_panel);
    }
}

static void set_sys_row(int i, bool have, uint8_t pct, const char *sub)
{
    char buf[16];

    /* 大号数字用 noto_48，它只有数字字形，百分号会显示成方框；
       百分比由环形进度表达，数字后面不加 % */
    if (!have) {
        lv_label_set_text(sys_value[i], "--");
        lv_obj_set_style_text_color(sys_value[i], lv_color_hex(COLOR_MUTED),
                                    LV_PART_MAIN);
        lv_arc_set_value(sys_arc[i], 0);
        lv_obj_set_style_arc_color(sys_arc[i], lv_color_hex(COLOR_SECONDARY),
                                   LV_PART_INDICATOR);
        lv_label_set_text(sys_sub[i], kNoData);
        return;
    }

    snprintf(buf, sizeof(buf), "%u", pct);
    lv_label_set_text(sys_value[i], buf);
    lv_obj_set_style_text_color(sys_value[i], lv_color_hex(COLOR_TEXT),
                                LV_PART_MAIN);
    lv_arc_set_value(sys_arc[i], pct);
    lv_obj_set_style_arc_color(sys_arc[i], pct_color(pct), LV_PART_INDICATOR);
    lv_label_set_text(sys_sub[i], sub);
}

/* 主机只给显存用量，百分比自己算；总量为 0 时按无数据处理 */
static uint8_t vram_pct(const pet_sys_t *sys)
{
    uint32_t pct;

    if (sys->vram_total_mb == 0) {
        return 0;
    }
    pct = (uint32_t)(((uint64_t)sys->vram_used_mb * 100) / sys->vram_total_mb);
    return pct > 100 ? 100 : (uint8_t)pct;
}

void pet_ui_set_sys(const pet_sys_t *sys)
{
    char sub[48];

    if (!sys) {
        for (int i = 0; i < SYS_ROWS; i++) {
            set_sys_row(i, false, 0, NULL);
        }
        return;
    }

    snprintf(sub, sizeof(sub), "%u cores", sys->cores);
    set_sys_row(0, true, sys->cpu_pct, sub);

    snprintf(sub, sizeof(sub), "%lu / %lu MB", (unsigned long)sys->mem_used_mb,
             (unsigned long)sys->mem_total_mb);
    set_sys_row(1, true, sys->mem_pct, sub);

    if (!sys->gpu_ok) {
        set_sys_row(2, false, 0, NULL);
        set_sys_row(3, false, 0, NULL);
        return;
    }

    snprintf(sub, sizeof(sub), "%d C  %u W", (int)sys->gpu_temp_c,
             (unsigned)sys->gpu_power_w);
    set_sys_row(2, true, sys->gpu_pct, sub);

    snprintf(sub, sizeof(sub), "%lu / %lu MB", (unsigned long)sys->vram_used_mb,
             (unsigned long)sys->vram_total_mb);
    set_sys_row(3, sys->vram_total_mb > 0, vram_pct(sys), sub);
}

void pet_ui_set_svc(const pet_svc_t *svc)
{
    char buf[24];

    if (!svc) {
        lv_label_set_text(svc_sum_text, "--/--");
        lv_obj_set_style_bg_color(svc_sum_dot, lv_color_hex(COLOR_SECONDARY),
                                  LV_PART_MAIN);
        for (int i = 0; i < PET_UI_SVC_MAX; i++) {
            lv_obj_set_hidden(svc_cell[i], true);
        }
        return;
    }

    snprintf(buf, sizeof(buf), "%u/%u", svc->up, svc->total);
    lv_label_set_text(svc_sum_text, buf);
    lv_obj_set_style_bg_color(svc_sum_dot,
                              lv_color_hex(svc->total > 0 && svc->up == svc->total
                                               ? COLOR_RUNNING
                                               : COLOR_ERROR),
                              LV_PART_MAIN);

    for (int i = 0; i < PET_UI_SVC_MAX; i++) {
        const pet_svc_item_t *it;
        const lv_image_dsc_t *icon;
        uint32_t color;

        if (i >= svc->count) {
            lv_obj_set_hidden(svc_cell[i], true);
            continue;
        }
        it = &svc->items[i];
        lv_obj_set_hidden(svc_cell[i], false);

        color = it->state == PET_SVC_UP
                    ? COLOR_RUNNING
                    : (it->state == PET_SVC_DISABLED ? COLOR_SECONDARY
                                                     : COLOR_ERROR);

        icon = pet_icon_get(it->icon);
        if (icon) {
            lv_image_set_src(svc_icon[i], icon);
            lv_obj_set_style_image_recolor(svc_icon[i], lv_color_hex(color),
                                           LV_PART_MAIN);
            lv_obj_set_hidden(svc_icon[i], false);
        } else {
            lv_obj_set_hidden(svc_icon[i], true);
        }

        lv_label_set_text(svc_tag[i], it->tag[0] ? it->tag : "--");

        if (it->state == PET_SVC_UP) {
            snprintf(buf, sizeof(buf), "%u ms", (unsigned)it->latency_ms);
        } else if (it->state == PET_SVC_DISABLED) {
            snprintf(buf, sizeof(buf), "OFF");
        } else {
            snprintf(buf, sizeof(buf), "DOWN");
        }
        lv_label_set_text(svc_ms[i], buf);
        lv_obj_set_style_text_color(svc_ms[i], lv_color_hex(color),
                                    LV_PART_MAIN);
    }
}

void pet_ui_set_rotate_state(bool on)
{
    s_rotate_on = on;
    if (!rotate_tile) {
        return;
    }
    /* 开关态靠底色表达：开=与其余功能磁贴同色，关=灰底 */
    lv_obj_set_style_bg_color(rotate_tile,
                              lv_color_hex(on ? 0x1E3A2F : COLOR_BTN),
                              LV_PART_MAIN);
}

void pet_ui_redraw_all(void)
{
    lv_obj_invalidate(lv_screen_active());
}

static void toast_hide_timer_cb(lv_timer_t *t)
{
    lv_timer_delete(t);
    if (toast_lbl) {
        lv_obj_delete(toast_lbl);
        toast_lbl = NULL;
    }
}

void pet_ui_toast(const char *text)
{
    lv_obj_t *bg;

    if (toast_lbl) {
        lv_obj_delete(toast_lbl);
        toast_lbl = NULL;
    }
    bg = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(bg);
    lv_obj_set_size(bg, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(bg, lv_color_hex(COLOR_PANEL), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bg, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(bg, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_pad_all(bg, 14, LV_PART_MAIN);
    lv_obj_align(bg, LV_ALIGN_BOTTOM_MID, 0, -40);

    lv_obj_t *lbl = lv_label_create(bg);
    lv_label_set_text(lbl, text);
    lv_obj_set_style_text_color(lbl, lv_color_hex(COLOR_TEXT), LV_PART_MAIN);
    apply_font(lbl);
    toast_lbl = bg;
    lv_timer_create(toast_hide_timer_cb, 1600, NULL);
}

static void off_wake_click_cb(lv_event_t *e)
{
    (void)e;
    if (s_menu_cb) {
        s_menu_cb(PET_UI_ACT_WAKE);
    }
}

void pet_ui_set_screen_off(bool on)
{
    if (on) {
        if (!off_layer) {
            off_layer = lv_obj_create(lv_screen_active());
            lv_obj_remove_style_all(off_layer);
            lv_obj_set_size(off_layer, PET_UI_SCREEN_W, PET_UI_SCREEN_H);
            lv_obj_set_pos(off_layer, 0, 0);
            lv_obj_set_style_bg_color(off_layer, lv_color_black(),
                                      LV_PART_MAIN);
            lv_obj_set_style_bg_opa(off_layer, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_add_flag(off_layer, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(off_layer, off_wake_click_cb, LV_EVENT_CLICKED,
                                NULL);
        }
        lv_obj_clear_flag(off_layer, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(off_layer);
    } else if (off_layer) {
        lv_obj_add_flag(off_layer, LV_OBJ_FLAG_HIDDEN);
    }
}

int pet_ui_skin_count(void)
{
    return (int)SKIN_COUNT;
}

const char *pet_ui_skin_at(int idx)
{
    if (idx < 0 || idx >= (int)SKIN_COUNT) {
        return "";
    }
    return kSkins[idx];
}

const char *pet_ui_current_pet(void)
{
    return s_current_pet;
}
