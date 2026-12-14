#pragma once

#include <stdbool.h>
#include <stdint.h>

/* rgb565 为 NULL 表示清空桌宠区（动作切换时避免残影） */
typedef void (*pet_anim_frame_cb_t)(const uint8_t *rgb565);

#ifdef __cplusplus
extern "C" {
#endif

void pet_anim_init(pet_anim_frame_cb_t cb);
bool pet_anim_ready(void);
void pet_anim_set_action(const char *name);
/* 请求播放一次性动作，播完一轮自动回到当前基础动作；
   仅投递请求（name 需为常驻字符串），可在 LVGL 任务上下文调用 */
void pet_anim_play_temp(const char *name);
void pet_anim_tick(void);

#ifdef __cplusplus
}
#endif
