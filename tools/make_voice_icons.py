"""Draws the voice indicator images in ui/: a dot, and the arcs ("waves") that light beside it as someone speaks.

White on transparent; the interface tints them (image-color) green, or red while the microphone clips.
    python tools/make_voice_icons.py
"""
import math, os, struct, zlib

UI = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'ui')
SCALE = 4  # pixels per dp-sized unit, so the images stay sharp at high DPI


def png(path, width, height, alpha):
    rows = b''.join(b'\0' + b''.join(struct.pack('4B', 255, 255, 255, alpha(x, y)) for x in range(width)) for y in range(height))
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 6, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(rows, 9)) + chunk(b'IEND', b''))


def coverage(distance):
    """Antialiased coverage of a pixel whose centre lies `distance` pixels outside a shape's edge."""
    return int(round(255 * min(1.0, max(0.0, 0.5 - distance))))


def arc_distance(px, py, cx, cy, radius, half_span, stroke, sides):
    """Distance in pixels from a point to arcs about (cx, cy), opening left and/or right, with round ends."""
    best = 1e9
    for side in sides:  # +1 right, -1 left
        dx, dy = (px - cx) * side, py - cy
        angle = math.atan2(dy, dx)
        if abs(angle) <= half_span:
            d = abs(math.hypot(dx, dy) - radius)
        else:
            end = math.copysign(half_span, angle)
            d = math.hypot(dx - radius * math.cos(end), dy - radius * math.sin(end))
        best = min(best, d - stroke / 2)
    return best


def sample(f, x, y):
    """Coverage at a pixel from 4x4 subsamples, for clean edges on thin strokes."""
    total = 0
    for i in range(4):
        for j in range(4):
            total += 1 if f(x + (i + .5) / 4, y + (j + .5) / 4) <= 0 else 0
    return int(round(255 * total / 16))


def main():
    # Nameplate: 72 x 30 units, the dot in the middle and three waves on each side.
    w, h, c = 72 * SCALE, 30 * SCALE, (36 * SCALE, 15 * SCALE)
    png(os.path.join(UI, 'voice-dot.png'), w, h,
        lambda x, y: sample(lambda u, v: math.hypot(u - c[0], v - c[1]) - 4.5 * SCALE, x, y))
    for i, radius in enumerate((10, 16, 22), 1):
        png(os.path.join(UI, f'voice-wave-{i}.png'), w, h,
            lambda x, y, r=radius: sample(lambda u, v: arc_distance(u, v, c[0], c[1], r * SCALE, math.radians(38), 2.6 * SCALE, (1, -1)), x, y))
    # Chat bar: 40 x 26 units, waves to the right of the microphone, centred on it (9, 13).
    w, h, c = 40 * SCALE, 26 * SCALE, (9 * SCALE, 13 * SCALE)
    for i, radius in enumerate((12, 16.5, 21), 1):
        png(os.path.join(UI, f'voice-wave-right-{i}.png'), w, h,
            lambda x, y, r=radius: sample(lambda u, v: arc_distance(u, v, c[0], c[1], r * SCALE, math.radians(34), 2.2 * SCALE, (1,)), x, y))


if __name__ == '__main__':
    main()
