#include "pet_anim.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "pet_atlas.h"

static const char *TAG = "pet_anim";

#define FRAME_W 192
#define FRAME_H 208
#define FRAME_BYTES ((size_t)FRAME_W * FRAME_H * 2)
#define DEFAULT_FPS 8
/* 逐键步进：每次按键都要读一帧 Flash 并整块重绘，限速 30 次/秒；积压超过 4 帧就丢弃 */
#define STEP_FPS_MAX 30
#define STEP_PENDING_MAX 4

/* 单帧缓冲（78KB）：读 Flash 时通过 lock 回调与 LVGL 互斥，省下 78KB SRAM */
static uint8_t s_buf[FRAME_BYTES];
static bool (*s_lock_cb)(void);
static void (*s_unlock_cb)(void);
static const pet_atlas_action_t *s_action;
static const pet_atlas_action_t *s_base;
static const char *s_temp_req;
static bool s_temp;
static pet_anim_frame_cb_t s_cb;
static uint16_t s_frame_idx;
static uint16_t s_fps_override;
static uint8_t s_pending_steps;
static uint8_t s_strike_toggle;
static int64_t s_next_due_us;
static int64_t s_step_floor_us;
static bool s_ready;

void pet_anim_set_fps_override(uint16_t fps)
{
    s_fps_override = fps;
}

void pet_anim_advance(uint8_t frames)
{
    uint16_t total = (uint16_t)s_pending_steps + frames;

    s_pending_steps = (uint8_t)(total > STEP_PENDING_MAX ? STEP_PENDING_MAX : total);
    /* 每来一次按键换一只爪子；tick 用这个计数挑拍下帧 */
    s_strike_toggle++;
}

bool pet_anim_strike_left(void)
{
    return (s_strike_toggle % 2) == 0;
}

void pet_anim_set_lock_cb(bool (*lock_cb)(void), void (*unlock_cb)(void))
{
    s_lock_cb = lock_cb;
    s_unlock_cb = unlock_cb;
}

void pet_anim_init(pet_anim_frame_cb_t cb)
{
    const pet_atlas_manifest_t *m = pet_atlas_manifest();

    s_cb = cb;
    s_action = NULL;
    s_base = NULL;
    s_temp_req = NULL;
    s_temp = false;
    s_frame_idx = 0;
    s_next_due_us = 0;
    s_step_floor_us = 0;
    s_pending_steps = 0;
    s_strike_toggle = 0;
    s_ready = false;

    if (!m) {
        return;
    }
    if (m->w != FRAME_W || m->h != FRAME_H) {
        ESP_LOGW(TAG, "atlas %ux%u does not match %dx%d, animation disabled",
                 m->w, m->h, FRAME_W, FRAME_H);
        return;
    }
    s_ready = true;
}

bool pet_anim_ready(void)
{
    return s_ready;
}

uint8_t *pet_anim_buf(void)
{
    return s_buf;
}

void pet_anim_set_action(const char *name)
{
    const pet_atlas_action_t *action = NULL;

    if (s_ready) {
        action = pet_atlas_find_action(name);
        if (!action) {
            ESP_LOGW(TAG, "unknown action '%s', falling back to idle", name);
            action = pet_atlas_find_action("idle");
        }
    }

    s_temp_req = NULL;
    s_temp = false;

    if (action == s_action) {
        s_base = action;
        return;
    }

    s_base = action;
    s_action = action;
    s_frame_idx = 0;
    s_next_due_us = 0;
    s_pending_steps = 0;

    if (s_cb) {
        s_cb(NULL);
    }
}

void pet_anim_play_temp(const char *name)
{
    s_temp_req = name;
}

/* 前进 step 帧：一次性动作播完一轮回到基础动作，循环动作按帧数取模 */
static uint16_t next_index(uint16_t cur, uint16_t step)
{
    uint16_t next = (uint16_t)(cur + step);

    if (next < s_action->count) {
        return next;
    }
    if (s_temp) {
        s_action = s_base;
        s_temp = false;
        return 0;
    }
    return (uint16_t)(next % s_action->count);
}

void pet_anim_tick(void)
{
    if (!s_ready) {
        return;
    }

    /* 处理其他任务投递的临时动作请求 */
    const char *req = s_temp_req;
    if (req) {
        s_temp_req = NULL;
        const pet_atlas_action_t *action = pet_atlas_find_action(req);
        if (action && action != s_action) {
            s_action = action;
            s_temp = true;
            s_frame_idx = 0;
            s_next_due_us = 0;
        }
    }

    if (!s_action || s_action->count == 0) {
        return;
    }

    int64_t now = esp_timer_get_time();
    bool forced = s_pending_steps > 0;
    if (forced ? (now < s_step_floor_us) : (now < s_next_due_us)) {
        return;
    }

    if (s_lock_cb && !s_lock_cb()) {
        return;
    }

    uint16_t step = forced ? s_pending_steps : 1;
    s_pending_steps = 0;

    /* 逐键步进先跳帧再渲染：按键到画面不等下一次 tick */
    if (forced) {
        uint16_t strikes = (uint16_t)((s_action->count + 1) / 2);

        if (strikes > 1) {
            /* 逐键固定落在拍下帧（偶数帧）：时间驱动的单帧步进会把帧号奇偶打乱，
               只靠 +2 挡不住；左右交替由 pet_anim_advance 的计数决定 */
            s_frame_idx = (uint16_t)((s_strike_toggle % strikes) * 2);
        } else {
            s_frame_idx = next_index(s_frame_idx, step);
        }
        if (!s_action || s_action->count == 0) {
            if (s_unlock_cb) {
                s_unlock_cb();
            }
            return;
        }
    }

    uint16_t index = (uint16_t)(s_action->first + s_frame_idx);

    esp_err_t err = pet_atlas_read_frame(index, s_buf, FRAME_BYTES);
    if (s_unlock_cb) {
        s_unlock_cb();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "failed to read frame %u", index);
        s_ready = false;
        return;
    }

    if (!forced) {
        s_frame_idx = next_index(s_frame_idx, 1);
    }

    uint32_t fps = s_fps_override ? s_fps_override
                                  : (s_action->fps ? s_action->fps : DEFAULT_FPS);
    s_next_due_us = now + (int64_t)(1000000 / fps);
    s_step_floor_us = now + (int64_t)(1000000 / STEP_FPS_MAX);

    if (s_cb) {
        s_cb(s_buf);
    }
}
