"""Draws the inventory bar's Cut (scissors) and Paste (clipboard) icons in ui/inventory-icons/, in the 24-unit grid,
2-unit stroke and light grey of the Lucide icons beside them.
    python tools/make_inventory_icons.py
"""
import math, os
from PIL import Image, ImageDraw

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'ui', 'inventory-icons')
SIZE, SS = 48, 8
U = SIZE * SS / 24
W = round(2 * U)
COLOR = (230, 228, 221)


def canvas():
    image = Image.new('L', (SIZE * SS, SIZE * SS), 0)
    return image, ImageDraw.Draw(image)


def pt(x, y):
    return (x * U, y * U)


def line(d, points):
    pts = [pt(*p) for p in points]
    d.line(pts, fill=255, width=W, joint='curve')
    for p in pts:
        d.ellipse((p[0] - W / 2, p[1] - W / 2, p[0] + W / 2, p[1] + W / 2), fill=255)


def circle(d, cx, cy, r):
    d.ellipse((*pt(cx - r - 1, cy - r - 1), *pt(cx + r + 1, cy + r + 1)), outline=255, width=W)


def arc(cx, cy, r, a0, a1, n=12):
    return [(cx + r * math.cos(math.radians(a0 + (a1 - a0) * i / n)), cy + r * math.sin(math.radians(a0 + (a1 - a0) * i / n))) for i in range(n + 1)]


def save(image, name):
    alpha = image.resize((SIZE, SIZE), Image.LANCZOS)
    out = Image.new('RGBA', (SIZE, SIZE), COLOR + (0,))
    out.putalpha(alpha)
    out.save(os.path.join(OUT, name))


def scissors():
    image, d = canvas()
    circle(d, 6, 6, 2); circle(d, 6, 18, 2)
    line(d, [(20, 4), (8.12, 15.88)])
    line(d, [(14.47, 14.48), (20, 20)])
    line(d, [(8.12, 8.12), (12, 12)])
    save(image, 'scissors.png')


def clipboard():
    image, d = canvas()
    # the board: open at the top where the clip sits
    line(d, [(16, 4), (18, 4)] + arc(18, 6, 2, -90, 0) + [(20, 6), (20, 20)] + arc(18, 20, 2, 0, 90) + [(18, 22), (6, 22)] +
         arc(6, 20, 2, 90, 180) + [(4, 20), (4, 6)] + arc(6, 6, 2, 180, 270) + [(6, 4), (8, 4)])
    # the clip
    line(d, [(9, 2), (15, 2)] + arc(15, 3, 1, -90, 0, 4) + [(16, 3), (16, 5)] + arc(15, 5, 1, 0, 90, 4) + [(15, 6), (9, 6)] +
         arc(9, 5, 1, 90, 180, 4) + [(8, 5), (8, 3)] + arc(9, 3, 1, 180, 270, 4))
    save(image, 'clipboard.png')


scissors(); clipboard()
