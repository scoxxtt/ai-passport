<p align="right"><strong>简体中文</strong> · <a href="LICENSES.md">English</a></p>

# 内置字体授权

| 文件 | 来源字体 | 授权 |
| --- | --- | --- |
| `app_font_tc16.c` | Noto Sans TC（Google） | SIL Open Font License 1.1 |
| `app_font_cubic12.c` | 俐方体 11 号 Cubic 11（ACh-K，github.com/ACh-K/Cubic-11） | SIL Open Font License 1.1，见 `licenses/Cubic11-OFL.txt` |
| `app_font_chakra13.c` | Chakra Petch（Cadson Demak） | SIL Open Font License 1.1，见 `licenses/ChakraPetch-OFL.txt` |

`app_font_cubic12.c` 与 `app_font_chakra13.c` 由 `tools/fonts/make_lvgl_font.py` 生成。

`main/text_cover.h`（字体画得出来的字，以及简体转繁体的单字对照表）由 `tools/fonts/make_text_cover.py` 生成。对照表取自 OpenCC（github.com/BYVoid/OpenCC，`data/dictionary/STCharacters.txt` 与 `TWVariants.txt`），Apache License 2.0。
