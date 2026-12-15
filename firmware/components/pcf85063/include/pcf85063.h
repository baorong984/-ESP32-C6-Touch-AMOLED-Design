#pragma once

#include <stdbool.h>
#include <stdint.h>

class I2cMasterBus;

/* PCF85063 硬件 RTC 驱动（I2C 0x51，按 UTC Unix epoch 存取，零后台任务） */
bool pcf85063_init(I2cMasterBus *bus);
bool pcf85063_ready(void);

/* 读取当前 UTC Unix 秒；OS 位为 1（掉电未校准）或年份异常时返回 false */
bool pcf85063_get_epoch(int64_t *out_epoch);

/* 写入 UTC Unix 秒并清除 OS 标志 */
bool pcf85063_set_epoch(int64_t epoch);
