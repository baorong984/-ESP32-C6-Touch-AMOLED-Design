#pragma once

#include <stdbool.h>
#include <stdint.h>

/* rgb565 为 NULL 表示清空桌宠区（动作切换时避免残影） */
typedef void (*pet_anim_frame_cb_t)(const uint8_t *rgb565);

#ifdef __cplusplus
extern "C" {
#endif

void pet_anim_init(pet_anim_frame_cb_t cb);
/* 单缓冲读帧期间的互斥回调（防止 LVGL 渲染与 Flash 读帧并发踩缓冲） */
void pet_anim_set_lock_cb(bool (*lock_cb)(void), void (*unlock_cb)(void));
bool pet_anim_ready(void);
void pet_anim_set_action(const char *name);
/* 请求播放一次性动作，播完一轮自动回到当前基础动作；
   仅投递请求（name 需为常驻字符串），可在 LVGL 任务上下文调用 */
void pet_anim_play_temp(const char *name);
/* 临时覆盖动画帧率（0 表示恢复图集默认 fps），用于打字手速联动 */
void pet_anim_set_fps_override(uint16_t fps);
/* 逐键步进：下一次 tick 立刻渲染拍下帧（偶数帧）并与上一次左右交替；
   限速 30 次/秒，积压封顶 4 帧 */
void pet_anim_advance(uint8_t frames);
/* 最近一次 pet_anim_advance 决定落在哪只爪子：true = 左爪（拍下帧的第一帧） */
bool pet_anim_strike_left(void);
void pet_anim_tick(void);

/* 复用单帧缓冲（78KB）：供离线重力玩具模式从 Flash 读取真实桌宠帧降采样，零额外静态 RAM */
uint8_t *pet_anim_buf(void);

#ifdef __cplusplus
}
#endif
