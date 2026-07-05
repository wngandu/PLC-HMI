#include "lvgl.h"
#include "modbus_master.h"
#include "gui_dashboard.h"

// Raw register full-scale used only to size the bars; the Modbus spec given
// doesn't define AI1-AI4 engineering-unit scaling, so the label next to each
// bar shows the raw register value. Live readings observed on real hardware
// top out around 200-216, consistent with an 8-bit (0-255) source - adjust
// if the vendor documents a different actual full-scale.
#define AI_BAR_MAX  255

static lv_obj_t *s_link_label;
static lv_obj_t *s_relay_led[MB_COIL_COUNT];
static lv_obj_t *s_di_led[MB_DI_COUNT];
static lv_obj_t *s_ai_bar[MB_AI_COUNT];
static lv_obj_t *s_ai_value_label[MB_AI_COUNT];

static const char *s_relay_names[MB_COIL_COUNT] = { "K1 (SW1)", "K2 (SW2)", "K3 (SW3)", "K4 (SW4)" };
static const char *s_di_names[MB_DI_COUNT] = { "DI0", "DI1", "DI2", "DI3" };
static const char *s_ai_names[MB_AI_COUNT] = { "AI1", "AI2", "AI3", "AI4" };
static const lv_coord_t s_col_x[4] = { 20, 130, 240, 350 };

static void refresh_timer_cb(lv_timer_t *timer)
{
    modbus_data_t data;
    modbus_master_get_data(&data);

    lv_label_set_text(s_link_label, data.link_ok ? "RS-485: OK" : "RS-485: LOST");
    lv_obj_set_style_text_color(s_link_label,
        data.link_ok ? lv_palette_main(LV_PALETTE_GREEN) : lv_palette_main(LV_PALETTE_RED), 0);

    for (int i = 0; i < MB_COIL_COUNT; i++) {
        if (data.coil[i]) {
            lv_led_on(s_relay_led[i]);
        } else {
            lv_led_off(s_relay_led[i]);
        }
    }

    for (int i = 0; i < MB_DI_COUNT; i++) {
        if (data.di[i]) {
            lv_led_on(s_di_led[i]);
        } else {
            lv_led_off(s_di_led[i]);
        }
    }

    for (int i = 0; i < MB_AI_COUNT; i++) {
        lv_bar_set_value(s_ai_bar[i], data.ai[i], LV_ANIM_ON);
        lv_label_set_text_fmt(s_ai_value_label[i], "%u", data.ai[i]);
    }
}

static lv_obj_t *create_led_indicator(lv_obj_t *parent, const char *name, lv_coord_t x, lv_coord_t y,
                                       lv_coord_t size, lv_palette_t color)
{
    lv_obj_t *led = lv_led_create(parent);
    lv_obj_set_size(led, size, size);
    lv_obj_set_pos(led, x, y);
    lv_led_set_color(led, lv_palette_main(color));
    lv_led_off(led);

    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, name);
    lv_obj_set_style_text_color(label, lv_color_white(), 0);
    lv_obj_align_to(label, led, LV_ALIGN_OUT_BOTTOM_MID, 0, 2);

    return led;
}

static lv_obj_t *create_ai_gauge(lv_obj_t *parent, const char *name, lv_coord_t x, lv_coord_t y,
                                  lv_obj_t **value_label_out)
{
    lv_obj_t *title = lv_label_create(parent);
    lv_label_set_text(title, name);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_set_pos(title, x, y);

    lv_obj_t *bar = lv_bar_create(parent);
    lv_obj_set_size(bar, 24, 70);
    lv_bar_set_range(bar, 0, AI_BAR_MAX);
    lv_bar_set_value(bar, 0, LV_ANIM_OFF);
    lv_obj_set_pos(bar, x, y + 18);

    lv_obj_t *value_label = lv_label_create(parent);
    lv_label_set_text(value_label, "0");
    lv_obj_set_style_text_color(value_label, lv_color_white(), 0);
    lv_obj_align_to(value_label, bar, LV_ALIGN_OUT_BOTTOM_MID, 0, 4);
    *value_label_out = value_label;

    return bar;
}

void gui_dashboard_create(void)
{
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x1c1f26), 0);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "HMI-8Bit Curiosity");
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 4);

    s_link_label = lv_label_create(scr);
    lv_label_set_text(s_link_label, "RS-485: LOST");
    lv_obj_set_style_text_color(s_link_label, lv_palette_main(LV_PALETTE_RED), 0);
    lv_obj_align(s_link_label, LV_ALIGN_TOP_RIGHT, -6, 4);

    lv_obj_t *outputs_hdr = lv_label_create(scr);
    lv_label_set_text(outputs_hdr, "OUTPUTS (K1-K4)");
    lv_obj_set_style_text_color(outputs_hdr, lv_palette_main(LV_PALETTE_GREY), 0);
    lv_obj_set_pos(outputs_hdr, 10, 22);

    for (int i = 0; i < MB_COIL_COUNT; i++) {
        s_relay_led[i] = create_led_indicator(scr, s_relay_names[i], s_col_x[i], 40, 26, LV_PALETTE_GREEN);
    }

    lv_obj_t *di_hdr = lv_label_create(scr);
    lv_label_set_text(di_hdr, "DIGITAL INPUTS (DI0-DI3)");
    lv_obj_set_style_text_color(di_hdr, lv_palette_main(LV_PALETTE_GREY), 0);
    lv_obj_set_pos(di_hdr, 10, 96);

    for (int i = 0; i < MB_DI_COUNT; i++) {
        s_di_led[i] = create_led_indicator(scr, s_di_names[i], s_col_x[i], 114, 20, LV_PALETTE_BLUE);
    }

    lv_obj_t *ai_hdr = lv_label_create(scr);
    lv_label_set_text(ai_hdr, "ANALOG INPUTS (AI1-AI4)");
    lv_obj_set_style_text_color(ai_hdr, lv_palette_main(LV_PALETTE_GREY), 0);
    lv_obj_set_pos(ai_hdr, 10, 156);

    for (int i = 0; i < MB_AI_COUNT; i++) {
        s_ai_bar[i] = create_ai_gauge(scr, s_ai_names[i], s_col_x[i], 176, &s_ai_value_label[i]);
    }

    lv_timer_create(refresh_timer_cb, 500, NULL);
}
