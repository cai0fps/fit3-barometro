/* SPDX-License-Identifier: Apache-2.0 */
/* Minimal host stub of fit3-toolkit's ui.h for unit & sanitizer testing of baro_probe.c */
#ifndef BARO_HOST_STUB_H
#define BARO_HOST_STUB_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t  u8;
typedef int32_t  i32;

#define SCREEN_W     256
#define SCREEN_H     402
#define TXT_MAX      28
#define FL_CLICKABLE (1u << 1)
#define FL_SCROLLABLE (1u << 4)
#define EV_CLICKED   7
#define ALIGN_LEFT   0
#define ALIGN_CENTER 2
#define ALIGN_RIGHT  3

#define FT_POINT ((const void *)1)
#define FT_GAMES ((const void *)2)
#define FT_NAME  ((const void *)3)
#define FT_BTN   ((const void *)4)
#define FT_SMALL ((const void *)5)

#define C_BLACK   0x0000
#define C_WHITE   0xffff
#define C_CARD    0x2124
#define C_BTN     0x5ade
#define C_BTN_OFF 0x2124
#define C_MUTED   0xadd8
#define C_LINE    0x4a49
#define C_WARN    0xc986

typedef struct lv_event lv_event_t;

typedef struct lv_obj {
    struct lv_obj *parent;
    struct lv_obj *children[128];
    int child_cnt;
    i32 x, y, w, h, radius, border_w, pad;
    u32 bg_opa, scrollbar_mode, scroll_dir, align;
    u16 bg_color, text_color;
    u32 flags;
    char text[64];
    void (*cb)(lv_event_t *);
    void *ud;
} lv_obj_t;

typedef struct lv_timer {
    void (*cb)(struct lv_timer *);
    u32 period_ms;
    void *ud;
} lv_timer_t;

struct lv_event {
    lv_obj_t *target;
    u32 code;
    void *ud;
};

typedef struct {
    const char *name;
    const void *icon;
    void *(*create)(lv_obj_t *root);
    int (*back)(void *state);
    void (*destroy)(void *state);
} App;

#define APP_EXPORT(id, nm, ic, cr, bk, de) \
    const App f3x_app = { nm, ic, cr, bk, de };

typedef struct {
    u8 scale;
    u8 icon;
    u8 day;
    int16_t temp, hi, lo;
    char city[192];
} MockCity;

static struct {
    u32 tick_ms;
    i32 sensor_enable_rc;
    i32 sensor_read_rc;
    float sensor_hpa; /* positive hPa; stub writes -sensor_hpa as IEEE-754 float into raw[0] */
    int sensor_enabled_hw;

    u8 blob_data[128];
    u32 blob_len;
    int flash_writes;

    int motor_calls;
    u32 last_motor_id;

    u8 weather_total;
    MockCity cities[4];
} g_stub;

static inline void fill8(void *d, u8 v, u32 n) {
    u8 *a = (u8 *)d;
    while (n--) *a++ = v;
}

static inline char *put(char *b, const char *s) {
    while (*s) *b++ = *s++;
    *b = 0;
    return b;
}

static inline char *putn(char *b, u32 v, int pad) {
    char t[11];
    int n = 0;
    do { t[n++] = (char)('0' + v % 10u); v /= 10u; } while (v && n < 10);
    while (n < pad && n < 10) t[n++] = '0';
    while (n) *b++ = t[--n];
    *b = 0;
    return b;
}

static inline lv_obj_t *lv_obj_create(lv_obj_t *parent) {
    lv_obj_t *o = (lv_obj_t *)calloc(1, sizeof(lv_obj_t));
    o->parent = parent;
    o->flags = FL_CLICKABLE | FL_SCROLLABLE;
    o->bg_opa = 255;
    if (parent && parent->child_cnt < 128) {
        parent->children[parent->child_cnt++] = o;
    }
    return o;
}

static inline void lv_obj_clean(lv_obj_t *o) {
    if (!o) return;
    for (int i = 0; i < o->child_cnt; i++) {
        lv_obj_clean(o->children[i]);
        free(o->children[i]);
        o->children[i] = NULL;
    }
    o->child_cnt = 0;
}

static inline void lv_obj_set_size(lv_obj_t *o, i32 w, i32 h) { o->w = w; o->h = h; }
static inline void lv_obj_set_pos(lv_obj_t *o, i32 x, i32 y) { o->x = x; o->y = y; }
static inline void lv_obj_clear_flag(lv_obj_t *o, u32 f) { o->flags &= ~f; }
static inline void lv_obj_set_scrollbar_mode(lv_obj_t *o, u32 m) { o->scrollbar_mode = m; }
static inline void lv_obj_set_scroll_dir(lv_obj_t *o, u32 d) { o->scroll_dir = d; }
static inline void set_bg_color(lv_obj_t *o, u16 c) { o->bg_color = c; }
static inline void set_bg_opa(lv_obj_t *o, u32 v) { o->bg_opa = v; }
static inline void set_border_width(lv_obj_t *o, i32 v) { o->border_w = v; }
static inline void set_radius(lv_obj_t *o, i32 v) { o->radius = v; }
static inline void set_pad_all(lv_obj_t *o, i32 v) { o->pad = v; }
static inline void set_text_color(lv_obj_t *o, u16 c) { o->text_color = c; }

static inline void lv_label_set_text(lv_obj_t *o, const char *s) {
    strncpy(o->text, s, sizeof(o->text) - 1);
    o->text[sizeof(o->text) - 1] = 0;
}

static inline void set_txt(lv_obj_t *lab, char *cache, const char *t) {
    int i = 0;
    while (i < TXT_MAX - 1 && t[i] && cache[i] == t[i]) i++;
    if (cache[i] == t[i] && (i == TXT_MAX - 1 || !t[i])) return;
    for (i = 0; i < TXT_MAX - 1 && t[i]; i++) cache[i] = t[i];
    cache[i] = 0;
    if (lab) lv_label_set_text(lab, cache);
}

static inline void lv_obj_add_event_cb(lv_obj_t *o, void (*cb)(lv_event_t *), u32 code, void *ud) {
    (void)code;
    o->cb = cb;
    o->ud = ud;
}

static inline u32 lv_event_get_code(lv_event_t *e) { return e->code; }
static inline void *lv_event_get_user_data(lv_event_t *e) { return e->ud; }

static inline lv_obj_t *mk_box(lv_obj_t *p, i32 x, i32 y, i32 w, i32 h, i32 r, u16 c) {
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_clear_flag(o, FL_SCROLLABLE);
    o->x = x; o->y = y; o->w = w; o->h = h; o->radius = r; o->bg_color = c;
    return o;
}

static inline lv_obj_t *mk_text(lv_obj_t *p, i32 x, i32 y, i32 w, const void *font, u16 c, u32 align, const char *text) {
    (void)font;
    lv_obj_t *o = lv_obj_create(p);
    o->x = x; o->y = y; o->w = w; o->text_color = c; o->align = align;
    lv_label_set_text(o, text);
    return o;
}

static inline lv_obj_t *mk_pill(lv_obj_t *p, i32 x, i32 y, i32 w, const char *text, lv_obj_t **lab, void (*cb)(lv_event_t *), void *ud) {
    lv_obj_t *b = mk_box(p, x, y, w, 52, 100, C_BTN);
    lv_obj_t *l = mk_text(b, 0, 13, w, FT_BTN, C_WHITE, ALIGN_CENTER, text);
    if (lab) *lab = l;
    lv_obj_add_event_cb(b, cb, 0, ud);
    return b;
}

static inline lv_timer_t *lv_timer_create(void (*cb)(lv_timer_t *), u32 ms, void *ud) {
    lv_timer_t *t = (lv_timer_t *)calloc(1, sizeof(lv_timer_t));
    t->cb = cb; t->period_ms = ms; t->ud = ud;
    return t;
}

static inline void lv_timer_del(lv_timer_t *t) { free(t); }
static inline void *timer_user_data(lv_timer_t *t) { return t->ud; }
static inline u32 lv_tick_get(void) { return g_stub.tick_ms; }

static inline void *app_malloc(u32 n) { return malloc(n); }
static inline void app_free(void *p) { free(p); }

static inline void motor_once(u32 id, i32 flag) {
    (void)flag;
    g_stub.motor_calls++;
    g_stub.last_motor_id = id;
}

static inline void blob_save(const char *path, const void *p, u32 n) {
    (void)path;
    if (n <= sizeof(g_stub.blob_data)) {
        memcpy(g_stub.blob_data, p, n);
        g_stub.blob_len = n;
        g_stub.flash_writes++;
    }
}

static inline int blob_load(const char *path, void *p, u32 n) {
    (void)path;
    if (g_stub.blob_len != n) return 0;
    memcpy(p, g_stub.blob_data, n);
    return 1;
}

static inline i32 mock_sensor_ctrl(u32 id, u32 cmd, u32 arg, void *out) {
    (void)id; (void)arg;
    if (cmd == 2) {
        if (g_stub.sensor_enable_rc == 0) g_stub.sensor_enabled_hw = 1;
        return g_stub.sensor_enable_rc;
    }
    if (cmd == 3) {
        g_stub.sensor_enabled_hw = 0;
        return 0;
    }
    if (cmd == 1) {
        if (g_stub.sensor_read_rc != 0) return g_stub.sensor_read_rc;
        float neg = -g_stub.sensor_hpa;
        u32 bits = 0;
        memcpy(&bits, &neg, sizeof(bits));
        ((u32 *)out)[0] = bits;
        return 0;
    }
    return -1;
}

static inline u32 mock_weather_get(void *buf, u32 max_n, u32 idx, u8 *total) {
    (void)max_n;
    *total = g_stub.weather_total;
    if (g_stub.weather_total == 0 || idx >= g_stub.weather_total) return 0;
    u8 *b = (u8 *)buf;
    const MockCity *c = &g_stub.cities[idx];
    b[20] = c->scale;
    memcpy(b + 29, c->city, sizeof(c->city));
    b[221] = c->icon;
    b[228] = (u8)(c->temp & 0xff); b[229] = (u8)((u16)c->temp >> 8);
    b[230] = (u8)(c->hi & 0xff);   b[231] = (u8)((u16)c->hi >> 8);
    b[232] = (u8)(c->lo & 0xff);   b[233] = (u8)((u16)c->lo >> 8);
    b[264] = c->day;
    return 1;
}

#define SENSOR_CTRL(id, cmd, arg, out)      mock_sensor_ctrl(id, cmd, arg, out)
#define WEATHER_GET(buf, max_n, idx, total) mock_weather_get(buf, max_n, idx, total)

#endif /* BARO_HOST_STUB_H */
