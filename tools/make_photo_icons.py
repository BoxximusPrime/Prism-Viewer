"""Draws ui/photo/*.png, the photo mode's icons: lens, light, look, effects, reset, freeze, guides, backdrop, huds, folder,
close and pose. White line art
on transparent in the 24-unit grid and 2-unit stroke of the Lucide icons used elsewhere; the interface tints it
(image-color).
    python tools/make_photo_icons.py
"""
import math
import os
from PIL import Image, ImageDraw

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'ui', 'photo')
SIZE, SS = 48, 8
U = SIZE * SS / 24
W = round(2 * U)


class Icon:
    def __init__(self):
        self.image = Image.new('L', (SIZE * SS, SIZE * SS), 0)
        self.d = ImageDraw.Draw(self.image)

    def dot(self, x, y):
        self.d.ellipse((x * U - W / 2, y * U - W / 2, x * U + W / 2, y * U + W / 2), fill=255)

    def line(self, *points):
        """A stroke through the points, round at its ends and corners."""
        for (x0, y0), (x1, y1) in zip(points, points[1:]):
            self.d.line([(x0 * U, y0 * U), (x1 * U, y1 * U)], fill=255, width=W)
        for x, y in points:
            self.dot(x, y)

    def circle(self, x, y, r):
        self.arc(x, y, r, 0, 360)

    def arc(self, x, y, r, start, end):
        steps = max(8, int(abs(end - start) / 3))
        self.line(*[(x + r * math.cos(math.radians(start + (end - start) * i / steps)),
                     y + r * math.sin(math.radians(start + (end - start) * i / steps))) for i in range(steps + 1)])

    def fill(self, x0, y0, x1, y1):
        self.d.rectangle((x0 * U, y0 * U, x1 * U, y1 * U), fill=255)

    def save(self, name):
        os.makedirs(OUT, exist_ok=True)
        white = Image.new('RGBA', (SIZE, SIZE), (255, 255, 255, 0))
        white.putalpha(self.image.resize((SIZE, SIZE), Image.LANCZOS))
        white.save(os.path.join(OUT, name + '.png'))


def lens():
    """An aperture: the ring and its six blades."""
    i = Icon()
    i.circle(12, 12, 10)
    for a, b in (((14.31, 8), (20.05, 17.94)), ((9.69, 8), (21.17, 8)), ((7.38, 12), (13.12, 2.06)),
                 ((9.69, 16), (3.95, 6.06)), ((14.31, 16), (2.83, 16)), ((16.62, 12), (10.88, 21.94))):
        i.line(a, b)
    i.save('lens')


def light():
    """A sun."""
    i = Icon()
    i.circle(12, 12, 4)
    for k in range(8):
        c, s = math.cos(math.radians(45 * k)), math.sin(math.radians(45 * k))
        i.line((12 + 8 * c, 12 + 8 * s), (12 + 10 * c, 12 + 10 * s))
    i.save('light')


def look():
    """A circle half filled: the look (contrast, colour) panel."""
    i = Icon()
    i.circle(12, 12, 10)
    i.d.pieslice((6 * U, 6 * U, 18 * U, 18 * U), -90, 90, fill=255)
    i.save('look')


def effects():
    """Two sparkles: the effects (vignette, aberration, grain) panel."""
    i = Icon()
    for x, y, r in ((10, 13, 8), (19, 5, 3)):
        points = []
        for k in range(4):
            a, b = math.radians(90 * k - 90), math.radians(90 * k - 45)
            points += [(x + r * math.cos(a), y + r * math.sin(a)), (x + r * .34 * math.cos(b), y + r * .34 * math.sin(b))]
        i.line(*points, points[0])
    i.save('effects')


def reset():
    """An arrow turning back: a value put back to where it started."""
    i = Icon()
    i.arc(12, 12, 9, 180, -90)
    i.line((12, 3), (8.6, 3.7), (5.6, 5.4), (3, 8))
    i.line((3, 3), (3, 8), (8, 8))
    i.save('reset')


def freeze():
    """A snowflake."""
    i = Icon()
    i.line((2, 12), (22, 12))
    i.line((12, 2), (12, 22))
    i.line((20, 16), (16, 12), (20, 8))
    i.line((4, 8), (8, 12), (4, 16))
    i.line((16, 4), (12, 8), (8, 4))
    i.line((8, 20), (12, 16), (16, 20))
    i.save('freeze')


def guides():
    """A frame cut in thirds."""
    i = Icon()
    i.line((5, 3), (19, 3))
    i.arc(19, 5, 2, -90, 0)
    i.line((21, 5), (21, 19))
    i.arc(19, 19, 2, 0, 90)
    i.line((19, 21), (5, 21))
    i.arc(5, 19, 2, 90, 180)
    i.line((3, 19), (3, 5))
    i.arc(5, 5, 2, 180, 270)
    for at in (9, 15):
        i.line((at, 3), (at, 21))
        i.line((3, at), (21, at))
    i.save('guides')


def backdrop():
    """A frame of transparency's grid: the transparent background."""
    i = Icon()
    i.line((5, 3), (19, 3))
    i.arc(19, 5, 2, -90, 0)
    i.line((21, 5), (21, 19))
    i.arc(19, 19, 2, 0, 90)
    i.line((19, 21), (5, 21))
    i.arc(5, 19, 2, 90, 180)
    i.line((3, 19), (3, 5))
    i.arc(5, 5, 2, 180, 270)
    step = 16 / 3
    for row in range(3):
        for column in range(3):
            if (row + column) % 2 == 0:
                i.fill(4 + column * step, 4 + row * step, 4 + (column + 1) * step, 4 + (row + 1) * step)
    i.save('backdrop')


def huds():
    """An eye: worn HUD attachments shown."""
    i = Icon()
    # Two arcs through (2,12) and (22,12), 7 units tall each way.
    r = (10 * 10 + 7 * 7) / (2 * 7)
    half = math.degrees(math.asin(10 / r))
    i.arc(12, 5 + r, r, -90 - half, -90 + half)
    i.arc(12, 19 - r, r, 90 - half, 90 + half)
    i.circle(12, 12, 3)
    i.save('huds')


def folder():
    i = Icon()
    i.line((4, 3), (7.9, 3), (9.6, 3.9), (10.4, 5.1), (12.1, 6), (20, 6))
    i.arc(20, 8, 2, -90, 0)
    i.line((22, 8), (22, 18))
    i.arc(20, 18, 2, 0, 90)
    i.line((20, 20), (4, 20))
    i.arc(4, 18, 2, 90, 180)
    i.line((2, 18), (2, 5))
    i.arc(4, 5, 2, 180, 270)
    i.save('folder')


def close():
    i = Icon()
    i.line((6, 6), (18, 18))
    i.line((18, 6), (6, 18))
    i.save('close')


def pose():
    """A figure with one arm raised: pose studio."""
    i = Icon()
    i.circle(12, 4.5, 2.2)
    i.line((12, 8.5), (12, 14.5))
    i.line((12, 10), (16.5, 7), (18.5, 3))
    i.line((12, 10), (7.5, 12.5), (5.5, 15.5))
    i.line((12, 14.5), (9, 18), (8, 21.5))
    i.line((12, 14.5), (15, 18), (17.5, 21))
    i.save('pose')


if __name__ == '__main__':
    for draw in (lens, light, look, effects, reset, freeze, guides, backdrop, huds, folder, close, pose):
        draw()
