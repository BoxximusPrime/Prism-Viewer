"""Draws the friend rights icons in ui/friends/: an eye (sees you online), a map pin (finds you on the map) and a pencil
(edits your objects), and a person for the profile button. White line art on transparent, in the 24-unit grid and 2-unit stroke of the Lucide icons the
interface uses elsewhere; the interface tints them (image-color).
    python tools/make_friend_icons.py
"""
import math, os
from PIL import Image, ImageDraw

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'ui', 'friends')
SIZE, SS = 48, 8  # final pixels, supersampling
U = SIZE * SS / 24  # pixels per grid unit
W = round(2 * U)  # stroke


def canvas():
    image = Image.new('L', (SIZE * SS, SIZE * SS), 0)
    return image, ImageDraw.Draw(image)


def pt(x, y):
    return (x * U, y * U)


def line(d, points, closed=False):
    pts = [pt(*p) for p in points] + ([pt(*points[0])] if closed else [])
    d.line(pts, fill=255, width=W, joint='curve')
    for p in pts:
        d.ellipse((p[0] - W / 2, p[1] - W / 2, p[0] + W / 2, p[1] + W / 2), fill=255)


def circle(d, cx, cy, r):
    d.ellipse((*pt(cx - r, cy - r), *pt(cx + r, cy + r)), outline=255, width=W)


def save(image, name):
    os.makedirs(OUT, exist_ok=True)
    alpha = image.resize((SIZE, SIZE), Image.LANCZOS)
    white = Image.new('RGBA', (SIZE, SIZE), (255, 255, 255, 0))
    white.putalpha(alpha)
    white.save(os.path.join(OUT, name))


def eye():
    image, d = canvas()
    # the lids: two arcs meeting at the corners
    top = [(2 + 20 * i / 40, 12 - 7.2 * math.sin(math.pi * i / 40)) for i in range(41)]
    bottom = [(2 + 20 * i / 40, 12 + 7.2 * math.sin(math.pi * i / 40)) for i in range(41)]
    line(d, top); line(d, bottom)
    circle(d, 12, 12, 3)
    save(image, 'eye.png')


def map_pin():
    image, d = canvas()
    # a drop: the circle's upper arc, then the sides meeting in the point below
    cx, cy, r = 12, 10, 8
    arc = [(cx + r * math.cos(a), cy + r * math.sin(a)) for a in [math.radians(150 + 240 * i / 48) for i in range(49)]]
    line(d, [(12, 22)] + arc[::-1][::-1] + [(12, 22)])
    circle(d, 12, 10, 3)
    save(image, 'map-pin.png')


def pencil():
    image, d = canvas()
    # the body along the diagonal, its tip at the lower left, and the band near the top
    a, b = (19.5, 4.5), (5, 19)
    n = (math.cos(math.radians(45)), math.sin(math.radians(45)))  # across the body
    h = 2.2
    corners = [(a[0] + n[0] * h, a[1] + n[1] * h), (b[0] + n[0] * h, b[1] + n[1] * h), (3, 21),
               (b[0] - n[0] * h, b[1] - n[1] * h), (a[0] - n[0] * h, a[1] - n[1] * h)]
    line(d, corners + [(a[0] + n[0] * h, a[1] + n[1] * h)])
    band = (16.2, 7.8)
    line(d, [(band[0] + n[0] * h, band[1] + n[1] * h), (band[0] - n[0] * h, band[1] - n[1] * h)])
    save(image, 'pencil.png')


def person():
    image, d = canvas()
    # a head over rounded shoulders, as Lucide's user icon
    circle(d, 12, 7, 4)
    shoulders = [(19, 21), (19, 19)] + [(15 + 4 * math.cos(math.radians(90 * i / 12)), 19 - 4 * math.sin(math.radians(90 * i / 12))) for i in range(13)]
    shoulders += [(9 - 4 * math.sin(math.radians(90 * i / 12)), 15 + 4 * (1 - math.cos(math.radians(90 * i / 12)))) for i in range(13)] + [(5, 21)]
    line(d, shoulders)
    save(image, 'person.png')


if __name__ == '__main__':
    eye(); map_pin(); pencil(); person()
