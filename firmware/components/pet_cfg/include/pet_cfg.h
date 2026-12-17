#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t bl_idx;        /* 亮度档位 0..2 */
    uint8_t rot;           /* 屏幕朝向 0..3 */
    uint8_t panel;         /* 当前面板 0..3 */
    bool mute;             /* 静音开关 */
    uint8_t vol;           /* 音量 0..100 */
    bool imu_gestures;     /* IMU 扩展手势（盖屏/轻敲/抬起） */
    bool cycle;            /* 桌面循环：每分钟在面板 0..2 之间自动轮换 */
    uint8_t pomo_work_min; /* 番茄专注分钟数 */
    uint8_t pomo_break_min;/* 番茄休息分钟数 */
    int32_t tz_min;        /* 最后一次主机下发的时区分钟偏移 */
} pet_cfg_t;

#ifdef __cplusplus
extern "C" {
#endif

/* 初始化 NVS 并加载配置；无记录或版本不匹配时填充默认值 */
void pet_cfg_init(void);

const pet_cfg_t *pet_cfg_get(void);

/* 更新内存配置并落盘到 NVS（内容无变化时跳过写入，避免无谓擦写 Flash） */
void pet_cfg_save(const pet_cfg_t *cfg);

#ifdef __cplusplus
}
#endif
