#pragma once

#include <stdbool.h>
#include <stdint.h>

/* 像素位移：每 60s 换一个位置，5x5 共 25 个位置循环 */
#define PET_GUARD_SHIFT_INTERVAL_MS 60000
#define PET_GUARD_SHIFT_STEPS 5
#define PET_GUARD_SHIFT_RANGE 2 /* 位移范围 -2..+2 px */

/* 布局轮换：每 60s 换一个布局（桌宠区与四张状态卡整体换位置），四个布局循环 */
#define PET_GUARD_LAYOUT_INTERVAL_MS 60000
#define PET_GUARD_LAYOUT_COUNT 4

/* 空闲（主机在线但没有新状态） */
#define PET_GUARD_IDLE_DIM_MS 300000  /* 5min 降亮 */
#define PET_GUARD_IDLE_OFF_MS 1800000 /* 30min 熄屏 */

/* 插线未桥接（超过 30s 没收到有效 state）：不降亮，10s 无操作自动熄屏 */
#define PET_GUARD_LINK_OFF_MS 10000 /* 10s 熄屏 */

/* 纯电池供电节能阈值（拔线模式） */
#define PET_GUARD_BATT_DIM_MS 60000  /* 1min 降亮 */
#define PET_GUARD_BATT_OFF_MS 180000 /* 3min 熄屏 */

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
    /* 切换布局：idx ∈ [0, PET_GUARD_LAYOUT_COUNT)，每 PET_GUARD_LAYOUT_INTERVAL_MS 轮换 */
    void (*set_layout)(int idx);
} pet_guard_ops_t;

#ifdef __cplusplus
extern "C" {
#endif

void pet_guard_init(const pet_guard_ops_t *ops);

/* 状态变化 / 触摸 / 按键：重置空闲计时，必要时唤醒屏幕 */
void pet_guard_activity(void);

/* 切换纯电池节能模式（true 时按电池空闲阈值降亮/熄屏，优先按活动计时） */
void pet_guard_set_battery_mode(bool on_battery);

/* 常亮锁（棱镜模式）：true 时插线状态下屏蔽未桥接 10s 自动息屏，电池模式仍执行 1min 降亮 / 3min 息屏 */
void pet_guard_set_keep_awake(bool on);

/* linked 表示最近 30s 内收到过有效 state；now_ms 单调递增 */
void pet_guard_tick(int64_t now_ms, bool linked);

pet_guard_level_t pet_guard_level(void);

/* 累计亮屏时长（秒），用于估算面板老化 */
uint32_t pet_guard_on_seconds(void);

#ifdef __cplusplus
}
#endif
