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
/* 轻敲唤醒判定：息屏静止后出现 220..700mg 短冲击 */
#define TAP_DELTA_MG 220
/* 冷却期（ms） */
#define SHAKE_COOLDOWN_MS 1500
#define WAKE_COOLDOWN_MS 1200

static I2cMasterBus *s_bus;
static i2c_master_dev_handle_t s_dev;
static bool s_ready;
static float s_grav_mg = 1000.0f; /* 重力基线，慢速跟踪安装姿态 */
static TickType_t s_cooldown_until;
static TickType_t s_wake_cooldown_until;
static bool s_face_down;
static uint8_t s_face_down_cnt;
static uint8_t s_face_up_cnt;
static uint8_t s_still_cnt;
static bool s_was_flat;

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

bool qmi8658_is_face_down(void)
{
    return s_face_down;
}

qmi_gesture_t qmi8658_poll_gesture(bool screen_off)
{
    int16_t rx, ry, rz;

    if (!read_raw(&rx, &ry, &rz)) {
        return QMI_GESTURE_NONE;
    }

    float ax = rx * 1000.0f / ACC_LSB_PER_G;
    float ay = ry * 1000.0f / ACC_LSB_PER_G;
    float az = rz * 1000.0f / ACC_LSB_PER_G;
    float mag = sqrtf(ax * ax + ay * ay + az * az);
    float delta = mag - s_grav_mg;
    float adelta = fabsf(delta);
    TickType_t now = xTaskGetTickCount();

    /* 1. 摇一摇（最高优先级） */
    if (adelta > SHAKE_DELTA_MG) {
        s_still_cnt = 0;
        if (now >= s_cooldown_until) {
            s_cooldown_until = now + pdMS_TO_TICKS(SHAKE_COOLDOWN_MS);
            ESP_LOGI(TAG, "shake: mag=%.0fmg base=%.0fmg", mag, s_grav_mg);
            return QMI_GESTURE_SHAKE;
        }
        return QMI_GESTURE_NONE;
    }

    /* 2. 息屏态轻敲桌面唤醒（需先前静止 >=0.5s，避免刚放桌上误触发） */
    if (screen_off && !s_face_down && adelta > TAP_DELTA_MG) {
        if (s_still_cnt >= 10 && now >= s_wake_cooldown_until) {
            s_still_cnt = 0;
            s_wake_cooldown_until = now + pdMS_TO_TICKS(WAKE_COOLDOWN_MS);
            ESP_LOGI(TAG, "tap wake: delta=%.0fmg", adelta);
            return QMI_GESTURE_TAP;
        }
        s_still_cnt = 0;
        return QMI_GESTURE_NONE;
    }

    /* 静止/微动时 1/16 慢速跟踪重力基线 */
    s_grav_mg += delta / 16.0f;
    if (adelta < 80.0f && s_still_cnt < 100) {
        s_still_cnt++;
    }

    /* 3. 翻转盖屏息屏 / 翻回亮屏（基于 Z 轴重力分量，50ms × 24 ≈ 1.2s） */
    if (!s_face_down) {
        if (az < -750.0f) {
            if (++s_face_down_cnt >= 24) {
                s_face_down = true;
                s_face_down_cnt = 0;
                s_face_up_cnt = 0;
                ESP_LOGI(TAG, "flip down (az=%.0fmg)", az);
                return QMI_GESTURE_FLIP_DOWN;
            }
        } else {
            s_face_down_cnt = 0;
        }
    } else {
        if (az > -300.0f) {
            if (++s_face_up_cnt >= 6) {
                s_face_down = false;
                s_face_up_cnt = 0;
                s_face_down_cnt = 0;
                ESP_LOGI(TAG, "flip up (az=%.0fmg)", az);
                return QMI_GESTURE_FLIP_UP;
            }
        } else {
            s_face_up_cnt = 0;
        }
        return QMI_GESTURE_NONE;
    }

    /* 4. 息屏态拿起唤醒：曾平放朝上（az > 800mg），随后抬起倾角变化（0 < az < 550mg） */
    if (screen_off) {
        if (az > 800.0f) {
            s_was_flat = true;
        } else if (s_was_flat && az > 50.0f && az < 550.0f &&
                   now >= s_wake_cooldown_until) {
            s_was_flat = false;
            s_wake_cooldown_until = now + pdMS_TO_TICKS(WAKE_COOLDOWN_MS);
            ESP_LOGI(TAG, "raise wake (az=%.0fmg)", az);
            return QMI_GESTURE_RAISE;
        }
    } else {
        s_was_flat = (az > 800.0f);
    }

    return QMI_GESTURE_NONE;
}

bool qmi8658_shake_event(void)
{
    return qmi8658_poll_gesture(false) == QMI_GESTURE_SHAKE;
}
