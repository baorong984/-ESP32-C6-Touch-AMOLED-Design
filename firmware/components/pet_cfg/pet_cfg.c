#include "pet_cfg.h"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "pet_cfg";

#define CFG_NS "pet_cfg"
#define CFG_KEY "blob"
#define CFG_MAGIC 0x50434647U /* "PCFG" */
#define CFG_VER 2U

/* 兼容旧版 v1 结构体，升级固件时平滑迁移旋转/亮度/音量/时区等历史设置 */
typedef struct {
    uint8_t bl_idx;
    uint8_t rot;
    uint8_t panel;
    bool mute;
    uint8_t vol;
    bool imu_gestures;
    bool cycle;
    uint8_t pomo_work_min;
    uint8_t pomo_break_min;
    int32_t tz_min;
} pet_cfg_v1_t;

typedef struct {
    uint32_t magic;
    uint32_t ver;
    pet_cfg_v1_t data;
} cfg_blob_v1_t;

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
    c->vol = 75;
    c->imu_gestures = true;
    c->cycle = false;
    c->prism_mirror = 0;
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
    if (c->panel > 4) {
        c->panel = 0;
    }
    if (c->prism_mirror > 3) {
        c->prism_mirror = 0;
    }
    if (c->vol > 100) {
        c->vol = 75;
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

    if (err == ESP_OK && len == sizeof(blob) &&
        blob.magic == CFG_MAGIC && blob.ver == CFG_VER) {
        nvs_close(h);
        s_cfg = blob.data;
        clamp_cfg(&s_cfg);
        ESP_LOGI(TAG, "loaded v2: bl=%u rot=%u panel=%u mute=%d vol=%u mir=%u tz=%ld",
                 s_cfg.bl_idx, s_cfg.rot, s_cfg.panel,
                 (int)s_cfg.mute, s_cfg.vol, s_cfg.prism_mirror, (long)s_cfg.tz_min);
        return;
    }

    /* 尝试迁移旧版 v1 配置，避免固件升级后丢失旋转角度/亮度/音量等设置 */
    cfg_blob_v1_t v1;
    size_t len_v1 = sizeof(v1);
    err = nvs_get_blob(h, CFG_KEY, &v1, &len_v1);
    nvs_close(h);

    if (err == ESP_OK && len_v1 == sizeof(v1) &&
        v1.magic == CFG_MAGIC && v1.ver == 1U) {
        pet_cfg_t migrated;
        set_defaults(&migrated);
        migrated.bl_idx = v1.data.bl_idx;
        migrated.rot = v1.data.rot;
        migrated.panel = v1.data.panel;
        migrated.mute = v1.data.mute;
        migrated.vol = v1.data.vol;
        migrated.imu_gestures = v1.data.imu_gestures;
        migrated.cycle = v1.data.cycle;
        migrated.pomo_work_min = v1.data.pomo_work_min;
        migrated.pomo_break_min = v1.data.pomo_break_min;
        migrated.tz_min = v1.data.tz_min;
        migrated.prism_mirror = 0;
        clamp_cfg(&migrated);
        ESP_LOGI(TAG, "migrated v1->v2: bl=%u rot=%u panel=%u mute=%d vol=%u tz=%ld",
                 migrated.bl_idx, migrated.rot, migrated.panel,
                 (int)migrated.mute, migrated.vol, (long)migrated.tz_min);
        pet_cfg_save(&migrated);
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

#define META_KEY "meta"
#define META_MAGIC 0x504D4554U /* "PMET" */

bool pet_cfg_load_meta(void *out, size_t len)
{
    if (!s_nvs_ok || !out || len == 0) {
        return false;
    }
    nvs_handle_t h;
    if (nvs_open(CFG_NS, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t stored = 0;
    esp_err_t err = nvs_get_blob(h, META_KEY, NULL, &stored);
    if (err != ESP_OK || stored != sizeof(uint32_t) + len) {
        nvs_close(h);
        return false;
    }
    uint8_t buf[sizeof(uint32_t) + 128];
    if (stored > sizeof(buf)) {
        nvs_close(h);
        return false;
    }
    err = nvs_get_blob(h, META_KEY, buf, &stored);
    nvs_close(h);
    if (err != ESP_OK) {
        return false;
    }
    uint32_t magic = 0;
    memcpy(&magic, buf, sizeof(magic));
    if (magic != META_MAGIC) {
        return false;
    }
    memcpy(out, buf + sizeof(magic), len);
    return true;
}

void pet_cfg_save_meta(const void *data, size_t len)
{
    if (!s_nvs_ok || !data || len == 0 || sizeof(uint32_t) + len > 132) {
        return;
    }
    uint8_t buf[sizeof(uint32_t) + 128];
    uint32_t magic = META_MAGIC;
    memcpy(buf, &magic, sizeof(magic));
    memcpy(buf + sizeof(magic), data, len);

    nvs_handle_t h;
    if (nvs_open(CFG_NS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGW(TAG, "nvs_open meta write failed");
        return;
    }
    esp_err_t err = nvs_set_blob(h, META_KEY, buf, sizeof(magic) + len);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs meta save failed: %s", esp_err_to_name(err));
    }
}
