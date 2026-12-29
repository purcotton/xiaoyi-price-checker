"""V47 home mock with REAL firmware glyph geometry.

店主 (V46 device photo): scrolling promo text sits visibly higher
than the 门店精选 label. Same object-top y416 was not the same
visual line across fonts (LVGL glyph top = y + (line_height -
base_line - box_h - ofs_y) * scale):
- label bold45 line66 base13 box_h45 ofs_y-5 scale160/256:
  ink offset 8.1..36.3, centre +22.2 from object top.
- scroll regular30 line43 base13 box_h29 ofs_y-3 scale240/256:
  ink offset 3.8..30.9, centre +17.3 from clip top.
V46 both at y416 -> centres 438.2 vs 433.3 (scroll ~5px high).
V47: label y414 (centre 436.2), scroll clip y419 (centre 436.3),
both on pill centre 436.

This mock places ink-cropped native renders at the computed ink
tops (label 422.1, scroll 422.8) instead of pasting layer tops.
Zoom carries a red guide line at y436 (mock only, not firmware).
"""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[2]
ART = ROOT / 'scripts/v40_art'
OUT = ROOT.parents[2] / 'files'
BOLD = '/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc'
REG = '/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc'
SC = 2


def ink_layer(text, font_path, size, scale, fill):
    """Render native, crop to ink bbox, downscale by firmware scale."""
    font = ImageFont.truetype(font_path, size, index=SC)
    adv = font.getlength(text)
    ascent, descent = font.getmetrics()
    layer = Image.new('RGBA', (int(adv) + 8, ascent + descent + 8),
                      (0, 0, 0, 0))
    ImageDraw.Draw(layer).text((0, 0), text, font=font,
                               fill=fill + (255,))
    bbox = layer.getbbox()
    layer = layer.crop(bbox)
    print(f'{text[:12]} native ink bbox={bbox} scale={scale:.4f} '
          f'visual ink {layer.width * scale:.1f}x{layer.height * scale:.1f}px')
    return layer.resize((max(1, round(layer.width * scale)),
                         max(1, round(layer.height * scale))),
                        Image.LANCZOS)


def mock():
    im = Image.open(ART / 'home.jpg').convert('RGB')
    # clock: bold45 scale155 at obj (40,14); ink top offset
    # (66-13-45+5)*155/256 = 7.9, ink x offset ofs_x~3*155/256~1.8
    clock = ink_layer('2026年12月28日 12:07 星期一', BOLD, 45,
                      155 / 256, (24, 52, 96))
    im.paste(clock, (42, 22), clock)
    # label: obj (78,414) scale160; ink x80, ink top 414+8.1=422.1
    label = ink_layer('门店精选', BOLD, 45, 160 / 256, (232, 100, 12))
    im.paste(label, (80, 422), label)
    # scroll: clip (213,419) scale240; ink top 419+3.8=422.8
    promo = '欢迎光临易站便利店 · 今日促销请见店内海报'
    scroll = ink_layer(promo + '        ' + promo, REG, 30,
                       240 / 256, (60, 80, 105))
    clip = Image.new('RGBA', (547, 40), (0, 0, 0, 0))
    clip.paste(scroll, (-70, 4), scroll)  # ink top 419+4=423
    im.paste(clip, (213, 419), clip)
    return im


def measure(im):
    px = im.load()
    orange = [(x, y) for y in range(408, 465) for x in range(40, 213)
              if px[x, y][0] > 200 and 60 < px[x, y][1] < 170 and px[x, y][2] < 90]
    dark = [(x, y) for y in range(408, 465) for x in range(213, 760)
            if px[x, y][0] < 120 and px[x, y][1] < 140 and px[x, y][2] < 180]
    for name, pts in (('label', orange), ('scroll', dark)):
        xs = [p[0] for p in pts]
        ys = [p[1] for p in pts]
        print(name, 'x', min(xs), max(xs), 'y', min(ys), max(ys),
              'centre-y', (min(ys) + max(ys)) / 2)


if __name__ == '__main__':
    m = mock()
    m.save(OUT / 'xiaoyi-v47-home-mock.png')
    print('saved', OUT / 'xiaoyi-v47-home-mock.png')
    zoom = m.crop((0, 395, 800, 480)).resize((1600, 255), Image.LANCZOS)
    # guide line at pill/visual centre y436 -> zoom y (436-395)*3
    d = ImageDraw.Draw(zoom)
    gy = (436 - 395) * 3
    d.line([(0, gy), (1600, gy)], fill=(230, 40, 40), width=2)
    zoom.save(OUT / 'xiaoyi-v47-promo-zoom.png')
    print('saved', OUT / 'xiaoyi-v47-promo-zoom.png')
    measure(m)
