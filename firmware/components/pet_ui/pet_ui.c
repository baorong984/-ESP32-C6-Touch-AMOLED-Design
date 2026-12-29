#include "pet_ui.h"

#include <stdio.h>
#include <stdlib.h>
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

#define COL_COUNT 3
#define BAR_TEXT_Y 12
/* 计数卡片里的标题与数字按基线定位（相对卡片顶），换字号时数字才不会上下飘 */
#define GRID_TITLE_BASELINE 29
#define GRID_VALUE_BASELINE 68
#define CARD_PAD 12

/* 四个布局：桌宠区与三张实时状态卡（异常/进行中/待操作）整体换位置，每分钟轮换一次。
   横排 3 卡各宽 137px（间距 12，总宽 435）；竖排 3 卡各高 128px（间距 12，总高 408） */
static const pet_ui_layout_t kLayouts[PET_UI_LAYOUT_COUNT] = {
    /* 0：桌宠在上、卡片横排在下 */
    { 8, 62, 464, 320, 108, 79, 264, 286, 352, 22, 394, 435, 75, 137, 75, 12, false },
    /* 1：卡片横排在上、桌宠在下 */
    { 8, 149, 464, 320, 108, 166, 264, 286, 352, 22, 62, 435, 75, 137, 75, 12, false },
    /* 2：桌宠在左、卡片竖排在右 */
    { 8, 60, 340, 420, 46, 127, 264, 286, 352, 360, 65, 112, 408, 112, 128, 12, true },
    /* 3：卡片竖排在左、桌宠在右 */
    { 132, 60, 340, 420, 170, 127, 264, 286, 352, 8, 65, 112, 408, 112, 128, 12, true },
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

static const char *const kTitles[COL_COUNT] = {"异常", "进行中", "待操作"};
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

/* 面板 3：今日 Agent 统计（替代旧番茄钟） */
static lv_obj_t *daily_badge;
static lv_obj_t *daily_clock;
static lv_obj_t *daily_done_val;
static lv_obj_t *daily_tok_val;
static lv_obj_t *daily_tok_sub;
static lv_obj_t *daily_in_lbl;
static lv_obj_t *daily_out_lbl;
static lv_obj_t *daily_bar_in;
static lv_obj_t *daily_bar_out;
static lv_obj_t *daily_time_val;
static lv_obj_t *daily_cost_val;
static lv_obj_t *daily_track;
static lv_obj_t *daily_card[5];
static lv_obj_t *daily_title[4];

/* 棱镜安全区：当前设为 100% 全屏（480×480，边距 0px），保留参数方便后续微调 */
#define PRISM_SAFE_NUM 100
#define PRISM_SAFE_DEN 100
#define PRISM_SAFE_PAD 0

static bool s_prism_on;

static inline int ps(int v)
{
    return s_prism_on ? (v * PRISM_SAFE_NUM) / PRISM_SAFE_DEN : v;
}

static inline int px(int v)
{
    return s_prism_on ? PRISM_SAFE_PAD + (v * PRISM_SAFE_NUM) / PRISM_SAFE_DEN : v;
}
static char s_clock_hhmm[8];
static pet_daily_t s_daily_state;
static bool s_daily_valid;
static bool s_daily_offline;

/* 面板 4：全息分光棱镜（纯黑防漏光 + RGB 色散光环 + 悬浮桌宠/大时钟 + IMU 视差） */
#define PRISM_CX 240
#define PRISM_CY 236
#define PRISM_STAR_COUNT 4
#define PRISM_SPEC_COUNT 5
#define PRISM_PET_W 168
#define PRISM_PET_H 182
#define PRISM_PET_SCALE 224 /* 224/256 = 0.875x: 192x208 -> 168x182 */
#define COLOR_PRISM_CYAN 0x00F0FF
#define COLOR_PRISM_MAG  0xFF2D78
#define COLOR_PRISM_MINT 0x00FFAA
#define COLOR_PRISM_VIO  0x7B61FF
#define COLOR_PRISM_DIM  0x16556B
#define COLOR_PRISM_RING 0x0D2C38

static lv_obj_t *prism_ring_bg;
static lv_obj_t *prism_arc_r;
static lv_obj_t *prism_arc_c;
static lv_obj_t *prism_arc_b;
static lv_obj_t *prism_arc_g;
static lv_obj_t *prism_star[PRISM_STAR_COUNT];
static lv_obj_t *prism_pet_clip;
static lv_obj_t *prism_pet_img;
static lv_obj_t *prism_top_badge;
static lv_obj_t *prism_time_c;
static lv_obj_t *prism_time_m;
static lv_obj_t *prism_time_w;
static lv_obj_t *prism_spec_box;
static lv_obj_t *prism_spec_bar[PRISM_SPEC_COUNT];
static lv_obj_t *prism_status_lbl;
static lv_obj_t *prism_cnt_lbl[3]; /* 桥接态三态计数：异常 / 进行中 / 待操作 */
static int32_t s_prism_phase;
static int s_prism_bob;
static int s_prism_tilt_x;
static int s_prism_tilt_y;
static bool s_prism_anim_on;
static bool s_has_pet_frame;
static bool s_prism_connected;
static pet_action_t s_prism_action;
static uint16_t s_prism_counts[COL_COUNT];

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
static const char *const kTilePomo = "统计";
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
    &ui_icon_sound,    &ui_icon_daily,  &ui_icon_imu,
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

/* 安卓通知栏风格：面板高度、九宫格圆形磁贴 + 底部棱镜快捷双胶囊 */
#define SHADE_H 456
#define COLOR_TILE_IDLE 0x1A1A23 /* 占位磁贴预混实色，避免拖动时半透明混合 */
#define TILE_D 88 /* 圆形磁贴直径 */
#define TILE_COLS 3
#define TILE_ROWS 3
#define TILE_MX 54 /* (480 - 3*88) / 4 */
#define TILE_MY 18
#define TILE_Y0 42
#define PRISM_PILL_Y 366
#define PRISM_PILL_W 178
#define PRISM_PILL_H 52
#define PRISM_PILL_GAP 16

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
static lv_obj_t *prism_pill;
static bool s_rotate_on = true;
static bool s_muted;
static uint8_t s_sound_vol = 70;
static bool s_imu_on = true;
static bool s_cycle_on;
static int32_t s_press_y;
static bool s_press_tracking;

static void settings_open(void);
static void prism_set_anim(bool run);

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

static void shade_destroy(void)
{
    if (!scrim) {
        return;
    }
    if (shade) {
        lv_anim_delete(shade, NULL);
    }
    lv_obj_delete(scrim);
    scrim = NULL;
    shade = NULL;
    rotate_tile = NULL;
    mute_tile = NULL;
    imu_tile = NULL;
    cycle_tile = NULL;
    prism_pill = NULL;
    s_shade_px = 0;
    s_shade_drag = false;
}

static void prism_ensure(void);
static void prism_destroy(void);
static void refresh_prism_view(void);

static void shade_anim_done(lv_anim_t *a)
{
    (void)a;
    if (s_shade_px == 0) {
        shade_destroy();
        if (s_panel == PET_UI_PANEL_PRISM) {
            prism_ensure();
            refresh_prism_view();
            prism_set_anim(true);
        }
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
        shade_destroy();
        settings_open();
        return;
    }
    /* 其余动作交给 main；除唤醒和开关类磁贴外都先收起面板 */
    if (act != PET_UI_ACT_WAKE && act != PET_UI_ACT_ROTATE &&
        act != PET_UI_ACT_MUTE && act != PET_UI_ACT_IMU_TOGGLE &&
        act != PET_UI_ACT_CYCLE && act != PET_UI_ACT_PRISM) {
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

    /* 底部胶囊：全息棱镜模式开关（默认已固定垂直镜像，无需方向切换） */
    {
        lv_obj_t *pill = lv_button_create(shade);
        lv_obj_set_size(pill, PRISM_PILL_W * 2 + PRISM_PILL_GAP, PRISM_PILL_H);
        lv_obj_set_pos(pill, TILE_MX, PRISM_PILL_Y);
        lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_border_width(pill, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(pill, lv_color_hex(COLOR_PRISM_DIM),
                                      LV_PART_MAIN);
        lv_obj_set_style_shadow_width(pill, 0, LV_PART_MAIN);
        lv_obj_set_style_bg_color(pill, lv_color_hex(COLOR_BTN),
                                  LV_PART_MAIN);
        lv_obj_set_style_pad_all(pill, 0, LV_PART_MAIN);

        lv_obj_t *ic = lv_image_create(pill);
        lv_image_set_src(ic, &ui_icon_prism);
        lv_obj_set_size(ic, 28, 28);
        lv_obj_align(ic, LV_ALIGN_CENTER, -34, 0);
        lv_obj_set_style_image_recolor(ic, lv_color_hex(COLOR_PRISM_CYAN),
                                       LV_PART_MAIN);
        lv_obj_set_style_image_recolor_opa(ic, LV_OPA_COVER, LV_PART_MAIN);

        lbl = lv_label_create(pill);
        lv_label_set_text(lbl, "棱镜");
        lv_obj_set_style_text_font(lbl, &noto_ui_24, LV_PART_MAIN);
        lv_obj_set_style_text_color(lbl, lv_color_hex(COLOR_TEXT),
                                    LV_PART_MAIN);
        lv_obj_align(lbl, LV_ALIGN_CENTER, 20, 0);

        lv_obj_add_event_cb(pill, shade_tile_click_cb, LV_EVENT_CLICKED,
                            (void *)(uintptr_t)PET_UI_ACT_PRISM);
        prism_pill = pill;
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
    pet_ui_set_prism_state(s_prism_on);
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

static bool s_toy_mode;
static void toy_update_time_label(void);

static void pull_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_event_get_indev(e);
    lv_point_t p;

    if (s_toy_mode) {
        return;
    }

    if (code == LV_EVENT_PRESSED && indev) {
        if (s_panel == PET_UI_PANEL_PRISM) {
            prism_destroy();
        }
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
        COLOR_ERROR, COLOR_RUNNING, COLOR_WAITING,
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

    place_baseline(col_title[i], ps(y + GRID_TITLE_BASELINE + shift));
    place_baseline(col_value[i], ps(y + GRID_VALUE_BASELINE + shift));
}

/* 把当前布局的几何套到所有对象上：底板、桌宠显示区与点击层、四张卡片及其文字 */
static void apply_layout(void)
{
    const pet_ui_layout_t *L = &kLayouts[s_layout];

    lv_obj_set_pos(stage, px(L->stage_x), px(L->stage_y));
    lv_obj_set_size(stage, ps(L->stage_w), ps(L->stage_h));

    lv_obj_set_pos(pet_box, px(L->pet_x), px(L->pet_y));
    lv_obj_set_size(pet_box, ps(L->pet_w), ps(L->pet_h));
    lv_image_set_scale(pet_img, ps(L->pet_scale));
    lv_obj_set_size(pet_tap, ps(L->pet_w), ps(L->pet_h));

    lv_obj_set_pos(grid_box, px(L->grid_x), px(L->grid_y));
    lv_obj_set_size(grid_box, ps(L->grid_w), ps(L->grid_h));

    for (int i = 0; i < COL_COUNT; i++) {
        int x = L->cards_vertical ? 0 : i * (L->card_w + L->card_gap);
        int y = L->cards_vertical ? i * (L->card_h + L->card_gap) : 0;

        lv_obj_set_pos(card[i], ps(x), ps(y));
        lv_obj_set_size(card[i], ps(L->card_w), ps(L->card_h));
        lv_obj_set_x(col_title[i], ps(x + CARD_PAD));
        lv_obj_set_width(col_title[i], ps(L->card_w - CARD_PAD * 2));
        lv_obj_set_x(col_value[i], ps(x + CARD_PAD));
        lv_obj_set_width(col_value[i], ps(L->card_w - CARD_PAD * 2));
        place_card_text(i);
    }

    s_card_content_w = ps(L->card_w - CARD_PAD * 2);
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

static void fmt_tokens(char *out, size_t n, uint32_t tok)
{
    if (tok >= 1000000u) {
        snprintf(out, n, "%lu.%luM", (unsigned long)(tok / 1000000u),
                 (unsigned long)((tok % 1000000u) / 100000u));
    } else if (tok >= 10000u) {
        snprintf(out, n, "%lu.%luk", (unsigned long)(tok / 1000u),
                 (unsigned long)((tok % 1000u) / 100u));
    } else if (tok >= 1000u) {
        snprintf(out, n, "%lu.%luk", (unsigned long)(tok / 1000u),
                 (unsigned long)((tok % 1000u) / 100u));
    } else {
        snprintf(out, n, "%lu", (unsigned long)tok);
    }
}

static void refresh_daily_view(void)
{
    char buf[40];
    char b_in[16];
    char b_out[16];

    if (!daily_done_val) {
        return;
    }

    if (s_daily_offline) {
        lv_label_set_text(daily_badge, "离线");
        lv_obj_set_style_text_color(daily_badge, lv_color_hex(COLOR_WAITING),
                                    LV_PART_MAIN);
    } else {
        lv_label_set_text(daily_badge, "今日统计");
        lv_obj_set_style_text_color(daily_badge, lv_color_hex(COLOR_SECONDARY),
                                    LV_PART_MAIN);
    }

    lv_label_set_text(daily_clock, s_clock_hhmm[0] ? s_clock_hhmm : "--:--");

    if (!s_daily_valid) {
        lv_label_set_text(daily_done_val, "--");
        lv_label_set_text(daily_tok_val, "--");
        lv_label_set_text(daily_tok_sub, "IN --  OUT --");
        lv_label_set_text(daily_in_lbl, "IN --");
        lv_label_set_text(daily_out_lbl, "OUT --");
        lv_obj_set_width(daily_bar_in, 0);
        lv_obj_set_width(daily_bar_out, 0);
        lv_label_set_text(daily_time_val, "--");
        lv_label_set_text(daily_cost_val, "--");
        return;
    }

    snprintf(buf, sizeof(buf), "%u", (unsigned)s_daily_state.done);
    lv_label_set_text(daily_done_val, buf);

    uint32_t total = s_daily_state.tokens_in + s_daily_state.tokens_out;
    fmt_tokens(buf, sizeof(buf), total);
    lv_label_set_text(daily_tok_val, buf);

    fmt_tokens(b_in, sizeof(b_in), s_daily_state.tokens_in);
    fmt_tokens(b_out, sizeof(b_out), s_daily_state.tokens_out);
    snprintf(buf, sizeof(buf), "IN %s  OUT %s", b_in, b_out);
    lv_label_set_text(daily_tok_sub, buf);

    int in_pct = total > 0 ? (int)((uint64_t)s_daily_state.tokens_in * 100u / total) : 0;
    int out_pct = total > 0 ? (100 - in_pct) : 0;
    snprintf(buf, sizeof(buf), "IN %d%%", in_pct);
    lv_label_set_text(daily_in_lbl, buf);
    snprintf(buf, sizeof(buf), "OUT %d%%", out_pct);
    lv_label_set_text(daily_out_lbl, buf);

    const int bar_total_w = ps(432);
    const int bar_gap = 4;
    int in_w = total > 0 ? (bar_total_w * in_pct / 100) : 0;
    int out_w = total > 0 ? (bar_total_w - in_w) : 0;
    if (in_w > bar_gap && out_w > bar_gap) {
        in_w -= bar_gap / 2;
        out_w -= bar_gap / 2;
        lv_obj_set_width(daily_bar_in, in_w);
        lv_obj_set_x(daily_bar_out, in_w + bar_gap);
        lv_obj_set_width(daily_bar_out, out_w);
    } else {
        lv_obj_set_width(daily_bar_in, in_w);
        lv_obj_set_x(daily_bar_out, in_w);
        lv_obj_set_width(daily_bar_out, out_w);
    }

    if (s_daily_state.active_min >= 60) {
        snprintf(buf, sizeof(buf), "%uh %um",
                 (unsigned)(s_daily_state.active_min / 60),
                 (unsigned)(s_daily_state.active_min % 60));
    } else {
        snprintf(buf, sizeof(buf), "%um", (unsigned)s_daily_state.active_min);
    }
    lv_label_set_text(daily_time_val, buf);

    if (s_daily_state.cost_cents >= 0) {
        snprintf(buf, sizeof(buf), "$%ld.%02ld",
                 (long)(s_daily_state.cost_cents / 100),
                 (long)(s_daily_state.cost_cents % 100));
        lv_label_set_text(daily_cost_val, buf);
    } else {
        lv_label_set_text(daily_cost_val, "--");
    }
}

static void build_panel_pomo(lv_obj_t *parent)
{
    lv_obj_t *c;
    lv_obj_t *t;
    lv_obj_t *track;

    /* 顶部汇总行：左侧标题/离线态，右侧 RTC 时钟 */
    daily_badge = make_label(parent, 16, 58, 220, COLOR_SECONDARY);
    lv_obj_set_style_text_align(daily_badge, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_text_font(daily_badge, &noto_ui_24, LV_PART_MAIN);
    lv_label_set_text(daily_badge, "今日统计");

    daily_clock = make_label(parent, 320, 58, 144, COLOR_TEXT);
    lv_obj_set_style_text_align(daily_clock, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_text_font(daily_clock, &noto_24, LV_PART_MAIN);
    lv_label_set_text(daily_clock, "--:--");

    /* 上排左卡：今日完成数（主亮点） */
    c = make_plain(parent, 8, 98, 226, 138);
    daily_card[0] = c;
    lv_obj_set_style_radius(c, CARD_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_bg_color(c, lv_color_hex(CARD_COLOR), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, LV_PART_MAIN);

    t = make_label(c, 16, 14, 194, COLOR_SECONDARY);
    daily_title[0] = t;
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_text_font(t, &noto_ui_16, LV_PART_MAIN);
    lv_label_set_text(t, "完成");

    daily_done_val = make_label(c, 16, 46, 194, COLOR_RUNNING);
    lv_obj_set_style_text_align(daily_done_val, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_text_font(daily_done_val, &noto_48, LV_PART_MAIN);
    lv_label_set_text(daily_done_val, "--");

    t = make_label(c, 16, 106, 194, COLOR_MUTED);
    daily_title[1] = t;
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_text_font(t, &noto_ui_16, LV_PART_MAIN);
    lv_label_set_text(t, "今日已完成");

    /* 上排右卡：今日 Token 总量 */
    c = make_plain(parent, 246, 98, 226, 138);
    daily_card[1] = c;
    lv_obj_set_style_radius(c, CARD_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_bg_color(c, lv_color_hex(CARD_COLOR), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, LV_PART_MAIN);

    t = make_label(c, 16, 14, 194, COLOR_SECONDARY);
    daily_title[2] = t;
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_text_font(t, &noto_ui_16, LV_PART_MAIN);
    lv_label_set_text(t, "Token");

    daily_tok_val = make_label(c, 16, 54, 194, COLOR_PRISM_CYAN);
    lv_obj_set_style_text_align(daily_tok_val, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_text_font(daily_tok_val, &lv_font_montserrat_32, LV_PART_MAIN);
    lv_label_set_text(daily_tok_val, "--");

    daily_tok_sub = make_label(c, 16, 106, 194, COLOR_MUTED);
    lv_obj_set_style_text_align(daily_tok_sub, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_text_font(daily_tok_sub, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_label_set_text(daily_tok_sub, "IN --  OUT --");

    /* 中排通栏：输入 / 输出 Token 比例条 */
    c = make_plain(parent, 8, 248, 464, 82);
    daily_card[2] = c;
    lv_obj_set_style_radius(c, CARD_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_bg_color(c, lv_color_hex(CARD_COLOR), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, LV_PART_MAIN);

    daily_in_lbl = make_label(c, 16, 16, 180, COLOR_PRISM_CYAN);
    lv_obj_set_style_text_align(daily_in_lbl, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_text_font(daily_in_lbl, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_label_set_text(daily_in_lbl, "IN --");

    daily_out_lbl = make_label(c, 268, 16, 180, COLOR_PRISM_VIO);
    lv_obj_set_style_text_align(daily_out_lbl, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_text_font(daily_out_lbl, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_label_set_text(daily_out_lbl, "OUT --");

    track = make_plain(c, 16, 46, 432, 16);
    daily_track = track;
    lv_obj_set_style_radius(track, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(track, lv_color_hex(COLOR_TRACK), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(track, LV_OPA_COVER, LV_PART_MAIN);

    daily_bar_in = make_plain(track, 0, 0, 0, 16);
    lv_obj_set_style_radius(daily_bar_in, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(daily_bar_in, lv_color_hex(COLOR_PRISM_CYAN), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(daily_bar_in, LV_OPA_COVER, LV_PART_MAIN);

    daily_bar_out = make_plain(track, 0, 0, 0, 16);
    lv_obj_set_style_radius(daily_bar_out, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(daily_bar_out, lv_color_hex(COLOR_PRISM_VIO), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(daily_bar_out, LV_OPA_COVER, LV_PART_MAIN);

    /* 下排左卡：活跃时长 */
    c = make_plain(parent, 8, 342, 226, 122);
    daily_card[3] = c;
    lv_obj_set_style_radius(c, CARD_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_bg_color(c, lv_color_hex(CARD_COLOR), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, LV_PART_MAIN);

    t = make_label(c, 16, 18, 194, COLOR_SECONDARY);
    daily_title[3] = t;
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_text_font(t, &noto_ui_16, LV_PART_MAIN);
    lv_label_set_text(t, "活跃时长");

    daily_time_val = make_label(c, 16, 56, 194, COLOR_TEXT);
    lv_obj_set_style_text_align(daily_time_val, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_text_font(daily_time_val, &lv_font_montserrat_32, LV_PART_MAIN);
    lv_label_set_text(daily_time_val, "--");

    /* 下排右卡：估算费用 */
    c = make_plain(parent, 246, 342, 226, 122);
    daily_card[4] = c;
    lv_obj_set_style_radius(c, CARD_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_bg_color(c, lv_color_hex(CARD_COLOR), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, LV_PART_MAIN);

    t = make_label(c, 16, 18, 194, COLOR_SECONDARY);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_text_font(t, &noto_ui_16, LV_PART_MAIN);
    lv_label_set_text(t, "估算费用");

    daily_cost_val = make_label(c, 16, 56, 194, COLOR_WAITING);
    lv_obj_set_style_text_align(daily_cost_val, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_text_font(daily_cost_val, &lv_font_montserrat_32, LV_PART_MAIN);
    lv_label_set_text(daily_cost_val, "--");

    s_daily_state.cost_cents = -1;
    refresh_daily_view();
}

/* ---------------- 面板 4：全息分光棱镜 ---------------- */

static const struct {
    int16_t dx;
    int16_t dy;
    uint8_t size;
    int8_t depth; /* 视差权重：10 = 1.0x */
    uint32_t color;
} kPrismStars[PRISM_STAR_COUNT] = {
    { -156,  -84, 6,  7, COLOR_PRISM_CYAN },
    {  158,  -72, 5, -5, COLOR_PRISM_MAG  },
    { -144,  112, 5, -4, COLOR_PRISM_MINT },
    {  148,  106, 6,  8, COLOR_PRISM_VIO  },
};

static const uint32_t kSpecColors[PRISM_SPEC_COUNT] = {
    COLOR_PRISM_CYAN, 0x4C8BFF, COLOR_PRISM_VIO, COLOR_PRISM_MAG, COLOR_PRISM_MINT,
};

static void prism_apply_positions(void)
{
    int tx = s_prism_tilt_x;
    int ty = s_prism_tilt_y;
    int time_y;
    int time_split;

    if (!prism_ring_bg) {
        return;
    }

    lv_obj_set_pos(prism_ring_bg, PRISM_CX - ps(172) - tx / 4,
                   PRISM_CY - ps(172) - ty / 4);
    if (s_prism_on) {
        lv_obj_set_pos(prism_arc_r, PRISM_CX - ps(164) - tx / 3,
                       PRISM_CY - ps(164) - ty / 3);
        lv_obj_set_pos(prism_arc_g, PRISM_CX - ps(164) - tx / 3,
                       PRISM_CY - ps(164) - ty / 3);
        lv_obj_set_pos(prism_arc_b, PRISM_CX - ps(164) - tx / 3,
                       PRISM_CY - ps(164) - ty / 3);
        lv_obj_set_pos(prism_arc_c, PRISM_CX - ps(153) + (tx * 3) / 10,
                       PRISM_CY - ps(153) + (ty * 3) / 10);
    } else {
        lv_obj_set_pos(prism_arc_r, PRISM_CX - ps(164) - tx / 3,
                       PRISM_CY - ps(164) - ty / 3);
        lv_obj_set_pos(prism_arc_c, PRISM_CX - ps(153) + (tx * 3) / 10,
                       PRISM_CY - ps(153) + (ty * 3) / 10);
        lv_obj_set_pos(prism_arc_b, PRISM_CX - ps(153) + (tx * 2) / 10,
                       PRISM_CY - ps(153) + (ty * 2) / 10);
        lv_obj_set_pos(prism_arc_g, PRISM_CX - ps(141) + tx / 2,
                       PRISM_CY - ps(141) + ty / 2);
    }

    for (int i = 0; i < PRISM_STAR_COUNT; i++) {
        int px_s = PRISM_CX + ps(kPrismStars[i].dx) - kPrismStars[i].size / 2 +
                   (tx * kPrismStars[i].depth) / 10;
        int py_s = PRISM_CY + ps(kPrismStars[i].dy) - kPrismStars[i].size / 2 +
                   (ty * kPrismStars[i].depth) / 10;
        lv_obj_set_pos(prism_star[i], px_s, py_s);
    }

    /* 桌宠视窗胶囊：随呼吸上下微浮 */
    lv_obj_set_pos(prism_pet_clip,
                   PRISM_CX - ps(PRISM_PET_W + 6) / 2 + (tx * 6) / 10,
                   px(92) + s_prism_bob + (ty * 6) / 10);

    if (s_has_pet_frame) {
        time_y = px(298);
        time_split = s_prism_on ? 1 : 2;
    } else {
        time_y = px(208);
        time_split = s_prism_on ? 1 : 3;
    }

    /* RGB 分光时钟：棱镜模式下隐藏刻意的青/品红偏移层，只保留单层锐利纯白时钟以减少重影 */
    lv_obj_set_hidden(prism_time_c, s_prism_on);
    lv_obj_set_hidden(prism_time_m, s_prism_on);
    lv_obj_set_pos(prism_time_c, 60 - time_split + tx,
                   time_y - (s_prism_on ? 0 : 1) + ty);
    lv_obj_set_pos(prism_time_m, 60 + time_split + tx,
                   time_y + (s_prism_on ? 0 : 1) + ty);
    lv_obj_set_pos(prism_time_w, 60 + tx, time_y + ty);

    lv_obj_set_pos(prism_top_badge, 120 + (tx * 7) / 10,
                   px(152) + (ty * 7) / 10);
    lv_obj_set_pos(prism_spec_box, PRISM_CX - ps(82) + (tx * 8) / 10,
                   px(268) + (ty * 8) / 10);
    lv_obj_set_pos(prism_status_lbl, 90 + (tx * 8) / 10,
                   px(s_has_pet_frame ? 344 : 292) + (ty * 8) / 10);
    if (prism_cnt_lbl[0]) {
        int cy = px(s_has_pet_frame ? 340 : 292) + (ty * 8) / 10;
        int ox = (tx * 8) / 10;
        lv_obj_set_pos(prism_cnt_lbl[0], 70 + ox, cy);
        lv_obj_set_pos(prism_cnt_lbl[1], 180 + ox, cy);
        lv_obj_set_pos(prism_cnt_lbl[2], 298 + ox, cy);
    }
}

static void prism_anim_cb(void *var, int32_t v)
{
    static uint32_t s_last_ms;
    uint32_t now = lv_tick_get();
    int deg = (int)(v % 360);

    (void)var;
    /* 单核 ESP32-C6：限制 4 个大圆环重绘速率（~4fps），防止 lvgl 独占 CPU0 饿死 main/串口轮询 */
    if (s_last_ms != 0 && lv_tick_elaps(s_last_ms) < 250) {
        return;
    }
    s_last_ms = now;
    s_prism_phase = deg;
    s_prism_bob = 0;

    if (s_prism_on) {
        /* 棱镜模式下仅旋转细内环，外环三段（异常红/进行中绿/待操作黄）固定位置方便余光读状态 */
        lv_arc_set_rotation(prism_arc_c, (uint32_t)((360 - (deg * 3) / 2 % 360) % 360));
    } else {
        lv_arc_set_rotation(prism_arc_r, (uint32_t)deg);
        lv_arc_set_rotation(prism_arc_c, (uint32_t)((360 - (deg * 3) / 2 % 360) % 360));
        lv_arc_set_rotation(prism_arc_b, (uint32_t)((180 + (360 - (deg * 3) / 2 % 360)) % 360));
        lv_arc_set_rotation(prism_arc_g, (uint32_t)((90 + deg / 2) % 360));
    }
}

static void prism_set_anim(bool run)
{
    lv_anim_t a;

    if (!prism_arc_r || run == s_prism_anim_on) {
        return;
    }
    s_prism_anim_on = run;
    if (!run) {
        lv_anim_delete(prism_arc_r, prism_anim_cb);
        return;
    }

    lv_anim_init(&a);
    lv_anim_set_var(&a, prism_arc_r);
    lv_anim_set_exec_cb(&a, prism_anim_cb);
    lv_anim_set_values(&a, s_prism_phase, s_prism_phase + 720);
    lv_anim_set_duration(&a, 18000);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&a, lv_anim_path_linear);
    lv_anim_start(&a);
}

static void refresh_prism_view(void)
{
    uint32_t c_main = COLOR_PRISM_CYAN;
    uint32_t c_alt = COLOR_PRISM_MAG;
    uint32_t c_sub = COLOR_PRISM_MINT;
    uint32_t c_hi = COLOR_PRISM_VIO;
    char status_buf[40];
    const char *clk;

    if (!prism_ring_bg) {
        return;
    }

    /* 状态驱动棱镜光谱色系 */
    if (s_prism_connected) {
        switch (s_prism_action) {
        case PET_ACTION_FAILED:
            c_main = COLOR_ERROR;
            c_alt = COLOR_PRISM_MAG;
            c_sub = 0x4C6FFF;
            c_hi = 0xFF8A80;
            snprintf(status_buf, sizeof(status_buf), "异常 · %u",
                     (unsigned)s_prism_counts[0]);
            break;
        case PET_ACTION_WAITING:
            c_main = COLOR_WAITING;
            c_alt = 0xFF7A00;
            c_sub = COLOR_PRISM_CYAN;
            c_hi = COLOR_PRISM_MAG;
            snprintf(status_buf, sizeof(status_buf), "待操作 · %u",
                     (unsigned)s_prism_counts[2]);
            break;
        case PET_ACTION_RUNNING:
            c_main = COLOR_PRISM_CYAN;
            c_alt = COLOR_PRISM_MINT;
            c_sub = COLOR_PRISM_VIO;
            c_hi = 0x4C8BFF;
            snprintf(status_buf, sizeof(status_buf), "进行中 · %u",
                     (unsigned)s_prism_counts[1]);
            break;
        default:
            snprintf(status_buf, sizeof(status_buf), "已就绪");
            break;
        }
    } else if (s_prism_on) {
        /* 非桥接态（方案A）：暗青低饱和度光环 + 简洁“离线”标记，与桥接态一眼区分 */
        c_main = 0x35505C;
        c_alt = 0x263A44;
        c_sub = 0x1D2D36;
        c_hi = 0x2D4450;
        snprintf(status_buf, sizeof(status_buf), "离线");
    } else {
        status_buf[0] = '\0';
    }

    for (int i = 0; i < PRISM_STAR_COUNT; i++) {
        if (prism_star[i]) {
            lv_obj_set_hidden(prism_star[i], s_prism_on && !s_prism_connected);
        }
    }

    lv_obj_set_style_arc_color(prism_arc_c, lv_color_hex(c_main), LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(prism_arc_r, lv_color_hex(c_alt), LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(prism_arc_g, lv_color_hex(c_sub), LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(prism_arc_b, lv_color_hex(c_hi), LV_PART_INDICATOR);
    lv_obj_set_style_border_color(prism_pet_clip, lv_color_hex(c_main), LV_PART_MAIN);
    lv_obj_set_style_text_color(prism_time_c, lv_color_hex(c_main), LV_PART_MAIN);
    lv_obj_set_style_text_color(prism_time_m, lv_color_hex(c_alt), LV_PART_MAIN);
    lv_obj_set_style_text_color(prism_status_lbl,
                                  lv_color_hex(s_prism_connected ? c_main : 0x5A6B75),
                                  LV_PART_MAIN);
    lv_obj_set_style_text_color(prism_top_badge, lv_color_hex(c_sub), LV_PART_MAIN);

    clk = s_clock_hhmm[0] ? s_clock_hhmm : "--:--";
    lv_label_set_text(prism_time_c, clk);
    lv_label_set_text(prism_time_m, clk);
    lv_label_set_text(prism_time_w, clk);
    lv_label_set_text(prism_status_lbl, status_buf);
    lv_obj_set_hidden(prism_status_lbl, s_prism_connected || status_buf[0] == '\0');
    if (prism_cnt_lbl[0]) {
        /* 选项2（极致极简）：棱镜开时三态已融入外环，不再显示底部文字计数 */
        for (int i = 0; i < 3; i++) {
            lv_obj_set_hidden(prism_cnt_lbl[i], true);
        }
    }

    if (s_prism_on) {
        uint32_t cnt[3] = { s_prism_counts[0], s_prism_counts[1], s_prism_counts[2] };
        lv_obj_t *seg[3] = { prism_arc_r, prism_arc_g, prism_arc_b };
        static const uint32_t kSegCol[3] = { COLOR_ERROR, COLOR_RUNNING, COLOR_WAITING };
        uint32_t total = cnt[0] + cnt[1] + cnt[2];
        int active_n = (cnt[0] > 0) + (cnt[1] > 0) + (cnt[2] > 0);

        if (!s_prism_connected || total == 0) {
            for (int i = 0; i < 3; i++) {
                lv_obj_set_hidden(seg[i], true);
            }
            lv_obj_set_style_arc_color(prism_arc_c,
                                       lv_color_hex(s_prism_connected ? COLOR_PRISM_CYAN : 0x35505C),
                                       LV_PART_INDICATOR);
        } else {
            int gap = active_n > 1 ? 10 : 0;
            int usable = 360 - gap * active_n;
            int cur_deg = 270;
            int used = 0;
            int seen = 0;
            uint32_t inner_col = cnt[0] > 0 ? COLOR_ERROR
                                            : (cnt[1] > 0 ? COLOR_RUNNING : COLOR_WAITING);
            lv_obj_set_style_arc_color(prism_arc_c, lv_color_hex(inner_col),
                                       LV_PART_INDICATOR);
            for (int i = 0; i < 3; i++) {
                if (cnt[i] == 0) {
                    lv_obj_set_hidden(seg[i], true);
                    continue;
                }
                seen++;
                int sweep = (seen == active_n)
                                ? (usable - used)
                                : (int)((usable * cnt[i]) / total);
                if (sweep < 18 && seen < active_n && usable - used > 36) {
                    sweep = 18;
                }
                if (sweep < 6) {
                    sweep = 6;
                }
                used += sweep;
                lv_obj_set_style_arc_color(seg[i], lv_color_hex(kSegCol[i]),
                                           LV_PART_INDICATOR);
                lv_arc_set_rotation(seg[i], (uint32_t)(cur_deg % 360));
                lv_arc_set_angles(seg[i], 0, (uint32_t)sweep);
                lv_obj_set_hidden(seg[i], false);
                cur_deg += sweep + gap;
            }
        }
    } else {
        for (int i = 0; i < 3; i++) {
            lv_obj_t *seg[3] = { prism_arc_r, prism_arc_g, prism_arc_b };
            lv_obj_set_hidden(seg[i], false);
        }
    }

    if (s_has_pet_frame) {
        lv_image_set_src(prism_pet_img, &frame_dsc);
        lv_obj_set_hidden(prism_pet_clip, false);
        lv_obj_set_hidden(prism_pet_img, false);
        lv_obj_set_hidden(prism_top_badge, true);
        lv_obj_set_hidden(prism_spec_box, true);
    } else {
        lv_obj_set_hidden(prism_pet_clip, true);
        lv_obj_set_hidden(prism_pet_img, true);
        lv_obj_set_hidden(prism_top_badge, s_prism_on);
        lv_obj_set_hidden(prism_spec_box, s_prism_on);
    }

    prism_apply_positions();
}

static lv_obj_t *make_prism_arc(lv_obj_t *parent, int size, int width,
                                uint32_t hex, int rot, int sweep)
{
    lv_obj_t *a = lv_arc_create(parent);
    lv_obj_set_size(a, size, size);
    lv_obj_set_pos(a, PRISM_CX - size / 2, PRISM_CY - size / 2);
    lv_obj_clear_flag(a, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_style(a, NULL, LV_PART_KNOB);
    lv_arc_set_range(a, 0, 100);
    lv_arc_set_value(a, 100);
    lv_arc_set_rotation(a, rot);
    lv_arc_set_bg_angles(a, 0, 0);
    lv_arc_set_angles(a, 0, sweep);
    lv_obj_set_style_arc_width(a, 0, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(a, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_width(a, width, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(a, lv_color_hex(hex), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(a, true, LV_PART_INDICATOR);
    return a;
}

static const lv_point_precise_t kCornerPts[4][3] = {
    { {56, 82},  {56, 56},  {82, 56}  },
    { {398, 56}, {424, 56}, {424, 82} },
    { {56, 398}, {56, 424}, {82, 424} },
    { {398, 424},{424, 424},{424, 398}},
};

static const lv_point_precise_t kCornerPtsSafe[4][3] = {
    { {56, 82},  {56, 56},  {82, 56}  },
    { {398, 56}, {424, 56}, {424, 82} },
    { {56, 398}, {56, 424}, {82, 424} },
    { {398, 424},{424, 424},{424, 398}},
};

static void build_panel_prism(lv_obj_t *parent)
{
    /* 四角光学对准框：每角用 1 个 lv_line（共 4 对象），框住棱镜安全投射区 */
    for (int i = 0; i < 4; i++) {
        lv_obj_t *ln = lv_line_create(parent);
        lv_line_set_points(ln, s_prism_on ? kCornerPtsSafe[i] : kCornerPts[i], 3);
        lv_obj_set_style_line_color(ln, lv_color_hex(COLOR_PRISM_DIM), LV_PART_MAIN);
        lv_obj_set_style_line_width(ln, 2, LV_PART_MAIN);
        lv_obj_set_style_line_rounded(ln, true, LV_PART_MAIN);
    }

    /* 外圈暗青基准环 */
    prism_ring_bg = make_plain(parent, PRISM_CX - ps(172), PRISM_CY - ps(172),
                               ps(344), ps(344));
    lv_obj_set_style_radius(prism_ring_bg, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_border_width(prism_ring_bg, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(prism_ring_bg, lv_color_hex(COLOR_PRISM_RING),
                                  LV_PART_MAIN);
    lv_obj_set_style_border_opa(prism_ring_bg, LV_OPA_COVER, LV_PART_MAIN);

    /* 外环三态比例弧（棱镜开时三段同直径 328px，分别对应 异常红 / 进行中绿 / 待操作黄） */
    if (s_prism_on) {
        prism_arc_r = make_prism_arc(parent, ps(328), 6, COLOR_ERROR, 270, 90);
        prism_arc_g = make_prism_arc(parent, ps(328), 6, COLOR_RUNNING, 0, 90);
        prism_arc_b = make_prism_arc(parent, ps(328), 6, COLOR_WAITING, 90, 90);
        prism_arc_c = make_prism_arc(parent, ps(306), 3, COLOR_PRISM_CYAN, 200, 96);
    } else {
        prism_arc_r = make_prism_arc(parent, ps(328), 4, COLOR_PRISM_MAG, 22, 108);
        prism_arc_c = make_prism_arc(parent, ps(306), 6, COLOR_PRISM_CYAN, 200, 152);
        prism_arc_b = make_prism_arc(parent, ps(306), 3, COLOR_PRISM_VIO, 20, 62);
        prism_arc_g = make_prism_arc(parent, ps(282), 3, COLOR_PRISM_MINT, 115, 92);
    }

    /* 悬浮全息粒子 */
    for (int i = 0; i < PRISM_STAR_COUNT; i++) {
        prism_star[i] = make_plain(parent, 0, 0, kPrismStars[i].size,
                                   kPrismStars[i].size);
        lv_obj_set_style_radius(prism_star[i], LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_color(prism_star[i], lv_color_hex(kPrismStars[i].color),
                                  LV_PART_MAIN);
        lv_obj_set_style_bg_opa(prism_star[i], 210, LV_PART_MAIN);
    }

    /* 悬浮桌宠胶囊视窗：棱镜模式下纯黑底无边框（AMOLED 纯黑融底且避免透明层重绘闪烁）；普通模式下保留微边框 */
    prism_pet_clip = make_plain(parent, PRISM_CX - ps(PRISM_PET_W + 6) / 2, px(92),
                                ps(PRISM_PET_W + 6), ps(PRISM_PET_H + 6));
    lv_obj_set_style_radius(prism_pet_clip, 6, LV_PART_MAIN);
    lv_obj_set_style_bg_color(prism_pet_clip,
                              lv_color_hex(s_prism_on ? 0x000000 : STAGE_COLOR),
                              LV_PART_MAIN);
    lv_obj_set_style_bg_opa(prism_pet_clip, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(prism_pet_clip, s_prism_on ? 0 : 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(prism_pet_clip, lv_color_hex(COLOR_PRISM_CYAN),
                                  LV_PART_MAIN);
    lv_obj_set_style_border_opa(prism_pet_clip, 190, LV_PART_MAIN);
    lv_obj_set_clickable(prism_pet_clip, true);
    lv_obj_add_event_cb(prism_pet_clip, pet_tap_event_cb, LV_EVENT_CLICKED, NULL);

    prism_pet_img = lv_image_create(prism_pet_clip);
    lv_obj_set_clickable(prism_pet_img, false);
    lv_obj_set_pos(prism_pet_img, 3, 3);
    lv_image_set_pivot(prism_pet_img, 0, 0);
    lv_image_set_scale(prism_pet_img, ps(PRISM_PET_SCALE));
    lv_image_set_antialias(prism_pet_img, false);
    lv_obj_set_hidden(prism_pet_img, true);

    /* 无桌宠时的顶部徽标 */
    prism_top_badge = make_label(parent, 120, 152, 240, COLOR_PRISM_MINT);
    lv_obj_set_style_text_font(prism_top_badge, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_letter_space(prism_top_badge, 4, LV_PART_MAIN);
    lv_label_set_text(prism_top_badge, "HOLO PRISM");

    /* RGB 三层色散时钟（montserrat_32，含完整 0-9 : - 字形，留出更大桌宠空间） */
    prism_time_c = make_label(parent, 56, px(208), 360, COLOR_PRISM_CYAN);
    lv_obj_set_style_text_font(prism_time_c, &lv_font_montserrat_32, LV_PART_MAIN);
    lv_obj_set_style_text_letter_space(prism_time_c, 3, LV_PART_MAIN);
    lv_obj_set_style_text_opa(prism_time_c, 190, LV_PART_MAIN);
    lv_label_set_text(prism_time_c, "--:--");

    prism_time_m = make_label(parent, 64, px(208), 360, COLOR_PRISM_MAG);
    lv_obj_set_style_text_font(prism_time_m, &lv_font_montserrat_32, LV_PART_MAIN);
    lv_obj_set_style_text_letter_space(prism_time_m, 3, LV_PART_MAIN);
    lv_obj_set_style_text_opa(prism_time_m, 190, LV_PART_MAIN);
    lv_label_set_text(prism_time_m, "--:--");

    prism_time_w = make_label(parent, 60, px(208), 360, COLOR_TEXT);
    lv_obj_set_style_text_font(prism_time_w, &lv_font_montserrat_32, LV_PART_MAIN);
    lv_obj_set_style_text_letter_space(prism_time_w, 3, LV_PART_MAIN);
    lv_label_set_text(prism_time_w, "--:--");

    /* 无桌宠时的彩虹分光条 */
    prism_spec_box = make_plain(parent, PRISM_CX - 82, 268, 164, 8);
    for (int i = 0; i < PRISM_SPEC_COUNT; i++) {
        prism_spec_bar[i] = make_plain(prism_spec_box, i * 34, 2, 28, 4);
        lv_obj_set_style_radius(prism_spec_bar[i], LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_color(prism_spec_bar[i], lv_color_hex(kSpecColors[i]),
                                  LV_PART_MAIN);
        lv_obj_set_style_bg_opa(prism_spec_bar[i], LV_OPA_COVER, LV_PART_MAIN);
    }

    /* 状态提示文字（未连接时显示暗灰“离线”；连接后隐藏，改显三态计数） */
    prism_status_lbl = make_label(parent, 90, px(292), 300, COLOR_PRISM_CYAN);
    lv_obj_set_style_text_font(prism_status_lbl, &noto_ui_24, LV_PART_MAIN);
    lv_label_set_text(prism_status_lbl, "");
    lv_obj_set_hidden(prism_status_lbl, true);

    /* 桥接态三态计数行：异常（红）/ 进行中（绿）/ 待操作（黄） */
    {
        static const uint32_t kCntColors[3] = {
            COLOR_ERROR, COLOR_RUNNING, COLOR_WAITING
        };
        static const int kCntX[3] = { 70, 180, 298 };
        static const int kCntW[3] = { 104, 116, 112 };
        for (int i = 0; i < 3; i++) {
            prism_cnt_lbl[i] = make_label(parent, kCntX[i], px(340), kCntW[i],
                                          kCntColors[i]);
            lv_obj_set_style_text_font(prism_cnt_lbl[i], &noto_ui_24, LV_PART_MAIN);
            lv_label_set_text(prism_cnt_lbl[i], "");
            lv_obj_set_hidden(prism_cnt_lbl[i], true);
        }
    }

    refresh_prism_view();
}

static void prism_destroy(void)
{
    if (!prism_ring_bg) {
        return;
    }
    prism_set_anim(false);
    lv_obj_clean(panel[PET_UI_PANEL_PRISM]);
    prism_ring_bg = NULL;
    prism_arc_r = NULL;
    prism_arc_c = NULL;
    prism_arc_b = NULL;
    prism_arc_g = NULL;
    memset(prism_star, 0, sizeof(prism_star));
    prism_pet_clip = NULL;
    prism_pet_img = NULL;
    prism_top_badge = NULL;
    prism_time_c = NULL;
    prism_time_m = NULL;
    prism_time_w = NULL;
    prism_spec_box = NULL;
    memset(prism_spec_bar, 0, sizeof(prism_spec_bar));
    prism_status_lbl = NULL;
    memset(prism_cnt_lbl, 0, sizeof(prism_cnt_lbl));
}

static void prism_ensure(void)
{
    if (prism_ring_bg || !panel[PET_UI_PANEL_PRISM]) {
        return;
    }
    build_panel_prism(panel[PET_UI_PANEL_PRISM]);
}

/* 面板常驻、只切显隐；面板 4 全息棱镜按需创建/销毁，零常驻 LVGL 内存 */
static void apply_panel(void)
{
    bool is_prism = (s_panel == PET_UI_PANEL_PRISM);

    if (is_prism) {
        prism_ensure();
    } else {
        prism_destroy();
    }

    for (int i = 0; i < PET_UI_PANEL_COUNT; i++) {
        lv_obj_set_hidden(panel[i], i != s_panel);
        for (int c = 0; c < BAR_COPIES; c++) {
            lv_obj_set_style_bg_color(panel_dot[c][i],
                                      lv_color_hex(i == s_panel ? COLOR_TEXT
                                                                : COLOR_HANDLE),
                                      LV_PART_MAIN);
        }
    }
    /* 全息棱镜面板隐藏顶栏跑马灯以保持纯黑无杂光，pull_strip 仍保留在顶部可下拉开菜单 */
    lv_obj_set_hidden(bar_view, is_prism);
    prism_set_anim(is_prism);
    if (is_prism) {
        refresh_prism_view();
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
    /* panel[4] 全息棱镜按需创建，开机不占 LVGL 静态池 */

    /* 手势条最后建，保证盖在三个面板之上；按住下拉开菜单 */
    pull_strip = make_plain(root, 0, 0, PET_UI_SCREEN_W, PET_UI_BAR_H);
    lv_obj_set_clickable(pull_strip, true);
    lv_obj_add_event_cb(pull_strip, pull_event_cb, LV_EVENT_ALL, NULL);
    ESP_LOGI(TAG, "BOOTSTEP pull_strip ok");

    s_panel = 0;
    apply_panel();
    ESP_LOGI(TAG, "BOOTSTEP pet_ui_init leave");
}

static int s_guard_dx;
static int s_guard_dy;
static lv_obj_t *toy_layer;

void pet_ui_set_offset(int dx, int dy)
{
    s_guard_dx = dx;
    s_guard_dy = dy;
    lv_obj_set_pos(root, dx, dy);
    if (toy_layer) {
        lv_obj_set_pos(toy_layer, dx, dy);
    }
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

    s_prism_connected = st->connected;
    s_prism_action = st->action;
    memcpy(s_prism_counts, st->counts, sizeof(s_prism_counts));
    if (s_panel == PET_UI_PANEL_PRISM) {
        refresh_prism_view();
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
        refresh_daily_view();
    } else if (s_panel == PET_UI_PANEL_PRISM) {
        refresh_prism_view();
    }
    if (s_toy_mode) {
        toy_update_time_label();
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
    bool was_empty = !s_has_pet_frame;
    frame_dsc.data = rgb565;
    s_has_pet_frame = true;
    lv_image_set_src(pet_img, &frame_dsc);
    lv_obj_set_hidden(pet_img, false);
    lv_obj_invalidate(pet_img);
    if (s_panel == PET_UI_PANEL_PRISM && prism_pet_img) {
        if (was_empty) {
            refresh_prism_view();
        } else {
            /* 仅局部刷新桌宠图像，避免每帧重绘 4 个大圆环和全部文字导致闪烁 */
            lv_image_set_src(prism_pet_img, &frame_dsc);
            lv_obj_invalidate(prism_pet_img);
        }
    }
}

void pet_ui_clear_pet(void)
{
    s_has_pet_frame = false;
    lv_obj_set_hidden(pet_img, true);
    lv_obj_invalidate(pet_img);
    if (s_panel == PET_UI_PANEL_PRISM) {
        refresh_prism_view();
    }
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

    if (s_prism_on) {
        /* 方案A：棱镜开启期间锁定在极简全息视图，防止误触跳进密集卡片面板 */
        idx = PET_UI_PANEL_PRISM;
    } else {
        idx = ((idx % n) + n) % n;
    }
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
                                : (vol <= 60 ? "音低" : (vol <= 85 ? "音中" : "音高"));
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

static void apply_prism_safe_area(void)
{
    if (!bar_view || !panel[0]) {
        return;
    }

    /* 顶栏跑马灯收拢进 80% 安全区（x: 48..432, y: 48） */
    lv_obj_set_pos(bar_view, s_prism_on ? PRISM_SAFE_PAD : 0,
                   s_prism_on ? PRISM_SAFE_PAD : 0);
    lv_obj_set_width(bar_view, ps(PET_UI_SCREEN_W));

    /* 面板 0：桌宠与三张状态卡 */
    apply_layout();

    /* 面板 1：桥接机资源 2×2 环形进度卡 */
    for (int i = 0; i < SYS_ROWS; i++) {
        int col = i % 2;
        int row = i / 2;
        int x = SYS_CARD_X + col * (SYS_CARD_W + SYS_CARD_GAP);
        int y = SYS_CARD_Y0 + row * (SYS_CARD_H + SYS_CARD_GAP);
        lv_obj_t *card_obj = lv_obj_get_child(panel[1], i);
        if (!card_obj) {
            continue;
        }
        lv_obj_set_pos(card_obj, px(x), px(y));
        lv_obj_set_size(card_obj, ps(SYS_CARD_W), ps(SYS_CARD_H));
        lv_obj_t *title = lv_obj_get_child(card_obj, 0);
        if (title) {
            lv_obj_set_pos(title, ps(SYS_TITLE_X), ps(SYS_TITLE_Y));
            lv_obj_set_width(title, ps(120));
        }
        lv_obj_set_pos(sys_arc[i], ps((SYS_CARD_W - SYS_ARC_SIZE) / 2), ps(36));
        lv_obj_set_size(sys_arc[i], ps(SYS_ARC_SIZE), ps(SYS_ARC_SIZE));
        lv_obj_set_style_arc_width(sys_arc[i], ps(SYS_ARC_W), LV_PART_MAIN);
        lv_obj_set_style_arc_width(sys_arc[i], ps(SYS_ARC_W), LV_PART_INDICATOR);
        lv_obj_set_width(sys_value[i], ps(SYS_ARC_SIZE));
        lv_obj_align(sys_value[i], LV_ALIGN_CENTER, 0, 0);
        lv_obj_set_pos(sys_sub[i], 0, ps(SYS_SUB_Y));
        lv_obj_set_width(sys_sub[i], ps(SYS_CARD_W));
    }

    /* 面板 2：服务状态汇总 + 3×3 图标格 + 模型档案行 */
    if (svc_sum_dot && svc_sum_text) {
        lv_obj_set_pos(svc_sum_dot, px(SVC_SUM_DOT_X), px(SVC_SUM_Y + 8));
        lv_obj_set_pos(svc_sum_text, px(SVC_SUM_TEXT_X), px(SVC_SUM_Y));
        lv_obj_set_width(svc_sum_text, ps(200));
    }
    for (int i = 0; i < PET_UI_SVC_MAX; i++) {
        int col = i % 3;
        int row = i / 3;
        int x = SVC_CELL_X0 + col * (SVC_CELL_W + SVC_CELL_GAP);
        int y = SVC_CELL_Y0 + row * (SVC_CELL_H + SVC_CELL_GAP);
        if (!svc_cell[i]) {
            continue;
        }
        lv_obj_set_pos(svc_cell[i], px(x), px(y));
        lv_obj_set_size(svc_cell[i], ps(SVC_CELL_W), ps(SVC_CELL_H));
        lv_obj_set_pos(svc_icon[i], ps((SVC_CELL_W - PET_ICON_SIZE) / 2),
                       ps(SVC_CELL_ICON_Y));
        lv_obj_set_pos(svc_tag[i], 0, ps(SVC_CELL_TAG_Y));
        lv_obj_set_width(svc_tag[i], ps(SVC_CELL_W));
        lv_obj_set_pos(svc_ms[i], 0, ps(SVC_CELL_MS_Y));
        lv_obj_set_width(svc_ms[i], ps(SVC_CELL_W));
    }
    if (svc_model_lbl) {
        lv_obj_set_pos(svc_model_lbl, px(SVC_MODEL_X), px(SVC_MODEL_Y));
        lv_obj_set_width(svc_model_lbl, ps(SVC_MODEL_W));
    }

    /* 面板 3：今日统计 */
    if (daily_badge && daily_clock && daily_card[0]) {
        lv_obj_set_pos(daily_badge, px(16), px(58));
        lv_obj_set_width(daily_badge, ps(220));
        lv_obj_set_pos(daily_clock, px(320), px(58));
        lv_obj_set_width(daily_clock, ps(144));

        lv_obj_set_pos(daily_card[0], px(8), px(98));
        lv_obj_set_size(daily_card[0], ps(226), ps(138));
        lv_obj_set_pos(daily_title[0], ps(16), ps(14));
        lv_obj_set_pos(daily_done_val, ps(16), ps(46));
        lv_obj_set_pos(daily_title[1], ps(16), ps(106));

        lv_obj_set_pos(daily_card[1], px(246), px(98));
        lv_obj_set_size(daily_card[1], ps(226), ps(138));
        lv_obj_set_pos(daily_title[2], ps(16), ps(14));
        lv_obj_set_pos(daily_tok_val, ps(16), ps(54));
        lv_obj_set_pos(daily_tok_sub, ps(16), ps(106));

        lv_obj_set_pos(daily_card[2], px(8), px(248));
        lv_obj_set_size(daily_card[2], ps(464), ps(82));
        lv_obj_set_pos(daily_in_lbl, ps(16), ps(16));
        lv_obj_set_width(daily_in_lbl, ps(180));
        lv_obj_set_pos(daily_out_lbl, ps(268), ps(16));
        lv_obj_set_width(daily_out_lbl, ps(180));
        lv_obj_set_pos(daily_track, ps(16), ps(46));
        lv_obj_set_size(daily_track, ps(432), ps(16));
        lv_obj_set_height(daily_bar_in, ps(16));
        lv_obj_set_height(daily_bar_out, ps(16));
        refresh_daily_view();

        lv_obj_set_pos(daily_card[3], px(8), px(342));
        lv_obj_set_size(daily_card[3], ps(226), ps(122));
        lv_obj_set_pos(daily_title[3], ps(16), ps(18));
        lv_obj_set_pos(daily_time_val, ps(16), ps(56));

        lv_obj_set_pos(daily_card[4], px(246), px(342));
        lv_obj_set_size(daily_card[4], ps(226), ps(122));
        lv_obj_t *cost_t = lv_obj_get_child(daily_card[4], 0);
        if (cost_t) {
            lv_obj_set_pos(cost_t, ps(16), ps(18));
        }
        lv_obj_set_pos(daily_cost_val, ps(16), ps(56));
    }

    /* 面板 4：全息棱镜按需重建 */
    if (s_panel == PET_UI_PANEL_PRISM && prism_ring_bg) {
        prism_destroy();
        prism_ensure();
        refresh_prism_view();
        prism_set_anim(true);
    }

    lv_obj_invalidate(lv_screen_active());
}

void pet_ui_set_prism_state(bool active)
{
    bool changed = (s_prism_on != active);
    s_prism_on = active;
    if (prism_pill) {
        lv_color_t fg = lv_color_hex(active ? COLOR_PRISM_CYAN : COLOR_MUTED);
        lv_obj_set_style_bg_color(prism_pill,
                                  lv_color_hex(active ? 0x0F2F38 : COLOR_BTN),
                                  LV_PART_MAIN);
        lv_obj_set_style_border_color(prism_pill,
                                      lv_color_hex(active ? COLOR_PRISM_CYAN
                                                          : COLOR_PRISM_DIM),
                                      LV_PART_MAIN);
        lv_obj_t *ic = lv_obj_get_child(prism_pill, 0);
        lv_obj_t *lbl = lv_obj_get_child(prism_pill, 1);
        if (ic) {
            lv_obj_set_style_image_recolor(ic, fg, LV_PART_MAIN);
        }
        if (lbl) {
            lv_obj_set_style_text_color(lbl, fg, LV_PART_MAIN);
        }
    }
    if (changed) {
        apply_prism_safe_area();
    }
}

void pet_ui_set_prism_tilt(int dx, int dy)
{
    if (dx > 12) dx = 12;
    if (dx < -12) dx = -12;
    if (dy > 12) dy = 12;
    if (dy < -12) dy = -12;
    if (dx == s_prism_tilt_x && dy == s_prism_tilt_y) {
        return;
    }
    s_prism_tilt_x = dx;
    s_prism_tilt_y = dy;
    if (s_panel == PET_UI_PANEL_PRISM) {
        prism_apply_positions();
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

void pet_ui_set_daily(const pet_daily_t *daily)
{
    if (!daily) {
        s_daily_valid = false;
        refresh_daily_view();
        return;
    }
    s_daily_state = *daily;
    s_daily_valid = true;
    refresh_daily_view();
}

void pet_ui_set_daily_offline(bool offline)
{
    if (s_daily_offline == offline) {
        return;
    }
    s_daily_offline = offline;
    refresh_daily_view();
}

void pet_ui_set_pomo(const pet_pomo_t *pomo)
{
    if (!pomo) {
        return;
    }
    pet_ui_set_daily_offline(pomo->offline);
}

void pet_ui_set_shade_open(bool open)
{
    if (open) {
        if (s_panel == PET_UI_PANEL_PRISM) {
            prism_destroy();
        }
        shade_ensure();
        lv_anim_delete(shade, NULL);
        s_shade_px = SHADE_H;
        shade_apply();
    } else {
        shade_destroy();
        if (s_panel == PET_UI_PANEL_PRISM) {
            prism_ensure();
            refresh_prism_view();
            prism_set_anim(true);
        }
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

/* =========================================================================
 * 离线重力玩具模式（像素风真实 PET 版）：
 * - 直接复用 Flash 里已桥接的真实桌宠图集帧（192x208 RGB565 BE），
 *   降采样为 48x48 像素风精灵（仅 4.5KB/帧，比原图小 17 倍），
 *   再以 2x 最近邻整数放大绘制到 96x96 正方形画布，支持零开销的
 *   0° / 90° / 180° / 270° 瞬时翻身与水平镜像。
 * - 盒子内背景色与 tools/make_atlas.py 的 DEFAULT_BG (#101010) 完全一致，
 *   桌宠边缘无缝融合，无矩形底框。
 * - 全部缓冲与 LVGL 对象均在进入玩具模式时按需分配，退出即释放。
 * ========================================================================= */

#define TOY_BOX_X 28
#define TOY_BOX_Y 82
#define TOY_BOX_W 424
#define TOY_BOX_H 374
#define TOY_BOX_RADIUS 38
#define TOY_BOX_PAD 12

#define TOY_SPRITE_SZ 32 /* 32x32 复古像素风源精灵（6x6 从 192x192 居中裁切降采样） */
#define TOY_SCALE 4      /* 4x 整数放大 → 128x128 醒目大像素块 */
#define TOY_CANVAS_SZ (TOY_SPRITE_SZ * TOY_SCALE)
#define TOY_HIT_HALF 44  /* 碰撞盒半宽（比 128x128 透明画布更贴合角色轮廓） */
#define TOY_SRC_CROP_Y 8 /* 192x208 居中裁切 y=8..199 得到 192x192 */
#define TOY_BG_RGB565 0x1082u /* #101010 的 RGB565 */

/* 坦克大战风格障碍方块（相对 toy_box 左上角坐标） */
#define TOY_BRICK_COUNT 4
typedef struct {
    int16_t x, y, w, h;
    bool steel; /* true=钢块 false=红砖 */
} toy_brick_t;

static const toy_brick_t kToyBricks[TOY_BRICK_COUNT] = {
    {  56, 100, 40, 40, false }, /* 左上红砖 */
    { 328, 100, 40, 40, false }, /* 右上红砖 */
    {  56, 232, 40, 40, true  }, /* 左下钢块 */
    { 328, 232, 40, 40, true  }, /* 右下钢块 */
};

#define TOY_GRAV_SCALE 2.5f
#define TOY_DAMPING_BASE 0.94f
#define TOY_RESTITUTION 0.48f
#define TOY_BONK_SPEED 260.0f
#define TOY_SETTLE_SPEED 45.0f /* 低于该速度直接停稳，防止贴墙微震 */
#define TOY_AXIS_HYST 140 /* 重力主轴切换迟滞（mg），防 45° 临界抖动 */

static pet_meta_t s_pet_meta;
static bool s_has_explicit_meta;

static lv_obj_t *toy_time_lbl;
static lv_obj_t *toy_box;
static lv_obj_t *toy_shadow;
static lv_obj_t *toy_img;
static lv_obj_t *toy_emote;

static uint32_t s_toy_shake_ms;
static uint32_t s_toy_hit_cd_ms;
static bool s_toy_hit_pending;
static bool s_toy_border_flashed;

/* 按需分配的 48x48 像素精灵缓存（RGB565 BE 4.5KB）与 96x96 输出画布（18KB） */
static uint16_t *s_toy_sprite; /* 存储主机序 uint16 RGB565，便于快速旋转渲染 */
static uint8_t *s_toy_canvas;  /* RGB565_SWAPPED（高位字节在前）供 LVGL 直读 */
static lv_image_dsc_t s_toy_dsc;
static bool s_toy_has_sprite;

/* 物理与动作状态 */
static float s_toy_px;
static float s_toy_py;
static float s_toy_vx;
static float s_toy_vy;
static int s_toy_rot90;        /* 0=正立 1=重力向右 2=倒立 3=重力向左 */
static bool s_toy_flip_x;      /* 水平镜像（左跑或朝向切换） */
static pet_toy_act_t s_toy_act = PET_TOY_ACT_IDLE;
static uint32_t s_toy_bonk_ms;
static uint32_t s_toy_dizzy_ms;
static uint32_t s_toy_clock_ms;
static uint32_t s_toy_rng = 0x13579BDFu;

static uint32_t toy_rand(void)
{
    uint32_t x = s_toy_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s_toy_rng = x;
    return x;
}

static uint16_t rgb888_to_565(uint32_t rgb)
{
    uint16_t r = (uint16_t)((rgb >> 16) & 0xFF);
    uint16_t g = (uint16_t)((rgb >> 8) & 0xFF);
    uint16_t b = (uint16_t)(rgb & 0xFF);
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static bool toy_is_bg565(uint16_t px)
{
    /* 与 #101010 (0x1082) 足够接近即视为透明背景 */
    int r = (int)((px >> 11) & 0x1F);
    int g = (int)((px >> 5) & 0x3F);
    int b = (int)(px & 0x1F);
    return (r <= 4 && g <= 8 && b <= 4);
}

static void toy_fill_default_meta(pet_meta_t *out, const char *pet_name)
{
    static const struct {
        const char *name;
        uint32_t body;
        uint32_t accent;
        uint32_t eye;
        uint32_t rim;
        uint8_t ear;
        uint8_t shape;
    } kPresets[] = {
        { "bamboo", 0x5CE08B, 0xD8FDE4, 0x12261B, 0x5CE08B, PET_EAR_LEAF,   PET_SHAPE_ROUND },
        { "cat",    0xFFBD6E, 0xFFF2DF, 0x2A1B12, 0xFFBD6E, PET_EAR_POINTY, PET_SHAPE_ROUND },
        { "fox",    0xFF8450, 0xFFF0E5, 0x26140D, 0xFF8450, PET_EAR_POINTY, PET_SHAPE_SQUIRCLE },
        { "bunny",  0xF4B6D2, 0xFFF0F6, 0x2E1A24, 0xF4B6D2, PET_EAR_LONG,   PET_SHAPE_CAPSULE },
        { "claude", 0xE59A72, 0xFBE5D8, 0x241610, 0xE59A72, PET_EAR_ROUND,  PET_SHAPE_SQUIRCLE },
        { "gpt",    0x6CD3B5, 0xE4FAF4, 0x0F2620, 0x6CD3B5, PET_EAR_ROUND,  PET_SHAPE_ROUND },
        { "gemini", 0x7BA7FF, 0xE6EEFF, 0x101C36, 0x7BA7FF, PET_EAR_LEAF,   PET_SHAPE_CAPSULE },
        { "qoder",  0x84E1D6, 0xE7FBF8, 0x112724, 0x84E1D6, PET_EAR_POINTY, PET_SHAPE_SQUIRCLE },
    };

    memset(out, 0, sizeof(*out));
    if (pet_name) {
        size_t n = strlen(pet_name);
        if (n >= sizeof(out->pet)) {
            n = sizeof(out->pet) - 1;
        }
        memcpy(out->pet, pet_name, n);
    }

    if (pet_name && pet_name[0]) {
        for (size_t i = 0; i < sizeof(kPresets) / sizeof(kPresets[0]); i++) {
            if (strcmp(pet_name, kPresets[i].name) == 0) {
                out->body = kPresets[i].body;
                out->accent = kPresets[i].accent;
                out->eye = kPresets[i].eye;
                out->rim = kPresets[i].rim;
                out->ear_style = kPresets[i].ear;
                out->body_shape = kPresets[i].shape;
                return;
            }
        }
    }

    out->body = 0x76D9FF;
    out->accent = 0xE8F8FF;
    out->eye = 0x12222C;
    out->rim = 0x76D9FF;
    out->ear_style = PET_EAR_ROUND;
    out->body_shape = PET_SHAPE_ROUND;
}

static void toy_ensure_meta(void)
{
    if (!s_has_explicit_meta && s_pet_meta.body == 0) {
        toy_fill_default_meta(&s_pet_meta, s_current_pet);
    }
}

/* 没有图集时的像素风兜底小人（画进 32x32，同样支持 4 向翻转） */
static void toy_draw_fallback_sprite(void)
{
    if (!s_toy_sprite) {
        return;
    }
    uint16_t bg = TOY_BG_RGB565;
    uint16_t body = rgb888_to_565(s_pet_meta.body ? s_pet_meta.body : 0x5CE08B);
    uint16_t acc = rgb888_to_565(s_pet_meta.accent ? s_pet_meta.accent : 0xD8FDE4);
    uint16_t eye = rgb888_to_565(s_pet_meta.eye ? s_pet_meta.eye : 0x12261B);
    uint16_t cheek = rgb888_to_565(0xFF8FA3);
    uint16_t white = 0xFFFFu;

    for (int i = 0; i < TOY_SPRITE_SZ * TOY_SPRITE_SZ; i++) {
        s_toy_sprite[i] = bg;
    }
    /* 圆润小身体 */
    for (int y = 9; y <= 26; y++) {
        for (int x = 7; x <= 24; x++) {
            int dx = x - 16;
            int dy = y - 18;
            if (dx * dx + dy * dy <= 9 * 9) {
                s_toy_sprite[y * TOY_SPRITE_SZ + x] = body;
            }
        }
    }
    /* 耳朵 */
    for (int y = 4; y <= 11; y++) {
        for (int x = 9; x <= 13; x++) {
            s_toy_sprite[y * TOY_SPRITE_SZ + x] = body;
        }
        for (int x = 18; x <= 22; x++) {
            s_toy_sprite[y * TOY_SPRITE_SZ + x] = body;
        }
    }
    /* 肚皮 */
    for (int y = 19; y <= 24; y++) {
        for (int x = 12; x <= 19; x++) {
            s_toy_sprite[y * TOY_SPRITE_SZ + x] = acc;
        }
    }
    /* 小脚 */
    for (int y = 26; y <= 28; y++) {
        for (int x = 10; x <= 13; x++) {
            s_toy_sprite[y * TOY_SPRITE_SZ + x] = acc;
        }
        for (int x = 18; x <= 21; x++) {
            s_toy_sprite[y * TOY_SPRITE_SZ + x] = acc;
        }
    }
    /* 眼睛 + 高光 + 腮红 */
    for (int y = 14; y <= 18; y++) {
        for (int x = 11; x <= 13; x++) {
            s_toy_sprite[y * TOY_SPRITE_SZ + x] = eye;
        }
        for (int x = 18; x <= 20; x++) {
            s_toy_sprite[y * TOY_SPRITE_SZ + x] = eye;
        }
    }
    s_toy_sprite[14 * TOY_SPRITE_SZ + 12] = white;
    s_toy_sprite[14 * TOY_SPRITE_SZ + 19] = white;
    s_toy_sprite[18 * TOY_SPRITE_SZ + 9] = cheek;
    s_toy_sprite[18 * TOY_SPRITE_SZ + 10] = cheek;
    s_toy_sprite[18 * TOY_SPRITE_SZ + 21] = cheek;
    s_toy_sprite[18 * TOY_SPRITE_SZ + 22] = cheek;
    /* 小嘴 */
    s_toy_sprite[19 * TOY_SPRITE_SZ + 15] = eye;
    s_toy_sprite[19 * TOY_SPRITE_SZ + 16] = eye;
}

/* 在 32x32 精灵坐标系的右上角叠加 3x7 像素风 ! / ? 符号，随人物一起旋转，永远朝上 */
static void toy_plot_pixel_scaled(int dx, int dy, uint16_t px)
{
    if (dx < 0 || dx >= TOY_SPRITE_SZ || dy < 0 || dy >= TOY_SPRITE_SZ) {
        return;
    }
    uint8_t hi = (uint8_t)(px >> 8);
    uint8_t lo = (uint8_t)(px & 0xFF);
    int ox = dx * TOY_SCALE;
    int oy = dy * TOY_SCALE;
    for (int by = 0; by < TOY_SCALE; by++) {
        size_t row = (size_t)(oy + by) * TOY_CANVAS_SZ * 2;
        for (int bx = 0; bx < TOY_SCALE; bx++) {
            size_t off = row + (size_t)(ox + bx) * 2;
            s_toy_canvas[off] = hi;
            s_toy_canvas[off + 1] = lo;
        }
    }
}

static void toy_map_rot(int ix, int iy, int rot, int *dx, int *dy)
{
    /* rot: 0=正立(时间在上,重力+Y)
            1=逆时针90°(时间在左,重力+X,头朝左脚朝右)
            2=倒立180°(时间在下,重力-Y,头朝下脚朝上)
            3=顺时针90°(时间在右,重力-X,头朝右脚朝左) */
    switch (rot & 3) {
    case 1:
        *dx = iy;
        *dy = TOY_SPRITE_SZ - 1 - ix;
        break;
    case 2:
        *dx = TOY_SPRITE_SZ - 1 - ix;
        *dy = TOY_SPRITE_SZ - 1 - iy;
        break;
    case 3:
        *dx = TOY_SPRITE_SZ - 1 - iy;
        *dy = ix;
        break;
    default:
        *dx = ix;
        *dy = iy;
        break;
    }
}

/* 将 32x32 精灵按 rot90 (0/1/2/3) + flip_x 以 4x 最近邻放大写入 128x128 画布 */
static void toy_render_sprite(void)
{
    if (!s_toy_sprite || !s_toy_canvas || !toy_img) {
        return;
    }

    int rot = s_toy_rot90 & 3;
    bool fx = s_toy_flip_x;

    for (int sy = 0; sy < TOY_SPRITE_SZ; sy++) {
        for (int sx = 0; sx < TOY_SPRITE_SZ; sx++) {
            int ix = fx ? (TOY_SPRITE_SZ - 1 - sx) : sx;
            int iy = sy;
            int dx, dy;
            toy_map_rot(ix, iy, rot, &dx, &dy);
            uint16_t px = s_toy_sprite[sy * TOY_SPRITE_SZ + sx];
            toy_plot_pixel_scaled(dx, dy, px);
        }
    }

    /* 像素风 ! / ? 角标（画在角色自己的右上角，随角色一起旋转，在人眼中永远是正的） */
    int emote_kind = (s_toy_dizzy_ms > 0) ? 2 : ((s_toy_bonk_ms > 0 || rot == 2) ? 1 : 0);
    if (emote_kind != 0) {
        static const uint8_t kBang[5] = { 0x02, 0x02, 0x02, 0x00, 0x02 };
        static const uint8_t kQues[5] = { 0x07, 0x01, 0x03, 0x00, 0x02 };
        const uint8_t *glyph = (emote_kind == 2) ? kQues : kBang;
        uint16_t col = rgb888_to_565(COLOR_WAITING);
        for (int gy = 0; gy < 5; gy++) {
            for (int gx = 0; gx < 3; gx++) {
                if (glyph[gy] & (1 << (2 - gx))) {
                    int dx, dy;
                    toy_map_rot(27 + gx, 1 + gy, rot, &dx, &dy);
                    toy_plot_pixel_scaled(dx, dy, col);
                }
            }
        }
    }

    s_toy_dsc.data = s_toy_canvas;
    lv_image_set_src(toy_img, &s_toy_dsc);
    lv_obj_invalidate(toy_img);
}

static void toy_update_time_label(void)
{
    if (!toy_time_lbl) {
        return;
    }
    lv_label_set_text(toy_time_lbl, s_clock_hhmm[0] ? s_clock_hhmm : "--:--");
}

static void toy_noop_event_cb(lv_event_t *e)
{
    /* 吞掉全部触摸事件：玩具模式下不可切换、不可下拉菜单 */
    (void)e;
}

static void toy_destroy(void)
{
    if (toy_layer) {
        lv_obj_delete(toy_layer);
        toy_layer = NULL;
        toy_time_lbl = NULL;
        toy_box = NULL;
        toy_shadow = NULL;
        toy_img = NULL;
        toy_emote = NULL;
    }
    if (s_toy_sprite) {
        free(s_toy_sprite);
        s_toy_sprite = NULL;
    }
    if (s_toy_canvas) {
        free(s_toy_canvas);
        s_toy_canvas = NULL;
    }
    s_toy_has_sprite = false;
}

static lv_obj_t *toy_build_brick(lv_obj_t *parent, const toy_brick_t *b)
{
    lv_obj_t *blk = lv_obj_create(parent);
    lv_obj_remove_style_all(blk);
    lv_obj_set_pos(blk, b->x, b->y);
    lv_obj_set_size(blk, b->w, b->h);
    lv_obj_clear_flag(blk, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    if (b->steel) {
        /* 坦克大战钢块：外框灰 + 中间亮银凹槽 */
        lv_obj_set_style_bg_color(blk, lv_color_hex(0x6E7B88), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(blk, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(blk, 2, LV_PART_MAIN);
        lv_obj_set_style_border_color(blk, lv_color_hex(0x2E353D), LV_PART_MAIN);

        lv_obj_t *inner = lv_obj_create(blk);
        lv_obj_remove_style_all(inner);
        lv_obj_set_pos(inner, 8, 8);
        lv_obj_set_size(inner, b->w - 16, b->h - 16);
        lv_obj_set_style_bg_color(inner, lv_color_hex(0xB8C4D0), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(inner, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(inner, 2, LV_PART_MAIN);
        lv_obj_set_style_border_color(inner, lv_color_hex(0xE2EAF2), LV_PART_MAIN);
        lv_obj_clear_flag(inner, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    } else {
        /* 坦克大战红砖：陶土红底 + 深色灰浆横竖缝 + 顶边高光 */
        lv_obj_set_style_bg_color(blk, lv_color_hex(0xBA5A3A), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(blk, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(blk, 2, LV_PART_MAIN);
        lv_obj_set_style_border_color(blk, lv_color_hex(0x2E150E), LV_PART_MAIN);

        /* 中间横缝 */
        lv_obj_t *h1 = lv_obj_create(blk);
        lv_obj_remove_style_all(h1);
        lv_obj_set_pos(h1, 0, b->h / 2 - 1);
        lv_obj_set_size(h1, b->w, 3);
        lv_obj_set_style_bg_color(h1, lv_color_hex(0x2E150E), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(h1, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_clear_flag(h1, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

        /* 上排竖缝（居中） */
        lv_obj_t *v1 = lv_obj_create(blk);
        lv_obj_remove_style_all(v1);
        lv_obj_set_pos(v1, b->w / 2 - 1, 0);
        lv_obj_set_size(v1, 3, b->h / 2);
        lv_obj_set_style_bg_color(v1, lv_color_hex(0x2E150E), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(v1, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_clear_flag(v1, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

        /* 下排竖缝（错开四分之一） */
        lv_obj_t *v2 = lv_obj_create(blk);
        lv_obj_remove_style_all(v2);
        lv_obj_set_pos(v2, b->w / 4 - 1, b->h / 2);
        lv_obj_set_size(v2, 3, b->h / 2);
        lv_obj_set_style_bg_color(v2, lv_color_hex(0x2E150E), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(v2, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_clear_flag(v2, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *v3 = lv_obj_create(blk);
        lv_obj_remove_style_all(v3);
        lv_obj_set_pos(v3, b->w * 3 / 4 - 1, b->h / 2);
        lv_obj_set_size(v3, 3, b->h / 2);
        lv_obj_set_style_bg_color(v3, lv_color_hex(0x2E150E), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(v3, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_clear_flag(v3, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    }
    return blk;
}

static void toy_ensure(void)
{
    if (toy_layer) {
        return;
    }
    toy_ensure_meta();

    s_toy_sprite = (uint16_t *)malloc((size_t)TOY_SPRITE_SZ * TOY_SPRITE_SZ * sizeof(uint16_t));
    s_toy_canvas = (uint8_t *)malloc((size_t)TOY_CANVAS_SZ * TOY_CANVAS_SZ * 2);
    if (!s_toy_sprite || !s_toy_canvas) {
        toy_destroy();
        return;
    }

    s_toy_dsc.header.cf = LV_COLOR_FORMAT_RGB565_SWAPPED;
    s_toy_dsc.header.w = TOY_CANVAS_SZ;
    s_toy_dsc.header.h = TOY_CANVAS_SZ;
    s_toy_dsc.data_size = (uint32_t)TOY_CANVAS_SZ * TOY_CANVAS_SZ * 2;
    s_toy_dsc.data = s_toy_canvas;

    /* 挂在 active screen 最顶层：盖住 root 与 pull_strip，同步跟随防烧屏位移 */
    toy_layer = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(toy_layer);
    lv_obj_set_size(toy_layer, PET_UI_SCREEN_W, PET_UI_SCREEN_H);
    lv_obj_set_pos(toy_layer, s_guard_dx, s_guard_dy);
    lv_obj_set_style_bg_color(toy_layer, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(toy_layer, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_add_flag(toy_layer, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(toy_layer, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(toy_layer, toy_noop_event_cb, LV_EVENT_ALL, NULL);

    /* 顶部大号时间（直接复用已内置 0-9 : - 的 68px 思源黑体！） */
    toy_time_lbl = lv_label_create(toy_layer);
    lv_obj_set_style_text_font(toy_time_lbl, &noto_prism_68, LV_PART_MAIN);
    lv_obj_set_style_text_color(toy_time_lbl, lv_color_hex(COLOR_TEXT), LV_PART_MAIN);
    lv_obj_set_style_text_align(toy_time_lbl, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_width(toy_time_lbl, 300);
    lv_obj_set_pos(toy_time_lbl, (PET_UI_SCREEN_W - 300) / 2, 4);
    toy_update_time_label();

    /* 玻璃盒腔体：底色严格等于 #101010 (STAGE_COLOR)，真实桌宠帧无缝融入 */
    toy_box = lv_obj_create(toy_layer);
    lv_obj_remove_style_all(toy_box);
    lv_obj_set_pos(toy_box, TOY_BOX_X, TOY_BOX_Y);
    lv_obj_set_size(toy_box, TOY_BOX_W, TOY_BOX_H);
    lv_obj_set_style_radius(toy_box, TOY_BOX_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_bg_color(toy_box, lv_color_hex(STAGE_COLOR), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(toy_box, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(toy_box, 3, LV_PART_MAIN);
    lv_obj_set_style_border_opa(toy_box, LV_OPA_60, LV_PART_MAIN);
    lv_obj_set_style_border_color(toy_box, lv_color_hex(s_pet_meta.rim ? s_pet_meta.rim : 0x5CE08B), LV_PART_MAIN);
    lv_obj_clear_flag(toy_box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    /* 盒子内部顶部细高光条，增强玻璃感 */
    lv_obj_t *glint = lv_obj_create(toy_box);
    lv_obj_remove_style_all(glint);
    lv_obj_set_size(glint, TOY_BOX_W - 110, 2);
    lv_obj_set_pos(glint, 55, 8);
    lv_obj_set_style_radius(glint, 1, LV_PART_MAIN);
    lv_obj_set_style_bg_color(glint, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(glint, LV_OPA_20, LV_PART_MAIN);
    lv_obj_clear_flag(glint, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    /* 贴墙柔和阴影（在最底层） */
    toy_shadow = lv_obj_create(toy_box);
    lv_obj_remove_style_all(toy_shadow);
    lv_obj_set_size(toy_shadow, 68, 12);
    lv_obj_set_style_radius(toy_shadow, 6, LV_PART_MAIN);
    lv_obj_set_style_bg_color(toy_shadow, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(toy_shadow, LV_OPA_50, LV_PART_MAIN);
    lv_obj_clear_flag(toy_shadow, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    /* 128x128 像素风桌宠画布（放在方块之前，空余透明角永远不会遮挡红砖/钢块） */
    toy_img = lv_image_create(toy_box);
    lv_obj_set_size(toy_img, TOY_CANVAS_SZ, TOY_CANVAS_SZ);
    lv_obj_clear_flag(toy_img, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    /* 坦克大战风格方块障碍物（渲染在画布之上，边缘锐利不遮挡） */
    for (int i = 0; i < TOY_BRICK_COUNT; i++) {
        toy_build_brick(toy_box, &kToyBricks[i]);
    }

    /* 保留隐藏占位（角标已直接画在画布里随角色旋转） */
    toy_emote = lv_label_create(toy_box);
    lv_obj_set_hidden(toy_emote, true);

    /* 初始化状态：落在底部中央，先画兜底像素小人直到真实帧到来 */
    s_toy_px = 0.0f;
    s_toy_py = (float)(TOY_BOX_H - TOY_CANVAS_SZ) * 0.5f - (float)TOY_BOX_PAD;
    s_toy_vx = 0.0f;
    s_toy_vy = 0.0f;
    s_toy_rot90 = 0;
    s_toy_flip_x = false;
    s_toy_act = PET_TOY_ACT_IDLE;
    s_toy_bonk_ms = 0;
    s_toy_dizzy_ms = 0;
    s_toy_shake_ms = 0;
    s_toy_hit_cd_ms = 0;
    s_toy_hit_pending = false;
    s_toy_has_sprite = false;

    toy_draw_fallback_sprite();
    toy_render_sprite();

    int ix = (int)(TOY_BOX_W / 2.0f + s_toy_px - TOY_CANVAS_SZ / 2.0f);
    int iy = (int)(TOY_BOX_H / 2.0f + s_toy_py - TOY_CANVAS_SZ / 2.0f);
    lv_obj_set_pos(toy_img, ix, iy);
    lv_obj_set_pos(toy_shadow, ix + (TOY_CANVAS_SZ - 68) / 2, TOY_BOX_H - 22);

    if (off_layer && !lv_obj_has_flag(off_layer, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_move_foreground(off_layer);
    }
}

void pet_ui_set_pet_meta(const pet_meta_t *meta)
{
    if (!meta) {
        return;
    }
    s_pet_meta = *meta;
    if (s_pet_meta.ear_style > PET_EAR_LEAF) {
        s_pet_meta.ear_style = PET_EAR_ROUND;
    }
    if (s_pet_meta.body_shape > PET_SHAPE_CAPSULE) {
        s_pet_meta.body_shape = PET_SHAPE_ROUND;
    }
    if (s_pet_meta.rim == 0) {
        s_pet_meta.rim = s_pet_meta.body;
    }
    s_has_explicit_meta = (s_pet_meta.body != 0);
    if (toy_box) {
        lv_obj_set_style_border_color(toy_box, lv_color_hex(s_pet_meta.rim), LV_PART_MAIN);
    }
    if (toy_layer && !s_toy_has_sprite) {
        toy_draw_fallback_sprite();
        toy_render_sprite();
    }
}

const pet_meta_t *pet_ui_pet_meta(void)
{
    toy_ensure_meta();
    return &s_pet_meta;
}

void pet_ui_set_toy_mode(bool on)
{
    if (on == s_toy_mode) {
        return;
    }
    s_toy_mode = on;
    if (on) {
        if (shade) {
            s_shade_px = 0;
            shade_apply();
        }
        pet_ui_dismiss_notify();
        toy_ensure();
    } else {
        toy_destroy();
        lv_obj_invalidate(lv_screen_active());
    }
}

bool pet_ui_toy_mode(void)
{
    return s_toy_mode;
}

pet_toy_act_t pet_ui_toy_action(void)
{
    return s_toy_act;
}

int pet_ui_toy_rot90(void)
{
    return s_toy_rot90;
}

bool pet_ui_toy_flip_x(void)
{
    return s_toy_flip_x;
}

bool pet_ui_toy_take_hit(void)
{
    if (!s_toy_hit_pending) {
        return false;
    }
    s_toy_hit_pending = false;
    return true;
}

static void toy_trigger_hit(void)
{
    s_toy_bonk_ms = 420;
    s_toy_shake_ms = 120;
    if (s_toy_hit_cd_ms == 0) {
        s_toy_hit_pending = true;
        s_toy_hit_cd_ms = 450; /* 冷却 450ms，避免连响 */
    }
}

void pet_ui_toy_set_frame(const uint8_t *rgb565_192x208)
{
    if (!s_toy_mode || !s_toy_sprite || !rgb565_192x208) {
        return;
    }

    /* 从 192x208 居中裁切 192x192（y=8..199），按 6x6 中心加权降采样为 32x32 复古像素风，
       保留锐利描边与眼睛高光，背景色近 #101010 自动保持透明色 */
    for (int ty = 0; ty < TOY_SPRITE_SZ; ty++) {
        int sy0 = TOY_SRC_CROP_Y + ty * 6;
        for (int tx = 0; tx < TOY_SPRITE_SZ; tx++) {
            int sx0 = tx * 6;
            uint32_t r_sum = 0, g_sum = 0, b_sum = 0;
            int fg = 0;
            /* 取每个 6x6 块中心的 2x2 像素，兼顾锐利描边与色彩饱满 */
            for (int oy = 2; oy <= 3; oy++) {
                size_t row = (size_t)(sy0 + oy) * PET_UI_FRAME_W * 2;
                for (int ox = 2; ox <= 3; ox++) {
                    size_t off = row + (size_t)(sx0 + ox) * 2;
                    uint16_t px = (uint16_t)(((uint16_t)rgb565_192x208[off] << 8) |
                                             rgb565_192x208[off + 1]);
                    if (!toy_is_bg565(px)) {
                        r_sum += (px >> 11) & 0x1F;
                        g_sum += (px >> 5) & 0x3F;
                        b_sum += px & 0x1F;
                        fg++;
                    }
                }
            }
            uint16_t out_px;
            if (fg >= 1) {
                uint16_t r = (uint16_t)(r_sum / fg);
                uint16_t g = (uint16_t)(g_sum / fg);
                uint16_t b = (uint16_t)(b_sum / fg);
                out_px = (uint16_t)((r << 11) | (g << 5) | b);
            } else {
                out_px = TOY_BG_RGB565;
            }
            s_toy_sprite[ty * TOY_SPRITE_SZ + tx] = out_px;
        }
    }

    s_toy_has_sprite = true;
    toy_render_sprite();
}

void pet_ui_toy_step(int16_t ax_mg, int16_t ay_mg, bool shake, uint32_t dt_ms)
{
    if (!s_toy_mode || !toy_layer || !toy_img) {
        return;
    }
    if (dt_ms == 0) dt_ms = 1;
    if (dt_ms > 100) dt_ms = 100;
    float dt = (float)dt_ms * 0.001f;
    s_toy_clock_ms += dt_ms;

    if (shake) {
        /* 猛烈摇晃：随机弹出并进入晕眩/跳跃 */
        float rx = (float)((int)(toy_rand() % 680) - 340);
        float ry = (float)((int)(toy_rand() % 680) - 340);
        s_toy_vx += rx;
        s_toy_vy += ry;
        s_toy_dizzy_ms = 1500;
    }

    s_toy_bonk_ms = (s_toy_bonk_ms > dt_ms) ? (s_toy_bonk_ms - dt_ms) : 0;
    s_toy_dizzy_ms = (s_toy_dizzy_ms > dt_ms) ? (s_toy_dizzy_ms - dt_ms) : 0;
    s_toy_shake_ms = (s_toy_shake_ms > dt_ms) ? (s_toy_shake_ms - dt_ms) : 0;
    s_toy_hit_cd_ms = (s_toy_hit_cd_ms > dt_ms) ? (s_toy_hit_cd_ms - dt_ms) : 0;

    /* 1. 根据重力主轴更新桌宠物理朝向（带迟滞防临界抖动）：
       倒过来时直接 180° 翻身，侧躺时脚朝重力墙！ */
    int abs_ax = ax_mg < 0 ? -ax_mg : ax_mg;
    int abs_ay = ay_mg < 0 ? -ay_mg : ay_mg;
    int next_rot = s_toy_rot90;
    if (abs_ay > abs_ax + TOY_AXIS_HYST) {
        next_rot = (ay_mg >= 0) ? 0 : 2;
    } else if (abs_ax > abs_ay + TOY_AXIS_HYST) {
        next_rot = (ax_mg >= 0) ? 1 : 3;
    }

    /* 2. 物理积分与四壁碰撞 */
    s_toy_vx += (float)ax_mg * TOY_GRAV_SCALE * dt;
    s_toy_vy += (float)ay_mg * TOY_GRAV_SCALE * dt;
    s_toy_vx *= TOY_DAMPING_BASE;
    s_toy_vy *= TOY_DAMPING_BASE;

    if (s_toy_vx > 920.0f) s_toy_vx = 920.0f;
    if (s_toy_vx < -920.0f) s_toy_vx = -920.0f;
    if (s_toy_vy > 920.0f) s_toy_vy = 920.0f;
    if (s_toy_vy < -920.0f) s_toy_vy = -920.0f;

    s_toy_px += s_toy_vx * dt;
    s_toy_py += s_toy_vy * dt;

    float max_x = (float)(TOY_BOX_W - TOY_CANVAS_SZ) * 0.5f - 6.0f;
    float max_y = (float)(TOY_BOX_H - TOY_CANVAS_SZ) * 0.5f - 6.0f;
    bool on_left = false, on_right = false, on_ceil = false, on_floor = false;

    if (s_toy_px < -max_x) {
        s_toy_px = -max_x;
        s_toy_vx = -s_toy_vx * TOY_RESTITUTION;
        if (s_toy_vx < TOY_SETTLE_SPEED) s_toy_vx = 0.0f;
        on_left = true;
    } else if (s_toy_px > max_x) {
        s_toy_px = max_x;
        s_toy_vx = -s_toy_vx * TOY_RESTITUTION;
        if (s_toy_vx > -TOY_SETTLE_SPEED) s_toy_vx = 0.0f;
        on_right = true;
    }

    if (s_toy_py < -max_y) {
        s_toy_py = -max_y;
        s_toy_vy = -s_toy_vy * TOY_RESTITUTION;
        if (s_toy_vy < TOY_SETTLE_SPEED) s_toy_vy = 0.0f;
        on_ceil = true;
    } else if (s_toy_py > max_y) {
        s_toy_py = max_y;
        s_toy_vy = -s_toy_vy * TOY_RESTITUTION;
        if (s_toy_vy > -TOY_SETTLE_SPEED) s_toy_vy = 0.0f;
        on_floor = true;
    }

    /* 2b. 坦克大战方块 AABB 碰撞与反弹（触发微震动与撞击音） */
    float cx = (float)TOY_BOX_W * 0.5f + s_toy_px;
    float cy = (float)TOY_BOX_H * 0.5f + s_toy_py;
    for (int i = 0; i < TOY_BRICK_COUNT; i++) {
        const toy_brick_t *b = &kToyBricks[i];
        float bx = (float)b->x + (float)b->w * 0.5f;
        float by = (float)b->y + (float)b->h * 0.5f;
        float dx = cx - bx;
        float dy = cy - by;
        float ox = (float)b->w * 0.5f + (float)TOY_HIT_HALF - (dx < 0 ? -dx : dx);
        float oy = (float)b->h * 0.5f + (float)TOY_HIT_HALF - (dy < 0 ? -dy : dy);
        if (ox > 0.0f && oy > 0.0f) {
            if (ox < oy) {
                if (dx < 0) {
                    cx -= ox;
                    if (s_toy_vx > TOY_BONK_SPEED) toy_trigger_hit();
                    if (s_toy_vx > 0) s_toy_vx = -s_toy_vx * TOY_RESTITUTION;
                    on_right = true;
                } else {
                    cx += ox;
                    if (s_toy_vx < -TOY_BONK_SPEED) toy_trigger_hit();
                    if (s_toy_vx < 0) s_toy_vx = -s_toy_vx * TOY_RESTITUTION;
                    on_left = true;
                }
            } else {
                if (dy < 0) {
                    cy -= oy;
                    if (s_toy_vy > TOY_BONK_SPEED) toy_trigger_hit();
                    if (s_toy_vy > 0) s_toy_vy = -s_toy_vy * TOY_RESTITUTION;
                    on_floor = true;
                } else {
                    cy += oy;
                    if (s_toy_vy < -TOY_BONK_SPEED) toy_trigger_hit();
                    if (s_toy_vy < 0) s_toy_vy = -s_toy_vy * TOY_RESTITUTION;
                    on_ceil = true;
                }
            }
        }
    }
    s_toy_px = cx - (float)TOY_BOX_W * 0.5f;
    s_toy_py = cy - (float)TOY_BOX_H * 0.5f;

    /* 保持玻璃盒边框稳定（本板无物理震动马达，不再做夸张的整框抖动和闪白） */
    lv_obj_set_pos(toy_box, TOY_BOX_X, TOY_BOX_Y);
    if (s_toy_border_flashed) {
        s_toy_border_flashed = false;
        lv_obj_set_style_border_color(toy_box,
                                      lv_color_hex(s_pet_meta.rim ? s_pet_meta.rim : 0x5CE08B),
                                      LV_PART_MAIN);
        lv_obj_set_style_border_opa(toy_box, LV_OPA_60, LV_PART_MAIN);
    }

    /* 3. 判定动作与水平镜像（移动方向 + 翻身状态） */
    pet_toy_act_t next_act = PET_TOY_ACT_IDLE;
    bool next_flip = s_toy_flip_x;

    if (s_toy_dizzy_ms > 0) {
        next_act = PET_TOY_ACT_JUMP;
    } else if (s_toy_bonk_ms > 0) {
        next_act = PET_TOY_ACT_FAILED;
    } else if (next_rot == 2 || on_ceil) {
        next_act = PET_TOY_ACT_FAILED;
    } else if (s_toy_vx > 70.0f || (next_rot == 0 && ax_mg > 260)) {
        next_act = PET_TOY_ACT_RUN_RIGHT;
        next_flip = false;
    } else if (s_toy_vx < -70.0f || (next_rot == 0 && ax_mg < -260)) {
        next_act = PET_TOY_ACT_RUN_LEFT;
        next_flip = true;
    } else if ((next_rot == 1 || next_rot == 3) &&
               ((s_toy_vy > 70.0f || s_toy_vy < -70.0f))) {
        next_act = (s_toy_vy > 0) ? PET_TOY_ACT_RUN_RIGHT : PET_TOY_ACT_RUN_LEFT;
        next_flip = (s_toy_vy < 0);
    } else {
        next_act = PET_TOY_ACT_IDLE;
    }

    s_toy_act = next_act;
    bool orient_changed = (next_rot != s_toy_rot90) || (next_flip != s_toy_flip_x);
    s_toy_rot90 = next_rot;
    s_toy_flip_x = next_flip;
    if (orient_changed) {
        toy_render_sprite();
    }

    /* 4. 轻盈呼吸/小跳位移，让桌宠即便静止也显得鲜活 */
    int bob_x = 0, bob_y = 0;
    if (next_act == PET_TOY_ACT_IDLE && (on_floor || on_ceil || on_left || on_right)) {
        int b = (((s_toy_clock_ms / 220) & 1) ? -2 : 0);
        if (next_rot == 0) bob_y = b;
        else if (next_rot == 2) bob_y = -b;
        else if (next_rot == 1) bob_x = b;
        else if (next_rot == 3) bob_x = -b;
    }

    int ix = (int)(TOY_BOX_W / 2.0f + s_toy_px - TOY_CANVAS_SZ / 2.0f) + bob_x;
    int iy = (int)(TOY_BOX_H / 2.0f + s_toy_py - TOY_CANVAS_SZ / 2.0f) + bob_y;
    lv_obj_set_pos(toy_img, ix, iy);

    /* 5. 阴影跟随当前重力贴靠的墙面 */
    if (next_rot == 2) {
        lv_obj_set_size(toy_shadow, 68, 12);
        lv_obj_set_pos(toy_shadow, ix + (TOY_CANVAS_SZ - 68) / 2, 12);
    } else if (next_rot == 1) {
        lv_obj_set_size(toy_shadow, 12, 68);
        lv_obj_set_pos(toy_shadow, TOY_BOX_W - 22, iy + (TOY_CANVAS_SZ - 68) / 2);
    } else if (next_rot == 3) {
        lv_obj_set_size(toy_shadow, 12, 68);
        lv_obj_set_pos(toy_shadow, 10, iy + (TOY_CANVAS_SZ - 68) / 2);
    } else {
        lv_obj_set_size(toy_shadow, 68, 12);
        lv_obj_set_pos(toy_shadow, ix + (TOY_CANVAS_SZ - 68) / 2, TOY_BOX_H - 22);
    }

    /* 6. 状态角标已改为随角色一起旋转的像素风 ! / ?（直接画在画布上，不再用未旋转的 label） */
    if (toy_emote) {
        lv_obj_set_hidden(toy_emote, true);
    }
    static int s_last_emote;
    int cur_emote = (s_toy_dizzy_ms > 0) ? 2 : ((s_toy_bonk_ms > 0 || next_rot == 2) ? 1 : 0);
    if (cur_emote != s_last_emote) {
        s_last_emote = cur_emote;
        toy_render_sprite();
    }
}
