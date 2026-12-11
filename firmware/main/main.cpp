#include <esp_log.h>
#include <esp_task_wdt.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "display_bsp.h"
#include "i2c_bsp.h"
#include "lvgl.h"
#include "lvgl_bsp.h"
#include "pet_anim.h"
#include "pet_atlas.h"
#include "pet_font.h"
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

static void on_state(const pet_status_t *st)
{
    s_status = *st;
    s_dirty = true;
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
        Lvgl_unlock();
    }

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

        pet_action_t action = pet_link_action();
        if (action != shown_action) {
            shown_action = action;
            pet_anim_set_action(pet_action_name(action));
        }

        pet_anim_tick();
        esp_task_wdt_reset();
    }
}
