"""Y2K-sticker style HOME-menu banners (256x128) for readDS and StreetCast."""
import sys, math
from PIL import Image, ImageDraw, ImageFilter, ImageFont, ImageChops

SS = 8                      # supersampling
W, H = 256, 128
ACC = (0x1F, 0xA9, 0xFF)
ACC_HI = (0x8F, 0xDB, 0xFF)
PLATE = (5, 7, 12)
SHEAR = 0.16

GLYPHS = {  # polylines on a 4 x 6 grid, y down
    'R': [[(0, 6), (0, 0), (3, 0), (4, 1), (4, 3), (0, 3)], [(2, 3), (4, 6)]],
    'E': [[(4, 0), (0, 0), (0, 6), (4, 6)], [(0, 3), (3, 3)]],
    'A': [[(0, 6), (0, 1), (1, 0), (4, 0), (4, 6)], [(0, 3.6), (4, 3.6)]],
    'D': [[(0, 0), (3, 0), (4, 1), (4, 6), (0, 6), (0, 0)]],
    'S': [[(4, 0), (1, 0), (0, 1), (0, 3), (4, 3), (4, 5), (3, 6), (0, 6)]],
    'T': [[(0, 0), (4, 0)], [(2, 0), (2, 6)]],
    'C': [[(4, 0), (1, 0), (0, 1), (0, 6), (4, 6)]],
}


class Canvas:
    def __init__(self):
        self.m = Image.new('L', (W * SS, H * SS), 0)
        self.d = ImageDraw.Draw(self.m)

    def seg(self, pts, w, closed=False):
        """Stroke with square ends and corners (round where a diagonal meets)."""
        P = [(x * SS, y * SS) for x, y in pts]
        w *= SS
        n = len(P)
        for i in range(n - 1):
            self.d.line([P[i], P[i + 1]], fill=255, width=int(round(w)))
        for i, (x, y) in enumerate(P):
            nb = []
            if i > 0: nb.append(P[i - 1])
            if i < n - 1: nb.append(P[i + 1])
            diag = any(abs(a - x) > 1 and abs(b - y) > 1 for a, b in nb)
            box = [x - w / 2, y - w / 2, x + w / 2, y + w / 2]
            (self.d.ellipse if diag else self.d.rectangle)(box, fill=255)

    def poly(self, pts):
        self.d.polygon([(x * SS, y * SS) for x, y in pts], fill=255)

    def ring(self, cx, cy, r, w):
        self.d.ellipse([(cx - r) * SS, (cy - r) * SS, (cx + r) * SS, (cy + r) * SS], outline=255, width=int(w * SS))

    def ellipse(self, cx, cy, rx, ry, w):
        self.d.ellipse([(cx - rx) * SS, (cy - ry) * SS, (cx + rx) * SS, (cy + ry) * SS], outline=255, width=int(w * SS))

    def dot(self, cx, cy, r):
        self.d.ellipse([(cx - r) * SS, (cy - r) * SS, (cx + r) * SS, (cy + r) * SS], fill=255)

    def text(self, x, y, s, size, spacing=1.0, anchor='l'):
        f = ImageFont.truetype('/System/Library/Fonts/Menlo.ttc', int(size * SS), index=1)
        adv = [f.getlength(c) + spacing * SS for c in s]
        total = sum(adv) - spacing * SS
        px = x * SS - (total if anchor == 'r' else 0)
        for c, a in zip(s, adv):
            self.d.text((px, y * SS), c, fill=255, font=f)
            px += a
        return total / SS


def word(c, s, x, y, lw, lh, gap, stroke):
    """Sheared techno lettering; returns the x where the word ends."""
    for ch in s:
        for line in GLYPHS[ch]:
            pts = []
            for gx, gy in line:
                py = y + stroke / 2 + gy / 6 * (lh - stroke)
                px = x + stroke / 2 + gx / 4 * (lw - stroke) + (y + lh - py) * SHEAR
                pts.append((px, py))
            c.seg(pts, stroke)
        x += lw + gap
    return x - gap


def hazard(c, x0, x1, y, h, bar=4.0, gap=3.2):
    x = x0
    while x + bar + h * 0.9 <= x1:
        c.poly([(x + h * 0.9, y), (x + h * 0.9 + bar, y), (x + bar, y + h), (x, y + h)])
        x += bar + gap


def frame(c, title, right):
    r = 9
    c.d.rounded_rectangle([3 * SS, 3 * SS, (W - 3) * SS, (H - 3) * SS], radius=r * SS, outline=255, width=int(1.6 * SS))
    c.seg([(3, 20), (W - 3, 20)], 1.4)
    # window "x" box
    c.seg([(11, 8), (19, 8), (19, 16), (11, 16), (11, 8)], 1.2)
    c.seg([(13.2, 10.2), (16.8, 13.8)], 1.2)
    c.seg([(16.8, 10.2), (13.2, 13.8)], 1.2)
    c.text(25, 7.6, title, 7.2, spacing=1.3)
    c.text(W - 11, 7.6, right, 7.2, spacing=1.3, anchor='r')


def emblem_book(c, cx, cy):
    c.ring(cx, cy, 37, 3.2)
    c.ring(cx, cy, 31.5, 1.0)
    for sgn in (-1, 1):
        spine_t, spine_b = (cx, cy - 12), (cx, cy + 19)
        out_t, out_b = (cx + sgn * 24, cy - 17), (cx + sgn * 24, cy + 12)
        c.seg([spine_t, out_t, out_b, spine_b], 2.2)
        for k in range(1, 5):          # page lines, like wing ribs
            t = k / 5
            a = (cx + sgn * 5, spine_t[1] + (spine_b[1] - spine_t[1]) * t - 1)
            b = (cx + sgn * 19.5, out_t[1] + (out_b[1] - out_t[1]) * t)
            c.seg([a, b], 1.2)
    c.seg([(cx, cy - 12), (cx, cy + 19)], 2.2)
    # tick marks on the ring
    for ang in (-90, 0, 90, 180):
        a = math.radians(ang)
        c.seg([(cx + math.cos(a) * 37, cy + math.sin(a) * 37), (cx + math.cos(a) * 42, cy + math.sin(a) * 42)], 2.0)


def emblem_globe(c, cx, cy):
    c.ring(cx, cy, 37, 3.2)
    R = 31.5
    c.ring(cx, cy, R, 1.0)
    for rx in (R * 0.36, R * 0.72):      # meridians
        c.ellipse(cx, cy, rx, R, 1.2)
    for dy in (-0.5, 0.5):               # latitudes
        hw = R * math.sqrt(1 - dy * dy)
        c.seg([(cx - hw, cy + dy * R), (cx + hw, cy + dy * R)], 1.2)
    c.seg([(cx - R, cy), (cx + R, cy)], 1.2)
    # broadcast core
    c.d.ellipse([(cx - 11) * SS, (cy - 11) * SS, (cx + 11) * SS, (cy + 11) * SS], fill=0)
    c.ring(cx, cy, 10.5, 2.0)
    c.dot(cx, cy, 4.6)
    for ang in (-90, 0, 90, 180):
        a = math.radians(ang)
        c.seg([(cx + math.cos(a) * 37, cy + math.sin(a) * 37), (cx + math.cos(a) * 42, cy + math.sin(a) * 42)], 2.0)


def render(c, out):
    m = c.m
    big = Image.new('RGBA', m.size, PLATE + (0,))
    plate = Image.new('L', m.size, 0)
    ImageDraw.Draw(plate).rounded_rectangle([3 * SS, 3 * SS, (W - 3) * SS, (H - 3) * SS], radius=9 * SS, fill=255)
    img = Image.new('RGB', m.size, PLATE)
    # faint scanlines inside the plate
    sl = Image.new('L', m.size, 0)
    sd = ImageDraw.Draw(sl)
    for y in range(22, H - 4, 3):
        sd.rectangle([4 * SS, y * SS, (W - 4) * SS, y * SS + SS * 0.9], fill=255)
    img = Image.composite(Image.new('RGB', m.size, (10, 16, 26)), img, sl)

    def add(layer_mask, colour, gain):
        nonlocal img
        lay = Image.merge('RGB', [layer_mask.point(lambda v, k=k: min(255, int(v * k / 255 * gain))) for k in colour])
        img = ImageChops.add(img, lay)

    add(m.filter(ImageFilter.GaussianBlur(6.0 * SS)), ACC, 0.4)     # wide halo
    add(m.filter(ImageFilter.GaussianBlur(2.0 * SS)), ACC, 0.75)     # tight glow
    core = Image.composite(Image.new('RGB', m.size, ACC), img, m)
    img = core
    inner = m.filter(ImageFilter.MinFilter(2 * (SS // 4) + 1)).filter(ImageFilter.GaussianBlur(0.35 * SS))
    img = Image.composite(Image.new('RGB', m.size, ACC_HI), img, inner.point(lambda v: int(v * 0.85)))

    # alpha: plate plus a soft glow spill just outside it
    alpha = ImageChops.lighter(plate, plate.filter(ImageFilter.GaussianBlur(2.0 * SS)).point(lambda v: min(255, int(v * 1.2))))
    rgba = img.convert('RGBA'); rgba.putalpha(alpha)
    small = rgba.resize((W, H), Image.LANCZOS)
    small.save(out)
    # A larger copy for the README (the console banner itself is 256 x 128).
    rgba.resize((W * 3, H * 3), Image.LANCZOS).save(out.replace('.png', '@3x.png'))


def readds(out):
    c = Canvas()
    frame(c, 'RDS-01 // AUDIOBOOK', 'SIDE A')
    emblem_book(c, 57, 73)
    lw, lh, gap, st = 17, 27, 6, 5
    word(c, 'READ', 110, 30, lw, lh, gap, st)
    hazard(c, 206, 248, 30, 9)
    c.text(210, 45, 'VOL', 7.2, spacing=1.2)
    c.text(210, 53.5, '.01', 7.2, spacing=1.2)
    e = word(c, 'DS', 110, 64, lw, lh, gap, st)
    hazard(c, e + 6, 248, 64 + lh - 11, 11)
    c.text(e + 12, 65, 'LO >> HI', 7.2, spacing=1.2)
    c.text(110, 101, 'HELD LIKE A BOOK / 3DS', 7.6, spacing=1.5)
    c.seg([(110, 114.5), (246, 114.5)], 1.2)
    render(c, out)


def streetcast(out):
    c = Canvas()
    frame(c, 'STC-02 // PODCAST', 'SIDE B')
    emblem_globe(c, 57, 73)
    lw, lh, gap, st = 17, 27, 6, 5
    word(c, 'STREET', 110, 30, lw, lh, gap, st)
    e = word(c, 'CAST', 110, 64, lw, lh, gap, st)
    hazard(c, e + 6, 248, 64 + lh - 11, 11)
    c.text(e + 12, 67, 'HI >> LO', 7.2, spacing=1.2)
    c.text(110, 101, 'SIGNAL FROM THE STREET / 3DS', 7.6, spacing=0.4)
    c.seg([(110, 114.5), (246, 114.5)], 1.2)
    render(c, out)


if __name__ == '__main__':
    readds(sys.argv[1])
    streetcast(sys.argv[2])
