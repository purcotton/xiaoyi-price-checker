"""Generate Xiaoyi supplement font + expand bold45 subset.

- xiaoyi_supplement_30: 30px regular glyphs for every price_db name
  character missing from the xiaozhi-fonts "common" charset (the
  theme font loaded from the assets partition). Used as fallback
  behind the theme font so rare product-name characters render.
- xiaoyi_bold45_font.cc: append glyphs for V40 fixed UI strings
  missing from the original 278-glyph subset, preserving existing
  bitmap bytes/metrics exactly.
"""
import json, re
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[2]
COMMON = ROOT / 'managed_components/78__xiaozhi-fonts/charsets/common.json'
DB = ROOT / 'main/boards/common/price_db.tsv'
BOLD_CC = ROOT / 'main/boards/common/xiaoyi_bold45_font.cc'
SUPP_CC = ROOT / 'main/boards/common/xiaoyi_supplement_font.cc'
SANS = '/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc'
SANS_BOLD = '/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc'
SC = 2  # TTC face index for Simplified Chinese

def render_glyph(font_path, size, ch):
    font = ImageFont.truetype(font_path, size, index=SC)
    ascent, descent = font.getmetrics()
    adv = round(font.getlength(ch))
    canvas = Image.new('L', (max(adv, size) + 8, ascent + descent + 8), 0)
    ImageDraw.Draw(canvas).text((0, 0), ch, font=font, fill=255)
    bbox = canvas.getbbox()
    if bbox is None:
        return adv, 0, 0, 0, 0, b''
    left, top, right, bottom = bbox
    crop = canvas.crop(bbox)
    w, h = crop.size
    # 4bpp packing, high nibble first, row-major (LVGL fmt_txt)
    px = list(crop.getdata())
    packed = bytearray()
    for i in range(0, len(px), 2):
        hi = px[i] >> 4
        lo = (px[i + 1] >> 4) if i + 1 < len(px) else 0
        packed.append((hi << 4) | lo)
    ofs_y = -(bottom - ascent)
    return adv, w, h, left, ofs_y, bytes(packed)

def emit_font(path, symbol, glyphs, line_height, base_line, fallback_decl, header):
    """glyphs: list of (codepoint, adv_px, w, h, ofs_x, ofs_y, packed) sorted."""
    bitmap = bytearray()
    dsc = [(0, 0, 0, 0, 0, 0)]
    for cp, adv, w, h, ox, oy, packed in glyphs:
        dsc.append((len(bitmap), adv * 16, w, h, ox, oy))
        bitmap += packed
    with path.open('w') as f:
        f.write(header)
        f.write('#include "lvgl.h"\n\n')
        if fallback_decl:
            f.write(f'LV_FONT_DECLARE({fallback_decl});\n\n')
        f.write('static const uint8_t glyph_bitmap[] = {\n')
        for i in range(0, len(bitmap), 16):
            f.write('    ' + ','.join(map(str, bitmap[i:i+16])) + ',\n')
        f.write('};\n\nstatic const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {\n')
        for idx, adv, w, h, ox, oy in dsc:
            f.write(f'    {{.bitmap_index = {idx}, .adv_w = {adv}, .box_w = {w}, '
                    f'.box_h = {h}, .ofs_x = {ox}, .ofs_y = {oy}}},\n')
        f.write('};\n\nstatic const uint16_t unicode_list[] = {\n')
        offsets = [g[0] - 32 for g in glyphs]
        for i in range(0, len(offsets), 12):
            f.write('    ' + ','.join(map(str, offsets[i:i+12])) + ',\n')
        f.write('};\n\nstatic const lv_font_fmt_txt_cmap_t cmaps[] = {\n')
        f.write(f'    {{.range_start = 32, .range_length = {glyphs[-1][0] - 32 + 1},\n'
                f'     .glyph_id_start = 1, .unicode_list = unicode_list,\n'
                f'     .glyph_id_ofs_list = NULL, .list_length = {len(glyphs)},\n'
                f'     .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY}}}};\n\n')
        f.write('static const lv_font_fmt_txt_dsc_t font_dsc = {\n'
                '    .glyph_bitmap = glyph_bitmap,\n'
                '    .glyph_dsc = glyph_dsc,\n'
                '    .cmaps = cmaps,\n'
                '    .kern_dsc = NULL,\n'
                '    .kern_scale = 0,\n'
                '    .cmap_num = 1,\n'
                '    .bpp = 4,\n'
                '    .kern_classes = 0,\n'
                '    .bitmap_format = 0,\n'
                '};\n\n')
        f.write(f'extern const lv_font_t {symbol} = {{\n'
                '    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,\n'
                '    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,\n'
                f'    .line_height = {line_height},\n'
                f'    .base_line = {base_line},\n'
                '    .subpx = LV_FONT_SUBPX_NONE,\n'
                '    .underline_position = -3,\n'
                '    .underline_thickness = 2,\n'
                '    .dsc = &font_dsc,\n')
        if fallback_decl:
            f.write(f'    .fallback = &{fallback_decl},\n')
        f.write('    .user_data = NULL,\n};\n')
    return len(bitmap)

def supplement():
    common = set(json.loads(COMMON.read_text())['codepoints'])
    chars = set()
    for line in DB.read_text(encoding='utf-8').splitlines():
        parts = line.split('\t')
        if len(parts) >= 2:
            chars |= set(parts[1])
    missing = sorted(c for c in chars if ord(c) not in common)
    glyphs = []
    for ch in missing:
        adv, w, h, ox, oy, packed = render_glyph(SANS, 30, ch)
        glyphs.append((ord(ch), adv, w, h, ox, oy, packed))
    n = emit_font(SUPP_CC, 'xiaoyi_supplement_30', glyphs, 43, 13,
                  'font_noto_sans_basic_30_4',
                  '// Xiaoyi v41: 30px regular supplement for price_db name\n'
                  '// characters missing from the common theme font charset.\n'
                  '// Generated by scripts/xiaoyi_fonts/gen.py; do not hand edit.\n')
    print(f'supplement: {len(glyphs)} glyphs, {n} bitmap bytes')
    print('chars:', ''.join(missing))

def expand_bold():
    src = BOLD_CC.read_text()
    m = re.search(r'unicode_list\[\] = \{([^}]*)\}', src)
    codes = [int(t) + 32 for t in m.group(1).split(',') if t.strip()]
    dsc = [tuple(map(int, g)) for g in re.findall(
        r'\{\.bitmap_index = (\d+), \.adv_w = (\d+), \.box_w = (\d+), '
        r'\.box_h = (\d+), \.ofs_x = (-?\d+), \.ofs_y = (-?\d+)\}', src)]
    bm = re.search(r'glyph_bitmap\[\] = \{([^}]*)\}', src, re.S)
    bitmap = bytearray(int(t) for t in bm.group(1).split(',') if t.strip())
    assert len(dsc) == len(codes) + 1
    # Fixed UI strings added by V40/V41 (v40_ui.inc + admin redesign).
    extra_text = ('件列务动助匹回手服束源界线自表资载返配随面首'
                  '管理员添加改价条码名称价格保存删除本地退出清空退格'
                  '结束聆听手动查价返回列表上一页下一页重新说语音查询'
                  '年月日时分星期天请输入管理员密码'
                  '门店精选')  # V43: promo label now dynamic bold
    new_chars = sorted({c for c in extra_text if ord(c) not in codes})
    entries = {cp: dsc[i + 1] for i, cp in enumerate(codes)}
    for ch in new_chars:
        adv, w, h, ox, oy, packed = render_glyph(SANS_BOLD, 45, ch)
        entries[ord(ch)] = (len(bitmap), adv * 16, w, h, ox, oy)
        bitmap += packed
    all_codes = sorted(entries)
    glyphs = []
    # Re-emit preserving bitmap bytes: rebuild via emit with raw packed
    # slices is complex; instead write file directly here.
    with BOLD_CC.open('w') as f:
        f.write('// Xiaoyi v27: 45px bold subset font (Noto Sans CJK Bold, 4bpp AA)\n'
                '// for fixed UI strings + digits. Dynamic text uses the theme\n'
                '// common font (see v40_ui.inc V41TextFont).\n'
                f'// {len(all_codes)} glyphs, {len(bitmap)} bitmap bytes.\n'
                '// Expanded by scripts/xiaoyi_fonts/gen.py; do not hand edit.\n')
        f.write('#include "lvgl.h"\n\nLV_FONT_DECLARE(font_noto_sans_basic_30_4);\n\n')
        f.write('static const uint8_t glyph_bitmap[] = {\n')
        for i in range(0, len(bitmap), 16):
            f.write('    ' + ','.join(map(str, bitmap[i:i+16])) + ',\n')
        f.write('};\n\nstatic const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {\n')
        f.write('    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0},\n')
        for cp in all_codes:
            idx, adv, w, h, ox, oy = entries[cp]
            f.write(f'    {{.bitmap_index = {idx}, .adv_w = {adv}, .box_w = {w}, '
                    f'.box_h = {h}, .ofs_x = {ox}, .ofs_y = {oy}}},\n')
        f.write('};\n\nstatic const uint16_t unicode_list[] = {\n')
        offsets = [cp - 32 for cp in all_codes]
        for i in range(0, len(offsets), 12):
            f.write('    ' + ','.join(map(str, offsets[i:i+12])) + ',\n')
        f.write('};\n\nstatic const lv_font_fmt_txt_cmap_t cmaps[] = {\n')
        f.write(f'    {{.range_start = 32, .range_length = {all_codes[-1] - 32 + 1},\n'
                '     .glyph_id_start = 1, .unicode_list = unicode_list,\n'
                f'     .glyph_id_ofs_list = NULL, .list_length = {len(all_codes)},\n'
                '     .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY}};\n\n')
        f.write('static const lv_font_fmt_txt_dsc_t font_dsc = {\n'
                '    .glyph_bitmap = glyph_bitmap,\n'
                '    .glyph_dsc = glyph_dsc,\n'
                '    .cmaps = cmaps,\n'
                '    .kern_dsc = NULL,\n'
                '    .kern_scale = 0,\n'
                '    .cmap_num = 1,\n'
                '    .bpp = 4,\n'
                '    .kern_classes = 0,\n'
                '    .bitmap_format = 0,\n'
                '};\n\n')
        f.write('extern const lv_font_t xiaoyi_bold_45 = {\n'
                '    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,\n'
                '    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,\n'
                '    .line_height = 66,\n'
                '    .base_line = 13,\n'
                '    .subpx = LV_FONT_SUBPX_NONE,\n'
                '    .underline_position = -3,\n'
                '    .underline_thickness = 2,\n'
                '    .dsc = &font_dsc,\n'
                '    .fallback = &font_noto_sans_basic_30_4,\n'
                '    .user_data = NULL,\n};\n')
    print(f'bold45: {len(codes)} -> {len(all_codes)} glyphs '
          f'(+{len(new_chars)}: {"".join(new_chars)}), {len(bitmap)} bitmap bytes')

if __name__ == '__main__':
    supplement()
    expand_bold()
