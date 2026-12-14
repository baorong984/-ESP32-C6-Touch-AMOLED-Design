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

/* 自动旋转：新方向要稳定 1s 才切；平放或斜靠过陡时不判 */
#define ROT_STABLE_MS 1000
#define ROT_MIN_UP_MG 500
/* 换向后等一帧再整屏重绘，给面板切换扫描方向留时间 */
#define ROT_SETTLE_MS 20

static I2cMasterBus user_i2cbus(BSP_I2C_SCL, BSP_I2C_SDA, BSP_I2C_NUM);
static DisplayPort *user_display = nullptr;

static pet_status_t s_status;
static bool s_dirty;
static volatile bool s_tap_pending;

/* 手动亮度档位；guard 的自动亮度以它为上限，声明在 guard 回调之前 */
static const uint8_t kBrightLevels[3] = {100, 60, 30};
static int s_bl_idx;
static volatile bool s_screen_off;

/* 自动旋转：开关、当前朝向、待确认的新朝向及其起始时刻 */
static bool s_auto_rotate = true;
static bool s_flipped;
static int s_pend_flip = -1;
static int64_t s_pend_ms;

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
    uint8_t base = kBrightLevels[s_bl_idx];

    /* 手动档位优先：活动态恢复用户档位，降亮态只在用户档位之下取低；
       用户手动息屏期间不写亮度，否则 guard 会把背光重新点亮 */
    if (!s_screen_off) {
        user_display->Set_Backlight(percent < base ? percent : base);
    }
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

/* 屏幕"上方"对应 IMU 的哪个轴、哪个方向：立正时该轴读数应约 -1000mg（重力朝下）。
   真机实测不符就改这两项——轴选错改 ROT_UP_AXIS，方向反了把 ROT_UP_SIGN 取反。 */
#define ROT_UP_AXIS 1 /* 0=x 1=y */
#define ROT_UP_SIGN 1 /* +1：IMU 正轴 = 屏幕上方 */

/* 返回 0=正放 1=倒置 -1=不判定（平放、斜靠过陡或数据不足） */
static int rotate_want(int16_t ax, int16_t ay, int16_t az)
{
    int up = (ROT_UP_AXIS == 0 ? ax : ay) * ROT_UP_SIGN;
    int up_abs = up < 0 ? -up : up;
    int az_abs = az < 0 ? -az : az;

    /* 重力主要落在屏幕法向（平放桌面，或斜靠超过约 45°）时方向没有意义，保持当前朝向 */
    if (up_abs < ROT_MIN_UP_MG || up_abs <= az_abs) {
        return -1;
    }
    return up > 0 ? 1 : 0;
}

static void apply_rotation(bool flipped)
{
    user_display->Set_Flip180(flipped);
    s_flipped = flipped;
}

/* 面板换向只改 GRAM 的读写映射，屏上旧内容不会跟着转，而 LVGL 只重绘脏区，
   翻转几次新旧内容就叠成花屏。所以每次换向都要整屏重绘，把所有像素按新方向重写。 */
static void rotate_redraw(void)
{
    vTaskDelay(pdMS_TO_TICKS(ROT_SETTLE_MS));
    if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
        pet_ui_redraw_all();
        Lvgl_unlock();
    }
}

static void rotate_poll(int16_t ax, int16_t ay, int16_t az)
{
    int64_t now_ms = esp_timer_get_time() / 1000;
    int want = s_auto_rotate ? rotate_want(ax, ay, az) : -1;

    if (want < 0 || want == (int)s_flipped) {
        s_pend_flip = -1;
        return;
    }
    if (s_pend_flip != want) {
        s_pend_flip = want;
        s_pend_ms = now_ms;
        return;
    }
    if (now_ms - s_pend_ms < ROT_STABLE_MS) {
        return;
    }
    apply_rotation(want != 0);
    s_pend_flip = -1;
    ESP_LOGI(TAG, "rotate %s (ax=%d ay=%d az=%d)", s_flipped ? "180" : "0",
             ax, ay, az);
    rotate_redraw();
}

/* 临时探针：BOOT 单击逐个试 MADCTL，找出"按钮朝上时人物为正"的那个值。
   定完把 ROT_PROBE 置 0。探针期间自动旋转关闭，避免和试探值打架。 */
#define ROT_PROBE 1

#if ROT_PROBE
#define PROBE_COUNT ((int)(sizeof(kMadctlProbe) / sizeof(kMadctlProbe[0])))
static const uint8_t kMadctlProbe[] = {
    0xF0, 0x00, 0x10, 0x20, 0x40, 0x50, 0x60, 0x70,
    0x80, 0x90, 0xA0, 0xB0, 0xC0, 0xD0, 0xE0, 0x30,
};
static int s_probe_idx;

static void probe_apply(void)
{
    uint8_t v = kMadctlProbe[s_probe_idx];
    char buf[16];

    user_display->Set_Madctl(v);
    ESP_LOGI(TAG, "probe madctl=0x%02X (%d/%d)", v, s_probe_idx + 1, PROBE_COUNT);
    rotate_redraw();
    if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
        snprintf(buf, sizeof(buf), "0x%02X", v);
        pet_ui_toast(buf);
        Lvgl_unlock();
    }
}

static void probe_next(void)
{
    s_probe_idx = (s_probe_idx + 1) % PROBE_COUNT;
    probe_apply();
}
#endif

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

/* 九宫格磁贴动作（LVGL 任务上下文）；主界面磁贴与物理按键共用，
   按键路径在主循环持 LVGL 锁后调用 */
static void do_menu_act(int act)
{
    char buf[48];

    pet_guard_activity();

    /* toast 走主机字体，中文不在固定文案里会缺字显示方框，所以一律用 ASCII */
    switch (act) {
    case PET_UI_ACT_FEED:
        pet_anim_play_temp("jumping");
        pet_ui_toast("Feed OK");
        break;
    case PET_UI_ACT_BRIGHT:
        s_bl_idx = (s_bl_idx + 1) % 3;
        user_display->Set_Backlight(kBrightLevels[s_bl_idx]);
        snprintf(buf, sizeof(buf), "Bright %u%%", kBrightLevels[s_bl_idx]);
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
        pet_ui_toast("Sync OK");
        break;
    case PET_UI_ACT_ROTATE:
        /* 关掉开关就转回默认方向，避免"关了却还是倒的" */
        s_auto_rotate = !s_auto_rotate;
        s_pend_flip = -1;
        if (!s_auto_rotate && s_flipped) {
            apply_rotation(false);
            /* 这里已经在 LVGL 锁内（或 LVGL 任务上下文），不能再走 rotate_redraw 取锁 */
            vTaskDelay(pdMS_TO_TICKS(ROT_SETTLE_MS));
            pet_ui_redraw_all();
        }
        pet_ui_set_rotate_state(s_auto_rotate);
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
        snprintf(buf, sizeof(buf), "Skin %s", pet_ui_skin_at((cur + 1) % n));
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

#if ROT_PROBE
    s_auto_rotate = false;
    pet_ui_set_rotate_state(false);
    probe_apply();
#endif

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
#if ROT_PROBE
            if (btn_act == PET_UI_ACT_FEED) {
                probe_next();
            } else
#endif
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
            int16_t ax, ay, az;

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
            if (qmi8658_accel_mg(&ax, &ay, &az)) {
                rotate_poll(ax, ay, az);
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
