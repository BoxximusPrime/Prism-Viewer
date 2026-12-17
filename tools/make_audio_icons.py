"""Draws ui/audio/mixer.png: three faders, each with its knob at a different height (the top bar's way into the audio
settings). White line art on transparent in the 24-unit grid and 2-unit stroke of the Lucide icons used elsewhere; the
interface tints it (image-color).
    python tools/make_audio_icons.py
"""
import os
from PIL import Image, ImageDraw

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'ui', 'audio')
SIZE, SS = 48, 8
U = SIZE * SS / 24
W = round(2 * U)


def mixer():
    image = Image.new('L', (SIZE * SS, SIZE * SS), 0)
    d = ImageDraw.Draw(image)

    def line(x0, y0, x1, y1):
        d.line([(x0 * U, y0 * U), (x1 * U, y1 * U)], fill=255, width=W)
        for x, y in ((x0, y0), (x1, y1)):
            d.ellipse((x * U - W / 2, y * U - W / 2, x * U + W / 2, y * U + W / 2), fill=255)

    for x, knob in ((5, 14), (12, 8), (19, 16)):
        line(x, 3, x, knob - 2)
        line(x, knob + 2, x, 21)
        line(x - 2.6, knob, x + 2.6, knob)
    os.makedirs(OUT, exist_ok=True)
    white = Image.new('RGBA', (SIZE, SIZE), (255, 255, 255, 0))
    white.putalpha(image.resize((SIZE, SIZE), Image.LANCZOS))
    white.save(os.path.join(OUT, 'mixer.png'))


if __name__ == '__main__':
    mixer()
