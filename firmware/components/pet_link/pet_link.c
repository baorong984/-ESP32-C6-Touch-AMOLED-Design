#include "pet_link.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "pet_atlas.h"
#include "pet_crc.h"
#include "pet_font.h"
#include "pet_icon.h"

static const char *TAG = "pet_link";

#define RX_RING_SIZE 8192
#define TX_RING_SIZE 1024
/* 单行 JSON 上限：满载 glyph.begin（32 个字形）实测 2367 字节，
   真实桌宠的 atlas.begin（9 个动作）551 字节，512 会直接 err(toobig) */
#define PET_LINE_MAX 4096
#define READ_CHUNK 256
#define SEND_TIMEOUT_MS 50
#define CHUNK_TIMEOUT_US 2000000
/* begin 之后这么久没有任何块进展就放弃上传：主机掉线时不能让设备一直停在上传态 */
#define ATLAS_IDLE_TIMEOUT_US 15000000
#define ATLAS_W 192
#define ATLAS_H 208
#define CP_SCAN_MAX 96
#define REQ_MAX PET_FONT_GLYPH_MAX

/* 面板数据还没到过时的时间戳：远早于开机，任何陈旧阈值都判为过期 */
#define NEVER_US (-(int64_t)1000 * 1000 * 1000)

typedef enum {
    CHUNK_NONE = 0,
    CHUNK_ATLAS,
    CHUNK_GLYPHS,
    CHUNK_ICON,
} chunk_target_t;

static pet_link_state_cb_t s_on_state;
static pet_link_sys_cb_t s_on_sys;
static pet_link_svc_cb_t s_on_svc;
static pet_link_model_cb_t s_on_model;
static pet_link_daily_cb_t s_on_daily;
static pet_link_skin_fail_cb_t s_on_skin_fail;
static pet_link_notify_cb_t s_on_notify;
static pet_link_typing_cb_t s_on_typing;
static pet_link_screen_cb_t s_on_screen;
static pet_link_meta_cb_t s_on_meta;
static pet_action_t s_action = PET_ACTION_IDLE;
static int64_t s_last_state_us;
static int64_t s_last_sys_us = NEVER_US;
static int64_t s_last_svc_us = NEVER_US;
static int64_t s_last_model_us = NEVER_US;
static int64_t s_last_daily_us = NEVER_US;
static int64_t s_atlas_last_us;
static uint32_t s_state_seq;
static uint32_t s_atlas_seq;
static uint32_t s_glyph_seq;
static size_t s_glyph_bytes;
static char s_last_label[PET_UI_LABEL_MAX];
static bool s_glyph_saturated;
static int s_panel_idx;

static char s_line[PET_LINE_MAX];
static size_t s_line_len;
static bool s_line_overflow;
static uint8_t s_rx[READ_CHUNK];

/* 已经向主机要过的图标 key：主机不响应时不能每帧都再要一遍 */
static char s_icon_req[PET_ICON_MAX][PET_ICON_KEY_MAX];
static size_t s_icon_req_count;

static struct {
    bool active;
    bool expect_nl;
    chunk_target_t target;
    size_t len;
    size_t pos;
    size_t offset;
    size_t total;
    uint32_t seq;
    uint32_t crc;
    int64_t last_us;
    char key[PET_ICON_KEY_MAX];
    uint8_t buf[PET_CHUNK_MAX];
} s_chunk;

static void copy_str(char *dst, size_t dst_size, const char *src)
{
    size_t n = strlen(src);
    if (n >= dst_size) {
        n = dst_size - 1;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static uint16_t json_u16(const cJSON *obj, const char *key)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!cJSON_IsNumber(item) || item->valuedouble < 0) {
        return 0;
    }
    return item->valuedouble > 0xFFFF ? 0xFFFF : (uint16_t)item->valuedouble;
}

static uint32_t json_u32(const cJSON *obj, const char *key)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!cJSON_IsNumber(item) || item->valuedouble < 0) {
        return 0;
    }
    return (uint32_t)item->valuedouble;
}

static int32_t json_i32(const cJSON *obj, const char *key)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsNumber(item) ? (int32_t)item->valuedouble : 0;
}

static bool json_is_true(const cJSON *obj, const char *key)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsTrue(item);
}

const char *pet_action_name(pet_action_t action)
{
    switch (action) {
    case PET_ACTION_RUNNING: return "running";
    case PET_ACTION_WAITING: return "waiting";
    case PET_ACTION_FAILED: return "failed";
    default: return "idle";
    }
}

static bool action_from_name(const char *name, pet_action_t *out)
{
    if (strcmp(name, "idle") == 0) {
        *out = PET_ACTION_IDLE;
    } else if (strcmp(name, "running") == 0) {
        *out = PET_ACTION_RUNNING;
    } else if (strcmp(name, "waiting") == 0) {
        *out = PET_ACTION_WAITING;
    } else if (strcmp(name, "failed") == 0) {
        *out = PET_ACTION_FAILED;
    } else {
        return false;
    }
    return true;
}

static pet_action_t derive_action(const pet_status_t *st)
{
    if (st->counts[0] > 0) {
        return PET_ACTION_FAILED;
    }
    if (st->counts[1] > 0) {
        return PET_ACTION_RUNNING;
    }
    if (st->counts[2] > 0) {
        return PET_ACTION_WAITING;
    }
    return PET_ACTION_IDLE;
}

bool pet_link_send(const char *json_line)
{
    size_t len = strlen(json_line);
    int written = usb_serial_jtag_write_bytes(json_line, len,
                                              pdMS_TO_TICKS(SEND_TIMEOUT_MS));
    if (written != (int)len) {
        return false;
    }
    usb_serial_jtag_write_bytes("\n", 1, pdMS_TO_TICKS(SEND_TIMEOUT_MS));
    return true;
}

void pet_link_log(const char *msg)
{
    char buf[192];

    snprintf(buf, sizeof(buf),
             "{\"v\":%d,\"type\":\"log\",\"level\":\"info\",\"msg\":\"%s\"}",
             PET_PROTO_VERSION, msg ? msg : "");
    pet_link_send(buf);
}

bool pet_link_send_skin_select(const char *pet)
{
    char buf[96];

    snprintf(buf, sizeof(buf),
             "{\"v\":%d,\"type\":\"skin.select\",\"pet\":\"%s\"}",
             PET_PROTO_VERSION, pet);
    return pet_link_send(buf);
}

bool pet_link_send_panel(int idx)
{
    char buf[64];

    s_panel_idx = idx;
    snprintf(buf, sizeof(buf), "{\"v\":%d,\"type\":\"panel\",\"idx\":%d}",
             PET_PROTO_VERSION, idx);
    return pet_link_send(buf);
}

/* 主机侧重连时靠 hello 应答把当前面板带回去，否则它不知道该推哪一组数据 */
static void send_panel(void)
{
    char buf[64];

    snprintf(buf, sizeof(buf), "{\"v\":%d,\"type\":\"panel\",\"idx\":%d}",
             PET_PROTO_VERSION, s_panel_idx);
    pet_link_send(buf);
}

static void send_err(const char *reason)
{
    char buf[96];
    snprintf(buf, sizeof(buf), "{\"v\":%d,\"type\":\"err\",\"reason\":\"%s\"}",
             PET_PROTO_VERSION, reason);
    pet_link_send(buf);
}

static void send_ack(uint32_t seq)
{
    char buf[64];
    snprintf(buf, sizeof(buf), "{\"v\":%d,\"type\":\"ack\",\"seq\":%u}",
             PET_PROTO_VERSION, (unsigned)seq);
    pet_link_send(buf);
}

static void send_nack(uint32_t seq, const char *reason, uint32_t expected,
                      uint32_t got)
{
    char buf[128];
    snprintf(buf, sizeof(buf),
             "{\"v\":%d,\"type\":\"nack\",\"seq\":%u,\"reason\":\"%s\","
             "\"expected\":%u,\"got\":%u}",
             PET_PROTO_VERSION, (unsigned)seq, reason, (unsigned)expected,
             (unsigned)got);
    pet_link_send(buf);
}

static void send_ready(void)
{
    const pet_atlas_manifest_t *m = pet_atlas_manifest();
    const lv_font_t *font = pet_font_get();
    char buf[320];

    snprintf(buf, sizeof(buf),
             "{\"v\":%d,\"type\":\"ready\",\"fw\":\"0.1.0\",\"proto\":%d,"
             "\"pet\":\"%s\",\"atlas_crc\":%u,"
             "\"font\":{\"size\":%d,\"line_height\":%d,\"base_line\":%d,"
             "\"glyph_h_max\":%d},"
             "\"icon\":{\"size\":%d,\"max\":%d}}",
             PET_PROTO_VERSION, PET_PROTO_VERSION, m ? m->pet : "",
             m ? (unsigned)m->crc : 0u, PET_FONT_SIZE_MAX,
             (int)font->line_height, (int)font->base_line,
             PET_FONT_GLYPH_H_MAX, PET_ICON_SIZE, PET_ICON_MAX);
    pet_link_send(buf);
}

/* key 会原样拼进 JSON：只接受可打印 ASCII，且不能带引号和反斜杠 */
static bool icon_key_ok(const char *key)
{
    size_t n = strlen(key);

    if (n == 0 || n >= PET_ICON_KEY_MAX) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (key[i] < 0x21 || key[i] > 0x7E || key[i] == '"' || key[i] == '\\') {
            return false;
        }
    }
    return true;
}

/* svc 里引用了但缓存里没有的图标，一次性批量向主机要 */
static void request_missing_icons(const pet_svc_t *svc)
{
    char buf[256];
    int pos = snprintf(buf, sizeof(buf),
                       "{\"v\":%d,\"type\":\"icon.req\",\"keys\":[",
                       PET_PROTO_VERSION);
    bool any = false;

    for (uint8_t i = 0; i < svc->count; i++) {
        const char *key = svc->items[i].icon;
        bool asked = false;

        if (!icon_key_ok(key) || pet_icon_get(key)) {
            continue;
        }
        for (size_t j = 0; j < s_icon_req_count; j++) {
            if (strcmp(s_icon_req[j], key) == 0) {
                asked = true;
                break;
            }
        }
        if (asked || s_icon_req_count >= PET_ICON_MAX) {
            continue;
        }
        copy_str(s_icon_req[s_icon_req_count++], PET_ICON_KEY_MAX, key);

        pos += snprintf(buf + pos, sizeof(buf) - pos, "%s\"%s\"", any ? "," : "",
                        key);
        any = true;
    }

    if (!any) {
        return;
    }
    snprintf(buf + pos, sizeof(buf) - pos, "]}");
    pet_link_send(buf);
}

static void send_glyph_req(const uint32_t *cps, size_t n)
{
    char buf[512];
    int pos = snprintf(buf, sizeof(buf),
                       "{\"v\":%d,\"type\":\"glyph.req\",\"chars\":[",
                       PET_PROTO_VERSION);

    for (size_t i = 0; i < n && pos < (int)sizeof(buf) - 16; i++) {
        pos += snprintf(buf + pos, sizeof(buf) - pos, "%s%u", i ? "," : "",
                        (unsigned)cps[i]);
    }
    snprintf(buf + pos, sizeof(buf) - pos, "]}");
    pet_link_send(buf);
}

/* 固定文案 + 当前标签用到的全部中文字形，去重；固定文案优先，缓存满了先保标题 */
static size_t collect_needed(const char *label, uint32_t *out, size_t max,
                             bool *overflow)
{
    uint32_t fixed[CP_SCAN_MAX];
    uint32_t tmp[CP_SCAN_MAX];
    size_t n = 0;
    size_t f = pet_ui_fixed_codepoints(fixed, CP_SCAN_MAX);
    size_t uniq = 0;

    for (size_t i = 0; i < f && n < max; i++) {
        if (fixed[i] >= 0x80) {
            out[n++] = fixed[i];
        }
    }

    if (label) {
        size_t k = pet_font_utf8_decode(label, tmp, CP_SCAN_MAX);

        for (size_t i = 0; i < k; i++) {
            if (tmp[i] < 0x80) {
                continue;
            }
            if (n >= max) {
                *overflow = true;
                break;
            }
            out[n++] = tmp[i];
        }
    }

    for (size_t i = 0; i < n; i++) {
        bool dup = false;

        for (size_t j = 0; j < uniq; j++) {
            if (out[j] == out[i]) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            out[uniq++] = out[i];
        }
    }
    return uniq;
}

/* 只要有一个字缺，就整批请求：glyph.begin 会清空缓存，只补缺的会把固定文案挤掉，
   下一轮又反过来补，文字来回抖动 */
static void request_missing_glyphs(const char *label)
{
    uint32_t needed[REQ_MAX];
    uint32_t missing[REQ_MAX];
    bool overflow = false;
    size_t n = collect_needed(label, needed, REQ_MAX, &overflow);
    size_t m = pet_font_collect_missing(needed, n, missing, REQ_MAX);

    if (m == 0) {
        return;
    }
    if (s_glyph_saturated) {
        ESP_LOGW(TAG, "%u glyphs still missing, cache is full", (unsigned)m);
        return;
    }

    ESP_LOGI(TAG, "requesting %u glyphs (%u needed%s)", (unsigned)m,
             (unsigned)n, overflow ? ", truncated" : "");
    send_glyph_req(needed, n);
    s_glyph_saturated = overflow;
}

static void handle_state(const cJSON *root)
{
    pet_status_t st = {0};
    st.connected = true;

    const cJSON *label = cJSON_GetObjectItemCaseSensitive(root, "label");
    if (cJSON_IsString(label) && label->valuestring) {
        copy_str(st.label, sizeof(st.label), label->valuestring);
    } else {
        copy_str(st.label, sizeof(st.label), "-");
    }

    const cJSON *counts = cJSON_GetObjectItemCaseSensitive(root, "counts");
    if (cJSON_IsObject(counts)) {
        st.counts[0] = json_u16(counts, "error");
        st.counts[1] = json_u16(counts, "running");
        st.counts[2] = json_u16(counts, "waiting");
        st.counts[3] = json_u16(counts, "done");
    }

    st.epoch = (int64_t)json_u32(root, "epoch");
    st.tz_min = json_i32(root, "tz");

    pet_action_t action;
    const cJSON *action_item = cJSON_GetObjectItemCaseSensitive(root, "action");
    if (cJSON_IsString(action_item) && action_item->valuestring &&
        action_from_name(action_item->valuestring, &action)) {
        s_action = action;
    } else {
        if (cJSON_IsString(action_item) && action_item->valuestring) {
            ESP_LOGW(TAG, "unknown action '%s', deriving from counts",
                     action_item->valuestring);
        }
        s_action = derive_action(&st);
    }

    s_last_state_us = esp_timer_get_time();
    s_state_seq++;
    st.action = s_action;

    /* 标签换了才允许重新请求：否则缓存装不下时会每帧都清一次缓存 */
    if (strcmp(s_last_label, st.label) != 0) {
        copy_str(s_last_label, sizeof(s_last_label), st.label);
        s_glyph_saturated = false;
    }

    if (s_on_state) {
        s_on_state(&st);
    }
    request_missing_glyphs(st.label);
}

static uint8_t json_pct(const cJSON *obj, const char *key)
{
    uint16_t v = json_u16(obj, key);
    return v > 100 ? 100 : (uint8_t)v;
}

static void handle_sys(const cJSON *root)
{
    pet_sys_t sys = {0};
    const cJSON *cpu = cJSON_GetObjectItemCaseSensitive(root, "cpu");
    const cJSON *mem = cJSON_GetObjectItemCaseSensitive(root, "mem");
    const cJSON *gpu = cJSON_GetObjectItemCaseSensitive(root, "gpu");

    if (cJSON_IsObject(cpu)) {
        sys.cpu_pct = json_pct(cpu, "pct");
        sys.cores = (uint8_t)json_u16(cpu, "cores");
    }
    if (cJSON_IsObject(mem)) {
        sys.mem_pct = json_pct(mem, "pct");
        sys.mem_used_mb = json_u32(mem, "used_mb");
        sys.mem_total_mb = json_u32(mem, "total_mb");
    }
    if (cJSON_IsObject(gpu)) {
        sys.gpu_ok = json_is_true(gpu, "ok");
        sys.gpu_pct = json_pct(gpu, "pct");
        sys.vram_used_mb = json_u32(gpu, "vram_used_mb");
        sys.vram_total_mb = json_u32(gpu, "vram_total_mb");
        sys.gpu_temp_c = (int16_t)json_i32(gpu, "temp");
        sys.gpu_power_w = json_u16(gpu, "power");
    }

    s_last_sys_us = esp_timer_get_time();
    if (s_on_sys) {
        s_on_sys(&sys);
    }
}

static void handle_svc(const cJSON *root)
{
    pet_svc_t svc = {0};
    const cJSON *items = cJSON_GetObjectItemCaseSensitive(root, "items");

    svc.up = (uint8_t)json_u16(root, "up");
    svc.total = (uint8_t)json_u16(root, "total");

    if (cJSON_IsArray(items)) {
        const cJSON *item;
        cJSON_ArrayForEach(item, items) {
            pet_svc_item_t *out;
            const cJSON *tag;
            const cJSON *icon;

            if (svc.count >= PET_UI_SVC_MAX) {
                break;
            }
            out = &svc.items[svc.count++];
            tag = cJSON_GetObjectItemCaseSensitive(item, "tag");
            if (cJSON_IsString(tag) && tag->valuestring) {
                /* copy_str 按 char[4] 截断，设备侧最多留 3 个字符 */
                copy_str(out->tag, sizeof(out->tag), tag->valuestring);
            }
            icon = cJSON_GetObjectItemCaseSensitive(item, "icon");
            if (cJSON_IsString(icon) && icon->valuestring) {
                copy_str(out->icon, sizeof(out->icon), icon->valuestring);
            }
            out->state = (uint8_t)json_u16(item, "state");
            out->latency_ms = json_u16(item, "ms");
        }
    }

    s_last_svc_us = esp_timer_get_time();
    if (s_on_svc) {
        s_on_svc(&svc);
    }
    request_missing_icons(&svc);
}

static void handle_model(const cJSON *root)
{
    pet_model_t model = {0};
    const cJSON *profile = cJSON_GetObjectItemCaseSensitive(root, "profile");
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(root, "model");

    if (cJSON_IsString(profile) && profile->valuestring) {
        copy_str(model.profile, sizeof(model.profile), profile->valuestring);
    }
    if (cJSON_IsString(name) && name->valuestring) {
        copy_str(model.model, sizeof(model.model), name->valuestring);
    }

    s_last_model_us = esp_timer_get_time();
    if (s_on_model) {
        s_on_model(&model);
    }
}

static void handle_daily(const cJSON *root)
{
    pet_daily_t d = {0};
    const cJSON *cost = cJSON_GetObjectItemCaseSensitive(root, "cost_cents");

    d.done = json_u16(root, "done");
    d.tokens_in = json_u32(root, "tokens_in");
    d.tokens_out = json_u32(root, "tokens_out");
    d.active_min = json_u16(root, "active_min");
    if (cJSON_IsNumber(cost) && cost->valuedouble >= 0) {
        d.cost_cents = (int32_t)cost->valuedouble;
    } else {
        d.cost_cents = -1;
    }

    s_last_daily_us = esp_timer_get_time();
    if (s_on_daily) {
        s_on_daily(&d);
    }
}

static void handle_atlas_begin(const cJSON *root)
{
    pet_atlas_manifest_t m = {0};
    m.magic = PET_ATLAS_MAGIC;
    m.version = PET_ATLAS_VERSION;
    m.w = json_u16(root, "w");
    m.h = json_u16(root, "h");
    m.frames = json_u16(root, "frames");

    const cJSON *pet = cJSON_GetObjectItemCaseSensitive(root, "pet");
    if (cJSON_IsString(pet) && pet->valuestring) {
        copy_str(m.pet, sizeof(m.pet), pet->valuestring);
    }

    if (m.w != ATLAS_W || m.h != ATLAS_H) {
        send_err("badfield");
        return;
    }

    uint32_t bytes = json_u32(root, "bytes");
    if (bytes != (uint32_t)m.frames * m.w * m.h * 2) {
        send_err("badfield");
        return;
    }

    const cJSON *actions = cJSON_GetObjectItemCaseSensitive(root, "actions");
    if (!cJSON_IsArray(actions)) {
        send_err("badfield");
        return;
    }

    const cJSON *item;
    cJSON_ArrayForEach(item, actions) {
        const cJSON *name;
        pet_atlas_action_t *action;

        if (m.action_count >= PET_ATLAS_MAX_ACTIONS) {
            break;
        }
        name = cJSON_GetObjectItemCaseSensitive(item, "name");
        if (!cJSON_IsString(name) || !name->valuestring) {
            continue;
        }
        action = &m.actions[m.action_count++];
        copy_str(action->name, sizeof(action->name), name->valuestring);
        action->first = json_u16(item, "first");
        action->count = json_u16(item, "count");
        action->fps = json_u16(item, "fps");
    }

    if (pet_atlas_begin(&m) != ESP_OK) {
        send_err("badfield");
        return;
    }
    s_atlas_last_us = esp_timer_get_time();
    ESP_LOGI(TAG, "atlas begin: pet=%s frames=%u actions=%u", m.pet, m.frames,
             m.action_count);
    send_ack(0);
}

static void handle_glyph_begin(const cJSON *root)
{
    uint16_t size = json_u16(root, "size");
    uint16_t count = json_u16(root, "count");
    uint32_t bytes = json_u32(root, "bytes");
    const cJSON *glyphs = cJSON_GetObjectItemCaseSensitive(root, "glyphs");

    if (!cJSON_IsArray(glyphs) || !pet_font_begin(size, count, bytes)) {
        send_err("badfield");
        return;
    }

    const cJSON *item;
    cJSON_ArrayForEach(item, glyphs) {
        if (!pet_font_add_glyph(json_u32(item, "cp"), json_u16(item, "adv"),
                                json_u16(item, "w"), json_u16(item, "h"),
                                (int16_t)json_i32(item, "ofs_x"),
                                (int16_t)json_i32(item, "ofs_y"),
                                json_u32(item, "offset"))) {
            send_err("badfield");
            return;
        }
    }

    s_glyph_bytes = bytes;
    ESP_LOGI(TAG, "glyph begin: size=%u count=%u bytes=%u", size, count,
             (unsigned)bytes);
    send_ack(0);
}

static bool start_chunk(const cJSON *root, chunk_target_t target, size_t total)
{
    uint32_t len = json_u32(root, "len");
    uint32_t offset = json_u32(root, "offset");
    bool aligned = (offset % PET_CHUNK_MAX) == 0;
    bool covers_sector = (len == PET_CHUNK_MAX) || (offset + len == total);

    if (len == 0 || len > PET_CHUNK_MAX) {
        send_err("toobig");
        return false;
    }
    /* 每块必须从扇区边界开始并覆盖整扇区，只有末块允许不足 4096 */
    if (!aligned || !covers_sector || offset + len > total) {
        send_err("badfield");
        return false;
    }

    s_chunk.target = target;
    s_chunk.len = len;
    s_chunk.pos = 0;
    s_chunk.offset = offset;
    s_chunk.total = total;
    s_chunk.seq = json_u32(root, "seq");
    s_chunk.crc = json_u32(root, "crc");
    s_chunk.last_us = esp_timer_get_time();
    s_chunk.active = true;
    return true;
}

static void handle_atlas_chunk(const cJSON *root)
{
    if (!pet_atlas_uploading()) {
        send_err("noatlas");
        return;
    }
    s_atlas_last_us = esp_timer_get_time();
    start_chunk(root, CHUNK_ATLAS, pet_atlas_total_bytes());
}

static void handle_glyph_chunk(const cJSON *root)
{
    if (s_glyph_bytes == 0) {
        send_err("noatlas");
        return;
    }
    start_chunk(root, CHUNK_GLYPHS, s_glyph_bytes);
}

/* 图标只有 1600 字节，整块一次发完：不能走 start_chunk 的扇区对齐规则 */
static void handle_icon(const cJSON *root)
{
    const cJSON *key = cJSON_GetObjectItemCaseSensitive(root, "key");
    uint32_t len = json_u32(root, "len");

    if (!cJSON_IsString(key) || !key->valuestring ||
        !icon_key_ok(key->valuestring) ||
        len != (uint32_t)PET_ICON_SIZE * PET_ICON_SIZE) {
        send_err("badfield");
        return;
    }

    copy_str(s_chunk.key, sizeof(s_chunk.key), key->valuestring);
    s_chunk.target = CHUNK_ICON;
    s_chunk.len = len;
    s_chunk.pos = 0;
    s_chunk.offset = 0;
    s_chunk.total = len;
    s_chunk.seq = json_u32(root, "seq");
    s_chunk.crc = json_u32(root, "crc");
    s_chunk.last_us = esp_timer_get_time();
    s_chunk.active = true;
}

static void handle_atlas_commit(const cJSON *root)
{
    esp_err_t err = pet_atlas_commit(json_u32(root, "crc"));

    if (err != ESP_OK) {
        send_err(err == ESP_ERR_INVALID_CRC ? "crc" : "flash");
        return;
    }
    s_atlas_seq++;
    send_ready();
}

static void handle_skin_fail(const cJSON *root)
{
    const cJSON *pet = cJSON_GetObjectItemCaseSensitive(root, "pet");
    const char *name = cJSON_IsString(pet) && pet->valuestring ? pet->valuestring : "";

    ESP_LOGW(TAG, "host cannot serve skin '%s'", name);
    if (s_on_skin_fail) {
        s_on_skin_fail(name);
    }
}

static void handle_glyph_commit(const cJSON *root)
{
    if (!pet_font_commit(json_u32(root, "crc"))) {
        send_err("crc");
        return;
    }
    s_glyph_seq++;
    send_ready();
    /* begin 清空过缓存，提交后重新扫一遍：整批请求下通常什么都不缺，
       主机少发了也能自愈 */
    request_missing_glyphs(s_last_label);
}

static void finish_chunk(void)
{
    uint32_t calc = pet_crc32(0, s_chunk.buf, s_chunk.len);
    bool ok;

    s_chunk.active = false;
    s_chunk.expect_nl = true;
    /* 收到完整的块就算主机还在：nack 也要刷新，否则重传期间会被判成掉线 */
    if (s_chunk.target == CHUNK_ATLAS) {
        s_atlas_last_us = esp_timer_get_time();
    }

    if (calc != s_chunk.crc) {
        send_nack(s_chunk.seq, "crc", s_chunk.crc, calc);
        return;
    }

    if (s_chunk.target == CHUNK_ATLAS) {
        ok = pet_atlas_write(s_chunk.offset, s_chunk.buf, s_chunk.len) == ESP_OK;
    } else if (s_chunk.target == CHUNK_ICON) {
        ok = pet_icon_store(s_chunk.key, s_chunk.buf, s_chunk.len);
    } else {
        ok = pet_font_write(s_chunk.offset, s_chunk.buf, s_chunk.len);
    }

    if (!ok) {
        ESP_LOGE(TAG, "write failed at %u", (unsigned)s_chunk.offset);
        send_nack(s_chunk.seq, s_chunk.target == CHUNK_ICON ? "full" : "flash",
                  0, 0);
        return;
    }
    send_ack(s_chunk.seq);
}

static void handle_notify(const cJSON *root)
{
    pet_notify_t n;
    memset(&n, 0, sizeof(n));
    n.level = PET_NOTIFY_INFO;
    n.ttl_s = 8;
    n.sound = true;

    const cJSON *level = cJSON_GetObjectItemCaseSensitive(root, "level");
    if (cJSON_IsString(level) && level->valuestring) {
        if (strcmp(level->valuestring, "warn") == 0) {
            n.level = PET_NOTIFY_WARN;
        } else if (strcmp(level->valuestring, "error") == 0) {
            n.level = PET_NOTIFY_ERROR;
        } else if (strcmp(level->valuestring, "ok") == 0) {
            n.level = PET_NOTIFY_OK;
        }
    }

    const cJSON *title = cJSON_GetObjectItemCaseSensitive(root, "title");
    if (cJSON_IsString(title) && title->valuestring) {
        copy_str(n.title, sizeof(n.title), title->valuestring);
    }

    const cJSON *body = cJSON_GetObjectItemCaseSensitive(root, "body");
    if (cJSON_IsString(body) && body->valuestring) {
        copy_str(n.body, sizeof(n.body), body->valuestring);
    }

    if (!n.title[0] && !n.body[0]) {
        return;
    }

    const cJSON *ttl = cJSON_GetObjectItemCaseSensitive(root, "ttl");
    if (cJSON_IsNumber(ttl) && ttl->valuedouble >= 0 && ttl->valuedouble <= 600) {
        n.ttl_s = (uint16_t)ttl->valuedouble;
    }

    const cJSON *sound = cJSON_GetObjectItemCaseSensitive(root, "sound");
    if (cJSON_IsBool(sound)) {
        n.sound = cJSON_IsTrue(sound);
    }

    if (s_on_notify) {
        s_on_notify(&n);
    }
}

static void handle_typing(const cJSON *root)
{
    uint16_t cps = json_u16(root, "cps");
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, "ch");
    const char *ch = NULL;

    if (cps > 30) {
        cps = 30;
    }

    /* 字段存在即一次按键（值可为空或不可显示），缺失才只是手速心跳 */
    if (cJSON_IsString(item) && item->valuestring) {
        size_t n = strlen(item->valuestring);
        size_t i;
        bool ok = n >= 1 && n <= PET_TYPING_CH_MAX;

        for (i = 0; ok && i < n; i++) {
            unsigned char c = (unsigned char)item->valuestring[i];
            ok = c >= 0x20 && c <= 0x7E;
        }
        if (ok) {
            ch = item->valuestring;
        } else {
            ch = "";
        }
    }

    if (s_on_typing) {
        s_on_typing((uint8_t)cps, ch);
    }
}

static void handle_screen(const cJSON *root)
{
    const cJSON *on = cJSON_GetObjectItemCaseSensitive(root, "on");

    if (!cJSON_IsBool(on)) {
        send_err("badfield");
        return;
    }
    if (s_on_screen) {
        s_on_screen(cJSON_IsTrue(on));
    }
}

static bool parse_rgb_field(const cJSON *item, uint32_t *out)
{
    if (!item) {
        return false;
    }
    if (cJSON_IsNumber(item)) {
        double v = item->valuedouble;
        if (v < 0 || v > 0xFFFFFF) {
            return false;
        }
        *out = (uint32_t)v;
        return true;
    }
    if (cJSON_IsString(item) && item->valuestring) {
        const char *s = item->valuestring;
        if (s[0] == '#') {
            s++;
        }
        char *end = NULL;
        unsigned long v = strtoul(s, &end, 16);
        if (end != s && *end == '\0' && v <= 0xFFFFFFul) {
            *out = (uint32_t)v;
            return true;
        }
    }
    return false;
}

static void handle_pet_meta(const cJSON *root)
{
    pet_meta_t meta;
    memset(&meta, 0, sizeof(meta));

    const cJSON *pet = cJSON_GetObjectItemCaseSensitive(root, "pet");
    if (cJSON_IsString(pet) && pet->valuestring) {
        snprintf(meta.pet, sizeof(meta.pet), "%s", pet->valuestring);
    }

    if (!parse_rgb_field(cJSON_GetObjectItemCaseSensitive(root, "body"), &meta.body)) {
        send_err("badfield");
        return;
    }
    if (!parse_rgb_field(cJSON_GetObjectItemCaseSensitive(root, "accent"), &meta.accent)) {
        meta.accent = 0xFFFFFF;
    }
    if (!parse_rgb_field(cJSON_GetObjectItemCaseSensitive(root, "eye"), &meta.eye)) {
        meta.eye = 0x18181B;
    }
    if (!parse_rgb_field(cJSON_GetObjectItemCaseSensitive(root, "rim"), &meta.rim)) {
        meta.rim = meta.body;
    }

    const cJSON *ear = cJSON_GetObjectItemCaseSensitive(root, "ear");
    if (cJSON_IsNumber(ear) && ear->valuedouble >= 0 && ear->valuedouble <= 3) {
        meta.ear_style = (uint8_t)ear->valuedouble;
    }
    const cJSON *shape = cJSON_GetObjectItemCaseSensitive(root, "shape");
    if (cJSON_IsNumber(shape) && shape->valuedouble >= 0 && shape->valuedouble <= 2) {
        meta.body_shape = (uint8_t)shape->valuedouble;
    }

    if (s_on_meta) {
        s_on_meta(&meta);
    }
    pet_link_send("{\"v\":1,\"type\":\"ack\",\"ok\":true}");
}

static void handle_line(void)
{
    cJSON *root;
    const cJSON *version;
    const cJSON *type;
    const char *type_str;

    if (s_line_overflow) {
        send_err("toobig");
        return;
    }
    if (s_line_len == 0) {
        return;
    }
    s_line[s_line_len] = '\0';

    root = cJSON_Parse(s_line);
    if (!root) {
        send_err("badjson");
        return;
    }

    version = cJSON_GetObjectItemCaseSensitive(root, "v");
    if (!cJSON_IsNumber(version) || version->valuedouble != PET_PROTO_VERSION) {
        send_err("badversion");
        cJSON_Delete(root);
        return;
    }

    type = cJSON_GetObjectItemCaseSensitive(root, "type");
    type_str = cJSON_IsString(type) ? type->valuestring : NULL;

    if (type_str && strcmp(type_str, "state") == 0) {
        handle_state(root);
    } else if (type_str && strcmp(type_str, "sys") == 0) {
        handle_sys(root);
    } else if (type_str && strcmp(type_str, "svc") == 0) {
        handle_svc(root);
    } else if (type_str && strcmp(type_str, "model") == 0) {
        handle_model(root);
    } else if (type_str && strcmp(type_str, "daily") == 0) {
        handle_daily(root);
    } else if (type_str && strcmp(type_str, "atlas.begin") == 0) {
        handle_atlas_begin(root);
    } else if (type_str && strcmp(type_str, "atlas.chunk") == 0) {
        handle_atlas_chunk(root);
    } else if (type_str && strcmp(type_str, "atlas.commit") == 0) {
        handle_atlas_commit(root);
    } else if (type_str && strcmp(type_str, "glyph.begin") == 0) {
        handle_glyph_begin(root);
    } else if (type_str && strcmp(type_str, "glyph.chunk") == 0) {
        handle_glyph_chunk(root);
    } else if (type_str && strcmp(type_str, "glyph.commit") == 0) {
        handle_glyph_commit(root);
    } else if (type_str && strcmp(type_str, "icon") == 0) {
        handle_icon(root);
    } else if (type_str && strcmp(type_str, "skin.fail") == 0) {
        handle_skin_fail(root);
    } else if (type_str && strcmp(type_str, "notify") == 0) {
        handle_notify(root);
    } else if (type_str && strcmp(type_str, "typing") == 0) {
        handle_typing(root);
    } else if (type_str && strcmp(type_str, "screen") == 0) {
        handle_screen(root);
    } else if (type_str && strcmp(type_str, "pet.meta") == 0) {
        handle_pet_meta(root);
    } else if (type_str && strcmp(type_str, "ping") == 0) {
        pet_link_send("{\"v\":1,\"type\":\"pong\"}");
    } else if (type_str && strcmp(type_str, "hello") == 0) {
        /* 新主机会话：允许重新要一遍之前没应答的图标 */
        s_icon_req_count = 0;
        send_ready();
        send_panel();
    } else {
        ESP_LOGI(TAG, "ignored message type '%s'", type_str ? type_str : "?");
    }

    cJSON_Delete(root);
}

static void feed(uint8_t c)
{
    if (s_chunk.active) {
        s_chunk.buf[s_chunk.pos++] = c;
        s_chunk.last_us = esp_timer_get_time();
        if (s_chunk.pos == s_chunk.len) {
            finish_chunk();
        }
        return;
    }

    if (s_chunk.expect_nl) {
        s_chunk.expect_nl = false;
        if (c == '\n') {
            return;
        }
    }

    if (c == '\n') {
        handle_line();
        s_line_len = 0;
        s_line_overflow = false;
        return;
    }
    if (c == '\r') {
        return;
    }
    if (s_line_len + 1 >= PET_LINE_MAX) {
        s_line_overflow = true;
        return;
    }
    s_line[s_line_len++] = (char)c;
}

void pet_link_init(pet_link_state_cb_t on_state)
{
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();

    s_on_state = on_state;
    cfg.rx_buffer_size = RX_RING_SIZE;
    cfg.tx_buffer_size = TX_RING_SIZE;
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&cfg));
    usb_serial_jtag_vfs_use_driver();

    s_line_len = 0;
    s_line_overflow = false;
    s_chunk.active = false;
    s_chunk.expect_nl = false;
    s_chunk.target = CHUNK_NONE;
    s_glyph_bytes = 0;
    s_icon_req_count = 0;
    s_last_label[0] = '\0';
    s_glyph_saturated = false;
    s_last_state_us = esp_timer_get_time();
    s_atlas_last_us = s_last_state_us;

    send_ready();
    request_missing_glyphs(NULL);
}

void pet_link_set_sys_cb(pet_link_sys_cb_t cb)
{
    s_on_sys = cb;
}

void pet_link_set_svc_cb(pet_link_svc_cb_t cb)
{
    s_on_svc = cb;
}

void pet_link_set_model_cb(pet_link_model_cb_t cb)
{
    s_on_model = cb;
}

void pet_link_set_daily_cb(pet_link_daily_cb_t cb)
{
    s_on_daily = cb;
}

void pet_link_set_skin_fail_cb(pet_link_skin_fail_cb_t cb)
{
    s_on_skin_fail = cb;
}

void pet_link_set_notify_cb(pet_link_notify_cb_t cb)
{
    s_on_notify = cb;
}

void pet_link_set_typing_cb(pet_link_typing_cb_t cb)
{
    s_on_typing = cb;
}

void pet_link_set_screen_cb(pet_link_screen_cb_t cb)
{
    s_on_screen = cb;
}

void pet_link_set_meta_cb(pet_link_meta_cb_t cb)
{
    s_on_meta = cb;
}

void pet_link_poll(uint32_t timeout_ms)
{
    int n;

    if (s_chunk.active &&
        esp_timer_get_time() - s_chunk.last_us > CHUNK_TIMEOUT_US) {
        ESP_LOGW(TAG, "chunk %u timed out", (unsigned)s_chunk.seq);
        s_chunk.active = false;
        s_chunk.expect_nl = false;
        send_nack(s_chunk.seq, "timeout", (uint32_t)s_chunk.len,
                  (uint32_t)s_chunk.pos);
    }

    /* 主机在上传中途掉线：放弃本次上传，否则主循环会一直停在上传分支、界面不再刷新 */
    if (pet_atlas_uploading() &&
        esp_timer_get_time() - s_atlas_last_us > ATLAS_IDLE_TIMEOUT_US) {
        ESP_LOGW(TAG, "atlas upload idle, aborting");
        pet_atlas_abort();
        s_chunk.active = false;
        s_chunk.expect_nl = false;
        pet_link_log("atlas upload aborted");
    }

    n = usb_serial_jtag_read_bytes(s_rx, sizeof(s_rx),
                                   pdMS_TO_TICKS(timeout_ms));
    for (int i = 0; i < n; i++) {
        feed(s_rx[i]);
    }
}

pet_action_t pet_link_action(void)
{
    return s_action;
}

int64_t pet_link_ms_since_state(void)
{
    return (esp_timer_get_time() - s_last_state_us) / 1000;
}

int64_t pet_link_ms_since_sys(void)
{
    return (esp_timer_get_time() - s_last_sys_us) / 1000;
}

int64_t pet_link_ms_since_svc(void)
{
    return (esp_timer_get_time() - s_last_svc_us) / 1000;
}

int64_t pet_link_ms_since_model(void)
{
    return (esp_timer_get_time() - s_last_model_us) / 1000;
}

int64_t pet_link_ms_since_daily(void)
{
    return (esp_timer_get_time() - s_last_daily_us) / 1000;
}

uint32_t pet_link_state_seq(void)
{
    return s_state_seq;
}

uint32_t pet_link_atlas_seq(void)
{
    return s_atlas_seq;
}

uint32_t pet_link_glyph_seq(void)
{
    return s_glyph_seq;
}
