#include "pet_ui.h"

#include <stdio.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include <esp_log.h>
#else
#define ESP_LOGI(tag, fmt, ...) ((void)(tag))
#endif

#include "pet_font.h"
#include "pet_font_noto.h"
#include "pet_icon.h"
#include "pet_ui_icons.h"

static const char *TAG = "pet_ui";

#define COL_COUNT 4
#define BAR_TEXT_Y 12
/* 计数卡片里的标题与数字按基线定位（相对卡片顶），换字号时数字才不会上下飘 */
#define GRID_TITLE_BASELINE 29
#define GRID_VALUE_BASELINE 68
#define CARD_PAD 10

/* 四个布局：桌宠区与四张状态卡整体换位置（上下对调 + 左右对调），每分钟轮换一次。
   内容区是 y 48..479；左右布局按桌宠 3 : 卡片 1 分栏，桌宠保持 1.375×，卡片竖排变窄 */
static const pet_ui_layout_t kLayouts[PET_UI_LAYOUT_COUNT] = {
    /* 0：桌宠在上、卡片横排在下 */
    { 8, 62, 464, 320, 108, 79, 264, 286, 352, 22, 394, 436, 75, 100, 75, 12, false },
    /* 1：卡片横排在上、桌宠在下 */
    { 8, 149, 464, 320, 108, 166, 264, 286, 352, 22, 62, 436, 75, 100, 75, 12, false },
    /* 2：桌宠在左、卡片竖排在右 */
    { 8, 60, 340, 420, 46, 127, 264, 286, 352, 360, 65, 112, 410, 112, 95, 10, true },
    /* 3：卡片竖排在左、桌宠在右 */
    { 132, 60, 340, 420, 170, 127, 264, 286, 352, 8, 65, 112, 410, 112, 95, 10, true },
};

/* 顶栏整条跑马灯：状态点 + 标签 + 时间 + 面板指示点 + 电池作为一个整体横向循环滚动，
   顶栏里不留任何静止的亮像素。条带里放两份同样的内容，相差一个周期，滚过一个周期就无缝接回开头 */
#define BAR_COPIES 2
#define BAR_GAP 24          /* 组内相邻元素的间距 */
#define BAR_TAIL_GAP 60     /* 一份内容结束到下一份开始之间的空白 */
#define BAR_MIN_PERIOD 520  /* 周期必须大于屏宽，否则同一个元素会同时出现两份 */
#define BAR_SCROLL_SPEED_PX_S 36

/* 顶栏：状态点 + 标签 …… 时间 + 面板指示点 + 电池（标签之后的元素跟着标签宽度往后排） */
#define STATE_DOT_X 20
#define STATE_DOT_Y 20
#define STATE_DOT_SIZE 8
#define BAR_LABEL_X 34
#define TIME_LABEL_W 74

/* 面板指示点：当前面板高亮，其余灰 */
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

/* 面板 2（服务状态）：汇总行 + 3×3 图标格 + 底部模型档案行 */
#define SVC_SUM_Y 58
#define SVC_SUM_DOT_X 16
#define SVC_SUM_TEXT_X 36
#define SVC_CELL_X0 10
#define SVC_CELL_Y0 100
#define SVC_CELL_W 146
#define SVC_CELL_H 104
#define SVC_CELL_GAP 8
#define SVC_CELL_DOT_SIZE 10
#define SVC_CELL_ICON_Y 8
#define SVC_CELL_TAG_Y 50
#define SVC_CELL_MS_Y 82
/* 模型档案行：九宫格底边落在 y=428，屏幕还剩 52px */
#define SVC_MODEL_X 10
#define SVC_MODEL_Y 436
#define SVC_MODEL_W 460

#define CARD_COLOR 0x1C1C1E
#define CARD_RADIUS 20

/* 底板色与 tools/make_atlas.py 的合成底色绑定：帧是按这个底色合成的，改这里要同步改转码工具 */
#define STAGE_COLOR 0x101010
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
static lv_obj_t *bar_view;  /* 裁剪容器：整条顶栏 */
static lv_obj_t *bar_strip; /* 滚动的条带，里面放 BAR_COPIES 份同样的内容 */
static lv_obj_t *state_bar[BAR_COPIES];
static lv_obj_t *bar_label[BAR_COPIES];
static lv_obj_t *time_label[BAR_COPIES];
static lv_obj_t *panel_dot[BAR_COPIES][PET_UI_PANEL_COUNT];
static int32_t s_bar_period;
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
static lv_obj_t *svc_model_lbl;

/* 面板 3：时钟与番茄钟 */
static lv_obj_t *pomo_badge;
static lv_obj_t *pomo_rounds;
static lv_obj_t *pomo_arc;
static lv_obj_t *pomo_big_lbl;
static lv_obj_t *pomo_sub_lbl;
static lv_obj_t *pomo_btn_toggle;
static lv_obj_t *pomo_btn_toggle_lbl;
static lv_obj_t *pomo_btn_mode_lbl;
static char s_clock_hhmm[8];
static pet_pomo_t s_pomo_state;

static lv_obj_t *batt_body[BAR_COPIES];
static lv_obj_t *batt_fill[BAR_COPIES];
static lv_obj_t *batt_cap[BAR_COPIES];
static lv_obj_t *batt_text[BAR_COPIES];

/* 顶栏右侧电池组：图形图标（不占字库）+ Montserrat_14 数字 */
#define BATT_Y (BAR_TEXT_Y + 4)
#define BATT_W 22
#define BATT_H 12
#define BATT_FILL_W 20 /* body 边框内的净宽 */
#define BATT_TEXT_W 38
#define COLOR_BATT_CHG 0x3B82F6
static lv_obj_t *stage;
static lv_obj_t *pet_box;
static lv_obj_t *pet_img;
static lv_obj_t *pet_tap;
static lv_obj_t *grid_box;
static lv_obj_t *card[COL_COUNT];
static lv_obj_t *col_title[COL_COUNT];
static lv_obj_t *col_value[COL_COUNT];
static int s_layout;
static int s_card_content_w; /* 当前布局下卡片内容的可用宽度，计数降字号用 */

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

/* 设备固定界面文案走内置 Flash 字体（noto_ui_16 / noto_ui_24），0 SRAM，
 * 不占用主机按需下发的 32 个动态汉字缓存名额。 */
static const char *const kMenuSettings = "设置";
static const char *const kSkinsTitle = "皮肤";
static const char *const kBack = "返回";
static const char *const kNoHost = "未连接";
static const char *const kPushing = "推送中";
static const char *const kSwitched = "已切换";
static const char *const kSkinMissing = "无此皮肤";
static const char *const kTileBright = "亮度";
static const char *const kTileOff = "息屏";
static const char *const kTileCycle = "循环";
static const char *const kTileSkin = "换肤";
static const char *const kTileRotate = "旋转";
static const char *const kTileMute = "声音";
static const char *const kTilePomo = "番茄";
static const char *const kTileImu = "手势";

/* 下拉面板九宫格磁贴：上方 32x32 抗锯齿图标 + 下方 2 字中文 */
static const char *const kTiles[9] = {
    kMenuSettings, kTileBright, kTileOff,
    kTileCycle,    kTileSkin,   kTileRotate,
    kTileMute,     kTilePomo,   kTileImu,
};
static const lv_image_dsc_t *const kTileIcons[9] = {
    &ui_icon_settings, &ui_icon_bright, &ui_icon_off,
    &ui_icon_cycle,    &ui_icon_skin,   &ui_icon_rotate,
    &ui_icon_sound,    &ui_icon_pomo,   &ui_icon_imu,
};
/* 磁贴序号 → 动作码；PET_UI_ACT_WAKE / PANEL_NEXT 不占磁贴，
   所以不能直接用序号当动作码 */
static const int kTileActs[9] = {
    PET_UI_ACT_SETTINGS, PET_UI_ACT_BRIGHT,    PET_UI_ACT_SCREEN_OFF,
    PET_UI_ACT_CYCLE,    PET_UI_ACT_SKIN_NEXT, PET_UI_ACT_ROTATE,
    PET_UI_ACT_MUTE,     PET_UI_ACT_POMO,      PET_UI_ACT_IMU_TOGGLE,
};
#define TILE_ACT_COUNT 9

/* 仅保留空数组：菜单已全部改用内置 Flash 字体 noto_ui_16/24，不再占用主机字形缓存 */
#define MENU_STR_COUNT 0

#define COLOR_PANEL 0x14141C
#define COLOR_BTN 0x22222E
#define COLOR_HANDLE 0x3A3A46

/* 安卓通知栏风格：面板高度、九宫格圆形磁贴 */
#define SHADE_H 400
#define COLOR_TILE_IDLE 0x1A1A23 /* 占位磁贴预混实色，避免拖动时半透明混合 */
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
static lv_obj_t *notify_card;
static lv_timer_t *notify_timer;

/* 打字气泡：常驻一个隐藏对象，逐键只改文本并重置定时器（每秒最多 30 次，不能反复创建删除） */
#define KEY_CAP_HIDE_MS 600
static lv_obj_t *key_cap;
static lv_obj_t *key_tail;
static lv_obj_t *key_lbl;
static lv_timer_t *key_timer;
static lv_obj_t *off_layer;
static lv_obj_t *rotate_tile;
static lv_obj_t *mute_tile;
static lv_obj_t *imu_tile;
static lv_obj_t *cycle_tile;
static bool s_rotate_on = true;
static bool s_muted;
static uint8_t s_sound_vol = 70;
static bool s_imu_on = true;
static bool s_cycle_on;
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
    if (s_shade_px > 0 && lv_obj_has_flag(shade, LV_OBJ_FLAG_HIDDEN)) {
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
        int32_t next;
        lv_indev_get_point(indev, &p);
        next = s_drag_px0 + (p.y - s_drag_y0);
        if (next < 0) {
            next = 0;
        } else if (next > SHADE_H) {
            next = SHADE_H;
        }
        if (next != s_shade_px) {
            s_shade_px = next;
            shade_apply();
        }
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
    /* 其余动作交给 main；除唤醒和开关类磁贴外都先收起面板 */
    if (act != PET_UI_ACT_WAKE && act != PET_UI_ACT_ROTATE &&
        act != PET_UI_ACT_MUTE && act != PET_UI_ACT_IMU_TOGGLE &&
        act != PET_UI_ACT_CYCLE) {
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
            lv_obj_set_style_pad_all(tile, 0, LV_PART_MAIN);

            lv_obj_t *ic = lv_image_create(tile);
            lv_image_set_src(ic, kTileIcons[i]);
            lv_obj_set_size(ic, 32, 32);
            lv_obj_align(ic, LV_ALIGN_TOP_MID, 0, 14);
            lv_obj_set_style_image_recolor(ic, lv_color_hex(COLOR_RUNNING),
                                           LV_PART_MAIN);
            lv_obj_set_style_image_recolor_opa(ic, LV_OPA_COVER, LV_PART_MAIN);

            lbl = lv_label_create(tile);
            lv_label_set_text(lbl, kTiles[i]);
            lv_obj_set_style_text_font(lbl, &noto_ui_16, LV_PART_MAIN);
            lv_obj_set_style_text_color(lbl, lv_color_hex(COLOR_RUNNING),
                                        LV_PART_MAIN);
            lv_obj_align(lbl, LV_ALIGN_BOTTOM_MID, 0, -14);

            lv_obj_add_event_cb(tile, shade_tile_click_cb, LV_EVENT_CLICKED,
                                (void *)(uintptr_t)kTileActs[i]);
            if (kTileActs[i] == PET_UI_ACT_ROTATE) {
                rotate_tile = tile;
            } else if (kTileActs[i] == PET_UI_ACT_MUTE) {
                mute_tile = tile;
            } else if (kTileActs[i] == PET_UI_ACT_IMU_TOGGLE) {
                imu_tile = tile;
            } else if (kTileActs[i] == PET_UI_ACT_CYCLE) {
                cycle_tile = tile;
            }
        } else {
            lv_obj_set_style_bg_color(tile, lv_color_hex(COLOR_TILE_IDLE),
                                      LV_PART_MAIN);
            lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, LV_PART_MAIN);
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
    pet_ui_set_sound_state(s_muted, s_sound_vol);
    pet_ui_set_imu_state(s_imu_on);
    pet_ui_set_cycle_state(s_cycle_on);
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
    lbl = button_label(btn, kBack, COLOR_TEXT);
    lv_obj_set_style_text_font(lbl, &noto_ui_24, LV_PART_MAIN);
    lv_obj_add_event_cb(btn, settings_close_cb, LV_EVENT_CLICKED, NULL);

    lbl = make_label(settings_layer, 120, 18, 240, COLOR_TEXT);
    lv_label_set_text(lbl, kSkinsTitle);
    lv_obj_set_style_text_font(lbl, &noto_ui_24, LV_PART_MAIN);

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
    lv_obj_set_style_text_font(status_label, &noto_ui_24, LV_PART_MAIN);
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
        int32_t next;
        lv_indev_get_point(indev, &p);
        /* 面板跟手：露出高度 = 下拉位移 */
        next = p.y - s_press_y;
        if (next < 0) {
            next = 0;
        } else if (next > SHADE_H) {
            next = SHADE_H;
        }
        if (next != s_shade_px) {
            s_shade_px = next;
            shade_apply();
        }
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

static lv_obj_t *make_card(lv_obj_t *parent)
{
    lv_obj_t *obj = make_plain(parent, 0, 0, 10, 10);

    lv_obj_set_style_radius(obj, CARD_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_bg_color(obj, lv_color_hex(CARD_COLOR), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
    return obj;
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

/* 卡片里的标题与数字按基线摆位；卡片变高时内容整体下移，保持在卡片里居中 */
static void place_card_text(int i)
{
    const pet_ui_layout_t *L = &kLayouts[s_layout];
    int y = L->cards_vertical ? i * (L->card_h + L->card_gap) : 0;
    int shift = (L->card_h - 75) / 2;

    place_baseline(col_title[i], y + GRID_TITLE_BASELINE + shift);
    place_baseline(col_value[i], y + GRID_VALUE_BASELINE + shift);
}

/* 把当前布局的几何套到所有对象上：底板、桌宠显示区与点击层、四张卡片及其文字 */
static void apply_layout(void)
{
    const pet_ui_layout_t *L = &kLayouts[s_layout];

    lv_obj_set_pos(stage, L->stage_x, L->stage_y);
    lv_obj_set_size(stage, L->stage_w, L->stage_h);

    lv_obj_set_pos(pet_box, L->pet_x, L->pet_y);
    lv_obj_set_size(pet_box, L->pet_w, L->pet_h);
    lv_image_set_scale(pet_img, L->pet_scale);
    lv_obj_set_size(pet_tap, L->pet_w, L->pet_h);

    lv_obj_set_pos(grid_box, L->grid_x, L->grid_y);
    lv_obj_set_size(grid_box, L->grid_w, L->grid_h);

    for (int i = 0; i < COL_COUNT; i++) {
        int x = L->cards_vertical ? 0 : i * (L->card_w + L->card_gap);
        int y = L->cards_vertical ? i * (L->card_h + L->card_gap) : 0;

        lv_obj_set_pos(card[i], x, y);
        lv_obj_set_size(card[i], L->card_w, L->card_h);
        lv_obj_set_x(col_title[i], x + CARD_PAD);
        lv_obj_set_width(col_title[i], L->card_w - CARD_PAD * 2);
        lv_obj_set_x(col_value[i], x + CARD_PAD);
        lv_obj_set_width(col_value[i], L->card_w - CARD_PAD * 2);
        place_card_text(i);
    }

    s_card_content_w = L->card_w - CARD_PAD * 2;
    /* 布局整体换位置：旧位置的像素必须整屏重绘，否则会留下残影 */
    lv_obj_invalidate(lv_screen_active());
}

static void build_panel_pet(lv_obj_t *parent)
{
    /* 桌宠底板：让顶栏 / 桌宠 / 计数三个区域边界清楚 */
    stage = make_plain(parent, 0, 0, 10, 10);
    lv_obj_set_style_radius(stage, STAGE_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_bg_color(stage, lv_color_hex(STAGE_COLOR), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(stage, LV_OPA_COVER, LV_PART_MAIN);

    /* 桌宠与点击层挂在同一个容器里：布局轮换时一起换位置，命中区自动跟随 */
    pet_box = make_plain(parent, 0, 0, 10, 10);

    pet_img = lv_image_create(pet_box);
    lv_obj_set_clickable(pet_img, false);
    lv_obj_set_pos(pet_img, 0, 0);
    /* 不要手动放大对象尺寸：LVGL 会把源图在对象内居中，导致缩放后整体偏移。
       保持对象为源帧尺寸，由 scale 决定屏上显示尺寸。 */
    lv_image_set_pivot(pet_img, 0, 0);
    lv_image_set_antialias(pet_img, false);
    lv_obj_set_hidden(pet_img, true);

    /* 缩放后的显示区比图像对象大，按显示区铺点击层，否则桌宠右侧和下侧点不到 */
    pet_tap = make_plain(pet_box, 0, 0, 10, 10);
    lv_obj_set_clickable(pet_tap, true);
    lv_obj_add_event_cb(pet_tap, pet_tap_event_cb, LV_EVENT_CLICKED, NULL);

    frame_dsc.header.cf = LV_COLOR_FORMAT_RGB565_SWAPPED;
    frame_dsc.header.w = PET_UI_FRAME_W;
    frame_dsc.header.h = PET_UI_FRAME_H;
    frame_dsc.data_size = (uint32_t)PET_UI_FRAME_W * PET_UI_FRAME_H * 2;
    frame_dsc.data = NULL;

    /* 四张状态卡整体挂在一个容器里，布局轮换时一起换位置 */
    grid_box = make_plain(parent, 0, 0, 10, 10);

    for (int i = 0; i < COL_COUNT; i++) {
        card[i] = make_card(grid_box);

        col_title[i] = make_label(grid_box, 0, 0, 10, 0);
        lv_obj_set_style_text_align(col_title[i], LV_TEXT_ALIGN_LEFT,
                                    LV_PART_MAIN);
        lv_obj_set_style_text_color(col_title[i], col_color(i), LV_PART_MAIN);
        lv_label_set_text(col_title[i], kTitles[i]);

        col_value[i] = make_label(grid_box, 0, 0, 10, COLOR_TEXT);
        lv_obj_set_style_text_align(col_value[i], LV_TEXT_ALIGN_LEFT,
                                    LV_PART_MAIN);
        lv_obj_set_style_text_font(col_value[i], &noto_48, LV_PART_MAIN);
        lv_label_set_text(col_value[i], "0");
    }

    apply_layout();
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

    /* 模型档案行：全 ASCII，与九宫格同宽左对齐，超长截断不换行 */
    svc_model_lbl = make_label(parent, SVC_MODEL_X, SVC_MODEL_Y, SVC_MODEL_W,
                               COLOR_MUTED);
    lv_obj_set_style_text_align(svc_model_lbl, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_text_font(svc_model_lbl, &noto_24, LV_PART_MAIN);
    lv_label_set_long_mode(svc_model_lbl, LV_LABEL_LONG_CLIP);
    lv_label_set_text(svc_model_lbl, "--");
}

static void pomo_btn_cb(lv_event_t *e)
{
    int act = (int)(intptr_t)lv_event_get_user_data(e);

    if (s_menu_cb) {
        s_menu_cb(act);
    }
}

static void refresh_pomo_view(void)
{
    char buf[24];
    uint32_t accent;
    int pct = 0;

    if (!pomo_arc) {
        return;
    }

    if (s_pomo_state.pomo_break) {
        accent = COLOR_RUNNING;
    } else if (s_pomo_state.pomo_running) {
        accent = COLOR_ERROR;
    } else {
        accent = COLOR_BATT_CHG;
    }

    if (s_pomo_state.pomo_running) {
        lv_label_set_text(pomo_badge, s_pomo_state.pomo_break ? "休息中" : "专注中");
    } else if (s_pomo_state.offline) {
        lv_label_set_text(pomo_badge, "离线时钟");
    } else {
        lv_label_set_text(pomo_badge, s_pomo_state.pomo_break ? "休息" : "番茄钟");
    }
    lv_obj_set_style_text_color(pomo_badge, lv_color_hex(accent), LV_PART_MAIN);

    snprintf(buf, sizeof(buf), "#%u", (unsigned)s_pomo_state.rounds_done);
    lv_label_set_text(pomo_rounds, buf);

    if (s_pomo_state.total_sec > 0) {
        pct = (int)(((uint32_t)s_pomo_state.remain_sec * 100) / s_pomo_state.total_sec);
        if (pct > 100) {
            pct = 100;
        }
    }
    lv_arc_set_value(pomo_arc, pct);
    lv_obj_set_style_arc_color(pomo_arc, lv_color_hex(accent), LV_PART_INDICATOR);

    /* 离线未启动番茄钟且有有效 RTC 时间时，大号居中显示当前时钟；否则显示倒计时 */
    if (!s_pomo_state.pomo_running && s_pomo_state.offline && s_clock_hhmm[0]) {
        lv_label_set_text(pomo_big_lbl, s_clock_hhmm);
        snprintf(buf, sizeof(buf), "番茄 %02u:%02u",
                 (unsigned)(s_pomo_state.remain_sec / 60),
                 (unsigned)(s_pomo_state.remain_sec % 60));
        lv_label_set_text(pomo_sub_lbl, buf);
    } else {
        snprintf(buf, sizeof(buf), "%02u:%02u",
                 (unsigned)(s_pomo_state.remain_sec / 60),
                 (unsigned)(s_pomo_state.remain_sec % 60));
        lv_label_set_text(pomo_big_lbl, buf);
        if (s_clock_hhmm[0]) {
            snprintf(buf, sizeof(buf), "时钟 %s", s_clock_hhmm);
            lv_label_set_text(pomo_sub_lbl, buf);
        } else {
            lv_label_set_text(pomo_sub_lbl,
                              s_pomo_state.pomo_running ? "计时中" : "准备就绪");
        }
    }

    lv_label_set_text(pomo_btn_toggle_lbl,
                      s_pomo_state.pomo_running ? "暂停" : "开始");
    lv_obj_set_style_bg_color(pomo_btn_toggle,
                              lv_color_hex(s_pomo_state.pomo_running ? 0x3A2E14 : 0x1E3A2F),
                              LV_PART_MAIN);
    lv_obj_set_style_text_color(pomo_btn_toggle_lbl,
                                lv_color_hex(s_pomo_state.pomo_running ? COLOR_WAITING
                                                                       : COLOR_RUNNING),
                                LV_PART_MAIN);
    lv_label_set_text(pomo_btn_mode_lbl,
                      s_pomo_state.pomo_break ? "专注" : "休息");
}

static void build_panel_pomo(lv_obj_t *parent)
{
    lv_obj_t *btn;
    lv_obj_t *lbl;

    pomo_badge = make_label(parent, 24, 62, 220, COLOR_BATT_CHG);
    lv_obj_set_style_text_align(pomo_badge, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_text_font(pomo_badge, &noto_ui_24, LV_PART_MAIN);
    lv_label_set_text(pomo_badge, "番茄钟");

    pomo_rounds = make_label(parent, 340, 62, 116, COLOR_SECONDARY);
    lv_obj_set_style_text_align(pomo_rounds, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_text_font(pomo_rounds, &noto_ui_24, LV_PART_MAIN);
    lv_label_set_text(pomo_rounds, "#0");

    pomo_arc = lv_arc_create(parent);
    lv_obj_set_size(pomo_arc, 246, 246);
    lv_obj_set_pos(pomo_arc, (PET_UI_SCREEN_W - 246) / 2, 102);
    lv_arc_set_range(pomo_arc, 0, 100);
    lv_arc_set_bg_angles(pomo_arc, 0, 360);
    lv_arc_set_rotation(pomo_arc, 270);
    lv_arc_set_value(pomo_arc, 100);
    lv_obj_remove_style(pomo_arc, NULL, LV_PART_KNOB);
    lv_obj_set_clickable(pomo_arc, false);
    lv_obj_set_style_arc_width(pomo_arc, 14, LV_PART_MAIN);
    lv_obj_set_style_arc_width(pomo_arc, 14, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(pomo_arc, lv_color_hex(COLOR_TRACK), LV_PART_MAIN);
    lv_obj_set_style_arc_color(pomo_arc, lv_color_hex(COLOR_BATT_CHG), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(pomo_arc, true, LV_PART_INDICATOR);

    /* 大号时间含冒号，必须用带冒号的 montserrat_48（noto_48 仅含数字） */
    pomo_big_lbl = make_label(parent, 90, 186, 300, COLOR_TEXT);
    lv_obj_set_style_text_font(pomo_big_lbl, &lv_font_montserrat_48, LV_PART_MAIN);
    lv_label_set_text(pomo_big_lbl, "25:00");

    pomo_sub_lbl = make_label(parent, 120, 250, 240, COLOR_SECONDARY);
    lv_obj_set_style_text_font(pomo_sub_lbl, &noto_ui_24, LV_PART_MAIN);
    lv_label_set_text(pomo_sub_lbl, "准备就绪");

    /* 底部三枚触控按钮：开始/暂停、重置、休息/专注 */
    static const int kBtnX[3] = {24, 174, 324};
    static const int kBtnActs[3] = {
        PET_UI_ACT_POMO_TOGGLE, PET_UI_ACT_POMO_RESET, PET_UI_ACT_POMO_MODE
    };
    static const char *const kBtnText[3] = {"开始", "重置", "休息"};

    for (int i = 0; i < 3; i++) {
        btn = make_button(parent, 132, 60);
        lv_obj_set_pos(btn, kBtnX[i], 382);
        lv_obj_set_style_radius(btn, 18, LV_PART_MAIN);
        lv_obj_add_event_cb(btn, pomo_btn_cb, LV_EVENT_CLICKED,
                            (void *)(uintptr_t)kBtnActs[i]);
        lbl = lv_label_create(btn);
        lv_label_set_text(lbl, kBtnText[i]);
        lv_obj_set_style_text_font(lbl, &noto_ui_24, LV_PART_MAIN);
        lv_obj_set_style_text_color(lbl, lv_color_hex(COLOR_TEXT), LV_PART_MAIN);
        lv_obj_center(lbl);
        if (i == 0) {
            pomo_btn_toggle = btn;
            pomo_btn_toggle_lbl = lbl;
        } else if (i == 2) {
            pomo_btn_mode_lbl = lbl;
        }
    }

    s_pomo_state.remain_sec = 25 * 60;
    s_pomo_state.total_sec = 25 * 60;
    refresh_pomo_view();
}

/* 面板常驻、只切显隐：反复 create/delete 会在 32KB 池里抖出碎片 */
static void apply_panel(void)
{
    for (int i = 0; i < PET_UI_PANEL_COUNT; i++) {
        lv_obj_set_hidden(panel[i], i != s_panel);
        for (int c = 0; c < BAR_COPIES; c++) {
            lv_obj_set_style_bg_color(panel_dot[c][i],
                                      lv_color_hex(i == s_panel ? COLOR_TEXT
                                                                : COLOR_HANDLE),
                                      LV_PART_MAIN);
        }
    }
}

static char s_bar_text[PET_UI_LABEL_MAX];

static void bar_x_cb(void *obj, int32_t v)
{
    lv_obj_set_x((lv_obj_t *)obj, v);
}

/* 按标签宽度重排两份内容的位置：标签之后的元素跟着往后排，两份内容相差一个周期 */
static void bar_relayout(void)
{
    const lv_font_t *font =
        lv_obj_get_style_text_font(bar_label[0], LV_PART_MAIN);
    lv_point_t label_size;
    int x_time;
    int x_dots;
    int x_batt;
    int32_t period;

    lv_text_get_size(&label_size, s_bar_text, font, 0, 0, LV_COORD_MAX,
                     LV_TEXT_FLAG_NONE);
    x_time = BAR_LABEL_X + label_size.x + BAR_GAP;
    x_dots = x_time + TIME_LABEL_W + BAR_GAP;
    x_batt = x_dots + PANEL_DOT_STEP * PET_UI_PANEL_COUNT + BAR_GAP;
    period = x_batt + BATT_W + 2 + BATT_TEXT_W + BAR_TAIL_GAP;
    if (period < BAR_MIN_PERIOD) {
        period = BAR_MIN_PERIOD;
    }

    for (int c = 0; c < BAR_COPIES; c++) {
        int off = c * (int)period;

        lv_obj_set_pos(state_bar[c], STATE_DOT_X + off, STATE_DOT_Y);
        lv_obj_set_pos(bar_label[c], BAR_LABEL_X + off, BAR_TEXT_Y);
        lv_obj_set_pos(time_label[c], x_time + off, BAR_TEXT_Y);
        for (int i = 0; i < PET_UI_PANEL_COUNT; i++) {
            lv_obj_set_pos(panel_dot[c][i], x_dots + i * PANEL_DOT_STEP + off,
                           STATE_DOT_Y);
        }
        lv_obj_set_pos(batt_body[c], x_batt + off, BATT_Y);
        lv_obj_set_pos(batt_cap[c], x_batt + BATT_W + off,
                       BATT_Y + (BATT_H - 6) / 2);
        lv_obj_set_pos(batt_text[c], x_batt + BATT_W + 2 + off, BAR_TEXT_Y + 4);
    }

    lv_obj_set_width(bar_strip, period * BAR_COPIES);
    s_bar_period = period;
}

/* 顶栏整条跑马灯：条带从 x=0 匀速滚到 -周期，滚满一个周期就无缝接回开头。
   只有标签文字或字体变了才重启（周期变了），时间、电池、面板点变化都不打断滚动 */
static void bar_restart(void)
{
    lv_anim_t a;

    lv_anim_delete(bar_strip, bar_x_cb);
    lv_obj_set_x(bar_strip, 0);
    bar_relayout();
    if (s_bar_period <= 0) {
        return;
    }

    lv_anim_init(&a);
    lv_anim_set_var(&a, bar_strip);
    lv_anim_set_exec_cb(&a, bar_x_cb);
    lv_anim_set_values(&a, 0, -s_bar_period);
    lv_anim_set_duration(&a, (uint32_t)((int64_t)s_bar_period * 1000 /
                                        BAR_SCROLL_SPEED_PX_S));
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&a, lv_anim_path_linear);
    lv_anim_start(&a);
}

/* 建一份顶栏内容（状态点 + 标签 + 时间 + 面板指示点 + 电池），位置先随便放，
   由 bar_relayout 按标签宽度统一排 */
static void build_bar_copy(int c)
{
    state_bar[c] = make_plain(bar_strip, 0, 0, STATE_DOT_SIZE, STATE_DOT_SIZE);
    lv_obj_set_style_radius(state_bar[c], LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(state_bar[c], LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(state_bar[c], lv_color_hex(COLOR_SECONDARY),
                              LV_PART_MAIN);

    bar_label[c] = lv_label_create(bar_strip);
    lv_obj_set_width(bar_label[c], LV_SIZE_CONTENT);
    lv_obj_set_height(bar_label[c], noto_24.line_height);
    lv_obj_set_style_text_align(bar_label[c], LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_text_color(bar_label[c], lv_color_hex(COLOR_TEXT),
                                LV_PART_MAIN);
    lv_label_set_long_mode(bar_label[c], LV_LABEL_LONG_MODE_CLIP);
    lv_label_set_text(bar_label[c], s_bar_text);

    /* 时间只有数字，用内置字体即可，不占主机下发的字形缓存 */
    time_label[c] = make_label(bar_strip, 0, 0, TIME_LABEL_W, COLOR_TEXT);
    lv_obj_set_style_text_align(time_label[c], LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_text_font(time_label[c], &noto_24, LV_PART_MAIN);
    lv_obj_set_height(time_label[c], noto_24.line_height);
    lv_obj_set_hidden(time_label[c], true);

    for (int i = 0; i < PET_UI_PANEL_COUNT; i++) {
        panel_dot[c][i] = make_plain(bar_strip, 0, 0, PANEL_DOT_SIZE,
                                     PANEL_DOT_SIZE);
        lv_obj_set_style_radius(panel_dot[c][i], LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(panel_dot[c][i], LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(panel_dot[c][i], lv_color_hex(COLOR_HANDLE),
                                  LV_PART_MAIN);
    }

    /* 电池组：图形图标不占主机字库，百分比用内置小字号 */
    batt_body[c] = make_plain(bar_strip, 0, 0, BATT_W, BATT_H);
    lv_obj_set_style_radius(batt_body[c], 2, LV_PART_MAIN);
    lv_obj_set_style_border_width(batt_body[c], 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(batt_body[c], lv_color_hex(COLOR_TEXT),
                                  LV_PART_MAIN);
    lv_obj_set_style_border_opa(batt_body[c], LV_OPA_COVER, LV_PART_MAIN);

    batt_fill[c] = make_plain(batt_body[c], 0, 0, 0, BATT_H - 2);
    lv_obj_set_style_bg_opa(batt_fill[c], LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(batt_fill[c], lv_color_hex(COLOR_MUTED),
                              LV_PART_MAIN);

    batt_cap[c] = make_plain(bar_strip, 0, 0, 2, 6);
    lv_obj_set_style_bg_opa(batt_cap[c], LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(batt_cap[c], lv_color_hex(COLOR_TEXT),
                              LV_PART_MAIN);

    batt_text[c] = lv_label_create(bar_strip);
    lv_obj_set_width(batt_text[c], BATT_TEXT_W);
    lv_obj_set_style_text_align(batt_text[c], LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_text_font(batt_text[c], &lv_font_montserrat_14,
                               LV_PART_MAIN);
    lv_obj_set_style_text_color(batt_text[c], lv_color_hex(COLOR_MUTED),
                                LV_PART_MAIN);
    lv_label_set_text(batt_text[c], "--");
}

void pet_ui_init(void)
{
    ESP_LOGI(TAG, "BOOTSTEP pet_ui_init enter");
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_scrollable(scr, false);

    /* 全部内容挂在 root 下，像素位移只需要移动 root */
    root = make_plain(scr, 0, 0, PET_UI_SCREEN_W, PET_UI_SCREEN_H);
    ESP_LOGI(TAG, "BOOTSTEP root ok");

    /* 顶栏整条放进裁剪容器里滚动：内容再长也只在这 48px 里出现，不会压到桌宠底板 */
    bar_view = make_plain(root, 0, 0, PET_UI_SCREEN_W, PET_UI_BAR_H);
    bar_strip = make_plain(bar_view, 0, 0, PET_UI_SCREEN_W, PET_UI_BAR_H);
    snprintf(s_bar_text, sizeof(s_bar_text), "%s", "--");
    for (int c = 0; c < BAR_COPIES; c++) {
        build_bar_copy(c);
    }
    bar_restart();
    ESP_LOGI(TAG, "BOOTSTEP bar ok");

    for (int i = 0; i < PET_UI_PANEL_COUNT; i++) {
        panel[i] = make_plain(root, 0, 0, PET_UI_SCREEN_W, PET_UI_SCREEN_H);
    }
    build_panel_pet(panel[0]);
    ESP_LOGI(TAG, "BOOTSTEP panel_pet ok");
    build_panel_sys(panel[1]);
    ESP_LOGI(TAG, "BOOTSTEP panel_sys ok");
    build_panel_svc(panel[2]);
    ESP_LOGI(TAG, "BOOTSTEP panel_svc ok");
    build_panel_pomo(panel[3]);
    ESP_LOGI(TAG, "BOOTSTEP panel_pomo ok");

    /* 手势条最后建，保证盖在三个面板之上；按住下拉开菜单 */
    pull_strip = make_plain(root, 0, 0, PET_UI_SCREEN_W, PET_UI_BAR_H);
    lv_obj_set_clickable(pull_strip, true);
    lv_obj_add_event_cb(pull_strip, pull_event_cb, LV_EVENT_ALL, NULL);
    ESP_LOGI(TAG, "BOOTSTEP pull_strip ok");

    s_panel = 0;
    apply_panel();
    ESP_LOGI(TAG, "BOOTSTEP pet_ui_init leave");
}

void pet_ui_set_offset(int dx, int dy)
{
    lv_obj_set_pos(root, dx, dy);
    /* 位移后旧位置已经不属于任何对象，必须整屏重绘，否则会留下残影 */
    lv_obj_invalidate(lv_screen_active());
}

void pet_ui_set_layout(int idx)
{
    s_layout = ((idx % PET_UI_LAYOUT_COUNT) + PET_UI_LAYOUT_COUNT) %
               PET_UI_LAYOUT_COUNT;
    apply_layout();
}

const pet_ui_layout_t *pet_ui_layout(void)
{
    return &kLayouts[s_layout];
}

void pet_ui_set_font(const lv_font_t *font)
{
    if (!font) {
        return;
    }
    s_font = font;
    for (int c = 0; c < BAR_COPIES; c++) {
        lv_obj_set_style_text_font(bar_label[c], font, LV_PART_MAIN);
        /* 标签只显示一行，钉成一行高，滚动时不会压到桌宠底板 */
        lv_obj_set_height(bar_label[c], font->line_height);
    }
    bar_restart();
    for (int i = 0; i < COL_COUNT; i++) {
        lv_obj_set_style_text_font(col_title[i], font, LV_PART_MAIN);
    }
    apply_layout(); /* 换字体后基线要重算 */
}

void pet_ui_invalidate_text(void)
{
    /* 字形到货后字宽会变，条带的周期要跟着重算 */
    bar_restart();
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
    } else {
        state_color = lv_color_hex(COLOR_SECONDARY);
        snprintf(text, sizeof(text), "%s", kDisconnected);
    }
    /* 只有文字变了才重排重启：状态帧可能每秒都来，每次都重置的话顶栏会一直跳回起点 */
    if (strcmp(text, s_bar_text) != 0) {
        snprintf(s_bar_text, sizeof(s_bar_text), "%s", text);
        for (int c = 0; c < BAR_COPIES; c++) {
            lv_label_set_text(bar_label[c], s_bar_text);
        }
        bar_restart();
    }

    for (int c = 0; c < BAR_COPIES; c++) {
        lv_obj_set_style_text_color(bar_label[c],
                                    lv_color_hex(st->connected ? COLOR_TEXT
                                                               : COLOR_SECONDARY),
                                    LV_PART_MAIN);
        lv_obj_set_style_bg_color(state_bar[c], state_color, LV_PART_MAIN);
    }

    for (int i = 0; i < COL_COUNT; i++) {
        snprintf(buf, sizeof(buf), "%u", st->counts[i]);
        lv_obj_set_style_text_font(col_value[i],
                                   value_font(buf, s_card_content_w),
                                   LV_PART_MAIN);
        lv_label_set_text(col_value[i], buf);
        place_card_text(i); /* 计数变了字号，基线要跟着重算 */
    }
}

void pet_ui_set_time(const char *hhmm)
{
    bool show = hhmm && hhmm[0];

    snprintf(s_clock_hhmm, sizeof(s_clock_hhmm), "%s", show ? hhmm : "");
    /* 时间宽度固定，只改文字，不重排也不打断滚动 */
    for (int c = 0; c < BAR_COPIES; c++) {
        lv_obj_set_hidden(time_label[c], !show);
        if (show) {
            lv_label_set_text(time_label[c], hhmm);
        }
    }
    if (s_panel == 3) {
        refresh_pomo_view();
    }
}

void pet_ui_set_battery(uint8_t pct, bool charging)
{
    char buf[8];
    lv_color_t c;

    if (pct == 0xFF) {
        for (int i = 0; i < BAR_COPIES; i++) {
            lv_label_set_text(batt_text[i], "--");
            lv_obj_set_style_text_color(batt_text[i], lv_color_hex(COLOR_MUTED),
                                        LV_PART_MAIN);
            lv_obj_set_width(batt_fill[i], 0);
        }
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
    for (int i = 0; i < BAR_COPIES; i++) {
        lv_label_set_text(batt_text[i], buf);
        lv_obj_set_style_text_color(batt_text[i], c, LV_PART_MAIN);
        lv_obj_set_style_bg_color(batt_fill[i], c, LV_PART_MAIN);
        lv_obj_set_width(batt_fill[i], (uint32_t)pct * BATT_FILL_W / 100);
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

void pet_ui_set_model(const pet_model_t *model)
{
    char buf[PET_UI_MODEL_PROFILE_MAX + PET_UI_MODEL_NAME_MAX + 8];

    if (!model || (!model->profile[0] && !model->model[0])) {
        lv_label_set_text(svc_model_lbl, "--");
        return;
    }

    snprintf(buf, sizeof(buf), "MODEL %s / %s",
             model->profile[0] ? model->profile : "--",
             model->model[0] ? model->model : "--");
    lv_label_set_text(svc_model_lbl, buf);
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

void pet_ui_set_sound_state(bool muted, uint8_t vol)
{
    s_muted = muted;
    s_sound_vol = vol;
    if (!mute_tile) {
        return;
    }
    lv_color_t fg = lv_color_hex(muted ? COLOR_ERROR : COLOR_RUNNING);
    lv_obj_set_style_bg_color(mute_tile,
                              lv_color_hex(muted ? 0x3A1E1E : 0x1E3A2F),
                              LV_PART_MAIN);
    lv_obj_t *ic = lv_obj_get_child(mute_tile, 0);
    lv_obj_t *lbl = lv_obj_get_child(mute_tile, 1);
    if (ic) {
        lv_image_set_src(ic, muted ? &ui_icon_mute : &ui_icon_sound);
        lv_obj_set_style_image_recolor(ic, fg, LV_PART_MAIN);
    }
    if (lbl) {
        const char *txt = muted ? "静音"
                                : (vol <= 45 ? "音低" : (vol <= 80 ? "音中" : "音高"));
        lv_label_set_text(lbl, txt);
        lv_obj_set_style_text_color(lbl, fg, LV_PART_MAIN);
    }
}

void pet_ui_set_mute_state(bool muted)
{
    pet_ui_set_sound_state(muted, s_sound_vol);
}

void pet_ui_set_imu_state(bool on)
{
    s_imu_on = on;
    if (!imu_tile) {
        return;
    }
    lv_color_t fg = lv_color_hex(on ? COLOR_RUNNING : COLOR_MUTED);
    lv_obj_set_style_bg_color(imu_tile,
                              lv_color_hex(on ? 0x1E3A2F : COLOR_BTN),
                              LV_PART_MAIN);
    lv_obj_t *ic = lv_obj_get_child(imu_tile, 0);
    lv_obj_t *lbl = lv_obj_get_child(imu_tile, 1);
    if (ic) {
        lv_obj_set_style_image_recolor(ic, fg, LV_PART_MAIN);
    }
    if (lbl) {
        lv_obj_set_style_text_color(lbl, fg, LV_PART_MAIN);
    }
}

void pet_ui_set_cycle_state(bool on)
{
    s_cycle_on = on;
    if (!cycle_tile) {
        return;
    }
    lv_color_t fg = lv_color_hex(on ? COLOR_RUNNING : COLOR_MUTED);
    lv_obj_set_style_bg_color(cycle_tile,
                              lv_color_hex(on ? 0x1E3A2F : COLOR_BTN),
                              LV_PART_MAIN);
    lv_obj_t *ic = lv_obj_get_child(cycle_tile, 0);
    lv_obj_t *lbl = lv_obj_get_child(cycle_tile, 1);
    if (ic) {
        lv_obj_set_style_image_recolor(ic, fg, LV_PART_MAIN);
    }
    if (lbl) {
        lv_obj_set_style_text_color(lbl, fg, LV_PART_MAIN);
    }
}

static uint32_t notify_accent(uint8_t level)
{
    switch (level) {
    case PET_NOTIFY_WARN:  return COLOR_WAITING;
    case PET_NOTIFY_ERROR: return COLOR_ERROR;
    case PET_NOTIFY_OK:    return COLOR_RUNNING;
    default:               return COLOR_BATT_CHG;
    }
}

static void notify_timer_cb(lv_timer_t *t)
{
    (void)t;
    pet_ui_dismiss_notify();
}

static void notify_click_cb(lv_event_t *e)
{
    (void)e;
    pet_ui_dismiss_notify();
}

void pet_ui_dismiss_notify(void)
{
    if (notify_timer) {
        lv_timer_delete(notify_timer);
        notify_timer = NULL;
    }
    if (notify_card) {
        lv_obj_delete(notify_card);
        notify_card = NULL;
    }
}

void pet_ui_show_notify(const pet_notify_t *n)
{
    uint32_t accent;
    lv_obj_t *lbl;

    if (!n || (!n->title[0] && !n->body[0])) {
        return;
    }
    pet_ui_dismiss_notify();

    accent = notify_accent(n->level);
    notify_card = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(notify_card);
    lv_obj_set_pos(notify_card, 16, 54);
    lv_obj_set_width(notify_card, PET_UI_SCREEN_W - 32);
    lv_obj_set_height(notify_card, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(notify_card, lv_color_hex(CARD_COLOR), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(notify_card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(notify_card, 16, LV_PART_MAIN);
    lv_obj_set_style_border_width(notify_card, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(notify_card, lv_color_hex(accent), LV_PART_MAIN);
    lv_obj_set_style_border_opa(notify_card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_top(notify_card, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(notify_card, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_left(notify_card, 18, LV_PART_MAIN);
    lv_obj_set_style_pad_right(notify_card, 18, LV_PART_MAIN);
    lv_obj_set_flex_flow(notify_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(notify_card, 4, LV_PART_MAIN);
    lv_obj_add_flag(notify_card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(notify_card, notify_click_cb, LV_EVENT_CLICKED, NULL);

    if (n->title[0]) {
        lbl = lv_label_create(notify_card);
        lv_obj_set_width(lbl, PET_UI_SCREEN_W - 72);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_MODE_DOTS);
        lv_label_set_text(lbl, n->title);
        lv_obj_set_style_text_color(lbl, lv_color_hex(accent), LV_PART_MAIN);
        apply_font(lbl);
    }

    if (n->body[0]) {
        lbl = lv_label_create(notify_card);
        lv_obj_set_width(lbl, PET_UI_SCREEN_W - 72);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_MODE_WRAP);
        lv_label_set_text(lbl, n->body);
        lv_obj_set_style_text_color(lbl, lv_color_hex(COLOR_TEXT), LV_PART_MAIN);
        apply_font(lbl);
    }

    if (n->ttl_s > 0) {
        notify_timer = lv_timer_create(notify_timer_cb,
                                       (uint32_t)n->ttl_s * 1000u, NULL);
    }
}

void pet_ui_set_pomo(const pet_pomo_t *pomo)
{
    if (!pomo) {
        return;
    }
    s_pomo_state = *pomo;
    refresh_pomo_view();
}

void pet_ui_set_shade_open(bool open)
{
    shade_ensure();
    lv_anim_delete(shade, NULL);
    s_shade_px = open ? SHADE_H : 0;
    shade_apply();
    if (!open) {
        lv_obj_add_flag(scrim, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(shade, LV_OBJ_FLAG_HIDDEN);
    }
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
    lv_obj_set_style_text_font(lbl, &noto_ui_24, LV_PART_MAIN);
    toast_lbl = bg;
    lv_timer_create(toast_hide_timer_cb, 1600, NULL);
}

static void key_hide_timer_cb(lv_timer_t *t)
{
    if (key_cap) {
        lv_obj_set_hidden(key_cap, true);
    }
    if (key_tail) {
        lv_obj_set_hidden(key_tail, true);
    }
    lv_timer_pause(t);
}

/* 气泡挂在桌宠容器里：布局轮换时跟着桌宠走，不用再算位置 */
void pet_ui_show_key(const char *text, bool left)
{
    if (!pet_box || !text || !text[0]) {
        return;
    }

    if (!key_cap) {
        /* 尾巴先建：与气泡同级的兄弟，绘制在气泡下面，上半截被气泡盖住，只露出指向桌宠的尖角 */
        key_tail = lv_obj_create(pet_box);
        lv_obj_remove_style_all(key_tail);
        lv_obj_set_clickable(key_tail, false);
        lv_obj_set_size(key_tail, 14, 14);
        lv_obj_set_style_bg_color(key_tail, lv_color_hex(COLOR_TEXT), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(key_tail, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_transform_pivot_x(key_tail, 7, LV_PART_MAIN);
        lv_obj_set_style_transform_pivot_y(key_tail, 7, LV_PART_MAIN);
        lv_obj_set_style_transform_rotation(key_tail, 450, LV_PART_MAIN);

        key_cap = lv_obj_create(pet_box);
        lv_obj_remove_style_all(key_cap);
        lv_obj_set_clickable(key_cap, false);
        lv_obj_set_size(key_cap, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(key_cap, lv_color_hex(COLOR_TEXT), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(key_cap, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_radius(key_cap, 14, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(key_cap, 12, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(key_cap, 6, LV_PART_MAIN);

        key_lbl = lv_label_create(key_cap);
        lv_obj_set_style_text_color(key_lbl, lv_color_hex(STAGE_COLOR), LV_PART_MAIN);
        lv_obj_set_style_text_font(key_lbl, &noto_24, LV_PART_MAIN);
        lv_obj_set_hidden(key_cap, true);
        lv_obj_set_hidden(key_tail, true);
    }

    lv_label_set_text(key_lbl, text);
    /* 气泡跟着这一下拍下的爪子换边；宽度随字符变，尾巴每次重新贴到气泡靠桌宠的那一角 */
    if (left) {
        lv_obj_align(key_cap, LV_ALIGN_TOP_LEFT, 8, 4);
    } else {
        lv_obj_align(key_cap, LV_ALIGN_TOP_RIGHT, -8, 4);
    }
    lv_obj_update_layout(key_cap);
    if (left) {
        lv_obj_align_to(key_tail, key_cap, LV_ALIGN_OUT_BOTTOM_RIGHT, -14, -9);
    } else {
        lv_obj_align_to(key_tail, key_cap, LV_ALIGN_OUT_BOTTOM_LEFT, 14, -9);
    }
    lv_obj_set_hidden(key_cap, false);
    lv_obj_set_hidden(key_tail, false);

    if (key_timer) {
        lv_timer_reset(key_timer);
        lv_timer_resume(key_timer);
    } else {
        key_timer = lv_timer_create(key_hide_timer_cb, KEY_CAP_HIDE_MS, NULL);
    }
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
