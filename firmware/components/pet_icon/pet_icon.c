#include "pet_icon.h"

#include <string.h>

typedef struct {
    char key[PET_ICON_KEY_MAX];
    lv_image_dsc_t dsc;
    uint8_t data[PET_ICON_SIZE * PET_ICON_SIZE];
} icon_slot_t;

static icon_slot_t s_slots[PET_ICON_MAX];
static uint32_t s_seq;

void pet_icon_init(void)
{
    memset(s_slots, 0, sizeof(s_slots));
    s_seq = 0;
}

bool pet_icon_store(const char *key, const void *data, size_t len)
{
    icon_slot_t *slot = NULL;
    icon_slot_t *free_slot = NULL;

    if (!key || !key[0] || !data || len != sizeof(s_slots[0].data)) {
        return false;
    }

    for (int i = 0; i < PET_ICON_MAX; i++) {
        if (s_slots[i].key[0] && strcmp(s_slots[i].key, key) == 0) {
            slot = &s_slots[i];
            break;
        }
        if (!s_slots[i].key[0] && !free_slot) {
            free_slot = &s_slots[i];
        }
    }

    if (!slot) {
        if (!free_slot) {
            return false;
        }
        slot = free_slot;
        strncpy(slot->key, key, sizeof(slot->key) - 1);
        slot->key[sizeof(slot->key) - 1] = '\0';
    }

    memcpy(slot->data, data, len);
    slot->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    slot->dsc.header.cf = LV_COLOR_FORMAT_A8;
    slot->dsc.header.w = PET_ICON_SIZE;
    slot->dsc.header.h = PET_ICON_SIZE;
    slot->dsc.header.stride = PET_ICON_SIZE;
    slot->dsc.data = slot->data;
    slot->dsc.data_size = (uint32_t)len;
    s_seq++;
    return true;
}

const lv_image_dsc_t *pet_icon_get(const char *key)
{
    if (!key || !key[0]) {
        return NULL;
    }
    for (int i = 0; i < PET_ICON_MAX; i++) {
        if (s_slots[i].key[0] && strcmp(s_slots[i].key, key) == 0) {
            return &s_slots[i].dsc;
        }
    }
    return NULL;
}

uint32_t pet_icon_seq(void)
{
    return s_seq;
}
