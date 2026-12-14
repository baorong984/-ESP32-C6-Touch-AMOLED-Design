#ifndef LV_CONF_H
#define LV_CONF_H

/* 桌面预览配置：与固件 sdkconfig.defaults 保持一致，保证预览图与真机同字节序。
   注意宏名是 LV_COLOR_FORMAT_DEFAULT（不是 LV_COLOR_FORMAT），写错会静默回退到 RGB565。 */
#define LV_COLOR_FORMAT_DEFAULT LV_COLOR_FORMAT_RGB565_SWAPPED

/* 与固件 sdkconfig.defaults 的 CONFIG_LV_MEM_SIZE 保持一致：
   缩小 LVGL 静态池后，预览器跑全部场景即可确认渲染不会因池太小而分配失败。 */
#define LV_MEM_SIZE (64 * 1024U)

#define LV_FONT_MONTSERRAT_12 1
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_24 1
#define LV_FONT_MONTSERRAT_32 1
#define LV_FONT_MONTSERRAT_48 1
#define LV_FONT_DEFAULT &lv_font_montserrat_16

#endif /* LV_CONF_H */
