#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"

/* 主机下发的服务图标：单色 A8 蒙版，设备按服务状态着色 */
#define PET_ICON_SIZE 40
#define PET_ICON_MAX 12
#define PET_ICON_KEY_MAX 8 /* 含结束符 */

#ifdef __cplusplus
extern "C" {
#endif

void pet_icon_init(void);

/* key 已在缓存里则覆盖，否则占用空槽；槽满且 key 不在缓存里时返回 false */
bool pet_icon_store(const char *key, const void *data, size_t len);

/* 未缓存时返回 NULL，界面回退到 2 字符标识 */
const lv_image_dsc_t *pet_icon_get(const char *key);

/* 每次装载成功加一，界面据此判断要不要重画 */
uint32_t pet_icon_seq(void);

#ifdef __cplusplus
}
#endif
