// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 W5ADH
// The Capsule startup screen (included at the end of ui_screens.c): the logo (capsule_logo.h, made by
// tools/gen_capsule_logo.py), the owner's boot text and the version, on black. A display too small or mono for the
// logo keeps the radio's own splash: capsule_splash() returns false and draws nothing.
#include "capsule_logo.h"
#include "capsule_version.h"

#define CAPSULE_TAN	RGB565(0xD8, 0xC3, 0xA0)
#define CAPSULE_DIM	RGB565(0x8A, 0x84, 0x7C)

// One packed image (capsule_logo.h: a code byte is (run - 1) << 3 | colour) at x0, y0; black runs are left as drawn
static void capsule_blit(const uint8_t *codes, size_t n, int w, int x0, int y0)
{
	int x = 0, y = 0;
	for (size_t i = 0; i < n; i++) {
		int run = (codes[i] >> 3) + 1, c = codes[i] & 7;
		while (run > 0) {
			int seg = run < w - x ? run : w - x;
			if (c != 0)
				gfx_fill(x0 + x, y0 + y, seg, 1, capsule_palette[c]);
			x += seg;
			run -= seg;
			if (x >= w) {
				x = 0;
				y++;
			}
		}
	}
}

static void capsule_line(const char *s, int *y)
{
	if (s == NULL || s[0] == '\0')
		return;
	int w = gfx_width();
	const font_t *f = gfx_text_width(ui_layout.medium, s) <= w - 8 ? ui_layout.medium : ui_layout.small;
	gfx_text(f, (w - gfx_text_width(f, s)) / 2, *y, s, CAPSULE_TAN);
	*y += f->h + 4;
}

bool capsule_splash(const char *version, const char *line1, const char *line2)
{
	int w = gfx_width(), h = gfx_height();
	if (gfx_bpp() == 1 || w < CAPSULE_MARK_S_W + 8 || h < 100)
		return false;
	gfx_clear(RGB565(0, 0, 0));
	bool large = w >= CAPSULE_MARK_L_W + 16 && h >= 220;
	// the logo and the boot text as one block, centred above the version line
	int logo_h = large ? CAPSULE_MARK_L_H + 14 + CAPSULE_TAG_L_H : CAPSULE_MARK_S_H;
	int text_h = 0;
	for (int i = 0; i < 2; i++) {
		const char *s = i ? line2 : line1;
		if (s != NULL && s[0] != '\0') {
			const font_t *f = gfx_text_width(ui_layout.medium, s) <= w - 8 ? ui_layout.medium : ui_layout.small;
			text_h += f->h + 4;
		}
	}
	int gap = text_h ? (large ? 36 : 10) : 0;
	int foot = ui_layout.tiny->h + 8;
	int y = (h - foot - (logo_h + gap + text_h)) / 2;
	if (large) {
		capsule_blit(capsule_mark_l_codes, sizeof capsule_mark_l_codes, CAPSULE_MARK_L_W, (w - CAPSULE_MARK_L_W) / 2, y);
		capsule_blit(capsule_tag_l_codes, sizeof capsule_tag_l_codes, CAPSULE_TAG_L_W, (w - CAPSULE_TAG_L_W) / 2,
			     y + CAPSULE_MARK_L_H + 14);
	} else {
		capsule_blit(capsule_mark_s_codes, sizeof capsule_mark_s_codes, CAPSULE_MARK_S_W, (w - CAPSULE_MARK_S_W) / 2, y);
	}
	y += logo_h + gap;
	capsule_line(line1, &y);
	capsule_line(line2, &y);
	// the Capsule release ("Capsule v2.0") when the build is one, else the firmware's version
	if (CAPSULE_VERSION[0] != '\0')
		version = "Capsule v" CAPSULE_VERSION;
	if (version != NULL && version[0] != '\0') {
		const font_t *f = ui_layout.tiny;
		gfx_text(f, (w - gfx_text_width(f, version)) / 2, h - f->h - 4, version, CAPSULE_DIM);
	}
	return true;
}
