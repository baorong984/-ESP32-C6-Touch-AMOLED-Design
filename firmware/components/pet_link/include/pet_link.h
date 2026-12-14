#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "pet_ui.h"

#define PET_PROTO_VERSION 1
#define PET_CHUNK_MAX 4096

typedef void (*pet_link_state_cb_t)(const pet_status_t *st);

#ifdef __cplusplus
extern "C" {
#endif

void pet_link_init(pet_link_state_cb_t on_state);
void pet_link_poll(uint32_t timeout_ms);
bool pet_link_send(const char *json_line);

/* 以协议里的 log 消息上报一行设备日志 */
void pet_link_log(const char *msg);

/* 请求主机推送指定皮肤图集（菜单-设置里点选时调用） */
bool pet_link_send_skin_select(const char *pet);

pet_action_t pet_link_action(void);
const char *pet_action_name(pet_action_t action);
int64_t pet_link_ms_since_state(void);
uint32_t pet_link_state_seq(void);
uint32_t pet_link_atlas_seq(void);
uint32_t pet_link_glyph_seq(void);

#ifdef __cplusplus
}
#endif
