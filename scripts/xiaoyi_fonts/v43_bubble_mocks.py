"""V43 bubble title mocks: Xiaoyang blows a bubble with 查价格 inside.

3 variants on the home page. Corner tag is for picking only.
Mouth approx (588, 206) in 800x480. Main bubble centre (238, 138).
"""
from pathlib import Path
import math
from PIL import Image, ImageDraw, ImageFont, ImageFilter

ROOT = Path(__file__).resolve().parents[2]
ART = ROOT / 'scripts/v40_art'
OUT = ROOT.parents[2] / 'files'
BOLD = '/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc'
REG = '/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc'
SC = 2
INK = (30, 48, 74)
NAVY = (24, 52, 96)
MUTED = (82, 105, 133)
BORDER = (169, 194, 228)
SS = 3
MOUTH = (600, 205)
BC = (232, 136)          # main bubble centre
BW, BH = 340, 158        # main bubble size


def font(path, size):
    return ImageFont.truetype(path, size, index=SC)


def base():
    im = Image.open(ART / 'home.jpg').convert('RGB')
    px = im.load()
    # cover baked title + old hint zone, feather into photo side
    for y in range(84, 256):
        c = px[16, y]
        for x in range(24, 440):
            if x > 404:
                t = (x - 404) / 36
                o = px[x, y]
                px[x, y] = tuple(int(c[i] * (1 - t) + o[i] * t) for i in range(3))
            else:
                px[x, y] = c
    d = ImageDraw.Draw(im)
    d.text((34, 26), '2026年12月28日 12:07 星期一', font=font(BOLD, 24), fill=INK)
    # wake hint on a soft pill below bubble, above buttons
    d.rounded_rectangle([30, 220, 452, 252], radius=16,
                        fill=(255, 255, 255), outline=BORDER, width=1)
    d.text((241, 236), '喊一声「你好小易」，或输入商品条码后6位。',
           font=font(REG, 20), fill=MUTED, anchor='mm')
    # promo pill centred group (same as V43 title mocks)
    d.rounded_rectangle([34, 412, 765, 463], radius=26,
                        fill=(254, 255, 255), outline=BORDER, width=2)
    gx = (800 - 568) // 2
    d.text((gx, 438), '门店精选', font=font(BOLD, 23),
           fill=(196, 106, 20), anchor='lm')
    promo = '欢迎光临易站便利店 · 今日促销请见店内海报'
    layer = Image.new('RGBA', (460, 48), (0, 0, 0, 0))
    ld = ImageDraw.Draw(layer)
    ld.text((-90, 24), promo + '        ' + promo,
            font=font(REG, 23), fill=MUTED, anchor='lm')
    im.paste(layer, (gx + 108, 414), layer)
    d = ImageDraw.Draw(im)
    d.rounded_rectangle([34, 412, 765, 463], radius=26, outline=BORDER, width=2)
    return im


def tag(im, n):
    d = ImageDraw.Draw(im)
    d.rounded_rectangle([706, 12, 782, 48], radius=18, fill=(38, 124, 244))
    d.text((744, 30), f'款{n}', font=font(BOLD, 22),
           fill=(255, 255, 255), anchor='mm')
    return im


def overlay():
    return Image.new('RGBA', (800 * SS, 480 * SS), (0, 0, 0, 0))


def finish(im, layer):
    small = layer.resize((800, 480), Image.LANCZOS)
    im.paste(small, (0, 0), small)
    return im


def bubble_box(cx, cy, w, h):
    return [(cx - w / 2) * SS, (cy - h / 2) * SS,
            (cx + w / 2) * SS, (cy + h / 2) * SS]


def highlight(d, cx, cy, w, h, alpha=170):
    """Soft crescent highlight upper-left inside bubble."""
    box = bubble_box(cx - w * 0.20, cy - h * 0.24, w * 0.42, h * 0.34)
    d.ellipse(box, fill=(255, 255, 255, alpha))


def trail(d, style):
    """Small bubbles from mouth toward main bubble right edge."""
    pts = [(566, 201, 9), (528, 191, 14), (482, 176, 20), (434, 159, 26)]
    for cx, cy, r in pts:
        box = bubble_box(cx, cy, r * 2, r * 2)
        if style == 1:
            d.ellipse(box, fill=(255, 255, 255, 40),
                      outline=(140, 200, 245, 220), width=3 * SS)
            d.arc(box, 200, 320, fill=(245, 150, 200, 200), width=3 * SS)
            d.ellipse(bubble_box(cx - r * 0.35, cy - r * 0.4, r * 0.55, r * 0.35),
                      fill=(255, 255, 255, 190))
        elif style == 3:
            d.ellipse(box, fill=(96, 120, 240, 235))
            d.ellipse(bubble_box(cx - r * 0.35, cy - r * 0.4, r * 0.55, r * 0.35),
                      fill=(255, 255, 255, 170))


def style1():
    """Soap bubble: transparent, rainbow rim, navy text."""
    im = base()
    layer = overlay()
    d = ImageDraw.Draw(layer)
    trail(d, 1)
    box = bubble_box(BC[0], BC[1], BW, BH)
    d.ellipse(box, fill=(255, 255, 255, 46))
    # rainbow rim: coloured arcs
    cols = [(120, 200, 250), (170, 150, 250), (250, 160, 200),
            (250, 205, 140), (150, 230, 190), (120, 200, 250)]
    for i, col in enumerate(cols):
        d.arc(box, i * 60 - 30, i * 60 + 34, fill=col + (235,), width=5 * SS)
    inner = bubble_box(BC[0], BC[1], BW - 14, BH - 14)
    d.ellipse(inner, outline=(255, 255, 255, 130), width=2 * SS)
    hl = overlay()
    hd = ImageDraw.Draw(hl)
    highlight(hd, BC[0], BC[1], BW, BH, 150)
    layer.alpha_composite(hl.filter(ImageFilter.GaussianBlur(6 * SS)))
    d = ImageDraw.Draw(layer)
    d.text((BC[0] * SS, (BC[1] + 2) * SS), '查价格',
           font=font(BOLD, 62 * SS), fill=NAVY + (255,), anchor='mm')
    return tag(finish(im, layer), 1)


def style2():
    """Comic speech bubble: white, navy outline, tail to mouth."""
    im = base()
    layer = overlay()
    d = ImageDraw.Draw(layer)
    # tail first so bubble body covers its base
    tail = [(378, 156), (392, 194), MOUTH]
    d.polygon([(x * SS, y * SS) for x, y in tail],
              fill=(255, 255, 255, 255), outline=NAVY + (255,), width=4 * SS)
    box = bubble_box(BC[0], BC[1], BW, BH)
    d.ellipse(box, fill=(255, 255, 255, 255), outline=NAVY + (255,),
              width=4 * SS)
    # cover tail outline crossing bubble interior
    d.ellipse(bubble_box(BC[0], BC[1], BW - 10, BH - 10),
              fill=(255, 255, 255, 255))
    d.text((BC[0] * SS, (BC[1] + 2) * SS), '查价格',
           font=font(BOLD, 62 * SS), fill=(30, 105, 220, 255), anchor='mm')
    return tag(finish(im, layer), 2)


def style3():
    """Glossy blue-violet solid bubble, white text."""
    im = base()
    layer = overlay()
    d = ImageDraw.Draw(layer)
    trail(d, 3)
    # vertical gradient clipped to ellipse
    grad = Image.new('RGBA', (800 * SS, 480 * SS), (0, 0, 0, 0))
    gd = ImageDraw.Draw(grad)
    top, bot = (86, 150, 250), (128, 84, 228)
    y0, y1 = int((BC[1] - BH / 2) * SS), int((BC[1] + BH / 2) * SS)
    for y in range(y0, y1):
        t = (y - y0) / max(1, y1 - y0)
        gd.line([(0, y), (800 * SS, y)],
                fill=tuple(int(top[i] * (1 - t) + bot[i] * t) for i in range(3)) + (255,))
    mask = Image.new('L', (800 * SS, 480 * SS), 0)
    md = ImageDraw.Draw(mask)
    md.ellipse(bubble_box(BC[0], BC[1], BW, BH), fill=255)
    layer.paste(grad, (0, 0), mask)
    d = ImageDraw.Draw(layer)
    d.ellipse(bubble_box(BC[0], BC[1], BW, BH),
              outline=(255, 255, 255, 160), width=3 * SS)
    hl = overlay()
    hd = ImageDraw.Draw(hl)
    highlight(hd, BC[0], BC[1], BW, BH, 120)
    layer.alpha_composite(hl.filter(ImageFilter.GaussianBlur(7 * SS)))
    d = ImageDraw.Draw(layer)
    d.text((BC[0] * SS, (BC[1] + 2) * SS), '查价格',
           font=font(BOLD, 62 * SS), fill=(255, 255, 255, 255), anchor='mm')
    return tag(finish(im, layer), 3)


if __name__ == '__main__':
    for i, fn in enumerate([style1, style2, style3], 1):
        fn().save(OUT / f'xiaoyi-v43-bubble{i}-mock.png')
        print('saved', OUT / f'xiaoyi-v43-bubble{i}-mock.png')
