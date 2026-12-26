#pragma once

#include "lvgl.h"

/* 由 tools/gen_fonts.py 从思源黑体（Noto Sans SC，SIL OFL 1.1）生成，见 NOTO-ATTRIBUTION.txt */

#ifdef __cplusplus
extern "C" {
#endif

extern const lv_font_t noto_24;    /* ASCII 0x20-0x7E */
extern const lv_font_t noto_32;    /* 数字 0x30-0x39 */
extern const lv_font_t noto_48;       /* 数字 0x30-0x39 */
extern const lv_font_t noto_prism_68; /* 全息棱镜大时钟 0-9 : - */
extern const lv_font_t noto_ui_16;    /* 固定界面中文 + ASCII (16px, Flash) */
extern const lv_font_t noto_ui_24;    /* 固定界面中文 + ASCII (24px, Flash) */

#ifdef __cplusplus
}
#endif
