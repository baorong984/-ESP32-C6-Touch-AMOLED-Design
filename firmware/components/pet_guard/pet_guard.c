#include "pet_guard.h"

static pet_guard_ops_t s_ops;
static pet_guard_level_t s_level = PET_GUARD_ACTIVE;

static int64_t s_last_activity_ms;
static int64_t s_link_lost_ms;
static int64_t s_last_shift_ms;
static int64_t s_last_tick_ms;
static int64_t s_on_ms;
static int64_t s_layout_start_ms;
static uint8_t s_shift_index;
static uint8_t s_layout_index;
static bool s_started;
static bool s_was_linked = true;
static bool s_on_battery;
static bool s_keep_awake;
static volatile bool s_activity_pending; /* 可能来自 LVGL 任务 */

static void apply_level(pet_guard_level_t level)
{
    s_level = level;

    switch (level) {
    case PET_GUARD_ACTIVE:
        if (s_ops.set_display_on) {
            s_ops.set_display_on(true);
        }
        if (s_ops.set_brightness) {
            s_ops.set_brightness(PET_GUARD_BRIGHTNESS_ACTIVE);
        }
        break;
    case PET_GUARD_DIM:
        if (s_ops.set_display_on) {
            s_ops.set_display_on(true);
        }
        if (s_ops.set_brightness) {
            s_ops.set_brightness(PET_GUARD_BRIGHTNESS_DIM);
        }
        break;
    case PET_GUARD_OFF:
        if (s_ops.set_display_on) {
            s_ops.set_display_on(false);
        }
        break;
    }
}

void pet_guard_init(const pet_guard_ops_t *ops)
{
    s_ops = ops ? *ops : (pet_guard_ops_t){0};
    s_level = PET_GUARD_ACTIVE;
    s_last_activity_ms = 0;
    s_link_lost_ms = 0;
    s_last_shift_ms = 0;
    s_last_tick_ms = 0;
    s_on_ms = 0;
    s_layout_start_ms = 0;
    s_shift_index = 0;
    s_layout_index = 0;
    s_started = false;
    s_was_linked = true;
    s_on_battery = false;
    s_keep_awake = false;
    s_activity_pending = false;

    apply_level(PET_GUARD_ACTIVE);
}

void pet_guard_set_battery_mode(bool on_battery)
{
    s_on_battery = on_battery;
}

void pet_guard_set_keep_awake(bool on)
{
    s_keep_awake = on;
    if (on) {
        s_activity_pending = true;
    }
}

void pet_guard_activity(void)
{
    s_activity_pending = true;
}

void pet_guard_tick(int64_t now_ms, bool linked)
{
    pet_guard_level_t level;
    int64_t dim_at;
    int64_t off_at;

    if (!s_started) {
        s_started = true;
        s_last_activity_ms = now_ms;
        s_last_shift_ms = now_ms;
        s_last_tick_ms = now_ms;
        s_layout_start_ms = now_ms;
        s_was_linked = linked;
        if (!linked) {
            s_link_lost_ms = now_ms;
        }
    }

    if (s_activity_pending) {
        s_activity_pending = false;
        s_last_activity_ms = now_ms;
    }

    if (linked != s_was_linked) {
        s_was_linked = linked;
        if (linked) {
            s_last_activity_ms = now_ms;
        } else {
            s_link_lost_ms = now_ms;
        }
    }

    if (s_level != PET_GUARD_OFF && now_ms > s_last_tick_ms) {
        s_on_ms += now_ms - s_last_tick_ms;
    }
    s_last_tick_ms = now_ms;

    if (s_on_battery) {
        /* 电池模式：按活动计时 1min 降亮、3min 熄屏（棱镜开时同样生效） */
        dim_at = s_last_activity_ms + PET_GUARD_BATT_DIM_MS;
        off_at = s_last_activity_ms + PET_GUARD_BATT_OFF_MS;
        level = PET_GUARD_ACTIVE;
        if (now_ms >= off_at) {
            level = PET_GUARD_OFF;
        } else if (now_ms >= dim_at) {
            level = PET_GUARD_DIM;
        }
    } else if (s_keep_awake || linked) {
        /* 插线且（已桥接 或 棱镜模式）：常亮展示（防烧屏靠像素位移/布局轮换），仅手动按键息屏 */
        level = PET_GUARD_ACTIVE;
    } else {
        /* 插线但未桥接：不降亮；按最后操作/断连时间 10s 自动熄屏；
           触摸或按键亮屏会刷新 s_last_activity_ms 重新给 10s 窗口 */
        int64_t ref = s_last_activity_ms > s_link_lost_ms
                          ? s_last_activity_ms
                          : s_link_lost_ms;
        level = (now_ms >= ref + PET_GUARD_LINK_OFF_MS)
                    ? PET_GUARD_OFF
                    : PET_GUARD_ACTIVE;
    }
    if (level != s_level) {
        apply_level(level);
    }

    /* 熄屏时位移没有意义，醒来后重新计时 */
    if (s_level != PET_GUARD_OFF &&
        now_ms - s_last_shift_ms >= PET_GUARD_SHIFT_INTERVAL_MS) {
        int steps = PET_GUARD_SHIFT_STEPS;

        s_last_shift_ms = now_ms;
        s_shift_index = (uint8_t)((s_shift_index + 1) % (steps * steps));
        if (s_ops.set_offset) {
            s_ops.set_offset((s_shift_index % steps) - PET_GUARD_SHIFT_RANGE,
                             (s_shift_index / steps) - PET_GUARD_SHIFT_RANGE);
        }
    }

    /* 布局轮换：每分钟换一个布局，四个布局循环 */
    if (s_level != PET_GUARD_OFF &&
        now_ms - s_layout_start_ms >= PET_GUARD_LAYOUT_INTERVAL_MS) {
        int64_t segs = (now_ms - s_layout_start_ms) /
                       PET_GUARD_LAYOUT_INTERVAL_MS;

        s_layout_start_ms += segs * PET_GUARD_LAYOUT_INTERVAL_MS;
        s_layout_index = (uint8_t)((s_layout_index + segs) %
                                   PET_GUARD_LAYOUT_COUNT);
        if (s_ops.set_layout) {
            s_ops.set_layout(s_layout_index);
        }
    }
}

pet_guard_level_t pet_guard_level(void)
{
    return s_level;
}

uint32_t pet_guard_on_seconds(void)
{
    return (uint32_t)(s_on_ms / 1000);
}
