"""V43 final home art: 店主 picked bubble style 1 (soap bubble).

Bakes the bubble + wake-hint pill + clean promo pill into home.jpg.
Date/time and promo label/scroll stay dynamic in firmware
(v40_ui.inc), so they are NOT baked here. Also renders the final
home mock with those dynamic parts simulated, no corner tag.
"""
import sys
from pathlib import Path
from PIL import Image, ImageDraw, ImageFilter

ROOT = Path(__file__).resolve().parents[2]
ART = ROOT / 'scripts/v40_art'
OUT = ROOT.parents[2] / 'files'
sys.path.insert(0, str(ROOT / 'scripts/xiaoyi_fonts'))
import v43_bubble_mocks as bm  # noqa: E402


def art_base():
    im = Image.open(ART / 'home.jpg').convert('RGB')
    px = im.load()
    # cover baked old title + hint zone, feather into photo side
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
    # wake hint pill (baked, static text)
    d.rounded_rectangle([30, 220, 452, 252], radius=16,
                        fill=(255, 255, 255), outline=bm.BORDER, width=1)
    d.text((241, 236), '喊一声「你好小易」，或输入商品条码后6位。',
           font=bm.font(bm.REG, 20), fill=bm.MUTED, anchor='mm')
    # clean promo pill; label + scrolling text are dynamic in firmware
    d.rounded_rectangle([34, 412, 765, 463], radius=26,
                        fill=(254, 255, 255), outline=bm.BORDER, width=2)
    return im


def bubble1(im):
    layer = bm.overlay()
    d = ImageDraw.Draw(layer)
    bm.trail(d, 1)
    box = bm.bubble_box(bm.BC[0], bm.BC[1], bm.BW, bm.BH)
    d.ellipse(box, fill=(255, 255, 255, 46))
    cols = [(120, 200, 250), (170, 150, 250), (250, 160, 200),
            (250, 205, 140), (150, 230, 190), (120, 200, 250)]
    for i, col in enumerate(cols):
        d.arc(box, i * 60 - 30, i * 60 + 34, fill=col + (235,), width=5 * bm.SS)
    inner = bm.bubble_box(bm.BC[0], bm.BC[1], bm.BW - 14, bm.BH - 14)
    d.ellipse(inner, outline=(255, 255, 255, 130), width=2 * bm.SS)
    hl = bm.overlay()
    hd = ImageDraw.Draw(hl)
    bm.highlight(hd, bm.BC[0], bm.BC[1], bm.BW, bm.BH, 150)
    layer.alpha_composite(hl.filter(ImageFilter.GaussianBlur(6 * bm.SS)))
    d = ImageDraw.Draw(layer)
    d.text((bm.BC[0] * bm.SS, (bm.BC[1] + 2) * bm.SS), '查价格',
           font=bm.font(bm.BOLD, 62 * bm.SS), fill=bm.NAVY + (255,), anchor='mm')
    return bm.finish(im, layer)


def mock(art):
    """Simulate dynamic clock + promo over the baked art."""
    im = art.copy()
    d = ImageDraw.Draw(im)
    d.text((34, 26), '2026年12月28日 12:07 星期一',
           font=bm.font(bm.BOLD, 24), fill=bm.INK)
    gx = (800 - 568) // 2
    d.text((gx, 438), '门店精选', font=bm.font(bm.BOLD, 23),
           fill=(196, 106, 20), anchor='lm')
    promo = '欢迎光临易站便利店 · 今日促销请见店内海报'
    layer = Image.new('RGBA', (460, 48), (0, 0, 0, 0))
    ld = ImageDraw.Draw(layer)
    ld.text((-90, 24), promo + '        ' + promo,
            font=bm.font(bm.REG, 23), fill=bm.MUTED, anchor='lm')
    im.paste(layer, (gx + 108, 414), layer)
    d = ImageDraw.Draw(im)
    d.rounded_rectangle([34, 412, 765, 463], radius=26, outline=bm.BORDER, width=2)
    return im


if __name__ == '__main__':
    art = bubble1(art_base())
    art.save(ART / 'home.jpg', quality=92)
    print('saved', ART / 'home.jpg')
    mock(art).save(OUT / 'xiaoyi-v43-home-mock.png')
    print('saved', OUT / 'xiaoyi-v43-home-mock.png')
