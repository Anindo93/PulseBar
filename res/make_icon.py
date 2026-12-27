"""Draws PulseBar's icon (app.ico, app_light.ico). Needs cairocffi and Pillow."""
import io
import math

import cairocffi as c
from PIL import Image


def icon(n):
    s = c.ImageSurface(c.FORMAT_ARGB32, n, n)
    x = c.Context(s)
    x.scale(n / 64, n / 64)
    r = 15
    x.arc(62 - r, 2 + r, r, -math.pi / 2, 0)
    x.arc(62 - r, 62 - r, r, 0, math.pi / 2)
    x.arc(2 + r, 62 - r, r, math.pi / 2, math.pi)
    x.arc(2 + r, 2 + r, r, math.pi, 1.5 * math.pi)
    x.close_path()
    x.set_source_rgb(0.12, 0.12, 0.14)
    x.fill()
    x.set_line_width(6.5 if n <= 24 else 5.5)
    x.set_line_cap(c.LINE_CAP_ROUND)
    x.set_line_join(c.LINE_JOIN_ROUND)
    x.set_source_rgb(0x38 / 255, 0xbd / 255, 0xf8 / 255)
    points = [(11, 34), (21, 34), (28, 17), (37, 47), (43, 34), (53, 34)]
    x.move_to(*points[0])
    for p in points[1:]:
        x.line_to(*p)
    x.stroke()
    out = io.BytesIO()
    s.write_to_png(out)
    return Image.open(out).convert("RGBA")


sizes = [16, 20, 24, 32, 40, 48, 64, 128, 256]
images = [icon(n) for n in sizes]
for name in ("app.ico", "app_light.ico"):
    images[-1].save(name, sizes=[(n, n) for n in sizes], append_images=images[:-1])
