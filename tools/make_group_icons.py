"""Draws the Groups window icons: ui/groups/back.png (Lucide's chevron, white line art the interface tints),
ui/groups/fallback.png (the picture for a group with no insignia: three people, grey on a dark square) and
ui/dock/groups.png (three filled people at the dock's 18 pixels, beside people.png's two) and ui/groups/clip.png (a
paperclip, for notices with an attachment).
    python tools/make_group_icons.py
"""
import math
import os
from PIL import Image, ImageDraw

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'ui')
SS = 8


def people(d, u, fill=None, outline=None, width=0):
    # back two, then the front one over them; heads and rounded shoulders in a 24-unit grid
    def person(cx, head_y, r, shoulder_top, half):
        d.ellipse(((cx - r) * u, (head_y - r) * u, (cx + r) * u, (head_y + r) * u), fill=fill, outline=outline, width=width)
        d.rounded_rectangle(((cx - half) * u, shoulder_top * u, (cx + half) * u, 23 * u), radius=half * u * 0.9, fill=fill, outline=outline, width=width)
    person(5.5, 8, 2.6, 12.5, 4.2)
    person(18.5, 8, 2.6, 12.5, 4.2)
    if fill is not None:  # a gap around the front person so the three read apart
        d.ellipse(((12 - 4.4) * u, (9 - 4.4) * u, (12 + 4.4) * u, (9 + 4.4) * u), fill=0)
        d.rounded_rectangle(((12 - 6.6) * u, 13.4 * u, (12 + 6.6) * u, 25 * u), radius=6 * u, fill=0)
    person(12, 9, 3.2, 15, 5.2)


def white(alpha, size, path):
    alpha = alpha.resize((size, size), Image.LANCZOS)
    image = Image.new('RGBA', (size, size), (255, 255, 255, 0))
    image.putalpha(alpha)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    image.save(path)


def back():
    size = 48; u = size * SS / 24; w = round(2 * u)
    image = Image.new('L', (size * SS, size * SS), 0); d = ImageDraw.Draw(image)
    pts = [(15 * u, 18 * u), (9 * u, 12 * u), (15 * u, 6 * u)]
    d.line(pts, fill=255, width=w, joint='curve')
    for x, y in pts:
        d.ellipse((x - w / 2, y - w / 2, x + w / 2, y + w / 2), fill=255)
    white(image, size, os.path.join(ROOT, 'groups', 'back.png'))


def fallback():
    size = 64; big = size * SS; u = big / 24
    glyph = Image.new('L', (big, big), 0); d = ImageDraw.Draw(glyph)
    # the people sit in the middle 60% of the square
    inner = Image.new('L', (big, big), 0); people(ImageDraw.Draw(inner), u, fill=255)
    inner = inner.resize((int(big * 0.6),) * 2, Image.LANCZOS)
    glyph.paste(inner, (int(big * 0.2), int(big * 0.22)))
    image = Image.new('RGBA', (big, big), (46, 46, 46, 255))
    image.paste(Image.new('RGBA', (big, big), (138, 138, 138, 255)), (0, 0), glyph)
    image.resize((size, size), Image.LANCZOS).save(os.path.join(ROOT, 'groups', 'fallback.png'))


def dock():
    size = 18; big = 24 * SS; u = SS
    image = Image.new('L', (big, big), 0); people(ImageDraw.Draw(image), u, fill=255)
    white(image, size, os.path.join(ROOT, 'dock', 'groups.png'))


def clip():
    # an upright clip (outer left side, top bend, right side, bottom bend, inner side), then leaned over
    size = 32; u = size * SS / 24; w = round(1.9 * u)
    def arc(cx, cy, r, a0, a1, n=24):
        return [((cx + r * math.cos(math.radians(a0 + (a1 - a0) * i / n))) * u, (cy + r * math.sin(math.radians(a0 + (a1 - a0) * i / n))) * u) for i in range(n + 1)]
    pts = [(8 * u, 17 * u), (8 * u, 6 * u)] + arc(11, 6, 3, 180, 360) + [(14 * u, 18 * u)] + arc(12, 18, 2, 0, 180) + [(10 * u, 9 * u)]
    image = Image.new('L', (size * SS, size * SS), 0); d = ImageDraw.Draw(image)
    d.line(pts, fill=255, width=w, joint='curve')
    for x, y in (pts[0], pts[-1]):
        d.ellipse((x - w / 2, y - w / 2, x + w / 2, y + w / 2), fill=255)
    image = image.rotate(-40, resample=Image.BICUBIC, center=(11 * u, 12 * u))
    white(image, size, os.path.join(ROOT, 'groups', 'clip.png'))


if __name__ == '__main__':
    back(); fallback(); clip()  # dock/groups.png is now drawn by make_dock_icons.py
