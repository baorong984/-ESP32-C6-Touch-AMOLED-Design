#include "prism_scenes.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lvgl.h"

#define SCREEN_W 480
#define SCREEN_H 480

/* 160x160 RGB565_SWAPPED 离屏画布，3x 整数放大铺满 480x480（常驻 51.2 KB） */
#define SHOW_W 160
#define SHOW_H 160
#define SHOW_SCALE 3
#define SHOW_LV_SCALE (256 * SHOW_SCALE) /* 768 */

static uint32_t s_rng = 0x9E3779B9u;
static uint32_t rng_next(void)
{
    uint32_t x = s_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s_rng = x;
    return x;
}

static int rng_range(int lo, int hi)
{
    if (hi <= lo) {
        return lo;
    }
    return lo + (int)(rng_next() % (uint32_t)(hi - lo + 1));
}

static int isin256(int deg)
{
    int d = deg % 360;
    if (d < 0) {
        d += 360;
    }
    return (int)((lv_trigo_sin(d) * 256) / LV_TRIGO_SIN_MAX);
}

static int icos256(int deg)
{
    return isin256(deg + 90);
}

static inline uint16_t pack565(uint8_t r, uint8_t g, uint8_t b)
{
    uint16_t c = (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3));
    return (uint16_t)((c >> 8) | (c << 8));
}

static inline uint16_t hex_to_565(uint32_t rgb)
{
    return pack565((uint8_t)((rgb >> 16) & 0xFFu),
                   (uint8_t)((rgb >> 8) & 0xFFu),
                   (uint8_t)(rgb & 0xFFu));
}

static inline uint16_t scale565(uint16_t sw, uint8_t bri)
{
    uint16_t c = (uint16_t)((sw >> 8) | (sw << 8));
    uint32_t r = ((c >> 11) & 0x1Fu) * bri >> 8;
    uint32_t g = ((c >> 5) & 0x3Fu) * bri >> 8;
    uint32_t b = (c & 0x1Fu) * bri >> 8;
    uint16_t out = (uint16_t)((r << 11) | (g << 5) | b);
    return (uint16_t)((out >> 8) | (out << 8));
}

static inline uint16_t add565(uint16_t dst_sw, uint16_t src_sw)
{
    uint16_t d = (uint16_t)((dst_sw >> 8) | (dst_sw << 8));
    uint16_t s = (uint16_t)((src_sw >> 8) | (src_sw << 8));
    uint32_t r = ((d >> 11) & 0x1Fu) + ((s >> 11) & 0x1Fu);
    uint32_t g = ((d >> 5) & 0x3Fu) + ((s >> 5) & 0x3Fu);
    uint32_t b = (d & 0x1Fu) + (s & 0x1Fu);
    if (r > 31u) r = 31u;
    if (g > 63u) g = 63u;
    if (b > 31u) b = 31u;
    uint16_t out = (uint16_t)((r << 11) | (g << 5) | b);
    return (uint16_t)((out >> 8) | (out << 8));
}

/* ---------- 全局状态与 UI ---------- */
static uint16_t s_buf[SHOW_W * SHOW_H];
static lv_image_dsc_t s_dsc;
static lv_obj_t *s_img;
static lv_obj_t *s_pill[SCENE_COUNT];
static lv_obj_t *s_flip_btn;
static lv_obj_t *s_bri_btn;
static lv_obj_t *s_rot_btn;
static lv_obj_t *s_clock_lbl;
static lv_obj_t *s_clock_sec_lbl;

static prism_scene_t s_scene = SCENE_FISH;
static uint32_t s_time_ms;
static uint8_t s_hh, s_mm, s_ss;
static uint8_t s_clock_theme;
static void (*s_mirror_cb)(void);
static void (*s_bri_cb)(void);
static void (*s_rot_cb)(void);

/* ---------- 基础光栅绘图 ---------- */
static void clear_buf(void)
{
    memset(s_buf, 0, sizeof(s_buf));
}

static void fade_buf(uint8_t factor)
{
    for (uint32_t i = 0; i < (uint32_t)SHOW_W * SHOW_H; i++) {
        uint16_t sw = s_buf[i];
        if (sw == 0) {
            continue;
        }
        uint16_t c = (uint16_t)((sw >> 8) | (sw << 8));
        uint32_t r = ((c >> 11) & 0x1Fu) * factor >> 8;
        uint32_t g = ((c >> 5) & 0x3Fu) * factor >> 8;
        uint32_t b = (c & 0x1Fu) * factor >> 8;
        uint16_t out = (uint16_t)((r << 11) | (g << 5) | b);
        s_buf[i] = (uint16_t)((out >> 8) | (out << 8));
    }
}

static inline void put_px(int x, int y, uint16_t col)
{
    if ((unsigned)x < SHOW_W && (unsigned)y < SHOW_H) {
        s_buf[y * SHOW_W + x] = col;
    }
}

static inline void add_px(int x, int y, uint16_t col)
{
    if ((unsigned)x < SHOW_W && (unsigned)y < SHOW_H) {
        s_buf[y * SHOW_W + x] = add565(s_buf[y * SHOW_W + x], col);
    }
}

static void add_disc(int cx, int cy, int r, uint16_t col)
{
    int r2 = r * r;
    for (int dy = -r; dy <= r; dy++) {
        int py = cy + dy;
        if ((unsigned)py >= SHOW_H) {
            continue;
        }
        for (int dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy <= r2) {
                add_px(cx + dx, py, col);
            }
        }
    }
}

static void add_glow_dot(int cx, int cy, uint16_t core, uint16_t halo)
{
    add_px(cx, cy, core);
    add_px(cx - 1, cy, halo);
    add_px(cx + 1, cy, halo);
    add_px(cx, cy - 1, halo);
    add_px(cx, cy + 1, halo);
}

static void add_line(int x0, int y0, int x1, int y1, uint16_t col)
{
    int dx = abs(x1 - x0);
    int sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        add_px(x0, y0, col);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        int e2 = err * 2;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

static void add_circle_ring(int cx, int cy, int r, uint16_t col)
{
    if (r <= 0) {
        return;
    }
    int x = r;
    int y = 0;
    int err = 1 - x;
    while (x >= y) {
        add_px(cx + x, cy + y, col);
        add_px(cx + y, cy + x, col);
        add_px(cx - y, cy + x, col);
        add_px(cx - x, cy + y, col);
        add_px(cx - x, cy - y, col);
        add_px(cx - y, cy - x, col);
        add_px(cx + y, cy - x, col);
        add_px(cx + x, cy - y, col);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x + 1);
        }
    }
}

/* ============================================================================
 * 0. 赛博鱼缸 (TANK)
 * ========================================================================== */
#define FISH_COUNT 5
#define BUBBLE_COUNT 22
#define KELP_COUNT 6
#define FOOD_COUNT 6

typedef struct {
    int32_t x, y;
    int16_t vx, vy;
    uint8_t size, phase, speed;
    uint16_t body_col, fin_col;
} show_fish_t;

typedef struct {
    int32_t x, y;
    int16_t vy;
    uint8_t r, phase;
} show_bubble_t;

typedef struct {
    int32_t x, y;
    uint8_t ttl;
    bool active;
} show_food_t;

static show_fish_t s_fish[FISH_COUNT];
static show_bubble_t s_bubbles[BUBBLE_COUNT];
static show_food_t s_food[FOOD_COUNT];
static int16_t s_ripple_x, s_ripple_y;
static uint8_t s_ripple_r;
static bool s_ripple_on;

static void fish_init(void)
{
    static const uint32_t kBody[FISH_COUNT] = { 0x00F0FF, 0xFF2D78, 0x00FFAA, 0xFFB830, 0x9B6BFF };
    static const uint32_t kFin[FISH_COUNT]  = { 0x00587A, 0x7A1040, 0x007A52, 0x7A4800, 0x42247A };
    static const int16_t kY[FISH_COUNT] = { 42, 68, 86, 54, 108 };
    static const int16_t kX[FISH_COUNT] = { 34, 118, 62, 92, 46 };
    static const int8_t kDir[FISH_COUNT] = { 1, -1, 1, -1, 1 };

    for (int i = 0; i < FISH_COUNT; i++) {
        s_fish[i].x = kX[i] << 8;
        s_fish[i].y = kY[i] << 8;
        s_fish[i].vx = (int16_t)(kDir[i] * (95 + i * 24));
        s_fish[i].vy = 0;
        s_fish[i].size = (uint8_t)(9 + (i % 3) * 2);
        s_fish[i].phase = (uint8_t)(i * 67);
        s_fish[i].speed = (uint8_t)(7 + (i % 3) * 2);
        s_fish[i].body_col = hex_to_565(kBody[i]);
        s_fish[i].fin_col = hex_to_565(kFin[i]);
    }
    for (int i = 0; i < BUBBLE_COUNT; i++) {
        s_bubbles[i].x = rng_range(10, SHOW_W - 10) << 8;
        s_bubbles[i].y = rng_range(18, SHOW_H - 24) << 8;
        s_bubbles[i].vy = (int16_t)rng_range(110, 240);
        s_bubbles[i].r = (uint8_t)((i % 5 == 0) ? 2 : 1);
        s_bubbles[i].phase = (uint8_t)rng_range(0, 255);
    }
    memset(s_food, 0, sizeof(s_food));
    s_ripple_on = false;
}

static void fish_draw(int16_t tilt_x_mg, bool shake)
{
    static const uint8_t kKelpX[KELP_COUNT] = { 18, 34, 62, 102, 128, 144 };
    static const uint8_t kKelpH[KELP_COUNT] = { 34, 24, 28, 22, 36, 26 };
    int flow_x = tilt_x_mg / 18;
    if (flow_x > 48) flow_x = 48;
    if (flow_x < -48) flow_x = -48;

    clear_buf();

    /* 底部焦散网格 */
    uint16_t floor_col = hex_to_565(0x062C38);
    uint16_t floor_hi = hex_to_565(0x0C5A6E);
    int floor_y = 132;
    for (int x = 8; x < SHOW_W - 8; x++) {
        int wave = isin256((x * 6) + (int)(s_time_ms / 18)) / 96;
        add_px(x, floor_y + wave, floor_hi);
    }
    for (int r = 1; r <= 3; r++) {
        int gy = floor_y + r * 5;
        for (int x = 12; x < SHOW_W - 12; x += 2) {
            put_px(x, gy, floor_col);
        }
    }
    for (int i = -4; i <= 4; i++) {
        add_line(SHOW_W / 2 + i * 14, floor_y + 1,
                 SHOW_W / 2 + i * 24, floor_y + 16, floor_col);
    }

    /* 顶部水面波纹 */
    uint16_t surf_col = hex_to_565(0x0A4F63);
    for (int x = 12; x < SHOW_W - 12; x++) {
        int wy = 18 + (isin256(x * 7 + (int)(s_time_ms / 22)) * 2) / 256;
        put_px(x, wy, surf_col);
    }

    /* 摇曳赛博水草 */
    for (int k = 0; k < KELP_COUNT; k++) {
        int bx = kKelpX[k];
        int h = kKelpH[k];
        uint16_t kelp_c = hex_to_565((k & 1) ? 0x00A87A : 0x008090);
        uint16_t tip_c = hex_to_565((k & 1) ? 0x00FFAA : 0x00F0FF);
        int px = bx, py = floor_y;
        for (int s = 1; s <= h; s += 3) {
            int sway = (isin256((int)(s_time_ms / 26) + k * 55 + s * 6) * s) / (256 * 5)
                       + (flow_x * s) / 140;
            int nx = bx + sway;
            int ny = floor_y - s;
            add_line(px, py, nx, ny, (s + 4 >= h) ? tip_c : kelp_c);
            px = nx;
            py = ny;
        }
    }

    /* 饲料光点与涟漪 */
    for (int i = 0; i < FOOD_COUNT; i++) {
        if (!s_food[i].active) continue;
        s_food[i].y += 45;
        if ((s_food[i].y >> 8) >= floor_y - 2) {
            s_food[i].y = (floor_y - 2) << 8;
        }
        if (s_food[i].ttl > 0 && --s_food[i].ttl == 0) {
            s_food[i].active = false;
            continue;
        }
        add_glow_dot(s_food[i].x >> 8, s_food[i].y >> 8,
                     hex_to_565(0xFFF099), hex_to_565(0x885500));
    }
    if (s_ripple_on) {
        s_ripple_r += 2;
        uint8_t opa = (s_ripple_r < 32) ? (uint8_t)(240 - s_ripple_r * 7) : 0;
        if (opa == 0) {
            s_ripple_on = false;
        } else {
            add_circle_ring(s_ripple_x, s_ripple_y, s_ripple_r,
                            scale565(hex_to_565(0x00F0FF), opa));
        }
    }

    /* 气泡 */
    uint16_t bub_col = hex_to_565(0x4EE8FF);
    for (int i = 0; i < BUBBLE_COUNT; i++) {
        show_bubble_t *b = &s_bubbles[i];
        b->phase += 9;
        b->y -= b->vy;
        b->x += (isin256(b->phase * 2) >> 3) + flow_x;
        int bx = b->x >> 8, by = b->y >> 8;
        if (by < 20 || bx < 6 || bx > SHOW_W - 6) {
            b->x = rng_range(12, SHOW_W - 12) << 8;
            b->y = (floor_y - 2) << 8;
            b->vy = (int16_t)rng_range(115, 245);
            continue;
        }
        if (b->r == 1) {
            add_px(bx, by, bub_col);
        } else {
            add_circle_ring(bx, by, 2, scale565(bub_col, 190));
            add_px(bx - 1, by - 1, hex_to_565(0xFFFFFF));
        }
    }

    /* 霓虹鱼群 */
    for (int i = 0; i < FISH_COUNT; i++) {
        show_fish_t *f = &s_fish[i];
        f->phase += f->speed;

        if (shake) {
            f->vx = (int16_t)((rng_next() & 1) ? rng_range(260, 420) : -rng_range(260, 420));
            f->vy = (int16_t)rng_range(-160, 160);
        } else {
            int best = -1;
            int32_t best_d = 0x7FFFFFFF;
            for (int j = 0; j < FOOD_COUNT; j++) {
                if (!s_food[j].active) continue;
                int32_t dx = s_food[j].x - f->x;
                int32_t dy = s_food[j].y - f->y;
                int32_t ad = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
                if (ad < best_d) { best_d = ad; best = j; }
            }
            if (best >= 0) {
                int32_t dx = s_food[best].x - f->x;
                int32_t dy = s_food[best].y - f->y;
                int16_t tvx = (int16_t)((dx > 0) ? 180 : -180);
                f->vx = (int16_t)((f->vx * 7 + tvx) / 8);
                f->vy = (int16_t)((dy > 256) ? 70 : (dy < -256 ? -70 : 0));
                if (best_d < (7 << 8)) s_food[best].active = false;
            } else {
                int16_t cruise = (int16_t)((f->vx >= 0 ? 1 : -1) * (95 + i * 20));
                f->vx = (int16_t)((f->vx * 15 + cruise + flow_x) / 16);
                f->vy = (int16_t)(isin256(f->phase + i * 40) / 8);
            }
        }

        f->x += f->vx;
        f->y += f->vy;

        if (f->x < (18 << 8)) { f->x = 18 << 8; f->vx = (int16_t)(f->vx < 0 ? -f->vx : f->vx); }
        else if (f->x > ((SHOW_W - 18) << 8)) { f->x = (SHOW_W - 18) << 8; f->vx = (int16_t)(f->vx > 0 ? -f->vx : f->vx); }
        if (f->y < (28 << 8)) { f->y = 28 << 8; f->vy = (int16_t)(f->vy < 0 ? -f->vy : f->vy); }
        else if (f->y > ((floor_y - 16) << 8)) { f->y = (floor_y - 16) << 8; f->vy = (int16_t)(f->vy > 0 ? -f->vy : f->vy); }

        int cx = f->x >> 8, cy = f->y >> 8;
        int dir = (f->vx >= 0) ? 1 : -1;
        int sz = f->size;
        int wag = (isin256(f->phase * 2) * 3) / 256;

        int tx0 = cx - dir * (sz - 2);
        int tx1 = cx - dir * (sz + 5);
        add_line(tx0, cy, tx1, cy - 4 + wag, f->body_col);
        add_line(tx0, cy, tx1, cy + 4 + wag, f->body_col);
        add_line(tx1, cy - 4 + wag, tx1, cy + 4 + wag, f->fin_col);
        add_line(cx - dir * 2, cy - 3, cx - dir * 5, cy - 6, f->fin_col);
        add_line(cx, cy + 3, cx - dir * 3, cy + 5, f->fin_col);

        int rx = sz - 1;
        int ry = (sz / 2) - 1;
        if (ry < 3) ry = 3;
        for (int dy = -ry; dy <= ry; dy++) {
            for (int dx = -rx; dx <= rx; dx++) {
                int v = (dx * dx * ry * ry) + (dy * dy * rx * rx);
                int lim = rx * rx * ry * ry;
                if (v <= lim) {
                    uint16_t c = (v > lim * 2 / 3) ? f->body_col : f->fin_col;
                    if (dy == 0 && abs(dx) < rx - 2) {
                        c = add565(c, scale565(f->body_col, 140));
                    }
                    add_px(cx + dx, cy + dy, c);
                }
            }
        }
        add_px(cx + dir * (rx - 3), cy - 1, hex_to_565(0xFFFFFF));
    }
}

/* ============================================================================
 * 1. 赛博圣诞树 (TREE)
 * ========================================================================== */
#define TREE_DOTS 260
#define SNOW_COUNT 40

typedef struct {
    int32_t x, y;
    int16_t vy;
    uint8_t drift;
} show_snow_t;

static show_snow_t s_snow[SNOW_COUNT];
static int32_t s_tree_angle;
static uint8_t s_tree_pulse;

static void tree_init(void)
{
    for (int i = 0; i < SNOW_COUNT; i++) {
        s_snow[i].x = rng_range(0, SHOW_W - 1) << 8;
        s_snow[i].y = rng_range(0, SHOW_H - 1) << 8;
        s_snow[i].vy = (int16_t)rng_range(90, 210);
        s_snow[i].drift = (uint8_t)rng_range(0, 255);
    }
    s_tree_angle = 0;
    s_tree_pulse = 0;
}

static void tree_draw(int16_t tilt_x_mg, bool shake)
{
    static const uint32_t kOrn[4] = { 0xFF2D78, 0xFFD93D, 0x00F0FF, 0x9B6BFF };
    clear_buf();

    int spin = 24 + tilt_x_mg / 18;
    if (spin > 64) spin = 64;
    if (spin < -40) spin = -40;
    s_tree_angle = (s_tree_angle + spin) % (360 * 16);
    if (s_tree_angle < 0) s_tree_angle += 360 * 16;
    int base_deg = s_tree_angle >> 4;

    if (shake) s_tree_pulse = 255;
    else if (s_tree_pulse > 6) s_tree_pulse -= 6;
    else s_tree_pulse = 0;

    int cx = SHOW_W / 2;
    int top_y = 28;
    int tree_h = 94;
    int max_r = 46;
    int by = top_y + tree_h + 12;

    uint16_t base_col = hex_to_565(0x0A586B);
    uint16_t base_hi = hex_to_565(0x00F0FF);
    for (int d = 0; d < 360; d += 4) {
        int ex = cx + (icos256(d) * 34) / 256;
        int ey = by + (isin256(d) * 7) / 256;
        add_px(ex, ey, ((d / 12 + base_deg / 12) % 3 == 0) ? base_hi : base_col);
    }
    for (int y = top_y + tree_h; y < by; y++) {
        add_px(cx - 2, y, hex_to_565(0x3D2618));
        add_px(cx - 1, y, hex_to_565(0x6E4228));
        add_px(cx, y, hex_to_565(0x6E4228));
        add_px(cx + 1, y, hex_to_565(0x3D2618));
    }

    int sweep_y = top_y + ((int)(s_time_ms / 14) % tree_h);
    for (int i = 0; i < TREE_DOTS; i++) {
        int y = top_y + (i * tree_h) / TREE_DOTS;
        int r = (i * max_r) / TREE_DOTS;
        int theta = (i * 19 + base_deg) % 360;
        int px = cx + (icos256(theta) * r) / 256;
        int z = isin256(theta);
        int py = y + (z * 5) / 256;
        uint8_t bri = (uint8_t)(135 + ((z + 256) * 120) / 512);
        uint32_t hex = ((i % 2) == 0) ? 0x00FFAA : 0x00E0A8;
        bool orn = (i > 12 && (i % 14 == 0));

        if (orn) {
            hex = kOrn[(i / 14) & 3];
            uint8_t tw = (uint8_t)(165 + (isin256((int)(s_time_ms / 8) + i * 37) * 90) / 256);
            bri = (uint8_t)((bri * tw) >> 8);
        }
        uint16_t col = scale565(hex_to_565(hex), bri);
        if (s_tree_pulse > 0 && abs(y - sweep_y) < 10) {
            col = add565(col, scale565(hex_to_565(0xFFFFFF), s_tree_pulse / 2));
        }
        if (orn && z > -40) {
            add_glow_dot(px, py, col, scale565(col, 130));
        } else {
            add_px(px, py, col);
            if (z > 40) {
                add_px(px + 1, py, scale565(col, 120));
                add_px(px, py + 1, scale565(col, 120));
            }
        }
    }

    int star_y = top_y - 6;
    uint16_t star_core = hex_to_565(0xFFF6B3);
    uint16_t star_glow = hex_to_565(0xFFB830);
    int sp = 7 + (isin256((int)(s_time_ms / 6)) * 2) / 256;
    add_disc(cx, star_y, 2, star_core);
    add_line(cx - sp, star_y, cx + sp, star_y, star_glow);
    add_line(cx, star_y - sp, cx, star_y + sp, star_glow);
    add_line(cx - sp / 2, star_y - sp / 2, cx + sp / 2, star_y + sp / 2, scale565(star_glow, 180));
    add_line(cx + sp / 2, star_y - sp / 2, cx - sp / 2, star_y + sp / 2, scale565(star_glow, 180));

    int wind = tilt_x_mg / 14;
    for (int i = 0; i < SNOW_COUNT; i++) {
        show_snow_t *sn = &s_snow[i];
        sn->drift += 4;
        sn->y += sn->vy + (s_tree_pulse > 0 ? 120 : 0);
        sn->x += wind + (isin256(sn->drift * 2) >> 3);
        if ((sn->y >> 8) >= SHOW_H - 2) {
            sn->y = 0;
            sn->x = rng_range(0, SHOW_W - 1) << 8;
        }
        if ((sn->x >> 8) < 0) sn->x = (SHOW_W - 1) << 8;
        if ((sn->x >> 8) >= SHOW_W) sn->x = 0;
        uint16_t sc = hex_to_565((i % 4 == 0) ? 0x00F0FF : 0xD8F8FF);
        add_px(sn->x >> 8, sn->y >> 8, scale565(sc, (uint8_t)(120 + (i % 5) * 30)));
    }
}

/* ============================================================================
 * 2. 赛博烟花 (BOOM)
 * ========================================================================== */
#define FW_ROCKET_MAX 4
#define FW_SPARK_MAX 160

typedef struct {
    int32_t x, y;
    int16_t vx, vy, target_y;
    uint16_t col;
    bool active;
} fw_rocket_t;

typedef struct {
    int32_t x, y;
    int16_t vx, vy;
    uint8_t life, max_life;
    uint16_t col;
    bool active;
} fw_spark_t;

static fw_rocket_t s_rockets[FW_ROCKET_MAX];
static fw_spark_t s_sparks[FW_SPARK_MAX];
static uint8_t s_fw_cd;

static const uint32_t kFwPal[4][2] = {
    { 0x00F0FF, 0xFF2D78 },
    { 0xFFD93D, 0xFF6B35 },
    { 0x00FFAA, 0x9B6BFF },
    { 0x5CE0FF, 0xFFFFFF },
};

static void fw_explode(int x, int y)
{
    int pal = rng_range(0, 3);
    uint16_t c0 = hex_to_565(kFwPal[pal][0]);
    uint16_t c1 = hex_to_565(kFwPal[pal][1]);
    int spawned = 0;
    for (int i = 0; i < FW_SPARK_MAX && spawned < 34; i++) {
        if (s_sparks[i].active) continue;
        int deg = (spawned * 360) / 34 + rng_range(-5, 5);
        int spd = rng_range(220, 520);
        s_sparks[i].x = x << 8;
        s_sparks[i].y = y << 8;
        s_sparks[i].vx = (int16_t)((icos256(deg) * spd) / 256);
        s_sparks[i].vy = (int16_t)((isin256(deg) * spd) / 256);
        s_sparks[i].max_life = (uint8_t)rng_range(26, 40);
        s_sparks[i].life = s_sparks[i].max_life;
        s_sparks[i].col = (spawned & 1) ? c0 : c1;
        s_sparks[i].active = true;
        spawned++;
    }
    add_disc(x, y, 3, hex_to_565(0xFFFFFF));
}

static void fw_launch(int x)
{
    for (int i = 0; i < FW_ROCKET_MAX; i++) {
        if (s_rockets[i].active) continue;
        s_rockets[i].x = x << 8;
        s_rockets[i].y = (SHOW_H - 22) << 8;
        s_rockets[i].vx = (int16_t)rng_range(-35, 35);
        s_rockets[i].vy = (int16_t)-rng_range(560, 740);
        s_rockets[i].target_y = (int16_t)rng_range(28, 72);
        s_rockets[i].col = hex_to_565(kFwPal[rng_range(0, 3)][0]);
        s_rockets[i].active = true;
        return;
    }
}

static void fw_init(void)
{
    memset(s_rockets, 0, sizeof(s_rockets));
    memset(s_sparks, 0, sizeof(s_sparks));
    s_fw_cd = 2;
    fw_explode(SHOW_W / 2 - 22, 54);
    fw_launch(SHOW_W / 2 + 28);
}

static void fw_draw(int16_t tilt_x_mg, bool shake)
{
    fade_buf(216);
    int wind = tilt_x_mg / 140;

    if (shake) {
        fw_launch(rng_range(34, 62));
        fw_launch(rng_range(68, 96));
        fw_launch(rng_range(102, 128));
    } else if (s_fw_cd == 0) {
        fw_launch(rng_range(30, SHOW_W - 30));
        s_fw_cd = (uint8_t)rng_range(18, 34);
    } else {
        s_fw_cd--;
    }

    for (int i = 0; i < FW_ROCKET_MAX; i++) {
        fw_rocket_t *rk = &s_rockets[i];
        if (!rk->active) continue;
        rk->x += rk->vx;
        rk->y += rk->vy;
        rk->vy += 12;
        int rx = rk->x >> 8, ry = rk->y >> 8;
        add_glow_dot(rx, ry, hex_to_565(0xFFFFFF), rk->col);
        if (ry <= rk->target_y || rk->vy >= -60) {
            rk->active = false;
            fw_explode(rx, ry);
        }
    }
    for (int i = 0; i < FW_SPARK_MAX; i++) {
        fw_spark_t *sp = &s_sparks[i];
        if (!sp->active) continue;
        sp->x += sp->vx;
        sp->y += sp->vy;
        sp->vx = (int16_t)((sp->vx * 244) / 256 + wind);
        sp->vy = (int16_t)((sp->vy * 244) / 256 + 18);
        if (--sp->life == 0) { sp->active = false; continue; }
        uint8_t bri = (uint8_t)((sp->life * 255) / sp->max_life);
        uint16_t c = scale565(sp->col, bri);
        int sx = sp->x >> 8, sy = sp->y >> 8;
        add_px(sx, sy, c);
        if (sp->life > sp->max_life / 2) {
            add_px(sx, sy - 1, scale565(c, 120));
        }
    }
}

/* ============================================================================
 * 3. 赛博时钟 (CLK)
 * ========================================================================== */
static const uint32_t kClkTheme[4][2] = {
    { 0x00F0FF, 0xFF2D78 }, /* Cyan + Magenta */
    { 0x00FFAA, 0x00A8FF }, /* Mint + Blue */
    { 0xFFB830, 0xFF4D6D }, /* Amber + Coral */
    { 0x9B6BFF, 0x00F0FF }, /* Violet + Cyan */
};

static void clock_draw(int16_t tilt_x_mg, bool shake)
{
    if (shake) {
        s_clock_theme = (uint8_t)((s_clock_theme + 1) & 3);
    }
    uint16_t c0 = hex_to_565(kClkTheme[s_clock_theme][0]);
    uint16_t c1 = hex_to_565(kClkTheme[s_clock_theme][1]);
    uint16_t dim = scale565(c0, 60);

    clear_buf();
    int cx = SHOW_W / 2 + (tilt_x_mg / 280);
    int cy = SHOW_H / 2 - 4;
    int rot = (int)(s_time_ms / 24) % 360;

    /* 外圈基准细环与刻度 */
    add_circle_ring(cx, cy, 62, dim);
    for (int i = 0; i < 12; i++) {
        int deg = i * 30 - 90;
        int x0 = cx + (icos256(deg) * 56) / 256;
        int y0 = cy + (isin256(deg) * 56) / 256;
        int x1 = cx + (icos256(deg) * 62) / 256;
        int y1 = cy + (isin256(deg) * 62) / 256;
        add_line(x0, y0, x1, y1, (i % 3 == 0) ? c0 : dim);
    }

    /* 旋转副环弧段 */
    for (int d = 0; d < 120; d += 2) {
        int a0 = rot + d;
        add_px(cx + (icos256(a0) * 51) / 256, cy + (isin256(a0) * 51) / 256, c1);
        int a1 = (360 - rot) + d;
        add_px(cx + (icos256(a1) * 46) / 256, cy + (isin256(a1) * 46) / 256, scale565(c0, 150));
    }

    /* 秒进度高亮弧 */
    int sec_deg = (s_ss * 360) / 60;
    for (int d = 0; d <= sec_deg; d += 2) {
        int a = d - 90;
        int px = cx + (icos256(a) * 62) / 256;
        int py = cy + (isin256(a) * 62) / 256;
        add_px(px, py, c0);
    }
    int hx = cx + (icos256(sec_deg - 90) * 62) / 256;
    int hy = cy + (isin256(sec_deg - 90) * 62) / 256;
    add_glow_dot(hx, hy, hex_to_565(0xFFFFFF), c0);

    if (s_clock_lbl) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%02u:%02u", (unsigned)s_hh, (unsigned)s_mm);
        lv_label_set_text(s_clock_lbl, buf);
        lv_obj_set_style_text_color(s_clock_lbl, lv_color_hex(0xF5FCFF), LV_PART_MAIN);
    }
    if (s_clock_sec_lbl) {
        char sbuf[16];
        snprintf(sbuf, sizeof(sbuf), "%02u", (unsigned)s_ss);
        lv_label_set_text(s_clock_sec_lbl, sbuf);
        lv_obj_set_style_text_color(s_clock_sec_lbl, lv_color_hex(kClkTheme[s_clock_theme][0]), LV_PART_MAIN);
    }
}

/* ============================================================================
 * 4. 黑客帝国数字雨 / 霓虹星云 (RAIN)
 * ========================================================================== */
#define RAIN_COLS 32
typedef struct {
    int32_t y;
    int16_t speed;
    uint8_t col_type;
} rain_col_t;

static rain_col_t s_rain[RAIN_COLS];
static uint8_t s_rain_pulse;

static void rain_init(void)
{
    for (int i = 0; i < RAIN_COLS; i++) {
        s_rain[i].y = rng_range(-SHOW_H, SHOW_H) << 8;
        s_rain[i].speed = (int16_t)rng_range(380, 920);
        s_rain[i].col_type = (uint8_t)(i % 5);
    }
    s_rain_pulse = 0;
}

static void rain_draw(int16_t tilt_x_mg, bool shake)
{
    fade_buf(208);

    if (shake) {
        s_rain_pulse = 255;
    } else if (s_rain_pulse > 8) {
        s_rain_pulse -= 8;
    } else {
        s_rain_pulse = 0;
    }

    int boost = s_rain_pulse ? 650 : 0;
    int drift = tilt_x_mg / 180;
    if (drift > 2) drift = 2;
    if (drift < -2) drift = -2;

    for (int i = 0; i < RAIN_COLS; i++) {
        s_rain[i].y += s_rain[i].speed + boost;
        int ry = s_rain[i].y >> 8;
        int rx = (i * 5 + 2 + drift) % SHOW_W;
        if (rx < 0) rx += SHOW_W;

        if (ry >= SHOW_H + 10) {
            s_rain[i].y = rng_range(-36, -4) << 8;
            s_rain[i].speed = (int16_t)rng_range(380, 920);
            continue;
        }
        if (ry >= 0 && ry < SHOW_H) {
            uint16_t tail_c = (s_rain[i].col_type == 0) ? hex_to_565(0x00F0FF) :
                              (s_rain[i].col_type == 4) ? hex_to_565(0xFF2D78) :
                                                          hex_to_565(0x00FF77);
            /* 头部高亮白点 + 随机断续矩阵码块 */
            put_px(rx, ry, hex_to_565(0xF0FFF8));
            if (rx + 1 < SHOW_W) put_px(rx + 1, ry, tail_c);
            if ((rng_next() & 3) != 0 && ry > 1) {
                put_px(rx, ry - 2, tail_c);
                if (rx + 1 < SHOW_W && (rng_next() & 1)) put_px(rx + 1, ry - 2, scale565(tail_c, 180));
            }
        }
    }
    /* 随机闪烁星云微光 */
    for (int k = 0; k < 4; k++) {
        add_px(rng_range(0, SHOW_W - 1), rng_range(0, SHOW_H - 1),
               scale565(hex_to_565(k & 1 ? 0x00F0FF : 0x7B61FF), 140));
    }
}

/* ============================================================================
 * UI 事件与公共接口
 * ========================================================================== */
static void update_pills(void)
{
    static const uint32_t kAccent[SCENE_COUNT] = {
        0x00F0FF, 0x00FFAA, 0xFF2D78, 0xFFB830, 0x00FF77
    };
    for (int i = 0; i < SCENE_COUNT; i++) {
        if (!s_pill[i]) continue;
        bool active = (i == (int)s_scene);
        lv_color_t ac = lv_color_hex(kAccent[i]);
        lv_obj_set_style_bg_color(s_pill[i], lv_color_hex(active ? 0x0E242E : 0x080C10), LV_PART_MAIN);
        lv_obj_set_style_border_color(s_pill[i], active ? ac : lv_color_hex(0x1E3642), LV_PART_MAIN);
        lv_obj_t *lbl = lv_obj_get_child(s_pill[i], 0);
        if (lbl) {
            lv_obj_set_style_text_color(lbl, active ? ac : lv_color_hex(0x708896), LV_PART_MAIN);
        }
    }
    bool is_clk = (s_scene == SCENE_CLOCK);
    if (s_clock_lbl) lv_obj_set_hidden(s_clock_lbl, !is_clk);
    if (s_clock_sec_lbl) lv_obj_set_hidden(s_clock_sec_lbl, !is_clk);
}

static void canvas_click_cb(lv_event_t *e)
{
    (void)e;
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_point_t pt;
    lv_indev_get_point(indev, &pt);

    int cx = pt.x / SHOW_SCALE;
    int cy = pt.y / SHOW_SCALE;
    if (cx < 8) cx = 8;
    if (cx > SHOW_W - 8) cx = SHOW_W - 8;
    if (cy < 18) cy = 18;
    if (cy > SHOW_H - 36) cy = SHOW_H - 36;

    if (s_scene == SCENE_FISH) {
        for (int i = 0; i < FOOD_COUNT; i++) {
            if (!s_food[i].active) {
                s_food[i].x = cx << 8;
                s_food[i].y = cy << 8;
                s_food[i].ttl = 140;
                s_food[i].active = true;
                break;
            }
        }
        s_ripple_x = (int16_t)cx;
        s_ripple_y = (int16_t)cy;
        s_ripple_r = 2;
        s_ripple_on = true;
    } else if (s_scene == SCENE_TREE) {
        s_tree_pulse = 255;
    } else if (s_scene == SCENE_FIREWORKS) {
        fw_explode(cx, cy);
    } else if (s_scene == SCENE_CLOCK) {
        s_clock_theme = (uint8_t)((s_clock_theme + 1) & 3);
    } else if (s_scene == SCENE_RAIN) {
        s_rain_pulse = 255;
        add_circle_ring(cx, cy, 10, hex_to_565(0x00FFAA));
        add_circle_ring(cx, cy, 16, hex_to_565(0x00F0FF));
    }
}

static void pill_click_cb(lv_event_t *e)
{
    prism_ui_set_scene((prism_scene_t)(uintptr_t)lv_event_get_user_data(e));
}

static void flip_click_cb(lv_event_t *e)
{
    (void)e;
    if (s_mirror_cb) s_mirror_cb();
}

static void bri_click_cb(lv_event_t *e)
{
    (void)e;
    if (s_bri_cb) s_bri_cb();
}

static void rot_click_cb(lv_event_t *e)
{
    (void)e;
    if (s_rot_cb) s_rot_cb();
}

static lv_obj_t *make_hud_btn(lv_obj_t *parent, int x, int y, int w, int h, const char *txt)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_border_width(btn, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(btn, lv_color_hex(0x234252), LV_PART_MAIN);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x080D12), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(btn, LV_OPA_80, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(btn, 0, LV_PART_MAIN);

    lv_obj_t *lbl = lv_label_create(btn);
    lv_label_set_text(lbl, txt);
    lv_obj_set_style_text_font(lbl, &lv_font_montserrat_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0x88AAB8), LV_PART_MAIN);
    lv_obj_center(lbl);
    return btn;
}

void prism_ui_init(bool mirror_on, uint8_t bri_idx)
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_scrollable(scr, false);

    s_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_dsc.header.cf = LV_COLOR_FORMAT_RGB565_SWAPPED;
    s_dsc.header.w = SHOW_W;
    s_dsc.header.h = SHOW_H;
    s_dsc.header.stride = SHOW_W * sizeof(uint16_t);
    s_dsc.data_size = sizeof(s_buf);
    s_dsc.data = (const uint8_t *)s_buf;

    s_img = lv_image_create(scr);
    lv_image_set_src(s_img, &s_dsc);
    lv_obj_set_size(s_img, SHOW_W, SHOW_H);
    lv_obj_set_pos(s_img, 0, 0);
    lv_image_set_pivot(s_img, 0, 0);
    lv_image_set_scale(s_img, SHOW_LV_SCALE);
    lv_image_set_antialias(s_img, false);
    lv_obj_set_clickable(s_img, true);
    lv_obj_add_event_cb(s_img, canvas_click_cb, LV_EVENT_CLICKED, NULL);

    /* 时钟模式居中数字（内置 Montserrat 48，无需外部字库） */
    s_clock_lbl = lv_label_create(scr);
    lv_obj_set_style_text_font(s_clock_lbl, &lv_font_montserrat_48, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_clock_lbl, lv_color_hex(0xF5FCFF), LV_PART_MAIN);
    lv_obj_align(s_clock_lbl, LV_ALIGN_CENTER, 0, -20);
    lv_label_set_text(s_clock_lbl, "00:00");
    lv_obj_set_hidden(s_clock_lbl, true);

    s_clock_sec_lbl = lv_label_create(scr);
    lv_obj_set_style_text_font(s_clock_sec_lbl, &lv_font_montserrat_24, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_clock_sec_lbl, lv_color_hex(0x00F0FF), LV_PART_MAIN);
    lv_obj_align(s_clock_sec_lbl, LV_ALIGN_CENTER, 0, 26);
    lv_label_set_text(s_clock_sec_lbl, "00");
    lv_obj_set_hidden(s_clock_sec_lbl, true);

    /* 顶部极简控制胶囊：亮度 / 旋转 / 棱镜垂直镜像开关 */
    s_bri_btn = make_hud_btn(scr, 18, 12, 74, 30, "100%");
    lv_obj_add_event_cb(s_bri_btn, bri_click_cb, LV_EVENT_CLICKED, NULL);

    s_rot_btn = make_hud_btn(scr, (SCREEN_W - 74) / 2, 12, 74, 30, "90");
    lv_obj_add_event_cb(s_rot_btn, rot_click_cb, LV_EVENT_CLICKED, NULL);

    s_flip_btn = make_hud_btn(scr, SCREEN_W - 92, 12, 74, 30, "FLIP");
    lv_obj_add_event_cb(s_flip_btn, flip_click_cb, LV_EVENT_CLICKED, NULL);

    /* 底部 5 场景胶囊切换条 */
    static const char *const kLabels[SCENE_COUNT] = { "TANK", "TREE", "BOOM", "CLK", "RAIN" };
    int pw = 80, ph = 36, gap = 8;
    int sx = (SCREEN_W - (SCENE_COUNT * pw + (SCENE_COUNT - 1) * gap)) / 2;
    int sy = SCREEN_H - 48;
    for (int i = 0; i < SCENE_COUNT; i++) {
        s_pill[i] = make_hud_btn(scr, sx + i * (pw + gap), sy, pw, ph, kLabels[i]);
        lv_obj_add_event_cb(s_pill[i], pill_click_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
    }

    prism_ui_set_mirror_state(mirror_on);
    prism_ui_set_bri_state(bri_idx);
    prism_ui_set_scene(SCENE_FISH);
}

void prism_ui_set_scene(prism_scene_t scene)
{
    if (scene >= SCENE_COUNT) scene = SCENE_FISH;
    s_scene = scene;
    clear_buf();
    if (s_scene == SCENE_FISH) { fish_init(); fish_draw(0, false); }
    else if (s_scene == SCENE_TREE) { tree_init(); tree_draw(0, false); }
    else if (s_scene == SCENE_FIREWORKS) { fw_init(); fw_draw(0, false); }
    else if (s_scene == SCENE_CLOCK) { clock_draw(0, false); }
    else { rain_init(); rain_draw(0, false); }
    update_pills();
    if (s_img) lv_obj_invalidate(s_img);
}

void prism_ui_next_scene(void)
{
    prism_ui_set_scene((prism_scene_t)(((int)s_scene + 1) % SCENE_COUNT));
}

prism_scene_t prism_ui_scene(void)
{
    return s_scene;
}

void prism_ui_set_time(uint8_t hh, uint8_t mm, uint8_t ss)
{
    s_hh = hh;
    s_mm = mm;
    s_ss = ss;
}

void prism_ui_set_mirror_state(bool mirror_on)
{
    if (!s_flip_btn) return;
    lv_obj_set_style_border_color(s_flip_btn,
                                  lv_color_hex(mirror_on ? 0x00F0FF : 0x234252),
                                  LV_PART_MAIN);
    lv_obj_t *lbl = lv_obj_get_child(s_flip_btn, 0);
    if (lbl) {
        lv_label_set_text(lbl, mirror_on ? "FLIP*" : "FLAT");
        lv_obj_set_style_text_color(lbl,
                                    lv_color_hex(mirror_on ? 0x00F0FF : 0x88AAB8),
                                    LV_PART_MAIN);
    }
}

void prism_ui_set_bri_state(uint8_t bri_idx)
{
    static const char *const kBri[3] = { "35%", "70%", "100%" };
    if (!s_bri_btn) return;
    lv_obj_t *lbl = lv_obj_get_child(s_bri_btn, 0);
    if (lbl) {
        lv_label_set_text(lbl, kBri[bri_idx % 3]);
    }
}

void prism_ui_set_mirror_cb(void (*cb)(void)) { s_mirror_cb = cb; }
void prism_ui_set_bri_cb(void (*cb)(void)) { s_bri_cb = cb; }
void prism_ui_set_rot_cb(void (*cb)(void)) { s_rot_cb = cb; }

void prism_ui_set_rot_state(int rot)
{
    static const char *const kRot[4] = { "0", "90", "180", "270" };
    if (!s_rot_btn) return;
    lv_obj_t *lbl = lv_obj_get_child(s_rot_btn, 0);
    if (lbl) {
        lv_label_set_text(lbl, kRot[rot & 3]);
    }
}

void prism_ui_step(uint32_t dt_ms, int16_t tilt_x_mg, int16_t tilt_y_mg, bool shake)
{
    (void)tilt_y_mg;
    s_time_ms += dt_ms;
    switch (s_scene) {
    case SCENE_FISH:      fish_draw(tilt_x_mg, shake); break;
    case SCENE_TREE:      tree_draw(tilt_x_mg, shake); break;
    case SCENE_FIREWORKS: fw_draw(tilt_x_mg, shake); break;
    case SCENE_CLOCK:     clock_draw(tilt_x_mg, shake); break;
    case SCENE_RAIN:      rain_draw(tilt_x_mg, shake); break;
    default: break;
    }
    if (s_img) lv_obj_invalidate(s_img);
}
