#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 前向声明，避免头文件强制拉入 C++ 总线类 */
class I2cMasterBus;

/* 探测 0x6B/0x6A 并校验 WHO_AM_I，配置加速度计 ±8g @500Hz。
 * 失败（无 IMU/总线异常）返回 false，其余接口变为无害空操作 */
bool qmi8658_init(I2cMasterBus *bus);
bool qmi8658_ready(void);

typedef enum {
    QMI_GESTURE_NONE = 0,
    QMI_GESTURE_SHAKE,     /* 摇一摇 */
    QMI_GESTURE_FLIP_DOWN, /* 屏幕朝下扣放（持续 >1.2s） */
    QMI_GESTURE_FLIP_UP,   /* 从扣放翻回正面 */
    QMI_GESTURE_TAP,       /* 息屏态轻敲桌面唤醒 */
    QMI_GESTURE_RAISE,     /* 息屏态拿起抬屏唤醒 */
} qmi_gesture_t;

/* 需以约 50ms 周期调用：统一轮询摇一摇 / 扣屏 / 轻敲 / 拿起手势。
 * screen_off=true 时才检测轻敲和拿起唤醒，减少亮屏期误触发 */
qmi_gesture_t qmi8658_poll_gesture(bool screen_off);
bool qmi8658_is_face_down(void);

/* 兼容旧接口：等价于 qmi8658_poll_gesture(false) == QMI_GESTURE_SHAKE */
bool qmi8658_shake_event(void);

/* 读一次三轴加速度（单位 mg，重力静止时合成模长约 1000）。
 * 供屏幕方向判定用；未就绪或读失败返回 false */
bool qmi8658_accel_mg(int16_t *x, int16_t *y, int16_t *z);

#ifdef __cplusplus
}
#endif
