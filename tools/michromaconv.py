#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Builds core/ui/fonts/michroma.inc for the Capsule HUD visual style: Michroma (Copyright 2011 Vernon Adams, OFL-1.1,
# LICENSES/OFL-1.1.txt) as proportional anti-aliased bitmaps (2 bits a pixel, coverage 0..3), in the same records as
# tools/sairaconv.py's Saira faces (cu_sface_t), so the Custom style's text code draws either. Michroma has a single
# weight: each glyph is drawn twice, one pixel apart (two at the large sizes), to make it bolder.
# Usage: michromaconv.py Michroma-Regular.ttf > core/ui/fonts/michroma.inc   (needs Pillow with FreeType)
import sys
from PIL import Image, ImageDraw, ImageFont

# (em size, extra weight in pixels, characters held: None all). Capitals, digits and punctuation only (0x20..0x5A): lower case draws as capitals
LAST = 0x5A
# the largest face holds only what a call sign or a DMR ID is written with
CALL = set(' 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ/-.')
FACES = ((11, 0, None), (14, 1, None), (18, 1, None), (24, 2, None), (30, 2, CALL))

def glyphs(path, px, bold, held):
	f = ImageFont.truetype(path, px)
	out = []
	for c in range(0x20, LAST + 1):
		ch = chr(c)
		adv = int(round(f.getlength(ch))) + bold
		if held is not None and ch not in held:
			out.append((0, 0, 0, 0, 0, b''))
			continue
		if ch == ' ':
			out.append((adv, 0, 0, 0, 0, b''))
			continue
		l, t, r, b = f.getbbox(ch, anchor='ls')
		w, h = r - l + bold, b - t
		im = Image.new('L', (w + 2, h + 2), 0)
		d = ImageDraw.Draw(im)
		for k in range(bold + 1):
			d.text((-l + 1 + k, -t + 1), ch, font=f, fill=255, anchor='ls')
		rows = []
		bpr = (w * 2 + 7) // 8
		for y in range(h):
			row = bytearray(bpr)
			for x in range(w):
				v = im.getpixel((x + 1, y + 1))
				a = (v * 3 + 127) // 255
				row[x >> 2] |= a << (6 - 2 * (x & 3))
			rows.append(bytes(row))
		out.append((adv, l, w, h, t, b''.join(rows)))
	return out

def main():
	path = sys.argv[1]
	print('// SPDX-License-Identifier: OFL-1.1')
	print('// Michroma, Copyright 2011 Vernon Adams (https://github.com/googlefonts/michroma-font),')
	print('// SIL Open Font License 1.1 (LICENSES/OFL-1.1.txt). Converted by tools/michromaconv.py. Generated: do not edit.')
	print('// Per size: glyph records (advance, left bearing, width, height, top, offset into the bits) for 0x20..0x5A,')
	print('// then 2-bit rows (coverage 0..3, MSB left) of (w * 2 + 7) / 8 bytes.')
	infos = []
	total = 0
	for px, bold, held in FACES:
		g = glyphs(path, px, bold, held)
		bits = bytearray()
		recs = []
		for adv, l, w, h, t, data in g:
			recs.append((adv, l, w, h, t, len(bits)))
			bits += data
		print('static const uint8_t michroma_%d_bits[] = {' % px)
		for i in range(0, len(bits), 24):
			print('\t' + ','.join('0x%02x' % b for b in bits[i:i + 24]) + ',')
		print('};')
		print('static const cu_sglyph_t michroma_%d_g[] = {' % px)
		for r in recs:
			print('\t{ %d, %d, %d, %d, %d, %d },' % r)
		print('};')
		_, _, _, hh, ht, _ = g[ord('H') - 0x20]
		infos.append((px, -ht, g[0][0]))
		total += len(bits) + 8 * len(recs)
		sys.stderr.write('%d: %d bytes of bits, %d records\n' % (px, len(bits), len(recs)))
	sys.stderr.write('total about %d bytes\n' % total)
	print('static const cu_sface_t cu_michroma[] = {')
	for px, cap, sp in infos:
		print('\t{ %d, %d, %d, 0x%02x, michroma_%d_g, michroma_%d_bits }, // cap height %d' % (px, cap, sp, LAST, px, px, cap))
	print('};')
	print('#define CU_MICHROMA_COUNT (int)(sizeof cu_michroma / sizeof cu_michroma[0])')

main()
