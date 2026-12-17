"""Made-up account cards for looking at the login screen without the saved logins.

Writes %LOCALAPPDATA%/Prism/accounts-sample, which the viewer shows in place of the saved accounts after agent
control's dev_run login_sample (doc/mcp-server.md). An optional picture (a replay capture, say) becomes the second
card's last frame. Needs Pillow. Run with --remove to delete the folder again.
"""
import json
import math
import os
import random
import shutil
import sys
import time

from PIL import Image, ImageChops, ImageDraw, ImageFilter

ROOT = os.path.join(os.environ['LOCALAPPDATA'], 'Prism', 'accounts-sample')


def mix(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))


def landscape(seed, top, mid, low, sun, hills):
    """A 1280x720 sky with a sun and layered hills."""
    random.seed(seed)
    w, h = 1280, 720
    column = Image.new('RGB', (1, h))
    for y in range(h):
        t = y / (h - 1)
        column.putpixel((0, y), mix(top, mid, t / 0.62) if t < 0.62 else mix(mid, low, (t - 0.62) / 0.38))
    image = column.resize((w, h))
    glow = Image.new('RGB', (w, h), (0, 0, 0))
    draw = ImageDraw.Draw(glow)
    sx, sy = int(w * sun[0]), int(h * sun[1])
    for radius, strength in ((260, 50), (150, 90), (70, 170), (34, 255)):
        draw.ellipse((sx - radius, sy - radius, sx + radius, sy + radius), fill=tuple(c * strength // 255 for c in sun[2]))
    image = ImageChops.screen(image, glow.filter(ImageFilter.GaussianBlur(46)))
    draw = ImageDraw.Draw(image)
    for color, base, height in hills:
        phase = [random.uniform(0, 6.28) for _ in range(4)]
        points = [(0, h)]
        for x in range(0, w + 8, 8):
            y = base + height * (math.sin(x / 190 + phase[0]) * 0.5 + math.sin(x / 71 + phase[1]) * 0.28 +
                                 math.sin(x / 33 + phase[2]) * 0.12 + math.sin(x / 410 + phase[3]) * 0.6)
            points.append((x, int(h * y)))
        points.append((w, h))
        draw.polygon(points, fill=color)
    return image.filter(ImageFilter.GaussianBlur(0.6))


def portrait(back_a, back_b, skin, hair):
    """A 256x256 head and shoulders."""
    size = 256
    image = Image.new('RGB', (size, size))
    for y in range(size):
        for x in range(size):
            image.putpixel((x, y), mix(back_a, back_b, (x * 0.35 + y * 0.65) / size))
    draw = ImageDraw.Draw(image)
    draw.ellipse((38, 168, 218, 330), fill=hair)
    draw.ellipse((74, 44, 182, 176), fill=hair)
    draw.ellipse((84, 62, 172, 172), fill=skin)
    draw.rectangle((112, 160, 144, 196), fill=skin)
    draw.ellipse((52, 186, 204, 330), fill=mix(back_b, (20, 24, 30), 0.55))
    return image.filter(ImageFilter.GaussianBlur(1.1))


def frame(picture):
    """The middle of a picture at 16:9, as the viewer keeps a last frame."""
    w, h = picture.size
    if w * 9 > h * 16:
        crop = h * 16 // 9
        picture = picture.crop(((w - crop) // 2, 0, (w - crop) // 2 + crop, h))
    else:
        crop = w * 9 // 16
        picture = picture.crop((0, (h - crop) // 2, w, (h - crop) // 2 + crop))
    return picture.resize((1280, 720), Image.LANCZOS)


def main():
    if '--remove' in sys.argv[1:]:
        shutil.rmtree(ROOT, ignore_errors=True)
        print('removed', ROOT)
        return
    pictures = [arg for arg in sys.argv[1:] if not arg.startswith('--')]
    now = int(time.time())
    cards = [
        dict(account='sample wren', name='Sample Wren', region='Juniper Hollow', parcel='The Overlook', seen=now - 2 * 3600 - 400, x=128, y=96, z=42,
             preview=landscape(3, (24, 30, 66), (214, 120, 96), (250, 190, 120), (0.68, 0.56, (255, 214, 160)),
                               [((92, 62, 92), 0.66, 0.05), ((58, 40, 70), 0.74, 0.06), ((30, 24, 44), 0.84, 0.07), ((14, 12, 22), 0.94, 0.05)]),
             avatar=portrait((60, 40, 90), (220, 120, 100), (236, 196, 170), (60, 34, 30))),
        dict(account='sample quill', name='Sample Quill', region='Calder Reach', parcel='', seen=now - 3 * 86400 - 5000, x=40, y=210, z=23,
             preview=landscape(9, (8, 30, 52), (40, 120, 140), (150, 214, 200), (0.3, 0.3, (220, 255, 250)),
                               [((30, 92, 100), 0.6, 0.07), ((18, 66, 78), 0.72, 0.08), ((10, 40, 52), 0.85, 0.06), ((6, 22, 30), 0.95, 0.04)]),
             avatar=portrait((10, 60, 70), (90, 190, 170), (150, 110, 90), (20, 20, 26))),
        # Never been in world with this viewer: no picture, no place.
        dict(account='samplepip resident', name='SamplePip', region='', parcel='', seen=0, x=0, y=0, z=0, preview=None, avatar=None),
    ]
    if pictures:
        cards[1]['preview'] = Image.open(pictures[0]).convert('RGB')
    shutil.rmtree(ROOT, ignore_errors=True)
    for card in cards:
        folder = os.path.join(ROOT, card['account'].replace(' ', '.'))
        os.makedirs(folder)
        saved = {key: card[key] for key in ('account', 'name', 'region', 'parcel', 'x', 'y', 'z', 'seen')}
        saved['profile_image'] = ''
        with open(os.path.join(folder, 'card.json'), 'w', newline='\n') as output:
            json.dump(saved, output, indent=2)
        if card['preview']:
            frame(card['preview']).save(os.path.join(folder, 'preview.jpg'), quality=88)
        if card['avatar']:
            card['avatar'].save(os.path.join(folder, 'avatar.png'))
    print('written', ROOT)


if __name__ == '__main__':
    main()
