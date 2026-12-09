# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
#
# Usage: python3 tools/mkicon.py metadata
# Draws the app icon: a dark globe with a lit continent, a radar sweep and a
# small craft on an intercept course. Original art.
import sys
from PIL import Image, ImageDraw

S = 512
out = sys.argv[1]

img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
d = ImageDraw.Draw(img)
# background tile
d.rounded_rectangle((8, 8, S - 8, S - 8), radius=96, fill=(10, 16, 30, 255))
# globe
cx, cy, r = 256, 270, 190
d.ellipse((cx - r, cy - r, cx + r, cy + r), fill=(18, 44, 92, 255))
# land masses: plain blobs
for box in [(120, 170, 250, 290), (200, 250, 330, 400), (290, 150, 400, 250), (150, 320, 220, 410)]:
    d.ellipse(box, fill=(40, 120, 70, 255))
# night side
d.pieslice((cx - r, cy - r, cx + r, cy + r), 60, 200, fill=(8, 20, 44, 200))
# grid lines
for k in range(-2, 3):
    d.arc((cx - r + abs(k) * 70, cy - r, cx + r - abs(k) * 70, cy + r), 0, 360, fill=(90, 140, 200, 110), width=3)
d.line((cx - r, cy, cx + r, cy), fill=(90, 140, 200, 110), width=3)
d.ellipse((cx - r, cy - r, cx + r, cy + r), outline=(120, 180, 240, 255), width=8)
# radar sweep from the top left
d.pieslice((-200, -200, 260, 260), 0, 40, fill=(80, 255, 120, 70))
# target and craft
tx, ty = 360, 160
d.ellipse((tx - 22, ty - 22, tx + 22, ty + 22), outline=(255, 80, 60, 255), width=8)
d.line((tx - 40, ty, tx + 40, ty), fill=(255, 80, 60, 255), width=5)
d.line((tx, ty - 40, tx, ty + 40), fill=(255, 80, 60, 255), width=5)
d.polygon([(120, 100), (170, 120), (120, 140), (132, 120)], fill=(230, 230, 240, 255))
d.line((170, 120, tx - 28, ty - 8), fill=(230, 230, 240, 160), width=4)
d.rounded_rectangle((8, 8, S - 8, S - 8), radius=96, outline=(4, 6, 12, 255), width=14)

for n in (16, 32, 64):
    img.resize((n, n), Image.LANCZOS).save(f"{out}/icon{n}.png")
