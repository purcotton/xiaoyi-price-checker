"""V45 home art: fix double-ellipse promo pill + baseline alignment.

V44 bug (店主): the promo bar showed two offset ellipses and the
orange label sat on a different line from the scrolling text. Cause:
fix_v44 refilled only the right part of the baked pill and redrew an
outline at [18,405,782,457], while the original baked pill is
x15-785, y410-462 -- the two outlines did not coincide.

V45: draw ONE clean pill fully covering the original
([13,408,787,464], centre y436), no baked label/text inside.
Firmware draws both the orange label and the scrolling text
dynamically with the same baseline: label x109 w112, gap 16,
scroll window x237-691, group centre x=400, text top y416
(glyph centre y436 = pill centre).
"""
import sys
from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
ART = ROOT / 'scripts/v40_art'
OUT = ROOT.parents[2] / 'files'
SRC = Path.home() / 'workspace/user/media_library/image/upload.png'
sys.path.insert(0, str(ROOT / 'scripts/xiaoyi_fonts'))
import v43_bubble_mocks as bm  # noqa: E402

CREAM = (255, 252, 248)
PILL = [13, 408, 787, 464]          # centre (400, 436)
LABEL_X, LABEL_W = 109, 112
WIN_X, WIN_W = 237, 454             # group 109..691, centre 400
TEXT_CY = 436


def art_base():
    im = Image.open(SRC).convert('RGB').resize((800, 480), Image.LANCZOS)
    px = im.load()
    # Erase baked date/time (same as V44).
    for y in range(0, 58):
        c0 = px[12, y]
        c1 = px[425, y]
        for x in range(24, 446):
            if x > 425:
                t = (x - 425) / 21
                o = px[x, y]
                px[x, y] = tuple(int(c1[i] * (1 - t) + o[i] * t) for i in range(3))
            else:
                t = ((x - 24) / 401) ** 1.5
                px[x, y] = tuple(int(c0[i] * (1 - t) + c1[i] * t) for i in range(3))
    d = ImageDraw.Draw(im)
    # ONE pill, fully covering the baked pill (x15-785, y410-462)
    # including its label and promo text. Single outline, no shadow.
    d.rounded_rectangle(PILL, radius=28, fill=CREAM,
                        outline=(205, 225, 245), width=2)
    return im


def mock(art):
    """Simulate dynamic clock + label + promo scroll (firmware geometry)."""
    im = art.copy()
    d = ImageDraw.Draw(im)
    d.text((40, 17), '2026年12月28日 12:07 星期一',
           font=bm.font(bm.BOLD, 27), fill=(24, 52, 96))
    # Label and scroll text: same size, same centre line y436.
    d.text((LABEL_X, TEXT_CY), '门店精选',
           font=bm.font(bm.BOLD, 28), fill=(232, 100, 12), anchor='lm')
    promo = '欢迎光临易站便利店 · 今日促销请见店内海报'
    layer = Image.new('RGBA', (WIN_W, 52), (0, 0, 0, 0))
    ld = ImageDraw.Draw(layer)
    ld.text((-70, TEXT_CY - 408), promo + '        ' + promo,
            font=bm.font(bm.REG, 28), fill=(60, 80, 105), anchor='lm')
    im.paste(layer, (WIN_X, 408), layer)
    return im


def measure(im):
    """Visual centre-y of orange label vs dark scroll text."""
    px = im.load()
    orange = [(x, y) for y in range(408, 465) for x in range(90, 230)
              if px[x, y][0] > 200 and 60 < px[x, y][1] < 170 and px[x, y][2] < 90]
    dark = [(x, y) for y in range(408, 465) for x in range(237, 691)
            if px[x, y][0] < 120 and px[x, y][1] < 140 and px[x, y][2] < 180]
    for name, pts in (('label', orange), ('scroll', dark)):
        ys = [p[1] for p in pts]
        print(name, 'y', min(ys), max(ys), 'centre', (min(ys) + max(ys)) / 2)


if __name__ == '__main__':
    art = art_base()
    art.save(ART / 'home.jpg', quality=92)
    print('saved', ART / 'home.jpg')
    m = mock(art)
    m.save(OUT / 'xiaoyi-v45-home-mock.png')
    print('saved', OUT / 'xiaoyi-v45-home-mock.png')
    zoom = m.crop((0, 395, 800, 480)).resize((1600, 255), Image.LANCZOS)
    zoom.save(OUT / 'xiaoyi-v45-promo-zoom.png')
    print('saved', OUT / 'xiaoyi-v45-promo-zoom.png')
    measure(m)
