// SPDX-License-Identifier: GPL-3.0-or-later
//
// Modal popups: list chooser, frequency keypad, slider
//

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"

#define UI_CHOOSER_MAX	64	/* 50 CTCSS tones (2026-12-06); the list scrolls */

typedef void (*ui_choice_cb)(int idx, void *ud);
typedef void (*ui_freq_cb)(uint64_t hz, void *ud);
typedef void (*ui_entry_cb)(const char *text, void *ud);	/* the letter pad: what was typed */
typedef void (*ui_value_cb)(int value, void *ud);
typedef void (*ui_text_cb)(int value, char *out, size_t size);

void ui_chooser_init(const lv_font_t *f_item, const lv_font_t *f_title, float scale);

//
// One at a time; opening another closes the current one
//

void ui_chooser_open(const char *title, const char *const *names, size_t n, int current,
		ui_choice_cb cb, void *ud);
// The same with a long press per item (2026-12-14): long_cb gets its index (the D-STAR
// route list: pin / unpin)
void ui_chooser_open_long(const char *title, const char *const *names, size_t n, int current,
		ui_choice_cb cb, ui_choice_cb long_cb, void *ud);
void ui_keypad_open(const char *title, ui_freq_cb cb, void *ud);

// A letter pad (2026-12-14): A-Z, 0-9, / and space, up to max characters (<= 12), for call
// signs, repeaters and reflectors; ENT hands the text (upper case, as typed) to cb
void ui_text_open(const char *title, const char *hint, size_t max, ui_entry_cb cb, void *ud);

// Information (2026-12-14): a titled panel with lines of text; a tap outside closes it
void ui_info_open(const char *title, const char *text);
void ui_slider_open(const char *title, int min, int max, int value, ui_value_cb cb, void *ud);
// The same with its value shown by fmt (NULL: 0-100 %), on the title line (2026-12-21)
void ui_slider_open_fmt(const char *title, int min, int max, int value, ui_value_cb cb, void *ud, ui_text_cb fmt);
void ui_slider_add(const char *label, int min, int max, int value, ui_value_cb cb, void *ud, ui_text_cb fmt);
void ui_popup_close(void);
