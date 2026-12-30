#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SCENE_FISH = 0,      /* 赛博鱼缸 */
    SCENE_TREE = 1,      /* 赛博圣诞树 */
    SCENE_FIREWORKS = 2, /* 赛博烟花 */
    SCENE_CLOCK = 3,     /* 赛博时钟（离线 RTC） */
    SCENE_RAIN = 4,      /* 数字雨 / 霓虹粒子星云 */
    SCENE_COUNT = 5,
} prism_scene_t;

/* 全部接口须在持有 LVGL 锁的情况下调用 */

void prism_ui_init(bool mirror_on, uint8_t bri_idx);
void prism_ui_set_scene(prism_scene_t scene);
void prism_ui_next_scene(void);
prism_scene_t prism_ui_scene(void);

/* 驱动当前场景动画与交互（约 18~20fps） */
void prism_ui_step(uint32_t dt_ms, int16_t tilt_x_mg, int16_t tilt_y_mg, bool shake);

/* 更新离线时钟显示（hh 0..23, mm 0..59, ss 0..59） */
void prism_ui_set_time(uint8_t hh, uint8_t mm, uint8_t ss);

/* 更新镜像/亮度按钮高亮显示 */
void prism_ui_set_mirror_state(bool mirror_on);
void prism_ui_set_bri_state(uint8_t bri_idx);

/* 注册控制回调（在 LVGL 任务上下文执行） */
void prism_ui_set_mirror_cb(void (*cb)(void));
void prism_ui_set_bri_cb(void (*cb)(void));
void prism_ui_set_rot_cb(void (*cb)(void));
void prism_ui_set_rot_state(int rot);

#ifdef __cplusplus
}
#endif
