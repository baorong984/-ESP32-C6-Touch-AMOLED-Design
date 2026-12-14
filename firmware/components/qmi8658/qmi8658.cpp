#include "qmi8658.h"

#include <math.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "i2c_bsp.h"

static const char *TAG = "qmi8658";

/* 寄存器映射与取值以 QST QMI8658 数据手册为准（同 ESPHome qmi8658 驱动） */
#define QMI_REG_WHO_AM_I 0x00
#define QMI_WHO_AM_I_VAL 0x05
#define QMI_REG_CTRL1    0x02 /* bit6: 寄存器地址自增 */
#define QMI_REG_CTRL2    0x03 /* [5:4] 量程 [3:0] ODR */
#define QMI_REG_CTRL7    0x08 /* bit0 加速度使能 bit1 陀螺使能 */
#define QMI_REG_AX_L     0x35
#define QMI_REG_RESET    0x60
#define QMI_RESET_CMD    0xB0

#define QMI_CTRL1_AI     0x40
#define QMI_A_RANGE_8G   0x20
#define QMI_A_ODR_500HZ  0x04
#define QMI_A_ENABLE     0x01

/* ±8g → 4096 LSB/g */
#define ACC_LSB_PER_G 4096.0f

/* 摇动判定：|合成加速度 - 重力基线| 超过该值（mg） */
#define SHAKE_DELTA_MG 700
/* 冷却期（ms），防一次摇晃连报多次 */
#define SHAKE_COOLDOWN_MS 1500

static I2cMasterBus *s_bus;
static i2c_master_dev_handle_t s_dev;
static bool s_ready;
static float s_grav_mg = 1000.0f; /* 重力基线，慢速跟踪安装姿态 */
static TickType_t s_cooldown_until;

static int qmi_write_reg(uint8_t reg, uint8_t val)
{
    return s_bus->i2c_write_buff(s_dev, reg, &val, 1);
}

bool qmi8658_init(I2cMasterBus *bus)
{
    static const uint8_t kAddrs[] = {0x6B, 0x6A};

    s_bus = bus;
    for (size_t i = 0; i < sizeof(kAddrs) / sizeof(kAddrs[0]); i++) {
        i2c_device_config_t cfg = {};
        cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        cfg.scl_speed_hz = 400000;
        cfg.device_address = kAddrs[i];
        if (i2c_master_bus_add_device(bus->Get_I2cBusHandle(), &cfg, &s_dev) != ESP_OK) {
            continue;
        }
        uint8_t who = 0;
        if (bus->i2c_read_buff(s_dev, QMI_REG_WHO_AM_I, &who, 1) == ESP_OK &&
            who == QMI_WHO_AM_I_VAL) {
            ESP_LOGI(TAG, "found at 0x%02X", kAddrs[i]);
            goto configure;
        }
        i2c_master_bus_rm_device(s_dev);
        s_dev = NULL;
    }
    ESP_LOGW(TAG, "IMU not found");
    return false;

configure:
    qmi_write_reg(QMI_REG_RESET, QMI_RESET_CMD);
    vTaskDelay(pdMS_TO_TICKS(5));
    /* 复位后寄存器回默认值，重新校验一次在位 */
    uint8_t who = 0;
    if (s_bus->i2c_read_buff(s_dev, QMI_REG_WHO_AM_I, &who, 1) != ESP_OK ||
        who != QMI_WHO_AM_I_VAL) {
        ESP_LOGE(TAG, "reset lost device (who=0x%02X)", who);
        return false;
    }
    if (qmi_write_reg(QMI_REG_CTRL1, QMI_CTRL1_AI) != ESP_OK ||
        qmi_write_reg(QMI_REG_CTRL2, QMI_A_RANGE_8G | QMI_A_ODR_500HZ) != ESP_OK ||
        qmi_write_reg(QMI_REG_CTRL7, QMI_A_ENABLE) != ESP_OK) {
        ESP_LOGE(TAG, "config write failed");
        return false;
    }
    /* 等首帧数据过 ODR 周期 */
    vTaskDelay(pdMS_TO_TICKS(10));
    s_ready = true;
    ESP_LOGI(TAG, "accel on: +-8g @500Hz");
    return true;
}

bool qmi8658_ready(void)
{
    return s_ready;
}

static bool read_raw(int16_t *x, int16_t *y, int16_t *z)
{
    uint8_t raw[6];

    if (!s_ready) {
        return false;
    }
    if (s_bus->i2c_read_buff(s_dev, QMI_REG_AX_L, raw, sizeof(raw)) != ESP_OK) {
        return false;
    }
    *x = (int16_t)((uint16_t)raw[1] << 8 | raw[0]);
    *y = (int16_t)((uint16_t)raw[3] << 8 | raw[2]);
    *z = (int16_t)((uint16_t)raw[5] << 8 | raw[4]);
    return true;
}

bool qmi8658_accel_mg(int16_t *x, int16_t *y, int16_t *z)
{
    int16_t rx, ry, rz;

    if (!read_raw(&rx, &ry, &rz)) {
        return false;
    }
    *x = (int16_t)(rx * 1000.0f / ACC_LSB_PER_G);
    *y = (int16_t)(ry * 1000.0f / ACC_LSB_PER_G);
    *z = (int16_t)(rz * 1000.0f / ACC_LSB_PER_G);
    return true;
}

bool qmi8658_shake_event(void)
{
    int16_t x, y, z;
    float mag;

    if (!read_raw(&x, &y, &z)) {
        return false;
    }
    mag = sqrtf((float)x * x + (float)y * y + (float)z * z) * 1000.0f / ACC_LSB_PER_G;

    float delta = mag - s_grav_mg;
    if (fabsf(delta) > SHAKE_DELTA_MG) {
        /* 摇动期间不更新基线，避免被甩动的数据带偏 */
        if (xTaskGetTickCount() >= s_cooldown_until) {
            s_cooldown_until = xTaskGetTickCount() + pdMS_TO_TICKS(SHAKE_COOLDOWN_MS);
            ESP_LOGI(TAG, "shake: mag=%.0fmg base=%.0fmg", mag, s_grav_mg);
            return true;
        }
        return false;
    }
    /* 静止/微动时 1/16 慢速跟踪重力方向变化（比如斜靠摆放） */
    s_grav_mg += delta / 16.0f;
    return false;
}
