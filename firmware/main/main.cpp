#include <esp_log.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <stdio.h>
#include <string.h>

#include "button_gpio.h"
#include "iot_button.h"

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
#include "qmi8658.h"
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

/* LVGL 任务上下文回调：只记一次点击，动作名在主循环里查图集后投递 */
static bool s_click_toggle;
static void on_pet_click(void)
{
    pet_guard_activity();
    s_tap_pending = true;
}

/* 菜单-设置里点选皮肤：向主机请求推送对应图集 */
static void on_skin_select(const char *skin_id)
{
    pet_guard_activity();
    ESP_LOGI(TAG, "skin select: %s", skin_id);
    pet_link_send_skin_select(skin_id);
}

/* 九宫格磁贴动作（LVGL 任务上下文） */
static const uint8_t kBrightLevels[3] = {100, 60, 30};
static int s_bl_idx;
static volatile bool s_screen_off;

/* 主界面磁贴与物理按键共用；按键路径在主循环持 LVGL 锁后调用 */
static void do_menu_act(int act)
{
    char buf[48];

    pet_guard_activity();

    switch (act) {
    case PET_UI_ACT_FEED:
        pet_anim_play_temp("jumping");
        pet_ui_toast("投喂 OK");
        break;
    case PET_UI_ACT_BRIGHT:
        s_bl_idx = (s_bl_idx + 1) % 3;
        user_display->Set_Backlight(kBrightLevels[s_bl_idx]);
        snprintf(buf, sizeof(buf), "亮度 %u%%", kBrightLevels[s_bl_idx]);
        pet_ui_toast(buf);
        break;
    case PET_UI_ACT_SCREEN_OFF:
        s_screen_off = true;
        user_display->Set_Backlight(0);
        pet_ui_set_screen_off(true);
        break;
    case PET_UI_ACT_WAKE:
        s_screen_off = false;
        user_display->Set_Backlight(kBrightLevels[s_bl_idx]);
        pet_ui_set_screen_off(false);
        break;
    case PET_UI_ACT_SYNC:
        pet_link_send("{\"v\":1,\"type\":\"hello\"}");
        pet_ui_toast("同步 OK");
        break;
    case PET_UI_ACT_SKIN_NEXT: {
        int n = pet_ui_skin_count();
        int cur = -1;
        const char *mine = pet_ui_current_pet();

        for (int i = 0; i < n; i++) {
            if (strcmp(pet_ui_skin_at(i), mine) == 0) {
                cur = i;
                break;
            }
        }
        if (cur < 0) {
            pet_ui_toast("no skin");
            break;
        }
        on_skin_select(pet_ui_skin_at((cur + 1) % n));
        snprintf(buf, sizeof(buf), "换肤 %s", pet_ui_skin_at((cur + 1) % n));
        pet_ui_toast(buf);
        break;
    }
    default:
        break;
    }
}

/* BOOT 键（GPIO9）：button 任务上下文只投递动作，主循环持锁执行 */
static volatile int s_btn_act = -1;

static void on_btn_single(void *handle, void *usr_data)
{
    (void)handle;
    (void)usr_data;
    s_btn_act = PET_UI_ACT_FEED;
}

static void on_btn_double(void *handle, void *usr_data)
{
    (void)handle;
    (void)usr_data;
    s_btn_act = PET_UI_ACT_SKIN_NEXT;
}

static void on_btn_long(void *handle, void *usr_data)
{
    (void)handle;
    (void)usr_data;
    s_btn_act = PET_UI_ACT_SYNC;
}

static void boot_button_init(void)
{
    button_config_t bcfg = {};
    button_gpio_config_t gcfg = {
        .gpio_num = BSP_BUTTON_BOOT,
        .active_level = 0,
        .enable_power_save = false,
        .disable_pull = false,
    };
    button_handle_t btn = NULL;
    ESP_ERROR_CHECK(iot_button_new_gpio_device(&bcfg, &gcfg, &btn));

    button_event_args_t largs = {};
    largs.long_press.press_time = 2000;
    ESP_ERROR_CHECK(iot_button_register_cb(btn, BUTTON_SINGLE_CLICK, NULL, on_btn_single, NULL));
    ESP_ERROR_CHECK(iot_button_register_cb(btn, BUTTON_DOUBLE_CLICK, NULL, on_btn_double, NULL));
    ESP_ERROR_CHECK(iot_button_register_cb(btn, BUTTON_LONG_PRESS_START, &largs, on_btn_long, NULL));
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
        pet_ui_set_click_cb(on_pet_click);
        pet_ui_set_skin_select_cb(on_skin_select);
        pet_ui_set_menu_cb(do_menu_act);
        Lvgl_unlock();
    }

    pet_guard_init(&kGuardOps);

    pet_font_init();
    ui_apply_font();

    ESP_ERROR_CHECK(pet_atlas_init());
    pet_anim_init(on_frame);

    if (Lvgl_lock(-1) == ESP_OK) {
        const pet_atlas_manifest_t *m = pet_atlas_manifest();
        pet_ui_set_current_pet(m ? m->pet : "");
        Lvgl_unlock();
    }

    s_status.connected = false;
    ui_update();

    pet_link_init(on_state);
    ESP_LOGI(TAG, "link up, animation %s",
             pet_anim_ready() ? "ready" : "waiting for atlas");

    watchdog_setup();
    boot_button_init();
    qmi8658_init(&user_i2cbus);

    /* 哨兵初值：保证首轮无条件 set_action，否则无主机时 idle 动画永远不启动 */
    pet_action_t shown_action = (pet_action_t)0xFF;
    pet_guard_level_t shown_level = PET_GUARD_ACTIVE;
    bool shown_connected = false;
    bool upload_cleared = false;
    uint32_t atlas_seq = pet_link_atlas_seq();
    uint32_t glyph_seq = pet_link_glyph_seq();
    TickType_t last_pek = 0;
    /* 初值回拨一个周期，保证开机立刻读一次电量 */
    TickType_t last_batt = xTaskGetTickCount() - pdMS_TO_TICKS(30000);
    TickType_t last_imu = 0;

    while (1) {
        pet_link_poll(POLL_TIMEOUT_MS);

        /* BOOT 键动作：button 任务投递，这里持 LVGL 锁执行 */
        int btn_act = s_btn_act;
        if (btn_act >= 0) {
            s_btn_act = -1;
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                do_menu_act(btn_act);
                Lvgl_unlock();
            }
        }

        /* PWR 键（AXP2101 PEK）短按：息屏/唤醒切换 */
        if (xTaskGetTickCount() - last_pek >= pdMS_TO_TICKS(200)) {
            last_pek = xTaskGetTickCount();
            if (Axp2101_PekShortPressed()) {
                if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                    do_menu_act(s_screen_off ? PET_UI_ACT_WAKE : PET_UI_ACT_SCREEN_OFF);
                    Lvgl_unlock();
                }
            }
        }

        /* 摇一摇：50ms 轮询加速度，摇动触发跳一下（息屏时顺带唤醒） */
        if (xTaskGetTickCount() - last_imu >= pdMS_TO_TICKS(50)) {
            last_imu = xTaskGetTickCount();
            if (qmi8658_shake_event()) {
                if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                    if (s_screen_off) {
                        do_menu_act(PET_UI_ACT_WAKE);
                    }
                    pet_anim_play_temp("jumping");
                    pet_ui_toast("Shake!");
                    Lvgl_unlock();
                }
            }
        }

        /* 每 30s 刷一次顶栏电量 */
        if (xTaskGetTickCount() - last_batt >= pdMS_TO_TICKS(30000)) {
            last_batt = xTaskGetTickCount();
            uint8_t pct = Axp2101_GetBatteryPercent();
            bool charging = Axp2101_IsCharging();
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                pet_ui_set_battery(pct, charging);
                Lvgl_unlock();
            }
        }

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
            shown_action = (pet_action_t)0xFF;
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                const pet_atlas_manifest_t *m = pet_atlas_manifest();
                pet_ui_set_current_pet(m ? m->pet : "");
                Lvgl_unlock();
            }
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
            const char *first;
            const char *second;

            s_tap_pending = false;
            /* 每次点击换一个动作；图集里没有首选动作时退到另一个 */
            first = s_click_toggle ? "waving" : "jumping";
            second = s_click_toggle ? "jumping" : "waving";
            s_click_toggle = !s_click_toggle;
            pet_anim_play_temp(pet_atlas_find_action(first) ? first : second);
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
