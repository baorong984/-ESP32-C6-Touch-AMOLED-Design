#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define PET_ATLAS_MAGIC 0x50455431u /* "PET1" */
#define PET_ATLAS_VERSION 1
#define PET_ATLAS_MANIFEST_SIZE 4096
#define PET_ATLAS_MAX_ACTIONS 16
#define PET_ATLAS_NAME_MAX 24
#define PET_ATLAS_ACTION_NAME_MAX 16

typedef struct {
    char name[PET_ATLAS_ACTION_NAME_MAX];
    uint16_t first;
    uint16_t count;
    uint16_t fps;
    uint16_t reserved;
} pet_atlas_action_t;

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t w;
    uint16_t h;
    uint16_t frames;
    uint16_t action_count;
    uint32_t crc;
    char pet[PET_ATLAS_NAME_MAX];
    pet_atlas_action_t actions[PET_ATLAS_MAX_ACTIONS];
} pet_atlas_manifest_t;

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t pet_atlas_init(void);
bool pet_atlas_valid(void);
bool pet_atlas_uploading(void);
const pet_atlas_manifest_t *pet_atlas_manifest(void);
const pet_atlas_action_t *pet_atlas_find_action(const char *name);

esp_err_t pet_atlas_begin(const pet_atlas_manifest_t *manifest);
esp_err_t pet_atlas_write(size_t offset, const void *data, size_t len);
esp_err_t pet_atlas_commit(uint32_t crc);
/* 放弃进行中的上传：清单在 begin 时已擦除，放弃后等同于没有图集 */
void pet_atlas_abort(void);
esp_err_t pet_atlas_read_frame(uint16_t index, void *buf, size_t len);
size_t pet_atlas_frame_size(void);
size_t pet_atlas_total_bytes(void);
size_t pet_atlas_capacity_frames(void);

#ifdef __cplusplus
}
#endif
