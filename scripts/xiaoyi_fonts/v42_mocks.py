"""V42 mock renders at 800x480 using firmware geometry.

home: art + V42 + datetime (2026年12月28日 12:07 星期一) + promo
      marquee window (static 门店精选, scrolling text offset -120)
input: art + digits 04261 + dot, optical-centre measured
admin PIN: drawn from firmware layout (hint, centred circles, no dot key)
searching: art + centred pill, query 042118 (punctuation stripped)
"""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont
import numpy as np

ROOT = Path(__file__).resolve().parents[2]
ART = ROOT / 'scripts/v40_art'
OUT = ROOT.parents[2] / 'files'
BOLD = '/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc'
REG = '/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc'
SC = 2
INK = (36, 55, 78)
MUTED = (105, 126, 152)
BLUE = (38, 124, 244)
BORDER = (169, 194, 228)


def font(path, size):
    return ImageFont.truetype(path, size, index=SC)


def text_centred(d, cx, cy, s, f, fill):
    d.text((cx, cy), s, font=f, fill=fill, anchor='mm')


def home():
    im = Image.open(ART / 'home.jpg').convert('RGB')
    d = ImageDraw.Draw(im)
    d.text((34, 14), 'V42', font=font(REG, 20), fill=(138, 160, 184))
    # bold45 at scale145 -> ~26px visual
    d.text((34, 42), '2026年12月28日 12:07 星期一',
           font=font(BOLD, 26), fill=INK)
    # promo marquee: cover baked text, clip window x136..760
    d.rectangle([132, 418, 760, 458], fill=(254, 255, 255))
    promo = '欢迎光临易站便利店 · 今日促销请见店内海报'
    f = font(REG, 23)
    period = int(d.textlength(promo + '        ', font=f))
    layer = Image.new('RGBA', (624, 48), (0, 0, 0, 0))
    ld = ImageDraw.Draw(layer)
    ld.text((-120, 24), promo + '        ' + promo, font=f,
            fill=(82, 105, 133), anchor='lm')
    im.paste(layer, (136, 414), layer)
    d.rounded_rectangle([34, 412, 765, 463], radius=26, outline=BORDER, width=2)
    im.save(OUT / 'xiaoyi-v42-home-mock.png')
    print('home promo period px', period)


def input_page():
    im = Image.open(ART / 'input.jpg').convert('RGB')
    d = ImageDraw.Draw(im)
    digits = '04261'
    centres = []
    for i in range(6):
        cx = 34 + i * 58 + 25.5
        cy = 345 + 32
        if i < len(digits):
            # bold45 digit at scale256: glyph box 33-35px tall
            f = font(BOLD, 45)
            bbox = d.textbbox((0, 0), digits[i], font=f)
            w, h = bbox[2] - bbox[0], bbox[3] - bbox[1]
            x, y = cx - w / 2 - bbox[0], cy - h / 2 - bbox[1]
            d.text((x, y), digits[i], font=f, fill=(38, 116, 217))
            centres.append((digits[i], round(cx, 1), round(cy, 1)))
        else:
            d.ellipse([cx - 5, cy - 5, cx + 5, cy + 5], fill=(157, 178, 200))
            centres.append(('dot', round(cx, 1), round(cy, 1)))
    # focus ring on current slot
    d.rounded_rectangle([34 + 5 * 58, 345, 34 + 5 * 58 + 50, 408],
                        radius=10, outline=(55, 125, 239), width=2)
    im.save(OUT / 'xiaoyi-v42-input-mock.png')
    print('input centres (slot centre y=377):', centres)
    # pixel-measure blue digit bboxes in slots
    a = np.asarray(im).astype(int)
    for i in range(6):
        x0 = 34 + i * 58
        sub = a[345:409, x0:x0 + 51]
        m = (sub[:, :, 2] > 150) & (sub[:, :, 0] < 110)
        ys, xs = np.where(m)
        print(f' slot{i} blue bbox x{xs.min()+x0}-{xs.max()+x0} '
              f'y{ys.min()+345}-{ys.max()+345} '
              f'centre=({(xs.min()+xs.max())/2+x0:.1f},{(ys.min()+ys.max())/2+345:.1f}) '
              f'slot centre=({x0+25.5},377)')


def admin_pin():
    im = Image.new('RGB', (800, 480), (242, 247, 254))
    d = ImageDraw.Draw(im)
    d.text((32, 22), '管理员', font=font(BOLD, 40), fill=INK)
    d.rounded_rectangle([672, 16, 775, 67], radius=26, fill=(255, 255, 255),
                        outline=BORDER, width=2)
    text_centred(d, 724, 42, '退出', font(BOLD, 28), BLUE)
    text_centred(d, 32 + 226, 104 + 20, '请输入管理员密码', font(BOLD, 32), MUTED)
    d.rounded_rectangle([32, 150, 483, 269], radius=24, fill=(255, 255, 255),
                        outline=BORDER, width=2)
    for i in range(4):
        cx = 258 - 96 + i * 64
        d.ellipse([cx - 18, 210 - 18, cx + 18, 210 + 18],
                  fill=(255, 255, 255), outline=(143, 176, 220), width=2)
    keys = ['1', '2', '3', '4', '5', '6', '7', '8', '9', '清空', '0', '退格']
    for i, k in enumerate(keys):
        x, y = 508 + i % 3 * 88, 80 + i // 3 * 84
        func = k in ('清空', '退格')
        d.rounded_rectangle([x, y, x + 83, y + 75], radius=18,
                            fill=(233, 242, 255) if func else (255, 255, 255),
                            outline=BORDER, width=2)
        text_centred(d, x + 42, y + 38, k,
                     font(BOLD, 26 if func else 38), BLUE if func else INK)
    im.save(OUT / 'xiaoyi-v42-admin-pin-mock.png')
    print('pin circles centres x:', [258 - 96 + i * 64 for i in range(4)],
          'card centre x=258, group centre=258')


def searching():
    im = Image.open(ART / 'searching.jpg').convert('RGB')
    d = ImageDraw.Draw(im)
    q = '042118'
    pw = max(180, len(q) * 26 + 56)
    d.rounded_rectangle([400 - pw / 2, 348, 400 + pw / 2, 399], radius=26,
                        fill=(255, 255, 255), outline=BORDER, width=2)
    text_centred(d, 400, 374, q, font(REG, 24), (82, 105, 133))
    im.save(OUT / 'xiaoyi-v42-searching-mock.png')
    a = np.asarray(Image.open(ART / 'searching.jpg').convert('RGB')).astype(int)
    sub = a[280:340]
    m = sub.max(axis=2) < 110
    ys, xs = np.where(m)
    print(f'searching art title centre x={(xs.min()+xs.max())/2}, pill centre x=400')


if __name__ == '__main__':
    home(); input_page(); admin_pin(); searching()
    print('mocks in', OUT)
