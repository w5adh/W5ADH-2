#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 W5ADH
"""Make the Capsule startup logo for the firmware: brand/capsule-mark.svg (the radio and CAPSULE) and
brand/capsule-tagline.svg, rendered at each display's size over black and packed as run-length codes in an 8-colour
palette (black, the mark's charcoal, its tan, the tagline's grey and the blends between, for smooth edges).

    tools/gen_capsule_logo.py OUT.h

The header is the same for both trees (integration/current/capsule-splash.patch, tyt/core/ui/capsule_logo.h). A
code byte is (run - 1) << 3 | colour: a run of 1 to 32 pixels, rows packed one after another."""
import subprocess, sys, tempfile, os
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
BRAND = os.path.join(HERE, "..", "brand")
TAN, CHAR, GREY = (0xD8, 0xC3, 0xA0), (0x2E, 0x2E, 0x2E), (0xA8, 0xA2, 0x9A)
mix = lambda a, b, t: tuple(round(x * (1 - t) + y * t) for x, y in zip(a, b))
PAL = [(0, 0, 0), CHAR, mix((0, 0, 0), TAN, .33), mix((0, 0, 0), TAN, .66), TAN, mix(CHAR, TAN, .5), GREY, mix((0, 0, 0), GREY, .5)]

def render(svg, width):
    with tempfile.TemporaryDirectory() as d:
        out = os.path.join(d, "o.png")
        subprocess.run(["rsvg-convert", "-w", str(width), "-b", "#000000", svg, "-o", out], check=True)
        return Image.open(out).convert("RGB")

def pack(im):
    px = im.load()
    near = lambda c: min(range(len(PAL)), key=lambda i: sum((a - b) ** 2 for a, b in zip(c, PAL[i])))
    codes = []
    for y in range(im.height):
        x = 0
        while x < im.width:
            c = near(px[x, y]); n = 1
            while x + n < im.width and n < 32 and near(px[x + n, y]) == c:
                n += 1
            codes.append(((n - 1) << 3) | c)
            x += n
    return codes

def rgb565(c):
    r, g, b = c
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)

parts = []
for name, svg, width in (("mark_l", "capsule-mark.svg", 208), ("tag_l", "capsule-tagline.svg", 184), ("mark_s", "capsule-mark.svg", 140)):
    im = render(os.path.join(BRAND, svg), width)
    codes = pack(im)
    body = ",".join(str(c) for c in codes)
    parts.append(f"__attribute__((unused)) static const uint8_t capsule_{name}_codes[{len(codes)}] = {{{body}}};\n"
                 f"#define CAPSULE_{name.upper()}_W {im.width}\n#define CAPSULE_{name.upper()}_H {im.height}\n")
pal = ", ".join(f"0x{rgb565(c):04X}" for c in PAL)
with open(sys.argv[1], "w") as f:
    f.write("// SPDX-License-Identifier: GPL-3.0-or-later\n// Copyright (c) 2026 W5ADH\n"
            "// The Capsule startup logo, made by tools/gen_capsule_logo.py from brand/: do not edit by hand\n"
            "#ifndef CAPSULE_LOGO_H\n#define CAPSULE_LOGO_H\n#include <stdint.h>\n"
            f"__attribute__((unused)) static const uint16_t capsule_palette[8] = {{{pal}}};\n" + "".join(parts) + "#endif\n")
print("wrote", sys.argv[1], sum(p.count(",") + 1 for p in parts), "codes")
