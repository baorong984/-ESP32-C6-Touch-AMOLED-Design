#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"

#define PET_FONT_GLYPH_MAX 32
#define PET_FONT_SIZE_MAX 24
/* 字形画布高度上限：汉字墨迹会高出基线约 21px，画布必须比字号高，否则顶部被裁 */
#define PET_FONT_GLYPH_H_MAX 32

#ifdef __cplusplus
extern "C" {
#endif

/* 自定义字体：字形来自主机下发，ASCII 等未下发字符回退到内置 Montserrat */
void pet_font_init(void);
const lv_font_t *pet_font_get(void);
bool pet_font_valid(void);
bool pet_font_has(uint32_t cp);

/* 从 UTF-8 文本解出码点，供设备判断缺哪些字形 */
size_t pet_font_utf8_decode(const char *text, uint32_t *out, size_t max);
size_t pet_font_collect_missing(const uint32_t *cps, size_t count,
                                uint32_t *out, size_t max);

/* 字形装载：begin -> add_glyph（每个字形一次）-> write（分块）-> commit */
bool pet_font_begin(uint16_t size, uint16_t count, size_t bytes);
bool pet_font_add_glyph(uint32_t cp, uint16_t adv, uint16_t w, uint16_t h,
                        int16_t ofs_x, int16_t ofs_y, size_t offset);
bool pet_font_write(size_t offset, const void *data, size_t len);
bool pet_font_commit(uint32_t crc);

#ifdef __cplusplus
}
#endif
