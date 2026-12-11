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

/* 状态决定的动作；一次性动作播放期间不会打断它 */
void pet_anim_set_action(const char *name);

/* 临时播完一次指定动作后回到状态动作；图集里没有该动作时返回 false */
bool pet_anim_play_once(const char *name);

void pet_anim_tick(void);

#ifdef __cplusplus
}
#endif
