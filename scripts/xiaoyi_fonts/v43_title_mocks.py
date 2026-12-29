"""V43 title style mocks: 4 variants of 查价格。 on the home page.

Base = current home art (mic icon + borders already fixed in V42),
datetime added, NO version label (店主: hide V42 on home),
promo pill content group (门店精选 + scroll window) centred.
Corner tag 款N is for picking only, not for firmware.
"""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont, ImageFilter

ROOT = Path(__file__).resolve().parents[2]
ART = ROOT / 'scripts/v40_art'
OUT = ROOT.parents[2] / 'files'
BOLD = '/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc'
SERIF = '/usr/share/fonts/opentype/noto/NotoSerifCJK-Bold.ttc'
REG = '/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc'
SC = 2
INK = (30, 48, 74)
NAVY = (24, 52, 96)
BLUE = (38, 124, 244)
RED = (214, 48, 49)
MUTED = (82, 105, 133)
BORDER = (169, 194, 228)
SS = 3


def font(path, size):
    return ImageFont.truetype(path, size, index=SC)


def base():
    im = Image.open(ART / 'home.jpg').convert('RGB')
    d = ImageDraw.Draw(im)
    # cover baked title 想查什么？ (x28..430, y92..180) with the
    # local background gradient sampled from the left edge rows
    px = im.load()
    for y in range(90, 244):
        c = px[16, y]
        for x in range(24, 436):
            # feather the right edge into the Xiaoyang photo side
            if x > 400:
                t = (x - 400) / 36
                o = px[x, y]
                px[x, y] = tuple(int(c[i] * (1 - t) + o[i] * t) for i in range(3))
            else:
                px[x, y] = c
    d = ImageDraw.Draw(im)
    # redraw wake hint lower, clear of the bigger title zone
    d.text((34, 196), '喊一声「你好小易」，', font=font(REG, 23), fill=MUTED)
    d.text((34, 224), '或输入商品条码后6位。', font=font(REG, 23), fill=MUTED)
    # datetime (V42 format), no version label
    d.text((34, 42), '2026年12月28日 12:07 星期一', font=font(BOLD, 26), fill=INK)
    # promo pill: redraw interior, centre the whole group
    # group = 门店精选 label (92) + gap 16 + scroll window (460) = 568
    d.rounded_rectangle([34, 412, 765, 463], radius=26,
                        fill=(254, 255, 255), outline=BORDER, width=2)
    gx = (800 - 568) // 2          # 116
    d.text((gx, 438), '门店精选', font=font(BOLD, 23),
           fill=(196, 106, 20), anchor='lm')
    promo = '欢迎光临易站便利店 · 今日促销请见店内海报'
    f = font(REG, 23)
    layer = Image.new('RGBA', (460, 48), (0, 0, 0, 0))
    ld = ImageDraw.Draw(layer)
    ld.text((-90, 24), promo + '        ' + promo, font=f, fill=MUTED, anchor='lm')
    im.paste(layer, (gx + 108, 414), layer)
    d = ImageDraw.Draw(im)
    d.rounded_rectangle([34, 412, 765, 463], radius=26, outline=BORDER, width=2)
    return im


def tag(im, n):
    d = ImageDraw.Draw(im)
    d.rounded_rectangle([706, 12, 782, 48], radius=18, fill=(38, 124, 244))
    d.text((744, 30), f'款{n}', font=font(BOLD, 22), fill=(255, 255, 255), anchor='mm')
    return im


def style1():
    """A: extra-bold navy, red full stop, red accent bar."""
    im = base()
    big = Image.new('RGBA', (800 * SS, 480 * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    f = font(BOLD, 80 * SS)
    d.text((32 * SS, 92 * SS), '查价格', font=f, fill=NAVY)
    w = d.textlength('查价格', font=f)
    d.text((32 * SS + w, 92 * SS), '。', font=f, fill=RED)
    d.rounded_rectangle([36 * SS, 185 * SS, 36 * SS + w * 0.62, 192 * SS],
                        radius=4 * SS, fill=RED)
    im.paste(big.resize((800, 480), Image.LANCZOS), (0, 0),
             big.resize((800, 480), Image.LANCZOS))
    return tag(im, 1)


def style2():
    """B: tilted price-tag badge with ¥."""
    im = base()
    tag_im = Image.new('RGBA', (380 * SS, 118 * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(tag_im)
    # tag body: rounded rect with pointed left end
    pts = [(54, 10), (356, 10), (356, 108), (54, 108), (14, 59)]
    d.polygon([(x * SS, y * SS) for x, y in pts], fill=(38, 116, 230, 255))
    d.ellipse([32 * SS, 46 * SS, 56 * SS, 70 * SS], fill=(240, 247, 255, 255))
    d.ellipse([38 * SS, 52 * SS, 50 * SS, 64 * SS], outline=(38, 116, 230, 255),
              width=3 * SS)
    d.text((208 * SS, 46 * SS), '查价格', font=font(BOLD, 54 * SS),
           fill=(255, 255, 255), anchor='mm')
    d.text((208 * SS, 90 * SS), '¥ 先看价 · 再买单', font=font(BOLD, 19 * SS),
           fill=(205, 226, 255), anchor='mm')
    tag_im = tag_im.resize((344, 107), Image.LANCZOS).rotate(
        5, resample=Image.BICUBIC, expand=True)
    im.paste(tag_im, (28, 74), tag_im)
    return tag(im, 2)


def style3():
    """C: blue-violet gradient text with soft glow."""
    im = base()
    mask = Image.new('L', (800 * SS, 480 * SS), 0)
    md = ImageDraw.Draw(mask)
    f = font(BOLD, 80 * SS)
    md.text((32 * SS, 92 * SS), '查价格。', font=f, fill=255)
    grad = Image.new('RGB', (800 * SS, 480 * SS))
    gd = ImageDraw.Draw(grad)
    c1, c2 = (30, 110, 240), (150, 80, 220)
    for x in range(0, 800 * SS, 4):
        t = min(1.0, x / (430 * SS))
        gd.rectangle([x, 0, x + 4, 480 * SS],
                     fill=tuple(int(c1[i] * (1 - t) + c2[i] * t) for i in range(3)))
    glow_mask = mask.resize((800, 480), Image.LANCZOS).filter(
        ImageFilter.GaussianBlur(7))
    glow = Image.new('RGBA', (800, 480), (90, 110, 240, 0))
    glow.putalpha(glow_mask.point(lambda a: a * 3 // 5))
    im.paste(glow, (0, 0), glow)
    text_layer = Image.new('RGBA', (800, 480), (0, 0, 0, 0))
    text_layer.paste(grad.resize((800, 480), Image.LANCZOS), (0, 0),
                     mask.resize((800, 480), Image.LANCZOS))
    im.paste(text_layer, (0, 0), text_layer)
    return tag(im, 3)


def style4():
    """D: outlined 3D layered text, red accent dot."""
    im = base()
    big = Image.new('RGBA', (800 * SS, 480 * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    f = font(SERIF, 78 * SS)
    for dx, dy, col in [(7, 7, RED), (4, 4, (120, 170, 240))]:
        d.text(((32 + dx) * SS, (94 + dy) * SS), '查价格', font=f, fill=col)
    d.text((32 * SS, 94 * SS), '查价格', font=f, fill=(255, 255, 255),
           stroke_width=3 * SS, stroke_fill=NAVY)
    w = d.textlength('查价格', font=f)
    d.ellipse([(42 * SS + w), 162 * SS, (62 * SS + w), 182 * SS], fill=RED)
    small = big.resize((800, 480), Image.LANCZOS)
    im.paste(small, (0, 0), small)
    return tag(im, 4)


if __name__ == '__main__':
    for i, fn in enumerate([style1, style2, style3, style4], 1):
        fn().save(OUT / f'xiaoyi-v43-title{i}-mock.png')
        print('saved', OUT / f'xiaoyi-v43-title{i}-mock.png')
