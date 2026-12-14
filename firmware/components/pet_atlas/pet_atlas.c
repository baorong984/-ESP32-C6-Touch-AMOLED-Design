#include "pet_atlas.h"

#include <string.h>

#include "esp_log.h"
#include "esp_partition.h"
#include "pet_crc.h"

static const char *TAG = "pet_atlas";

#define PARTITION_NAME "pet"
#define PARTITION_SUBTYPE 0x40
#define DEFAULT_W 192
#define DEFAULT_H 208

static const esp_partition_t *s_part;
static pet_atlas_manifest_t s_manifest;
static pet_atlas_manifest_t s_pending;
static bool s_valid;
static bool s_uploading;

static size_t frame_size_of(uint16_t w, uint16_t h)
{
    return (size_t)w * h * 2;
}

static bool manifest_sane(const pet_atlas_manifest_t *m)
{
    if (m->magic != PET_ATLAS_MAGIC || m->version != PET_ATLAS_VERSION) {
        return false;
    }
    if (m->w == 0 || m->h == 0 || m->frames == 0) {
        return false;
    }
    if (m->action_count > PET_ATLAS_MAX_ACTIONS) {
        return false;
    }
    if (!s_part) {
        return false;
    }
    size_t need = frame_size_of(m->w, m->h) * m->frames;
    return need <= s_part->size - PET_ATLAS_MANIFEST_SIZE;
}

esp_err_t pet_atlas_init(void)
{
    s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                      PARTITION_SUBTYPE, PARTITION_NAME);
    if (!s_part) {
        ESP_LOGE(TAG, "partition '%s' not found", PARTITION_NAME);
        return ESP_ERR_NOT_FOUND;
    }

    esp_err_t err = esp_partition_read(s_part, 0, &s_manifest, sizeof(s_manifest));
    if (err != ESP_OK) {
        return err;
    }

    s_valid = manifest_sane(&s_manifest);
    if (s_valid) {
        ESP_LOGI(TAG, "atlas loaded: pet=%s %ux%u frames=%u actions=%u",
                 s_manifest.pet, s_manifest.w, s_manifest.h, s_manifest.frames,
                 s_manifest.action_count);
    } else {
        ESP_LOGI(TAG, "no valid atlas in flash");
    }
    return ESP_OK;
}

bool pet_atlas_valid(void)
{
    return s_valid;
}

bool pet_atlas_uploading(void)
{
    return s_uploading;
}

const pet_atlas_manifest_t *pet_atlas_manifest(void)
{
    return s_valid ? &s_manifest : NULL;
}

const pet_atlas_action_t *pet_atlas_find_action(const char *name)
{
    if (!s_valid) {
        return NULL;
    }
    for (uint16_t i = 0; i < s_manifest.action_count; i++) {
        if (strncmp(s_manifest.actions[i].name, name,
                    PET_ATLAS_ACTION_NAME_MAX) == 0) {
            return &s_manifest.actions[i];
        }
    }
    return NULL;
}

size_t pet_atlas_frame_size(void)
{
    if (s_uploading) {
        return frame_size_of(s_pending.w, s_pending.h);
    }
    if (s_valid) {
        return frame_size_of(s_manifest.w, s_manifest.h);
    }
    return frame_size_of(DEFAULT_W, DEFAULT_H);
}

size_t pet_atlas_capacity_frames(void)
{
    if (!s_part) {
        return 0;
    }
    return (s_part->size - PET_ATLAS_MANIFEST_SIZE) / pet_atlas_frame_size();
}

size_t pet_atlas_total_bytes(void)
{
    if (s_uploading) {
        return frame_size_of(s_pending.w, s_pending.h) * s_pending.frames;
    }
    if (s_valid) {
        return frame_size_of(s_manifest.w, s_manifest.h) * s_manifest.frames;
    }
    return 0;
}

esp_err_t pet_atlas_begin(const pet_atlas_manifest_t *manifest)
{
    if (!s_part) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!manifest_sane(manifest)) {
        return ESP_ERR_INVALID_ARG;
    }

    /* 清单扇区先擦除：上传中断时设备仍认为没有有效图集 */
    esp_err_t err = esp_partition_erase_range(s_part, 0, PET_ATLAS_MANIFEST_SIZE);
    if (err != ESP_OK) {
        return err;
    }

    s_pending = *manifest;
    s_valid = false;
    s_uploading = true;
    return ESP_OK;
}

esp_err_t pet_atlas_write(size_t offset, const void *data, size_t len)
{
    if (!s_part || !s_uploading) {
        return ESP_ERR_INVALID_STATE;
    }
    if (len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (offset % s_part->erase_size != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t total = frame_size_of(s_pending.w, s_pending.h) * s_pending.frames;
    if (offset + len > total) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t erase_len = (len + s_part->erase_size - 1) / s_part->erase_size *
                       s_part->erase_size;
    if (PET_ATLAS_MANIFEST_SIZE + offset + erase_len > s_part->size) {
        erase_len = s_part->size - PET_ATLAS_MANIFEST_SIZE - offset;
    }

    esp_err_t err = esp_partition_erase_range(s_part,
                                              PET_ATLAS_MANIFEST_SIZE + offset,
                                              erase_len);
    if (err != ESP_OK) {
        return err;
    }
    return esp_partition_write(s_part, PET_ATLAS_MANIFEST_SIZE + offset, data,
                               len);
}

void pet_atlas_abort(void)
{
    s_uploading = false;
    s_valid = false;
}

esp_err_t pet_atlas_commit(uint32_t crc)
{
    if (!s_part || !s_uploading) {
        return ESP_ERR_INVALID_STATE;
    }

    size_t total = frame_size_of(s_pending.w, s_pending.h) * s_pending.frames;
    uint8_t buf[512];
    uint32_t calc = 0;
    size_t done = 0;

    while (done < total) {
        size_t n = total - done;
        if (n > sizeof(buf)) {
            n = sizeof(buf);
        }
        esp_err_t err = esp_partition_read(s_part,
                                           PET_ATLAS_MANIFEST_SIZE + done, buf, n);
        if (err != ESP_OK) {
            s_uploading = false;
            return err;
        }
        calc = pet_crc32(calc, buf, n);
        done += n;
    }

    if (calc != crc) {
        ESP_LOGW(TAG, "atlas crc mismatch: expected %u got %u", crc, calc);
        s_uploading = false;
        return ESP_ERR_INVALID_CRC;
    }

    s_pending.crc = crc;
    esp_err_t err = esp_partition_erase_range(s_part, 0, PET_ATLAS_MANIFEST_SIZE);
    if (err == ESP_OK) {
        err = esp_partition_write(s_part, 0, &s_pending, sizeof(s_pending));
    }

    s_uploading = false;
    if (err != ESP_OK) {
        return err;
    }

    s_manifest = s_pending;
    s_valid = true;
    ESP_LOGI(TAG, "atlas committed: pet=%s frames=%u", s_manifest.pet,
             s_manifest.frames);
    return ESP_OK;
}

esp_err_t pet_atlas_read_frame(uint16_t index, void *buf, size_t len)
{
    if (!s_part || !s_valid) {
        return ESP_ERR_INVALID_STATE;
    }
    if (index >= s_manifest.frames) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t frame = frame_size_of(s_manifest.w, s_manifest.h);
    if (len != frame) {
        return ESP_ERR_INVALID_ARG;
    }
    return esp_partition_read(s_part,
                              PET_ATLAS_MANIFEST_SIZE + (size_t)index * frame,
                              buf, len);
}
