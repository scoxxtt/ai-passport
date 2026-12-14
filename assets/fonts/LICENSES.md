<p align="right"><a href="LICENSES.zh_CN.md">简体中文</a> · <strong>English</strong></p>

# Bundled font licenses

| File | Source font | License |
| --- | --- | --- |
| `app_font_tc16.c` | Noto Sans TC (Google) | SIL Open Font License 1.1 |
| `app_font_cubic12.c` | Cubic 11 (ACh-K, github.com/ACh-K/Cubic-11) | SIL Open Font License 1.1, see `licenses/Cubic11-OFL.txt` |
| `app_font_chakra13.c` | Chakra Petch (Cadson Demak) | SIL Open Font License 1.1, see `licenses/ChakraPetch-OFL.txt` |

`app_font_cubic12.c` and `app_font_chakra13.c` are generated with `tools/fonts/make_lvgl_font.py`.

`main/text_cover.h` (characters the fonts can draw, plus a simplified-to-traditional character table) is generated with `tools/fonts/make_text_cover.py`. The character pairs come from OpenCC (github.com/BYVoid/OpenCC, `data/dictionary/STCharacters.txt` and `TWVariants.txt`), Apache License 2.0.
