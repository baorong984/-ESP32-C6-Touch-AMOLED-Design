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

/* 屏上显示尺寸：源帧 1.5 倍，绘制时由 LVGL 缩放，不额外占用 SRAM */
#define PET_UI_PET_SCALE 384 /* 256 = 1.0x */
#define PET_UI_PET_W 288
#define PET_UI_PET_H 312
#define PET_UI_PET_X 96
#define PET_UI_PET_Y 56

#define PET_UI_GRID_Y 376
#define PET_UI_GRID_H 104
#define PET_UI_COL_W 120
#define PET_UI_CARD_INSET 6

#define PET_UI_LABEL_MAX 40

typedef enum {
    PET_ACTION_IDLE = 0,
    PET_ACTION_RUNNING,
    PET_ACTION_WAITING,
    PET_ACTION_FAILED,
} pet_action_t;

typedef struct {
    char label[PET_UI_LABEL_MAX];
    uint16_t counts[4]; /* error, running, waiting, done */
    uint8_t services_up;
    uint8_t services_total;
    bool services_ok;
    bool connected;
    pet_action_t action;
    int64_t epoch;  /* 主机给的 Unix 秒，0 表示没给 */
    int32_t tz_min; /* 相对 UTC 的分钟偏移，用于把 epoch 换算成本地时间 */
} pet_status_t;

typedef void (*pet_ui_touch_cb_t)(bool on_pet);

#ifdef __cplusplus
extern "C" {
#endif

/* 全部接口必须在持有 LVGL 锁的情况下调用 */
void pet_ui_init(void);
void pet_ui_set_status(const pet_status_t *st);

/* 按下屏幕时回调；on_pet 表示落点是否在桌宠显示区内 */
void pet_ui_set_touch_cb(pet_ui_touch_cb_t cb);

/* 防烧屏像素位移：整个界面平移 (dx, dy) 像素并整屏重绘 */
void pet_ui_set_offset(int dx, int dy);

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

#ifdef __cplusplus
}
#endif
