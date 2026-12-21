"""Draws ui/dock/*.png, the left dock's icons: people, groups, radar, outfits, inventory, ao, poses, map, search, photo,
build and translate. One set: white line art on transparent in the 24-unit grid and 2-unit stroke of the Lucide icons
used elsewhere (see make_photo_icons.py), so every dock button has the same weight. The logo is not drawn here.
    python tools/make_dock_icons.py
"""
import math
import os
from PIL import Image, ImageDraw

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'ui', 'dock')
SIZE, SS = 48, 8
U = SIZE * SS / 24
W = round(2 * U)


class Icon:
    def __init__(self):
        self.image = Image.new('L', (SIZE * SS, SIZE * SS), 0)
        self.d = ImageDraw.Draw(self.image)

    def dot(self, x, y, r=None):
        r = W / 2 if r is None else r * U
        self.d.ellipse((x * U - r, y * U - r, x * U + r, y * U + r), fill=255)

    def line(self, *points):
        """A stroke through the points, round at its ends and corners."""
        for (x0, y0), (x1, y1) in zip(points, points[1:]):
            self.d.line([(x0 * U, y0 * U), (x1 * U, y1 * U)], fill=255, width=W)
        for x, y in points:
            self.dot(x, y)

    def shape(self, *points):
        self.line(*points, points[0])

    def arc_points(self, x, y, r, start, end):
        steps = max(8, int(abs(end - start) / 3))
        return [(x + r * math.cos(math.radians(start + (end - start) * i / steps)),
                 y + r * math.sin(math.radians(start + (end - start) * i / steps))) for i in range(steps + 1)]

    def arc(self, x, y, r, start, end):
        self.line(*self.arc_points(x, y, r, start, end))

    def circle(self, x, y, r):
        self.arc(x, y, r, 0, 360)

    def rounded(self, x0, y0, x1, y1, r):
        """A rounded rectangle's outline."""
        p = (self.arc_points(x1 - r, y0 + r, r, -90, 0) + self.arc_points(x1 - r, y1 - r, r, 0, 90) +
             self.arc_points(x0 + r, y1 - r, r, 90, 180) + self.arc_points(x0 + r, y0 + r, r, 180, 270))
        self.shape(*p)

    def person(self, x, top, head, width, bottom):
        """A head and the curve of the shoulders below it."""
        self.circle(x, top + head, head)
        shoulders = top + head * 2 + 2.5
        self.line((x - width, bottom), *self.arc_points(x, shoulders + width, width, 180, 360), (x + width, bottom))

    def save(self, name):
        os.makedirs(OUT, exist_ok=True)
        white = Image.new('RGBA', (SIZE, SIZE), (255, 255, 255, 0))
        white.putalpha(self.image.resize((SIZE, SIZE), Image.LANCZOS))
        white.save(os.path.join(OUT, name + '.png'))


def people():
    """Two people, the second behind the first."""
    i = Icon()
    i.person(9, 3, 4, 6, 21)
    i.arc(16, 7, 4, -90, 90)
    i.line(*i.arc_points(16.5, 19, 4.5, -90, 0), (21, 21))
    i.save('people')


def groups():
    """Three people side by side, the middle one in front."""
    i = Icon()
    i.circle(12, 7, 3)
    i.line((7, 21), *i.arc_points(12, 17, 5, 180, 360), (17, 21))
    i.circle(5, 9, 2.2)
    i.line((2, 19), *i.arc_points(5, 16.5, 3, 180, 270))
    i.circle(19, 9, 2.2)
    i.line(*i.arc_points(19, 16.5, 3, 270, 360), (22, 19))
    i.save('groups')


def radar():
    """Rings, a sweep and a blip."""
    i = Icon()
    i.circle(12, 12, 10)
    i.arc(12, 12, 5.5, 0, 270)
    i.line((12, 12), (19, 5))
    i.dot(12, 12, 1.6)
    i.dot(7.5, 16, 1.4)
    i.save('radar')


def outfits():
    """A shirt."""
    i = Icon()
    neck = i.arc_points(12, 2.5, 3.5, 0, 180)
    i.shape(*neck, (3, 5), (2, 10), (6, 10.5), (6, 21), (18, 21), (18, 10.5), (22, 10), (21, 5))
    i.save('outfits')


def inventory():
    """A box seen from a corner."""
    i = Icon()
    i.shape((12, 2), (21, 7), (21, 17), (12, 22), (3, 17), (3, 7))
    i.line((3, 7), (12, 12), (21, 7))
    i.line((12, 12), (12, 22))
    i.line((7.5, 4.5), (16.5, 9.5))
    i.save('inventory')


def ao():
    """A person walking."""
    i = Icon()
    i.circle(14, 4, 2)
    i.line((13, 8), (11, 14), (7, 21))
    i.line((11, 14), (15, 17), (16, 21))
    i.line((7, 12), (9, 9), (13, 8), (16, 11), (19, 12))
    i.save('ao')


def poses():
    """A person standing with arms raised."""
    i = Icon()
    i.circle(12, 4, 2)
    i.line((5, 6), (12, 9), (19, 6))
    i.line((12, 9), (12, 15))
    i.line((8, 21), (12, 15), (16, 21))
    i.save('poses')


def map_():
    """A folded map."""
    i = Icon()
    i.shape((3, 6), (9, 3), (15, 6), (21, 3), (21, 18), (15, 21), (9, 18), (3, 21))
    i.line((9, 3), (9, 18))
    i.line((15, 6), (15, 21))
    i.save('map')


def search():
    """A magnifying glass."""
    i = Icon()
    i.circle(11, 11, 7)
    i.line((16, 16), (21, 21))
    i.save('search')


def photo():
    """A camera."""
    i = Icon()
    i.rounded(2, 7, 22, 20, 2.5)
    i.line((7.5, 7), (9, 4), (15, 4), (16.5, 7))
    i.circle(12, 13.5, 3.5)
    i.save('photo')


def build():
    """A hammer."""
    i = Icon()
    i.shape((10.5, 7.5), (14, 4), (20.5, 10.5), (17, 14))
    i.line((13.75, 10.75), (4, 20.5))
    i.save('build')


def translate():
    """A glyph beside a letter A."""
    i = Icon()
    i.line((5, 8), (11, 14))
    i.line((4, 14), (10, 8), (12, 5))
    i.line((2, 5), (14, 5))
    i.line((7, 2), (8, 2))
    i.line((22, 22), (17, 12), (12, 22))
    i.line((14, 18), (20, 18))
    i.save('translate')


if __name__ == '__main__':
    for draw in (people, groups, radar, outfits, inventory, ao, poses, map_, search, photo, build, translate):
        draw()
