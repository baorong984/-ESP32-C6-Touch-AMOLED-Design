#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"

#define PET_UI_SCREEN_W 480
#define PET_UI_SCREEN_H 480

#define PET_UI_BAR_H 48

/* 桌宠源帧尺寸（主机下发的 RGB565 帧） */
#define PET_UI_FRAME_W 192
#define PET_UI_FRAME_H 208

/* 布局轮换（防烧屏）：桌宠区与四张状态卡整体换位置，四个布局循环 */
#define PET_UI_LAYOUT_COUNT 4

typedef struct {
    int16_t stage_x, stage_y, stage_w, stage_h; /* 桌宠底板 */
    int16_t pet_x, pet_y, pet_w, pet_h;         /* 桌宠显示区，点击命中区同尺寸 */
    uint16_t pet_scale;                         /* 256 = 1.0x */
    int16_t grid_x, grid_y, grid_w, grid_h;     /* 四张卡片整体 */
    int16_t card_w, card_h, card_gap;           /* 单张卡片与间距 */
    bool cards_vertical;                        /* true：四张卡片从上到下排 */
} pet_ui_layout_t;

#define PET_UI_LABEL_MAX 40

/* 面板数：0 宠物与会话、1 桥接机资源、2 服务状态、3 时钟与番茄钟、4 全息棱镜 */
#define PET_UI_PANEL_COUNT 5
#define PET_UI_PANEL_PRISM 4

/* 服务格子：3×3 九宫格，最多 9 个 */
#define PET_UI_SVC_MAX 9
#define PET_UI_SVC_TAG_MAX 4 /* 3 个 ASCII 字符 + 结束符 */
#define PET_UI_SVC_ICON_MAX 8 /* 主机下发的图标 key，最长 7 个字符 */

/* 模型档案：全 ASCII，设备内置 noto_24 覆盖 0x20-0x7E */
#define PET_UI_MODEL_PROFILE_MAX 16 /* 15 个字符 + 结束符 */
#define PET_UI_MODEL_NAME_MAX 32    /* 31 个字符 + 结束符 */

typedef enum {
    PET_ACTION_IDLE = 0,
    PET_ACTION_RUNNING,
    PET_ACTION_WAITING,
    PET_ACTION_FAILED,
} pet_action_t;

typedef struct {
    char label[PET_UI_LABEL_MAX];
    uint16_t counts[4]; /* error, running, waiting, done */
    bool connected;
    pet_action_t action;
    int64_t epoch;  /* 主机给的 Unix 秒，0 表示没给 */
    int32_t tz_min; /* 相对 UTC 的分钟偏移，用于把 epoch 换算成本地时间 */
} pet_status_t;

/* 面板 1：桥接机资源快照。百分比 0..100 */
typedef struct {
    uint8_t cpu_pct;
    uint8_t cores;
    uint8_t mem_pct;
    uint32_t mem_used_mb;
    uint32_t mem_total_mb;
    bool gpu_ok;
    uint8_t gpu_pct;
    uint32_t vram_used_mb;
    uint32_t vram_total_mb;
    int16_t gpu_temp_c;
    uint16_t gpu_power_w;
} pet_sys_t;

typedef enum {
    PET_SVC_DOWN = 0,
    PET_SVC_UP,
    PET_SVC_DISABLED,
} pet_svc_state_t;

typedef struct {
    char tag[PET_UI_SVC_TAG_MAX];  /* 服务 key 的前 2~3 个字符，大写 ASCII */
    char icon[PET_UI_SVC_ICON_MAX]; /* 图标 key，空串表示主机没给 */
    uint8_t state;                 /* pet_svc_state_t */
    uint16_t latency_ms;
} pet_svc_item_t;

/* 面板 2：被监控服务。items 里前 count 条有效 */
typedef struct {
    uint8_t up;
    uint8_t total;
    uint8_t count;
    pet_svc_item_t items[PET_UI_SVC_MAX];
} pet_svc_t;

/* 面板 2 底部：当前生效的模型档案（主机从转发器 /healthz 取），空串表示未知 */
typedef struct {
    char profile[PET_UI_MODEL_PROFILE_MAX];
    char model[PET_UI_MODEL_NAME_MAX];
} pet_model_t;

typedef enum {
    PET_NOTIFY_INFO = 0,
    PET_NOTIFY_WARN,
    PET_NOTIFY_ERROR,
    PET_NOTIFY_OK,
} pet_notify_level_t;

typedef struct {
    uint8_t level;    /* pet_notify_level_t */
    char title[32];
    char body[64];
    uint16_t ttl_s;   /* 自动消失秒数；0 表示需点击消除 */
    bool sound;
} pet_notify_t;

/* 面板 3：今日 Agent 统计（替代旧番茄钟） */
typedef struct {
    uint16_t done;       /* 今日已完成任务/会话数 */
    uint32_t tokens_in;  /* 今日输入 Token */
    uint32_t tokens_out; /* 今日输出 Token */
    uint16_t active_min; /* 今日累计活跃分钟 */
    int32_t cost_cents;  /* 今日估算费用（美分）；<0 表示未知 */
} pet_daily_t;

/* 面板 3 兼容占位（旧番茄钟已下线） */
typedef struct {
    bool pomo_running;
    bool pomo_break;
    uint16_t remain_sec;
    uint16_t total_sec;
    uint16_t rounds_done;
    bool offline;
} pet_pomo_t;

#ifdef __cplusplus
extern "C" {
#endif

/* 全部接口必须在持有 LVGL 锁的情况下调用 */
void pet_ui_init(void);
void pet_ui_set_status(const pet_status_t *st);

/* 防烧屏像素位移：整个界面平移 (dx, dy) 像素并整屏重绘 */
void pet_ui_set_offset(int dx, int dy);

/* 防烧屏布局轮换：桌宠区与四张状态卡整体换位置，idx 越界自动回绕 */
void pet_ui_set_layout(int idx);
const pet_ui_layout_t *pet_ui_layout(void);

/* 顶栏与计数标题用该字体（主机下发字形）；传 NULL 保持默认字体 */
void pet_ui_set_font(const lv_font_t *font);

/* 顶栏时间，传 NULL 或空串则隐藏（主机还没给过 epoch 时） */
void pet_ui_set_time(const char *hhmm);

/* 固定文案用到的码点，供设备向主机请求字形 */
size_t pet_ui_fixed_codepoints(uint32_t *out, size_t max);

/* 字形到货后重绘全部文本（文本内容未变时 LVGL 不会自动重绘） */
void pet_ui_invalidate_text(void);

/* rgb565 指向 PET_UI_FRAME_W*PET_UI_FRAME_H 个像素，字节序与面板一致（高位字节在前） */
void pet_ui_show_frame(const uint8_t *rgb565);
void pet_ui_clear_pet(void);

/* 点击桌宠图像的回调（在 LVGL 任务上下文执行），传 NULL 取消 */
void pet_ui_set_click_cb(void (*cb)(void));

/* 皮肤选择回调（顶栏下拉菜单 → 设置 → 点选皮肤，LVGL 任务上下文执行） */
void pet_ui_set_skin_select_cb(void (*cb)(const char *skin_id));

/* 更新当前生效的皮肤名（高亮列表项、结束"推送中"状态） */
void pet_ui_set_current_pet(const char *pet);

/* 主机回 skin.fail：结束"推送中"并提示不可用，当前形象不变 */
void pet_ui_skin_failed(const char *pet);

/* 菜单磁贴动作 */
enum {
    PET_UI_ACT_SETTINGS = 0,
    PET_UI_ACT_BRIGHT,
    PET_UI_ACT_SCREEN_OFF,
    PET_UI_ACT_CYCLE,
    PET_UI_ACT_SKIN_NEXT,
    PET_UI_ACT_WAKE,
    PET_UI_ACT_ROTATE,
    PET_UI_ACT_PANEL_NEXT,
    PET_UI_ACT_MUTE,
    PET_UI_ACT_POMO,
    PET_UI_ACT_IMU_TOGGLE,
    PET_UI_ACT_POMO_TOGGLE, /* 面板 3：开始/暂停番茄钟 */
    PET_UI_ACT_POMO_RESET,  /* 面板 3：重置番茄钟 */
    PET_UI_ACT_POMO_MODE,   /* 面板 3：切换专注/休息 */
    PET_UI_ACT_PRISM,       /* 切换全息棱镜面板 */
    PET_UI_ACT_MIRROR,      /* 循环硬件镜像模式：无/水平/垂直/双向 */
};

/* 磁贴点击回调（LVGL 任务上下文），act 取上面 PET_UI_ACT_* */
void pet_ui_set_menu_cb(void (*cb)(int act));

/* 面板切换：idx 越界自动回绕到 [0, PET_UI_PANEL_COUNT) */
void pet_ui_set_panel(int idx);
int pet_ui_panel(void);

/* 面板变化回调（LVGL 任务上下文），设备据此向主机上报当前面板 */
void pet_ui_set_panel_cb(void (*cb)(int idx));

/* 面板 1/2 数据；传 NULL 表示暂无数据或已过期，界面显示占位 */
void pet_ui_set_sys(const pet_sys_t *sys);
void pet_ui_set_svc(const pet_svc_t *svc);
void pet_ui_set_model(const pet_model_t *model);

/* 自动旋转 / 声音（三档+静音） / IMU 手势开关 / 桌面循环开关的磁贴配色 */
void pet_ui_set_rotate_state(bool on);
void pet_ui_set_mute_state(bool muted);
void pet_ui_set_sound_state(bool muted, uint8_t vol);
void pet_ui_set_imu_state(bool on);
void pet_ui_set_cycle_state(bool on);

/* 全息棱镜状态：高亮下拉菜单棱镜按钮、更新镜像轴标签与底部角标 */
void pet_ui_set_prism_state(bool active, uint8_t mirror);

/* 全息棱镜视差偏移（由 QMI8658 倾角驱动，范围建议 -12..+12 px） */
void pet_ui_set_prism_tilt(int dx, int dy);

/* 事件提醒气泡（按需创建、点击或超时自动销毁，零常驻 LVGL 内存） */
void pet_ui_show_notify(const pet_notify_t *n);
void pet_ui_dismiss_notify(void);

/* 面板 3：今日统计快照；传 NULL 表示无数据或已过期，界面显示占位 "--" */
void pet_ui_set_daily(const pet_daily_t *daily);
void pet_ui_set_daily_offline(bool offline);

/* 面板 3 旧接口（兼容保留，仅同步离线标志） */
void pet_ui_set_pomo(const pet_pomo_t *pomo);

/* 直接展开/收起下拉九宫格面板（供预览器或快捷入口使用） */
void pet_ui_set_shade_open(bool open);

/* 整屏重绘：面板方向/镜像变化后调用，把所有像素按新方向重写一遍 */
void pet_ui_redraw_all(void);

/* 屏幕底部浮层提示（LVGL 任务上下文调用），1.6s 自动消失 */
void pet_ui_toast(const char *text);

/* 打字气泡：显示本次按键的 ASCII 字符（LVGL 任务上下文调用）；left 为真时气泡在桌宠区左上角，
   否则在右上角，尾巴都指向桌宠。600ms 无新按键自动隐藏 */
void pet_ui_show_key(const char *text, bool left);

/* 息屏遮罩：true 显示全黑可点击唤醒层，false 撤掉 */
void pet_ui_set_screen_off(bool on);

/* 顶栏电池图标+百分比：pct 0..100，0xFF 表示无电池数据显示 "--" */
void pet_ui_set_battery(uint8_t pct, bool charging);

/* 皮肤基础配色与外观特征（由主机 pet.meta 下发，用于离线重力玩具小人） */
#define PET_META_NAME_MAX 24

typedef enum {
    PET_EAR_ROUND = 0,  /* 圆耳（熊/仓鼠） */
    PET_EAR_POINTY = 1, /* 尖耳（猫/狐） */
    PET_EAR_LONG = 2,   /* 长耳（兔） */
    PET_EAR_LEAF = 3,   /* 竹叶/小角（竹宝/龙） */
} pet_ear_style_t;

typedef enum {
    PET_SHAPE_ROUND = 0,   /* 圆润球形 */
    PET_SHAPE_SQUIRCLE = 1,/* 圆角方形 */
    PET_SHAPE_CAPSULE = 2, /* 胶囊小人 */
} pet_body_shape_t;

typedef struct {
    char pet[PET_META_NAME_MAX]; /* 对应皮肤 ID */
    uint32_t body;               /* 主色 RGB888 */
    uint32_t accent;             /* 辅色/耳朵/腮红/肚皮 RGB888 */
    uint32_t eye;                /* 眼睛与表情色 RGB888 */
    uint32_t rim;                /* 玻璃盒边框微光色 RGB888 */
    uint8_t ear_style;           /* pet_ear_style_t */
    uint8_t body_shape;          /* pet_body_shape_t */
} pet_meta_t;

/* 皮肤表（换肤轮换用），idx ∈ [0, pet_ui_skin_count()) */
int pet_ui_skin_count(void);
const char *pet_ui_skin_at(int idx);
const char *pet_ui_current_pet(void);

/* 更新离线重力玩具模式使用的 PET 配色与外观特征 */
void pet_ui_set_pet_meta(const pet_meta_t *meta);
const pet_meta_t *pet_ui_pet_meta(void);

/* 离线重力玩具模式：锁定全屏，仅保留顶部时间与盒子内受重力驱动的小人 */
void pet_ui_set_toy_mode(bool on);
bool pet_ui_toy_mode(void);

/* 离线重力玩具模式：期望从真实桌宠图集读取的动作 */
typedef enum {
    PET_TOY_ACT_IDLE = 0,
    PET_TOY_ACT_RUN_RIGHT,
    PET_TOY_ACT_RUN_LEFT,
    PET_TOY_ACT_JUMP,
    PET_TOY_ACT_FAILED,
} pet_toy_act_t;

/* 驱动重力玩具物理步进（ax_mg/ay_mg 为已按屏幕朝向对齐的加速度，单位 mg） */
void pet_ui_toy_step(int16_t ax_mg, int16_t ay_mg, bool shake, uint32_t dt_ms);

/* 传入一帧真实桌宠原始图（192x208 RGB565 BE），降采样成 48x48 像素风并按当前朝向显示 */
void pet_ui_toy_set_frame(const uint8_t *rgb565_192x208);

/* 获取玩具模式当前期望动作、重力朝向（0=正 1=右90° 2=倒180° 3=左270°）与镜像标记 */
pet_toy_act_t pet_ui_toy_action(void);
int pet_ui_toy_rot90(void);
bool pet_ui_toy_flip_x(void);

/* 消费一次边缘/方块剧烈撞击事件（供主循环播放撞击音效，替代无震动马达） */
bool pet_ui_toy_take_hit(void);

#ifdef __cplusplus
}
#endif
