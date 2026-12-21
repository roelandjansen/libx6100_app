// SPDX-License-Identifier: GPL-3.0-or-later
//
// Modal popups: list chooser, frequency keypad, slider
//

#include "ui/ui_chooser.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define C_KEYPAD_MAX	12
#define C_MORE_MAX	3	/* further sliders in one slider popup */

static struct {
	const lv_font_t *f_item;
	const lv_font_t *f_title;
	float scale;
	lv_obj_t *bg;
	lv_obj_t *ta;
	ui_choice_cb choice_cb;
	ui_choice_cb long_cb;	/* a long press on an item (2026-12-14), NULL none */
	ui_freq_cb freq_cb;
	ui_entry_cb entry_cb;	/* the letter pad (ui_text_open, 2026-12-14) */
	size_t entry_max;
	ui_value_cb value_cb;
	void *ud;
	char entry[C_KEYPAD_MAX + 1];
	lv_obj_t *slider_panel;	/* the open slider popup, for ui_slider_add */
	lv_obj_t *slider_val;	/* its value on the title line (2026-12-21) */
	ui_text_cb slider_fmt;	/* NULL: 0-100 % of min .. max */
	int slider_min;
	int slider_max;
	struct {
		ui_value_cb cb;
		void *ud;
		ui_text_cb fmt;
		lv_obj_t *val;
	} more[C_MORE_MAX];
	size_t more_n;
} G;

static int32_t U(float v)
{
	return (int32_t)lrintf(v * G.scale);
}

void ui_chooser_init(const lv_font_t *f_item, const lv_font_t *f_title, float scale)
{
	memset(&G, 0, sizeof(G));
	G.f_item = f_item;
	G.f_title = f_title;
	G.scale = scale;
}

void ui_popup_close(void)
{
	if (G.bg != NULL)
		lv_obj_delete_async(G.bg);
	G.bg = NULL;
	G.ta = NULL;
	G.slider_panel = NULL;
	G.slider_val = NULL;
	G.more_n = 0;
}

static void on_bg(lv_event_t *e)
{
	// Tap outside the panel closes
	if (lv_event_get_target(e) == lv_event_get_current_target(e))
		ui_popup_close();
}

//
// Dimmed full-screen layer with a centred panel and a title
//

static lv_obj_t *panel(const char *title, int32_t w)
{
	lv_obj_t *p;
	lv_obj_t *t;

	ui_popup_close();
	G.bg = lv_obj_create(lv_layer_top());
	lv_obj_remove_style_all(G.bg);
	lv_obj_set_size(G.bg, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_bg_color(G.bg, lv_color_hex(0x000000), 0);
	lv_obj_set_style_bg_opa(G.bg, LV_OPA_60, 0);
	lv_obj_add_flag(G.bg, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_add_event_cb(G.bg, on_bg, LV_EVENT_CLICKED, NULL);

	p = lv_obj_create(G.bg);
	lv_obj_set_width(p, w);
	lv_obj_set_height(p, LV_SIZE_CONTENT);
	lv_obj_set_style_max_height(p, LV_PCT(85), 0);
	lv_obj_center(p);
	lv_obj_set_style_bg_color(p, lv_color_hex(0x1d2733), 0);
	lv_obj_set_style_border_width(p, 0, 0);
	lv_obj_set_style_radius(p, U(10), 0);
	lv_obj_set_style_pad_all(p, U(10), 0);
	lv_obj_set_style_pad_row(p, U(6), 0);
	lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);

	t = lv_label_create(p);
	lv_obj_set_style_text_font(t, G.f_title, 0);
	lv_obj_set_style_text_color(t, lv_color_hex(0x4fc3f7), 0);
	lv_label_set_text(t, title);
	return p;
}

static void on_item(lv_event_t *e)
{
	const int idx = (int)(intptr_t)lv_event_get_user_data(e);
	const ui_choice_cb cb = G.choice_cb;
	void *ud = G.ud;

	ui_popup_close();
	if (cb != NULL)
		cb(idx, ud);
}

// A long press on an item (2026-12-14): its own callback; the item then reacts to a short
// click only, so the release after the long press does not choose it too
static void on_item_long(lv_event_t *e)
{
	const int idx = (int)(intptr_t)lv_event_get_user_data(e);
	const ui_choice_cb cb = G.long_cb;
	void *ud = G.ud;

	ui_popup_close();
	if (cb != NULL)
		cb(idx, ud);
}

void ui_chooser_open(const char *title, const char *const *names, size_t n, int current,
		ui_choice_cb cb, void *ud)
{
	ui_chooser_open_long(title, names, n, current, cb, NULL, ud);
}

void ui_chooser_open_long(const char *title, const char *const *names, size_t n, int current,
		ui_choice_cb cb, ui_choice_cb long_cb, void *ud)
{
	lv_obj_t *p = panel(title, U(300));
	size_t i;

	G.choice_cb = cb;
	G.long_cb = long_cb;
	G.ud = ud;
	for (i = 0; i < n && i < UI_CHOOSER_MAX; i++) {
		lv_obj_t *b = lv_button_create(p);
		lv_obj_t *l = lv_label_create(b);

		lv_obj_set_width(b, LV_PCT(100));
		lv_obj_set_height(b, U(44));
		lv_obj_set_style_shadow_width(b, 0, 0);
		lv_obj_set_style_bg_color(b, lv_color_hex((int)i == current ? 0x2e6d8e : 0x263241), 0);
		lv_obj_set_style_text_font(l, G.f_item, 0);
		lv_label_set_text(l, names[i]);
		lv_obj_center(l);
		lv_obj_add_event_cb(b, on_item, long_cb != NULL ? LV_EVENT_SHORT_CLICKED : LV_EVENT_CLICKED, (void *)(intptr_t)i);
		if (long_cb != NULL)
			lv_obj_add_event_cb(b, on_item_long, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)i);
	}
}

//
// Keypad: MHz with a decimal point, e.g. 7.074 or 14.2
//

static uint64_t parse_mhz(const char *s)
{
	uint64_t whole = 0;
	uint64_t frac = 0;
	uint64_t scale = 1000000;
	bool dot = false;

	for (; *s != '\0'; s++) {
		if (*s == '.') {
			if (dot)
				return 0;
			dot = true;
		} else if (!dot) {
			whole = whole * 10u + (uint64_t)(*s - '0');
		} else if (scale > 1) {
			scale /= 10u;
			frac += (uint64_t)(*s - '0') * scale;
		}
	}
	return whole * 1000000u + frac;
}

// A key: a digit or the point (one), DEL (beside the entry), ENT
static void keypad_key(const char *k)
{
	const size_t n = strlen(G.entry);

	if (strcmp(k, "DEL") == 0) {
		if (n > 0)
			G.entry[n - 1] = '\0';
	} else if (strcmp(k, "ENT") == 0) {
		const uint64_t hz = parse_mhz(G.entry);
		const ui_freq_cb cb = G.freq_cb;
		void *ud = G.ud;

		ui_popup_close();
		if (cb != NULL && hz > 0)
			cb(hz, ud);
		return;
	} else if (n < C_KEYPAD_MAX && (k[0] != '.' || strchr(G.entry, '.') == NULL)) {
		G.entry[n] = k[0];
		G.entry[n + 1] = '\0';
	}
	lv_textarea_set_text(G.ta, G.entry);
}

static void on_key(lv_event_t *e)
{
	lv_obj_t *bm = lv_event_get_target(e);
	const char *k = lv_buttonmatrix_get_button_text(bm, lv_buttonmatrix_get_selected_button(bm));

	if (k != NULL)
		keypad_key(k);
}

static void on_key_del(lv_event_t *e)
{
	(void)e;
	keypad_key("DEL");
}

// The pad laid out as the rig's F-INP keys (2026-12-11; was . 0 DEL and an OK row):
// 1 2 3 / 4 5 6 / 7 8 9 / . 0 ENT, DEL beside the entry
void ui_keypad_open(const char *title, ui_freq_cb cb, void *ud)
{
	static const char *map[] = {
		"1", "2", "3", "\n",
		"4", "5", "6", "\n",
		"7", "8", "9", "\n",
		".", "0", "ENT", ""
	};
	lv_obj_t *p = panel(title, U(320));
	lv_obj_t *line;
	lv_obj_t *del;
	lv_obj_t *l;
	lv_obj_t *bm;

	G.freq_cb = cb;
	G.ud = ud;
	G.entry[0] = '\0';

	line = lv_obj_create(p);
	lv_obj_remove_style_all(line);
	lv_obj_set_size(line, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(line, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(line, U(6), 0);

	G.ta = lv_textarea_create(line);
	lv_obj_set_flex_grow(G.ta, 1);
	lv_textarea_set_one_line(G.ta, true);
	lv_obj_set_style_text_font(G.ta, G.f_title, 0);
	lv_obj_set_style_text_align(G.ta, LV_TEXT_ALIGN_RIGHT, 0);
	lv_textarea_set_placeholder_text(G.ta, "MHz");
	lv_obj_remove_flag(G.ta, LV_OBJ_FLAG_CLICKABLE);

	del = lv_button_create(line);
	lv_obj_set_size(del, U(64), U(40));
	lv_obj_set_style_bg_color(del, lv_color_hex(0x263241), 0);	/* as the list rows */
	lv_obj_set_style_shadow_width(del, 0, 0);
	lv_obj_add_event_cb(del, on_key_del, LV_EVENT_CLICKED, NULL);
	l = lv_label_create(del);
	lv_obj_set_style_text_font(l, G.f_title, 0);
	lv_label_set_text(l, "DEL");
	lv_obj_center(l);

	bm = lv_buttonmatrix_create(p);
	lv_buttonmatrix_set_map(bm, map);
	lv_obj_set_size(bm, LV_PCT(100), U(240));
	lv_obj_set_style_text_font(bm, G.f_title, 0);
	lv_obj_add_event_cb(bm, on_key, LV_EVENT_VALUE_CHANGED, NULL);
}

//
// Information (2026-12-14): a titled panel with text, lines as given; a tap outside closes
// it (the D-STAR caller's details)
//

void ui_info_open(const char *title, const char *text)
{
	lv_obj_t *p = panel(title, U(400));
	lv_obj_t *l = lv_label_create(p);

	lv_obj_set_width(l, LV_PCT(100));
	lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
	lv_obj_set_style_text_font(l, G.f_item, 0);
	lv_obj_set_style_text_color(l, lv_color_hex(0xe6edf3), 0);
	lv_label_set_text(l, text != NULL ? text : "");
}

//
// Letter pad (2026-12-14): a call sign, a repeater or a reflector for D-STAR. A-Z, 0-9,
// / and space, as the rig's own DV fields take them; DEL beside the entry, ENT hands it on
//

static void text_key(const char *k)
{
	const size_t n = strlen(G.entry);

	if (strcmp(k, "DEL") == 0) {
		if (n > 0)
			G.entry[n - 1] = '\0';
	} else if (strcmp(k, "ENT") == 0) {
		const ui_entry_cb cb = G.entry_cb;
		void *ud = G.ud;
		char t[C_KEYPAD_MAX + 1];

		snprintf(t, sizeof(t), "%s", G.entry);
		ui_popup_close();
		if (cb != NULL && t[0] != '\0')
			cb(t, ud);
		return;
	} else if (n < G.entry_max) {
		G.entry[n] = strcmp(k, "SPACE") == 0 ? ' ' : k[0];
		G.entry[n + 1] = '\0';
	}
	lv_textarea_set_text(G.ta, G.entry);
}

static void on_tkey(lv_event_t *e)
{
	lv_obj_t *bm = lv_event_get_target(e);
	const char *k = lv_buttonmatrix_get_button_text(bm, lv_buttonmatrix_get_selected_button(bm));

	if (k != NULL)
		text_key(k);
}

static void on_tkey_del(lv_event_t *e)
{
	(void)e;
	text_key("DEL");
}

void ui_text_open(const char *title, const char *hint, size_t max, ui_entry_cb cb, void *ud)
{
	static const char *map[] = {
		"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
		"Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "\n",
		"A", "S", "D", "F", "G", "H", "J", "K", "L", "/", "\n",
		"Z", "X", "C", "V", "B", "N", "M", "SPACE", "ENT", ""
	};
	lv_obj_t *p = panel(title, U(400));
	lv_obj_t *line;
	lv_obj_t *del;
	lv_obj_t *l;
	lv_obj_t *bm;

	G.entry_cb = cb;
	G.ud = ud;
	G.entry[0] = '\0';
	G.entry_max = max < C_KEYPAD_MAX ? max : C_KEYPAD_MAX;

	line = lv_obj_create(p);
	lv_obj_remove_style_all(line);
	lv_obj_set_size(line, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(line, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_pad_column(line, U(6), 0);

	G.ta = lv_textarea_create(line);
	lv_obj_set_flex_grow(G.ta, 1);
	lv_textarea_set_one_line(G.ta, true);
	lv_obj_set_style_text_font(G.ta, G.f_title, 0);
	lv_textarea_set_placeholder_text(G.ta, hint != NULL ? hint : "");
	lv_obj_remove_flag(G.ta, LV_OBJ_FLAG_CLICKABLE);

	del = lv_button_create(line);
	lv_obj_set_size(del, U(64), U(40));
	lv_obj_set_style_bg_color(del, lv_color_hex(0x263241), 0);	/* as the list rows */
	lv_obj_set_style_shadow_width(del, 0, 0);
	lv_obj_add_event_cb(del, on_tkey_del, LV_EVENT_CLICKED, NULL);
	l = lv_label_create(del);
	lv_obj_set_style_text_font(l, G.f_title, 0);
	lv_label_set_text(l, "DEL");
	lv_obj_center(l);

	bm = lv_buttonmatrix_create(p);
	lv_buttonmatrix_set_map(bm, map);
	lv_buttonmatrix_set_button_width(bm, 37, 2);	/* SPACE and ENT twice as wide */
	lv_buttonmatrix_set_button_width(bm, 38, 2);
	lv_obj_set_size(bm, LV_PCT(100), U(240));
	lv_obj_set_style_text_font(bm, G.f_item, 0);
	lv_obj_add_event_cb(bm, on_tkey, LV_EVENT_VALUE_CHANGED, NULL);
}

//
// Slider
//

// − / + at the slider's ends (2026-12-19): a tap one step down / up, held it repeats; the
// slider's own value event follows, so its callback sends it as a drag does. On the track
// itself a tap jumps there (LVGL), so the ends are keys of their own, not track zones
static void on_slider_step(lv_event_t *e)
{
	lv_obj_t *k = lv_event_get_target(e);
	lv_obj_t *s = lv_obj_get_child(lv_obj_get_parent(k), 1);
	const int dir = (int)(intptr_t)lv_event_get_user_data(e);
	const int32_t v = lv_slider_get_value(s) + dir;

	if (v < lv_slider_get_min_value(s) || v > lv_slider_get_max_value(s))
		return;
	lv_slider_set_value(s, v, LV_ANIM_OFF);
	lv_obj_send_event(s, LV_EVENT_VALUE_CHANGED, NULL);
}

static lv_obj_t *slider_key(lv_obj_t *row, const char *txt, int dir)
{
	lv_obj_t *k = lv_label_create(row);

	lv_obj_set_style_text_font(k, G.f_title, 0);
	lv_obj_set_style_text_color(k, lv_color_hex(0x4fc3f7), 0);
	lv_label_set_text(k, txt);
	lv_obj_set_width(k, U(30));
	lv_obj_set_style_text_align(k, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_add_flag(k, LV_OBJ_FLAG_CLICKABLE);
	lv_obj_set_ext_click_area(k, U(10));
	lv_obj_add_event_cb(k, on_slider_step, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)dir);
	lv_obj_add_event_cb(k, on_slider_step, LV_EVENT_LONG_PRESSED_REPEAT, (void *)(intptr_t)dir);
	return k;
}

// A slider in a row: − (child 0), the slider (child 1), + (child 2)
static lv_obj_t *slider_row(lv_obj_t *parent, int min, int max, int value)
{
	lv_obj_t *row = lv_obj_create(parent);
	lv_obj_t *s;

	lv_obj_remove_style_all(row);
	lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_style_margin_top(row, U(10), 0);
	lv_obj_set_style_margin_bottom(row, U(10), 0);
	lv_obj_set_style_pad_column(row, U(12), 0);
	slider_key(row, "-", -1);
	s = lv_slider_create(row);
	lv_obj_set_flex_grow(s, 1);
	lv_obj_set_height(s, U(14));
	lv_obj_set_width(s, 1);	/* flex_grow takes the rest */
	lv_slider_set_range(s, min, max);
	lv_slider_set_value(s, value, LV_ANIM_OFF);
	slider_key(row, "+", 1);
	return s;
}

// The main slider's value (2026-12-21: with − / + the value was not seen, a tap went
// unconfirmed): fmt, else 0-100 % of min .. max, rounded as the PWR label (254 of 255: 100 %)
static void slider_show(int v)
{
	char t[32];
	const int range = G.slider_max - G.slider_min;

	if (G.slider_val == NULL)
		return;
	if (G.slider_fmt != NULL)
		G.slider_fmt(v, t, sizeof(t));
	else
		snprintf(t, sizeof(t), "%d%%", range > 0 ? ((v - G.slider_min) * 100 + range / 2) / range : 0);
	lv_label_set_text(G.slider_val, t);
}

static void on_slider(lv_event_t *e)
{
	lv_obj_t *s = lv_event_get_target(e);

	slider_show((int)lv_slider_get_value(s));
	if (G.value_cb != NULL)
		G.value_cb((int)lv_slider_get_value(s), G.ud);
}

void ui_slider_open_fmt(const char *title, int min, int max, int value, ui_value_cb cb, void *ud, ui_text_cb fmt)
{
	lv_obj_t *p = panel(title, U(340));
	lv_obj_t *s;

	G.value_cb = cb;
	G.ud = ud;
	G.slider_fmt = fmt;
	G.slider_min = min;
	G.slider_max = max;

	// On the title line, right-aligned: the end of the number stays put
	G.slider_val = lv_label_create(p);
	lv_obj_add_flag(G.slider_val, LV_OBJ_FLAG_FLOATING);
	lv_obj_set_style_text_font(G.slider_val, G.f_title, 0);
	lv_obj_set_style_text_color(G.slider_val, lv_color_hex(0xffffff), 0);
	lv_obj_set_style_text_align(G.slider_val, LV_TEXT_ALIGN_RIGHT, 0);
	lv_obj_align(G.slider_val, LV_ALIGN_TOP_RIGHT, 0, 0);
	slider_show(value);

	s = slider_row(p, min, max, value);
	lv_obj_add_event_cb(s, on_slider, LV_EVENT_VALUE_CHANGED, NULL);
	G.slider_panel = p;
	G.more_n = 0;
}

void ui_slider_open(const char *title, int min, int max, int value, ui_value_cb cb, void *ud)
{
	ui_slider_open_fmt(title, min, max, value, cb, ud, NULL);
}

//
// A further slider in the open slider popup (2026-12-12: RX gain under Volume): its
// label on the left, its value on the right (fmt), its own callback
//

static void on_slider_more(lv_event_t *e)
{
	const size_t i = (size_t)(uintptr_t)lv_event_get_user_data(e);
	const int v = (int)lv_slider_get_value(lv_event_get_target(e));

	if (i >= G.more_n)
		return;
	if (G.more[i].fmt != NULL && G.more[i].val != NULL) {
		char t[32];

		G.more[i].fmt(v, t, sizeof(t));
		lv_label_set_text(G.more[i].val, t);
	}
	if (G.more[i].cb != NULL)
		G.more[i].cb(v, G.more[i].ud);
}

void ui_slider_add(const char *label, int min, int max, int value, ui_value_cb cb, void *ud, ui_text_cb fmt)
{
	lv_obj_t *row;
	lv_obj_t *l;
	lv_obj_t *s;
	size_t i;

	if (G.slider_panel == NULL || G.more_n >= C_MORE_MAX)
		return;
	i = G.more_n++;
	G.more[i].cb = cb;
	G.more[i].ud = ud;
	G.more[i].fmt = fmt;

	row = lv_obj_create(G.slider_panel);
	lv_obj_remove_style_all(row);
	lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	l = lv_label_create(row);
	lv_obj_set_style_text_font(l, G.f_title, 0);
	lv_obj_set_style_text_color(l, lv_color_hex(0x4fc3f7), 0);
	lv_label_set_text(l, label);
	G.more[i].val = lv_label_create(row);
	lv_obj_set_style_text_font(G.more[i].val, G.f_title, 0);
	lv_obj_set_style_text_color(G.more[i].val, lv_color_hex(0xffffff), 0);
	lv_obj_set_style_text_align(G.more[i].val, LV_TEXT_ALIGN_RIGHT, 0);
	lv_label_set_text(G.more[i].val, "");
	if (fmt != NULL) {
		char t[32];

		fmt(value, t, sizeof(t));
		lv_label_set_text(G.more[i].val, t);
	}

	s = slider_row(G.slider_panel, min, max, value);
	lv_obj_add_event_cb(s, on_slider_more, LV_EVENT_VALUE_CHANGED, (void *)(uintptr_t)i);
}
