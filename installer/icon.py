"""Draws installer/widget.ico pixel by pixel. Needs Pillow; run it only to change the icon."""
import io
import struct
import sys
from pathlib import Path

from PIL import Image

GROUND, EDGE = (9, 9, 9, 255), (70, 70, 70, 255)
INK, ORANGE = (242, 242, 242, 255), (255, 122, 69, 255)
CRATERS = {32: [(21, 7), (22, 7), (21, 8), (18, 10), (24, 11), (23, 11), (20, 13)], 24: [(17, 5), (15, 8), (18, 9)], 16: []}
MOON = {32: (21.0, 10.0, 6.3), 24: (16.5, 7.5, 4.6), 20: (13.5, 6.5, 3.6), 16: (11.0, 5.0, 3.0)}
HILLS = {
    32: [8, 9, 10, 10, 9, 8, 7, 7, 8, 10, 12, 13, 13, 12, 10, 8, 7, 6, 6, 7, 8, 9, 9, 8, 7, 7],
    24: [6, 7, 7, 6, 5, 5, 7, 9, 10, 9, 7, 5, 5, 5, 6, 7, 6, 5],
    20: [5, 6, 5, 4, 5, 7, 8, 7, 5, 4, 4, 5, 6, 5],
    16: [4, 5, 4, 3, 5, 6, 5, 3, 3, 4, 5, 4],
}


def draw(n: int) -> Image.Image:
    im = Image.new("RGBA", (n, n))
    px = im.load()
    corner = max(1, n // 10)
    for y in range(n):
        for x in range(n):
            cut = min(x, n - 1 - x) + min(y, n - 1 - y)
            if cut < corner:
                continue
            edge = cut == corner or min(x, y, n - 1 - x, n - 1 - y) == 0
            px[x, y] = EDGE if edge else GROUND
    cx, cy, r = MOON[n]
    for y in range(n):
        for x in range(n):
            if (x + 0.5 - cx) ** 2 + (y + 0.5 - cy) ** 2 <= r * r and (x, y) not in CRATERS.get(n, []):
                px[x, y] = ORANGE
    left, floor = (n - len(HILLS[n])) // 2, n - (n - len(HILLS[n])) // 2 - 1
    tops = [floor - h + 1 for h in HILLS[n]]
    for i, top in enumerate(tops):
        x = left + i
        for gap in range(1, 1 + (n >= 24)):
            if px[x, top - gap] == ORANGE:
                px[x, top - gap] = GROUND
        joined = max([top] + [t - 1 for t in tops[max(0, i - 1):i + 2]])
        for y in range(top, floor + 1):
            px[x, y] = INK if y <= joined or y == floor or (x + y) % 2 == 0 else GROUND
    return im


def main() -> None:
    sizes = {16: 16, 20: 20, 24: 24, 32: 32, 40: 20, 48: 24, 64: 32, 96: 32, 128: 32, 256: 32}
    images = [(size, draw(grid).resize((size, size), Image.Resampling.NEAREST)) for size, grid in sizes.items()]
    blobs = []
    for _, im in images:
        out = io.BytesIO()
        im.save(out, "PNG", optimize=True)
        blobs.append(out.getvalue())
    at = 6 + 16 * len(blobs)
    head = struct.pack("<HHH", 0, 1, len(blobs))
    for (size, _), blob in zip(images, blobs):
        head += struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(blob), at)
        at += len(blob)
    Path(__file__).with_name("widget.ico").write_bytes(head + b"".join(blobs))
    if len(sys.argv) > 1:
        sheet = Image.new("RGBA", (900, 560), (32, 32, 36, 255))
        sheet.paste((238, 238, 240, 255), (0, 400, 900, 560))
        x = 10
        for size, im in images:
            if size >= 128:
                continue
            for y in (300, 420):
                sheet.alpha_composite(im, (x, y))
            x += size + 14
        sheet.alpha_composite(images[-1][1], (10, 10))
        for i, grid in enumerate((24, 20, 16)):
            sheet.alpha_composite(draw(grid).resize((grid * 9,) * 2, Image.Resampling.NEAREST), (280 + i * 210, 10))
        sheet.save(sys.argv[1])


main()
