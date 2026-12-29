"""V44 home art: 店主's new home image, verbatim composition.

Source: 本地首页设计图 (1619x971,
same aspect as 800x480). Baked date/time is erased (firmware draws
it dynamically, same spot/style) and the baked promo scrolling text
is erased (firmware scrolls it dynamically). The baked orange
'门店精选' label stays. Everything else -- big 查价格 title, wake
hint, both buttons, Xiaoyang -- is the image as 店主 sent it.

Promo geometry: baked label spans x~106-202; firmware scroll window
x224-694, so label+window group centre = (106+694)/2 = 400 = pill
centre. Pill y405-457, centre y431.
"""
import sys
from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
ART = ROOT / 'scripts/v40_art'
OUT = ROOT.parents[2] / 'files'
SRC = Path('home-source.png')
sys.path.insert(0, str(ROOT / 'scripts/xiaoyi_fonts'))
import v43_bubble_mocks as bm  # noqa: E402

CREAM = (255, 252, 248)


def art_base():
    im = Image.open(SRC).convert('RGB').resize((800, 480), Image.LANCZOS)
    px = im.load()
    # Erase baked date/time (x40-352, y19-39): extend each row's
    # clean left-edge background colour, feather back to the photo
    # diagonal between x360-445.
    for y in range(0, 58):
        c0 = px[12, y]    # clean near-white at left edge
        c1 = px[425, y]   # clean pale-blue wedge right of the date
        for x in range(24, 446):
            if x > 425:
                t = (x - 425) / 21
                o = px[x, y]
                px[x, y] = tuple(int(c1[i] * (1 - t) + o[i] * t) for i in range(3))
            else:
                t = ((x - 24) / 401) ** 1.5
                px[x, y] = tuple(int(c0[i] * (1 - t) + c1[i] * t) for i in range(3))
    d = ImageDraw.Draw(im)
    # Erase baked promo scrolling text, keep the orange label and
    # the pill shape: refill pill interior right of the label.
    d.rounded_rectangle([212, 407, 780, 455], radius=24, fill=CREAM)
    # restore pill outline on the refilled stretch
    d.rounded_rectangle([18, 405, 782, 457], radius=26,
                        outline=(205, 225, 245), width=2)
    return im


def mock(art):
    """Simulate dynamic clock + promo scroll over the baked art."""
    im = art.copy()
    d = ImageDraw.Draw(im)
    d.text((40, 17), '2026年12月28日 12:07 星期一',
           font=bm.font(bm.BOLD, 27), fill=(24, 52, 96))
    promo = '欢迎光临易站便利店 · 今日促销请见店内海报'
    layer = Image.new('RGBA', (470, 52), (0, 0, 0, 0))
    ld = ImageDraw.Draw(layer)
    ld.text((-70, 26), promo + '        ' + promo,
            font=bm.font(bm.REG, 27), fill=(60, 80, 105), anchor='lm')
    im.paste(layer, (224, 405), layer)
    return im


if __name__ == '__main__':
    art = art_base()
    art.save(ART / 'home.jpg', quality=92)
    print('saved', ART / 'home.jpg')
    mock(art).save(OUT / 'xiaoyi-v44-home-mock.png')
    print('saved', OUT / 'xiaoyi-v44-home-mock.png')
