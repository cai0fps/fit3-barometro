/* SPDX-License-Identifier: Apache-2.0 */
/* baro_probe.c v7: Barometro Pro — Premium AMOLED 4-Page Layout (.f3x)
 * for Samsung Galaxy Fit3 (SM-R390, R390XXU0AZA3, fit3-toolkit).
 *
 * Verified LIVE on real hardware:
 *   sensor_ctrl(3, 2, 0, 0)     @ 0x2c0f06dc -> enable barometer
 *   sensor_ctrl(3, 1, 0, raw)   @ 0x2c0f06dc -> raw[0] float = -(pressure hPa)
 *   sensor_ctrl(3, 3, 0, 0)     @ 0x2c0f06dc -> disable barometer
 *
 * Disassembled from R390XXU0AZA3 (main_aza3.bin):
 *   weather_get_info(buf, max, idx, &total) @ 0x2c1098dc (580-byte WeatherInfo)
 */
#include "ui.h"

typedef unsigned long long u64;
typedef signed short i16;

#define SENSOR_CTRL(id, cmd, arg, out)      F(0x2c0f06dc, i32, (u32, u32, u32, void *))(id, cmd, arg, out)
#define WEATHER_GET(buf, max_n, idx, total) F(0x2c1098dc, u32, (void *, u32, u32, u8 *))(buf, max_n, idx, total)

#define WEATHER_SZ 580u
#define SAVE_PATH  "/user/baro.dat"
#define SAVE_MAGIC 0x42415234u /* "BAR4" */

#define C_PANEL  0x1903
#define C_BAR_BG 0x10a2
#define C_DIV    0x31a6
#define C_CYAN   0x5e7f
#define C_GREEN  0x3666
#define C_GOLD   0xfee8
#define C_ORANGE 0xfc08
#define C_RED    0xf986

#define HIST_N     20
#define BAR_MAXH   46
#define BAR_BASE   82
#define ALERT_STEP 50 /* 0.50 hPa (~4.2 m) */

typedef struct {
    u32 magic;
    i32 p_ref;
    i32 qnh_x100;
    i32 p_min;
    i32 p_max;
    u8 alert_on;
    u8 pad[3];
} BaroSave;

typedef struct {
    u8 enabled;
    u8 has_data;
    u8 has_ref;
    u8 page;          /* 0 = baro, 1 = altimeter, 2 = units/cal, 3 = weather */
    u8 need_rebuild;
    u8 alert_on;
    u8 hist_count;
    u8 hist_head;

    /* Phone weather cache (read via 0x2c1098dc) */
    u8 w_ok;
    u8 w_total;
    u8 w_scale;       /* 0 = C, 1 = F */
    u8 w_icon;
    u8 w_day;
    i16 w_temp, w_hi, w_lo;
    char w_city[24];
    u32 last_w_t;
    u8 w_buf[WEATHER_SZ];

    i32 hist[HIST_N]; /* hPa * 100 */
    i32 p_x100;       /* latest pressure (hPa * 100) */
    i32 p_prev;       /* previous sample for vertical speed */
    i32 p_alert_ref;  /* anchor for vibration alert */
    i32 p_min;
    i32 p_max;
    i32 p_ref;        /* relative 0.0 m reference */
    i32 qnh_x100;     /* sea-level pressure calibration (default 101325) */
    i32 rel_hi_dm;    /* peak climb (0.1 m) */
    i32 rel_lo_dm;    /* peak descent (0.1 m) */
    i32 vs_dm_s10;    /* vertical speed in 0.1 m/s */

    u32 raw[16];
    u32 last_read_t;

    lv_obj_t *root;
    lv_timer_t *timer;

    /* Page 0 */
    lv_obj_t *l_hpa, *l_alt, *l_qnh, *l_wx, *l_rel, *l_flr;
    lv_obj_t *bars[HIST_N];

    /* Page 1 */
    lv_obj_t *l_p1_rel, *l_p1_spd, *l_hi, *l_lo, *l_p1_alt, *l_alert, *d_alert;

    /* Page 2 */
    lv_obj_t *l_mmhg, *l_atm, *l_inhg, *l_psi, *l_min, *l_max, *l_dp, *l_p2_qnh;

    /* Page 3 */
    lv_obj_t *l_w_city, *l_w_temp, *l_w_hilo, *l_w_icon, *l_w_baro, *l_w_trend, *l_w_dp, *l_w_stat, *d_w_stat;

    /* Caches */
    char t_hpa[TXT_MAX], t_alt[TXT_MAX], t_qnh[TXT_MAX], t_wx[TXT_MAX];
    char t_rel[TXT_MAX], t_flr[TXT_MAX], t_spd[TXT_MAX], t_hi[TXT_MAX];
    char t_lo[TXT_MAX], t_p1_alt[TXT_MAX], t_alert[TXT_MAX];
    char t_mmhg[TXT_MAX], t_atm[TXT_MAX], t_inhg[TXT_MAX], t_psi[TXT_MAX];
    char t_min[TXT_MAX], t_max[TXT_MAX], t_dp[TXT_MAX];
    char t_w_city[TXT_MAX], t_w_temp[TXT_MAX], t_w_hilo[TXT_MAX];
    char t_w_icon[TXT_MAX], t_w_baro[TXT_MAX], t_w_trend[TXT_MAX], t_w_dp[TXT_MAX], t_w_stat[TXT_MAX];
} BaroState;

static i32 f32_abs_scaled(u32 bits, u32 scale) {
    u32 raw_exp = (bits >> 23) & 0xffu;
    if (raw_exp == 0 || raw_exp == 0xffu) return 0;
    i32 exp = (i32)raw_exp - 127;
    if (exp < -16 || exp > 20) return 0;
    u64 mant = (u64)((bits & 0x7fffffu) | 0x800000u) * (u64)scale;
    i32 shift = exp - 23;
    u64 val = (shift >= 0) ? (mant << shift) : ((mant + (1ULL << ((u32)(-shift) - 1))) >> (u32)(-shift));
    return (i32)val;
}

static char *fmt_fix(char *b, i32 v, u32 div, int frac, const char *suf) {
    if (v < 0) { *b++ = '-'; v = -v; }
    u32 uv = (u32)v;
    b = putn(b, uv / div, 1);
    *b++ = '.';
    b = putn(b, uv % div, frac);
    return put(b, suf);
}

static char *fmt_sfix(char *b, i32 v, u32 div, int frac, const char *suf) {
    if (v >= 0) *b++ = '+';
    return fmt_fix(b, v, div, frac, suf);
}

static char *put_temp(char *b, i16 t, u8 scale) {
    if (t < 0) { *b++ = '-'; b = putn(b, (u32)(-t), 1); }
    else b = putn(b, (u32)t, 1);
    return put(b, scale ? " F" : " C");
}

static lv_obj_t *mk_decor(lv_obj_t *p, i32 x, i32 y, i32 w, i32 h, i32 r, u16 c) {
    lv_obj_t *o = mk_box(p, x, y, w, h, r, c);
    lv_obj_clear_flag(o, FL_CLICKABLE);
    return o;
}

static void mk_header(lv_obj_t *root, const char *title, u16 color, u8 page) {
    mk_text(root, 12, 4, 156, FT_SMALL, color, ALIGN_LEFT, title);
    i32 dx = 186;
    for (u8 i = 0; i < 4; i++) {
        if (i == page) {
            mk_decor(root, dx, 12, 16, 7, 4, color);
            dx += 21;
        } else {
            mk_decor(root, dx, 12, 7, 7, 4, C_DIV);
            dx += 12;
        }
    }
}

static void save_state(BaroState *s) {
    BaroSave sv;
    fill8(&sv, 0, sizeof(sv));
    sv.magic = SAVE_MAGIC;
    sv.p_ref = s->p_ref;
    sv.qnh_x100 = s->qnh_x100;
    sv.p_min = s->p_min;
    sv.p_max = s->p_max;
    sv.alert_on = s->alert_on;
    blob_save(SAVE_PATH, &sv, sizeof(sv));
}

static void load_state(BaroState *s) {
    BaroSave sv;
    s->qnh_x100 = 101325;
    s->alert_on = 0;
    if (!blob_load(SAVE_PATH, &sv, sizeof(sv))) return;
    if (sv.magic != SAVE_MAGIC) return;
    if (sv.qnh_x100 >= 90000 && sv.qnh_x100 <= 110000) s->qnh_x100 = sv.qnh_x100;
    if (sv.p_ref >= 30000 && sv.p_ref <= 120000) {
        s->p_ref = sv.p_ref;
        s->has_ref = 1;
    }
    if (sv.p_min >= 30000 && sv.p_min <= 120000) s->p_min = sv.p_min;
    if (sv.p_max >= 30000 && sv.p_max <= 120000) s->p_max = sv.p_max;
    s->alert_on = sv.alert_on ? 1 : 0;
}

static void copy_city_ascii(char *dst, const u8 *src, int maxlen) {
    int i = 0, o = 0;
    while (src[i] && o < maxlen - 1) {
        u8 c = src[i++];
        if (c >= 32 && c < 127) {
            dst[o++] = (char)c;
        } else if (c == 0xc3 && src[i]) {
            u8 n = src[i++];
            if (n >= 0x80 && n <= 0x85) dst[o++] = 'A';
            else if (n == 0x87) dst[o++] = 'C';
            else if (n >= 0x88 && n <= 0x8b) dst[o++] = 'E';
            else if (n >= 0x8c && n <= 0x8f) dst[o++] = 'I';
            else if (n >= 0x92 && n <= 0x96) dst[o++] = 'O';
            else if (n >= 0x99 && n <= 0x9c) dst[o++] = 'U';
            else if (n >= 0xa0 && n <= 0xa5) dst[o++] = 'a';
            else if (n == 0xa7) dst[o++] = 'c';
            else if (n >= 0xa8 && n <= 0xab) dst[o++] = 'e';
            else if (n >= 0xac && n <= 0xaf) dst[o++] = 'i';
            else if (n >= 0xb2 && n <= 0xb6) dst[o++] = 'o';
            else if (n >= 0xb9 && n <= 0xbc) dst[o++] = 'u';
        }
    }
    dst[o] = 0;
    if (o == 0) put(dst, "Sem cidade");
}

static void read_weather(BaroState *s) {
    u8 total = 0;
    fill8(s->w_buf, 0, sizeof(s->w_buf));
    u32 n = WEATHER_GET(s->w_buf, 1u, 0u, &total);
    s->w_total = total;
    s->last_w_t = lv_tick_get();
    if (n > 0) {
        s->w_ok = 1;
        s->w_scale = s->w_buf[20];
        s->w_icon = s->w_buf[221];
        s->w_temp = (i16)((u16)s->w_buf[228] | ((u16)s->w_buf[229] << 8));
        s->w_hi   = (i16)((u16)s->w_buf[230] | ((u16)s->w_buf[231] << 8));
        s->w_lo   = (i16)((u16)s->w_buf[232] | ((u16)s->w_buf[233] << 8));
        s->w_day  = s->w_buf[264];
        copy_city_ascii(s->w_city, s->w_buf + 29, sizeof(s->w_city));
    } else {
        s->w_ok = 0;
        put(s->w_city, "Sem clima");
    }
}

static i32 hist_delta(const BaroState *s) {
    if (s->hist_count < 2) return 0;
    u8 oldest = (s->hist_count < HIST_N) ? 0 : s->hist_head;
    return s->p_x100 - s->hist[oldest];
}

static void weather_short(const BaroState *s, const char **txt, u16 *col) {
    i32 dp = hist_delta(s);
    if (dp <= -35) { *txt = "Chuva!";   *col = C_RED;    return; }
    if (dp <= -10) { *txt = "Nublando"; *col = C_ORANGE; return; }
    if (dp >= 35)  { *txt = "Melhora!"; *col = C_GREEN;  return; }
    if (dp >= 10)  { *txt = "Firmando"; *col = C_GREEN;  return; }
    if (s->qnh_x100 >= 102000) { *txt = "Seco/Bom"; *col = C_GOLD; return; }
    *txt = "Estavel"; *col = C_CYAN;
}

static void render_sparkline(BaroState *s) {
    if (s->hist_count == 0) {
        for (int i = 0; i < HIST_N; i++) {
            if (!s->bars[i]) continue;
            lv_obj_set_size(s->bars[i], 8, 5);
            lv_obj_set_pos(s->bars[i], 13 + i * 11, BAR_BASE - 5);
            set_bg_color(s->bars[i], C_BAR_BG);
        }
        return;
    }

    i32 mn = 1000000, mx = -1000000;
    u8 start = (s->hist_count < HIST_N) ? 0 : s->hist_head;
    for (u8 k = 0; k < s->hist_count; k++) {
        i32 v = s->hist[(start + k) % HIST_N];
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    i32 span = mx - mn;
    if (span < 10) span = 10;

    int pad = HIST_N - s->hist_count;
    for (int i = 0; i < HIST_N; i++) {
        if (!s->bars[i]) continue;
        if (i < pad) {
            lv_obj_set_size(s->bars[i], 8, 5);
            lv_obj_set_pos(s->bars[i], 13 + i * 11, BAR_BASE - 5);
            set_bg_color(s->bars[i], C_BAR_BG);
        } else {
            int k = i - pad;
            i32 v = s->hist[(start + k) % HIST_N];
            i32 h = 8 + ((v - mn) * (BAR_MAXH - 8)) / span;
            if (h < 8) h = 8;
            if (h > BAR_MAXH) h = BAR_MAXH;
            lv_obj_set_size(s->bars[i], 8, h);
            lv_obj_set_pos(s->bars[i], 13 + i * 11, BAR_BASE - h);
            set_bg_color(s->bars[i], (i == HIST_N - 1) ? C_GOLD : C_CYAN);
        }
    }
}

static void baro_render(BaroState *s) {
    char b[TXT_MAX], *p;
    i32 rel_dm = (s->has_data && s->has_ref) ? ((s->p_ref - s->p_x100) * 84) / 100 : 0;
    i32 floors = rel_dm / 30;
    i32 alt_m  = s->has_data ? ((s->qnh_x100 - s->p_x100) * 84) / 1000 : 0;

    if (s->page == 0) {
        if (!s->enabled) {
            set_txt(s->l_hpa, s->t_hpa, "Erro sensor");
            set_txt(s->l_alt, s->t_alt, "Baro off");
            return;
        }
        if (!s->has_data) {
            set_txt(s->l_hpa, s->t_hpa, "Lendo...");
            set_txt(s->l_alt, s->t_alt, "Aguarde 1s");
            render_sparkline(s);
            return;
        }

        fmt_fix(b, s->p_x100, 100u, 2, " hPa");
        set_txt(s->l_hpa, s->t_hpa, b);

        p = put(b, "Alt: ");
        if (alt_m < 0) { *p++ = '-'; p = putn(p, (u32)(-alt_m), 1); }
        else p = putn(p, (u32)alt_m, 1);
        put(p, " m");
        set_txt(s->l_alt, s->t_alt, b);

        p = put(b, "QNH ");
        fmt_fix(p, s->qnh_x100 / 10, 10u, 1, " hPa");
        set_txt(s->l_qnh, s->t_qnh, b);

        const char *wx = "Estavel"; u16 wc = C_CYAN;
        weather_short(s, &wx, &wc);
        set_txt(s->l_wx, s->t_wx, wx);
        set_text_color(s->l_wx, wc);

        fmt_sfix(b, rel_dm, 10u, 1, " m");
        set_txt(s->l_rel, s->t_rel, b);

        p = (floors >= 0) ? put(b, "+") : put(b, "-");
        p = putn(p, (u32)(floors >= 0 ? floors : -floors), 1);
        put(p, " and");
        set_txt(s->l_flr, s->t_flr, b);

        render_sparkline(s);
        return;
    }

    if (s->page == 1) {
        fmt_sfix(b, rel_dm, 10u, 1, " m");
        set_txt(s->l_p1_rel, s->t_rel, b);

        p = (floors >= 0) ? put(b, "+") : put(b, "-");
        p = putn(p, (u32)(floors >= 0 ? floors : -floors), 1);
        p = put(p, " and  ");
        fmt_sfix(p, s->vs_dm_s10, 10u, 1, " m/s");
        set_txt(s->l_p1_spd, s->t_spd, b);

        fmt_sfix(b, s->rel_hi_dm, 10u, 1, " m");
        set_txt(s->l_hi, s->t_hi, b);

        fmt_sfix(b, s->rel_lo_dm, 10u, 1, " m");
        set_txt(s->l_lo, s->t_lo, b);

        p = put(b, "Alt: ");
        if (alt_m < 0) { *p++ = '-'; p = putn(p, (u32)(-alt_m), 1); }
        else p = putn(p, (u32)alt_m, 1);
        p = put(p, " m (");
        p = putn(p, (u32)(s->qnh_x100 / 100), 1);
        put(p, ")");
        set_txt(s->l_p1_alt, s->t_p1_alt, b);

        set_txt(s->l_alert, s->t_alert, s->alert_on ? "Alerta: ON" : "Alerta: OFF");
        set_text_color(s->l_alert, s->alert_on ? C_GREEN : C_MUTED);
        if (s->d_alert) set_bg_color(s->d_alert, s->alert_on ? C_GREEN : C_DIV);
        return;
    }

    if (s->page == 2) {
        if (s->has_data) {
            i32 mmhg_x10 = (s->p_x100 * 7501) / 100000;
            fmt_fix(b, mmhg_x10, 10u, 1, ""); set_txt(s->l_mmhg, s->t_mmhg, b);

            i32 atm_x1000 = (s->p_x100 * 1000) / 101325;
            fmt_fix(b, atm_x1000, 1000u, 3, ""); set_txt(s->l_atm, s->t_atm, b);

            i32 inhg_x100 = (s->p_x100 * 2953) / 100000;
            fmt_fix(b, inhg_x100, 100u, 2, ""); set_txt(s->l_inhg, s->t_inhg, b);

            i32 psi_x100 = (s->p_x100 * 1450) / 100000;
            fmt_fix(b, psi_x100, 100u, 2, ""); set_txt(s->l_psi, s->t_psi, b);

            p = put(b, "Mn "); fmt_fix(p, s->p_min / 10, 10u, 1, ""); set_txt(s->l_min, s->t_min, b);
            p = put(b, "Mx "); fmt_fix(p, s->p_max / 10, 10u, 1, ""); set_txt(s->l_max, s->t_max, b);

            i32 dp = hist_delta(s);
            p = put(b, "dP: "); fmt_sfix(p, dp, 100u, 2, " hPa");
            set_txt(s->l_dp, s->t_dp, b);
            set_text_color(s->l_dp, (dp >= 8) ? C_GREEN : (dp <= -8) ? C_ORANGE : C_CYAN);
        }

        p = put(b, "QNH ");
        putn(p, (u32)(s->qnh_x100 / 100), 1);
        set_txt(s->l_p2_qnh, s->t_qnh, b);
        return;
    }

    /* Page 3: Phone Weather Cache + Barometer */
    set_txt(s->l_w_city, s->t_w_city, s->w_city);
    if (s->w_ok) {
        put_temp(b, s->w_temp, s->w_scale);
        set_txt(s->l_w_temp, s->t_w_temp, b);

        p = put(b, "Max ");
        p = put_temp(p, s->w_hi, s->w_scale);
        p = put(p, " / Min ");
        put_temp(p, s->w_lo, s->w_scale);
        set_txt(s->l_w_hilo, s->t_w_hilo, b);

        p = put(b, "Icone #");
        p = putn(p, s->w_icon, 1);
        put(p, s->w_day ? " (Dia)" : " (Noite)");
        set_txt(s->l_w_icon, s->t_w_icon, b);
        set_txt(s->l_w_stat, s->t_w_stat, "Cache celular OK");
        set_text_color(s->l_w_stat, C_GREEN);
        if (s->d_w_stat) set_bg_color(s->d_w_stat, C_GREEN);
    } else {
        set_txt(s->l_w_temp, s->t_w_temp, "-- C");
        set_txt(s->l_w_hilo, s->t_w_hilo, "Sincronize clima");
        p = put(b, "Cidades: ");
        putn(p, s->w_total, 1);
        set_txt(s->l_w_icon, s->t_w_icon, b);
        set_txt(s->l_w_stat, s->t_w_stat, "Sem cache");
        set_text_color(s->l_w_stat, C_ORANGE);
        if (s->d_w_stat) set_bg_color(s->d_w_stat, C_ORANGE);
    }

    if (s->has_data) {
        fmt_fix(b, s->p_x100 / 10, 10u, 1, " hPa");
        set_txt(s->l_w_baro, s->t_w_baro, b);
        i32 dp = hist_delta(s);
        p = put(b, "dP: "); fmt_sfix(p, dp, 100u, 2, " hPa");
        set_txt(s->l_w_dp, s->t_w_dp, b);
    }
    const char *wx = "Estavel"; u16 wc = C_CYAN;
    weather_short(s, &wx, &wc);
    set_txt(s->l_w_trend, s->t_w_trend, wx);
    set_text_color(s->l_w_trend, wc);
}

static void baro_do_read(BaroState *s) {
    if (!s->enabled) return;
    fill8(s->raw, 0, sizeof(s->raw));
    u32 now = lv_tick_get();
    u32 dt_ms = now - s->last_read_t;
    i32 rc = SENSOR_CTRL(3, 1, 0, s->raw);
    s->last_read_t = now;
    if (rc != 0) return;

    i32 val = f32_abs_scaled(s->raw[0], 100u);
    if (val < 30000 || val > 120000) return;

    if (s->has_data && dt_ms >= 200u) {
        i32 dm_step = ((s->p_prev - val) * 84) / 100;
        s->vs_dm_s10 = (dm_step * 1000) / (i32)dt_ms;
    }
    s->p_prev = val;
    s->p_x100 = val;

    s->hist[s->hist_head] = val;
    s->hist_head = (u8)((s->hist_head + 1) % HIST_N);
    if (s->hist_count < HIST_N) s->hist_count++;

    if (!s->has_data) {
        s->has_data = 1;
        s->p_alert_ref = val;
        if (s->p_min == 0 || val < s->p_min) s->p_min = val;
        if (s->p_max == 0 || val > s->p_max) s->p_max = val;
        if (!s->has_ref) { s->p_ref = val; s->has_ref = 1; }
    } else {
        if (val < s->p_min) s->p_min = val;
        if (val > s->p_max) s->p_max = val;
    }

    i32 rel_dm = ((s->p_ref - val) * 84) / 100;
    if (rel_dm > s->rel_hi_dm) s->rel_hi_dm = rel_dm;
    if (rel_dm < s->rel_lo_dm) s->rel_lo_dm = rel_dm;

    if (s->alert_on) {
        i32 diff = val - s->p_alert_ref;
        if (diff < 0) diff = -diff;
        if (diff >= ALERT_STEP) {
            s->p_alert_ref = val;
            motor_once(4, 1);
        }
    }

    baro_render(s);
}

static void on_zero_cb(lv_event_t *e) {
    if (lv_event_get_code(e) != EV_CLICKED) return;
    BaroState *s = (BaroState *)lv_event_get_user_data(e);
    if (!s->has_data) return;
    s->p_ref = s->p_x100;
    s->p_alert_ref = s->p_x100;
    s->has_ref = 1;
    s->p_min = s->p_x100;
    s->p_max = s->p_x100;
    s->rel_hi_dm = 0;
    s->rel_lo_dm = 0;
    s->vs_dm_s10 = 0;
    s->hist[0] = s->p_x100;
    s->hist_count = 1;
    s->hist_head = 1;
    motor_once(4, 1);
    baro_render(s);
}

static void on_save_cb(lv_event_t *e) {
    if (lv_event_get_code(e) != EV_CLICKED) return;
    BaroState *s = (BaroState *)lv_event_get_user_data(e);
    save_state(s);
    motor_once(4, 1);
}

static void on_read_cb(lv_event_t *e) {
    if (lv_event_get_code(e) != EV_CLICKED) return;
    BaroState *s = (BaroState *)lv_event_get_user_data(e);
    motor_once(1, 1);
    baro_do_read(s);
}

static void on_alert_cb(lv_event_t *e) {
    if (lv_event_get_code(e) != EV_CLICKED) return;
    BaroState *s = (BaroState *)lv_event_get_user_data(e);
    s->alert_on = s->alert_on ? 0 : 1;
    s->p_alert_ref = s->p_x100;
    motor_once(1, 1);
    baro_render(s);
}

static void on_qnh_dn_cb(lv_event_t *e) {
    if (lv_event_get_code(e) != EV_CLICKED) return;
    BaroState *s = (BaroState *)lv_event_get_user_data(e);
    if (s->qnh_x100 > 95000) s->qnh_x100 -= 100;
    motor_once(1, 1);
    save_state(s);
    baro_render(s);
}

static void on_qnh_up_cb(lv_event_t *e) {
    if (lv_event_get_code(e) != EV_CLICKED) return;
    BaroState *s = (BaroState *)lv_event_get_user_data(e);
    if (s->qnh_x100 < 106000) s->qnh_x100 += 100;
    motor_once(1, 1);
    save_state(s);
    baro_render(s);
}

static void on_weather_refresh_cb(lv_event_t *e) {
    if (lv_event_get_code(e) != EV_CLICKED) return;
    BaroState *s = (BaroState *)lv_event_get_user_data(e);
    motor_once(1, 1);
    read_weather(s);
    baro_render(s);
}

static void on_page_cb(lv_event_t *e) {
    if (lv_event_get_code(e) != EV_CLICKED) return;
    BaroState *s = (BaroState *)lv_event_get_user_data(e);
    s->page = (u8)((s->page + 1) % 4);
    s->need_rebuild = 1;
    motor_once(1, 1);
}

static void build_ui(BaroState *s) {
    lv_obj_clean(s->root);
    fill8(s->bars, 0, sizeof(s->bars));
    s->d_alert = s->d_w_stat = 0;
    s->t_hpa[0] = s->t_alt[0] = s->t_qnh[0] = s->t_wx[0] = 0;
    s->t_rel[0] = s->t_flr[0] = s->t_spd[0] = s->t_hi[0] = 0;
    s->t_lo[0] = s->t_p1_alt[0] = s->t_alert[0] = 0;
    s->t_mmhg[0] = s->t_atm[0] = s->t_inhg[0] = s->t_psi[0] = 0;
    s->t_min[0] = s->t_max[0] = s->t_dp[0] = 0;
    s->t_w_city[0] = s->t_w_temp[0] = s->t_w_hilo[0] = 0;
    s->t_w_icon[0] = s->t_w_baro[0] = s->t_w_trend[0] = s->t_w_dp[0] = s->t_w_stat[0] = 0;

    if (s->page == 0) {
        mk_header(s->root, "Barometro", C_CYAN, 0);

        /* Hero pressure card (tap to force read) */
        lv_obj_t *hero = mk_box(s->root, 6, 30, 244, 116, 20, C_CARD);
        lv_obj_add_event_cb(hero, on_read_cb, 0, s);
        mk_decor(hero, 62, 0, 120, 4, 2, C_CYAN);
        s->l_hpa = mk_text(hero, 0, 16, 244, FT_GAMES, C_WHITE, ALIGN_CENTER, "Lendo...");
        s->l_alt = mk_text(hero, 0, 58, 244, FT_BTN,   C_GREEN, ALIGN_CENTER, "Aguarde 1s");
        s->l_qnh = mk_text(hero, 0, 88, 244, FT_SMALL, C_MUTED, ALIGN_CENTER, "QNH 1013.2 hPa");

        /* Sparkline card with header status */
        lv_obj_t *spk = mk_decor(s->root, 6, 154, 244, 96, 18, C_PANEL);
        mk_text(spk, 12, 6, 108, FT_SMALL, C_MUTED, ALIGN_LEFT, "Historico");
        s->l_wx = mk_text(spk, 122, 6, 110, FT_SMALL, C_CYAN, ALIGN_CENTER, "Estavel");
        mk_decor(spk, 12, BAR_BASE + 1, 220, 2, 1, C_DIV);
        for (int i = 0; i < HIST_N; i++) {
            s->bars[i] = mk_decor(spk, 13 + i * 11, BAR_BASE - 5, 8, 5, 2, C_BAR_BG);
        }

        /* Dual-column Rel & Floors card */
        lv_obj_t *det = mk_decor(s->root, 6, 258, 244, 74, 18, C_PANEL);
        mk_decor(det, 121, 14, 2, 46, 1, C_DIV);
        mk_text(det, 0, 10, 120, FT_SMALL, C_MUTED, ALIGN_CENTER, "Relativo");
        s->l_rel = mk_text(det, 0, 36, 120, FT_BTN, C_GOLD, ALIGN_CENTER, "+0.0 m");
        mk_text(det, 124, 10, 120, FT_SMALL, C_MUTED, ALIGN_CENTER, "Andares");
        s->l_flr = mk_text(det, 124, 36, 120, FT_BTN, C_CYAN, ALIGN_CENTER, "+0 and");

        mk_pill(s->root,   6, 340, 118, "Zerar", 0, on_zero_cb, s);
        mk_pill(s->root, 132, 340, 118, "Pag >", 0, on_page_cb, s);
    } else if (s->page == 1) {
        mk_header(s->root, "Altimetro", C_GOLD, 1);

        lv_obj_t *hero = mk_box(s->root, 6, 30, 244, 106, 20, C_CARD);
        lv_obj_add_event_cb(hero, on_read_cb, 0, s);
        mk_decor(hero, 62, 0, 120, 4, 2, C_GOLD);
        s->l_p1_rel = mk_text(hero, 0, 18, 244, FT_GAMES, C_GOLD, ALIGN_CENTER, "+0.0 m");
        s->l_p1_spd = mk_text(hero, 0, 64, 244, FT_SMALL, C_CYAN, ALIGN_CENTER, "+0 and  +0.0 m/s");

        /* Dual-column climb/descent records + QNH altitude footer */
        lv_obj_t *rec = mk_decor(s->root, 6, 144, 244, 106, 18, C_PANEL);
        mk_decor(rec, 121, 12, 2, 50, 1, C_DIV);
        mk_text(rec, 0, 10, 120, FT_SMALL, C_GREEN, ALIGN_CENTER, "Subida");
        s->l_hi = mk_text(rec, 0, 34, 120, FT_BTN, C_WHITE, ALIGN_CENTER, "+0.0 m");
        mk_text(rec, 124, 10, 120, FT_SMALL, C_ORANGE, ALIGN_CENTER, "Descida");
        s->l_lo = mk_text(rec, 124, 34, 120, FT_BTN, C_WHITE, ALIGN_CENTER, "+0.0 m");
        mk_decor(rec, 14, 70, 216, 1, 0, C_DIV);
        s->l_p1_alt = mk_text(rec, 0, 76, 244, FT_SMALL, C_CYAN, ALIGN_CENTER, "Alt: --- m");

        /* Interactive alert toggle card */
        lv_obj_t *al = mk_box(s->root, 6, 258, 244, 74, 18, C_CARD);
        lv_obj_add_event_cb(al, on_alert_cb, 0, s);
        s->d_alert = mk_decor(al, 18, 20, 12, 12, 6, C_DIV);
        s->l_alert = mk_text(al, 36, 12, 196, FT_BTN, C_MUTED, ALIGN_LEFT, "Alerta: OFF");
        mk_text(al, 36, 44, 196, FT_SMALL, C_MUTED, ALIGN_LEFT, "Vibrar +-0.50 hPa");

        mk_pill(s->root,   6, 340, 118, "Salvar", 0, on_save_cb, s);
        mk_pill(s->root, 132, 340, 118, "Pag >",  0, on_page_cb, s);
    } else if (s->page == 2) {
        mk_header(s->root, "Unidades", C_GREEN, 2);

        /* 2x2 unit conversion grid */
        lv_obj_t *u1 = mk_decor(s->root, 6, 30, 118, 74, 16, C_PANEL);
        mk_text(u1, 0, 10, 118, FT_SMALL, C_CYAN, ALIGN_CENTER, "mmHg");
        s->l_mmhg = mk_text(u1, 0, 36, 118, FT_BTN, C_WHITE, ALIGN_CENTER, "---.-");

        lv_obj_t *u2 = mk_decor(s->root, 132, 30, 118, 74, 16, C_PANEL);
        mk_text(u2, 0, 10, 118, FT_SMALL, C_GREEN, ALIGN_CENTER, "atm");
        s->l_atm = mk_text(u2, 0, 36, 118, FT_BTN, C_WHITE, ALIGN_CENTER, "-.---");

        lv_obj_t *u3 = mk_decor(s->root, 6, 112, 118, 74, 16, C_PANEL);
        mk_text(u3, 0, 10, 118, FT_SMALL, C_GOLD, ALIGN_CENTER, "inHg");
        s->l_inhg = mk_text(u3, 0, 36, 118, FT_BTN, C_WHITE, ALIGN_CENTER, "--.--");

        lv_obj_t *u4 = mk_decor(s->root, 132, 112, 118, 74, 16, C_PANEL);
        mk_text(u4, 0, 10, 118, FT_SMALL, C_MUTED, ALIGN_CENTER, "psi");
        s->l_psi = mk_text(u4, 0, 36, 118, FT_BTN, C_WHITE, ALIGN_CENTER, "--.--");

        /* Min/Max/dP card */
        lv_obj_t *stats = mk_decor(s->root, 6, 194, 244, 66, 16, C_CARD);
        s->l_min = mk_text(stats, 10, 8, 112, FT_SMALL, C_CYAN, ALIGN_CENTER, "Mn ---.-");
        s->l_max = mk_text(stats, 122, 8, 112, FT_SMALL, C_ORANGE, ALIGN_CENTER, "Mx ---.-");
        s->l_dp  = mk_text(stats, 0, 36, 244, FT_SMALL, C_MUTED, ALIGN_CENTER, "dP: +0.00 hPa");

        /* QNH calibration stepper */
        lv_obj_t *cal = mk_decor(s->root, 6, 268, 244, 64, 16, C_PANEL);
        lv_obj_t *b_dn = mk_box(cal, 6, 8, 56, 48, 14, C_BTN);
        mk_text(b_dn, 0, 10, 56, FT_BTN, C_WHITE, ALIGN_CENTER, "-");
        lv_obj_add_event_cb(b_dn, on_qnh_dn_cb, 0, s);

        s->l_p2_qnh = mk_text(cal, 64, 18, 116, FT_SMALL, C_GOLD, ALIGN_CENTER, "QNH 1013");

        lv_obj_t *b_up = mk_box(cal, 182, 8, 56, 48, 14, C_BTN);
        mk_text(b_up, 0, 10, 56, FT_BTN, C_WHITE, ALIGN_CENTER, "+");
        lv_obj_add_event_cb(b_up, on_qnh_up_cb, 0, s);

        mk_pill(s->root,   6, 340, 118, "Zerar", 0, on_zero_cb, s);
        mk_pill(s->root, 132, 340, 118, "Pag >", 0, on_page_cb, s);
    } else {
        mk_header(s->root, "Clima", C_GOLD, 3);

        lv_obj_t *hero = mk_box(s->root, 6, 30, 244, 122, 20, C_CARD);
        lv_obj_add_event_cb(hero, on_weather_refresh_cb, 0, s);
        mk_decor(hero, 62, 0, 120, 4, 2, C_GOLD);
        s->l_w_city = mk_text(hero, 6, 12, 232, FT_SMALL, C_CYAN,  ALIGN_CENTER, "Carregando...");
        s->l_w_temp = mk_text(hero, 0, 40, 244, FT_GAMES, C_GOLD,  ALIGN_CENTER, "-- C");
        s->l_w_hilo = mk_text(hero, 0, 86, 244, FT_SMALL, C_WHITE, ALIGN_CENTER, "Max -- / Min --");

        lv_obj_t *mix = mk_decor(s->root, 6, 160, 244, 106, 18, C_PANEL);
        s->l_w_icon = mk_text(mix, 0, 10, 244, FT_SMALL, C_WHITE, ALIGN_CENTER, "Icone: --");
        mk_decor(mix, 18, 40, 208, 1, 0, C_DIV);
        s->l_w_baro  = mk_text(mix, 10, 48, 118, FT_SMALL, C_CYAN, ALIGN_CENTER, "---.- hPa");
        s->l_w_trend = mk_text(mix, 128, 48, 106, FT_SMALL, C_GREEN, ALIGN_CENTER, "Estavel");
        s->l_w_dp    = mk_text(mix, 0, 76, 244, FT_SMALL, C_MUTED, ALIGN_CENTER, "dP: +0.00 hPa");

        lv_obj_t *st = mk_box(s->root, 6, 274, 244, 58, 16, C_CARD);
        lv_obj_add_event_cb(st, on_weather_refresh_cb, 0, s);
        s->d_w_stat = mk_decor(st, 16, 23, 12, 12, 6, C_DIV);
        s->l_w_stat = mk_text(st, 34, 16, 198, FT_SMALL, C_MUTED, ALIGN_LEFT, "Toque p/ atualizar");

        mk_pill(s->root,   6, 340, 118, "Zerar",  0, on_zero_cb, s);
        mk_pill(s->root, 132, 340, 118, "Inicio", 0, on_page_cb, s);
    }

    baro_render(s);
}

static void baro_tick(lv_timer_t *t) {
    BaroState *s = (BaroState *)timer_user_data(t);
    if (s->need_rebuild) {
        s->need_rebuild = 0;
        build_ui(s);
        return;
    }
    u32 now = lv_tick_get();
    if (now - s->last_w_t >= 60000u) {
        read_weather(s);
    }
    u32 wait = s->has_data ? 1500u : 800u;
    if (s->enabled && now - s->last_read_t >= wait) {
        baro_do_read(s);
    }
}

static void *baro_create(lv_obj_t *root) {
    BaroState *s = (BaroState *)app_malloc(sizeof(BaroState));
    if (!s) return 0;
    fill8(s, 0, sizeof(BaroState));
    s->root = root;
    load_state(s);
    read_weather(s);

    s->enabled = (SENSOR_CTRL(3, 2, 0, 0) == 0) ? 1 : 0;
    s->last_read_t = lv_tick_get();
    build_ui(s);

    s->timer = lv_timer_create(baro_tick, 250, s);
    return s;
}

static int baro_back(void *st) {
    BaroState *s = (BaroState *)st;
    if (s->page != 0) {
        s->page = 0;
        s->need_rebuild = 1;
        return 1;
    }
    return 0;
}

static void baro_destroy(void *st) {
    BaroState *s = (BaroState *)st;
    if (s->timer) { lv_timer_del(s->timer); s->timer = 0; }
    if (s->enabled) { (void)SENSOR_CTRL(3, 3, 0, 0); s->enabled = 0; }
    app_free(s);
}

APP_EXPORT(baro_probe, "Barometro", 0, baro_create, baro_back, baro_destroy)
