/* SPDX-License-Identifier: Apache-2.0 */
/* baro_probe.c v9: Barometro — Native Samsung One UI Vertical Scroll Layout (.f3x)
 * for Samsung Galaxy Fit3 (SM-R390, R390XXU0AZA3, fit3-toolkit).
 *
 * Verified LIVE on real hardware:
 *   sensor_ctrl(3, 2, 0, 0)     @ 0x2c0f06dc -> enable barometer
 *   sensor_ctrl(3, 1, 0, raw)   @ 0x2c0f06dc -> raw[0] float = -(pressure hPa)
 *   sensor_ctrl(3, 3, 0, 0)     @ 0x2c0f06dc -> disable barometer
 *
 * Disassembled from R390XXU0AZA3 (main_aza3.bin):
 *   weather_get_info(buf, max, idx, &total) @ 0x2c1098dc (580-byte WeatherInfo)
 *   lv_obj_set_scroll_dir(obj, dir)         @ 0x2c27b610 (0x0c = vertical only)
 */
#ifdef BARO_HOST_TEST
#include "baro_host_stub.h"
#else
#include "ui.h"
#define SENSOR_CTRL(id, cmd, arg, out)      F(0x2c0f06dc, i32, (u32, u32, u32, void *))(id, cmd, arg, out)
#define WEATHER_GET(buf, max_n, idx, total) F(0x2c1098dc, u32, (void *, u32, u32, u8 *))(buf, max_n, idx, total)
#define lv_obj_set_scroll_dir(o, d)         F(0x2c27b610, void, (lv_obj_t *, u32))(o, d)
#define ALIGN_RIGHT 3
#endif

typedef signed short i16;

#define DIR_VER          0x0cu
#define WEATHER_SZ       580u
#define WEATHER_CITY_OFF 29u
#define WEATHER_CITY_MAX 192 /* bytes +29 .. +220 (before w_icon at +221) */

#define SAVE_PATH     "/user/baro.dat"
#define SAVE_MAGIC_V4 0x42415234u /* "BAR4" (legacy 24-byte layout) */
#define SAVE_MAGIC    0x42415235u /* "BAR5" (extended 32-byte layout) */

#define QNH_STD  101325
#define QNH_MIN  95000
#define QNH_MAX  106000
#define P_MIN_OK 30000
#define P_MAX_OK 120000

/* Native Samsung Fit3 One UI surface & semantic status tokens (RGB565) */
#define C_SUB  0x3186 /* stock ui_card_alt secondary surface / empty bar */
#define C_OK   0x4671 /* subtle One UI green status dot */
#define C_AMB  0xfc68 /* subtle One UI amber status dot */

/* Stock Fit3 One UI card geometry (docs/details.md section 6, symbols.csv ui_card) */
#define CARD_X   1
#define CARD_W   254
#define CARD_R   26
#define CARD_PAD 17
#define CARD_GAP 10

#define HIST_N      20
#define WX_HIST_N   16
#define BAR_MAXH    46
#define BAR_BASE    100
#define ALERT_STEP  50      /* 0.50 hPa (~4.2 m at sea level) */
#define SPARK_MS    3000u   /* 3.0 s/bar -> 60 s live sparkline */
#define WX_STEP_MS  120000u /* 2.0 min/sample -> up to 30 min meteorological trend */
#define SAVE_WAIT   3000u   /* 3.0 s NAND flash write debounce */
#define ARM_WAIT    2500u   /* 2.5 s two-tap reset confirmation window */
#define WX_POLL_MS  60000u  /* 60 s phone weather cache refresh */

typedef struct {
    u32 magic;
    i32 p_ref;
    i32 qnh_x100;
    i32 p_min;
    i32 p_max;
    u8 alert_on;
    u8 pad[3];
} BaroSaveV4;

typedef struct {
    u32 magic;
    i32 p_ref;
    i32 qnh_x100;
    i32 p_min;
    i32 p_max;
    i32 rel_hi_dm;
    i32 rel_lo_dm;
    u8 alert_on;
    u8 w_idx;
    u8 pad[2];
} BaroSave;

typedef struct {
    u8 enabled;
    u8 has_data;
    u8 has_ref;
    u8 alert_on;
    u8 dirty;         /* user setting changed -> debounced 3 s save */
    u8 rec_dirty;     /* passive min/max/climb record changed -> save on destroy */
    u8 zero_armed;    /* 2-tap confirmation state for "Zerar" */
    u8 hist_count;
    u8 hist_head;
    u8 wx_count;
    u8 wx_head;

    /* Phone weather cache (read via 0x2c1098dc) */
    u8 w_ok;
    u8 w_total;
    u8 w_idx;
    u8 w_scale;       /* 0 = C, 1 = F */
    u8 w_icon;
    u8 w_day;
    i16 w_temp, w_hi, w_lo;
    char w_city[24];
    u32 last_w_t;
    u8 w_buf[WEATHER_SZ] __attribute__((aligned(4)));

    i32 hist[HIST_N];       /* live sparkline ring (hPa * 100, 3 s cadence) */
    i32 wx_hist[WX_HIST_N]; /* meteorological trend ring (hPa * 100, 2 min cadence) */
    i32 p_x100;             /* EMA-filtered pressure (hPa * 100) */
    i32 p_prev;             /* previous pressure anchor for vertical speed */
    i32 p_alert_ref;        /* anchor for vibration alert */
    i32 p_min;
    i32 p_max;
    i32 p_ref;              /* relative 0.0 m reference */
    i32 qnh_x100;           /* sea-level pressure calibration (default 101325) */
    i32 rel_hi_dm;          /* peak climb (0.1 m) */
    i32 rel_lo_dm;          /* peak descent (0.1 m) */
    i32 vs_dm_s10;          /* vertical speed in 0.1 m/s */

    u32 raw[16];
    u32 last_poll_t;
    u32 last_valid_t;
    u32 last_spark_t;
    u32 last_wx_hist_t;
    u32 dirty_t;
    u32 zero_t;

    lv_obj_t *root;
    lv_obj_t *list;
    lv_timer_t *timer;

    /* Hero & Sparkline */
    lv_obj_t *l_hpa, *d_wx, *l_wx, *l_alt;
    lv_obj_t *l_spk_dp;
    lv_obj_t *bars[HIST_N];

    /* Altimeter card */
    lv_obj_t *l_rel, *l_flr, *l_spd, *l_hi, *l_lo;

    /* Samsung Weather card */
    lv_obj_t *l_w_city, *l_w_idx, *l_w_temp, *l_w_hilo, *l_w_icon, *l_w_dp;

    /* Units & Min/Max card */
    lv_obj_t *l_mmhg, *l_atm, *l_inhg, *l_psi, *l_min, *l_max;

    /* One UI Settings card (capsule switch + circular QNH stepper) & Footer pill */
    lv_obj_t *sw_track, *sw_knob;
    lv_obj_t *b_qnh_dn, *b_qnh_up, *l_qnh_val;
    lv_obj_t *b_zero, *l_zero;

    /* Label caches (TXT_MAX bytes each) */
    char t_hpa[TXT_MAX], t_wx[TXT_MAX], t_alt[TXT_MAX], t_spk_dp[TXT_MAX];
    char t_rel[TXT_MAX], t_flr[TXT_MAX], t_spd[TXT_MAX], t_hi[TXT_MAX], t_lo[TXT_MAX];
    char t_w_city[TXT_MAX], t_w_idx[TXT_MAX], t_w_temp[TXT_MAX];
    char t_w_hilo[TXT_MAX], t_w_icon[TXT_MAX], t_w_dp[TXT_MAX];
    char t_mmhg[TXT_MAX], t_atm[TXT_MAX], t_inhg[TXT_MAX], t_psi[TXT_MAX], t_min[TXT_MAX], t_max[TXT_MAX];
    char t_qnh_val[TXT_MAX], t_zero[TXT_MAX];
} BaroState;

/* Samsung OneUI Weather (com.sec.android.daemonapp) condition codes 0..23 */
static const char *const WX_COND_DAY[24] = {
    "Ensolarado",     /*  0 SUNNY */
    "Sol c/ nuvens",  /*  1 PARTLY_SUNNY */
    "Nublado",        /*  2 CLOUDY */
    "Nevoeiro",       /*  3 FOG */
    "Chuva",          /*  4 RAIN */
    "Pancadas",       /*  5 SHOWER */
    "Nubl. c/ chuva", /*  6 MOSTLY_CLOUDY_W_SHOWER */
    "Sol c/ chuva",   /*  7 PARTLY_SUNNY_W_SHOWER */
    "Trovoadas",      /*  8 THUNDER */
    "Sol c/ trov.",   /*  9 PARTLY_SUNNY_W_THUNDER */
    "Neve fraca",     /* 10 FLURRIES */
    "Nubl. c/ neve",  /* 11 MOSTLY_CLOUDY_W_FLURRIES */
    "Parc. c/ neve",  /* 12 PARTLY_SUNNY_W_FLURRIES */
    "Neve",           /* 13 SNOW */
    "Nubl. c/ neve",  /* 14 MOSTLY_CLOUDY_W_SNOW */
    "Chuva e neve",   /* 15 RAIN_AND_SNOW */
    "Granizo/Gelo",   /* 16 ICE */
    "Muito quente",   /* 17 HOT */
    "Muito frio",     /* 18 COLD */
    "Ventania",       /* 19 WINDY */
    "Tempestade",     /* 20 RAIN_W_THUNDER */
    "Chuva forte",    /* 21 HEAVY_RAIN */
    "Poeira/Nevoa",   /* 22 DUST */
    "Ciclone"         /* 23 HURRICANE */
};

/* Symmetric integer division with half-divisor rounding (den > 0). */
static i32 div_round(i32 num, i32 den) {
    if (den <= 0) return 0;
    if (num >= 0) return (num + den / 2) / den;
    return (num - den / 2) / den;
}

/* Pure 32-bit IEEE-754 float -> round(|val| * 100), zero libgcc/u64 calls.
 * Valid for |val| in [1.0, 32767.0] (exp in [0, 14]); mant * 100 <= 1,677,721,500 < 2^31. */
static i32 f32_abs_x100(u32 bits) {
    u32 raw_exp = (bits >> 23) & 0xffu;
    if (raw_exp == 0 || raw_exp == 0xffu) return 0;
    i32 exp = (i32)raw_exp - 127;
    if (exp < 0 || exp > 14) return 0;
    u32 mant = ((bits & 0x7fffffu) | 0x800000u) * 100u;
    u32 rshift = (u32)(23 - exp);
    return (i32)((mant + (1u << (rshift - 1u))) >> rshift);
}

/* International Standard Atmosphere (ISA) barometric altitude in 0.1 m (decimeters):
 *   h = 44330 * (1 - (P / P0)^0.1902632)
 * Evaluated via rational Padé expansion in u = (P0 - P) / (P0 + P) (Q14 fixed-point),
 * pure 32-bit signed arithmetic (< 0.5 m error up to 3,000 m, < 5 m at 5,000 m). */
static i32 isa_alt_dm(i32 p_x100, i32 p0_x100) {
    if (p_x100 <= 0 || p0_x100 <= 0) return 0;
    i32 dp = p0_x100 - p_x100;
    i32 sp = p0_x100 + p_x100;
    i32 us = div_round(dp * 16384, sp);
    i32 u2 = (us * us + 8192) >> 14;
    i32 u3 = (u2 * us + 8192) >> 14;
    i32 den = 16384 + ((3117 * us - 5264 * u2 - 1002 * u3) >> 14);
    if (den <= 0) return 0;
    return div_round(168687 * us, den);
}

static char *fmt_fix(char *b, i32 v, u32 div, int frac, const char *suf) {
    u32 uv;
    if (v < 0) {
        *b++ = '-';
        uv = 0u - (u32)v;
    } else {
        uv = (u32)v;
    }
    b = putn(b, uv / div, 1);
    *b++ = '.';
    b = putn(b, uv % div, frac);
    return put(b, suf);
}

static char *fmt_sfix(char *b, i32 v, u32 div, int frac, const char *suf) {
    if (v >= 0) *b++ = '+';
    return fmt_fix(b, v, div, frac, suf);
}

static int temp_valid(i16 t, u8 scale) {
    return scale ? (t >= -130 && t <= 160) : (t >= -90 && t <= 70);
}

static char *put_temp(char *b, i16 t, u8 scale) {
    if (!temp_valid(t, scale)) {
        return put(b, scale ? "-- F" : "-- C");
    }
    if (t < 0) {
        *b++ = '-';
        b = putn(b, (u32)(-(i32)t), 1);
    } else {
        b = putn(b, (u32)t, 1);
    }
    return put(b, scale ? " F" : " C");
}

static char *fmt_weather_cond(char *b, u8 icon, u8 is_day) {
    if (icon < 24u) {
        const char *name = WX_COND_DAY[icon];
        if (!is_day) {
            if (icon == 0u) name = "Ceu limpo";
            else if (icon == 1u) name = "Parc. nublado";
            else if (icon == 7u) name = "Chuva isolada";
            else if (icon == 9u) name = "Trov. isolada";
        }
        b = put(b, name);
    } else {
        b = put(b, "Clima #");
        b = putn(b, icon, 1);
    }
    return put(b, is_day ? " (Dia)" : " (Noite)");
}

/* Non-interactive visual box (allows touch drags to hit parent scroll container directly) */
static lv_obj_t *mk_decor(lv_obj_t *p, i32 x, i32 y, i32 w, i32 h, i32 r, u16 c) {
    lv_obj_t *o = mk_box(p, x, y, w, h, r, c);
    lv_obj_clear_flag(o, FL_CLICKABLE);
    return o;
}

/* Stock One UI card: 254 px wide, radius 26, color 0x2124 */
static lv_obj_t *mk_card(lv_obj_t *p, i32 y, i32 h) {
    return mk_decor(p, CARD_X, y, CARD_W, h, CARD_R, C_CARD);
}

/* Stock One UI 1 px horizontal divider inside a 254 px card (17 px side inset) */
static void mk_div(lv_obj_t *card, i32 y) {
    mk_decor(card, CARD_PAD, y, CARD_W - 2 * CARD_PAD, 1, 0, C_LINE);
}

/* Stock One UI key-value row (left muted label, right white value) */
static lv_obj_t *mk_kv_row(lv_obj_t *card, i32 y, const char *label, const char *init_val) {
    mk_text(card, CARD_PAD, y, 96, FT_SMALL, C_MUTED, ALIGN_LEFT, label);
    return mk_text(card, 113, y, CARD_W - CARD_PAD - 113, FT_SMALL, C_WHITE, ALIGN_RIGHT, init_val);
}

/* Stock One UI 42 px circular stepper button (same proportions as mars.c) */
static lv_obj_t *mk_round_btn(lv_obj_t *parent, i32 x, i32 y, const char *sign, void (*cb)(lv_event_t *), BaroState *s) {
    lv_obj_t *b = mk_box(parent, x, y, 42, 42, 21, C_BTN);
    mk_text(b, 0, 8, 42, FT_BTN, C_WHITE, ALIGN_CENTER, sign);
    lv_obj_add_event_cb(b, cb, 0, s);
    return b;
}

static void save_state(BaroState *s) {
    BaroSave sv;
    fill8(&sv, 0, sizeof(sv));
    sv.magic = SAVE_MAGIC;
    sv.p_ref = s->p_ref;
    sv.qnh_x100 = s->qnh_x100;
    sv.p_min = s->p_min;
    sv.p_max = s->p_max;
    sv.rel_hi_dm = s->rel_hi_dm;
    sv.rel_lo_dm = s->rel_lo_dm;
    sv.alert_on = s->alert_on;
    sv.w_idx = s->w_idx;
    blob_save(SAVE_PATH, &sv, sizeof(sv));
    s->dirty = 0;
    s->rec_dirty = 0;
}

static void flush_state(BaroState *s) {
    if (s->dirty || s->rec_dirty) {
        save_state(s);
    }
}

static void mark_dirty(BaroState *s) {
    s->dirty = 1;
    s->dirty_t = lv_tick_get();
}

static void apply_common_save(BaroState *s, i32 p_ref, i32 qnh_x100, i32 p_min, i32 p_max, u8 alert_on) {
    if (qnh_x100 >= QNH_MIN && qnh_x100 <= QNH_MAX) {
        s->qnh_x100 = qnh_x100;
    }
    if (p_ref >= P_MIN_OK && p_ref <= P_MAX_OK) {
        s->p_ref = p_ref;
        s->has_ref = 1;
    }
    if (p_min >= P_MIN_OK && p_min <= P_MAX_OK &&
        p_max >= P_MIN_OK && p_max <= P_MAX_OK && p_min <= p_max) {
        s->p_min = p_min;
        s->p_max = p_max;
    }
    s->alert_on = alert_on ? 1 : 0;
}

static void load_state(BaroState *s) {
    BaroSave sv;
    s->qnh_x100 = QNH_STD;
    s->alert_on = 0;
    if (blob_load(SAVE_PATH, &sv, sizeof(sv)) && sv.magic == SAVE_MAGIC) {
        apply_common_save(s, sv.p_ref, sv.qnh_x100, sv.p_min, sv.p_max, sv.alert_on);
        if (sv.rel_hi_dm >= 0 && sv.rel_hi_dm <= 100000) s->rel_hi_dm = sv.rel_hi_dm;
        if (sv.rel_lo_dm <= 0 && sv.rel_lo_dm >= -100000) s->rel_lo_dm = sv.rel_lo_dm;
        s->w_idx = sv.w_idx;
        return;
    }
    BaroSaveV4 sv4;
    if (blob_load(SAVE_PATH, &sv4, sizeof(sv4)) && sv4.magic == SAVE_MAGIC_V4) {
        apply_common_save(s, sv4.p_ref, sv4.qnh_x100, sv4.p_min, sv4.p_max, sv4.alert_on);
    }
}

/* Sanitizes UTF-8 city name to printable ASCII (0x20..0x7a) for watch-face Roboto fonts.
 * Strictly bounded to src[0 .. maxsrc - 1] to prevent reading past WeatherInfo.city. */
static void copy_city_ascii(char *dst, const u8 *src, int maxlen, int maxsrc) {
    int i = 0, o = 0;
    if (maxlen <= 0) return;
    while (i < maxsrc && src[i] && o < maxlen - 1) {
        u8 c = src[i++];
        if (c >= 32 && c <= 0x7au) {
            dst[o++] = (char)c;
        } else if (c == 0xc3 && i < maxsrc && src[i]) {
            u8 n = src[i++];
            if (n >= 0x80 && n <= 0x86) dst[o++] = 'A';
            else if (n == 0x87) dst[o++] = 'C';
            else if (n >= 0x88 && n <= 0x8b) dst[o++] = 'E';
            else if (n >= 0x8c && n <= 0x8f) dst[o++] = 'I';
            else if (n == 0x90) dst[o++] = 'D';
            else if (n == 0x91) dst[o++] = 'N';
            else if ((n >= 0x92 && n <= 0x96) || n == 0x98) dst[o++] = 'O';
            else if (n >= 0x99 && n <= 0x9c) dst[o++] = 'U';
            else if (n == 0x9d) dst[o++] = 'Y';
            else if (n == 0x9f) dst[o++] = 's';
            else if (n >= 0xa0 && n <= 0xa6) dst[o++] = 'a';
            else if (n == 0xa7) dst[o++] = 'c';
            else if (n >= 0xa8 && n <= 0xab) dst[o++] = 'e';
            else if (n >= 0xac && n <= 0xaf) dst[o++] = 'i';
            else if (n == 0xb1) dst[o++] = 'n';
            else if ((n >= 0xb2 && n <= 0xb6) || n == 0xb8) dst[o++] = 'o';
            else if (n >= 0xb9 && n <= 0xbc) dst[o++] = 'u';
            else if (n == 0xbd || n == 0xbf) dst[o++] = 'y';
        } else if (c == 0xc4 && i < maxsrc && src[i]) {
            u8 n = src[i++];
            if (n <= 0x85) dst[o++] = (n & 1) ? 'a' : 'A';
            else if (n >= 0x86 && n <= 0x8d) dst[o++] = (n & 1) ? 'c' : 'C';
            else if (n >= 0x92 && n <= 0x9b) dst[o++] = (n & 1) ? 'e' : 'E';
            else if (n >= 0xa8 && n <= 0xb1) dst[o++] = (n & 1) ? 'i' : 'I';
        } else if (c == 0xc5 && i < maxsrc && src[i]) {
            u8 n = src[i++];
            if (n == 0x81) dst[o++] = 'L';
            else if (n == 0x82) dst[o++] = 'l';
            else if (n == 0x83 || n == 0x87) dst[o++] = 'N';
            else if (n == 0x84 || n == 0x88) dst[o++] = 'n';
            else if (n >= 0x9a && n <= 0xa1) dst[o++] = (n & 1) ? 's' : 'S';
            else if (n >= 0xb9 && n <= 0xbe) dst[o++] = (n & 1) ? 'Z' : 'z';
        } else if (c == 0xe2 && i + 1 < maxsrc && src[i] == 0x80) {
            u8 n = src[i + 1];
            i += 2;
            if (n == 0x98 || n == 0x99) dst[o++] = '\'';
            else if (n == 0x93 || n == 0x94) dst[o++] = '-';
        }
    }
    dst[o] = 0;
    if (o == 0 && maxlen >= 11) {
        put(dst, "Sem cidade");
    }
}

static void read_weather(BaroState *s) {
    u8 total = 0;
    fill8(s->w_buf, 0, sizeof(s->w_buf));
    u32 n = WEATHER_GET(s->w_buf, 1u, (u32)s->w_idx, &total);
    if (total > 0 && s->w_idx >= total) {
        s->w_idx = 0;
        fill8(s->w_buf, 0, sizeof(s->w_buf));
        n = WEATHER_GET(s->w_buf, 1u, 0u, &total);
    }
    s->w_total = total;
    s->last_w_t = lv_tick_get();
    if (n > 0) {
        s->w_ok = 1;
        s->w_scale = s->w_buf[20] ? 1 : 0;
        s->w_icon = s->w_buf[221];
        s->w_temp = (i16)((u16)s->w_buf[228] | ((u16)s->w_buf[229] << 8));
        s->w_hi   = (i16)((u16)s->w_buf[230] | ((u16)s->w_buf[231] << 8));
        s->w_lo   = (i16)((u16)s->w_buf[232] | ((u16)s->w_buf[233] << 8));
        s->w_day  = s->w_buf[264] ? 1 : 0;
        copy_city_ascii(s->w_city, s->w_buf + WEATHER_CITY_OFF, sizeof(s->w_city), WEATHER_CITY_MAX);
    } else {
        s->w_ok = 0;
        put(s->w_city, "Clima do celular");
    }
}

static i32 hist_delta(const BaroState *s) {
    if (s->hist_count < 2) return 0;
    u8 oldest = (s->hist_count < HIST_N) ? 0 : s->hist_head;
    return s->p_x100 - s->hist[oldest];
}

static i32 wx_delta(const BaroState *s) {
    if (s->wx_count < 2) return 0;
    u8 oldest = (s->wx_count < WX_HIST_N) ? 0 : s->wx_head;
    return s->p_x100 - s->wx_hist[oldest];
}

static void weather_short(const BaroState *s, const char **txt, u16 *dot_col) {
    if (!s->enabled)  { *txt = "Erro";     *dot_col = C_WARN;  return; }
    if (!s->has_data) { *txt = "Lendo..."; *dot_col = C_MUTED; return; }
    i32 dp = wx_delta(s);
    if (dp <= -50) { *txt = "Chuva!";   *dot_col = C_WARN; return; }
    if (dp <= -15) { *txt = "Nublando"; *dot_col = C_AMB;  return; }
    if (dp >= 50)  { *txt = "Melhora!"; *dot_col = C_OK;   return; }
    if (dp >= 15)  { *txt = "Firmando"; *dot_col = C_OK;   return; }
    if (s->p_x100 >= 102000) { *txt = "Seco/Bom"; *dot_col = C_OK; return; }
    *txt = "Estavel"; *dot_col = C_BTN;
}

static void render_sparkline(BaroState *s) {
    if (s->hist_count == 0) {
        for (int i = 0; i < HIST_N; i++) {
            if (!s->bars[i]) continue;
            lv_obj_set_size(s->bars[i], 7, 6);
            lv_obj_set_pos(s->bars[i], 20 + i * 11, BAR_BASE - 6);
            set_bg_color(s->bars[i], C_SUB);
        }
        return;
    }

    i32 mn = s->p_x100, mx = s->p_x100;
    u8 start = (s->hist_count < HIST_N) ? 0 : s->hist_head;
    for (u8 k = 0; k < s->hist_count; k++) {
        i32 v = (k == s->hist_count - 1) ? s->p_x100 : s->hist[(start + k) % HIST_N];
        if (v < mn) mn = v;
        if (v > mx) mx = v;
    }
    i32 span = mx - mn;
    if (span < 10) span = 10;

    int pad = HIST_N - s->hist_count;
    for (int i = 0; i < HIST_N; i++) {
        if (!s->bars[i]) continue;
        if (i < pad) {
            lv_obj_set_size(s->bars[i], 7, 6);
            lv_obj_set_pos(s->bars[i], 20 + i * 11, BAR_BASE - 6);
            set_bg_color(s->bars[i], C_SUB);
        } else {
            int k = i - pad;
            i32 v = (i == HIST_N - 1) ? s->p_x100 : s->hist[(start + k) % HIST_N];
            i32 h = 8 + ((v - mn) * (BAR_MAXH - 8)) / span;
            if (h < 8) h = 8;
            if (h > BAR_MAXH) h = BAR_MAXH;
            lv_obj_set_size(s->bars[i], 7, h);
            lv_obj_set_pos(s->bars[i], 20 + i * 11, BAR_BASE - h);
            set_bg_color(s->bars[i], (i == HIST_N - 1) ? C_WHITE : C_BTN);
        }
    }
}

static void render_zero_pill(BaroState *s) {
    if (!s->b_zero || !s->l_zero) return;
    set_txt(s->l_zero, s->t_zero, s->zero_armed ? "Confirmar?" : "Zerar");
    set_bg_color(s->b_zero, s->zero_armed ? C_WARN : C_BTN);
}

static void baro_render(BaroState *s) {
    char b[64], *p;
    i32 alt_dm = s->has_data ? isa_alt_dm(s->p_x100, s->qnh_x100) : 0;
    i32 ref_dm = (s->has_data && s->has_ref) ? isa_alt_dm(s->p_ref, s->qnh_x100) : alt_dm;
    i32 rel_dm = (s->has_data && s->has_ref) ? (alt_dm - ref_dm) : 0;
    i32 floors = rel_dm / 30;
    i32 alt_m  = div_round(alt_dm, 10);
    i32 qnh_i  = div_round(s->qnh_x100, 100);

    /* 1. Hero section */
    const char *wx = "Estavel";
    u16 dot_c = C_BTN;
    weather_short(s, &wx, &dot_c);
    if (s->d_wx) set_bg_color(s->d_wx, dot_c);
    p = put(b, "hPa  ");
    put(p, wx);
    set_txt(s->l_wx, s->t_wx, b);

    if (!s->enabled) {
        set_txt(s->l_hpa, s->t_hpa, "Sem sensor");
        set_txt(s->l_alt, s->t_alt, "Barometro inativo");
    } else if (!s->has_data) {
        set_txt(s->l_hpa, s->t_hpa, "---.--");
        p = put(b, "QNH ");
        p = putn(p, (u32)qnh_i, 1);
        put(p, " hPa");
        set_txt(s->l_alt, s->t_alt, b);
    } else {
        fmt_fix(b, s->p_x100, 100u, 2, "");
        set_txt(s->l_hpa, s->t_hpa, b);

        p = put(b, "Alt ");
        if (alt_m < 0) { *p++ = '-'; p = putn(p, (u32)(-alt_m), 1); }
        else p = putn(p, (u32)alt_m, 1);
        p = put(p, " m   QNH ");
        putn(p, (u32)qnh_i, 1);
        set_txt(s->l_alt, s->t_alt, b);
    }

    /* 2. Sparkline 60 s card */
    if (s->has_data) {
        fmt_sfix(b, hist_delta(s), 100u, 2, "");
        set_txt(s->l_spk_dp, s->t_spk_dp, b);
    } else {
        set_txt(s->l_spk_dp, s->t_spk_dp, "--");
    }
    render_sparkline(s);

    /* 3. Altimeter card */
    if (s->has_data) {
        fmt_sfix(b, rel_dm, 10u, 1, " m");
        set_txt(s->l_rel, s->t_rel, b);

        p = (floors >= 0) ? put(b, "+") : put(b, "-");
        putn(p, (u32)(floors >= 0 ? floors : -floors), 1);
        set_txt(s->l_flr, s->t_flr, b);

        fmt_sfix(b, s->vs_dm_s10, 10u, 1, " m/s");
        set_txt(s->l_spd, s->t_spd, b);
    } else {
        set_txt(s->l_rel, s->t_rel, "--.- m");
        set_txt(s->l_flr, s->t_flr, "--");
        set_txt(s->l_spd, s->t_spd, "--.- m/s");
    }

    fmt_sfix(b, s->rel_hi_dm, 10u, 1, " m");
    set_txt(s->l_hi, s->t_hi, b);

    fmt_sfix(b, s->rel_lo_dm, 10u, 1, " m");
    set_txt(s->l_lo, s->t_lo, b);

    /* 4. Samsung Phone Weather card */
    set_txt(s->l_w_city, s->t_w_city, s->w_city);
    if (s->w_ok) {
        if (s->w_total > 1) {
            p = putn(b, (u32)(s->w_idx + 1), 1);
            p = put(p, "/");
            putn(p, s->w_total, 1);
            set_txt(s->l_w_idx, s->t_w_idx, b);
        } else {
            set_txt(s->l_w_idx, s->t_w_idx, "");
        }

        put_temp(b, s->w_temp, s->w_scale);
        set_txt(s->l_w_temp, s->t_w_temp, b);

        if (temp_valid(s->w_hi, s->w_scale) && temp_valid(s->w_lo, s->w_scale)) {
            p = put_temp(b, s->w_hi, s->w_scale);
            p = put(p, " / ");
            put_temp(p, s->w_lo, s->w_scale);
        } else {
            put(b, s->w_scale ? "-- / -- F" : "-- / -- C");
        }
        set_txt(s->l_w_hilo, s->t_w_hilo, b);

        fmt_weather_cond(b, s->w_icon, s->w_day);
        set_txt(s->l_w_icon, s->t_w_icon, b);
    } else {
        set_txt(s->l_w_idx, s->t_w_idx, "");
        set_txt(s->l_w_temp, s->t_w_temp, "-- C");
        set_txt(s->l_w_hilo, s->t_w_hilo, "Toque p/ ler");
        set_txt(s->l_w_icon, s->t_w_icon, "Sincronize no celular");
    }

    if (s->has_data) {
        fmt_sfix(b, wx_delta(s), 100u, 2, " hPa");
        set_txt(s->l_w_dp, s->t_w_dp, b);
    } else {
        set_txt(s->l_w_dp, s->t_w_dp, "--");
    }

    /* 5. Units & Min/Max grouped One UI rows */
    if (s->has_data) {
        i32 mmhg_x10 = div_round(s->p_x100 * 7600, 101325);
        fmt_fix(b, mmhg_x10, 10u, 1, ""); set_txt(s->l_mmhg, s->t_mmhg, b);

        i32 atm_x1000 = div_round(s->p_x100 * 1000, 101325);
        fmt_fix(b, atm_x1000, 1000u, 3, ""); set_txt(s->l_atm, s->t_atm, b);

        i32 inhg_x100 = div_round(s->p_x100 * 2953, 100000);
        fmt_fix(b, inhg_x100, 100u, 2, ""); set_txt(s->l_inhg, s->t_inhg, b);

        i32 psi_x100 = div_round(s->p_x100 * 14504, 1000000);
        fmt_fix(b, psi_x100, 100u, 2, ""); set_txt(s->l_psi, s->t_psi, b);
    } else {
        set_txt(s->l_mmhg, s->t_mmhg, "---.-");
        set_txt(s->l_atm,  s->t_atm,  "-.---");
        set_txt(s->l_inhg, s->t_inhg, "--.--");
        set_txt(s->l_psi,  s->t_psi,  "--.--");
    }

    if (s->p_min >= P_MIN_OK && s->p_max >= P_MIN_OK) {
        fmt_fix(b, div_round(s->p_min, 10), 10u, 1, " hPa");
        set_txt(s->l_min, s->t_min, b);
        fmt_fix(b, div_round(s->p_max, 10), 10u, 1, " hPa");
        set_txt(s->l_max, s->t_max, b);
    } else {
        set_txt(s->l_min, s->t_min, "---.- hPa");
        set_txt(s->l_max, s->t_max, "---.- hPa");
    }

    /* 6. One UI Settings card (Capsule Switch + QNH circular stepper) & Footer Pill */
    if (s->sw_track && s->sw_knob) {
        set_bg_color(s->sw_track, s->alert_on ? C_BTN : C_LINE);
        lv_obj_set_pos(s->sw_knob, s->alert_on ? 25 : 3, 3);
    }

    if (s->qnh_x100 % 10 != 0) fmt_fix(b, s->qnh_x100, 100u, 2, " hPa");
    else { p = putn(b, (u32)qnh_i, 1); put(p, " hPa"); }
    set_txt(s->l_qnh_val, s->t_qnh_val, b);

    if (s->b_qnh_dn) set_bg_color(s->b_qnh_dn, (qnh_i > QNH_MIN / 100) ? C_BTN : C_SUB);
    if (s->b_qnh_up) set_bg_color(s->b_qnh_up, (qnh_i < QNH_MAX / 100) ? C_BTN : C_SUB);

    render_zero_pill(s);
}

static void baro_do_read(BaroState *s, int from_timer) {
    if (!s->enabled) return;
    fill8(s->raw, 0, sizeof(s->raw));
    u32 now = lv_tick_get();
    s->last_poll_t = now;
    i32 rc = SENSOR_CTRL(3, 1, 0, s->raw);
    if (rc != 0) return;

    i32 raw_val = f32_abs_x100(s->raw[0]);
    if (raw_val < P_MIN_OK || raw_val > P_MAX_OK) return;

    if (!s->has_data) {
        s->has_data = 1;
        s->p_x100 = raw_val;
        s->p_prev = raw_val;
        s->last_valid_t = now;
        s->p_alert_ref = raw_val;

        s->hist[0] = raw_val;
        s->hist_count = 1;
        s->hist_head = 1;
        s->last_spark_t = now;

        s->wx_hist[0] = raw_val;
        s->wx_count = 1;
        s->wx_head = 1;
        s->last_wx_hist_t = now;

        if (s->p_min == 0 || raw_val < s->p_min) { s->p_min = raw_val; s->rec_dirty = 1; }
        if (s->p_max == 0 || raw_val > s->p_max) { s->p_max = raw_val; s->rec_dirty = 1; }
        if (!s->has_ref) {
            s->p_ref = raw_val;
            s->has_ref = 1;
            s->rec_dirty = 1;
        }
    } else {
        i32 val = from_timer ? div_round(s->p_x100 * 2 + raw_val, 3)
                             : div_round(s->p_x100 + raw_val, 2);
        s->p_x100 = val;

        u32 dt_ms = now - s->last_valid_t;
        if (dt_ms >= 400u) {
            if (dt_ms <= 60000u) {
                i32 dm_step = isa_alt_dm(val, s->qnh_x100) - isa_alt_dm(s->p_prev, s->qnh_x100);
                i32 raw_vs = div_round(dm_step * 1000, (i32)dt_ms);
                s->vs_dm_s10 = div_round(s->vs_dm_s10 + raw_vs, 2);
                if (s->vs_dm_s10 >= -1 && s->vs_dm_s10 <= 1 && dm_step >= -1 && dm_step <= 1) {
                    s->vs_dm_s10 = 0;
                }
            } else {
                s->vs_dm_s10 = 0;
            }
            s->p_prev = val;
            s->last_valid_t = now;
        }

        if (from_timer && (now - s->last_spark_t >= SPARK_MS)) {
            s->last_spark_t = now;
            s->hist[s->hist_head] = val;
            s->hist_head = (u8)((s->hist_head + 1) % HIST_N);
            if (s->hist_count < HIST_N) s->hist_count++;
        }

        if (now - s->last_wx_hist_t >= WX_STEP_MS) {
            s->last_wx_hist_t = now;
            s->wx_hist[s->wx_head] = val;
            s->wx_head = (u8)((s->wx_head + 1) % WX_HIST_N);
            if (s->wx_count < WX_HIST_N) s->wx_count++;
        }

        if (val < s->p_min) { s->p_min = val; s->rec_dirty = 1; }
        if (val > s->p_max) { s->p_max = val; s->rec_dirty = 1; }
    }

    i32 rel_dm = isa_alt_dm(s->p_x100, s->qnh_x100) - isa_alt_dm(s->p_ref, s->qnh_x100);
    if (rel_dm > s->rel_hi_dm) { s->rel_hi_dm = rel_dm; s->rec_dirty = 1; }
    if (rel_dm < s->rel_lo_dm) { s->rel_lo_dm = rel_dm; s->rec_dirty = 1; }

    if (s->alert_on) {
        i32 diff = s->p_x100 - s->p_alert_ref;
        if (diff < 0) diff = -diff;
        if (diff >= ALERT_STEP) {
            s->p_alert_ref = s->p_x100;
            motor_once(4, 1);
        }
    }

    baro_render(s);
}

static void on_zero_cb(lv_event_t *e) {
    if (lv_event_get_code(e) != EV_CLICKED) return;
    BaroState *s = (BaroState *)lv_event_get_user_data(e);
    if (!s->has_data) return;

    if (!s->zero_armed) {
        s->zero_armed = 1;
        s->zero_t = lv_tick_get();
        motor_once(1, 1);
        render_zero_pill(s);
        return;
    }

    u32 now = lv_tick_get();
    s->zero_armed = 0;
    s->p_ref = s->p_x100;
    s->p_prev = s->p_x100;
    s->p_alert_ref = s->p_x100;
    s->has_ref = 1;
    s->p_min = s->p_x100;
    s->p_max = s->p_x100;
    s->rel_hi_dm = 0;
    s->rel_lo_dm = 0;
    s->vs_dm_s10 = 0;

    s->hist[0] = s->p_x100;
    s->hist_count = 1;
    s->hist_head = 1 % HIST_N;
    s->last_spark_t = now;

    s->wx_hist[0] = s->p_x100;
    s->wx_count = 1;
    s->wx_head = 1 % WX_HIST_N;
    s->last_wx_hist_t = now;

    mark_dirty(s);
    motor_once(4, 1);
    baro_render(s);
}

static void on_read_cb(lv_event_t *e) {
    if (lv_event_get_code(e) != EV_CLICKED) return;
    BaroState *s = (BaroState *)lv_event_get_user_data(e);
    motor_once(1, 1);
    baro_do_read(s, 0);
}

static void on_alert_cb(lv_event_t *e) {
    if (lv_event_get_code(e) != EV_CLICKED) return;
    BaroState *s = (BaroState *)lv_event_get_user_data(e);
    s->alert_on = s->alert_on ? 0 : 1;
    s->p_alert_ref = s->p_x100;
    mark_dirty(s);
    motor_once(1, 1);
    baro_render(s);
}

static void on_qnh_dn_cb(lv_event_t *e) {
    if (lv_event_get_code(e) != EV_CLICKED) return;
    BaroState *s = (BaroState *)lv_event_get_user_data(e);
    i32 q = div_round(s->qnh_x100, 100);
    if (q > QNH_MIN / 100) {
        s->qnh_x100 = (q - 1) * 100;
        mark_dirty(s);
    }
    motor_once(1, 1);
    baro_render(s);
}

static void on_qnh_up_cb(lv_event_t *e) {
    if (lv_event_get_code(e) != EV_CLICKED) return;
    BaroState *s = (BaroState *)lv_event_get_user_data(e);
    i32 q = div_round(s->qnh_x100, 100);
    if (q < QNH_MAX / 100) {
        s->qnh_x100 = (q + 1) * 100;
        mark_dirty(s);
    }
    motor_once(1, 1);
    baro_render(s);
}

static void on_qnh_std_cb(lv_event_t *e) {
    if (lv_event_get_code(e) != EV_CLICKED) return;
    BaroState *s = (BaroState *)lv_event_get_user_data(e);
    if (s->qnh_x100 != QNH_STD) {
        s->qnh_x100 = QNH_STD;
        mark_dirty(s);
    }
    motor_once(1, 1);
    baro_render(s);
}

static void on_weather_act_cb(lv_event_t *e) {
    if (lv_event_get_code(e) != EV_CLICKED) return;
    BaroState *s = (BaroState *)lv_event_get_user_data(e);
    if (s->w_total > 1) {
        s->w_idx = (u8)((s->w_idx + 1) % s->w_total);
        mark_dirty(s);
    }
    motor_once(1, 1);
    read_weather(s);
    baro_render(s);
}

static void build_ui(BaroState *s) {
    /* Native full-screen vertical scroll container (hub.c / ui_plain_container pattern) */
    lv_obj_t *l = s->list = lv_obj_create(s->root);
    lv_obj_set_size(l, SCREEN_W, SCREEN_H);
    lv_obj_set_pos(l, 0, 0);
    set_bg_opa(l, 0);
    set_border_width(l, 0);
    set_radius(l, 0);
    set_pad_all(l, 0);
    lv_obj_set_scrollbar_mode(l, 0);
    lv_obj_set_scroll_dir(l, DIR_VER);

    /* Centered native page title (safe from physical curved bezel corners) */
    mk_text(l, 0, 10, SCREEN_W, FT_SMALL, C_MUTED, ALIGN_CENTER, "Barometro");

    /* 1. One UI Weather-style AMOLED Hero section (tap to force immediate read) */
    lv_obj_t *hero = mk_box(l, CARD_X, 38, CARD_W, 126, CARD_R, C_BLACK);
    set_bg_opa(hero, 0);
    lv_obj_add_event_cb(hero, on_read_cb, 0, s);
    s->l_hpa = mk_text(hero, 0, 2, CARD_W, FT_POINT, C_WHITE, ALIGN_CENTER, "---.--");

    lv_obj_t *pill_st = mk_decor(hero, 41, 56, 172, 32, 100, C_CARD);
    s->d_wx = mk_decor(pill_st, 14, 11, 10, 10, 5, C_BTN);
    s->l_wx = mk_text(pill_st, 28, 4, 132, FT_SMALL, C_WHITE, ALIGN_CENTER, "hPa  Lendo...");

    s->l_alt = mk_text(hero, 0, 96, CARD_W, FT_SMALL, C_MUTED, ALIGN_CENTER, "QNH 1013 hPa");

    /* 2. Live 60 s Sparkline Card (y = 172, h = 118) */
    i32 y = 172;
    lv_obj_t *c_spk = mk_card(l, y, 118);
    mk_text(c_spk, CARD_PAD, 14, 116, FT_SMALL, C_MUTED, ALIGN_LEFT, "Grafico 60s");
    s->l_spk_dp = mk_text(c_spk, 133, 14, 104, FT_SMALL, C_WHITE, ALIGN_RIGHT, "--");
    for (int i = 0; i < HIST_N; i++) {
        s->bars[i] = mk_decor(c_spk, 20 + i * 11, BAR_BASE - 6, 7, 6, 3, C_SUB);
    }
    y += 118 + CARD_GAP; /* y = 300 (peeks cleanly above 402 px bottom fold!) */

    /* 3. Grouped Altimeter Card (y = 300, h = 224) */
    lv_obj_t *c_alt = mk_card(l, y, 224);
    mk_text(c_alt, 12, 14, 110, FT_SMALL, C_MUTED, ALIGN_CENTER, "Relativo");
    s->l_rel = mk_text(c_alt, 12, 42, 110, FT_BTN, C_WHITE, ALIGN_CENTER, "--.- m");
    mk_decor(c_alt, 126, 18, 1, 54, 0, C_LINE);
    mk_text(c_alt, 132, 14, 110, FT_SMALL, C_MUTED, ALIGN_CENTER, "Andares");
    s->l_flr = mk_text(c_alt, 132, 42, 110, FT_BTN, C_WHITE, ALIGN_CENTER, "--");
    mk_div(c_alt, 86);
    s->l_spd = mk_kv_row(c_alt, 96,  "Velocidade", "--.- m/s");
    mk_div(c_alt, 131);
    s->l_hi  = mk_kv_row(c_alt, 140, "Subida",     "+0.0 m");
    mk_div(c_alt, 175);
    s->l_lo  = mk_kv_row(c_alt, 184, "Descida",    "+0.0 m");
    y += 224 + CARD_GAP; /* y = 534 */

    /* 4. Samsung Phone Weather Card (y = 534, h = 172; tap cycles city or refreshes) */
    lv_obj_t *c_wx = mk_box(l, CARD_X, y, CARD_W, 172, CARD_R, C_CARD);
    lv_obj_add_event_cb(c_wx, on_weather_act_cb, 0, s);
    s->l_w_city = mk_text(c_wx, CARD_PAD, 14, 168, FT_SMALL, C_MUTED, ALIGN_LEFT, "Clima do celular");
    s->l_w_idx  = mk_text(c_wx, 185, 14, 52, FT_SMALL, C_BTN, ALIGN_RIGHT, "");
    s->l_w_temp = mk_text(c_wx, CARD_PAD, 44, 96, FT_NAME, C_WHITE, ALIGN_LEFT, "-- C");
    s->l_w_hilo = mk_text(c_wx, 113, 50, 124, FT_SMALL, C_MUTED, ALIGN_RIGHT, "-- / --");
    s->l_w_icon = mk_text(c_wx, CARD_PAD, 84, 220, FT_SMALL, C_WHITE, ALIGN_LEFT, "Sincronize no celular");
    mk_div(c_wx, 118);
    mk_text(c_wx, CARD_PAD, 130, 120, FT_SMALL, C_MUTED, ALIGN_LEFT, "Tendencia 30m");
    s->l_w_dp = mk_text(c_wx, 137, 130, 100, FT_SMALL, C_WHITE, ALIGN_RIGHT, "--");
    y += 172 + CARD_GAP; /* y = 716 */

    /* 5. Grouped One UI Units & Extremes Card (y = 716, h = 280) */
    lv_obj_t *c_uni = mk_card(l, y, 280);
    s->l_mmhg = mk_kv_row(c_uni, 14,  "mmHg",   "---.-");
    mk_div(c_uni, 49);
    s->l_atm  = mk_kv_row(c_uni, 58,  "atm",    "-.---");
    mk_div(c_uni, 93);
    s->l_inhg = mk_kv_row(c_uni, 102, "inHg",   "--.--");
    mk_div(c_uni, 137);
    s->l_psi  = mk_kv_row(c_uni, 146, "psi",    "--.--");
    mk_div(c_uni, 181);
    s->l_min  = mk_kv_row(c_uni, 190, "Minimo", "---.- hPa");
    mk_div(c_uni, 225);
    s->l_max  = mk_kv_row(c_uni, 234, "Maximo", "---.- hPa");
    y += 280 + CARD_GAP; /* y = 1006 */

    /* 6. One UI Settings Card: Capsule Alert Switch + Circular QNH Stepper (y = 920, h = 152) */
    lv_obj_t *c_cfg = mk_card(l, y, 152);
    lv_obj_t *r_al = mk_box(c_cfg, 0, 0, CARD_W, 75, CARD_R, C_CARD);
    set_bg_opa(r_al, 0);
    lv_obj_add_event_cb(r_al, on_alert_cb, 0, s);
    mk_text(r_al, CARD_PAD, 12, 156, FT_BTN, C_WHITE, ALIGN_LEFT, "Alerta");
    mk_text(r_al, CARD_PAD, 42, 156, FT_SMALL, C_MUTED, ALIGN_LEFT, "+-0.50 hPa");
    s->sw_track = mk_decor(r_al, 187, 24, 50, 28, 100, C_LINE);
    s->sw_knob  = mk_decor(s->sw_track, 3, 3, 22, 22, 100, C_WHITE);

    mk_div(c_cfg, 76);
    s->b_qnh_dn = mk_round_btn(c_cfg, CARD_PAD, 93, "-", on_qnh_dn_cb, s);
    lv_obj_t *b_std = mk_box(c_cfg, 63, 82, 128, 64, 12, C_CARD);
    set_bg_opa(b_std, 0);
    lv_obj_add_event_cb(b_std, on_qnh_std_cb, 0, s);
    mk_text(b_std, 0, 6, 128, FT_SMALL, C_MUTED, ALIGN_CENTER, "QNH");
    s->l_qnh_val = mk_text(b_std, 0, 32, 128, FT_SMALL, C_WHITE, ALIGN_CENTER, "1013.25 hPa");
    s->b_qnh_up = mk_round_btn(c_cfg, CARD_W - CARD_PAD - 42, 93, "+", on_qnh_up_cb, s);
    y += 152 + 14; /* y = 1086 */

    /* 7. Centered Stock Primary Bottom Pill (216 px wide at BOTTOM_MID) + Bezel Spacer */
    s->b_zero = mk_pill(l, 20, y, 216, "Zerar", &s->l_zero, on_zero_cb, s);
    lv_obj_t *sp = mk_decor(l, 0, y + 52, SCREEN_W, 28, 0, C_BLACK);
    set_bg_opa(sp, 0);

    baro_render(s);
}

static void baro_tick(lv_timer_t *t) {
    BaroState *s = (BaroState *)timer_user_data(t);
    u32 now = lv_tick_get();

    if (s->zero_armed && (now - s->zero_t > ARM_WAIT)) {
        s->zero_armed = 0;
        render_zero_pill(s);
    }
    if (s->dirty && (now - s->dirty_t >= SAVE_WAIT)) {
        save_state(s);
    }
    if (now - s->last_w_t >= WX_POLL_MS) {
        read_weather(s);
        baro_render(s);
    }

    u32 wait = s->has_data ? 1500u : 800u;
    if (s->enabled && (now - s->last_poll_t >= wait)) {
        baro_do_read(s, 1);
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
    s->last_poll_t = lv_tick_get();
    build_ui(s);

    s->timer = lv_timer_create(baro_tick, 250, s);
    return s;
}

static int baro_back(void *st) {
    BaroState *s = (BaroState *)st;
    if (s->zero_armed) {
        s->zero_armed = 0;
        render_zero_pill(s);
        return 1;
    }
    return 0;
}

static void baro_destroy(void *st) {
    BaroState *s = (BaroState *)st;
    if (s->timer) { lv_timer_del(s->timer); s->timer = 0; }
    if (s->enabled) { (void)SENSOR_CTRL(3, 3, 0, 0); s->enabled = 0; }
    flush_state(s);
    app_free(s);
}

APP_EXPORT(baro_probe, "Barometro", 0, baro_create, baro_back, baro_destroy)
