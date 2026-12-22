"""Writes the sky's stand-in textures for the offline test scenes: python tools/sky_textures.py [folder]

Offline there is no asset server, so a sky that names a sun, moon, star or cloud texture would draw none. The viewer looks
in data/scenes/textures/<asset id>.tga instead (src/test_scenes.cpp). These are drawn here under the ids of Second Life's
default sky, and are not its pictures. Needs numpy: uv run --no-project --with numpy python tools/sky_textures.py
"""
import struct, sys
from pathlib import Path
import numpy as np

SUNS = "cce0f112-878f-4586-a2e2-a8f104bba271", "32bfbcea-24b1-fb9d-1ef9-48a28a63730f"
MOON = "d07f6eed-b96a-47cd-b51d-400ad4a1c428"
STAR = "3c59f7fe-9dc8-47f9-8aaf-a9dd1fbc3bef"
CLOUDS = "1dc1368f-e8fe-f02d-a08d-9d9f11c1af6b"


def smooth(a, b, v):
    t = np.clip((v - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def radius(n):
    y, x = np.mgrid[0:n, 0:n]
    return np.hypot((x + .5) / n * 2 - 1, (y + .5) / n * 2 - 1)


def noise(n, seed, power, first=1, knee=0):
    """Tiling noise around 0, spread 1: its waves fall off as `power` of how many fit across, past `knee` of them."""
    y, x = np.meshgrid(np.fft.fftfreq(n, 1 / n), np.fft.fftfreq(n, 1 / n), indexing="ij")
    waves = np.hypot(x, y)
    height = np.where(waves >= first, 1 / (1 + (waves / knee) ** power if knee else np.maximum(waves, 1) ** power), 0)
    field = np.fft.ifft2(np.fft.fft2(np.random.default_rng(seed).standard_normal((n, n))) * height).real
    return field / field.std()


def sun(n=128):
    r, a = radius(n), np.zeros((n, n, 4))
    edge = smooth(.30, .62, r)
    a[..., 0], a[..., 1], a[..., 2] = 255, 252 - 10 * edge, 240 - 50 * edge
    a[..., 3] = 255 * np.maximum(1 - smooth(.46, .54, r), .45 * (1 - smooth(.45, 1, r)) ** 2)
    return a


def moon(n=256):
    r, a = radius(n), np.zeros((n, n, 4))
    seas = smooth(-.1, .7, noise(n, 5, 2.2, 2))
    a[..., :3] = (185 - 85 * seas + 9 * noise(n, 6, 1.1, 6))[..., None]
    a[..., 3] = 255 * (1 - smooth(.93, .945, r))
    return a


def star(n=64):
    a = np.full((n, n, 4), 255.)
    a[..., 3] = 254 * (1 - smooth(0, 1, radius(n))) ** 1.5
    return a


def clouds(n=256):
    a = np.full((n, n, 4), 255.)
    a[..., :3] = (255 * (.453 + .17 * noise(n, 11, 2.2, knee=3)))[..., None]
    return a


def main():
    folder = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent.parent / "data/scenes/textures"
    folder.mkdir(parents=True, exist_ok=True)
    for name, a in [*((s, sun()) for s in SUNS), (MOON, moon()), (STAR, star()), (CLOUDS, clouds())]:
        h, w = a.shape[:2]
        header = struct.pack("<3B5x4H2B", 0, 0, 2, 0, 0, w, h, 32, 0x28)
        (folder / f"{name}.tga").write_bytes(header + np.clip(a.round(), 0, 255)[..., [2, 1, 0, 3]].astype("uint8").tobytes())


main()
