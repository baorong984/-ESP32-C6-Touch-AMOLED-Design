#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "i2c_bsp.h"

void Custom_PmicPortInit(I2cMasterBus *i2cbus,uint8_t dev_addr);
void Custom_PmicRegisterInit(void);
void Axp2101_isChargingTask(void *arg);

void Axp2101_SetAldo2(uint8_t vol);
void Axp2101_SetAldo3(uint8_t vol);

/* 轮询 AXP2101 PEK 短按事件：读到即清中断状态并返回 true */
bool Axp2101_PekShortPressed(void);

/* 电池电量：按电压查 LiPo 放电曲线折算，0..100；无电池返回 0xFF */
uint8_t Axp2101_GetBatteryPercent(void);
bool Axp2101_IsCharging(void);


