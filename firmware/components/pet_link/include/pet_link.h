#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "pet_ui.h"

#define PET_PROTO_VERSION 1
#define PET_CHUNK_MAX 4096
/* typing.ch 的字符上限：ASCII 单字符，或 SPC / ENT / BSP / TAB 这类兜底词 */
#define PET_TYPING_CH_MAX 3

typedef void (*pet_link_state_cb_t)(const pet_status_t *st);
typedef void (*pet_link_sys_cb_t)(const pet_sys_t *sys);
typedef void (*pet_link_svc_cb_t)(const pet_svc_t *svc);
typedef void (*pet_link_model_cb_t)(const pet_model_t *model);
typedef void (*pet_link_daily_cb_t)(const pet_daily_t *daily);
typedef void (*pet_link_skin_fail_cb_t)(const char *pet);
typedef void (*pet_link_notify_cb_t)(const pet_notify_t *notify);
typedef void (*pet_link_typing_cb_t)(uint8_t cps, const char *ch);
typedef void (*pet_link_screen_cb_t)(bool on);
typedef void (*pet_link_meta_cb_t)(const pet_meta_t *meta);

#ifdef __cplusplus
extern "C" {
#endif

void pet_link_init(pet_link_state_cb_t on_state);

/* 面板 1/2 数据回调；主机按当前面板按需推送，没推的面板不会回调 */
void pet_link_set_sys_cb(pet_link_sys_cb_t cb);
void pet_link_set_svc_cb(pet_link_svc_cb_t cb);
void pet_link_set_model_cb(pet_link_model_cb_t cb);
void pet_link_set_daily_cb(pet_link_daily_cb_t cb);

/* 主机回 skin.fail：它推不了设备请求的皮肤（没有镜像或正在忙） */
void pet_link_set_skin_fail_cb(pet_link_skin_fail_cb_t cb);

/* 主机推送一次性事件提醒气泡 */
void pet_link_set_notify_cb(pet_link_notify_cb_t cb);

/* 主机推送打字速率（每秒按键数 0..30）；ch 非 NULL 表示这是一次按键（空串表示没有可显示字符），
   NULL 表示只是手速心跳 */
void pet_link_set_typing_cb(pet_link_typing_cb_t cb);

/* 主机联动控制屏幕开关（锁屏 / 休眠 / 关机 → false；解锁 / 恢复 → true） */
void pet_link_set_screen_cb(pet_link_screen_cb_t cb);

/* 主机推送 PET 配色与外观特征（离线重力玩具小人使用） */
void pet_link_set_meta_cb(pet_link_meta_cb_t cb);

void pet_link_poll(uint32_t timeout_ms);
bool pet_link_send(const char *json_line);

/* 以协议里的 log 消息上报一行设备日志 */
void pet_link_log(const char *msg);

/* 请求主机推送指定皮肤图集（菜单-设置里点选时调用） */
bool pet_link_send_skin_select(const char *pet);

/* 上报当前面板，主机据此开关对应面板的数据推送 */
bool pet_link_send_panel(int idx);

pet_action_t pet_link_action(void);
const char *pet_action_name(pet_action_t action);
int64_t pet_link_ms_since_state(void);
int64_t pet_link_ms_since_sys(void);
int64_t pet_link_ms_since_svc(void);
int64_t pet_link_ms_since_model(void);
int64_t pet_link_ms_since_daily(void);
uint32_t pet_link_state_seq(void);
uint32_t pet_link_atlas_seq(void);
uint32_t pet_link_glyph_seq(void);

#ifdef __cplusplus
}
#endif
