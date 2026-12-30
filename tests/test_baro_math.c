/* SPDX-License-Identifier: Apache-2.0 */
#define BARO_HOST_TEST
#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>

#include "../baro_probe.c"

static u32 float_bits(float f) {
    u32 bits = 0;
    memcpy(&bits, &f, sizeof(bits));
    return bits;
}

static void click_cb(void (*cb)(lv_event_t *), BaroState *s) {
    lv_event_t ev;
    ev.target = NULL;
    ev.code = EV_CLICKED;
    ev.ud = s;
    cb(&ev);
}

/* Watch-face Roboto fonts only contain glyphs in ASCII 0x20..0x7a (docs/assets.md) */
static void assert_font_safe_tree(const lv_obj_t *o) {
    if (!o) return;
    for (int i = 0; o->text[i]; i++) {
        u8 c = (u8)o->text[i];
        assert(c >= 0x20u && c <= 0x7au);
    }
    for (int i = 0; i < o->child_cnt; i++) {
        assert_font_safe_tree(o->children[i]);
    }
}

static void test_f32_abs_x100(void) {
    assert(f32_abs_x100(float_bits(0.0f)) == 0);
    assert(f32_abs_x100(float_bits(-0.0f)) == 0);
    assert(f32_abs_x100(0x7fc00000u) == 0); /* NaN */
    assert(f32_abs_x100(0x7f800000u) == 0); /* +Inf */
    assert(f32_abs_x100(0xff800000u) == 0); /* -Inf */
    assert(f32_abs_x100(float_bits(0.5f)) == 0);
    assert(f32_abs_x100(float_bits(-50000.0f)) == 0);

    assert(f32_abs_x100(float_bits(-1013.25f)) == 101325);
    assert(f32_abs_x100(float_bits(1013.25f)) == 101325);
    assert(f32_abs_x100(float_bits(-300.00f)) == 30000);
    assert(f32_abs_x100(float_bits(-1200.00f)) == 120000);
    assert(f32_abs_x100(float_bits(-925.47f)) == 92547);
}

static void test_isa_altitude(void) {
    assert(isa_alt_dm(101325, 101325) == 0);

    const int samples[] = { 106500, 101325, 98000, 92500, 88200, 79500, 74690, 61640, 54048 };
    for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
        int p = samples[i];
        double exact_m = 44330.0 * (1.0 - pow((double)p / 101325.0, 0.1902632));
        double got_m = isa_alt_dm(p, 101325) / 10.0;
        double err_m = fabs(got_m - exact_m);
        if (p >= 70000) {
            assert(err_m < 1.2);
        } else {
            assert(err_m < 5.0);
        }
    }

    /* High-altitude relative delta accounts for lower air density (~9.36 m/hPa at 880 hPa vs ~8.36 m/hPa at 1013 hPa) */
    i32 sea_10hpa_dm = isa_alt_dm(100325, 101325) - isa_alt_dm(101325, 101325);
    i32 hi_10hpa_dm  = isa_alt_dm(87200, 101325)  - isa_alt_dm(88200, 101325);
    assert(sea_10hpa_dm >= 825 && sea_10hpa_dm <= 845);
    assert(hi_10hpa_dm >= 925 && hi_10hpa_dm <= 945);
}

static void test_formatting_and_units(void) {
    char b[64];

    fmt_sfix(b, -5, 100u, 2, " hPa");
    assert(strcmp(b, "-0.05 hPa") == 0);

    fmt_sfix(b, 0, 10u, 1, " m");
    assert(strcmp(b, "+0.0 m") == 0);

    fmt_fix(b, INT_MIN, 10u, 1, "");
    assert(strcmp(b, "-214748364.8") == 0);

    assert(div_round(101325 * 7600, 101325) == 7600);    /* 760.0 mmHg */
    assert(div_round(101324 * 1000, 101325) == 1000);    /* 1.000 atm */
    assert(div_round(101325 * 2953, 100000) == 2992);    /* 29.92 inHg */
    assert(div_round(101325 * 14504, 1000000) == 1470);  /* 14.70 psi */

    put_temp(b, 24, 0);     assert(strcmp(b, "24 C") == 0);
    put_temp(b, -12, 0);    assert(strcmp(b, "-12 C") == 0);
    put_temp(b, 32767, 0);  assert(strcmp(b, "-- C") == 0);
    put_temp(b, -32768, 1); assert(strcmp(b, "-- F") == 0);

    for (u8 ic = 0; ic < 30; ic++) {
        for (u8 day = 0; day <= 1; day++) {
            fmt_weather_cond(b, ic, day);
            assert(strlen(b) < TXT_MAX);
        }
    }
    fmt_weather_cond(b, 0, 1);  assert(strcmp(b, "Ensolarado (Dia)") == 0);
    fmt_weather_cond(b, 0, 0);  assert(strcmp(b, "Ceu limpo (Noite)") == 0);
    fmt_weather_cond(b, 20, 0); assert(strcmp(b, "Tempestade (Noite)") == 0);
}

static void test_utf8_city_bounds(void) {
    char dst[24];

    copy_city_ascii(dst, (const u8 *)"S\xc3\xa3o Paulo", sizeof(dst), WEATHER_CITY_MAX);
    assert(strcmp(dst, "Sao Paulo") == 0);

    copy_city_ascii(dst, (const u8 *)"Vi\xc3\xb1""a del Mar", sizeof(dst), WEATHER_CITY_MAX);
    assert(strcmp(dst, "Vina del Mar") == 0);

    copy_city_ascii(dst, (const u8 *)"Sant\xe2\x80\x99""Ana \xe2\x80\x93 Sul", sizeof(dst), WEATHER_CITY_MAX);
    assert(strcmp(dst, "Sant'Ana - Sul") == 0);

    copy_city_ascii(dst, (const u8 *)"\xc5\x81\xc3\xb3""d\xc5\xba", sizeof(dst), WEATHER_CITY_MAX);
    assert(strcmp(dst, "Lodz") == 0);

    /* Characters > 0x7a (like '|' or '~') must be filtered out for watch font safety */
    copy_city_ascii(dst, (const u8 *)"A|B~C", sizeof(dst), WEATHER_CITY_MAX);
    assert(strcmp(dst, "ABC") == 0);

    u8 *unterminated = (u8 *)malloc(WEATHER_CITY_MAX);
    assert(unterminated != NULL);
    for (int i = 0; i < WEATHER_CITY_MAX; i += 2) {
        unterminated[i] = 0xd0;
        unterminated[i + 1] = 0x9c;
    }
    copy_city_ascii(dst, unterminated, sizeof(dst), WEATHER_CITY_MAX);
    assert(strcmp(dst, "Sem cidade") == 0);
    free(unterminated);
}

static void test_oneui_layout_lifecycle_and_ux(void) {
    memset(&g_stub, 0, sizeof(g_stub));
    g_stub.sensor_hpa = 1013.25f;
    g_stub.weather_total = 2;
    g_stub.cities[0].scale = 0; g_stub.cities[0].icon = 0; g_stub.cities[0].day = 1;
    g_stub.cities[0].temp = 26; g_stub.cities[0].hi = 30; g_stub.cities[0].lo = 19;
    strcpy(g_stub.cities[0].city, "S\xc3\xa3o Paulo");
    g_stub.cities[1].scale = 0; g_stub.cities[1].icon = 4; g_stub.cities[1].day = 0;
    g_stub.cities[1].temp = 15; g_stub.cities[1].hi = 32767; g_stub.cities[1].lo = -32768;
    strcpy(g_stub.cities[1].city, "Curitiba");

    /* Seed legacy BAR4 save (24 bytes) */
    BaroSaveV4 v4;
    memset(&v4, 0, sizeof(v4));
    v4.magic = SAVE_MAGIC_V4;
    v4.p_ref = 101500;
    v4.qnh_x100 = 101325;
    v4.p_min = 101000;
    v4.p_max = 101600;
    v4.alert_on = 1;
    memcpy(g_stub.blob_data, &v4, sizeof(v4));
    g_stub.blob_len = sizeof(v4);

    lv_obj_t *root = lv_obj_create(NULL);
    BaroState *s = (BaroState *)baro_create(root);
    assert(s != NULL);

    /* Validate One UI vertical scroll container & stock geometry */
    assert(s->list != NULL);
    assert(s->list->w == 256 && s->list->h == 402);
    assert(s->list->scroll_dir == DIR_VER);
    assert(s->b_zero->x == 20 && s->b_zero->w == 216 && s->b_zero->radius == 100);

    /* Verify all 5 One UI cards use 254 px width, radius 26, and 0x2124 surface */
    int card_count = 0;
    for (int i = 0; i < s->list->child_cnt; i++) {
        lv_obj_t *ch = s->list->children[i];
        if (ch->bg_opa == 255 && ch->bg_color == C_CARD && ch->w == 254) {
            assert(ch->x == 1 && ch->radius == 26);
            card_count++;
        }
    }
    assert(card_count == 5);

    /* Verify One UI capsule switch reflects loaded alert_on == 1 */
    assert(s->sw_track->bg_color == C_BTN && s->sw_knob->x == 25);
    click_cb(on_alert_cb, s);
    assert(s->alert_on == 0 && s->sw_track->bg_color == C_LINE && s->sw_knob->x == 3);

    /* First periodic sensor reading at t = 1000 ms */
    g_stub.tick_ms = 1000;
    baro_tick(s->timer);
    assert(s->has_data == 1);
    assert(strcmp(s->l_hpa->text, "1013.25") == 0);
    assert(strcmp(s->l_mmhg->text, "760.0") == 0);
    assert(strcmp(s->l_psi->text, "14.70") == 0);
    assert_font_safe_tree(root);

    /* Climb 1 flight of stairs in 6 seconds -> must NOT false-trigger "Chuva!" */
    g_stub.sensor_hpa = 1012.89f;
    g_stub.tick_ms = 2500; baro_tick(s->timer);
    g_stub.tick_ms = 4000; baro_tick(s->timer);
    g_stub.tick_ms = 5500; baro_tick(s->timer);
    g_stub.tick_ms = 7000; baro_tick(s->timer);
    const char *wx_txt = NULL; u16 wx_col = 0;
    weather_short(s, &wx_txt, &wx_col);
    assert(strcmp(wx_txt, "Estavel") == 0);

    /* Sustained meteorological drop (-0.60 hPa) after 2+ minutes triggers "Chuva!" */
    g_stub.sensor_hpa = 1012.60f;
    g_stub.tick_ms = 125000; baro_tick(s->timer);
    g_stub.tick_ms = 126500; baro_tick(s->timer);
    g_stub.tick_ms = 128000; baro_tick(s->timer);
    weather_short(s, &wx_txt, &wx_col);
    assert(strcmp(wx_txt, "Chuva!") == 0);

    /* 2-tap "Zerar" -> "Confirmar?": test back-gesture cancel, timeout, and confirmation */
    i32 old_ref = s->p_ref;
    click_cb(on_zero_cb, s);
    assert(s->zero_armed == 1 && strcmp(s->l_zero->text, "Confirmar?") == 0);
    assert(baro_back(s) == 1); /* back gesture cancels confirmation without exiting */
    assert(s->zero_armed == 0 && strcmp(s->l_zero->text, "Zerar") == 0);
    assert(baro_back(s) == 0); /* back gesture now exits immediately on 1st swipe! */

    click_cb(on_zero_cb, s);
    g_stub.tick_ms += 2600;
    baro_tick(s->timer);
    assert(s->zero_armed == 0 && s->p_ref == old_ref);

    click_cb(on_zero_cb, s);
    click_cb(on_zero_cb, s);
    assert(s->zero_armed == 0 && s->p_ref == s->p_x100);

    /* Rapid QNH '+' taps: 0 synchronous flash writes, clamps at 1060, button dims to C_SUB */
    g_stub.tick_ms += 3500;
    baro_tick(s->timer); /* flush previous dirty */
    int writes_before = g_stub.flash_writes;
    for (int i = 0; i < 60; i++) {
        click_cb(on_qnh_up_cb, s);
    }
    assert(s->qnh_x100 == QNH_MAX);
    assert(s->b_qnh_up->bg_color == C_SUB);
    assert(g_stub.flash_writes == writes_before);

    g_stub.tick_ms += 3100;
    baro_tick(s->timer);
    assert(g_stub.flash_writes == writes_before + 1);

    /* Restore ISA standard QNH */
    click_cb(on_qnh_std_cb, s);
    assert(s->qnh_x100 == QNH_STD);
    assert(strcmp(s->l_qnh_val->text, "1013.25 hPa") == 0);

    /* Tap Weather card to cycle to 2nd city (with sentinel hi/lo values) */
    assert(strcmp(s->l_w_idx->text, "1/2") == 0);
    click_cb(on_weather_act_cb, s);
    assert(s->w_idx == 1);
    assert(strcmp(s->l_w_idx->text, "2/2") == 0);
    assert(strcmp(s->l_w_city->text, "Curitiba") == 0);
    assert(strcmp(s->l_w_hilo->text, "-- / -- C") == 0);
    assert(strcmp(s->l_w_icon->text, "Chuva (Noite)") == 0);
    assert_font_safe_tree(root);

    int writes_pre_destroy = g_stub.flash_writes;
    baro_destroy(s);
    assert(g_stub.flash_writes == writes_pre_destroy + 1);
    assert(g_stub.sensor_enabled_hw == 0);

    /* Reopen app to verify BAR5 persistence */
    BaroState *s2 = (BaroState *)baro_create(root);
    assert(s2 != NULL);
    assert(s2->qnh_x100 == QNH_STD && s2->w_idx == 1);
    assert(strcmp(s2->w_city, "Curitiba") == 0);
    baro_destroy(s2);

    lv_obj_clean(root);
    free(root);
}

int main(void) {
    test_f32_abs_x100();
    test_isa_altitude();
    test_formatting_and_units();
    test_utf8_city_bounds();
    test_oneui_layout_lifecycle_and_ux();
    printf("All One UI layout, math & sanitizer tests passed!\n");
    return 0;
}
