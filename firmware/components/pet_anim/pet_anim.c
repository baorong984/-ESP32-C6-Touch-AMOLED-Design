#include "pet_anim.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "pet_atlas.h"

static const char *TAG = "pet_anim";

#define FRAME_W 192
#define FRAME_H 208
#define FRAME_BYTES ((size_t)FRAME_W * FRAME_H * 2)
#define DEFAULT_FPS 8

static uint8_t s_buf[2][FRAME_BYTES];
static uint8_t s_front;
static const pet_atlas_action_t *s_action;
static pet_anim_frame_cb_t s_cb;
static uint16_t s_frame_idx;
static int64_t s_next_due_us;
static bool s_ready;

void pet_anim_init(pet_anim_frame_cb_t cb)
{
    const pet_atlas_manifest_t *m = pet_atlas_manifest();

    s_cb = cb;
    s_action = NULL;
    s_frame_idx = 0;
    s_next_due_us = 0;
    s_front = 0;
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

    if (action == s_action) {
        return;
    }

    s_action = action;
    s_frame_idx = 0;
    s_next_due_us = 0;

    if (s_cb) {
        s_cb(NULL);
    }
}

void pet_anim_tick(void)
{
    if (!s_ready || !s_action || s_action->count == 0) {
        return;
    }

    int64_t now = esp_timer_get_time();
    if (now < s_next_due_us) {
        return;
    }

    uint16_t index = (uint16_t)(s_action->first + s_frame_idx);
    uint8_t back = s_front ^ 1;

    if (pet_atlas_read_frame(index, s_buf[back], FRAME_BYTES) != ESP_OK) {
        ESP_LOGE(TAG, "failed to read frame %u", index);
        s_ready = false;
        return;
    }

    s_front = back;
    s_frame_idx = (uint16_t)((s_frame_idx + 1) % s_action->count);

    uint32_t fps = s_action->fps ? s_action->fps : DEFAULT_FPS;
    s_next_due_us = now + (int64_t)(1000000 / fps);

    if (s_cb) {
        s_cb(s_buf[s_front]);
    }
}
