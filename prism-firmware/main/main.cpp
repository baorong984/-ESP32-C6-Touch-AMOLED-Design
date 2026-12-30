#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs_flash.h>
#include <time.h>

#include "button_gpio.h"
#include "display_bsp.h"
#include "i2c_bsp.h"
#include "iot_button.h"
#include "lvgl.h"
#include "lvgl_bsp.h"
#include "pcf85063.h"
#include "power_bsp.h"
#include "prism_scenes.h"
#include "qmi8658.h"
#include "user_config.h"

static const char *TAG = "holo_prism";

#define STEP_MS 55
#define UI_LOCK_MS 100
#define TZ_OFFSET_SEC (8 * 3600) /* 默认 UTC+8 */

static const uint8_t kBriLevels[3] = { 90, 180, 255 };

static I2cMasterBus s_i2c(BSP_I2C_SCL, BSP_I2C_SDA, BSP_I2C_NUM);
static DisplayPort *s_disp;

/* 默认开启棱镜垂直镜像（mirror = 2）与插口朝右（rot = 1，匹配上个固件的棱镜摆放方向） */
static bool s_mirror_on = true;
static int s_rot = 1;
static uint8_t s_bri_idx = 2;
static volatile bool s_shake_pending;
static volatile bool s_next_scene_pending;
static int64_t s_epoch_base;
static int64_t s_epoch_at_us;
static bool s_has_epoch;

static void apply_mirror(void)
{
    if (!s_disp) return;
    s_disp->Set_Rotation(s_rot, s_mirror_on ? 2 : 0);
}

static void on_rot_toggle(void)
{
    s_rot = (s_rot + 1) & 3;
    apply_mirror();
    prism_ui_set_rot_state(s_rot);
    lv_obj_invalidate(lv_screen_active());
    ESP_LOGI(TAG, "rot=%d mirror=%d", s_rot, s_mirror_on ? 2 : 0);
}

static void on_mirror_toggle(void)
{
    s_mirror_on = !s_mirror_on;
    apply_mirror();
    prism_ui_set_mirror_state(s_mirror_on);
    lv_obj_invalidate(lv_screen_active());
    ESP_LOGI(TAG, "mirror=%d", s_mirror_on ? 2 : 0);
}

static void on_bri_toggle(void)
{
    s_bri_idx = (uint8_t)((s_bri_idx + 1) % 3);
    if (s_disp) {
        s_disp->Set_Backlight(kBriLevels[s_bri_idx]);
    }
    prism_ui_set_bri_state(s_bri_idx);
    ESP_LOGI(TAG, "brightness=%u", (unsigned)kBriLevels[s_bri_idx]);
}

static void on_boot_btn(void *btn, void *usr)
{
    (void)btn;
    (void)usr;
    s_next_scene_pending = true;
}

static void update_rtc_time(void)
{
    int64_t sec;
    if (s_has_epoch) {
        sec = s_epoch_base + (esp_timer_get_time() - s_epoch_at_us) / 1000000LL + TZ_OFFSET_SEC;
    } else {
        sec = esp_timer_get_time() / 1000000LL;
    }
    time_t t = (time_t)sec;
    struct tm tm_buf;
    gmtime_r(&t, &tm_buf);
    prism_ui_set_time((uint8_t)tm_buf.tm_hour, (uint8_t)tm_buf.tm_min, (uint8_t)tm_buf.tm_sec);
}

extern "C" void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    Custom_PmicPortInit(&s_i2c, 0x34);

    if (pcf85063_init(&s_i2c)) {
        int64_t rtc_ep = 0;
        if (pcf85063_get_epoch(&rtc_ep)) {
            s_epoch_base = rtc_ep;
            s_epoch_at_us = esp_timer_get_time();
            s_has_epoch = true;
            ESP_LOGI(TAG, "RTC synced epoch=%lld", (long long)rtc_ep);
        }
    }

    s_disp = new DisplayPort(s_i2c, BSP_LCD_H_RES, BSP_LCD_V_RES,
                             BSP_LCD_PCLK, BSP_LCD_DATA0, BSP_LCD_DATA1,
                             BSP_LCD_DATA2, BSP_LCD_DATA3, BSP_LCD_CS,
                             BSP_LCD_TOUCH_INT, BSP_LCD_TOUCH_RST,
                             BSP_LCD_SPI_NUM);
    s_disp->DisplayPort_TouchInit();
    apply_mirror();
    s_disp->Set_Backlight(kBriLevels[s_bri_idx]);
    Lvgl_PortInit(*s_disp);

    qmi8658_init(&s_i2c);

    /* BOOT 短按：切换下一个全息场景 */
    button_config_t bcfg = {};
    button_gpio_config_t gcfg = {};
    gcfg.gpio_num = BSP_BUTTON_BOOT;
    gcfg.active_level = 0;
    button_handle_t btn = NULL;
    if (iot_button_new_gpio_device(&bcfg, &gcfg, &btn) == ESP_OK && btn) {
        iot_button_register_cb(btn, BUTTON_SINGLE_CLICK, NULL, on_boot_btn, NULL);
    }

    if (Lvgl_lock(-1) == ESP_OK) {
        prism_ui_init(s_mirror_on, s_bri_idx);
        prism_ui_set_mirror_cb(on_mirror_toggle);
        prism_ui_set_bri_cb(on_bri_toggle);
        prism_ui_set_rot_cb(on_rot_toggle);
        prism_ui_set_rot_state(s_rot);
        update_rtc_time();
        Lvgl_unlock();
    }

    ESP_LOGI(TAG, "holo_prism ready (5 scenes, default mirror=ON)");

    TickType_t last_step = xTaskGetTickCount();
    TickType_t last_imu = xTaskGetTickCount();
    TickType_t last_clk = xTaskGetTickCount();

    for (;;) {
        TickType_t now = xTaskGetTickCount();

        if (now - last_imu >= pdMS_TO_TICKS(50)) {
            last_imu = now;
            if (qmi8658_poll_gesture(false) == QMI_GESTURE_SHAKE) {
                s_shake_pending = true;
            }
        }

        if (now - last_clk >= pdMS_TO_TICKS(500)) {
            last_clk = now;
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                update_rtc_time();
                Lvgl_unlock();
            }
        }

        if (s_next_scene_pending) {
            s_next_scene_pending = false;
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                prism_ui_next_scene();
                Lvgl_unlock();
            }
        }

        if (now - last_step >= pdMS_TO_TICKS(STEP_MS)) {
            uint32_t dt_ms = (uint32_t)((now - last_step) * portTICK_PERIOD_MS);
            last_step = now;
            int16_t rx = 0, ry = 0, rz = 0;
            if (qmi8658_ready()) {
                qmi8658_accel_mg(&rx, &ry, &rz);
            }
            int16_t sx = rx;
            int16_t sy = s_mirror_on ? (int16_t)-ry : ry;
            bool shake = s_shake_pending;
            s_shake_pending = false;
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                prism_ui_step(dt_ms, sx, sy, shake);
                Lvgl_unlock();
            }
        }

        vTaskDelay(pdMS_TO_TICKS(15));
    }
}
