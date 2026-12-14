#!/usr/bin/env python3
"""Generate main/text_cover.h: which characters the badge fonts can draw, and a
simplified-to-traditional table for characters they cannot.

Usage:
  python3 tools/fonts/make_text_cover.py STCharacters.txt TWVariants.txt

The two .txt files are OpenCC dictionaries (Apache License 2.0,
https://github.com/BYVoid/OpenCC, data/dictionary/). They are only read here;
the generated header keeps the derived character pairs.
"""

from __future__ import annotations

import importlib.util
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
FONTS = ["assets/fonts/app_font_tc16.c", "assets/fonts/app_font_cubic12.c"]
OUT = ROOT / "main" / "text_cover.h"

# Hand-picked stand-ins for common Taiwanese characters the fonts lack.
MANUAL = {
    "欸": "ㄟ",
    "祢": "你",
    "裏": "裡",
    "峯": "峰",
    "綫": "線",
}


def load_checker():
    spec = importlib.util.spec_from_file_location("check_glyphs", ROOT / "tools" / "check_glyphs.py")
    mod = importlib.util.module_from_spec(spec)
    assert spec.loader
    spec.loader.exec_module(mod)
    return mod


def read_dict(path: str) -> dict[str, list[str]]:
    table: dict[str, list[str]] = {}
    for line in Path(path).read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#") or "\t" not in line:
            continue
        key, values = line.split("\t", 1)
        if len(key) == 1:
            table[key] = [v for v in values.split() if len(v) == 1]
    return table


def main(argv: list[str]) -> int:
    if len(argv) != 3:
        print(__doc__)
        return 2
    checker = load_checker()
    cover: set[int] = set(range(0x20, 0x7F))
    for name in FONTS:
        points = checker.font_codepoints((ROOT / name).read_text(encoding="utf-8"), name)
        if not points:
            print(f"no cmap in {name}")
            return 1
        cover |= points
    cover = {c for c in cover if c <= 0xFFFF}

    st = read_dict(argv[1])
    tw = read_dict(argv[2])
    pairs: dict[int, int] = {}

    def pick(cands: list[str]) -> int | None:
        for t in cands:
            t = (tw.get(t) or [t])[0] if ord(t) not in cover else t
            if ord(t) in cover:
                return ord(t)
        return None

    for s, cands in st.items():
        if ord(s) in cover or ord(s) > 0xFFFF:
            continue
        t = pick(cands)
        if t:
            pairs[ord(s)] = t
    for s, cands in tw.items():
        if ord(s) not in cover and ord(s) <= 0xFFFF and ord(s) not in pairs:
            t = pick(cands)
            if t:
                pairs[ord(s)] = t
    for s, t in MANUAL.items():
        assert ord(t) in cover, t
        if ord(s) not in cover:
            pairs[ord(s)] = ord(t)

    big = sorted(c for c in cover if c >= 0x80)
    lines = [
        "// main/text_cover.h —— 由 tools/fonts/make_text_cover.py 產生，請不要手改。",
        "// text_cover：工牌字型（app_font_tc16 + app_font_cubic12）畫得出來的非 ASCII 字。",
        "// text_s2t：字型沒有的字 → 字型有的字（大多是簡體 → 繁體）。",
        "// 對照表取自 OpenCC（Apache License 2.0，https://github.com/BYVoid/OpenCC）。",
        "#pragma once",
        "",
        "#include <stdint.h>",
        "",
        f"#define TEXT_COVER_N {len(big)}",
        "static const uint16_t text_cover[TEXT_COVER_N] = {",
    ]
    for i in range(0, len(big), 12):
        lines.append("    " + ", ".join(f"0x{c:04X}" for c in big[i:i + 12]) + ",")
    lines += ["};", "", f"#define TEXT_S2T_N {len(pairs)}", "static const uint16_t text_s2t[TEXT_S2T_N][2] = {"]
    items = sorted(pairs.items())
    for i in range(0, len(items), 6):
        lines.append("    " + ", ".join(f"{{0x{s:04X}, 0x{t:04X}}}" for s, t in items[i:i + 6]) + ",")
    lines += ["};", ""]
    tmp = OUT.with_suffix(".tmp")
    tmp.write_text("\n".join(lines), encoding="utf-8")
    tmp.replace(OUT)
    print(f"cover {len(big)} chars, s2t {len(pairs)} pairs -> {OUT.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
