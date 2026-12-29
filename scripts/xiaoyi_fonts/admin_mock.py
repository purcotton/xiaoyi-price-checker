#!/usr/bin/env python3
"""Admin mock rendered with the exact firmware geometry (price_query.cc).

Name row: est width of the sample name = 458 layout px -> scale 213,
visual font 25px, wrap width 320px, two lines of 35.8px in the 80px row.
Decimal key: 168x52 at (554,416), drawn circle d=11 at exact centre.
"""
from PIL import Image, ImageDraw, ImageFont

BOLD = "/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc"
REG = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"
INK = (0x24, 0x37, 0x4E); MUTED = (0x69, 0x7E, 0x98)
BLUE = (0x26, 0x7C, 0xF4); BORDER = (0xD9, 0xE6, 0xF5)
SEL = (0xE9, 0xF2, 0xFF); BG = (0xEE, 0xF5, 0xFF); RED = (0xB0, 0x3A, 0x2E)

def F(path, size): return ImageFont.truetype(path, size)
def ctext(d, cx, cy, s, font, fill):
    bb = d.textbbox((0, 0), s, font=font)
    d.text((cx - (bb[2]-bb[0])/2 - bb[0], cy - (bb[3]-bb[1])/2 - bb[1]), s, font=font, fill=fill)

img = Image.new("RGB", (800, 480), BG)
d = ImageDraw.Draw(img)

# title (bold45 at visual 45px) + exit pill
d.text((32, 22), "管理员 · 添加/改价", font=F(BOLD, 44), fill=INK)
d.rounded_rectangle([672, 16, 776, 68], 26, fill="white", outline=BORDER, width=1)
ctext(d, 724, 42, "退出", F(BOLD, 30), BLUE)

# card 452x240 at (32,84), rows of 80; name row selected
d.rounded_rectangle([36, 88, 488, 328], 24, fill=(0xDB, 0xE7, 0xF5))
d.rounded_rectangle([32, 84, 484, 324], 24, fill="white", outline=BORDER, width=1)
d.rectangle([33, 164, 483, 244], fill=SEL)
d.rounded_rectangle([32, 182, 38, 226], 3, fill=BLUE)  # selection bar
for i, y in enumerate((164, 244)):
    d.line([56, y, 460, y], fill=BORDER, width=1)

for tag, y in (("条码", 84), ("名称", 164), ("价格", 244)):
    d.text((56, y + 18), tag, font=F(BOLD, 30), fill=MUTED)
d.text((144, 102), "6901236042618", font=F(BOLD, 30), fill=INK)
d.text((144, 262), "¥2.90", font=F(BOLD, 30), fill=INK)

# name value: firmware scale 213 -> 25px font, wrap at 320px, lh 35.8
name = "维达V2930奢韧抽取面巾纸4层80抽"
font = F(REG, 25)
lines, cur = [], ""
for ch in name:
    if d.textlength(cur + ch, font=font) > 320 and cur:
        lines.append(cur); cur = ch
    else:
        cur += ch
if cur: lines.append(cur)
assert "".join(lines) == name and len(lines) == 2, lines
y0 = 164 + (80 - 2 * 35.8) / 2
for i, line in enumerate(lines):
    assert 144 + d.textlength(line, font=font) <= 464, (line, d.textlength(line, font=font))
    d.text((144, y0 + i * 35.8), line, font=font, fill=INK)
print("name lines:", lines, "widths:", [round(d.textlength(l, font=font),1) for l in lines])

d.text((32, 340), "现价 ¥2.90", font=F(REG, 26), fill=MUTED)

# actions
d.rounded_rectangle([32, 392, 252, 452], 18, fill=BLUE)
ctext(d, 142, 422, "保存", F(BOLD, 30), "white")
d.rounded_rectangle([264, 392, 484, 452], 18, fill="white", outline=BORDER, width=1)
ctext(d, 374, 422, "删除本地", F(BOLD, 30), RED)

# keypad 84x76, grid x=508+88c y=80+84r
keys = ["1","2","3","4","5","6","7","8","9","清空","0","退格"]
for i, k in enumerate(keys):
    x, y = 508 + (i % 3) * 88, 80 + (i // 3) * 84
    func = k in ("清空", "退格")
    d.rounded_rectangle([x, y, x+84, y+76], 18, fill=SEL if func else "white",
                        outline=BORDER, width=1)
    ctext(d, x+42, y+38, k, F(BOLD, 26 if func else 37), BLUE if func else INK)

# decimal key 168x52 at (554,416); circle d=11 dead centre (638,442)
d.rounded_rectangle([554, 416, 722, 468], 18, fill="white", outline=BORDER, width=1)
d.ellipse([638-5.5, 442-5.5, 638+5.5, 442+5.5], fill=INK)

out = "/home/hatch/workspace/goals/goal-9/files/xiaoyi-v41-admin-mock.png"
img.save(out)
# verify dot centroid vs key centre
px = img.load(); pts = [(x, y) for y in range(420, 465) for x in range(560, 716)
                       if px[x, y] == INK]
cx = sum(p[0] for p in pts)/len(pts); cy = sum(p[1] for p in pts)/len(pts)
print(f"dot centroid ({cx:.1f},{cy:.1f}) key centre (638,442) n={len(pts)}")
print("saved", out)
