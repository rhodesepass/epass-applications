"""用前玻璃制板多边形与 R0.5 机壳尺寸生成快速上手的电子通行证。"""

import argparse
import gzip
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw


APP = Path(__file__).resolve().parents[1]
SIZE = (224, 440)
SCALE = 3
W, H = (value * SCALE for value in SIZE)


def coords(points):
    return [(round(x * (W - 1) / 51), round(y * (H - 1) / 100)) for x, y in points]


def stroke(draw, points, color, mm):
    draw.line(coords(points), fill=color, width=max(1, round(mm * W / 51)), joint="curve")


def bootlogo_mask(path):
    # BOE 开机图是黑底白标，取 RGB565 的六位绿通道可保留字边灰阶。
    frame = np.frombuffer(gzip.decompress(path.read_bytes()), dtype="<u2").reshape(1280, 720)
    mask = Image.fromarray((((frame >> 5) & 63) * 255 // 63).astype(np.uint8))
    return mask.crop(mask.getbbox())


def render(panel, logo):
    # 壳体顶面的 STEP 顶点相对于左上角 (-1.6762, 37.6)，Y 轴朝下。
    shell = [(0, 0), (51, 0), (51, 8.5), (49.5, 10), (49.5, 53.5),
             (51, 55), (51, 98), (49, 100), (0, 100)]
    alpha = Image.new("L", (W, H))
    silhouette = ImageDraw.Draw(alpha)
    silhouette.polygon(coords(shell), fill=255)
    hole = coords([(16, 2.5), (35, 5.5)])
    silhouette.rounded_rectangle(hole, radius=round(1.5 * W / 51), fill=0)
    glass = [(x + 0.9, y + 4.1) for x, y in panel["glass"][0]["outer"]]
    window = [(x + 0.9, y + 4.1) for x, y in panel["aa"][0]["outer"]]

    y, x = np.mgrid[0:H, 0:W]
    x = x * 51 / (W - 1)
    y = y * 100 / (H - 1)
    sheen = np.exp(-((x + 0.46*y - 32) / 15)**2)
    steel = 36 + 38*sheen + 8*(1 - y/100)
    surface = np.stack([steel*0.85, steel + 4, steel + 14], axis=-1)
    image = Image.fromarray(surface.astype(np.uint8))
    draw = ImageDraw.Draw(image)
    stroke(draw, shell + [shell[0]], (159, 182, 192), 0.55)
    draw.rounded_rectangle(hole, radius=round(1.5 * W / 51),
                           outline=(198, 218, 227), width=round(W/160))
    draw.polygon(coords(glass), fill=(24, 37, 50))
    stroke(draw, glass + [glass[0]], (110, 128, 143), 0.26)

    glow = np.exp(-((x-25)/17)**2 - ((y-49)/28)**2)
    reflection = 6 * np.exp(-((x+0.55*y-38)/12)**2)
    screen = np.stack([7+3*glow+reflection, 16+30*glow+reflection,
                       27+32*glow+reflection], axis=-1)
    aperture = Image.new("L", (W, H))
    ImageDraw.Draw(aperture).polygon(coords(window), fill=255)
    image.paste(Image.fromarray(screen.astype(np.uint8)), mask=aperture)
    stroke(draw, window + [window[0]], (69, 99, 118), 0.25)

    bright = (159, 255, 241)
    logo_width = round(28 * W / 51)
    mark = logo.resize((logo_width, round(logo_width * logo.height / logo.width)),
                       Image.Resampling.LANCZOS)
    cx, cy = coords([(24.75, 46.1)])[0]
    left, top = cx - mark.width // 2, cy - mark.height // 2
    image.paste("white", (left, top, left + mark.width, top + mark.height), mark)
    for xx, side in ((8, 1), (41.5, -1)):
        for yy, up in ((23.5, 1), (68.7, -1)):
            stroke(draw, [(xx, yy+2.6*up), (xx, yy), (xx+3.4*side, yy)],
                   (83, 147, 155), 0.29)
    stroke(draw, [(8, 17), (12, 17)], bright, 0.7)
    stroke(draw, [(13, 17), (17, 17)], (76, 128, 146), 0.7)
    stroke(draw, [(8, 75), (28, 75)], (124, 185, 196), 0.64)
    stroke(draw, [(8, 78), (22, 78)], (75, 116, 136), 0.46)
    stroke(draw, [(37, 76), (38.3, 77.3), (41.5, 73.8)], bright, 0.64)
    for n in range(3):
        xx = 39.0 + n*1.65
        draw.polygon(coords([(xx, 95.1), (xx+1, 95.1), (xx+2.25, 92.3),
                             (xx+1.25, 92.3)]), fill=(201, 213, 220))
    image.putalpha(alpha)
    return image.resize(SIZE, Image.Resampling.LANCZOS)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("panels", type=Path, help="panels-artwork-polygons.json")
    parser.add_argument("bootlogo", type=Path, help="BOE 开机图 logo-boe_035.rgb565.gz")
    parser.add_argument("--output", type=Path, default=APP / "assets/d1s/pass-terminal.png")
    args = parser.parse_args()
    panels = json.loads(args.panels.read_text())["panels"]
    panel = next(panel for panel in panels if panel["name"] == "GlassScreen")
    render(panel, bootlogo_mask(args.bootlogo)).save(args.output)
