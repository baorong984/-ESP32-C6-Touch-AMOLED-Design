#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "i2c_bsp.h"

void Custom_PmicPortInit(I2cMasterBus *i2cbus,uint8_t dev_addr);
void Custom_PmicRegisterInit(void);
void Axp2101_isChargingTask(void *arg);

void Axp2101_SetAldo2(uint8_t vol);
void Axp2101_SetAldo3(uint8_t vol);

/* 轮询 AXP2101 PEK 事件：0=无 1=短按 2=长按（读到即清中断） */
uint8_t Axp2101_PekEvent(void);
bool Axp2101_PekShortPressed(void);

/* 电池电量：按电压查 LiPo 放电曲线折算，0..100；无电池返回 0xFF */
uint8_t Axp2101_GetBatteryPercent(void);
uint16_t Axp2101_GetBattMv(void);
bool Axp2101_IsCharging(void);
bool Axp2101_IsVbusIn(void);

/* 硬件关机（切断全部电源轨，需按 PWR 键或插 USB 重新开机） */
void Axp2101_Shutdown(void);


