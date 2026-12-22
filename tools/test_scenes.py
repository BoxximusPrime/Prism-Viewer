#!/usr/bin/env python3
"""Writes the test scenes (doc/test-scenes.md) to data/scenes/: offline worlds of flat-coloured prims and terrain that
show one rendering feature at a time. Each scene is a replay the viewer reads (<name>.events, the format
src/world_replay.cpp loads) and its views (<name>.json: where to stand and look, for the Dev menu's Test scenes window
and the Prism MCP server's scene tools). Run it after changing a scene, then open the scene with
`prism.exe --test-scene <name>`:

    python tools/test_scenes.py            # every scene
    python tools/test_scenes.py shadows    # one

Coordinates are Second Life region metres: x east, y north, z up. Terrain is a height map of 16 m patches, up to
512 m a side. Colours are sRGB 0-255. A face's texture is none (its colour alone); terrain layers are textures named
by colour (a replay pseudonym 0xC0RRGGBB, src/test_scenes.h).
"""
import json, math, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "data" / "scenes"

# Flat colours, picked to stay apart under any light.
WHITE, LIGHT, GREY, DARK, BLACK = (235, 235, 232), (200, 200, 196), (150, 150, 148), (70, 70, 72), (28, 28, 30)
RED, ORANGE, YELLOW, GREEN = (205, 45, 40), (235, 130, 30), (232, 200, 40), (60, 170, 75)
CYAN, BLUE, PURPLE, BROWN = (40, 185, 200), (45, 90, 210), (140, 70, 195), (115, 80, 50)

# Prim shapes as the protocol gives them: path curve, profile curve, path scale x and y (100 is 1.0).
SHAPES = {"box": (16, 1, 100, 100), "cylinder": (16, 0, 100, 100), "prism": (16, 3, 100, 100), "cone": (16, 0, 200, 200),
          "sphere": (32, 5, 100, 100), "torus": (32, 0, 100, 175)}


def quat(axis, degrees):
    """A rotation about axis "x", "y" or "z" (right-handed), as x, y, z, w."""
    half = math.radians(degrees) / 2
    s, c = math.sin(half), math.cos(half)
    return {"x": (s, 0, 0, c), "y": (0, s, 0, c), "z": (0, 0, s, c)}[axis]


def qmul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz)


def colour_texture(rgb):
    return 0xC0000000 | (rgb[0] << 16) | (rgb[1] << 8) | rgb[2]


def g(x):
    return f"{x:.6g}"


class Scene:
    def __init__(self, name, title, order, size=256):
        self.name, self.title, self.order, self.size = name, title, order, size
        self.height = lambda x, y: 20.0
        self.layers = [LIGHT] * 4            # terrain colours, low to high
        self.start, self.range = 10.0, 60.0  # where the layers begin and how far they reach (terrain_composition)
        # Water height. The viewer draws the sky with the water, so a scene without any had a flat blue-grey one at
        # every hour; by default it lies 20 m under the ground, where only the horizon past the edge shows it.
        self.water = 0.0
        self.prims, self.views = [], []
        self.day_position, self.sun, self.settings = None, None, {}

    def prim(self, shape, position, size, colour, rotation=(0, 0, 0, 1), *, alpha=255, fullbright=False, glow=0.0,
             shiny=0, light=None):
        """light: (rgb, intensity 0-1, radius m, falloff). Sizes under 1 mm, which the viewer refuses, become 1 mm (so the
        finest slats of the nearest charts are wider than their scale asks; Second Life's own floor is 1 cm)."""
        size = tuple(max(v, 0.001) for v in size)
        self.prims.append((shape, position, size, colour, rotation, alpha, fullbright, glow, shiny, light))

    def box(self, centre, size, colour, rotation=(0, 0, 0, 1), **face):
        self.prim("box", centre, size, colour, rotation, **face)

    def view(self, name, label, position, look_at, note="", fov=None, settings=None):
        entry = {"name": name, "label": label, "position": [round(v, 3) for v in position],
                 "look_at": [round(v, 3) for v in look_at]}
        if fov:
            entry["fov"] = fov
        if settings:
            entry["settings"] = settings
        if note:
            entry["note"] = note
        self.views.append(entry)

    def ground(self, x, y):
        return self.height(x, y)

    def write(self, folder: Path):
        lines, sequence = ["PRISM_WORLD 13 42", "# Written by tools/test_scenes.py; edit the scene there, not here."], 0

        def add(kind, rest):
            nonlocal sequence
            sequence += 1
            lines.append(f"{kind} {sequence} 0 {rest}")

        first = self.views[0]
        p, at = first["position"], first["look_at"]
        d = [at[i] - p[i] for i in range(3)]
        length = math.sqrt(sum(v * v for v in d))
        # The camera stands 2 m above the replay's agent (WorldScene's camera change).
        add("camera", f"{g(p[0])} {g(p[1])} {g(p[2] - 2)} {g(d[0] / length)} {g(d[1] / length)} {g(d[2] / length)} 0")
        textures = " ".join(str(colour_texture(c)) for c in self.layers)
        add("terrain", f"{1 if self.water is not None else 0} {g(self.water or 0)} {textures} " +
            " ".join([g(self.start)] * 4) + " " + " ".join([g(self.range)] * 4))
        patches = self.size // 16
        for px in range(patches):
            for py in range(patches):
                heights = [g(round(self.height(px * 16 + i, py * 16 + j), 3)) for j in range(16) for i in range(16)]
                add("land", f"{(px << 5) | py} " + " ".join(heights))
        for index, (shape, position, size, colour, rotation, alpha, fullbright, glow, shiny, light) in enumerate(self.prims):
            local = 100 + index
            path, profile, sx, sy = SHAPES[shape]
            length = math.sqrt(sum(v * v for v in rotation))
            q = [v / length for v in rotation]
            bump = (0x20 if fullbright else 0) | (shiny << 6)
            face = f"0 0 {colour[0]} {colour[1]} {colour[2]} {alpha} 1 1 0 0 0 {bump} 0 {int(round(glow * 255))}"
            shape_values = f"{path} {profile} 0 0 {sx} {sy} 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0"
            light_values = "0"
            if light:
                rgb, intensity, radius, falloff = light
                light_values = f"1 {rgb[0]} {rgb[1]} {rgb[2]} {int(round(intensity * 255))} {g(radius)} 0 {g(falloff)}"
            add("full", f"{local} {local} 0 9 3 {g(position[0])} {g(position[1])} {g(position[2])} "
                        f"{g(q[0])} {g(q[1])} {g(q[2])} {g(q[3])} {g(size[0])} {g(size[1])} {g(size[2])} {shape_values} 0 "
                        f"2 {face} 0 0 {light_values} 0 0 0 0")
        folder.mkdir(parents=True, exist_ok=True)
        (folder / f"{self.name}.events").write_bytes(("\n".join(lines) + "\n").encode())
        meta = {"title": self.title, "order": self.order, "events": f"{self.name}.events", "size": self.size,
                "water": self.water, "views": self.views}
        if self.day_position is not None:
            meta["day_position"] = self.day_position
        if self.sun:
            meta["sun"] = list(self.sun)
        if self.settings:
            meta["settings"] = self.settings
        meta["prims"] = len(self.prims)
        (folder / f"{self.name}.json").write_bytes((json.dumps(meta, indent=1) + "\n").encode())
        return len(self.prims), len(lines)


def smoothstep(a, b, x):
    t = min(max((x - a) / (b - a), 0.0), 1.0)
    return t * t * (3 - 2 * t)


# Seven-segment numerals, for labels any picture can read.
SEGMENTS = {"0": "abcdef", "1": "bc", "2": "abged", "3": "abgcd", "4": "fgbc", "5": "afgcd", "6": "afgedc", "7": "abc",
            "8": "abcdefg", "9": "abcdfg"}


def numeral(scene, text, centre, height, colour):
    """Digits standing upright in the x-z plane, centred on `centre` (x, y, z of the middle), read from the south."""
    w, t = 0.55 * height, 0.13 * height
    gap = 0.3 * height
    widths = [0.25 * height if c == "." else w for c in text]
    total = sum(widths) + gap * (len(text) - 1)
    x = centre[0] - total / 2
    y, z0 = centre[1], centre[2] - height / 2
    for c, cw in zip(text, widths):
        if c == ".":
            scene.box((x + cw / 2, y, z0 + t / 2), (t, t, t), colour)
        else:
            parts = {"a": (x + w / 2, z0 + height - t / 2, w, t), "d": (x + w / 2, z0 + t / 2, w, t),
                     "g": (x + w / 2, z0 + height / 2, w, t),
                     "f": (x + t / 2, z0 + height * 0.75, t, height / 2), "e": (x + t / 2, z0 + height * 0.25, t, height / 2),
                     "b": (x + w - t / 2, z0 + height * 0.75, t, height / 2), "c": (x + w - t / 2, z0 + height * 0.25, t, height / 2)}
            for s in SEGMENTS[c]:
                px, pz, sx, sz = parts[s]
                scene.box((px, y, pz), (sx, t, sz), colour)
        x += cw + gap


# --- Shadows ----------------------------------------------------------------------------------------------------------
# Where the sun's maps reach from the eye (src/shadows.h, shadow_settings.h): the detail map to 1.5 m, cascade 0 to
# 16 m, cascade 1 (the middle ring when cached) to 64 m, then rings to 128 and 256 m, and nothing past the shadow distance.
ZONES = [(1.5, CYAN, "detail"), (16, RED, "cascade 0"), (64, ORANGE, "cascade 1"), (128, YELLOW, "ring 1"),
         (256, GREEN, "ring 2"), (1e9, GREY, "unshadowed")]


def zone(distance):
    for reach, colour, name in ZONES:
        if distance <= reach:
            return colour, name


def chart(scene, centre_x, centre_y, ground, eye, distance):
    """A shadow resolution chart scaled with its distance from the station, so that a renderer whose shadow texels grew
    in step with distance would draw every chart alike: a light screen facing south with an awning of slats along its
    top (five groups of three, each group twice as wide as the last), whose shadows fall down the screen as stripes;
    cubes and a post touching the screen, whose shadows must meet them; and a ball held off it. A band along its foot
    names the map expected to shade it, and its distance stands above it."""
    u = distance / 10
    width, height, thick = 1.6 * u, 1.0 * u, 0.04 * u
    bottom = max(ground, eye - height / 2)
    face_y = centre_y - thick / 2  # the screen's south face
    colour, _ = zone(distance)
    scene.box((centre_x, centre_y, bottom + height / 2), (width, thick, height), LIGHT)
    scene.box((centre_x, face_y - 0.02 * u, bottom + 0.03 * u), (width, 0.04 * u, 0.06 * u), colour)
    if bottom > ground + 0.01:
        scene.box((centre_x, centre_y + thick, (ground + bottom) / 2), (0.04 * u, 0.04 * u, bottom - ground), DARK)
    # The awning: slats running south from the top edge.
    slat_length, slat_thick = 0.5 * u, 0.02 * u
    top = bottom + height
    for k, w in enumerate([0.0025, 0.005, 0.01, 0.02, 0.04]):
        group_x = centre_x + (k - 2) * 0.3 * u
        for s in (-2, 0, 2):
            scene.box((group_x + s * w * u, face_y - slat_length / 2, top - slat_thick / 2), (w * u, slat_length, slat_thick), DARK)
    scene.box((centre_x, face_y - slat_length - 0.01 * u, top - slat_thick / 2), (width * 0.86, 0.02 * u, slat_thick), DARK)
    # Touching the screen: cubes and a post (no gap may open between them and their shadows), and a ball held off it.
    for k, size in enumerate([0.04, 0.08, 0.16]):
        scene.box((centre_x - 0.62 * u + k * 0.2 * u, face_y - size * u / 2, bottom + 0.2 * u), (size * u, size * u, size * u), BLUE)
    scene.box((centre_x + 0.1 * u, face_y - 0.015 * u, bottom + 0.27 * u), (0.03 * u, 0.03 * u, 0.3 * u), BLUE)
    scene.prim("sphere", (centre_x + 0.45 * u, face_y - 0.25 * u, bottom + 0.3 * u), (0.2 * u, 0.2 * u, 0.2 * u), WHITE)
    label = f"{distance:g}"
    numeral(scene, label, (centre_x, centre_y, top + 0.16 * u), 0.18 * u, BLACK)


def shadows():
    s = Scene("shadows", "Shadows", 1, 512)
    s.layers = [(176, 174, 168)] * 4
    s.day_position, s.sun = 0.5, (170, 40)

    def height(x, y):
        hills = (7 * math.sin(x * 2 * math.pi / 64) * math.sin(y * 2 * math.pi / 48) + 4 * math.sin((x + y) * 2 * math.pi / 90)
                 + 3 * math.cos(x * 2 * math.pi / 37 - y * 2 * math.pi / 53) + 9)
        return 20 + smoothstep(330, 372, x) * hills
    s.height = height

    # The gallery: a chart at each distance from the station, spread across the view nearest first, left to right.
    station = (150, 20, 23)
    eye = station[2]
    s.view("station", "Station", station, (150, 60, 23), "every chart from where its distance is true: each should look the same")
    gallery = list(zip([2.5, 5, 10, 22, 45, 90, 180, 320], [-40 + k * 80 / 7 for k in range(8)]))
    for distance, bearing in gallery:
        x = station[0] + distance * math.sin(math.radians(bearing))
        y = station[1] + distance * math.cos(math.radians(bearing))
        chart(s, x, y, 20, eye, distance)
    # The detail map's chart, low in the middle.
    chart(s, station[0], station[1] + 1.2, 20, eye - 0.55, 1.2)
    for distance, bearing in gallery:
        x = station[0] + distance * math.sin(math.radians(bearing))
        y = station[1] + distance * math.cos(math.radians(bearing))
        bottom = max(20, eye - distance / 20)
        # Charts are alike at any distance, so one narrow lens frames each the same.
        s.view(f"chart-{distance:g}", f"{distance:g} m", station, (x, y, bottom + distance / 20),
               f"the {zone(distance)[1]} chart through a narrow lens, from the station", fov=8)
    detail_centre = (station[0], station[1] + 1.2, eye - 0.55)
    s.view("detail", "1.2 m", station, detail_centre, "the detail map's chart through a narrow lens, from the station", fov=8)

    # Posts every 4 m north to 300 m, west of the gallery, on bands coloured by the map expected to shade them from
    # the posts view's eye at the row's start.
    row = (110, 20)
    for k in range(1, 76):
        s.box((row[0], row[1] + 4 * k, 21.25), (0.12, 0.12, 2.5), DARK)
    edge = 0.0
    for reach, colour, _ in ZONES:
        end = min(reach, 300)
        if end > edge:
            s.box((row[0] + 0.9, row[1] + (edge + end) / 2, 20.01), (1.2, end - edge, 0.02), colour)
        edge = end
        if edge >= 300:
            break
    s.view("posts", "Posts", (row[0] - 1.5, row[1], 23), (row[0], row[1] + 60, 20), "post shadows across each band's edge")

    # The lab, south-west of the station: acne, terminators and leaks.
    lab = (70, 40)
    # Walls turned in 15 degree steps, so one of them always takes the sun at a grazing angle.
    for k in range(12):
        angle = k * 15
        cx = lab[0] - 20 + (k % 6) * 6
        cy = lab[1] + 10 + (k // 6) * 7
        s.box((cx, cy, 21.5), (4, 0.15, 3), WHITE, quat("z", angle))
    # Ramps tilted from flat to upright, facing away from the sun.
    for k in range(7):
        tilt = k * 15
        s.box((lab[0] + 18, lab[1] - 10 + k * 5, 20 + 1.6 * math.sin(math.radians(tilt)) + 0.1), (3, 3.2, 0.1), WHITE, quat("x", tilt))
    # Balls and lying cylinders on the ground: terminators and contact.
    for k, r in enumerate([0.125, 0.25, 0.5, 1.0, 2.0]):
        s.prim("sphere", (lab[0] - 20 + k * 5, lab[1] - 8, 20 + r), (2 * r, 2 * r, 2 * r), WHITE)
        s.prim("cylinder", (lab[0] - 20 + k * 5, lab[1] - 16, 20 + r), (2 * r, 2 * r, 3), WHITE, quat("y", 90))
    s.prim("torus", (lab[0] + 6, lab[1] - 16, 21.0), (2.5, 2.5, 2.5), WHITE, quat("x", 90))
    # Two closed sheds, 5 cm and 1 cm walls, doors facing away from the sun: inside, light is a leak.
    for k, wall in enumerate([0.05, 0.01]):
        hx, hy = lab[0] - 18 + k * 12, lab[1] + 30
        w, d, h = 5, 5, 3
        s.box((hx, hy, 20 + wall / 2), (w, d, wall), LIGHT)
        s.box((hx, hy, 20 + h), (w + wall, d + wall, wall), LIGHT)
        s.box((hx - w / 2, hy, 20 + h / 2), (wall, d, h), LIGHT)
        s.box((hx + w / 2, hy, 20 + h / 2), (wall, d, h), LIGHT)
        s.box((hx, hy - d / 2, 20 + h / 2), (w, wall, h), LIGHT)
        s.box((hx - 1.5, hy + d / 2, 20 + h / 2), (2, wall, h), LIGHT)
        s.box((hx + 1.5, hy + d / 2, 20 + h / 2), (2, wall, h), LIGHT)
        s.box((hx, hy + d / 2, 20 + h - 0.4), (1, wall, 0.8), LIGHT)
        s.box((hx, hy - 0.5, 20.4), (0.8, 0.8, 0.8), RED)
    # A thin table top and a picket fence.
    s.box((lab[0] + 6, lab[1] + 8, 21.2), (4, 4, 0.02), WHITE)
    for cx in (-1.9, 1.9):
        for cy in (-1.9, 1.9):
            s.box((lab[0] + 6 + cx, lab[1] + 8 + cy, 20.6), (0.06, 0.06, 1.2), DARK)
    for k in range(40):
        s.box((lab[0] - 22 + k * 0.25, lab[1] - 26, 20.6), (0.025, 0.025, 1.2), DARK)
    s.box((lab[0] - 17.1, lab[1] - 26, 21.1), (10, 0.03, 0.05), DARK)
    s.view("lab", "Lab", (lab[0] - 4, lab[1] - 34, 27), (lab[0] - 4, lab[1] + 2, 20), "acne on turned walls and ramps, terminators on balls")
    s.view("sheds", "Sheds", (lab[0] - 12, lab[1] + 42, 22.2), (lab[0] - 12, lab[1] + 28, 21), "inside both sheds should be dark")
    # A bench within arm's reach, for the detail map: fine rods, a small ring and stacked blocks.
    bench = (lab[0] + 10, lab[1] - 30)
    s.box((bench[0], bench[1], 20.75), (1.2, 0.6, 0.04), LIGHT)
    for cx in (-0.55, 0.55):
        for cy in (-0.25, 0.25):
            s.box((bench[0] + cx, bench[1] + cy, 20.37), (0.04, 0.04, 0.74), DARK)
    for k, w in enumerate([0.003, 0.005, 0.01, 0.02]):
        for j in range(3):
            s.box((bench[0] - 0.45 + k * 0.12 + j * 3 * w, bench[1] - 0.1, 20.85), (w, w, 0.16), DARK)
    s.prim("torus", (bench[0] + 0.15, bench[1], 20.8), (0.08, 0.08, 0.08), RED, quat("x", 90))
    for k, size in enumerate([0.06, 0.04, 0.02]):
        s.box((bench[0] + 0.35, bench[1] + 0.05, 20.77 + sum([0.06, 0.04, 0.02][:k]) + size / 2), (size, size, size), BLUE)
    s.view("bench", "Bench", (bench[0], bench[1] - 0.7, 21.25), (bench[0], bench[1], 20.8), "the detail map within 1.5 m")

    # The hills, east: poles every 8 m planted in slopes of every steepness, blocks lying on them.
    for i in range(12):
        for j in range(12):
            x, y = 372 + i * 8, 150 + j * 8
            z = height(x, y)
            s.box((x, y, z + 1.5), (0.25, 0.25, 4), DARK)
    for k in range(8):
        x, y = 380 + k * 10, 140
        z = height(x, y)
        dzdx = (height(x + 0.5, y) - height(x - 0.5, y))
        dzdy = (height(x, y + 0.5) - height(x, y - 0.5))
        rotation = qmul(quat("y", -math.degrees(math.atan(dzdx))), quat("x", math.degrees(math.atan(dzdy))))
        s.box((x, y, z + 0.5), (1, 1, 1), RED, rotation)
    s.view("hills", "Hills", (365, 128, height(365, 128) + 6), (410, 190, height(410, 190)), "pole shadows should start at each pole's foot")
    s.view("hills-grazing", "Hills, low sun", (365, 128, height(365, 128) + 6), (410, 190, height(410, 190)),
           "the sun 15 degrees up, from the side", settings={"graphics.sun_heading": 130, "graphics.sun_elevation": 15})
    s.view("overview", "Overview", (150, -60, 120), (200, 150, 20), "the whole range from above")
    s.settings = {"graphics.draw_distance": 512}
    return s


# --- Lighting (ambient occlusion and bounced light) --------------------------------------------------------------------
def lighting():
    s = Scene("lighting", "Lighting", 2, 256)
    s.layers = [(190, 190, 186)] * 4
    s.day_position, s.sun = 0.5, (100, 35)

    # A Cornell box opening east, toward the sun, which lights its floor and back wall: the red and green walls are lit
    # only by what bounces.
    cx, cy, w, d, h, t = 128.0, 96.0, 8.0, 8.0, 6.0, 0.2
    west = cx - d / 2  # the back wall; the box opens toward +x (east)
    s.box((cx, cy, 20 + t / 2), (d, w, t), WHITE)                       # floor
    s.box((west - t / 2, cy, 20 + h / 2), (t, w + 2 * t, h), WHITE)     # back (west)
    s.box((cx, cy - w / 2 - t / 2, 20 + h / 2), (d, t, h), RED)         # left from the opening (south)
    s.box((cx, cy + w / 2 + t / 2, 20 + h / 2), (d, t, h), GREEN)       # right (north)
    s.box((cx - t / 2, cy, 20 + h + t / 2), (d + t, w + 2 * t, t), WHITE)  # roof
    s.box((cx - 1.2, cy + 1.5, 20 + t + 1.5), (1.6, 1.6, 3), WHITE, quat("z", 18))
    s.box((cx + 0.8, cy - 1.6, 20 + t + 0.8), (1.6, 1.6, 1.6), WHITE, quat("z", -16))
    s.prim("sphere", (cx + 1.6, cy + 2.2, 20 + t + 0.6), (1.2, 1.2, 1.2), WHITE)
    s.view("cornell", "Cornell box", (cx + 13, cy, 23.5), (cx - 2, cy, 22.2), "red and green bounce onto the white floor and blocks")

    # The occlusion row, along y = 40, facing south.
    row = 40.0
    # 1. Gaps between blocks: 2 cm to 80 cm.
    x = 40.0
    for gap in [0.02, 0.05, 0.1, 0.2, 0.4, 0.8]:
        s.box((x, row, 21), (1, 1, 2), WHITE)
        s.box((x + 1 + gap, row, 21), (1, 1, 2), WHITE)
        x += 3.5
    s.view("gaps", "Gaps", (x - 11, row - 9, 22.5), (x - 11, row, 20.8), "occlusion deepens as the gaps narrow (2 cm to 80 cm)")
    # 2. Corners: two walls, and three walls with a roof corner.
    x = 70.0
    s.box((x, row + 1.5, 21.5), (4, 0.2, 3), WHITE)
    s.box((x - 2, row, 21.5), (0.2, 3, 3), WHITE)
    s.box((x + 6, row + 1.5, 21.5), (4, 0.2, 3), WHITE)
    s.box((x + 4, row, 21.5), (0.2, 3, 3), WHITE)
    s.box((x + 8, row, 21.5), (0.2, 3, 3), WHITE)
    s.box((x + 6, row, 23.05), (4.2, 3.2, 0.1), WHITE)
    # 3. Steps.
    x = 86.0
    for k in range(8):
        s.box((x, row - 1.2 + k * 0.3, 20 + 0.1 * (k + 1)), (2.4, 0.3, 0.2 * (k + 1)), WHITE)
    s.view("corners", "Corners and steps", (78, row - 10, 23), (80, row, 21), "creases in corners and under each step")
    # 4. Balls on the ground, and posts near a wall: 2 cm to 1 m away.
    x = 96.0
    for k, r in enumerate([0.25, 0.5, 1.0]):
        s.prim("sphere", (x + k * 3, row, 20 + r), (2 * r, 2 * r, 2 * r), WHITE)
    x = 108.0
    s.box((x + 4, row + 1, 21.5), (10, 0.2, 3), WHITE)
    for k, gap in enumerate([0.02, 0.1, 0.25, 0.5, 1.0]):
        s.prim("cylinder", (x + k * 2, row + 0.9 - gap - 0.075, 21.5), (0.15, 0.15, 3), WHITE)
    s.view("balls-and-posts", "Balls and posts", (106, row - 9, 22.5), (106, row, 21), "contact under balls; posts 2 cm to 1 m from a wall")
    # 5. Tables at 10 cm to 1 m.
    x = 124.0
    for k, top in enumerate([0.1, 0.25, 0.5, 1.0]):
        tx = x + k * 3.5
        s.box((tx, row, 20 + top), (2.4, 2.4, 0.06), WHITE)
        for ox in (-1.1, 1.1):
            for oy in (-1.1, 1.1):
                s.box((tx + ox, row + oy, 20 + top / 2), (0.08, 0.08, top), WHITE)
    s.view("tables", "Tables", (129, row - 8, 22), (129, row, 20.3), "shade under table tops 10 cm to 1 m up")
    # 6. Halo: a slab well in front of a tall wall; nothing may darken the wall around its outline.
    x = 145.0
    s.box((x + 2, row + 4, 23), (8, 0.3, 6), WHITE)
    s.box((x + 2, row - 1, 21.5), (0.3, 0.3, 3), DARK)
    s.box((x + 4, row - 2, 21), (1.2, 0.2, 2), DARK)
    s.view("halo", "Halo", (x + 2, row - 12, 22), (x + 2, row + 4, 22), "no dark halo on the far wall around the near shapes")
    # 7. A grid of thin columns.
    x = 160.0
    for i in range(5):
        for j in range(5):
            s.prim("cylinder", (x + i * 0.5, row - 1 + j * 0.5, 21.5), (0.15, 0.15, 3), WHITE)

    # Bounced colour, along y = 70.
    row = 70.0
    # An open book of a red page and a white one, the red in the sun.
    s.box((60, row, 21.5), (4, 0.15, 3), RED)
    s.box((58 - 0.075, row - 2, 21.5), (0.15, 4, 3), WHITE)
    s.box((62, row + 2, 20.03), (8, 4, 0.06), WHITE)
    # Yellow ball on a blue floor; a green floor against a white wall.
    s.box((75, row, 20.03), (5, 5, 0.06), BLUE)
    s.prim("sphere", (75, row, 21.06), (2, 2, 2), YELLOW)
    s.box((86, row, 20.03), (8, 3, 0.06), GREEN)
    s.box((86, row + 1.6, 21.5), (8, 0.2, 3), WHITE)
    s.view("bounce", "Bounce", (72, row - 14, 24), (74, row, 21), "red, blue, yellow and green spilling onto white")
    # A dark room with a glowing panel and a lamp: what they light is bounced and local light only.
    rx, ry = 104.0, row
    s.box((rx, ry, 20.05), (6, 6, 0.1), LIGHT)
    s.box((rx, ry, 23.05), (6.2, 6.2, 0.1), LIGHT)
    s.box((rx - 3, ry, 21.5), (0.2, 6, 3), LIGHT)
    s.box((rx + 3, ry, 21.5), (0.2, 6, 3), LIGHT)
    s.box((rx, ry + 3, 21.5), (6, 0.2, 3), LIGHT)
    s.box((rx - 2, ry - 3, 21.5), (2, 0.2, 3), LIGHT)
    s.box((rx + 2, ry - 3, 21.5), (2, 0.2, 3), LIGHT)
    s.box((rx - 1.5, ry + 2.8, 21.2), (1.4, 0.1, 1.6), ORANGE, fullbright=True, glow=0.3)
    s.prim("sphere", (rx + 1.6, ry + 1.6, 21.0), (0.3, 0.3, 0.3), WHITE, fullbright=True, glow=0.5, light=((255, 220, 170), 1.0, 6, 0.75))
    s.box((rx + 0.5, ry + 0.5, 20.6), (1, 1, 1), WHITE)
    s.view("lamp-room", "Lamp room", (rx, ry - 7, 21.8), (rx, ry + 2, 21.2), "a glowing panel and a lamp in a dark room")
    # Mirrors: shiny balls and a cylinder on a striped floor between coloured walls, for the screen-space reflections,
    # which follow the normal each face was lit with: smooth across a curved prim's facets.
    mx, my = 140.0, row
    for k in range(-8, 9):
        s.box((mx + k * 0.5, my, 20.02), (0.5, 6, 0.04), (RED, WHITE, BLUE, WHITE)[k % 4])
    s.box((mx, my + 3.2, 21.5), (8.5, 0.2, 3), YELLOW)
    s.box((mx - 4.3, my, 21.5), (0.2, 6.4, 3), GREEN)
    s.box((mx + 4.3, my, 21.5), (0.2, 6.4, 3), PURPLE)
    s.prim("sphere", (mx - 1.8, my, 20.94), (1.8, 1.8, 1.8), DARK, shiny=3)
    s.prim("cylinder", (mx + 0.6, my + 0.4, 21.04), (1.2, 1.2, 2), DARK, shiny=3)
    s.prim("sphere", (mx + 2.4, my - 0.8, 20.44), (0.8, 0.8, 0.8), DARK, shiny=3)
    s.view("mirrors", "Mirrors", (mx, my - 7, 22), (mx, my, 20.8), "the balls and cylinder mirror the stripes smoothly, without facets")

    s.view("overview", "Overview", (100, 8, 40), (110, 70, 20), "every exhibit from the south")
    s.views.insert(0, s.views.pop())  # open on the overview
    return s


# --- Ocean (sky, water, fog: an organic scene) -------------------------------------------------------------------------
def ocean():
    s = Scene("ocean", "Ocean", 3, 512)
    s.water = 20.0
    s.layers = [(196, 180, 132), (98, 140, 64), (122, 112, 98), (150, 146, 138)]  # sand, grass, rock, stone
    s.start, s.range = 16.0, 48.0
    s.day_position, s.sun = 0.62, (290, 14)  # late afternoon, the sun low in the west-north-west
    island = (180.0, 170.0)

    def radius(theta):
        return 120 + 22 * math.sin(3 * theta) + 14 * math.cos(5 * theta + 1)

    def height(x, y):
        dx, dy = x - island[0], y - island[1]
        d, theta = math.hypot(dx, dy), math.atan2(dy, dx)
        r = radius(theta)
        u = d / r
        land = 20 + 16 * (1 - u * u) if u < 1 else 20 - 30 * min((d - r) / 90, 1.3) ** 1.2
        rolling = (3.5 * math.sin(x / 19) * math.cos(y / 27) + 2 * math.sin((x - y) / 13)) * smoothstep(1.0, 0.7, u)
        # A ridge across the island, and a headland to the east that drops into deep water.
        px, py = x - 110, y - 110
        along = (px + py) / math.sqrt(2)
        across = (px - py) / math.sqrt(2)
        ridge = 26 * math.exp(-(across / 22) ** 2) * smoothstep(0, 40, along) * smoothstep(190, 120, along) * smoothstep(1.05, 0.8, u)
        hd = math.hypot(x - 285, y - 190)
        headland = 24 * smoothstep(42, 30, hd) + 6 * smoothstep(60, 40, hd)
        cliff = headland * smoothstep(312, 304, x)
        # A rocky islet to the north-east and a shallow lagoon to the north-west.
        islet = 52 * smoothstep(20, 4, math.hypot(x - 392, y - 345))
        lagoon = math.hypot((x - 90) / 50, (y - 300) / 30)
        h = land + rolling + ridge + cliff + islet
        if lagoon < 1 and h < 19:
            h = h + (18.8 - h) * smoothstep(1, 0.6, lagoon)
        return max(h, -20)
    s.height = height

    def coast(x, y, dx, dy):
        """The first point from (x, y) along (dx, dy) where the ground is under 20.4 m."""
        while height(x, y) >= 20.4:
            x, y = x + dx * 0.5, y + dy * 0.5
        return x, y
    shore = coast(180, 170, 0, 1)  # the north beach
    # The pier, from the north beach out to sea.
    py0 = coast(176, 170, 0, 1)[1] - 2
    deck_z = 21.6
    s.box((176, py0 + 30, deck_z), (3, 64, 0.2), BROWN)
    for k in range(13):
        y = py0 + k * 5
        for x in (174.7, 177.3):
            floor = height(x, y)
            s.prim("cylinder", (x, y, (deck_z + floor) / 2), (0.3, 0.3, deck_z - floor + 0.2), DARK)
    # Coloured blocks on the seabed beside the pier: water colour by depth.
    for k, colour in enumerate([RED, YELLOW, GREEN, BLUE, WHITE]):
        y = py0 + 8 + k * 11
        floor = height(182, y)
        s.box((182, y, floor + 0.5), (2, 2, 1), colour)
    # Haze gauges: identical white towers with a black band, 40 m to 640 m out from the shore.
    for k, distance in enumerate([40, 80, 160, 320, 480]):
        x, y = shore[0] + 60 + distance * 0.55, shore[1] + distance * 0.83
        top = 20 + 8 + distance * 0.05
        s.box((x, y, (top + 10) / 2), (4 + distance * 0.02, 4 + distance * 0.02, top - 10), WHITE)
        s.box((x, y, top - 2), (4.1 + distance * 0.02, 4.1 + distance * 0.02, 1.5), BLACK)
    # A lighthouse on the headland.
    lx, ly = 290, 192
    base = height(lx, ly)
    for k in range(6):
        s.prim("cylinder", (lx, ly, base + 1.5 + k * 3), (4 - k * 0.3, 4 - k * 0.3, 3), RED if k % 2 else WHITE)
    s.prim("cylinder", (lx, ly, base + 19.2), (2.2, 2.2, 1.4), YELLOW, fullbright=True, glow=0.4, light=((255, 230, 160), 1, 20, 0.5))
    s.prim("cone", (lx, ly, base + 21), (2.8, 2.8, 2.2), DARK)
    # Sea stacks below the cliff, buoys, and beach things: a shiny ball beside a matte one, and rocks.
    for k, (x, y, r, hgt) in enumerate([(318, 168, 4, 26), (326, 205, 3, 18), (312, 232, 5, 14)]):
        floor = height(x, y)
        s.prim("cylinder", (x, y, (floor + 20 + hgt) / 2), (2 * r, 2 * r * 0.8, 20 + hgt - floor), (122, 112, 98))
    for k, (dx, dy) in enumerate([(20, 40), (50, 30), (-30, 55), (80, 15), (-60, 35)]):
        s.prim("sphere", (shore[0] + dx, shore[1] + dy, 20.1), (1.2, 1.2, 1.2), RED if k % 2 else YELLOW)
    beach = coast(205, 170, 0, 1)
    beach = (beach[0], beach[1] - 4)
    s.prim("sphere", (beach[0], beach[1], height(*beach) + 1), (2, 2, 2), WHITE, shiny=3)
    s.prim("sphere", (beach[0] + 3, beach[1], height(beach[0] + 3, beach[1]) + 1), (2, 2, 2), WHITE)
    rng = 12345

    def random():
        nonlocal rng
        rng = (rng * 1103515245 + 12345) & 0x7FFFFFFF
        return rng / 0x7FFFFFFF
    # Trees where the island is grassy, rocks along the shore.
    planted = 0
    while planted < 70:
        x, y = 70 + random() * 240, 70 + random() * 220
        z = height(x, y)
        if 25 < z < 42:
            trunk = 3 + random() * 3
            s.prim("cylinder", (x, y, z + trunk / 2 - 0.3), (0.5, 0.5, trunk), BROWN)
            crown = 3 + random() * 3
            s.prim("sphere", (x, y, z + trunk + crown * 0.35), (crown, crown, crown * 0.9), (52 + int(random() * 30), 110 + int(random() * 30), 50))
            planted += 1
    placed = 0
    while placed < 30:
        theta = random() * 2 * math.pi
        r = radius(theta) * (0.98 + random() * 0.06)
        x, y = island[0] + r * math.cos(theta), island[1] + r * math.sin(theta)
        if not (0 < x < 512 and 0 < y < 512):
            continue
        z = height(x, y)
        size = 0.8 + random() * 2.2
        s.prim("sphere", (x, y, z + size * 0.2), (size * 1.3, size, size * 0.7), (128, 122, 112), quat("z", random() * 180))
        placed += 1

    stand = (shore[0], shore[1] - 8)
    s.view("shore", "Shore", (stand[0], stand[1], height(*stand) + 1.8), (stand[0] + 40, stand[1] + 120, 24), "the sea and the haze gauges from the beach")
    west = coast(180, 170, -0.6, 0.8)
    s.view("sunset-shore", "Toward the sun", (west[0] + 3, west[1] - 4, height(west[0] + 3, west[1] - 4) + 2), (west[0] - 110, west[1] + 60, 26),
           "the sun over the water, west")
    s.view("pier", "Pier", (176, py0 + 60, deck_z + 1.7), (176, py0 - 20, 25), "back at the island from the end of the pier")
    s.view("underwater", "Underwater", (180, py0 + 25, 17), (183, py0 + 40, 14), "below the surface beside the pier: blocks by depth")
    s.view("cliff", "Cliff", (350, 148, 24), (298, 192, 32), "the headland's cliff and the lighthouse from the sea")
    s.view("horizon", "Horizon", (260, 420, 21), (360, 560, 21), "1 m over open water, at the horizon")
    s.view("sky", "Sky", (200, 330, 22), (230, 380, 60), "the sky, 40 degrees up")
    lagoon_edge = coast(150, 230, -0.55, 0.65)
    s.view("lagoon", "Lagoon", (lagoon_edge[0], lagoon_edge[1], 23.5), (90, 300, 19), "shallow water over sand")
    s.view("aerial", "Aerial", (40, -40, 170), (220, 220, 20), "the island from the air")
    s.settings = {"graphics.draw_distance": 512}
    return s


SCENES = {"shadows": shadows, "lighting": lighting, "ocean": ocean}


def main(names):
    for name in names or SCENES:
        if name not in SCENES:
            sys.exit(f"No scene {name}; scenes: {', '.join(SCENES)}")
        scene = SCENES[name]()
        prims, records = scene.write(OUT)
        print(f"{name}: {prims} prims, {records} records -> {OUT / (name + '.events')}")


if __name__ == "__main__":
    main(sys.argv[1:])
