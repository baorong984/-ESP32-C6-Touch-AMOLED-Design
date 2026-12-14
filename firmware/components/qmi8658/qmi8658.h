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

/* 需以约 50ms 周期调用：读加速度、跟踪重力基线，
 * 检测到摇动（偏离基线 >700mg）返回 true，自带 1.5s 冷却 */
bool qmi8658_shake_event(void);

/* 读一次三轴加速度（单位 mg，重力静止时合成模长约 1000）。
 * 供屏幕方向判定用；未就绪或读失败返回 false */
bool qmi8658_accel_mg(int16_t *x, int16_t *y, int16_t *z);

#ifdef __cplusplus
}
#endif
