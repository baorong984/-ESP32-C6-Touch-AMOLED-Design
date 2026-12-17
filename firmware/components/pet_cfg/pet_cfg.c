#include "pet_cfg.h"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "pet_cfg";

#define CFG_NS "pet_cfg"
#define CFG_KEY "blob"
#define CFG_MAGIC 0x50434647U /* "PCFG" */
#define CFG_VER 1U

typedef struct {
    uint32_t magic;
    uint32_t ver;
    pet_cfg_t data;
} cfg_blob_t;

static pet_cfg_t s_cfg;
static bool s_nvs_ok;

static void set_defaults(pet_cfg_t *c)
{
    memset(c, 0, sizeof(*c));
    c->bl_idx = 0;
    c->rot = 0;
    c->panel = 0;
    c->mute = false;
    c->vol = 70;
    c->imu_gestures = true;
    c->cycle = false;
    c->pomo_work_min = 25;
    c->pomo_break_min = 5;
    c->tz_min = 480; /* 默认东八区 */
}

static void clamp_cfg(pet_cfg_t *c)
{
    if (c->bl_idx > 2) {
        c->bl_idx = 0;
    }
    if (c->rot > 3) {
        c->rot = 0;
    }
    if (c->panel > 3) {
        c->panel = 0;
    }
    if (c->vol > 100) {
        c->vol = 70;
    }
    if (c->pomo_work_min < 1 || c->pomo_work_min > 90) {
        c->pomo_work_min = 25;
    }
    if (c->pomo_break_min < 1 || c->pomo_break_min > 30) {
        c->pomo_break_min = 5;
    }
    if (c->tz_min < -720 || c->tz_min > 840) {
        c->tz_min = 480;
    }
}

void pet_cfg_init(void)
{
    set_defaults(&s_cfg);

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "nvs erase & reinit (%s)", esp_err_to_name(err));
        if (nvs_flash_erase() == ESP_OK) {
            err = nvs_flash_init();
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_flash_init failed: %s", esp_err_to_name(err));
        return;
    }
    s_nvs_ok = true;

    nvs_handle_t h;
    if (nvs_open(CFG_NS, NVS_READONLY, &h) != ESP_OK) {
        ESP_LOGI(TAG, "no saved cfg, using defaults");
        return;
    }

    cfg_blob_t blob;
    size_t len = sizeof(blob);
    err = nvs_get_blob(h, CFG_KEY, &blob, &len);
    nvs_close(h);

    if (err == ESP_OK && len == sizeof(blob) &&
        blob.magic == CFG_MAGIC && blob.ver == CFG_VER) {
        s_cfg = blob.data;
        clamp_cfg(&s_cfg);
        ESP_LOGI(TAG, "loaded: bl=%u rot=%u panel=%u mute=%d vol=%u tz=%ld",
                 s_cfg.bl_idx, s_cfg.rot, s_cfg.panel,
                 (int)s_cfg.mute, s_cfg.vol, (long)s_cfg.tz_min);
    } else {
        ESP_LOGI(TAG, "cfg invalid/empty, using defaults");
    }
}

const pet_cfg_t *pet_cfg_get(void)
{
    return &s_cfg;
}

void pet_cfg_save(const pet_cfg_t *cfg)
{
    if (!cfg) {
        return;
    }
    pet_cfg_t next = *cfg;
    clamp_cfg(&next);
    if (memcmp(&next, &s_cfg, sizeof(s_cfg)) == 0) {
        return;
    }
    s_cfg = next;

    if (!s_nvs_ok) {
        return;
    }
    nvs_handle_t h;
    if (nvs_open(CFG_NS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGW(TAG, "nvs_open write failed");
        return;
    }
    cfg_blob_t blob = {
        .magic = CFG_MAGIC,
        .ver = CFG_VER,
        .data = s_cfg,
    };
    esp_err_t err = nvs_set_blob(h, CFG_KEY, &blob, sizeof(blob));
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs save failed: %s", esp_err_to_name(err));
    }
}
