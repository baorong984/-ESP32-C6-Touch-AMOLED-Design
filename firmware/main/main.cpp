#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "button_gpio.h"
#include "iot_button.h"

#include "display_bsp.h"
#include "i2c_bsp.h"
#include "lvgl.h"
#include "lvgl_bsp.h"
#include "pcf85063.h"
#include "pet_anim.h"
#include "pet_atlas.h"
#include "pet_audio.h"
#include "pet_cfg.h"
#include "pet_font.h"
#include "pet_guard.h"
#include "pet_icon.h"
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

/* 监控面板数据陈旧阈值：主机 sys 每 3s、svc 每 10s 一帧。
   不套用 state 的 30s/5min 断连规则，否则监控面板会永远误判为未连接 */
#define SYS_STALE_MS 15000
#define SVC_STALE_MS 30000

/* 换向后等一帧再整屏重绘，给面板切换扫描方向留时间 */
#define ROT_SETTLE_MS 20

/* 桌面循环：开启后每分钟在面板 0..2 之间轮换，面板 3（时钟与番茄钟）不参与 */
#define CYCLE_INTERVAL_MS 60000
#define CYCLE_LAST_PANEL 2

/* 朝向序号：0=插口朝下 1=插口朝右 2=插口朝上 3=插口朝左 */
#define ROT_DOWN 0
#define ROT_RIGHT 1
#define ROT_UP 2
#define ROT_LEFT 3

static I2cMasterBus user_i2cbus(BSP_I2C_SCL, BSP_I2C_SDA, BSP_I2C_NUM);
static DisplayPort *user_display = nullptr;

static pet_status_t s_status;
static bool s_dirty;
static volatile bool s_tap_pending;

static pet_sys_t s_sys;
static pet_svc_t s_svc;
static pet_model_t s_model;
static pet_daily_t s_daily;
static pet_notify_t s_notify;
static bool s_sys_dirty;
static bool s_svc_dirty;
static bool s_model_dirty;
static bool s_daily_dirty;
static bool s_notify_dirty;
static bool s_sys_shown;
static bool s_svc_shown;
static bool s_model_shown;
static bool s_daily_shown;

/* 用户配置（开机从 NVS 恢复，变更时落盘） */
static pet_cfg_t s_cfg;
static const uint8_t kBrightLevels[3] = {100, 60, 30};
static int s_bl_idx;
static volatile bool s_screen_off;
static bool s_flip_off;
static bool s_on_battery;
static bool s_low_batt;
static bool s_low_batt_warned;
static bool s_auto_offline_panel;

/* 当前朝向序号；菜单每点一次转 90°，四个方向循环 */
static int s_rot = ROT_DOWN;

/* 时钟基准：开机优先从 PCF85063 硬件 RTC 读入，收到主机 epoch 时同步并校准 RTC */
static int64_t s_epoch_base;
static int64_t s_epoch_at_us;
static int32_t s_tz_min = 480;
static bool s_has_epoch;
static int s_shown_minute = -1;

/* 番茄钟状态（面板 3） */
static pet_pomo_t s_pomo;

/* 主机打字互动状态：超过 1.5s 无新消息自动停打 */
#define TYPING_TIMEOUT_US 1500000LL
/* 每次按键跳 2 帧：typing 动作按「拍下/抬起」交替编排，跳 2 帧保证每键都是一次拍下 */
#define TYPING_STEP_FRAMES 2
static uint8_t s_typing_cps;
static int64_t s_typing_at_us;
static bool s_in_typing;
/* 链路任务写、主循环读：只留最新一次按键的字符，计数用来算这轮该跳几帧 */
static portMUX_TYPE s_key_mux = portMUX_INITIALIZER_UNLOCKED;
static char s_key_text[PET_TYPING_CH_MAX + 1];
static uint32_t s_key_seq;
static uint32_t s_key_seen;

static void save_cfg_now(void)
{
    s_cfg.bl_idx = (uint8_t)s_bl_idx;
    s_cfg.rot = (uint8_t)s_rot;
    s_cfg.tz_min = s_tz_min;
    pet_cfg_save(&s_cfg);
}

static void play_sound_if_allowed(pet_sound_t sound)
{
    if (!s_cfg.mute && !qmi8658_is_face_down()) {
        pet_audio_play(sound);
    }
}

static bool anim_lock_cb(void)
{
    return Lvgl_lock(UI_LOCK_MS) == ESP_OK;
}

static void anim_unlock_cb(void)
{
    Lvgl_unlock();
}

static void on_state(const pet_status_t *st)
{
    s_status = *st;
    s_dirty = true;
    pet_guard_activity();

    if (st->epoch > 0) {
        s_epoch_base = st->epoch;
        s_epoch_at_us = esp_timer_get_time();
        if (st->tz_min != s_tz_min) {
            s_tz_min = st->tz_min;
            save_cfg_now();
        }
        s_has_epoch = true;

        /* 偏差超过 2 秒才写硬件 RTC，避免每帧刷 I2C */
        int64_t rtc_ep = 0;
        if (pcf85063_ready() &&
            (!pcf85063_get_epoch(&rtc_ep) || llabs(st->epoch - rtc_ep) > 2)) {
            if (pcf85063_set_epoch(st->epoch)) {
                ESP_LOGI(TAG, "PCF85063 synced to %lld", (long long)st->epoch);
            }
        }
    }
}

/* 离线重力玩具模式：拔线且无连接时快速进入，防抖 2s */
#define TOY_UNPLUG_DELAY_MS 2000
#define TOY_STEP_MS 33

static bool s_toy_mode;
static bool s_toy_shake_pending;
static TickType_t s_unplug_since;
static TickType_t s_toy_last_step;
static TickType_t s_toy_frame_due;
static const pet_atlas_action_t *s_toy_shown_act;
static uint16_t s_toy_frame_idx;
static pet_meta_t s_meta_pending;
static bool s_meta_dirty;

static const pet_atlas_action_t *toy_pick_atlas_action(pet_toy_act_t act)
{
    const pet_atlas_action_t *a = NULL;
    switch (act) {
    case PET_TOY_ACT_RUN_RIGHT:
        a = pet_atlas_find_action("running-right");
        if (!a) a = pet_atlas_find_action("running");
        break;
    case PET_TOY_ACT_RUN_LEFT:
        a = pet_atlas_find_action("running-left");
        if (!a) a = pet_atlas_find_action("running");
        break;
    case PET_TOY_ACT_JUMP:
        a = pet_atlas_find_action("jumping");
        if (!a) a = pet_atlas_find_action("waving");
        break;
    case PET_TOY_ACT_FAILED:
        a = pet_atlas_find_action("failed");
        if (!a) a = pet_atlas_find_action("waiting");
        break;
    default:
        break;
    }
    if (!a) {
        a = pet_atlas_find_action("idle");
    }
    return a;
}
/* BOOT 键（GPIO9）：button 任务上下文只投递动作，主循环持锁执行 */
static volatile int s_btn_act = -1;

/* 把 QMI8658 原始加速度按当前旋转与镜像映射到屏幕坐标（向右=+X，向下=+Y） */
static void map_accel_to_screen(int16_t rx, int16_t ry, int rot, uint8_t mirror,
                                int16_t *ox, int16_t *oy)
{
    int16_t x = rx;
    int16_t y = ry;

    switch (rot & 3) {
    case ROT_RIGHT:
        x = ry;
        y = (int16_t)(-rx);
        break;
    case ROT_UP:
        x = (int16_t)(-rx);
        y = (int16_t)(-ry);
        break;
    case ROT_LEFT:
        x = (int16_t)(-ry);
        y = rx;
        break;
    default:
        break;
    }
    if (mirror & 1) {
        x = (int16_t)(-x);
    }
    if (mirror & 2) {
        y = (int16_t)(-y);
    }
    *ox = x;
    *oy = y;
}

static void on_pet_meta(const pet_meta_t *meta)
{
    s_meta_pending = *meta;
    s_meta_dirty = true;
}

static void set_toy_mode(bool on)
{
    if (on == s_toy_mode) {
        return;
    }
    s_toy_mode = on;
    s_auto_offline_panel = on;
    s_toy_last_step = xTaskGetTickCount();
    s_toy_frame_due = 0;
    s_toy_shown_act = NULL;
    s_toy_frame_idx = 0;
    s_toy_shake_pending = false;
    s_btn_act = -1;
    s_tap_pending = false;
    /* 保持用户自己设置的音量（避免 28%/45% 在小喇叭上听不清） */
    pet_audio_set_volume(s_cfg.vol);
    if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
        pet_ui_set_toy_mode(on);
        Lvgl_unlock();
    }
    ESP_LOGI(TAG, "toy mode %s", on ? "ON (locked)" : "OFF (unlocked)");
}

/* 监控面板数据不算用户活动：数值跳动不该阻止空闲降亮与熄屏 */
static void on_sys(const pet_sys_t *sys)
{
    s_sys = *sys;
    s_sys_dirty = true;
}

static void on_svc(const pet_svc_t *svc)
{
    s_svc = *svc;
    s_svc_dirty = true;
}

static void on_model(const pet_model_t *model)
{
    s_model = *model;
    s_model_dirty = true;
}

static void on_daily(const pet_daily_t *daily)
{
    s_daily = *daily;
    s_daily_dirty = true;
}

static bool s_screen_off_req;
static bool s_screen_on_req;
static portMUX_TYPE s_screen_mux = portMUX_INITIALIZER_UNLOCKED;

static void on_screen(bool on)
{
    portENTER_CRITICAL(&s_screen_mux);
    if (on) {
        s_screen_on_req = true;
        s_screen_off_req = false;
    } else {
        s_screen_off_req = true;
        s_screen_on_req = false;
    }
    portEXIT_CRITICAL(&s_screen_mux);
}

static void on_notify(const pet_notify_t *n)
{
    s_notify = *n;
    s_notify_dirty = true;
    pet_guard_activity();
}

static void on_typing(uint8_t cps, const char *ch)
{
    s_typing_cps = cps;
    s_typing_at_us = esp_timer_get_time();
    if (cps > 0) {
        pet_guard_activity();
        /* ch 非 NULL 就是一次按键（值可能为空或不可显示），键帽只在有字符时显示 */
        if (ch) {
            size_t n = strlen(ch);

            if (n > PET_TYPING_CH_MAX) {
                n = PET_TYPING_CH_MAX;
            }
            portENTER_CRITICAL(&s_key_mux);
            memcpy(s_key_text, ch, n);
            s_key_text[n] = '\0';
            s_key_seq++;
            portEXIT_CRITICAL(&s_key_mux);
        }
    }
}

/* 取走这轮新到的按键：返回按键次数，text 拿到最新一次字符 */
static uint32_t take_keys(char *text)
{
    uint32_t hits;

    portENTER_CRITICAL(&s_key_mux);
    hits = s_key_seq - s_key_seen;
    s_key_seen = s_key_seq;
    if (hits && text) {
        memcpy(text, s_key_text, sizeof(s_key_text));
    }
    portEXIT_CRITICAL(&s_key_mux);
    return hits;
}

static bool s_cycle_auto;
static TickType_t s_cycle_at;

/* 独立棱镜模式开关（复用 s_cfg.prism_mirror 持久化：0=关，2=开垂直翻转），对面板 0~4 统一生效 */
static inline bool is_prism_mode_on(void)
{
    return s_cfg.prism_mirror == 2;
}

static inline uint8_t current_prism_mirror(void)
{
    return is_prism_mode_on() ? 2 : 0;
}

static void apply_rotation(int rot);

/* 切面板是用户操作：算活动，保存面板到 NVS，并告诉主机现在该推哪一组数据 */
static void on_panel(int idx)
{
    if (s_cycle_auto) {
        /* 自动循环：只让主机换推送内容，不算用户活动、不落盘 */
        pet_link_send_panel(idx);
        return;
    }
    pet_guard_activity();
    s_auto_offline_panel = false;
    s_cfg.panel = (uint8_t)idx;
    s_cycle_at = xTaskGetTickCount();
    save_cfg_now();
    pet_link_send_panel(idx);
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

static uint8_t effective_max_brightness(void)
{
    uint8_t base = kBrightLevels[s_bl_idx];
    if (s_low_batt && base > 30) {
        base = 30;
    } else if (s_on_battery && base > 60) {
        base = 60;
    }
    return base;
}

/* 面板 IO 与 LVGL 刷新共用同一条 SPI：两个任务并发 acquire_bus 会互相卡死在 spi_bus_lock，
   所以主任务侧的面板命令必须先拿 LVGL 锁，保证此刻没有 flush 在用总线 */
static void guard_set_brightness(uint8_t percent)
{
    uint8_t base = effective_max_brightness();

    /* 手动档位与电池节能上限优先；用户手动息屏期间不写亮度 */
    if (!s_screen_off && Lvgl_lock(-1) == ESP_OK) {
        user_display->Set_Backlight(percent < base ? percent : base);
        Lvgl_unlock();
    }
}

static void guard_set_display_on(bool on)
{
    if (Lvgl_lock(-1) == ESP_OK) {
        esp_lcd_panel_disp_on_off(user_display->Get_PanelHandle(), on);
        Lvgl_unlock();
    }
}

static void guard_set_offset(int dx, int dy)
{
    if (!s_screen_off && Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
        pet_ui_set_offset(dx, dy);
        Lvgl_unlock();
    }
}

static void guard_set_layout(int idx)
{
    if (!s_screen_off && Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
        pet_ui_set_layout(idx);
        Lvgl_unlock();
    }
}

static void apply_rotation(int rot)
{
    user_display->Set_Rotation(rot, current_prism_mirror());
    s_rot = rot;
}

static const pet_guard_ops_t kGuardOps = {
    guard_set_brightness,
    guard_set_display_on,
    guard_set_offset,
    guard_set_layout,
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

/* 任意触摸都算用户活动：包一层 LVGL 触摸读取回调，只在按下沿触发一次 */
static lv_indev_read_cb_t s_touch_read;
static bool s_touch_pressed;

static void touch_read_wrap(lv_indev_t *indev, lv_indev_data_t *data)
{
    bool pressed;

    s_touch_read(indev, data);
    pressed = data->state == LV_INDEV_STATE_PRESSED;
    if (pressed && !s_touch_pressed) {
        pet_guard_activity();
    }
    s_touch_pressed = pressed;
}

static void touch_wake_init(void)
{
    lv_indev_t *indev = lv_indev_get_next(NULL);

    if (!indev) {
        return;
    }
    s_touch_read = lv_indev_get_read_cb(indev);
    if (s_touch_read) {
        lv_indev_set_read_cb(indev, touch_read_wrap);
    }
}

static void on_skin_select(const char *skin_id)
{
    pet_guard_activity();
    ESP_LOGI(TAG, "skin select: %s", skin_id);
    pet_link_send_skin_select(skin_id);
}

static void on_skin_fail(const char *pet)
{
    ESP_LOGW(TAG, "skin unavailable: %s", pet ? pet : "");
    if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
        pet_ui_skin_failed(pet);
        Lvgl_unlock();
    }
}

static void pomo_reset_phase(bool is_break)
{
    uint16_t sec = (uint16_t)(is_break ? s_cfg.pomo_break_min : s_cfg.pomo_work_min) * 60u;
    s_pomo.pomo_running = false;
    s_pomo.pomo_break = is_break;
    s_pomo.remain_sec = sec;
    s_pomo.total_sec = sec;
}

/* 九宫格磁贴与面板 3 按钮动作（LVGL 锁内执行） */
static void do_menu_act(int act)
{
    char buf[48];

    pet_guard_activity();

    switch (act) {
    case PET_UI_ACT_PANEL_NEXT:
        pet_ui_set_panel(pet_ui_panel() + 1);
        break;
    case PET_UI_ACT_BRIGHT:
        s_bl_idx = (s_bl_idx + 1) % 3;
        save_cfg_now();
        user_display->Set_Backlight(effective_max_brightness());
        snprintf(buf, sizeof(buf), "亮度 %u%%", effective_max_brightness());
        pet_ui_toast(buf);
        break;
    case PET_UI_ACT_SCREEN_OFF:
        s_screen_off = true;
        user_display->Set_Backlight(0);
        pet_ui_set_screen_off(true);
        break;
    case PET_UI_ACT_WAKE:
        s_screen_off = false;
        s_flip_off = false;
        user_display->Set_Backlight(effective_max_brightness());
        pet_ui_set_screen_off(false);
        break;
    case PET_UI_ACT_CYCLE:
        s_cfg.cycle = !s_cfg.cycle;
        s_cycle_at = xTaskGetTickCount();
        pet_ui_set_cycle_state(s_cfg.cycle);
        save_cfg_now();
        pet_ui_toast(s_cfg.cycle ? "循环开" : "循环关");
        break;
    case PET_UI_ACT_ROTATE: {
        static const char *const kRotNames[4] = {"下", "右", "上", "左"};

        apply_rotation((s_rot + 1) % 4);
        save_cfg_now();
        vTaskDelay(pdMS_TO_TICKS(ROT_SETTLE_MS));
        pet_ui_redraw_all();
        ESP_LOGI(TAG, "rotate %d", s_rot);
        snprintf(buf, sizeof(buf), "旋转 %s", kRotNames[s_rot]);
        pet_ui_toast(buf);
        break;
    }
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
            pet_ui_toast("无可用皮肤");
            break;
        }
        on_skin_select(pet_ui_skin_at((cur + 1) % n));
        snprintf(buf, sizeof(buf), "换肤 %s", pet_ui_skin_at((cur + 1) % n));
        pet_ui_toast(buf);
        break;
    }
    case PET_UI_ACT_MUTE:
        /* 四档循环：低(35%) → 中(70%) → 高(100%) → 静音 → 低 */
        if (s_cfg.mute) {
            s_cfg.mute = false;
            s_cfg.vol = 35;
        } else if (s_cfg.vol <= 45) {
            s_cfg.vol = 70;
        } else if (s_cfg.vol <= 80) {
            s_cfg.vol = 100;
        } else {
            s_cfg.mute = true;
        }
        pet_audio_set_volume(s_cfg.vol);
        pet_audio_set_mute(s_cfg.mute);
        pet_ui_set_sound_state(s_cfg.mute, s_cfg.vol);
        save_cfg_now();
        if (s_cfg.mute) {
            pet_ui_toast("已静音");
        } else {
            pet_ui_toast(s_cfg.vol <= 45 ? "音量 低"
                                         : (s_cfg.vol <= 80 ? "音量 中" : "音量 高"));
            play_sound_if_allowed(PET_SOUND_TAP);
        }
        break;
    case PET_UI_ACT_POMO:
        pet_ui_set_panel(3);
        break;
    case PET_UI_ACT_IMU_TOGGLE:
        s_cfg.imu_gestures = !s_cfg.imu_gestures;
        pet_ui_set_imu_state(s_cfg.imu_gestures);
        save_cfg_now();
        pet_ui_toast(s_cfg.imu_gestures ? "手势开" : "手势关");
        break;
    case PET_UI_ACT_POMO_TOGGLE:
        s_pomo.pomo_running = !s_pomo.pomo_running;
        pet_ui_set_pomo(&s_pomo);
        play_sound_if_allowed(PET_SOUND_TAP);
        break;
    case PET_UI_ACT_POMO_RESET:
        pomo_reset_phase(s_pomo.pomo_break);
        pet_ui_set_pomo(&s_pomo);
        play_sound_if_allowed(PET_SOUND_TAP);
        break;
    case PET_UI_ACT_POMO_MODE:
        pomo_reset_phase(!s_pomo.pomo_break);
        pet_ui_set_pomo(&s_pomo);
        play_sound_if_allowed(PET_SOUND_TAP);
        break;
    case PET_UI_ACT_PRISM: {
        bool next = !is_prism_mode_on();
        s_cfg.prism_mirror = next ? 2 : 0;
        apply_rotation(s_rot);
        pet_guard_set_keep_awake(next);
        pet_ui_set_prism_state(next);
        save_cfg_now();
        vTaskDelay(pdMS_TO_TICKS(ROT_SETTLE_MS));
        pet_ui_redraw_all();
        pet_ui_toast(next ? "棱镜开" : "棱镜关");
        break;
    }
    default:
        break;
    }
}

/* BOOT 键（GPIO9）：button 任务上下文只投递动作，主循环持锁执行 */

static void on_btn_single(void *handle, void *usr_data)
{
    (void)handle;
    (void)usr_data;
    s_btn_act = PET_UI_ACT_PANEL_NEXT;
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
    s_btn_act = PET_UI_ACT_CYCLE;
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

static void log_heap_stats(const char *stage_name)
{
    size_t free_ram = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    size_t min_free = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    ESP_LOGI(TAG, "[heap %s] free=%uB largest=%uB min=%uB",
             stage_name, (unsigned)free_ram, (unsigned)largest, (unsigned)min_free);
}

static void perform_shutdown(const char *reason)
{
    if (Lvgl_lock(-1) == ESP_OK) {
        pet_ui_toast(reason);
        Lvgl_unlock();
    }
    vTaskDelay(pdMS_TO_TICKS(500));
    if (Lvgl_lock(-1) == ESP_OK) {
        user_display->Set_Backlight(0);
        esp_lcd_panel_disp_on_off(user_display->Get_PanelHandle(), false);
        Lvgl_unlock();
    }
    Axp2101_Shutdown();
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

extern "C" void app_main(void)
{
    /* 1. 加载 NVS 持久化配置 */
    pet_cfg_init();
    s_cfg = *pet_cfg_get();
    s_bl_idx = s_cfg.bl_idx;
    s_rot = s_cfg.rot;
    s_tz_min = s_cfg.tz_min;

    Custom_PmicPortInit(&user_i2cbus, 0x34);

    /* 2. 初始化硬件 RTC：若已校准，开机即可在无主机时显示准确时间 */
    if (pcf85063_init(&user_i2cbus)) {
        int64_t rtc_ep = 0;
        if (pcf85063_get_epoch(&rtc_ep)) {
            s_epoch_base = rtc_ep;
            s_epoch_at_us = esp_timer_get_time();
            s_has_epoch = true;
        }
    }

    user_display = new DisplayPort(user_i2cbus, BSP_LCD_H_RES, BSP_LCD_V_RES,
                                   BSP_LCD_PCLK, BSP_LCD_DATA0, BSP_LCD_DATA1,
                                   BSP_LCD_DATA2, BSP_LCD_DATA3, BSP_LCD_CS,
                                   BSP_LCD_TOUCH_INT, BSP_LCD_TOUCH_RST,
                                   BSP_LCD_SPI_NUM);
    user_display->DisplayPort_TouchInit();
    apply_rotation(s_rot);
    Lvgl_PortInit(*user_display);
    ESP_LOGI(TAG, "BOOTSTEP lvgl port ok");
    touch_wake_init();
    ESP_LOGI(TAG, "BOOTSTEP touch_wake ok");

    pomo_reset_phase(false);
    s_on_battery = !Axp2101_IsVbusIn();
    s_pomo.offline = s_on_battery;

    if (Lvgl_lock(-1) == ESP_OK) {
        ESP_LOGI(TAG, "BOOTSTEP lvgl lock taken");
        pet_ui_init();
        ESP_LOGI(TAG, "BOOTSTEP pet_ui_init ok");
        pet_ui_set_click_cb(on_pet_click);
        pet_ui_set_skin_select_cb(on_skin_select);
        pet_ui_set_menu_cb(do_menu_act);
        pet_ui_set_panel_cb(on_panel);
        pet_ui_set_sound_state(s_cfg.mute, s_cfg.vol);
        pet_ui_set_imu_state(s_cfg.imu_gestures);
        pet_ui_set_cycle_state(s_cfg.cycle);
        pet_ui_set_prism_state(is_prism_mode_on());
        pet_ui_set_pomo(&s_pomo);
        if (s_cfg.panel > 0 && s_cfg.panel < PET_UI_PANEL_COUNT) {
            pet_ui_set_panel(s_cfg.panel);
        }
        Lvgl_unlock();
    } else {
        ESP_LOGE(TAG, "BOOTSTEP lvgl lock FAILED");
    }

    pet_guard_init(&kGuardOps);
    ESP_LOGI(TAG, "BOOTSTEP pet_guard_init ok");
    pet_guard_set_battery_mode(s_on_battery);
    pet_guard_set_keep_awake(is_prism_mode_on());

    pet_font_init();
    ESP_LOGI(TAG, "BOOTSTEP pet_font_init ok");
    pet_icon_init();
    ESP_LOGI(TAG, "BOOTSTEP pet_icon_init ok");
    ui_apply_font();
    ESP_LOGI(TAG, "BOOTSTEP ui_apply_font ok");

    ESP_LOGI(TAG, "BOOTSTEP before pet_atlas_init");
    ESP_ERROR_CHECK(pet_atlas_init());
    pet_anim_set_lock_cb(anim_lock_cb, anim_unlock_cb);
    pet_anim_init(on_frame);

    if (Lvgl_lock(-1) == ESP_OK) {
        const pet_atlas_manifest_t *m = pet_atlas_manifest();
        pet_ui_set_current_pet(m ? m->pet : "");
        pet_meta_t saved_meta;
        if (pet_cfg_load_meta(&saved_meta, sizeof(saved_meta))) {
            pet_ui_set_pet_meta(&saved_meta);
        }
        Lvgl_unlock();
    }

    s_status.connected = false;
    ui_update();
    ui_update_time();

    pet_link_init(on_state);
    pet_link_set_sys_cb(on_sys);
    pet_link_set_svc_cb(on_svc);
    pet_link_set_model_cb(on_model);
    pet_link_set_daily_cb(on_daily);
    pet_link_set_skin_fail_cb(on_skin_fail);
    pet_link_set_notify_cb(on_notify);
    pet_link_set_typing_cb(on_typing);
    pet_link_set_screen_cb(on_screen);
    pet_link_set_meta_cb(on_pet_meta);
    pet_link_send_panel(pet_ui_panel());
    ESP_LOGI(TAG, "link up, animation %s",
             pet_anim_ready() ? "ready" : "waiting for atlas");

    watchdog_setup();
    boot_button_init();
    qmi8658_init(&user_i2cbus);

    if (pet_audio_init(&user_i2cbus, BSP_I2S_MCLK, BSP_I2S_BCLK,
                       BSP_I2S_WS, BSP_I2S_DOUT)) {
        pet_audio_set_volume(s_cfg.vol);
        pet_audio_set_mute(s_cfg.mute);
    }

    log_heap_stats("boot_done");

    /* 哨兵初值：保证首轮无条件 set_action，否则无主机时 idle 动画永远不启动 */
    pet_action_t shown_action = (pet_action_t)0xFF;
    pet_guard_level_t shown_level = PET_GUARD_ACTIVE;
    bool shown_connected = false;
    bool has_done_base = false;
    uint16_t last_done_count = 0;
    bool upload_shown = false;
    uint32_t atlas_seq = pet_link_atlas_seq();
    uint32_t glyph_seq = pet_link_glyph_seq();
    uint32_t icon_seq = pet_icon_seq();
    TickType_t last_pek = 0;
    TickType_t last_batt = xTaskGetTickCount() - pdMS_TO_TICKS(30000);
    TickType_t last_vbus = 0;
    TickType_t last_imu = 0;
    s_cycle_at = xTaskGetTickCount();
    TickType_t crit_batt_since = 0;

    while (1) {
        pet_link_poll(POLL_TIMEOUT_MS);

        /* BOOT 键动作（玩具模式下禁用一切切换功能） */
        int btn_act = s_btn_act;
        if (btn_act >= 0) {
            s_btn_act = -1;
            if (!s_toy_mode && Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                do_menu_act(btn_act);
                Lvgl_unlock();
            }
        }

        /* PWR 键（AXP2101 PEK）：短按息屏/唤醒，长按硬件关机 */
        if (xTaskGetTickCount() - last_pek >= pdMS_TO_TICKS(200)) {
            last_pek = xTaskGetTickCount();
            uint8_t pek = Axp2101_PekEvent();
            if (pek == 1) {
                if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                    do_menu_act(s_screen_off ? PET_UI_ACT_WAKE : PET_UI_ACT_SCREEN_OFF);
                    Lvgl_unlock();
                }
            } else if (pek == 2) {
                perform_shutdown("正在关机");
            }
        }

        /* 每 500ms 检查 VBUS 拔插：插线立刻解锁回正常界面，拔线进入手持重力玩具 */
        if (xTaskGetTickCount() - last_vbus >= pdMS_TO_TICKS(500)) {
            last_vbus = xTaskGetTickCount();
            bool on_batt = !Axp2101_IsVbusIn();
            if (on_batt != s_on_battery) {
                s_on_battery = on_batt;
                pet_guard_set_battery_mode(s_on_battery);
                guard_set_brightness(PET_GUARD_BRIGHTNESS_ACTIVE);
                if (s_on_battery) {
                    /* VBUS 已断，USB 串口不可能保持连接：立即退出连接态，避免傻等 30s 超时 */
                    shown_connected = false;
                    has_done_base = false;
                    s_status.connected = false;
                    s_pomo.offline = true;
                    s_unplug_since = xTaskGetTickCount();
                    ui_update();
                } else {
                    s_pomo.offline = false;
                    s_unplug_since = 0;
                    if (s_toy_mode) {
                        set_toy_mode(false);
                    }
                }
                /* 拔插瞬间立即刷新顶栏电量与充电态，避免滞后 30s */
                last_batt = xTaskGetTickCount();
                uint8_t pct = Axp2101_GetBatteryPercent();
                bool charging = Axp2101_IsCharging();
                if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                    pet_ui_set_battery(pct, charging);
                    if (!s_toy_mode) {
                        pet_ui_set_pomo(&s_pomo);
                        pet_ui_toast(s_on_battery ? "电池模式" : "USB供电");
                    }
                    Lvgl_unlock();
                }
            }
            /* 兜底：只要插着 USB 且未在玩具模式误锁，确保随时可下拉菜单 */
            if (!s_on_battery && s_toy_mode && !shown_connected) {
                set_toy_mode(false);
            }
        }

        /* 拔线且无连接超过 2s，自动切换进锁定的重力玩具模式 */
        if (s_on_battery && !shown_connected && !s_toy_mode) {
            if (s_unplug_since == 0) {
                s_unplug_since = xTaskGetTickCount();
            } else if (xTaskGetTickCount() - s_unplug_since >= pdMS_TO_TICKS(TOY_UNPLUG_DELAY_MS)) {
                set_toy_mode(true);
            }
        }

        /* 50ms 轮询 IMU 手势：摇一摇 / 扣屏息屏 / 翻回亮屏 / 轻敲与拿起唤醒 */
        if (xTaskGetTickCount() - last_imu >= pdMS_TO_TICKS(50)) {
            last_imu = xTaskGetTickCount();
            bool sleeping = s_screen_off || (pet_guard_level() == PET_GUARD_OFF);
            qmi_gesture_t g = qmi8658_poll_gesture(sleeping);
            /* 全息棱镜面板开启时，用六轴重力倾角驱动分层视差位移（低通平滑 ±12px） */
            if (!sleeping && pet_ui_panel() == PET_UI_PANEL_PRISM &&
                qmi8658_ready()) {
                static int16_t s_fx, s_fy;
                int16_t ax = 0, ay = 0, az = 0;
                if (qmi8658_accel_mg(&ax, &ay, &az)) {
                    /* 低通滤波防止抖动：重力分量 ±500mg 映射到 ±12px */
                    s_fx = (int16_t)((s_fx * 3 + ax) / 4);
                    s_fy = (int16_t)((s_fy * 3 + ay) / 4);
                    int tx = (int)(s_fx * 12 / 500);
                    int ty = (int)(s_fy * 12 / 500);
                    if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                        pet_ui_set_prism_tilt(tx, ty);
                        Lvgl_unlock();
                    }
                }
            }
            /* 仅在电池玩具模式下响应摇一摇；插线状态下的全部 IMU 手势已彻底移除 */
            if (s_toy_mode && g == QMI_GESTURE_SHAKE) {
                s_toy_shake_pending = true;
                pet_guard_activity();
                if (s_screen_off && Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                    do_menu_act(PET_UI_ACT_WAKE);
                    Lvgl_unlock();
                }
                play_sound_if_allowed(PET_SOUND_TAP);
            }
        }

        /* 每 30s 刷一次顶栏电量 + 低电量保护 */
        if (xTaskGetTickCount() - last_batt >= pdMS_TO_TICKS(30000)) {
            last_batt = xTaskGetTickCount();
            uint8_t pct = Axp2101_GetBatteryPercent();
            bool charging = Axp2101_IsCharging();
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                pet_ui_set_battery(pct, charging);
                Lvgl_unlock();
            }

            if (pct != 0xFF && !charging && pct <= 15) {
                s_low_batt = true;
                guard_set_brightness(30);
                if (!s_low_batt_warned) {
                    s_low_batt_warned = true;
                    if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                        pet_ui_toast("电量低");
                        Lvgl_unlock();
                    }
                    play_sound_if_allowed(PET_SOUND_FAILED);
                }
                if (pct <= 5) {
                    if (crit_batt_since == 0) {
                        crit_batt_since = xTaskGetTickCount();
                        if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                            pet_ui_toast("电量极低");
                            Lvgl_unlock();
                        }
                    } else if (xTaskGetTickCount() - crit_batt_since >= pdMS_TO_TICKS(10000)) {
                        perform_shutdown("低电关机");
                    }
                } else {
                    crit_batt_since = 0;
                }
            } else {
                s_low_batt = false;
                if (charging || (pct != 0xFF && pct >= 20)) {
                    s_low_batt_warned = false;
                }
                crit_batt_since = 0;
            }
        }

        /* 面板 3 今日统计：旧番茄钟已移除，改为接收主机推送的 daily 统计快照 */

        /* 图集上传期间暂停动画 */
        if (pet_atlas_uploading()) {
            if (!upload_shown) {
                upload_shown = true;
                if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                    pet_ui_toast("推送中");
                    Lvgl_unlock();
                }
            }
            esp_task_wdt_reset();
            continue;
        }
        if (upload_shown) {
            upload_shown = false;
            if (!pet_atlas_valid()) {
                pet_anim_init(on_frame);
                shown_action = (pet_action_t)0xFF;
                on_frame(NULL);
                if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                    pet_ui_set_current_pet("");
                    Lvgl_unlock();
                }
                ESP_LOGW(TAG, "atlas upload ended without a valid atlas");
            }
        }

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

        if (pet_icon_seq() != icon_seq) {
            icon_seq = pet_icon_seq();
            if (s_svc_shown && Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                pet_ui_set_svc(&s_svc);
                Lvgl_unlock();
            }
            ESP_LOGI(TAG, "icons updated");
        }

        /* 主机联动息屏 / 唤醒（锁屏 / 休眠 / 关机 → 立即息屏；解锁 / 恢复 → 立即唤醒） */
        bool req_off = false;
        bool req_on = false;
        portENTER_CRITICAL(&s_screen_mux);
        req_off = s_screen_off_req;
        req_on = s_screen_on_req;
        s_screen_off_req = false;
        s_screen_on_req = false;
        portEXIT_CRITICAL(&s_screen_mux);
        if (req_off) {
            if (!s_screen_off && Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                /* 不调 pet_guard_activity()，避免把已经 PET_GUARD_OFF 的面板又唤醒 */
                s_screen_off = true;
                user_display->Set_Backlight(0);
                pet_ui_set_screen_off(true);
                Lvgl_unlock();
            }
        } else if (req_on) {
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                do_menu_act(PET_UI_ACT_WAKE);
                Lvgl_unlock();
            }
        }

        /* 主机推送的 PET 配色与外观特征 */
        if (s_meta_dirty) {
            s_meta_dirty = false;
            pet_cfg_save_meta(&s_meta_pending, sizeof(s_meta_pending));
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                pet_ui_set_pet_meta(&s_meta_pending);
                Lvgl_unlock();
            }
            ESP_LOGI(TAG, "pet.meta saved: %s body=#%06lX ear=%u",
                     s_meta_pending.pet, (unsigned long)s_meta_pending.body,
                     s_meta_pending.ear_style);
        }

        /* 一次性事件提醒气泡（玩具模式下屏蔽） */
        if (s_notify_dirty) {
            s_notify_dirty = false;
            if (!s_toy_mode) {
                if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                    if (s_screen_off && !s_flip_off) {
                        do_menu_act(PET_UI_ACT_WAKE);
                    }
                    pet_ui_show_notify(&s_notify);
                    Lvgl_unlock();
                }
                if (s_notify.sound) {
                    pet_sound_t snd = PET_SOUND_TAP;
                    if (s_notify.level == PET_NOTIFY_ERROR) {
                        snd = PET_SOUND_FAILED;
                    } else if (s_notify.level == PET_NOTIFY_WARN) {
                        snd = PET_SOUND_WAITING;
                    } else if (s_notify.level == PET_NOTIFY_OK) {
                        snd = PET_SOUND_DONE;
                    }
                    play_sound_if_allowed(snd);
                }
            }
        }

        if (s_dirty) {
            bool was_connected = shown_connected;
            s_dirty = false;
            shown_connected = s_status.connected;
            ui_update();
            if (shown_connected) {
                /* 任务「已结束」计数递增：播放完成提示音 + 挥手/跳跃庆祝动作 */
                if (has_done_base && s_status.counts[3] > last_done_count) {
                    pet_anim_play_temp(pet_atlas_find_action("waving") ? "waving"
                                                                       : "jumping");
                    play_sound_if_allowed(PET_SOUND_DONE);
                }
                last_done_count = s_status.counts[3];
                has_done_base = true;
            }
            if (!was_connected && shown_connected) {
                s_pomo.offline = false;
                s_unplug_since = 0;
                if (s_toy_mode) {
                    set_toy_mode(false);
                }
                if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                    pet_ui_set_pomo(&s_pomo);
                    Lvgl_unlock();
                }
            }
        } else if (shown_connected &&
                   pet_link_ms_since_state() > DISCONNECT_MS) {
            shown_connected = false;
            has_done_base = false;
            s_status.connected = false;
            ui_update();
            s_pomo.offline = s_on_battery;
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                pet_ui_set_pomo(&s_pomo);
                Lvgl_unlock();
            }
            /* 仅在拔线电池模式下自动锁入玩具模式；插线时保持正常界面可下拉 */
            if (s_on_battery) {
                set_toy_mode(true);
            }
        }

        if (s_sys_dirty) {
            s_sys_dirty = false;
            s_sys_shown = true;
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                pet_ui_set_sys(&s_sys);
                Lvgl_unlock();
            }
        } else if (s_sys_shown && pet_link_ms_since_sys() > SYS_STALE_MS) {
            s_sys_shown = false;
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                pet_ui_set_sys(NULL);
                Lvgl_unlock();
            }
        }

        if (s_svc_dirty) {
            s_svc_dirty = false;
            s_svc_shown = true;
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                pet_ui_set_svc(&s_svc);
                Lvgl_unlock();
            }
        } else if (s_svc_shown && pet_link_ms_since_svc() > SVC_STALE_MS) {
            s_svc_shown = false;
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                pet_ui_set_svc(NULL);
                Lvgl_unlock();
            }
        }

        if (s_model_dirty) {
            s_model_dirty = false;
            s_model_shown = true;
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                pet_ui_set_model(&s_model);
                Lvgl_unlock();
            }
        } else if (s_model_shown && pet_link_ms_since_model() > SVC_STALE_MS) {
            s_model_shown = false;
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                pet_ui_set_model(NULL);
                Lvgl_unlock();
            }
        }

        if (s_daily_dirty) {
            s_daily_dirty = false;
            s_daily_shown = true;
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                pet_ui_set_daily(&s_daily);
                Lvgl_unlock();
            }
        } else if (s_daily_shown && pet_link_ms_since_daily() > SVC_STALE_MS) {
            s_daily_shown = false;
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                pet_ui_set_daily(NULL);
                Lvgl_unlock();
            }
        }

        /* 桌面循环：每分钟在面板 0..2 之间轮换；息屏、棱镜模式或离线强制时钟面板时暂停 */
        if (s_cfg.cycle && !s_screen_off && !s_auto_offline_panel &&
            !is_prism_mode_on() &&
            pet_guard_level() != PET_GUARD_OFF &&
            xTaskGetTickCount() - s_cycle_at >= pdMS_TO_TICKS(CYCLE_INTERVAL_MS)) {
            s_cycle_at = xTaskGetTickCount();
            if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                int cur = pet_ui_panel();
                s_cycle_auto = true;
                pet_ui_set_panel(cur < CYCLE_LAST_PANEL ? cur + 1 : 0);
                s_cycle_auto = false;
                Lvgl_unlock();
            }
        }

        ui_update_time();

        /* 玩具模式主循环：30fps 物理与朝向翻身 + 按图集 fps 抽帧播放真实桌宠像素版 */
        if (s_toy_mode) {
            TickType_t now = xTaskGetTickCount();
            bool toy_hit = false;
            if (!s_screen_off && pet_guard_level() != PET_GUARD_OFF &&
                now - s_toy_last_step >= pdMS_TO_TICKS(TOY_STEP_MS)) {
                uint32_t dt_ms = (uint32_t)((now - s_toy_last_step) * portTICK_PERIOD_MS);
                s_toy_last_step = now;
                int16_t rx = 0, ry = 0, rz = 0;
                if (qmi8658_ready() && qmi8658_accel_mg(&rx, &ry, &rz)) {
                    static int16_t s_prev_sx, s_prev_sy;
                    int16_t sx = 0, sy = 0;
                    map_accel_to_screen(rx, ry, s_rot, current_prism_mirror(), &sx, &sy);
                    /* 明显倾斜/转动视为用户正在手持把玩，重置电池空闲熄屏计时 */
                    int d = (sx > s_prev_sx ? sx - s_prev_sx : s_prev_sx - sx) +
                            (sy > s_prev_sy ? sy - s_prev_sy : s_prev_sy - sy);
                    if (d > 260) {
                        pet_guard_activity();
                        s_prev_sx = sx;
                        s_prev_sy = sy;
                    }
                    bool shake = s_toy_shake_pending;
                    s_toy_shake_pending = false;
                    if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                        pet_ui_toy_step(sx, sy, shake, dt_ms);
                        toy_hit = pet_ui_toy_take_hit();
                        Lvgl_unlock();
                    }
                }
            }
            if (toy_hit) {
                play_sound_if_allowed(PET_SOUND_TAP);
            }
            /* 从 Flash 读取真实桌宠动作帧，复用 pet_anim 单帧缓冲降采样成 48x48 像素风 */
            if (!s_screen_off && pet_guard_level() != PET_GUARD_OFF &&
                pet_atlas_valid() && now >= s_toy_frame_due) {
                const pet_atlas_action_t *a = toy_pick_atlas_action(pet_ui_toy_action());
                if (a && a->count > 0) {
                    if (a != s_toy_shown_act) {
                        s_toy_shown_act = a;
                        s_toy_frame_idx = 0;
                    }
                    uint16_t idx = (uint16_t)(a->first + (s_toy_frame_idx % a->count));
                    s_toy_frame_idx = (uint16_t)((s_toy_frame_idx + 1) % a->count);
                    uint8_t *buf = pet_anim_buf();
                    if (Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                        if (pet_atlas_read_frame(idx, buf, PET_UI_FRAME_W * PET_UI_FRAME_H * 2) == ESP_OK) {
                            pet_ui_toy_set_frame(buf);
                        }
                        Lvgl_unlock();
                    }
                    uint16_t fps = a->fps ? a->fps : 6;
                    if (fps < 4) fps = 4;
                    if (fps > 12) fps = 12;
                    s_toy_frame_due = now + pdMS_TO_TICKS(1000 / fps);
                } else {
                    s_toy_frame_due = now + pdMS_TO_TICKS(500);
                }
            }
            s_tap_pending = false;
            (void)take_keys(NULL);
            pet_guard_tick(esp_timer_get_time() / 1000, false);
            esp_task_wdt_reset();
            continue;
        }

        pet_action_t action = pet_link_action();
        bool typing_now = (s_typing_cps > 0) &&
                          ((esp_timer_get_time() - s_typing_at_us) < TYPING_TIMEOUT_US);
        if (!typing_now && s_typing_cps > 0) {
            s_typing_cps = 0;
        }

        bool action_changed = (action != shown_action);
        if (action_changed) {
            bool first_init = (shown_action == (pet_action_t)0xFF);
            shown_action = action;
            if (!first_init && shown_connected) {
                if (action == PET_ACTION_FAILED) {
                    play_sound_if_allowed(PET_SOUND_FAILED);
                } else if (action == PET_ACTION_WAITING) {
                    play_sound_if_allowed(PET_SOUND_WAITING);
                }
            }
        }

        /* 打字最高优先级：与会话四态无关，与 PC 悬浮窗一致；停打后恢复当前会话动作 */
        if (typing_now) {
            uint16_t fps = (uint16_t)(8 + s_typing_cps);
            char key[PET_TYPING_CH_MAX + 1] = {0};
            uint32_t hits;

            if (fps > 22) {
                fps = 22;
            }
            pet_anim_set_fps_override(fps);
            if (!s_in_typing) {
                const char *act = pet_atlas_find_action("typing")
                                      ? "typing"
                                      : (pet_atlas_find_action("running") ? "running"
                                                                          : "waving");
                s_in_typing = true;
                pet_anim_set_action(act);
            }

            hits = take_keys(key);
            if (hits) {
                /* 积压的按键按 2 次封顶：卡顿后不一口气跳太多帧 */
                pet_anim_advance((uint8_t)(TYPING_STEP_FRAMES *
                                           (hits > 2 ? 2 : hits)));
                if (key[0] && Lvgl_lock(UI_LOCK_MS) == ESP_OK) {
                    pet_ui_show_key(key, pet_anim_strike_left());
                    Lvgl_unlock();
                }
            }
        } else if (s_in_typing || action_changed) {
            s_in_typing = false;
            pet_anim_set_fps_override(0);
            pet_anim_set_action(pet_action_name(action));
            /* 停打时把残留按键计数清掉，免得下次开打补跳并亮出旧字符 */
            (void)take_keys(NULL);
        }

        if (s_tap_pending) {
            const char *first;
            const char *second;

            s_tap_pending = false;
            first = s_click_toggle ? "waving" : "jumping";
            second = s_click_toggle ? "jumping" : "waving";
            s_click_toggle = !s_click_toggle;
            pet_anim_play_temp(pet_atlas_find_action(first) ? first : second);
            play_sound_if_allowed(PET_SOUND_TAP);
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
