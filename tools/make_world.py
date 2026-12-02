#!/usr/bin/env python3
"""
Kiwi world generator: a 128x128 pixel-art hillside burrow for the Kiwi tamagotchi.

Every pixel stores a *semantic* palette index (SKY0, GRASS, HOLE, ...).
Four palettes (day / golden / night / dead) recolour the same scene, so time of
day and the death fade are just palette swaps on the device (cheap, no glitches).

Usage:
  python tools/make_world.py                     # generate assets/world/* and src/world_bg.h
  python tools/make_world.py --export FILE.png   # re-export an edited indexed PNG to src/world_bg.h
"""
import argparse, math, os, random
from PIL import Image

W = H = 128

# ---------------------------------------------------------------- palette
# name: (day, golden, night)
PAL = [
    ("SKY0",       "#1546c4", "#5a3a9e", "#080c34"),
    ("SKY1",       "#1d63dc", "#a8508c", "#0e1652"),
    ("SKY2",       "#2d88e8", "#e87a5c", "#152078"),
    ("SKY3",       "#62bdf2", "#f6b766", "#22308e"),
    ("CLOUD_HI",   "#fff6e0", "#ffe6c0", "#5462bc"),
    ("CLOUD_MID",  "#d4ebfa", "#ffbf8a", "#3e4cae"),
    ("CLOUD_LO",   "#9fcaee", "#e48a78", "#2c3896"),
    ("MTN_FAR",    "#4f94d4", "#b8708c", "#1a2670"),
    ("MTN_FAR_HI", "#78b4e6", "#d8909a", "#253486"),
    ("MTN_NEAR",   "#2a8786", "#7c4e6c", "#122c56"),
    ("MTN_NEAR_HI","#38b6b0", "#9c667a", "#1b4468"),
    ("GRASS_HI",   "#b2e67c", "#d2dc74", "#3d7a54"),
    ("GRASS",      "#74c25c", "#98b452", "#2c6048"),
    ("GRASS_DK",   "#4c9e48", "#6e8e40", "#1e4a3a"),
    ("GRASS_DKR",  "#2e7f55", "#4c6a38", "#13362e"),
    ("DIRT_HI",    "#c08650", "#c87a48", "#5a3c3c"),
    ("DIRT",       "#a46637", "#985430", "#43292c"),
    ("DIRT_DK",    "#79432e", "#6c3828", "#2e1a22"),
    ("HOLE",       "#1b1b1b", "#1a1010", "#07070f"),
    ("HOLE2",      "#351f1b", "#2e1814", "#110d1a"),
    ("WOOD_HI",    "#d9b066", "#e8a85a", "#6c5a4c"),
    ("WOOD",       "#9a5e30", "#8e4e2a", "#3e2a26"),
    ("WOOD_DK",    "#562a21", "#4a2018", "#22141a"),
    ("RED",        "#e8402f", "#ee5a3a", "#8a3044"),
    ("GOLD",       "#f4c03c", "#f6b040", "#8c7c44"),
    ("BLUE",       "#3a4bb0", "#4c3c90", "#2a2c70"),
    ("PAPER",      "#fff6e0", "#ffe2c2", "#9aa0c8"),
    ("WATER",      "#36b8b3", "#ea9a6c", "#2c4ca4"),
    ("WATER_HI",   "#b8f2ee", "#ffe0b0", "#6c8ce4"),
    ("ORB",        "#ffe680", "#fff0b4", "#fff2d4"),   # sun by day, moon by night
    ("ORB_SHADE",  "#ffe680", "#ffdc90", "#d8d0c0"),   # moon craters (invisible in day)
    ("ORB_GLOW",   "#1d63dc", "#a8508c", "#0e1652"),   # halo: matches SKY1, glows only if firmware wants
    ("STAR_T",     "#1546c4", "#5a3a9e", "#fff6e0"),   # stars in the SKY0 band
    ("STAR_M",     "#1d63dc", "#a8508c", "#c8d4ff"),   # stars in the SKY1 band
    ("OUTLINE",    "#1b1b1b", "#1b1010", "#07070f"),
    ("FLOWER_W",   "#ffffff", "#fff0d8", "#b4b8e0"),
]
NAMES = [p[0] for p in PAL]
I = {n: i for i, n in enumerate(NAMES)}

def hex2rgb(h): return tuple(int(h[k:k+2], 16) for k in (1, 3, 5))

def palette(variant):
    col = {"day": 1, "golden": 2, "night": 3}[variant]
    return [hex2rgb(p[col]) for p in PAL]

def dead_palette():
    out = []
    for r, g, b in palette("day"):
        y = int(0.30 * r + 0.55 * g + 0.15 * b)
        y = int(y * 0.70 + 12)               # darker, flatter
        out.append((y, y, min(255, y + 6)))   # tiny cool tint
    return out

# ---------------------------------------------------------------- canvas
rng = random.Random(7)
px = [[I["SKY0"]] * W for _ in range(H)]

def put(x, y, name):
    if 0 <= x < W and 0 <= y < H:
        px[y][x] = I[name]

def get(x, y):
    return NAMES[px[y][x]] if 0 <= x < W and 0 <= y < H else None

def fill_circle(cx, cy, r, name, ry=None):
    ry = ry or r
    for y in range(int(cy - ry) - 1, int(cy + ry) + 2):
        for x in range(int(cx - r) - 1, int(cx + r) + 2):
            if ((x - cx) / r) ** 2 + ((y - cy) / ry) ** 2 <= 1.0:
                put(x, y, name)

# ---------------------------------------------------------------- sky
bands = [(0, "SKY0"), (17, "SKY1"), (31, "SKY2"), (44, "SKY3")]
for y in range(H):
    name = "SKY0"
    for start, n in bands:
        if y >= start:
            name = n
    for x in range(W):
        put(x, y, name)
# clean dithered seams between bands: 50% checker row, then a sparse 25% row
for (start, n), (prev_start, prev) in zip(bands[1:], bands[:-1]):
    for x in range(W):
        if x % 2 == 0: put(x, start, prev)
        if x % 4 == 1: put(x, start + 1, prev)
        if x % 4 == 3: put(x, start - 1, n)

# stars (only visible at night via palette)
for _ in range(26):
    x, y = rng.randrange(2, 126), rng.randrange(1, 15)
    put(x, y, "STAR_T")
for _ in range(14):
    x, y = rng.randrange(2, 126), rng.randrange(19, 29)
    put(x, y, "STAR_M")
for (x, y) in [(74, 6), (104, 21)]:          # a couple of bigger plus-shaped stars
    t = "STAR_T" if y < 16 else "STAR_M"
    for dx, dy in [(0, 0), (1, 0), (-1, 0), (0, 1), (0, -1)]:
        put(x + dx, y + dy, t)

# sun / moon (same disc, recoloured by palette)
ox, oy = 18, 14
fill_circle(ox, oy, 6.4, "ORB")
for (x, y) in [(16, 12), (17, 12), (20, 16), (21, 16), (20, 17), (15, 16)]:
    put(x, y, "ORB_SHADE")

# ---------------------------------------------------------------- clouds
def cloud(cx, cy, puffs):
    # puffs: list of (dx, dy, r)
    for dx, dy, r in puffs:
        fill_circle(cx + dx, cy + dy, r, "CLOUD_LO")
    for dx, dy, r in puffs:
        fill_circle(cx + dx, cy + dy - 1.6, r - 0.8, "CLOUD_MID")
    for dx, dy, r in puffs:
        fill_circle(cx + dx - 1, cy + dy - 2.8, r - 2.2, "CLOUD_HI")
    # flat-ish bottom
    ys = [cy + dy + r for dx, dy, r in puffs]
    base = int(max(ys)) - 2
    xs0 = int(cx + min(dx - r for dx, dy, r in puffs)) - 1
    xs1 = int(cx + max(dx + r for dx, dy, r in puffs)) + 1
    for y in range(base + 1, base + 6):
        for x in range(xs0, xs1 + 1):
            if get(x, y) in ("CLOUD_LO", "CLOUD_MID", "CLOUD_HI"):
                put(x, y, bands_at(y))

def bands_at(y):
    name = "SKY0"
    for start, n in bands:
        if y >= start:
            name = n
    return name

cloud(86, 26, [(-18, 6, 6.5), (-9, 1, 8.5), (2, -3, 10.5), (13, 2, 8), (22, 7, 6)])
cloud(34, 38, [(-8, 2, 4.5), (-1, -1, 6), (7, 2, 4.5)])
cloud(118, 44, [(-4, 1, 3.5), (2, -1, 4.5), (8, 2, 3)])

# ---------------------------------------------------------------- mountains
def ridge(base_y, amp, seed, name, hi, peaks):
    r = random.Random(seed)
    heights = []
    for x in range(W):
        h = 0
        for (px_, w, a) in peaks:
            h = max(h, a * max(0.0, 1 - abs(x - px_) / w))
        h += math.sin(x * 0.35 + seed) * 0.8
        heights.append(base_y - int(h))
    for x in range(W):
        top = heights[x]
        for y in range(top, 72):
            put(x, y, name)
        # lit left faces
        if x > 0 and heights[x] < heights[x - 1]:
            for y in range(top, min(top + 3, 72)):
                put(x, y, hi)
        if r.random() < 0.08:
            put(x, top, hi)
    return heights

ridge(62, 0, 3, "MTN_FAR", "MTN_FAR_HI",
      [(10, 22, 12), (52, 26, 17), (96, 20, 13), (128, 22, 15)])
ridge(68, 0, 9, "MTN_NEAR", "MTN_NEAR_HI",
      [(30, 30, 10), (78, 22, 8), (118, 30, 12)])

# ---------------------------------------------------------------- meadow
MEADOW_TOP = 70
for y in range(MEADOW_TOP, H):
    for x in range(W):
        put(x, y, "GRASS")
# horizon highlight + texture that gets denser toward the viewer
for x in range(W):
    put(x, MEADOW_TOP, "GRASS_HI")
    if x % 3 == 0: put(x, MEADOW_TOP + 1, "GRASS_HI")
# calm texture: short horizontal dashes (not single-pixel noise), sparser far away
for y in range(MEADOW_TOP + 3, H, 2):
    depth = (y - MEADOW_TOP) / (H - MEADOW_TOP)
    n = int(3 + depth * 9)
    for _ in range(n):
        x = rng.randrange(0, W - 3)
        length = 2 if depth < 0.5 else 3
        for k in range(length):
            put(x + k, y, "GRASS_DK")
        if rng.random() < 0.35:
            put(x + 1, y - 1, "GRASS_HI")

# ---------------------------------------------------------------- burrow hill (left)
def hill_top(x):
    # dome from x=-6..60, peak y ~52
    t = (x - 24) / 36.0
    return int(54 + 18 * t * t) if abs(t) <= 1 else 999

for x in range(0, 61):
    top = hill_top(x)
    for y in range(top, 96):
        if y < H: put(x, y, "GRASS")
    # rim light on top edge
    put(x, top, "GRASS_HI")
    if x % 2 == 0: put(x, top + 1, "GRASS_HI")
    # shading toward the right side of the dome (ordered dither, no noise)
    side = max(0.0, (x - 30) / 30.0)
    for y in range(top + 3, 96):
        if side > 0.6 and (x % 2 == 0 and (y + x // 2) % 2 == 0): put(x, y, "GRASS_DK")
        elif side > 0.25 and (x % 4 == 0 and y % 3 == 0): put(x, y, "GRASS_DK")
# outline where the hill meets the sky/mountains
for x in range(0, 61):
    top = hill_top(x)
    if top - 1 >= 0 and get(x, top - 1) not in ("GRASS", "GRASS_HI", "GRASS_DK"):
        put(x, top - 1, "GRASS_DKR")
# base shadow of the hill on the meadow
for x in range(0, 62):
    for y in (96, 97):
        if (x + y) % 2 == 0: put(x, y, "GRASS_DKR")
    put(x, 95, "GRASS_DK")

# ---------------------------------------------------------------- burrow entrance
bx, by_base, bw, bh = 24, 96, 10, 14     # centre x, ground line, half width, height
# dirt apron
for y in range(88, 101):
    for x in range(bx - 16, bx + 17):
        if ((x - bx) / 16.0) ** 2 + ((y - 97) / 4.2) ** 2 <= 1:
            put(x, y, "DIRT")
for y in range(93, 101):
    for x in range(bx - 16, bx + 17):
        if get(x, y) == "DIRT" and rng.random() < 0.22: put(x, y, "DIRT_DK")
        elif get(x, y) == "DIRT" and y < 96 and rng.random() < 0.18: put(x, y, "DIRT_HI")
# wooden frame arch
for y in range(by_base - bh - 2, by_base + 1):
    for x in range(bx - bw - 2, bx + bw + 3):
        dx = (x - bx) / (bw + 2.0)
        dy = (y - (by_base - 3)) / (bh - 1.0)
        if y >= by_base - 3:
            inside = abs(x - bx) <= bw + 2
        else:
            inside = dx * dx + dy * dy <= 1.0
        if inside: put(x, y, "WOOD")
# frame highlight + dark outline
for y in range(by_base - bh - 3, by_base + 1):
    for x in range(bx - bw - 3, bx + bw + 4):
        if get(x, y) == "WOOD":
            if get(x - 1, y) not in ("WOOD", "WOOD_HI") or get(x, y - 1) not in ("WOOD", "WOOD_HI"):
                put(x, y, "WOOD_HI")
for y in range(by_base - bh - 4, by_base + 1):
    for x in range(bx - bw - 4, bx + bw + 5):
        if get(x, y) not in ("WOOD", "WOOD_HI", "WOOD_DK") and any(
            get(x + a, y + b) in ("WOOD", "WOOD_HI") for a, b in ((1, 0), (-1, 0), (0, 1), (0, -1))):
            if get(x, y) not in ("DIRT", "DIRT_DK", "DIRT_HI"):
                put(x, y, "WOOD_DK")
# plank seams
for y in range(by_base - bh, by_base + 1, 4):
    for x in (bx - bw - 1, bx + bw + 1):
        put(x, y, "WOOD_DK")
# dark hole (inner arch)
for y in range(by_base - bh + 1, by_base + 1):
    for x in range(bx - bw, bx + bw + 1):
        dx = (x - bx) / float(bw)
        dy = (y - (by_base - 2)) / (bh - 3.0)
        if y >= by_base - 2 or dx * dx + dy * dy <= 1.0:
            put(x, y, "HOLE")
for y in range(by_base - bh + 1, by_base + 1):          # warm inner rim
    for x in range(bx - bw, bx + bw + 1):
        if get(x, y) == "HOLE" and any(get(x + a, y + b) in ("WOOD", "WOOD_HI", "WOOD_DK")
                                       for a, b in ((1, 0), (-1, 0), (0, -1))):
            put(x, y, "HOLE2")
# keystone + lantern hook detail
put(bx, by_base - bh - 3, "GOLD"); put(bx, by_base - bh - 2, "GOLD")

# ---------------------------------------------------------------- sign "STUDY"
sx, sy, sw = 42, 79, 21
for y in range(sy + 7, sy + 18): put(sx + 9, y, "WOOD"); put(sx + 10, y, "WOOD_DK")
for y in range(sy, sy + 7):
    for x in range(sx, sx + sw):
        put(x, y, "WOOD_HI" if y == sy else "WOOD")
for x in range(sx - 1, sx + sw + 1): put(x, sy - 1, "WOOD_DK"); put(x, sy + 7, "WOOD_DK")
for y in range(sy - 1, sy + 8): put(sx - 1, y, "WOOD_DK"); put(sx + sw, y, "WOOD_DK")
# 3x4 micro-font "STUDY" -> suggest letters with dark pixels
letters = {
    "S": ["111", "100", "111", "001", "111"],
    "T": ["111", "010", "010", "010", "010"],
    "U": ["101", "101", "101", "101", "111"],
    "D": ["110", "101", "101", "101", "110"],
    "Y": ["101", "101", "010", "010", "010"],
}
# 3x5 glyphs, 1px spacing: 5*3 + 4 = 19px, centred on the 21px board
x0 = sx + 1
for ch in "STUDY":
    for r, row in enumerate(letters[ch]):
        for c, bit in enumerate(row):
            if bit == "1":
                put(x0 + c, sy + 1 + r, "WOOD_DK")
    x0 += 4

# ---------------------------------------------------------------- book stack
def book(x, y, w, color):
    for yy in range(y, y + 3):
        for xx in range(x, x + w):
            put(xx, yy, color)
    for xx in range(x + 1, x + w - 1):
        put(xx, y + 1, "PAPER") if xx > x + w - 4 else None
    for xx in range(x - 1, x + w + 1):
        put(xx, y - 1, "OUTLINE") if get(xx, y - 1) not in ("RED", "GOLD", "BLUE", "PAPER") else None
    put(x - 1, y, "OUTLINE"); put(x - 1, y + 1, "OUTLINE"); put(x - 1, y + 2, "OUTLINE")
    put(x + w, y, "OUTLINE"); put(x + w, y + 1, "OUTLINE"); put(x + w, y + 2, "OUTLINE")

bkx, bky = 64, 98
book(bkx, bky + 6, 12, "BLUE")
book(bkx + 1, bky + 3, 10, "RED")
book(bkx - 1, bky, 11, "GOLD")
for xx in range(bkx - 2, bkx + 14): put(xx, bky + 9, "OUTLINE") if get(xx, bky + 9) == "GRASS" or True else None
# open notebook on top
for xx in range(bkx + 1, bkx + 9): put(xx, bky - 2, "PAPER")
put(bkx + 4, bky - 2, "OUTLINE"); put(bkx + 5, bky - 3, "OUTLINE")
for xx in range(bkx + 1, bkx + 9): put(xx, bky - 3, "PAPER") if xx not in (bkx + 4, bkx + 5) else None

# ---------------------------------------------------------------- food bowl + water dish
def bowl(cx, cy, fill):
    for x in range(cx - 6, cx + 7):
        put(x, cy, "OUTLINE")
    for x in range(cx - 5, cx + 6):
        put(x, cy + 1, "BLUE"); put(x, cy + 2, "BLUE")
    for x in range(cx - 4, cx + 5):
        put(x, cy + 3, "BLUE")
    for x in range(cx - 3, cx + 4):
        put(x, cy + 4, "OUTLINE")
    put(cx - 6, cy + 1, "OUTLINE"); put(cx + 6, cy + 1, "OUTLINE")
    put(cx - 6, cy + 2, "OUTLINE"); put(cx + 6, cy + 2, "OUTLINE")
    put(cx - 5, cy + 3, "OUTLINE"); put(cx + 5, cy + 3, "OUTLINE")
    put(cx - 4, cy + 1, "PAPER")  # glint
    if fill:
        for x in range(cx - 5, cx + 6):
            put(x, cy - 1, fill[0] if x % 2 else fill[1])
        put(cx - 6, cy - 1, "OUTLINE"); put(cx + 6, cy - 1, "OUTLINE")

bowl(96, 110, None)                       # food bowl (empty; firmware draws worms in it)
bowl(113, 116, ("WATER", "WATER_HI"))      # water dish

# ---------------------------------------------------------------- flowers + tufts
def flower(x, y, c):
    put(x, y + 1, "GRASS_DKR"); put(x, y + 2, "GRASS_DKR")
    put(x, y, c)
    if c != "FLOWER_W":
        put(x - 1, y, c); put(x + 1, y, c); put(x, y - 1, c)
        put(x, y, "GOLD" if c == "RED" else "PAPER")

spots = [(6, 104, "RED"), (12, 118, "GOLD"), (40, 112, "FLOWER_W"), (52, 122, "RED"),
         (84, 100, "GOLD"), (122, 100, "RED"), (118, 124, "FLOWER_W"), (30, 124, "GOLD"),
         (78, 122, "FLOWER_W"), (104, 96, "FLOWER_W"), (56, 76, "GOLD"), (98, 76, "RED"),
         (114, 82, "FLOWER_W"), (70, 84, "FLOWER_W"), (8, 76, "RED"), (36, 66, "FLOWER_W")]
for x, y, c in spots:
    if get(x, y) in ("GRASS", "GRASS_DK", "GRASS_HI"):
        flower(x, y, c)

def tuft(x, y):
    put(x, y, "GRASS_DKR"); put(x - 1, y - 1, "GRASS_DKR"); put(x + 1, y - 1, "GRASS_DKR")
    put(x, y - 2, "GRASS_HI")

for _ in range(34):
    x, y = rng.randrange(2, 126), rng.randrange(100, 127)
    if get(x, y) in ("GRASS", "GRASS_DK", "GRASS_HI") and get(x, y - 2) in ("GRASS", "GRASS_DK", "GRASS_HI"):
        tuft(x, y)
# foreground darker grass blades along the bottom edge
x = 0
while x < W:
    h = rng.choice((2, 3, 3, 4, 5))
    for y in range(H - h, H):
        put(x, y, "GRASS_DKR" if y > H - h + 1 else "GRASS_DK")
    if rng.random() < 0.5 and x + 1 < W:
        put(x + 1, H - 1, "GRASS_DKR")
    x += rng.choice((2, 3, 3, 4))

# ---------------------------------------------------------------- export
def to_image(pal):
    img = Image.new("RGB", (W, H))
    img.putdata([pal[px[y][x]] for y in range(H) for x in range(W)])
    return img

def indexed_png(path):
    img = Image.new("P", (W, H))
    flat = []
    for r, g, b in palette("day"):
        flat += [r, g, b]
    img.putpalette(flat + [0] * (768 - len(flat)))
    img.putdata([px[y][x] for y in range(H) for x in range(W)])
    img.save(path)

def rgb565(c):
    r, g, b = c
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)

def write_header(path, grid):
    pals = {"DAY": palette("day"), "GOLDEN": palette("golden"),
            "NIGHT": palette("night"), "DEAD": dead_palette()}
    lines = ["// Generated by tools/make_world.py. Do not edit by hand.",
             "// 128x128 indexed background + palettes for the Kiwi world.",
             "#pragma once", "#include <Arduino.h>", "",
             f"#define WORLD_W {W}", f"#define WORLD_H {H}",
             f"#define WORLD_COLORS {len(NAMES)}", "",
             "enum WorldIdx : uint8_t {"]
    lines += [f"  W_{n} = {i}," for i, n in enumerate(NAMES)]
    lines += ["};", ""]
    for k, pal in pals.items():
        vals = ", ".join(f"0x{rgb565(c):04X}" for c in pal)
        lines.append(f"static const uint16_t WORLD_PAL_{k}[WORLD_COLORS] = {{ {vals} }};")
    lines += ["", "// Ground band where the kiwi may walk (feet y), and points of interest.",
              "#define WORLD_GROUND_Y_MIN 100", "#define WORLD_GROUND_Y_MAX 120",
              "#define WORLD_BURROW_X 24", "#define WORLD_BURROW_Y 97",
              "#define WORLD_BOWL_X 96", "#define WORLD_BOWL_Y 110",
              "#define WORLD_DISH_X 113", "#define WORLD_DISH_Y 116",
              "#define WORLD_BOOKS_X 70", "#define WORLD_BOOKS_Y 108",
              "#define WORLD_SIGN_X 52", "#define WORLD_SIGN_Y 96", "",
              "static const uint8_t WORLD_PIXELS[WORLD_W * WORLD_H] PROGMEM = {"]
    flat = [grid[y][x] for y in range(H) for x in range(W)]
    for i in range(0, len(flat), 32):
        lines.append("  " + ", ".join(str(v) for v in flat[i:i + 32]) + ",")
    lines += ["};", ""]
    with open(path, "w") as f:
        f.write("\n".join(lines))

if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--export", help="indexed PNG (edited in Aseprite etc.) to export")
    ap.add_argument("--root", default=".")
    a = ap.parse_args()
    adir = os.path.join(a.root, "assets", "world"); os.makedirs(adir, exist_ok=True)
    sdir = os.path.join(a.root, "src"); os.makedirs(sdir, exist_ok=True)
    if a.export:
        src = Image.open(a.export)
        assert src.mode == "P" and src.size == (W, H), "needs a 128x128 indexed PNG"
        data = list(src.getdata())
        px = [data[y * W:(y + 1) * W] for y in range(H)]
    for name, pal in [("day", palette("day")), ("golden", palette("golden")),
                      ("night", palette("night")), ("dead", dead_palette())]:
        to_image(pal).save(os.path.join(adir, f"world_{name}.png"))
    if not a.export:
        indexed_png(os.path.join(adir, "world_indexed.png"))
    write_header(os.path.join(sdir, "world_bg.h"), px)
    print("ok:", adir, "and", os.path.join(sdir, "world_bg.h"))
