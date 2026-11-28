# UI font resources

The device UI uses only fonts that are compiled into LVGL; nothing is scaled
or allocated at runtime.

| Role | Font | Source / licence |
|---|---|---|
| Data values (numbers, time, status) | `lv_font_unscii_16` | unscii-8 bitmap font bundled by LVGL (`third_party/lvgl/src/font/lv_font_unscii_16.c`); distributed with LVGL under `third_party/lvgl/LICENCE.txt` |
| Small pixel sample / comparison | `lv_font_unscii_8` | same as above |
| Hero value | `lv_font_montserrat_28` | Montserrat, bundled with LVGL under `third_party/lvgl/LICENCE.txt` |
| Titles / body / captions | `lv_font_montserrat_16/14/12` | same |

The legacy renderer's 5x7 bitmap is drawn with integer-scaled solid pixels;
`unscii_16` is the closest bundled native-pixel font and is used for data so
no antialiasing blurs small digits. Montserrat is used only at 12 px or larger
for labels/titles/hero values.

`scripts/gen_pixel_font.py` generated experimental 2x/3x versions from
`lv_font_unscii_8.c`. The experiment showed that upscaled 8 px glyph shapes do
not read well at 24 px, so those generated files were removed; the script is
kept for reference only.
