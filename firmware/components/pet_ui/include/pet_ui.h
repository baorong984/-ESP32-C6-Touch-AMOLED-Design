#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"

#define PET_UI_SCREEN_W 480
#define PET_UI_SCREEN_H 480

#define PET_UI_BAR_H 48
#define PET_UI_PET_X 144
#define PET_UI_PET_Y 56
#define PET_UI_PET_W 192
#define PET_UI_PET_H 208
#define PET_UI_GRID_Y 280
#define PET_UI_GRID_H 200
#define PET_UI_COL_W 120

#define PET_UI_LABEL_MAX 40

typedef struct {
    char label[PET_UI_LABEL_MAX];
    uint16_t counts[4]; /* error, running, waiting, done */
    uint8_t services_up;
    uint8_t services_total;
    bool services_ok;
    bool connected;
} pet_status_t;

#ifdef __cplusplus
extern "C" {
#endif

/* 全部接口必须在持有 LVGL 锁的情况下调用 */
void pet_ui_init(void);
void pet_ui_set_status(const pet_status_t *st);

/* 顶栏与计数标题用该字体（主机下发字形）；传 NULL 保持默认字体 */
void pet_ui_set_font(const lv_font_t *font);

/* 固定文案用到的码点，供设备向主机请求字形 */
size_t pet_ui_fixed_codepoints(uint32_t *out, size_t max);

/* 字形到货后重绘全部文本（文本内容未变时 LVGL 不会自动重绘） */
void pet_ui_invalidate_text(void);

/* rgb565 指向 PET_UI_PET_W*PET_UI_PET_H 个像素，字节序与面板一致（高位字节在前） */
void pet_ui_show_frame(const uint8_t *rgb565);
void pet_ui_clear_pet(void);

#ifdef __cplusplus
}
#endif
