#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""release/icon.png: 256x256 RGBA, original MDeck artwork.

Dark rounded tile, three ascending gauge bars (blue, amber, crimson,
matching the in-app header badge) and the word MDECK. Drawn entirely
from rectangles and a system font by this script; no third-party
logo, badge or trademark artwork is used or traced.
Requires Pillow (pip install pillow)."""
import os
from PIL import Image, ImageDraw, ImageFont

APP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
img = Image.new("RGBA", (256, 256), (0, 0, 0, 0))
d = ImageDraw.Draw(img)
d.rounded_rectangle([8, 8, 248, 248], 44, fill=(16, 20, 28, 255),
                    outline=(70, 90, 120, 255), width=4)
# Ascending gauge bars, baseline y=176.
for x, top, colour in [(52, 128, (0, 102, 177, 255)),
                       (104, 92, (255, 85, 0, 255)),
                       (156, 56, (225, 29, 72, 255))]:
    d.rounded_rectangle([x, top, x + 40, 176], 8, fill=colour)
try:
    font = ImageFont.truetype(
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", 34)
except OSError:
    font = ImageFont.load_default()
d.text((128, 214), "MDECK", font=font, fill=(230, 238, 248, 255),
       anchor="mm")
out = os.path.join(APP, "release", "icon.png")
img.save(out)
print(out, os.path.getsize(out), "bytes")
