"""V42 art fixes on the approved V40 backgrounds.

- home: redraw the voice-query mic icon with correct proportions
  (the design glyph's capsule was too narrow/tall and read as
  deformed on device); strengthen white-card borders that washed
  out on the real LCD (input button, promo pill).
- input: strengthen key / digit-slot / barcode-card borders.
- success: strengthen the white manual-price button border.
Borders are 2px #A9C2E4, drawn at 4x and downscaled for AA.
"""
from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent
BORDER = (169, 194, 228)
SS = 4


def overlay(im, draw_fn):
    big = Image.new('RGBA', (800 * SS, 480 * SS), (0, 0, 0, 0))
    draw_fn(ImageDraw.Draw(big))
    im.paste(Image.alpha_composite(im.convert('RGBA'),
                                   big.resize((800, 480), Image.LANCZOS)).convert('RGB'),
             (0, 0))
    return im


def rr(d, x, y, w, h, r, color=BORDER, width=2):
    d.rounded_rectangle([x * SS, y * SS, (x + w) * SS - 1, (y + h) * SS - 1],
                        radius=r * SS, outline=color + (255,), width=width * SS)


def fix_home():
    im = Image.open(ROOT / 'home.jpg').convert('RGB')
    # Voice button: x34 y250 w365 h68, blue gradient. Erase the old
    # mic glyph (x52..96, y262..308) with the local button blue,
    # sampled per-row from just right of the glyph.
    px = im.load()
    for y in range(258, 312):
        c = px[380, y]  # plain button blue, clear of glyph/text
        for x in range(48, 100):
            px[x, y] = c

    def draw(d):
        # Standard mic: capsule 20x30 centred x=74, arc radius 17,
        # stem to a foot. Stroke 4px white.
        cx = 74
        d.rounded_rectangle([(cx - 12) * SS, 262 * SS, (cx + 12) * SS, 292 * SS],
                            radius=12 * SS, outline=(255, 255, 255, 255), width=4 * SS)
        d.arc([(cx - 19) * SS, 268 * SS, (cx + 19) * SS, 306 * SS],
              start=0, end=180, fill=(255, 255, 255, 255), width=4 * SS)
        d.line([cx * SS, 306 * SS, cx * SS, 311 * SS],
               fill=(255, 255, 255, 255), width=4 * SS)
        rr(d, 34, 323, 365, 68, 18)          # input button
        rr(d, 34, 412, 732, 52, 26)          # promo pill
    im = overlay(im, draw)
    im.save(ROOT / 'home.jpg', quality=92)


def fix_input():
    im = Image.open(ROOT / 'input.jpg').convert('RGB')

    def draw(d):
        rr(d, 34, 193, 365, 122, 18)                       # barcode card
        for i in range(6):
            rr(d, 34 + i * 58, 345, 51, 64, 10)            # digit slots
        for i in range(12):
            rr(d, 400 + i % 3 * 126, 82 + i // 3 * 92, 117, 83, 16)  # keys
    im = overlay(im, draw)
    im.save(ROOT / 'input.jpg', quality=92)


def fix_success():
    im = Image.open(ROOT / 'success.jpg').convert('RGB')
    im = overlay(im, lambda d: rr(d, 406, 388, 361, 64, 18))
    im.save(ROOT / 'success.jpg', quality=92)


if __name__ == '__main__':
    fix_home(); fix_input(); fix_success()
    print('v42 art fixes applied')
