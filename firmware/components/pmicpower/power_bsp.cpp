#include <stdio.h>
#include <freertos/FreeRTOS.h>
#include <driver/gpio.h>
#include <esp_err.h>
#include <esp_log.h>
#include <esp_sleep.h>
#include "power_bsp.h"
#include "XPowersLib.h"

const char *TAG = "axp2101";

static XPowersPMU axp2101;

static I2cMasterBus           *i2cbus_   = NULL;
static i2c_master_dev_handle_t i2cPMICdev = NULL;
static uint8_t                 i2cPMICAddress;

static int AXP2101_SLAVE_Read(uint8_t devAddr, uint8_t regAddr, uint8_t *data, uint8_t len) {
    int ret;
    uint8_t count = 3;
    do
    {
        ret = (i2cbus_->i2c_read_buff(i2cPMICdev, regAddr, data, len) == ESP_OK) ? 0 : -1;
        if (ret == 0)
            break;
        vTaskDelay(pdMS_TO_TICKS(100));
        count--;
    } while (count);
    return ret;
}

static int AXP2101_SLAVE_Write(uint8_t devAddr, uint8_t regAddr, uint8_t *data, uint8_t len) {
    int ret;
    uint8_t count = 3;
    do
    {
        ret = (i2cbus_->i2c_write_buff(i2cPMICdev, regAddr, data, len) == ESP_OK) ? 0 : -1;
        if (ret == 0)
            break;
        vTaskDelay(pdMS_TO_TICKS(100));
        count--;
    } while (count);
    return ret;
}


void Custom_PmicPortInit(I2cMasterBus *i2cbus,uint8_t dev_addr) {
    if(i2cbus_ == NULL) {
        i2cbus_ = i2cbus;
    }
    if(i2cPMICdev == NULL) {
        i2c_master_bus_handle_t BusHandle = i2cbus_->Get_I2cBusHandle();
        i2c_device_config_t     dev_cfg   = {};
        dev_cfg.dev_addr_length           = I2C_ADDR_BIT_LEN_7;
        dev_cfg.scl_speed_hz              = 100000;
        dev_cfg.device_address            = dev_addr;
        ESP_ERROR_CHECK(i2c_master_bus_add_device(BusHandle, &dev_cfg, &i2cPMICdev));
        i2cPMICAddress = dev_addr;
    }
    if (axp2101.begin(i2cPMICAddress, AXP2101_SLAVE_Read, AXP2101_SLAVE_Write)) {
        ESP_LOGI(TAG, "Init PMU SUCCESS!");
    } else {
        ESP_LOGE(TAG, "Init PMU FAILED!");
    }
    Custom_PmicRegisterInit();
}

void Custom_PmicRegisterInit(void) {
    axp2101.setVbusCurrentLimit(XPOWERS_AXP2101_VBUS_CUR_LIM_2000MA);

    if(axp2101.getDC1Voltage() != 3300) {
        axp2101.setDC1Voltage(3300);
        ESP_LOGW("axp2101_init_log","Set DCDC1 to output 3V3");
    }
    if(axp2101.getALDO1Voltage() != 3300) {
        axp2101.setALDO1Voltage(3300);
        ESP_LOGW("axp2101_init_log","Set ALDO1 to output 3V3");
    }
    if(axp2101.getALDO2Voltage() != 3300) {
        axp2101.setALDO2Voltage(3300);
        ESP_LOGW("axp2101_init_log","Set ALDO2 to output 3V3");
    }
    if(axp2101.getALDO3Voltage() != 3300) {
        axp2101.setALDO3Voltage(3300);
        ESP_LOGW("axp2101_init_log","Set ALDO3 to output 3V3");
    }
    if(axp2101.getALDO4Voltage() != 3300) {
        axp2101.setALDO4Voltage(3300);
        ESP_LOGW("axp2101_init_log","Set ALDO4 to output 3V3");
    }

    axp2101.setPrechargeCurr(XPOWERS_AXP2101_PRECHARGE_50MA);
    axp2101.setChargerConstantCurr(XPOWERS_AXP2101_CHG_CUR_500MA);
    axp2101.setChargerTerminationCurr(XPOWERS_AXP2101_CHG_ITERM_50MA);

    /* 开启 PWR 键短按/长按中断，并清掉开机残留中断标志 */
    axp2101.enableIRQ(XPOWERS_AXP2101_PKEY_SHORT_IRQ | XPOWERS_AXP2101_PKEY_LONG_IRQ);
    axp2101.clearIrqStatus();
}

void Axp2101_isChargingTask(void *arg) {
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(20000));
        ESP_LOGI(TAG, "isCharging: %s", axp2101.isCharging() ? "YES" : "NO");
        uint8_t charge_status = axp2101.getChargerStatus();
        if (charge_status == XPOWERS_AXP2101_CHG_TRI_STATE) {
            ESP_LOGI(TAG, "Charger Status: tri_charge");
        } else if (charge_status == XPOWERS_AXP2101_CHG_PRE_STATE) {
            ESP_LOGI(TAG, "Charger Status: pre_charge");
        } else if (charge_status == XPOWERS_AXP2101_CHG_CC_STATE) {
            ESP_LOGI(TAG, "Charger Status: constant charge");
        } else if (charge_status == XPOWERS_AXP2101_CHG_CV_STATE) {
            ESP_LOGI(TAG, "Charger Status: constant voltage");
        } else if (charge_status == XPOWERS_AXP2101_CHG_DONE_STATE) {
            ESP_LOGI(TAG, "Charger Status: charge done");
        } else if (charge_status == XPOWERS_AXP2101_CHG_STOP_STATE) {
            ESP_LOGI(TAG, "Charger Status: not charge");
        }
        ESP_LOGI(TAG, "getBattVoltage: %d mV", axp2101.getBattVoltage());
    }
}

void Axp2101_SetAldo3(uint8_t vol) {
    if(vol) {
        axp2101.enableALDO3();
    } else {
        axp2101.disableALDO3();
    }
}

uint8_t Axp2101_GetBatteryPercent(void) {
    /* AXP2101 库仑计未校准不可信，用电池电压分段线性折算 LiPo 典型曲线 */
    static const uint16_t kMv[8]  = {3300, 3500, 3650, 3800, 3950, 4070, 4150, 4200};
    static const uint8_t  kPct[8] = {0,    10,   25,   45,   70,   85,   95,   100};

    uint16_t mv = axp2101.getBattVoltage();
    if (mv == 0) {
        return 0xFF; /* 电压读数为 0：电池未接 */
    }
    if (mv <= kMv[0]) {
        return 0;
    }
    if (mv >= kMv[7]) {
        return 100;
    }
    for (int i = 1; i < 8; i++) {
        if (mv <= kMv[i]) {
            return kPct[i - 1] +
                   (uint8_t)((uint32_t)(mv - kMv[i - 1]) * (kPct[i] - kPct[i - 1]) /
                             (kMv[i] - kMv[i - 1]));
        }
    }
    return 100;
}

uint16_t Axp2101_GetBattMv(void) {
    return axp2101.getBattVoltage();
}

bool Axp2101_IsCharging(void) {
    return axp2101.isCharging();
}

bool Axp2101_IsVbusIn(void) {
    return axp2101.isVbusIn();
}

uint8_t Axp2101_PekEvent(void) {
    uint64_t st = axp2101.getIrqStatus();
    if (st & XPOWERS_AXP2101_PKEY_LONG_IRQ) {
        axp2101.clearIrqStatus();
        return 2;
    }
    if (st & XPOWERS_AXP2101_PKEY_SHORT_IRQ) {
        axp2101.clearIrqStatus();
        return 1;
    }
    return 0;
}

bool Axp2101_PekShortPressed(void) {
    return Axp2101_PekEvent() == 1;
}

void Axp2101_Shutdown(void) {
    ESP_LOGW(TAG, "AXP2101 hardware shutdown");
    axp2101.shutdown();
}

void Axp2101_SetAldo2(uint8_t vol) {
    if(vol) {
        axp2101.enableALDO2();
    } else {
        axp2101.disableALDO2();
    }
}
