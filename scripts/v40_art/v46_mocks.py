"""V46 home mock with REAL firmware font metrics.

V45 mock failure: PIL 28px simulated font fit w112, but firmware
bold45 adv is 45px/char -> 180 internal px > 179 box -> DOT ate
精选. This mock renders at native font size and scales by the
exact firmware transform scale, so widths are the device widths:
- label 门店精选: NotoSansCJK-Bold 45px, adv 180, scale 160/256
  -> visual 112.5px, obj x78 (glyph x80, 店主's art), y416.
- scroll text: NotoSansCJK-Regular 30px (theme common font),
  adv 30px/char, scale 240/256 -> 28.125px/char, window
  x213 w547 y416. Same y416 as V45 (device-proven baseline).
- clock: bold45 scale 155/256 at x40 y14.
Home art (single pill) unchanged from V45.
"""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[2]
ART = ROOT / 'scripts/v40_art'
OUT = ROOT.parents[2] / 'files'
BOLD = '/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc'
REG = '/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc'
SC = 2

LABEL_X, LABEL_Y, LABEL_SCALE = 78, 416, 160 / 256
WIN_X, WIN_W, WIN_Y = 213, 547, 416
SCROLL_SCALE = 240 / 256


def text_layer(text, font_path, size, scale, fill):
    """Render at native size, downscale by firmware transform."""
    font = ImageFont.truetype(font_path, size, index=SC)
    adv = font.getlength(text)
    ascent, descent = font.getmetrics()
    layer = Image.new('RGBA', (int(adv) + 4, ascent + descent + 4), (0, 0, 0, 0))
    ImageDraw.Draw(layer).text((0, 0), text, font=font, fill=fill + (255,))
    print(f'{text[:12]} native adv={adv:.1f} scale={scale:.4f} '
          f'visual={adv * scale:.1f}px')
    return layer.resize((max(1, round(layer.width * scale)),
                         max(1, round(layer.height * scale))),
                        Image.LANCZOS)


def mock():
    im = Image.open(ART / 'home.jpg').convert('RGB')
    clock = text_layer('2026年12月28日 12:07 星期一', BOLD, 45,
                       155 / 256, (24, 52, 96))
    im.paste(clock, (40, 14), clock)
    label = text_layer('门店精选', BOLD, 45, LABEL_SCALE, (232, 100, 12))
    im.paste(label, (LABEL_X, LABEL_Y), label)
    promo = '欢迎光临易站便利店 · 今日促销请见店内海报'
    scroll = text_layer(promo + '        ' + promo, REG, 30,
                        SCROLL_SCALE, (60, 80, 105))
    clip = Image.new('RGBA', (WIN_W, 40), (0, 0, 0, 0))
    clip.paste(scroll, (-70, 0), scroll)
    im.paste(clip, (WIN_X, WIN_Y), clip)
    return im


def measure(im):
    px = im.load()
    orange = [(x, y) for y in range(408, 465) for x in range(40, 213)
              if px[x, y][0] > 200 and 60 < px[x, y][1] < 170 and px[x, y][2] < 90]
    dark = [(x, y) for y in range(408, 465) for x in range(WIN_X, WIN_X + WIN_W)
            if px[x, y][0] < 120 and px[x, y][1] < 140 and px[x, y][2] < 180]
    for name, pts in (('label', orange), ('scroll', dark)):
        xs = [p[0] for p in pts]
        ys = [p[1] for p in pts]
        print(name, 'x', min(xs), max(xs), 'y', min(ys), max(ys),
              'centre-y', (min(ys) + max(ys)) / 2)


if __name__ == '__main__':
    m = mock()
    m.save(OUT / 'xiaoyi-v46-home-mock.png')
    print('saved', OUT / 'xiaoyi-v46-home-mock.png')
    zoom = m.crop((0, 395, 800, 480)).resize((1600, 255), Image.LANCZOS)
    zoom.save(OUT / 'xiaoyi-v46-promo-zoom.png')
    print('saved', OUT / 'xiaoyi-v46-promo-zoom.png')
    measure(m)
