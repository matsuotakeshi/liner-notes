"""Render the recorded Telnet viewport, including terminal attributes."""
import json
from pathlib import Path
import sys

from PIL import Image, ImageDraw, ImageFont
import pyte

PALETTE = dict(black="#20242e", red="#f38ba8", green="#a6e3a1", brown="#f9e2af",
               blue="#89b4fa", magenta="#cba6f7", cyan="#94e2d5", white="#e6edf3")
BG, FG = "#101522", "#d5dbea"
MONO = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", 17)
BOLD = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf", 17)
CJK = ImageFont.truetype("/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", 17)


def color(value, default):
    if value == "default":
        return default
    return PALETTE.get(value, "#" + value if len(value) == 6 else default)


def render(folder, item):
    width, height = item["columns"], item["rows"]
    stem = f'{item["name"]}-{item["language"]}-{width}x{height}'
    screen = pyte.Screen(width, height)
    pyte.Stream(screen).feed((folder / f"{stem}.raw").read_bytes().decode("utf-8"))
    image = Image.new("RGB", (width * 11 + 24, height * 23 + 48), BG)
    draw = ImageDraw.Draw(image)
    draw.text((12, 6), f"{folder.name}  {stem}", font=MONO, fill=FG)
    for row in range(height):
        for column, cell in screen.buffer[row].items():
            x, y = 12 + column * 11, 34 + row * 23
            fg, bg = color(cell.fg, FG), color(cell.bg, BG)
            if cell.reverse:
                fg, bg = bg, fg
            if bg != BG:
                draw.rectangle((x, y, x + 10, y + 22), fill=bg)
            if cell.data.strip():
                font = CJK if ord(cell.data[0]) > 127 else BOLD if cell.bold else MONO
                draw.text((x, y), cell.data, font=font, fill=fg)
    image.save(folder / f"{stem}.png")


for revision in ("before", "after"):
    folder = Path(sys.argv[1]) / revision
    if not folder.is_dir():
        continue
    for item in json.loads((folder / "screens.json").read_text(encoding="utf-8")):
        render(folder, item)

