#pragma once

#include <stdbool.h>
#include <stdint.h>

/* 像素位移：每 60s 换一个位置，5x5 共 25 个位置循环 */
#define PET_GUARD_SHIFT_INTERVAL_MS 60000
#define PET_GUARD_SHIFT_STEPS 5
#define PET_GUARD_SHIFT_RANGE 2 /* 位移范围 -2..+2 px */

/* 方向位移：每 30s 换一个方向段（上下 → 下上 → 左右 → 右左），段内一次往返 */
#define PET_GUARD_DRIFT_INTERVAL_MS 30000
#define PET_GUARD_DRIFT_RANGE 16
#define PET_GUARD_DRIFT_DIRS 4

/* 空闲（主机在线但没有新状态） */
#define PET_GUARD_IDLE_DIM_MS 300000  /* 5min 降亮 */
#define PET_GUARD_IDLE_OFF_MS 1800000 /* 30min 熄屏 */

/* 断连（超过 30s 没收到有效 state） */
#define PET_GUARD_LINK_DIM_MS 30000  /* 30s 降亮 */
#define PET_GUARD_LINK_OFF_MS 300000 /* 5min 熄屏 */

#define PET_GUARD_BRIGHTNESS_ACTIVE 100
#define PET_GUARD_BRIGHTNESS_DIM 30

typedef enum {
    PET_GUARD_ACTIVE = 0,
    PET_GUARD_DIM,
    PET_GUARD_OFF,
} pet_guard_level_t;

typedef struct {
    void (*set_brightness)(uint8_t percent);
    void (*set_display_on)(bool on);
    /* 整个界面平移 (dx, dy) 像素并做一次全屏重绘 */
    void (*set_offset)(int dx, int dy);
    /* 桌宠与状态卡平移 (dx, dy) 像素，方向按 PET_GUARD_DRIFT_INTERVAL_MS 轮换 */
    void (*set_drift)(int dx, int dy);
} pet_guard_ops_t;

#ifdef __cplusplus
extern "C" {
#endif

void pet_guard_init(const pet_guard_ops_t *ops);

/* 状态变化 / 触摸 / 按键：重置空闲计时，必要时唤醒屏幕 */
void pet_guard_activity(void);

/* linked 表示最近 30s 内收到过有效 state；now_ms 单调递增 */
void pet_guard_tick(int64_t now_ms, bool linked);

pet_guard_level_t pet_guard_level(void);

/* 累计亮屏时长（秒），用于估算面板老化 */
uint32_t pet_guard_on_seconds(void);

#ifdef __cplusplus
}
#endif
