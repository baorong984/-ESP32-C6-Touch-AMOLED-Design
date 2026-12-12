#include <esp_log.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <stdio.h>

#include "display_bsp.h"
#include "i2c_bsp.h"
#include "lvgl.h"
#include "lvgl_bsp.h"
#include "pet_anim.h"
#include "pet_atlas.h"
#include "pet_font.h"
#include "pet_guard.h"
#include "pet_link.h"
#include "pet_ui.h"
#include "power_bsp.h"
#include "user_config.h"

static const char *TAG = "main";

#define DISCONNECT_MS 30000
#define UI_LOCK_MS 100
#define POLL_TIMEOUT_MS 50
#define WDT_TIMEOUT_MS 15000

static I2cMasterBus user_i2cbus(BSP_I2C_SCL, BSP_I2C_SDA, BSP_I2C_NUM);
static DisplayPort *user_display = nullptr;

static pet_status_t s_status;
static bool s_dirty;
static volatile bool s_tap_pending;

/* 软件时钟：以主机给的 epoch 为基准，用 esp_timer 推算，不依赖 RTC */
static int64_t s_epoch_base;
static int64_t s_epoch_at_us;
static int32_t s_tz_min;
static bool s_has_epoch;
static int s_shown_minute = -1;

static void on_state(const pet_status_t *st)
{
    s_status = *st;
    s_dirty = true;
    pet_guard_activity();

    if (st->epoch > 0) {
        s_epoch_base = st->epoch;
        s_epoch_at_us = esp_timer_get_time();
        s_tz_min = st->tz_min;
        s_has_epoch = true;
    }
}

/* 分钟变了才重绘顶栏，避免每轮循环都动 LVGL */
static void ui_update_time(void)
{
    char buf[8];
    int64_t now_s;
    int minute;

    if (!s_has_epoch) {
        return;
    }

    now_s = s_epoch_base + (esp_timer_get_time() - s_epoch_at_us) / 1000000 +
            (int64_t)s_tz_min * 60;
    if (now_s < 0) {
        now_s = 0;
    }
    minute = (int)((now_s / 60) % 1440);
    if (minute == s_shown_minute) {
        return;
    }
    s_shown_minute = minute;
    snprintf(buf, sizeof(buf), "%02d:%02d", minute / 60, minute % 60);

    if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
        pet_ui_set_time(buf);
        Lvgl_unlock();
    }
}

static void on_frame(const uint8_t *rgb565)
{
    if (Lvgl_lock(UI_LOCK_MS) != ESP_OK) {
        return;
    }
    if (rgb565) {
        pet_ui_show_frame(rgb565);
    } else {
        pet_ui_clear_pet();
    }
    Lvgl_unlock();
}

static void ui_update(void)
{
    if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
        pet_ui_set_status(&s_status);
        Lvgl_unlock();
    }
}

static void ui_apply_font(void)
{
    if (Lvgl_lock(UI_LOCK_MS) != ESP_OK) {
        return;
    }
    pet_ui_set_font(pet_font_get());
    pet_ui_invalidate_text();
    Lvgl_unlock();
}

/* 触摸回调在 LVGL 任务里触发，不能在这里直接动动画（会重入 LVGL 锁） */
static void on_touch(bool on_pet)
{
    pet_guard_activity();
    if (on_pet) {
        s_tap_pending = true;
    }
}

static void guard_set_brightness(uint8_t percent)
{
    user_display->Set_Backlight(percent);
}

static void guard_set_display_on(bool on)
{
    esp_lcd_panel_disp_on_off(user_display->Get_PanelHandle(), on);
}

static void guard_set_offset(int dx, int dy)
{
    if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
        pet_ui_set_offset(dx, dy);
        Lvgl_unlock();
    }
}

static const pet_guard_ops_t kGuardOps = {
    guard_set_brightness,
    guard_set_display_on,
    guard_set_offset,
};

static const char *guard_level_name(pet_guard_level_t level)
{
    switch (level) {
    case PET_GUARD_DIM: return "dim";
    case PET_GUARD_OFF: return "off";
    default: return "active";
    }
}

static void watchdog_setup(void)
{
    esp_task_wdt_config_t cfg = {
        .timeout_ms = WDT_TIMEOUT_MS,
        .idle_core_mask = 0,
        .trigger_panic = false,
    };
    esp_err_t err = esp_task_wdt_init(&cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(err);
    }
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
}

extern "C" void app_main(void)
{
    Custom_PmicPortInit(&user_i2cbus, 0x34);

    user_display = new DisplayPort(user_i2cbus, BSP_LCD_H_RES, BSP_LCD_V_RES,
                                   BSP_LCD_PCLK, BSP_LCD_DATA0, BSP_LCD_DATA1,
                                   BSP_LCD_DATA2, BSP_LCD_DATA3, BSP_LCD_CS,
                                   BSP_LCD_TOUCH_INT, BSP_LCD_TOUCH_RST,
                                   BSP_LCD_SPI_NUM);
    user_display->DisplayPort_TouchInit();
    Lvgl_PortInit(*user_display);

    if (Lvgl_lock(-1) == ESP_OK) {
        pet_ui_init();
        pet_ui_set_touch_cb(on_touch);
        Lvgl_unlock();
    }

    pet_guard_init(&kGuardOps);

    pet_font_init();
    ui_apply_font();

    ESP_ERROR_CHECK(pet_atlas_init());
    pet_anim_init(on_frame);

    s_status.connected = false;
    ui_update();

    pet_link_init(on_state);
    ESP_LOGI(TAG, "link up, animation %s",
             pet_anim_ready() ? "ready" : "waiting for atlas");

    watchdog_setup();

    pet_action_t shown_action = PET_ACTION_IDLE;
    pet_guard_level_t shown_level = PET_GUARD_ACTIVE;
    bool shown_connected = false;
    bool upload_cleared = false;
    uint32_t atlas_seq = pet_link_atlas_seq();
    uint32_t glyph_seq = pet_link_glyph_seq();

    while (1) {
        pet_link_poll(POLL_TIMEOUT_MS);

        /* 图集上传期间 Flash 帧数据正在被擦写，必须停掉动画，否则会读到花屏数据 */
        if (pet_atlas_uploading()) {
            if (!upload_cleared) {
                upload_cleared = true;
                on_frame(NULL);
            }
            esp_task_wdt_reset();
            continue;
        }
        upload_cleared = false;

        if (pet_link_atlas_seq() != atlas_seq) {
            atlas_seq = pet_link_atlas_seq();
            pet_anim_init(on_frame);
            shown_action = PET_ACTION_IDLE;
            ESP_LOGI(TAG, "atlas updated, animation %s",
                     pet_anim_ready() ? "ready" : "unavailable");
        }

        if (pet_link_glyph_seq() != glyph_seq) {
            glyph_seq = pet_link_glyph_seq();
            ui_apply_font();
            ui_update();
            ESP_LOGI(TAG, "glyphs updated");
        }

        if (s_dirty) {
            s_dirty = false;
            shown_connected = s_status.connected;
            ui_update();
        } else if (shown_connected &&
                   pet_link_ms_since_state() > DISCONNECT_MS) {
            shown_connected = false;
            s_status.connected = false;
            ui_update();
        }

        ui_update_time();

        pet_action_t action = pet_link_action();
        if (action != shown_action) {
            shown_action = action;
            pet_anim_set_action(pet_action_name(action));
        }

        if (s_tap_pending) {
            s_tap_pending = false;
            if (!pet_anim_play_once("jumping")) {
                pet_anim_play_once("waving");
            }
        }

        pet_anim_tick();

        pet_guard_tick(esp_timer_get_time() / 1000,
                       pet_link_ms_since_state() <= DISCONNECT_MS);
        if (pet_guard_level() != shown_level) {
            char msg[64];

            shown_level = pet_guard_level();
            snprintf(msg, sizeof(msg), "screen=%s on=%us", guard_level_name(shown_level),
                     (unsigned)pet_guard_on_seconds());
            pet_link_log(msg);
            ESP_LOGI(TAG, "%s", msg);
        }

        esp_task_wdt_reset();
    }
}
