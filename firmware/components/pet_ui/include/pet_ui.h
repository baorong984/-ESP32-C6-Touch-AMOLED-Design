#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"

#define PET_UI_SCREEN_W 480
#define PET_UI_SCREEN_H 480

#define PET_UI_BAR_H 48

/* 桌宠源帧尺寸（主机下发的 RGB565 帧） */
#define PET_UI_FRAME_W 192
#define PET_UI_FRAME_H 208

/* 屏上显示尺寸：源帧 1.375 倍，绘制时由 LVGL 缩放，不额外占用 SRAM。
   留出 ±PET_UI_DRIFT_RANGE 的位移余量，且上下左右都不压到顶栏与状态卡 */
#define PET_UI_PET_SCALE 352 /* 256 = 1.0x */
#define PET_UI_PET_W 264
#define PET_UI_PET_H 286
#define PET_UI_PET_X 108
#define PET_UI_PET_Y 69

#define PET_UI_GRID_X 16
#define PET_UI_GRID_Y 388
#define PET_UI_GRID_H 83
#define PET_UI_COL_W 112
#define PET_UI_CARD_INSET 6

/* 方向位移的最大幅度：pet_guard 每 30s 换一个方向，界面必须留出这么多余量 */
#define PET_UI_DRIFT_RANGE 16

#define PET_UI_LABEL_MAX 40

/* 面板数：0 宠物与会话、1 桥接机资源、2 服务状态 */
#define PET_UI_PANEL_COUNT 3

/* 服务格子：3×3 九宫格，最多 9 个 */
#define PET_UI_SVC_MAX 9
#define PET_UI_SVC_TAG_MAX 3 /* 2 个 ASCII 字符 + 结束符 */
#define PET_UI_SVC_ICON_MAX 8 /* 主机下发的图标 key，最长 7 个字符 */

typedef enum {
    PET_ACTION_IDLE = 0,
    PET_ACTION_RUNNING,
    PET_ACTION_WAITING,
    PET_ACTION_FAILED,
} pet_action_t;

typedef struct {
    char label[PET_UI_LABEL_MAX];
    uint16_t counts[4]; /* error, running, waiting, done */
    bool connected;
    pet_action_t action;
    int64_t epoch;  /* 主机给的 Unix 秒，0 表示没给 */
    int32_t tz_min; /* 相对 UTC 的分钟偏移，用于把 epoch 换算成本地时间 */
} pet_status_t;

/* 面板 1：桥接机资源快照。百分比 0..100 */
typedef struct {
    uint8_t cpu_pct;
    uint8_t cores;
    uint8_t mem_pct;
    uint32_t mem_used_mb;
    uint32_t mem_total_mb;
    bool gpu_ok;
    uint8_t gpu_pct;
    uint32_t vram_used_mb;
    uint32_t vram_total_mb;
    int16_t gpu_temp_c;
    uint16_t gpu_power_w;
} pet_sys_t;

typedef enum {
    PET_SVC_DOWN = 0,
    PET_SVC_UP,
    PET_SVC_DISABLED,
} pet_svc_state_t;

typedef struct {
    char tag[PET_UI_SVC_TAG_MAX];  /* 服务 key 的前 2 个字符，大写 ASCII */
    char icon[PET_UI_SVC_ICON_MAX]; /* 图标 key，空串表示主机没给 */
    uint8_t state;                 /* pet_svc_state_t */
    uint16_t latency_ms;
} pet_svc_item_t;

/* 面板 2：被监控服务。items 里前 count 条有效 */
typedef struct {
    uint8_t up;
    uint8_t total;
    uint8_t count;
    pet_svc_item_t items[PET_UI_SVC_MAX];
} pet_svc_t;

#ifdef __cplusplus
extern "C" {
#endif

/* 全部接口必须在持有 LVGL 锁的情况下调用 */
void pet_ui_init(void);
void pet_ui_set_status(const pet_status_t *st);

/* 防烧屏像素位移：整个界面平移 (dx, dy) 像素并整屏重绘 */
void pet_ui_set_offset(int dx, int dy);

/* 防烧屏方向位移：桌宠与四张状态卡一起平移 (dx, dy) 像素，底板与顶栏不动 */
void pet_ui_set_drift(int dx, int dy);

/* 顶栏与计数标题用该字体（主机下发字形）；传 NULL 保持默认字体 */
void pet_ui_set_font(const lv_font_t *font);

/* 顶栏时间，传 NULL 或空串则隐藏（主机还没给过 epoch 时） */
void pet_ui_set_time(const char *hhmm);

/* 固定文案用到的码点，供设备向主机请求字形 */
size_t pet_ui_fixed_codepoints(uint32_t *out, size_t max);

/* 字形到货后重绘全部文本（文本内容未变时 LVGL 不会自动重绘） */
void pet_ui_invalidate_text(void);

/* rgb565 指向 PET_UI_FRAME_W*PET_UI_FRAME_H 个像素，字节序与面板一致（高位字节在前） */
void pet_ui_show_frame(const uint8_t *rgb565);
void pet_ui_clear_pet(void);

/* 点击桌宠图像的回调（在 LVGL 任务上下文执行），传 NULL 取消 */
void pet_ui_set_click_cb(void (*cb)(void));

/* 皮肤选择回调（顶栏下拉菜单 → 设置 → 点选皮肤，LVGL 任务上下文执行） */
void pet_ui_set_skin_select_cb(void (*cb)(const char *skin_id));

/* 更新当前生效的皮肤名（高亮列表项、结束"推送中"状态） */
void pet_ui_set_current_pet(const char *pet);

/* 主机回 skin.fail：结束"推送中"并提示不可用，当前形象不变 */
void pet_ui_skin_failed(const char *pet);

/* 菜单磁贴动作 */
enum {
    PET_UI_ACT_SETTINGS = 0,
    PET_UI_ACT_BRIGHT,
    PET_UI_ACT_SCREEN_OFF,
    PET_UI_ACT_SYNC,
    PET_UI_ACT_SKIN_NEXT,
    PET_UI_ACT_WAKE,
    PET_UI_ACT_ROTATE,
    PET_UI_ACT_PANEL_NEXT,
};

/* 磁贴点击回调（LVGL 任务上下文），act 取上面 PET_UI_ACT_* */
void pet_ui_set_menu_cb(void (*cb)(int act));

/* 面板切换：idx 越界自动回绕到 [0, PET_UI_PANEL_COUNT) */
void pet_ui_set_panel(int idx);
int pet_ui_panel(void);

/* 面板变化回调（LVGL 任务上下文），设备据此向主机上报当前面板 */
void pet_ui_set_panel_cb(void (*cb)(int idx));

/* 面板 1/2 数据；传 NULL 表示暂无数据或已过期，界面显示占位 */
void pet_ui_set_sys(const pet_sys_t *sys);
void pet_ui_set_svc(const pet_svc_t *svc);

/* 自动旋转开关的磁贴配色（面板首次下拉前调用只记状态，不会崩） */
void pet_ui_set_rotate_state(bool on);

/* 整屏重绘：面板方向/镜像变化后调用，把所有像素按新方向重写一遍 */
void pet_ui_redraw_all(void);

/* 屏幕底部浮层提示（LVGL 任务上下文调用），1.6s 自动消失 */
void pet_ui_toast(const char *text);

/* 息屏遮罩：true 显示全黑可点击唤醒层，false 撤掉 */
void pet_ui_set_screen_off(bool on);

/* 顶栏电池图标+百分比：pct 0..100，0xFF 表示无电池数据显示 "--" */
void pet_ui_set_battery(uint8_t pct, bool charging);

/* 皮肤表（换肤轮换用），idx ∈ [0, pet_ui_skin_count()) */
int pet_ui_skin_count(void);
const char *pet_ui_skin_at(int idx);
const char *pet_ui_current_pet(void);

#ifdef __cplusplus
}
#endif
