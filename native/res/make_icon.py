"""Generates the C-onversor app icon (native/res/c-onversor.ico) and the UI title-bar icon.

The mark is a "C" drawn as a circular conversion arrow, with the app palette
(#ff6188 -> #fc9867 -> #ffd866) on a dark rounded tile with a subtle halftone field.
Run: python native/res/make_icon.py   (needs Pillow; no numpy)
"""
import math
import os
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))

PINK = (0xFF, 0x61, 0x88)
ORANGE = (0xFC, 0x98, 0x67)
YELLOW = (0xFF, 0xD8, 0x66)
BG_A = (0x22, 0x14, 0x22)   # top-left, warm plum
BG_B = (0x07, 0x07, 0x09)   # bottom-right, near black

ARC_START = 42.0            # degrees, Pillow convention (0 = east, clockwise, y down)
ARC_END = 318.0


def lerp(a, b, t):
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))


def ramp(t):
    """Yellow -> orange -> pink along the arc."""
    t = max(0.0, min(1.0, t))
    return lerp(YELLOW, ORANGE, t / 0.5) if t < 0.5 else lerp(ORANGE, PINK, (t - 0.5) / 0.5)


def rounded_mask(s, margin, radius):
    m = Image.new("L", (s, s), 0)
    ImageDraw.Draw(m).rounded_rectangle(
        [margin, margin, s - 1 - margin, s - 1 - margin], radius=radius, fill=255)
    return m


def background(s, margin, radius, dots):
    # Diagonal gradient (top-left -> bottom-right).
    g = Image.linear_gradient("L").rotate(45, expand=True, resample=Image.BICUBIC)
    w, h = g.size
    g = g.crop((w * 0.25, h * 0.25, w * 0.75, h * 0.75)).resize((s, s), Image.BICUBIC)
    tile = Image.composite(Image.new("RGB", (s, s), BG_B), Image.new("RGB", (s, s), BG_A), g)
    tile = tile.convert("RGBA")

    if dots:
        # Halftone field: dots grow toward the bottom-left corner, tinted with the palette.
        layer = Image.new("RGBA", (s, s), (0, 0, 0, 0))
        d = ImageDraw.Draw(layer)
        step = s / 19.0
        n = int(s / step) + 2
        for iy in range(n):
            for ix in range(n):
                x = (ix + (0.5 if iy % 2 else 0.0)) * step
                y = iy * step
                u, v = x / s, y / s
                f = max(0.0, 1.0 - math.hypot(u - 0.0, v - 1.0) / 1.05)   # bottom-left emphasis
                f = f ** 1.6
                r = step * 0.42 * f
                if r < step * 0.05:
                    continue
                col = ramp(1.0 - v)
                d.ellipse([x - r, y - r, x + r, y + r], fill=col + (int(70 * f + 20),))
        tile = Image.alpha_composite(tile, layer)

    # Soft top highlight and a hairline inner border.
    hl = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    hd = ImageDraw.Draw(hl)
    hd.ellipse([s * 0.05, -s * 0.55, s * 0.95, s * 0.30], fill=(255, 140, 170, 26))
    hl = hl.filter(ImageFilter.GaussianBlur(s * 0.12))
    tile = Image.alpha_composite(tile, hl)
    border = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    bw = max(1, int(s * 0.012))
    ImageDraw.Draw(border).rounded_rectangle(
        [margin + bw / 2, margin + bw / 2, s - 1 - margin - bw / 2, s - 1 - margin - bw / 2],
        radius=radius, outline=(255, 255, 255, 30), width=bw)
    tile = Image.alpha_composite(tile, border)

    out = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    out.paste(tile, (0, 0), rounded_mask(s, margin, radius))
    return out


def mark(s, R, W, arrow=True):
    """The C / conversion arrow, as an RGBA layer."""
    layer = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    c = s / 2.0
    box = [c - R - W / 2, c - R - W / 2, c + R + W / 2, c + R + W / 2]
    head_len = W * 1.0
    # Leave room for the arrow head at the end of the arc.
    end = ARC_END - (math.degrees(head_len * 0.35 / R) if arrow else 0.0)
    steps = 240
    span = end - ARC_START
    for i in range(steps):
        a0 = ARC_START + span * i / steps
        a1 = ARC_START + span * (i + 1) / steps + 0.8
        d.arc(box, a0, min(a1, end), fill=ramp(i / steps) + (255,), width=int(round(W)))

    def pt(deg, rad):
        t = math.radians(deg)
        return c + rad * math.cos(t), c + rad * math.sin(t)

    # Round cap at the start.
    x, y = pt(ARC_START, R)
    d.ellipse([x - W / 2, y - W / 2, x + W / 2, y + W / 2], fill=ramp(0.0) + (255,))
    if arrow:
        t = math.radians(end)
        px, py = c + R * math.cos(t), c + R * math.sin(t)
        nx, ny = math.cos(t), math.sin(t)          # radial
        tx, ty = -math.sin(t), math.cos(t)         # clockwise tangent
        half = W * 0.88
        tip = (px + tx * head_len, py + ty * head_len)
        d.polygon([(px + nx * half - tx * 1.0, py + ny * half - ty * 1.0), tip,
                   (px - nx * half - tx * 1.0, py - ny * half - ty * 1.0)], fill=PINK + (255,))
    else:
        x, y = pt(end, R)
        d.ellipse([x - W / 2, y - W / 2, x + W / 2, y + W / 2], fill=ramp(1.0) + (255,))
    return layer


def render(size):
    small = size <= 32
    ss = 8 if size <= 64 else 4
    s = size * ss
    margin = 0 if small else s * 0.035
    radius = s * (0.2 if small else 0.225)
    img = background(s, margin, radius, dots=not small)
    R = s * (0.27 if small else 0.255)
    W = s * (0.19 if small else 0.135)
    m = mark(s, R, W, arrow=True)
    if not small:
        glow = m.filter(ImageFilter.GaussianBlur(s * 0.045))
        glow = Image.blend(Image.new("RGBA", (s, s), (0, 0, 0, 0)), glow, 0.75)
        img = Image.alpha_composite(img, glow)
        # Thin dark rim so the mark separates from the dots.
        rim = m.filter(ImageFilter.MaxFilter(5 if ss == 4 else 9))
        rim_dark = Image.new("RGBA", (s, s), (6, 6, 8, 0))
        rim_dark.putalpha(ImageChops.multiply(rim.getchannel("A"), Image.new("L", (s, s), 150)))
        img = Image.alpha_composite(img, rim_dark)
    img = Image.alpha_composite(img, m)
    return img.resize((size, size), Image.LANCZOS)


def main():
    sizes = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]
    frames = {n: render(n) for n in sizes}
    ico = os.path.join(HERE, "c-onversor.ico")
    frames[256].save(ico, format="ICO", sizes=[(n, n) for n in sizes],
                     append_images=[frames[n] for n in sizes if n != 256])
    ui_public = os.path.join(ROOT, "ui", "public")
    if os.path.isdir(ui_public):
        frames[64].save(os.path.join(ui_public, "app-icon.png"))
    if len(sys.argv) > 1:   # optional preview sheet path
        sheet = Image.new("RGBA", (sum(sizes) + 10 * len(sizes) + 10, 276), (40, 40, 44, 255))
        x = 10
        for n in sizes:
            sheet.alpha_composite(frames[n], (x, 10))
            x += n + 10
        big = render(512)
        sheet2 = Image.new("RGBA", (sheet.width, 276 + 532), (40, 40, 44, 255))
        sheet2.alpha_composite(sheet, (0, 0))
        sheet2.alpha_composite(big, (10, 286))
        sheet2.save(sys.argv[1])
    print("wrote", ico)


if __name__ == "__main__":
    main()
