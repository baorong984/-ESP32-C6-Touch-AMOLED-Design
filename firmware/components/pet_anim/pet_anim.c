#include "pet_anim.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "pet_atlas.h"

static const char *TAG = "pet_anim";

#define FRAME_W 192
#define FRAME_H 208
#define FRAME_BYTES ((size_t)FRAME_W * FRAME_H * 2)
#define DEFAULT_FPS 8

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
static int64_t s_next_due_us;
static bool s_ready;

void pet_anim_set_fps_override(uint16_t fps)
{
    s_fps_override = fps;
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

    if (s_cb) {
        s_cb(NULL);
    }
}

void pet_anim_play_temp(const char *name)
{
    s_temp_req = name;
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
    if (now < s_next_due_us) {
        return;
    }

    uint16_t index = (uint16_t)(s_action->first + s_frame_idx);

    if (s_lock_cb && !s_lock_cb()) {
        return;
    }
    esp_err_t err = pet_atlas_read_frame(index, s_buf, FRAME_BYTES);
    if (s_unlock_cb) {
        s_unlock_cb();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "failed to read frame %u", index);
        s_ready = false;
        return;
    }

    uint16_t next = (uint16_t)(s_frame_idx + 1);
    if (next >= s_action->count) {
        if (s_temp) {
            /* 一次性动作播完一轮，回到基础动作 */
            s_action = s_base;
            s_temp = false;
        }
        next = 0;
    }
    s_frame_idx = next;

    uint32_t fps = s_fps_override ? s_fps_override
                                  : (s_action->fps ? s_action->fps : DEFAULT_FPS);
    s_next_due_us = now + (int64_t)(1000000 / fps);

    if (s_cb) {
        s_cb(s_buf);
    }
}
