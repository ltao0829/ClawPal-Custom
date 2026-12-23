"""Build LVGL fonts covering every display catalog, keeping symbol fallbacks.

With --cjk-font, builds compressed 2 bpp GB2312 Level-1 Simplified Chinese fonts
(3,755 chars + common CJK punctuation + all catalog characters) for sizes 14/16/20/24
and a compact UI-only CJK font at size 32 with zero-copy fallbacks for 32/48.
"""
from pathlib import Path
import argparse, json, re, subprocess

ROOT = Path(__file__).resolve().parents[1]
CJK_PUNCT = [
    0xFF0C, 0x3002, 0x3001, 0xFF01, 0xFF1F, 0xFF1A, 0xFF1B, 0xFF08, 0xFF09,
    0x3010, 0x3011, 0x300A, 0x300B, 0xFFE5, 0x2103, 0xFF05, 0xFF0B, 0xFF0D,
    0xFF1D, 0xFF0F, 0xFF3C, 0xFF5C, 0xFF5E,
    0x3005, 0x300C, 0x300D, 0x300E, 0x300F, 0x301C, 0x2015, 0x266A, 0x266B,
]

JP_KANA = (
    set(range(0x3041, 0x3097)) | {0x309B, 0x309C, 0x309D, 0x309E} |
    set(range(0x30A1, 0x30FB)) | {0x30FB, 0x30FC, 0x30FD, 0x30FE}
)

CANTONESE_EXTRA = {ord(c) for c in (
    '嘅咗係唔喺嘢啲咁佢哋睇冇噃啫咩喎吖囉㗎嚟搵諗畀嗰乜仲咪啱靚啩瞓飲返晒嚇吓'
    '攞抌黐嚿啖唞攰嬲傾慳蝕抵幫講寫讀聽見'
)}

LYRICS_KANJI_EXTRA = {ord(c) for c in (
    '愛恋夢涙桜気伝窓悩浜騒髪諦匂揃絵駅楽広実読売変辺毎訳戻揺優願瞳届輝溢儚繋紡叫'
    '囁辿眩鮮誓翼扉鏡鍵鐘虹嵐雫蕾咲眸哽莓蕃褸喟囿柩暄彷褪朦朧璀璨熾燼颯翩跹旖旎氤'
    '氲缥缈涟漪徨怅惘缱绻蹒跚唏嘘憧憬徘徊寂寞'
)}

ARTIST_AND_LYRICS_EXTRA = {ord(c) for c in (
    '奕喆宥霆泷嵩馥娅窦玮琪丞晗昊烨宸睿轩曦梓萱妍嫣倩婉婷薇馨瑶瑜璇璐煜淼沐汐澈'
    '铭钰铮铠锐锋瀚澜漪岚巅晟曜彤颖婧婕妤姝媛怡悦恬嘉祺瑞祥鸿鹏鹤麟麒翊斐岑晏晖'
    '昱昕旸炫熠炜焕灿焯炳烜煊煦熙暧昧倔蜕邂逅眷呓喃嘶哽咽啜眸瞬刹穹霄霁霭霓涧渊'
    '溟屿礁畔汀鸢鹭鸥莺萤蝉鲸狸喵绯绛黛瑾璃琥珀翡翠琉胭脂蔻茗茉莉蔷芙蓉桦梧桐桔柚'
    '柠檬葡萄啡醇醺酣魅悸恪恸悯慨憾慕炫璀璨朦胧彷徨荏苒蹉跎缱绻翩跹氤氲缥缈涟漪唏'
    '嘘怅惘憧憬徘徊寂寞呐嗯噢喔哇呀哎呗嘛咯咚嚓哒嘀嗒嘀哒咲嬉淋嘘僕俺誰涙愛恋夢桜'
    '気伝窓悩浜騒髪諦匂揃絵駅楽広実読売変辺毎訳戻揺優願瞳届輝溢儚繋紡叫囁辿眩鮮誓'
    '翼扉鏡鍵鐘虹嵐雫蕾咲'
)}


def gb2312_level1():
    chars = set()
    for row in range(16, 56):
        for col in range(1, 95):
            if row == 55 and col > 89:
                break
            try:
                chars.add(ord(bytes([row + 0xA0, col + 0xA0]).decode('gb2312')))
            except UnicodeDecodeError:
                pass
    return chars


def cmap_codepoints(node, converter, font_path):
    query = (
        "const o=require(require.resolve('opentype.js',{paths:[process.argv[1]]}));"
        "const f=o.loadSync(process.argv[2]);"
        "process.stdout.write(JSON.stringify(Object.keys(f.tables.cmap.glyphIndexMap).map(Number)));"
    )
    return set(json.loads(subprocess.check_output(
        [node, '-e', query, str(converter.parent), str(font_path)], text=True
    )))


def sanitize_opts(text, cjk_font):
    if not cjk_font:
        return text
    base = cjk_font.name
    for variant in (str(cjk_font), cjk_font.as_posix()):
        text = text.replace(variant, base)
    return re.sub(r'[A-Za-z]:[\\/]+Users[\\/]+[^\s,*]+', base, text)


def make_font_wrapper(name, fallback_expr, comment):
    return (
        f'\n/* {comment} */\n'
        f'const lv_font_t {name} = {{\n'
        f'    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,\n'
        f'    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,\n'
        f'    .line_height = LV_FONT_LINE_HEIGHT_WRAP,\n'
        f'    .base_line = LV_FONT_BASE_LINE_WRAP,\n'
        f'    .subpx = LV_FONT_SUBPX_NONE,\n'
        f'    .underline_position = -2,\n'
        f'    .underline_thickness = 1,\n'
        f'    .dsc = &font_dsc,\n'
        f'    .fallback = {fallback_expr},\n'
        f'    .user_data = NULL,\n'
        f'}};\n'
    )


def extract_metric(text, field):
    m = re.search(rf'\.{field}\s*=\s*(-?\d+)', text)
    return m.group(1) if m else '0'


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--node', default='node')
    parser.add_argument('--converter', type=Path, required=True)
    parser.add_argument('--cjk-font', type=Path, default=None, help='Static CJK TTF/OTF font (e.g. NotoSansSC-Medium.ttf)')
    parser.add_argument('--tier24-ui-only', action='store_true', help='Use UI-only CJK at 24 px, falling back to 20 px full GB2312-L1')
    parser.add_argument('--cjk-bpp', type=int, default=2, choices=[1, 2, 3, 4], help='Bits per pixel for compressed CJK fonts (default: 2)')
    args = parser.parse_args()

    latin_font = ROOT / 'assets/fonts/Montserrat-Medium.ttf'
    latin_available = cmap_codepoints(args.node, args.converter, latin_font)
    latin_base = set(range(0x20, 0x180)) | {0x2010, 0x2011, 0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2026, 0x20AC}

    required = set()
    for path in sorted((ROOT / 'languages').glob('*.json')):
        pack = json.loads(path.read_text(encoding='utf-8'))
        for section in ('display', 'display_studio'):
            for text in pack.get(section, {}).values():
                required.update(ord(c) for c in text if ord(c) >= 32)

    latin_chars = (latin_base | required) & latin_available
    missing_from_latin = required - latin_chars

    cjk_full = set()
    cjk_ui = set()
    cjk_font = args.cjk_font.resolve() if args.cjk_font else None
    if cjk_font:
        if not cjk_font.is_file():
            raise SystemExit(f'CJK font not found: {cjk_font}')
        cjk_available = cmap_codepoints(args.node, args.converter, cjk_font)
        cjk_ui = missing_from_latin & cjk_available
        still_missing = missing_from_latin - cjk_ui
        if still_missing:
            raise ValueError('Fonts have no glyphs for: ' + ''.join(chr(c) for c in sorted(still_missing)))
        cjk_full = (
            (gb2312_level1() | set(CJK_PUNCT) | JP_KANA | CANTONESE_EXTRA | LYRICS_KANJI_EXTRA | ARTIST_AND_LYRICS_EXTRA | missing_from_latin)
            - latin_chars
        ) & cjk_available
    elif missing_from_latin:
        raise ValueError('Font has no glyphs for: ' + ''.join(chr(c) for c in sorted(missing_from_latin)))

    out_dir = ROOT / 'firmware/main/language'
    out_dir.mkdir(parents=True, exist_ok=True)
    latin_range = ','.join(hex(c) for c in sorted(latin_chars))

    decls = []
    # 1. Generate Latin/Polish Montserrat fonts (compressed 4 bpp)
    for size in [14, 16, 20, 24, 32, 48]:
        name = f'buddy_language_font_{size}'
        decls.append(name)
        target = out_dir / f'{name}.c'
        subprocess.run([
            args.node, str(args.converter),
            '--size', str(size), '--bpp', '4',
            '--font', 'assets/fonts/Montserrat-Medium.ttf',
            '--range', latin_range,
            '--format', 'lvgl', '--lv-include', 'lvgl.h',
            '--lv-font-name', name,
            '--output', target.relative_to(ROOT).as_posix(),
        ], check=True, cwd=ROOT)
        text = target.read_text(encoding='utf-8')
        if cjk_font:
            if size in (14, 16, 20, 24):
                fb = f'&buddy_cjk_font_{size}'
            elif size == 32:
                fb = '&buddy_cjk_font_32'
            else:
                fb = '&buddy_cjk_font_32_for_48'
        else:
            fb = f'&lv_font_montserrat_{size}'
        text = text.replace('.fallback = NULL', f'.fallback = {fb}')
        if cjk_font:
            text = text.replace('#include "lvgl.h"', '#include "lvgl.h"\n#include "buddy_language_fonts.h"')
        if size == 24:
            lh = extract_metric(text, 'line_height')
            bl = extract_metric(text, 'base_line')
            dyn_fb = '&buddy_cjk_font_20_for_24' if (cjk_font and args.tier24_ui_only) else ('&buddy_cjk_font_24' if cjk_font else '&lv_font_montserrat_24')
            decls.append('buddy_language_font_24_dynamic')
            dyn_wrapper = make_font_wrapper(
                'buddy_language_font_24_dynamic', dyn_fb,
                'Zero-copy 24 px Latin / uniform 20 px CJK font for dynamic song titles and synced lyrics.'
            ).replace('LV_FONT_LINE_HEIGHT_WRAP', lh).replace('LV_FONT_BASE_LINE_WRAP', bl)
            end_guard = f'#endif /*#if {name.upper()}*/'
            if end_guard in text:
                text = text.replace(end_guard, dyn_wrapper + '\n' + end_guard)
            else:
                text += dyn_wrapper
        target.write_text(
            '/* Montserrat: SIL OFL 1.1, see assets/fonts/OFL.txt. Generated by scripts/generate_language_fonts.py. */\n' + text,
            encoding='utf-8', newline='\n'
        )

    # 2. Generate tiered compressed CJK fonts
    if cjk_font:
        cjk_full_range = ','.join(hex(c) for c in sorted(cjk_full))
        cjk_ui_range = ','.join(hex(c) for c in sorted(cjk_ui))
        for size in [14, 16, 20, 24, 32]:
            name = f'buddy_cjk_font_{size}'
            decls.append(name)
            target = out_dir / f'{name}.c'
            use_ui = (size == 32) or (size == 24 and args.tier24_ui_only)
            rng = cjk_ui_range if use_ui else cjk_full_range
            count = len(cjk_ui) if use_ui else len(cjk_full)
            subprocess.run([
                args.node, str(args.converter),
                '--size', str(size), '--bpp', str(args.cjk_bpp),
                '--font', str(cjk_font),
                '--range', rng,
                '--format', 'lvgl', '--lv-include', 'lvgl.h',
                '--lv-font-name', name,
                '--output', target.relative_to(ROOT).as_posix(),
            ], check=True, cwd=ROOT)
            text = sanitize_opts(target.read_text(encoding='utf-8'), cjk_font)
            lh = extract_metric(text, 'line_height')
            bl = extract_metric(text, 'base_line')

            wrappers = ''
            if size in (14, 16, 20):
                fb = f'&lv_font_montserrat_{size}'
                if size == 20 and args.tier24_ui_only:
                    decls.append('buddy_cjk_font_20_for_24')
                    wrappers += make_font_wrapper(
                        'buddy_cjk_font_20_for_24', '&lv_font_montserrat_24',
                        'Zero-copy alias of full GB2312-L1 20 px glyphs for 24 px UI-only fallback.'
                    ).replace('LV_FONT_LINE_HEIGHT_WRAP', lh).replace('LV_FONT_BASE_LINE_WRAP', bl)
                    decls.append('buddy_cjk_font_20_for_32')
                    wrappers += make_font_wrapper(
                        'buddy_cjk_font_20_for_32', '&lv_font_montserrat_32',
                        'Zero-copy alias of full GB2312-L1 20 px glyphs for 32 px fallback.'
                    ).replace('LV_FONT_LINE_HEIGHT_WRAP', lh).replace('LV_FONT_BASE_LINE_WRAP', bl)
                    decls.append('buddy_cjk_font_20_for_48')
                    wrappers += make_font_wrapper(
                        'buddy_cjk_font_20_for_48', '&lv_font_montserrat_48',
                        'Zero-copy alias of full GB2312-L1 20 px glyphs for 48 px fallback.'
                    ).replace('LV_FONT_LINE_HEIGHT_WRAP', lh).replace('LV_FONT_BASE_LINE_WRAP', bl)
            elif size == 24:
                if args.tier24_ui_only:
                    fb = '&buddy_cjk_font_20_for_24'
                else:
                    fb = '&lv_font_montserrat_24'
                    decls.append('buddy_cjk_font_24_for_32')
                    wrappers += make_font_wrapper(
                        'buddy_cjk_font_24_for_32', '&lv_font_montserrat_32',
                        'Zero-copy alias of full GB2312-L1 24 px glyphs for 32 px fallback.'
                    ).replace('LV_FONT_LINE_HEIGHT_WRAP', lh).replace('LV_FONT_BASE_LINE_WRAP', bl)
                    decls.append('buddy_cjk_font_24_for_48')
                    wrappers += make_font_wrapper(
                        'buddy_cjk_font_24_for_48', '&lv_font_montserrat_48',
                        'Zero-copy alias of full GB2312-L1 24 px glyphs for 48 px fallback.'
                    ).replace('LV_FONT_LINE_HEIGHT_WRAP', lh).replace('LV_FONT_BASE_LINE_WRAP', bl)
            else:  # 32
                fb_32 = '&buddy_cjk_font_20_for_32' if args.tier24_ui_only else '&buddy_cjk_font_24_for_32'
                fb_48 = '&buddy_cjk_font_20_for_48' if args.tier24_ui_only else '&buddy_cjk_font_24_for_48'
                fb = fb_32
                decls.append('buddy_cjk_font_32_for_48')
                wrappers += make_font_wrapper(
                    'buddy_cjk_font_32_for_48', fb_48,
                    'Zero-copy alias of UI CJK 32 px glyphs for 48 px fallback.'
                ).replace('LV_FONT_LINE_HEIGHT_WRAP', lh).replace('LV_FONT_BASE_LINE_WRAP', bl)

            text = text.replace('.fallback = NULL', f'.fallback = {fb}')
            text = text.replace('#include "lvgl.h"', '#include "lvgl.h"\n#include "buddy_language_fonts.h"')
            if wrappers:
                end_guard = f'#endif /*#if {name.upper()}*/'
                if end_guard in text:
                    text = text.replace(end_guard, wrappers + '\n' + end_guard)
                else:
                    text += wrappers
            header = (
                f'/* Noto Sans SC Medium (SIL OFL 1.1), {count} glyphs, {args.cjk_bpp} bpp compressed. '
                f'Generated by scripts/generate_language_fonts.py. */\n'
            )
            target.write_text(header + text, encoding='utf-8', newline='\n')
            print(f'  {name}: {count} glyphs (ui_only={use_ui}, bpp={args.cjk_bpp})')

    header_lines = ['#pragma once', '#include "lvgl.h"'] + [f'LV_FONT_DECLARE({d});' for d in decls]
    (out_dir / 'buddy_language_fonts.h').write_text('\n'.join(header_lines) + '\n', encoding='utf-8', newline='\n')
    coverage = sorted(latin_chars | cjk_full)
    (out_dir / 'font_coverage.json').write_text(json.dumps(coverage) + '\n', encoding='utf-8')
    print(f'Generated fonts: {len(latin_chars)} Latin + {len(cjk_full)} CJK ({len(cjk_ui)} UI-only) = {len(coverage)} total codepoints')


if __name__ == '__main__':
    main()
