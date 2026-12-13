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

/* 点击桌宠图像的回调（在 LVGL 任务上下文执行），传 NULL 取消 */
void pet_ui_set_click_cb(void (*cb)(void));

/* 皮肤选择回调（顶栏下拉菜单 → 设置 → 点选皮肤，LVGL 任务上下文执行） */
void pet_ui_set_skin_select_cb(void (*cb)(const char *skin_id));

/* 更新当前生效的皮肤名（高亮列表项、结束"推送中"状态） */
void pet_ui_set_current_pet(const char *pet);

/* 菜单磁贴动作 */
enum {
    PET_UI_ACT_SETTINGS = 0,
    PET_UI_ACT_FEED,
    PET_UI_ACT_BRIGHT,
    PET_UI_ACT_SCREEN_OFF,
    PET_UI_ACT_SYNC,
    PET_UI_ACT_SKIN_NEXT,
    PET_UI_ACT_WAKE,
};

/* 磁贴点击回调（LVGL 任务上下文），act 取上面 PET_UI_ACT_* */
void pet_ui_set_menu_cb(void (*cb)(int act));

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
